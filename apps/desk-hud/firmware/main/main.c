/* 协调板载外设、网络任务与界面，将本地采样和桥接数据汇入显示快照。 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "ble_music.h"
#include "bsp/esp32_s3_touch_rlcd_4_2b.h"
#include "desk_hud_ui.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "ext_io.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "network.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "desk_hud";

static bool check_peripheral(const char *operation, esp_err_t err)
{
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s: %s", operation, esp_err_to_name(err));
    }
    return err == ESP_OK;
}

/* 将当前时间同步到显示快照。 */
static void update_clock(desk_hud_clock_t *out, bool system_synced, bool rtc_ready)
{
    struct tm local;
    time_t epoch;

    *out = (desk_hud_clock_t){0};
    if (system_synced) {
        epoch = time(NULL);
        if (!localtime_r(&epoch, &local)) {
            return;
        }
    } else {
        bsp_sensor_datetime_t rtc;
        if (!rtc_ready || bsp_sensor_read_datetime(&rtc) != ESP_OK) {
            return;
        }
        local = (struct tm){
            .tm_year = rtc.year - 1900, .tm_mon = rtc.month - 1, .tm_mday = rtc.day,
            .tm_hour = rtc.hour, .tm_min = rtc.minute, .tm_sec = rtc.second, .tm_isdst = -1,
        };
        epoch = mktime(&local);
    }

    out->unix_time = epoch >= 0 ? (uint64_t)epoch : 0;
    out->weekday = (local.tm_wday + 6) % 7;
    strftime(out->time, sizeof(out->time), "%H:%M:%S", &local);
    strftime(out->date, sizeof(out->date), "%Y-%m-%d", &local);
}

/* 将时间写回板载实时时钟。 */
static bool write_rtc(void)
{
    time_t epoch = time(NULL);
    struct tm local;
    if (!localtime_r(&epoch, &local)) {
        return false;
    }
    bsp_sensor_datetime_t rtc = {
        .year = local.tm_year + 1900, .month = local.tm_mon + 1, .day = local.tm_mday,
        .weekday = local.tm_wday, .hour = local.tm_hour, .minute = local.tm_min,
        .second = local.tm_sec,
    };
    if (!check_peripheral("RTC write after SNTP", bsp_sensor_set_datetime(&rtc))) {
        return false;
    }
    ESP_LOGI(TAG, "SNTP time saved to RTC");
    return true;
}

/* 读取板载温湿度，更新采样有效标志。 */
static void update_environment(desk_hud_snapshot_t *state, bool sht_ready)
{
    state->indoor.valid = sht_ready &&
        bsp_sensor_read_environment(&state->indoor.temp_c, &state->indoor.humidity_pct) == ESP_OK;

}

static void update_battery(desk_hud_snapshot_t *state, bool battery_ready)
{
    bsp_battery_info_t battery;
    state->device.battery_valid = battery_ready && bsp_battery_get_info(&battery) == ESP_OK &&
                                  battery.percent >= 0 && battery.percent <= 100;
    state->device.battery_mv = state->device.battery_valid ? battery.voltage_mv : 0;
    state->device.usb_connected = state->device.battery_valid && battery.usb_connected;
    state->device.battery_charging = state->device.battery_valid && battery.charging;
    if (state->device.battery_valid) {
        state->device.battery_pct = (uint8_t)battery.percent;
    }

}

/* 合并桥接结果，供页面读取。 */
static bool system_synced, rtc_write_pending, rtc_ready;

static int64_t last_ble_rx_us;

static bool ble_pc_fresh(void)
{
    return last_ble_rx_us > 0 && esp_timer_get_time() - last_ble_rx_us <= 30000000LL;
}

