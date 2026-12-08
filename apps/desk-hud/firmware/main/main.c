#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bsp/esp32_s3_touch_rlcd_4_2b.h"
#include "desk_hud_ui.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ext_io.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network.h"
#include "sdkconfig.h"

static const char *TAG = "desk_hud";

static bool check_peripheral(const char *operation, esp_err_t err)
{
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s: %s", operation, esp_err_to_name(err));
    }
    return err == ESP_OK;
}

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

static void update_environment(desk_hud_snapshot_t *state, bool sht_ready, bool battery_ready)
{
    state->indoor.valid = sht_ready &&
        bsp_sensor_read_environment(&state->indoor.temp_c, &state->indoor.humidity_pct) == ESP_OK;

    bsp_battery_info_t battery;
    state->device.battery_valid = battery_ready && bsp_battery_get_info(&battery) == ESP_OK &&
                                  battery.percent >= 0 && battery.percent <= 100;
    if (state->device.battery_valid) {
        state->device.battery_pct = (uint8_t)battery.percent;
    }
}

static void update_bridge(desk_hud_snapshot_t *state)
{
    static desk_hud_bridge_data_t remote;
    if (!desk_hud_network_read_bridge(&remote)) {
        remote = (desk_hud_bridge_data_t){0};
    }
    state->weather = remote.weather;
    state->pc = remote.online ? remote.pc : (desk_hud_pc_stats_t){0};
    state->ai_status = remote.ai_status;
    state->ai_usage = remote.ai_usage;
    memcpy(state->market, remote.market, sizeof(state->market));
    state->market_count = remote.market_count;
    state->bridge_online = remote.online;
}

static void local_task(void *arg)
{
    bool battery_ready = arg != NULL;
    bool rtc_ready = check_peripheral("RTC init", pcf_init());
    bool sht_ready = check_peripheral("SHTC3 init", shtc3_init());
    bool button_ready = check_peripheral("USER init", bsp_user_button_init());

    static desk_hud_snapshot_t state = {.device.wifi_valid = true};
    uint32_t handled_presses = 0;
    bool system_synced = false;
    bool rtc_write_pending = false;
    bool redraw = true;
    int64_t next_clock = 0;
    int64_t next_environment = 0;
    int64_t next_rtc_write = 0;

    for (;;) {
        int64_t now = esp_timer_get_time();
        if (desk_hud_network_take_time_sync()) {
            system_synced = true;
            rtc_write_pending = rtc_ready;
            next_clock = 0;
            next_rtc_write = 0;
        }
        if (rtc_write_pending && now >= next_rtc_write) {
            rtc_write_pending = !write_rtc();
            next_rtc_write = now + 5000000;
        }
        if (now >= next_clock) {
            update_clock(&state.clock, system_synced, rtc_ready);
            update_bridge(&state);
            next_clock = now + 1000000;
            redraw = true;
        }
        if (now >= next_environment) {
            update_environment(&state, sht_ready, battery_ready);
            next_environment = now + 5000000;
            redraw = true;
        }

        bool wifi = desk_hud_network_connected();
        if (wifi != state.device.wifi_connected) {
            state.device.wifi_connected = wifi;
            update_bridge(&state);
            redraw = true;
        }

        uint32_t presses = button_ready ? bsp_user_button_get_press_count() : 0;
        if ((redraw || presses != handled_presses) && bsp_display_lock(50)) {
            if (redraw) {
                desk_hud_ext_io_sample(state.ext_io);
                desk_hud_ui_update(&state);
                redraw = false;
            }
            while (handled_presses != presses) {
                desk_hud_ui_next_page();
                ++handled_presses;
            }
            bsp_display_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main(void)
{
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
    desk_hud_ui_set_ext_io_cb(desk_hud_ext_io_set);
    bsp_display_unlock();

    check_peripheral("Network start", desk_hud_network_start());
    if (xTaskCreate(local_task, "hud_local", 5120, battery_ready ? &battery_ready : NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not start local sensor task");
    }
}