static void update_bridge(desk_hud_snapshot_t *state)
{
    static EXT_RAM_BSS_ATTR desk_hud_bridge_data_t remote;
    if (!desk_hud_network_read_bridge(&remote)) {
        remote.online = false;
        if (remote.weather.valid) remote.weather.stale = true;
        for (int i = 0; i < remote.market_count; ++i) {
            remote.market[i].stale = true;
        }
    }
    static desk_hud_weather_t direct_weather;
    desk_hud_network_read_weather(&direct_weather);
    state->weather = direct_weather.valid && (!direct_weather.stale || !remote.weather.valid)
                         ? direct_weather : remote.weather;
    state->pc = remote.online ? remote.pc : (desk_hud_pc_stats_t){0};
    state->ai_status = remote.ai_status;
    state->ai_usage = remote.ai_usage;
    static EXT_RAM_BSS_ATTR desk_hud_quote_t direct_market[DESK_HUD_MARKET_MAX];
    static uint8_t direct_market_count;
    desk_hud_network_read_market(direct_market, &direct_market_count);
    bool use_direct = direct_market_count && !(remote.online && remote.market_count);
    memcpy(state->market, use_direct ? direct_market : remote.market, sizeof(state->market));
    state->market_count = use_direct ? direct_market_count : remote.market_count;
    state->bridge_online = remote.online;
    static EXT_RAM_BSS_ATTR desk_hud_ble_pc_data_t ble_pc;
    static EXT_RAM_BSS_ATTR desk_hud_server_stats_t direct_server;
    desk_hud_network_read_server(&direct_server);
    if (!desk_hud_network_connected()) direct_server.stale = true;
    ble_music_read_pc_data(&ble_pc, &last_ble_rx_us);
    bool ble_fresh = ble_pc_fresh();
    if (remote.online && remote.server.valid) state->server = remote.server;
    else if (ble_fresh && ble_pc.has_server) state->server = ble_pc.server;
    else state->server = direct_server.valid ? direct_server : (desk_hud_server_stats_t){0};
    if (!remote.online && ble_fresh) {
        if (ble_pc.has_ai) state->ai_status = ble_pc.ai_status;
        if (ble_pc.has_usage) state->ai_usage = ble_pc.ai_usage;
        if (ble_pc.has_pc) state->pc = ble_pc.pc;
        state->bridge_online = true;
        if (!system_synced && ble_pc.has_unix && ble_pc.unix_time > 1700000000ULL &&
            ble_pc.unix_time <= INT64_MAX) {
            struct timeval tv = {.tv_sec = ble_pc.unix_time};
            if (settimeofday(&tv, NULL) == 0) {
                system_synced = true;
                rtc_write_pending = rtc_ready;
            }
        }
    }
}

/* 将选中标的与周期交给网络层。 */
static void request_kline(const char *symbol, const char *interval)
{
    if (!desk_hud_network_request_kline(symbol, interval)) {
        desk_hud_ui_set_kline_error(symbol, interval);
    }
}

/* 将异步返回的行情结果交给图表。 */
static void update_kline(void)
{
    static EXT_RAM_BSS_ATTR desk_hud_kline_t kline;
    if (desk_hud_network_read_kline(&kline)) {
        if (kline.count > 0) {
            desk_hud_ui_set_kline(&kline);
        } else {
            desk_hud_ui_set_kline_error(kline.symbol, kline.interval);
        }
    }
}

/* 将配网状态传递给界面。 */
static void update_wifi(void)
{
    desk_hud_wifi_state_t state;
    if (desk_hud_network_read_wifi(&state)) desk_hud_ui_set_wifi(&state);
}

/* 周期性汇总设备状态并更新界面。 */
static const char *status_percent(char *out, size_t size, bool valid, double value)
{
    if (!valid) return "--";
    snprintf(out, size, "%.0f%%", value);
    return out;
}

static void format_agent(char *out, size_t size, const desk_hud_ai_agent_t *agent,
                         const desk_hud_quota_agent_t *quota)
{
    static const char *const names[] = {
        [DESK_HUD_IDLE] = "IDLE", [DESK_HUD_RUNNING] = "RUNNING",
        [DESK_HUD_WAIT_INPUT] = "WAIT_INPUT", [DESK_HUD_DONE] = "DONE",
    };
    const char *name = "--";
    if ((agent->updated_at || agent->source[0] || agent->title[0]) &&
        (unsigned)agent->state < sizeof(names) / sizeof(names[0])) {
        name = names[agent->state];
    }
    char h5[8], week[8];
    snprintf(out, size, "%s(5h=%s,w=%s)", name,
             status_percent(h5, sizeof(h5), quota->h5_valid, quota->h5_pct),
             status_percent(week, sizeof(week), quota->week_valid, quota->week_pct));
}

/* 每十秒汇总本地采样和桥接快照。 */
static void log_status_summary(const desk_hud_snapshot_t *state,
                               const desk_hud_music_state_t *music, bool battery_ready)
{
    char battery[64] = "--", indoor[96] = "--", outdoor[48] = "--";
    bsp_battery_info_t bat;
    if (battery_ready && bsp_battery_get_info(&bat) == ESP_OK &&
        bat.percent >= 0 && bat.percent <= 100) {
        snprintf(battery, sizeof(battery), "%d mV/%d%% charging=%s",
                 bat.voltage_mv, bat.percent, bat.charging ? "yes" : "no");
    }
    if (state->indoor.valid)
        snprintf(indoor, sizeof(indoor), "%.1fC/%.0f%%", state->indoor.temp_c, state->indoor.humidity_pct);
    if (state->weather.valid)
        snprintf(outdoor, sizeof(outdoor), "%.1fC", state->weather.temp_c);
    ESP_LOGI(TAG, "%s %s WiFi=%s Bridge=%s BT=%s Battery=%s Indoor=%s Outdoor=%s",
             state->clock.date, state->clock.time, state->device.wifi_connected ? "ON" : "OFF",
             state->bridge_online ? "ON" : "OFF", music->connected ? "ON" : "OFF", battery, indoor, outdoor);

    const desk_hud_usage_t *usage = &state->ai_usage;
    char codex[48], agy[48];
    format_agent(codex, sizeof(codex), &state->ai_status.codex, &usage->quota.codex);
    format_agent(agy, sizeof(agy), &state->ai_status.antigravity, &usage->quota.antigravity);
    ESP_LOGI(TAG, "Codex=%s AGY=%s Today=%.1fM($%.2f) Week=%.1fM($%.2f) Month=%.1fM($%.2f)",
             codex, agy, (double)usage->today.tokens / 1e6, usage->today.cost_usd,
             (double)usage->week_total.tokens / 1e6, usage->week_total.cost_usd,
             (double)usage->month.tokens / 1e6, usage->month.cost_usd);

    char quote[112] = "--", player[2 * DESK_HUD_MUSIC_METADATA_BYTES + 64] = "OFF";
    for (unsigned i = 0; i < state->market_count && i < DESK_HUD_MARKET_MAX; ++i) {
        const desk_hud_quote_t *q = &state->market[i];
        if (q->valid) {
            snprintf(quote, sizeof(quote), "%s=%.1f(%+.2f%%)", q->symbol, q->price, q->change_pct);
            break;
        }
    }
    if (music->connected) {
        snprintf(player, sizeof(player), "%s %s/%s %" PRId64 "/%" PRId64 "s",
                 music->playing ? "PLAY" : "PAUSE", music->title, music->artist,
                 music->elapsed_ms / 1000, music->duration_ms / 1000);
        for (char *p = player; *p; ++p)
            if (*p == '\r' || *p == '\n') *p = ' ';
    }
    const desk_hud_pc_stats_t *pc = &state->pc;
    char cpu[48], mem[48], disk[48];
    ESP_LOGI(TAG, "CPU=%s MEM=%s DISK=%s Market=%u %s Music=%s",
             status_percent(cpu, sizeof(cpu), pc->cpu_valid, pc->cpu_pct),
             status_percent(mem, sizeof(mem), pc->mem_valid, pc->mem_pct),
             status_percent(disk, sizeof(disk), pc->disk_valid, pc->disk_pct),
             (unsigned)state->market_count, quote, player);
}

/* The UI callback and sampler both hold the LVGL lock. */
static bool io_changed;
static void set_ext_io(uint8_t gpio, desk_hud_io_mode_t mode, uint8_t duty)
{
    desk_hud_ext_io_set(gpio, mode, duty);
    io_changed = true;
}

/* 在本地任务中按独立周期处理采样、网络结果与界面刷新。 */
static void local_task(void *arg)
{
    // Wait until network and BLE initialization have finished before polling their state.
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    ESP_LOGI(TAG, "local_task started, free internal heap=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    bool battery_ready = arg != NULL;
    rtc_ready = check_peripheral("RTC init", pcf_init());
    bool sht_ready = check_peripheral("SHTC3 init", shtc3_init());
    bool button_ready = check_peripheral("USER init", bsp_user_button_init());

    static EXT_RAM_BSS_ATTR desk_hud_snapshot_t state;
    state.device.wifi_valid = true;
    uint32_t handled_presses = 0;
    int64_t last_touch = bsp_touch_get_last_activity_us();
    bool redraw = true;
    int64_t next_clock = 0;
    int64_t next_environment = 0, last_button = esp_timer_get_time(), last_io = -10000000;
    int64_t next_battery = 0;
    uint8_t page = 0;
    bool sampling_adc = false;
    int64_t next_rtc_write = 0;
    int64_t next_music = 0;
    desk_hud_music_state_t music = {0};
    static EXT_RAM_BSS_ATTR desk_hud_lyrics_t lyrics;
    bool music_dirty = false;
    bool lyrics_dirty = false;
    unsigned lyrics_attempts = 0;
    int64_t next_lyrics = 0;
    bool lyrics_waiting = false;

    int64_t now = esp_timer_get_time();
    int64_t next_status_log = now + 10000000;
    for (;;) {
        now = esp_timer_get_time();
        if (desk_hud_network_take_time_sync()) {
            system_synced = true;
            rtc_write_pending = rtc_ready;
            next_clock = 0;
            next_rtc_write = 0;
        }
        /* SNTP 校时后回写 RTC，失败时延迟 5 秒重试，避免持续占用总线。 */
        if (rtc_write_pending && now >= next_rtc_write) {
            rtc_write_pending = !write_rtc();
            next_rtc_write = now + 5000000;
        }
        /* 时钟每秒取样；省电首页按分钟判断是否重绘，隐藏秒数后可省去无变化的刷屏。 */
        if (now >= next_clock) {
            uint64_t previous_minute = state.clock.unix_time / 60;
            update_clock(&state.clock, system_synced, rtc_ready);
            update_bridge(&state);
            next_clock = now + 1000000;
            redraw |= !state.device.eco_mode || previous_minute != state.clock.unix_time / 60 ||
                      page != 0;
        }
        /* 环境数据正常每 5 秒读取，省电时延长到 15 秒，减少共享 I²C 总线唤醒。 */
        if (now >= next_environment) {
            update_environment(&state, sht_ready);
            next_environment = now + (state.device.eco_mode ? 15000000 : 5000000);
            redraw = true;
        }

        /* 每 100 毫秒检查板级缓存，仅在首次或有效性、电量变化时通知 BLE。 */
        if (now >= next_battery) {
            bool valid = state.device.battery_valid;
            uint8_t pct = state.device.battery_pct;
            update_battery(&state, battery_ready);
            if (!next_battery || valid != state.device.battery_valid || pct != state.device.battery_pct)
                ble_music_set_battery(state.device.battery_pct, state.device.battery_valid);
            next_battery = now + 100000;
        }
        bool sleeping = desk_hud_network_is_sleeping();
        bool ble = ble_music_any_connected();
        desk_hud_wifi_power_mode_t mode = desk_hud_network_get_power_mode();
        redraw |= sleeping != state.device.wifi_sleeping || ble != state.device.ble_connected ||
                  mode != state.device.wifi_power_mode;
        state.device.wifi_sleeping = sleeping;
        state.device.ble_connected = ble;
        state.device.wifi_power_mode = mode;
        bool wifi = desk_hud_network_connected();
        if (wifi != state.device.wifi_connected) {
            if (wifi) next_lyrics = 0;
            state.device.wifi_connected = wifi;
            update_bridge(&state);
            redraw = true;
        }

        /* 每 100 毫秒读取播放快照，供进度条和时间轴歌词跟随播放。 */
        if (now >= next_music) {
            desk_hud_music_state_t current;
            ble_music_get_state(&current);
            // NetEase Bluetooth lyrics pack artist/title in Artist and the live line in Title.
            current.live_lyric[0] = '\0';
            /* 网易云把「艺人/歌名」放在 Artist、实时歌词放在 Title。分隔符两侧都有内容时才拆分，并先保留原 Title。 */
            char *separator = strrchr(current.artist, '/');
            if (separator && separator != current.artist && separator[1]) {
                strcpy(current.live_lyric, current.title);
                strcpy(current.title, separator + 1);
                *separator = '\0';
            }
            if (music.connected != current.connected || strcmp(music.title, current.title) != 0 ||
                strcmp(music.artist, current.artist) != 0) {
                ble_music_set_track_info(current.title, current.artist, current.connected);
                lyrics.count = 0;
                lyrics_dirty = true;
                lyrics_waiting = false;
                lyrics_attempts = 0;
                next_lyrics = 0;
            }
            /* 首次请求后最多补拉四次，等待结果期间不重复提交。 */
            if (wifi && current.connected && current.title[0] && !lyrics.count && !lyrics_waiting &&
                lyrics_attempts < 5 && now >= next_lyrics) {
                lyrics_waiting = desk_hud_network_request_lyrics(current.title, current.artist);
                ++lyrics_attempts;
                next_lyrics = now + 8000000;
            }
            if (lyrics_waiting && desk_hud_network_read_lyrics(&lyrics)) {
                lyrics_waiting = false;
                if (next_lyrics) next_lyrics = now + 8000000;
                lyrics_dirty = true;
            }
            static EXT_RAM_BSS_ATTR desk_hud_lyrics_t ble_lyrics;
            char b_title[sizeof(current.title)], b_artist[sizeof(current.artist)];
            if (ble_music_read_pc_lyrics(&ble_lyrics, b_title, sizeof(b_title), b_artist, sizeof(b_artist)) &&
                current.connected && current.title[0] && ble_lyrics.count &&
                (!b_title[0] || strcmp(b_title, current.title) == 0) &&
                (!b_artist[0] || strcmp(b_artist, current.artist) == 0)) {
                lyrics = ble_lyrics;
                lyrics_dirty = true;
                lyrics_waiting = false;
            }
            music = current;
            music_dirty = true;
            next_music = now + 100000;
        }

        uint32_t presses = button_ready ? bsp_user_button_get_press_count() : 0;
        int64_t touch = bsp_touch_get_last_activity_us();
        if (touch != last_touch || presses != handled_presses) {
            last_touch = touch;
            redraw = true;
        }
        /* 各模块合并为每 10 秒一条汇总，避免在 20 毫秒任务循环中反复输出。 */
        if (now >= next_status_log) {
            log_status_summary(&state, &music, battery_ready);
            next_status_log = now + 10000000;
        }
        if ((redraw || music_dirty || presses != handled_presses || desk_hud_network_kline_pending() ||
             desk_hud_network_wifi_pending()) &&
            bsp_display_lock(50)) {
            if (presses != handled_presses) last_button = now;
            /* 按键和触摸都静默 30 秒才允许进入省电；USB、充电趋势或有效电压达到 4040 mV 均会阻止进入。触摸更新时间戳后退出。 */
            bool eco = !state.device.usb_connected && !state.device.battery_charging &&
                       !(state.device.battery_valid && state.device.battery_mv >= 4040) &&
                       now - last_button >= 30000000 &&
                       now - bsp_touch_get_last_activity_us() >= 30000000;
            if (eco != state.device.eco_mode) {
                state.device.eco_mode = eco;
                next_environment = next_clock = 0;
                redraw = true;
            }
            page = desk_hud_ui_get_page();
            /* 行情页或图表弹窗使用 1.5 秒请求周期（省电 3 秒），其他页使用 4 秒（省电 15 秒）。 */
            bool market = page == 3 || desk_hud_ui_kline_open();
            desk_hud_network_set_activity_hints(state.device.usb_connected, market || lyrics_waiting ||
                (page == 4 && CONFIG_DESK_HUD_SERVER_URL[0] && !ble_pc_fresh()) ||
                (page == 6 && music.connected && music.title[0] && !lyrics.count && lyrics_attempts < 5));
            desk_hud_network_set_poll_interval_ms(market ? (eco ? 3000 : 1500) : (eco ? 15000 : 4000));
            /* 仅在扩展页且存在 ADC 通道时转换：正常每秒、省电每 5 秒；其余情况取缓存。 */
            bool adc = page == 5 && desk_hud_ext_io_has_adc();
            if (io_changed || adc != sampling_adc || now - last_io >= (adc ? (eco ? 5000000 : 1000000) : 10000000)) {
                if (adc) desk_hud_ext_io_sample(state.ext_io);
                else desk_hud_ext_io_cached(state.ext_io);
                io_changed = false;
                sampling_adc = adc;
                last_io = now;
                redraw |= page == 5;
            }
            if (redraw) {
                desk_hud_ui_update(&state);
                redraw = false;
            }
            if (music_dirty) {
                desk_hud_ui_set_music(&music, lyrics_dirty ? &lyrics : NULL, lyrics_waiting);
                lyrics_dirty = false;
                music_dirty = false;
            }
            while (handled_presses != presses) {
                desk_hud_ui_next_page();
                ++handled_presses;
            }
            update_kline();
            update_wifi();
            bsp_display_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* 初始化保存配置所需的非易失存储。 */
static esp_err_t init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition mismatch (%s), erasing and re-initializing", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    return err;
}

/* 初始化板级资源并启动后台任务。 */
void app_main(void)
{
#ifdef CONFIG_PM_ENABLE
    /* 允许 DFS 在 80–240 MHz 之间调频，保留任务与外设运行，关闭自动轻睡眠。 */
    const esp_pm_config_t pm = {.max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = false};
    ESP_ERROR_CHECK(esp_pm_configure(&pm));
#endif
    setenv("TZ", CONFIG_DESK_HUD_TZ, 1);
    tzset();

    desk_hud_ext_io_init();
    static bool battery_ready;
    battery_ready = check_peripheral("Battery init", bsp_battery_init());

    if (!check_peripheral("I2C init", bsp_i2c_init()) || !bsp_display_start()) {
        ESP_LOGE(TAG, "Display and touch initialization failed");
        return;
    }
    if (!bsp_display_lock(0)) {
        ESP_LOGE(TAG, "Could not acquire LVGL lock");
        return;
    }
    desk_hud_ui_init(lv_screen_active());
    desk_hud_ui_set_ext_io_cb(set_ext_io);
    desk_hud_ui_set_kline_request_cb(request_kline);
    desk_hud_ui_set_wifi_power_cb(desk_hud_network_set_power_mode);
    desk_hud_ui_set_wifi_callbacks(desk_hud_network_scan_wifi, desk_hud_network_connect_wifi);
    desk_hud_ui_set_music_command_cb(ble_music_command);
    bsp_display_unlock();

    TaskHandle_t local_worker = NULL;
    void *local_arg = battery_ready ? &battery_ready : NULL;
    if (xTaskCreateWithCaps(local_task, "hud_local", 6144, local_arg, 4, &local_worker,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS &&
        xTaskCreate(local_task, "hud_local", 6144, local_arg, 4, &local_worker) != pdPASS) {
        ESP_LOGE(TAG, "Could not start local sensor task");
    }

    if (check_peripheral("NVS init", init_nvs())) {
        check_peripheral("Network start", desk_hud_network_start());
        check_peripheral("BLE music start", ble_music_init());
    }
    if (local_worker) {
        xTaskNotifyGive(local_worker);
    }
}
