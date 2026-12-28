/* 管理 Wi-Fi、SNTP 与 HTTP 桥接请求，通过任务和队列交付异步结果。 */
#include "network.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_check.h"
#include "esp_event.h"
#if __has_include("esp_crt_bundle.h")
#include "esp_crt_bundle.h"
#else
/* IDF 6 keeps the bundle header private to the HTTP client's TLS dependency. */
extern esp_err_t esp_crt_bundle_attach(void *conf);
#endif
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

#define BRIDGE_BODY_CAPACITY 6144
#define KLINE_BODY_CAPACITY 6144
#define WIFI_RETRY_US 2000000LL
#define WIFI_SCAN_TIMEOUT_US 8000000LL
#define WIFI_NVS_NAMESPACE "desk_hud_wifi"
#define WIFI_NVS_KEY "credentials"

static const char *TAG = "desk_hud_net";
static atomic_int power_mode = DESK_HUD_WIFI_POWER_ONDEMAND;
static atomic_bool sleeping, keep_awake, wake_requested, clock_ready;
static atomic_uint market_generation = UINT_MAX;
static atomic_bool bridge_seen_on_link;
static EXT_RAM_BSS_ATTR char direct_kline_body[327680];
static EXT_RAM_BSS_ATTR char direct_lyrics_body[32768];

#define SINA_REFERER "https://finance.sina.com.cn"
#define BROWSER_AGENT "Mozilla/5.0"
#define SINA_CHART "https://stock2.finance.sina.com.cn/futures/api/jsonp.php/var/"

typedef struct {
    desk_hud_quote_t rows[DESK_HUD_MARKET_MAX];
    uint8_t count;
} market_result_t;
static QueueHandle_t market_queue;
static atomic_uint weather_generation = UINT_MAX;

void desk_hud_network_wake_now(void) { atomic_store(&wake_requested, true); }
bool desk_hud_network_is_sleeping(void) { return atomic_load(&sleeping); }
desk_hud_wifi_power_mode_t desk_hud_network_get_power_mode(void) { return atomic_load(&power_mode); }

void desk_hud_network_set_activity_hints(bool usb_connected, bool need_live_net)
{
    atomic_store(&keep_awake, usb_connected || need_live_net);
}

void desk_hud_network_set_power_mode(desk_hud_wifi_power_mode_t mode)
{
    if ((unsigned)mode > DESK_HUD_WIFI_POWER_BLE_ONLY) return;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_u8(handle, "power_mode", mode);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Wi-Fi mode save: %s", esp_err_to_name(err));
    atomic_store(&power_mode, mode);
    desk_hud_network_wake_now();
}

static atomic_bool network_ready;
static atomic_bool connected;
static atomic_bool reconnect = true;
static atomic_bool time_sync_pending;
static atomic_uint link_generation;
static atomic_uint kline_generation;
static atomic_uint lyrics_generation;
static atomic_int scan_status = -1;
#ifndef CONFIG_DESK_HUD_WEATHER_URL
#define CONFIG_DESK_HUD_WEATHER_URL "http://api.open-meteo.com/v1/forecast?latitude=22.5455&longitude=114.0683&timezone=auto&current=temperature_2m,relative_humidity_2m,weather_code&daily=temperature_2m_min,temperature_2m_max&forecast_days=1"
#endif
#ifndef CONFIG_DESK_HUD_WEATHER_CITY
#define CONFIG_DESK_HUD_WEATHER_CITY "Shenzhen"
#endif
#ifndef CONFIG_DESK_HUD_WEATHER_CITY_ZH
#define CONFIG_DESK_HUD_WEATHER_CITY_ZH "深圳"
#endif

static QueueHandle_t weather_queue;
static QueueHandle_t server_queue;
static QueueHandle_t bridge_queue;
static QueueHandle_t kline_requests;
static QueueHandle_t kline_results;
static QueueHandle_t lyrics_requests;
static QueueHandle_t lyrics_results;
static QueueHandle_t wifi_requests;
static QueueHandle_t wifi_results;

typedef struct {
    /* 标识这次请求或连接所属的代次，用于区分晚到的旧结果。 */
    unsigned generation;
    desk_hud_bridge_data_t data;
} bridge_result_t;

typedef struct {
    /* 标识这次请求或连接所属的代次，用于区分晚到的旧结果。 */
    unsigned generation;
    char symbol[4];
    char interval[4];
} kline_request_t;

typedef struct {
    /* 标识这次请求或连接所属的代次，用于区分晚到的旧结果。 */
    unsigned generation;
    desk_hud_kline_t data;
} kline_result_t;

typedef struct {
    /* 标识这次请求或连接所属的代次，用于区分晚到的旧结果。 */
    unsigned generation;
    char title[DESK_HUD_MUSIC_METADATA_BYTES], artist[DESK_HUD_MUSIC_METADATA_BYTES];
} lyrics_request_t;

typedef struct {
    /* 标识这次请求或连接所属的代次，用于区分晚到的旧结果。 */
    unsigned generation;
    desk_hud_lyrics_t data;
} lyrics_result_t;

typedef struct {
    char ssid[DESK_HUD_WIFI_SSID_BYTES + 1];
    char password[DESK_HUD_WIFI_PASSWORD_BYTES + 1];
} wifi_credentials_t;

typedef struct {
    bool scan;
    wifi_credentials_t credentials;
} wifi_request_t;

typedef struct {
    char *body;
    /* 正文缓冲区总容量，单位为字节，需要给字符串终止符留空间。 */
    size_t capacity;
    /* 累计接收的正文字节数，下一块响应从此偏移写入。 */
    size_t length;
    /* 任意分块超出容量即标记整份响应不可用，避免解析截断的 JSON。 */
    bool overflow;
} http_response_t;

/* 处理无线连接和地址分配事件。 */
static void network_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    /* 获得 IP 才可进行 HTTP 轮询；扫描完成和断开连接另行处理，避免把扫描成功当成联网成功。 */
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        atomic_store(&clock_ready, false);
        atomic_store(&connected, true);
        ESP_LOGI(TAG, "Wi-Fi connected, IP=" IPSTR, IP2STR(&ev->ip_info.ip));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        atomic_store(&reconnect, true);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        const wifi_event_sta_scan_done_t *ev = data;
        atomic_store(&scan_status, ev->status == 0 ? 0 : 1);
    } else if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) ||
               (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP)) {
        atomic_store(&connected, false);
        atomic_fetch_add(&link_generation, 1);
        if (base == WIFI_EVENT) {
            const wifi_event_sta_disconnected_t *ev = (const wifi_event_sta_disconnected_t *)data;
            ESP_LOGW(TAG, "Wi-Fi disconnected (reason=%u), retrying...", ev ? ev->reason : 0);
            atomic_store(&reconnect, true);
        }
    }
}

/* 在。 */
static void time_synced(struct timeval *tv)
{
    (void)tv;
    atomic_store(&clock_ready, true);
    atomic_store(&time_sync_pending, true);
}

static esp_err_t http_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data_len <= 0) {
        return ESP_OK;
    }

    http_response_t *response = event->user_data;
    size_t length = (size_t)event->data_len;
    if (response->overflow || length >= response->capacity - response->length) {
        response->overflow = true;
        return ESP_FAIL;
    }
    memcpy(response->body + response->length, event->data, length);
    response->length += length;
    return ESP_OK;
}

/* 收集 HTTP 响应正文，供对应的数据解析器读取。 */
static bool fetch_http_auth(const char *url, int timeout_ms, const char *referer, const char *user_agent,
                       char *body, size_t capacity, const char *bearer_token)
{
    http_response_t response = {.body = body, .capacity = capacity};
    const esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = timeout_ms,
        /* 为编码后较长的歌词请求 URL 预留发送空间，避免请求行被截断。 */
        /* 发送侧预留 1536 字节以容纳请求行和请求头，中文歌名按 UTF-8 字节转义后 URL 会明显变长。 */
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 1536,
        .disable_auto_redirect = true,
        .event_handler = http_event,
        .user_data = &response,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return false;
    }

    if (referer) esp_http_client_set_header(client, "Referer", referer);
    if (user_agent) esp_http_client_set_header(client, "User-Agent", user_agent);
    if (bearer_token && *bearer_token) {
        char *auth = NULL;
        bool ok = asprintf(&auth, "Bearer %s", bearer_token) >= 0 &&
                  esp_http_client_set_header(client, "Authorization", auth) == ESP_OK;
        free(auth);
        if (!ok) {
            esp_http_client_cleanup(client);
            return false;
        }
    }
    esp_err_t err = esp_http_client_perform(client);
    bool success = err == ESP_OK && esp_http_client_get_status_code(client) == 200 &&
                   esp_http_client_is_complete_data_received(client) && !response.overflow &&
                   memchr(response.body, '\0', response.length) == NULL;
    esp_http_client_cleanup(client);
    if (success) {
        body[response.length] = '\0';
    }
    return success;
}

static bool fetch_http(const char *url, int timeout_ms, const char *referer, const char *user_agent,
                       char *body, size_t capacity)
{
    return fetch_http_auth(url, timeout_ms, referer, user_agent, body, capacity, NULL);
}

static bool poll_bridge(desk_hud_bridge_data_t *out)
{
    static EXT_RAM_BSS_ATTR char body[BRIDGE_BODY_CAPACITY];
    return fetch_http(CONFIG_DESK_HUD_BRIDGE_URL, 4500, NULL, NULL, body, sizeof(body)) &&
           desk_hud_bridge_parse(body, out) && out->online;
}

static int bridge_origin_length(void)
{
    const char *base = CONFIG_DESK_HUD_BRIDGE_URL;
    const char *authority;
    if (strncmp(base, "http://", 7) == 0) {
        authority = base + 7;
    } else if (strncmp(base, "https://", 8) == 0) {
        authority = base + 8;
    } else {
        return 0;
    }
    size_t authority_length = strcspn(authority, "/?#");
    return authority_length ? (int)(authority - base + authority_length) : 0;
}

/* 获取指定标的和周期的蜡烛数据。 */
static bool fetch_kline(const char *symbol, const char *interval, desk_hud_kline_t *out)
{
    static EXT_RAM_BSS_ATTR char body[KLINE_BODY_CAPACITY];
    int origin_length = bridge_origin_length();
    if (!origin_length) return false;
    char url[sizeof(CONFIG_DESK_HUD_BRIDGE_URL) + 48];
    int length = snprintf(url, sizeof(url), "%.*s/api/v1/kline?symbol=%s&interval=%s&limit=%d",
                          origin_length, CONFIG_DESK_HUD_BRIDGE_URL, symbol, interval, DESK_HUD_KLINE_MAX_CANDLES);
    return length > 0 && (size_t)length < sizeof(url) &&
           fetch_http(url, 12000, NULL, NULL, body, sizeof(body)) &&
           desk_hud_bridge_parse_kline(body, symbol, out) && strcmp(interval, out->interval) == 0;
}

static void url_encode(const char *value, char *out)
{
    static const char hex[] = "0123456789ABCDEF";
    for (; *value; ++value) {
        unsigned char ch = (unsigned char)*value;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '.' || ch == '_' || ch == '~') {
            *out++ = ch;
        } else {
            *out++ = '%';
            *out++ = hex[ch >> 4];
            *out++ = hex[ch & 15];
        }
    }
    *out = '\0';
}

/* 根据曲目信息请求同步歌词。 */
static bool fetch_lyrics(const lyrics_request_t *request, desk_hud_lyrics_t *out)
{
    static EXT_RAM_BSS_ATTR char body[DESK_HUD_LYRICS_BODY_CAPACITY];
    char title[3 * DESK_HUD_MUSIC_METADATA_BYTES];
    char artist[3 * DESK_HUD_MUSIC_METADATA_BYTES];
    char url[sizeof(CONFIG_DESK_HUD_BRIDGE_URL) + sizeof(title) + sizeof(artist) + 40];
    int origin_length = bridge_origin_length();
    if (!origin_length) return false;

    url_encode(request->title, title);
    url_encode(request->artist, artist);
    int length = snprintf(url, sizeof(url), "%.*s/api/v1/lyrics?title=%s&artist=%s",
                          origin_length, CONFIG_DESK_HUD_BRIDGE_URL, title, artist);
    return length > 0 && (size_t)length < sizeof(url) &&
           fetch_http(url, 15000, NULL, NULL, body, sizeof(body)) && desk_hud_bridge_parse_lyrics(body, out);
}

/* 在后台处理歌词请求，避免 HTTP 等待阻塞界面。 */
/* 在独立任务中消费歌词请求并发布带代次的结果。 */
static bool fetch_direct_lyrics(const lyrics_request_t *request, desk_hud_lyrics_t *out)
{
    char title[3 * DESK_HUD_MUSIC_METADATA_BYTES], artist[sizeof(title)];
    char url[sizeof(title) + sizeof(artist) + 100], id[24];
    url_encode(request->title, title);
    url_encode(request->artist, artist);
    snprintf(url, sizeof(url), "https://music.163.com/api/search/get/web?s=%s%%20%s&type=1&limit=3", title, artist);
    char *body = direct_lyrics_body;
    size_t cap = sizeof(direct_lyrics_body);
    if (fetch_http(url, 5000, "https://music.163.com/", BROWSER_AGENT, body, cap) &&
        desk_hud_bridge_parse_netease_search_id(body, id, sizeof(id))) {
        snprintf(url, sizeof(url), "https://music.163.com/api/song/lyric?id=%s&lv=1&tv=-1", id);
        if (fetch_http(url, 5000, "https://music.163.com/", BROWSER_AGENT, body, cap) &&
            desk_hud_bridge_parse_netease_lyric(body, out)) return true;
    }
    snprintf(url, sizeof(url), "https://lrclib.net/api/search?track_name=%s&artist_name=%s", title, artist);
    return fetch_http(url, 5000, NULL, "DeskHUD/1.0", body, cap) &&
           desk_hud_bridge_parse_lrclib_search(body, out);
}

static void lyrics_task(void *arg)
{
    (void)arg;
    lyrics_request_t request;
    static EXT_RAM_BSS_ATTR lyrics_result_t result;

    for (;;) {
        if (xQueueReceive(lyrics_requests, &request, portMAX_DELAY) != pdTRUE) continue;
        result.generation = request.generation;
        if (!atomic_load(&connected) ||
            (!(atomic_load(&bridge_seen_on_link) && fetch_lyrics(&request, &result.data) && result.data.count) &&
             !fetch_direct_lyrics(&request, &result.data))) {
            result.data.count = 0;
        }
        if (request.generation == atomic_load(&lyrics_generation)) {
            xQueueOverwrite(lyrics_results, &result);
        }
    }
}

/* 在后台按请求获取指定行情序列。 */
static bool fetch_direct_kline(const kline_request_t *request, desk_hud_kline_t *out)
{
    const char *symbol = request->symbol, *interval = request->interval;
    bool daily = strcmp(interval, "1d") == 0;
    bool inner = !strcmp(symbol, "IF") || !strcmp(symbol, "IM");
    char url[192];
    char *body = direct_kline_body;
    size_t cap = sizeof(direct_kline_body);
    if (inner || !daily) {
        if (inner && daily)
            snprintf(url, sizeof(url), SINA_CHART "InnerFuturesNewService.getDailyKLine?symbol=%s0", symbol);
        else if (inner)
            snprintf(url, sizeof(url), SINA_CHART "InnerFuturesNewService.getFewMinLine?symbol=%s0&type=5", symbol);
        else
            snprintf(url, sizeof(url), SINA_CHART "GlobalFuturesService.getGlobalFuturesMinLine?symbol=%s", symbol);
        bool ok = fetch_http(url, 12000, SINA_REFERER, BROWSER_AGENT, body, cap) &&
                  desk_hud_bridge_parse_sina_kline(body, symbol, interval, out);
        if (inner) return ok;
        if (ok && out->count >= 4) return true;
    }
    bool hsi = !strcmp(symbol, "HSI");
    snprintf(url, sizeof(url), "https://query1.finance.yahoo.com/v8/finance/chart/%s%s?interval=%s&range=%s",
             hsi ? "%5EHSI" : symbol, hsi ? "" : "=F", interval, daily ? "6mo" : "1d");
    return fetch_http(url, 12000, NULL, BROWSER_AGENT, body, cap) &&
           desk_hud_bridge_parse_yahoo_kline(body, symbol, interval, out);
}

static void kline_task(void *arg)
{
    (void)arg;
    static EXT_RAM_BSS_ATTR kline_result_t result;
    kline_request_t request;

    for (;;) {
        if (xQueueReceive(kline_requests, &request, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        result.generation = request.generation;
        if (!atomic_load(&connected) ||
            (!(atomic_load(&bridge_seen_on_link) && fetch_kline(request.symbol, request.interval, &result.data)) &&
             !fetch_direct_kline(&request, &result.data))) {
            result.data = (desk_hud_kline_t){0};
            strcpy(result.data.interval, request.interval);
            strcpy(result.data.symbol, request.symbol);
        }
        if (request.generation == atomic_load(&kline_generation)) {
            xQueueOverwrite(kline_results, &result);
        }
    }
}

static bool credentials_valid(const wifi_credentials_t *credentials)
{
    return credentials->ssid[0] && credentials->ssid[sizeof(credentials->ssid) - 1] == '\0' &&
           credentials->password[sizeof(credentials->password) - 1] == '\0';
}

/* 将配网凭据写入非易失存储。 */
static esp_err_t credentials_save(const wifi_credentials_t *credentials)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, WIFI_NVS_KEY, credentials, sizeof(*credentials));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    return err;
}

/* 读取已保存的无线网络凭据。 */
static void credentials_load(wifi_credentials_t *credentials)
{
    nvs_handle_t handle;
    if (nvs_open(WIFI_NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        size_t size = sizeof(*credentials);
        esp_err_t err = nvs_get_blob(handle, WIFI_NVS_KEY, credentials, &size);
        nvs_close(handle);
        if (err == ESP_OK && size == sizeof(*credentials) && credentials_valid(credentials)) return;
    }
    *credentials = (wifi_credentials_t){
        .ssid = CONFIG_DESK_HUD_WIFI_SSID, .password = CONFIG_DESK_HUD_WIFI_PASSWORD,
    };
}

static esp_err_t configure_station(const wifi_credentials_t *credentials)
{
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, credentials->ssid, strlen(credentials->ssid));
    memcpy(config.sta.password, credentials->password, strlen(credentials->password));
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.pmf_cfg.capable = true;
    return esp_wifi_set_config(WIFI_IF_STA, &config);
}

static void publish_wifi(desk_hud_wifi_state_t *state, desk_hud_wifi_status_t status)
{
    state->status = status;
    xQueueOverwrite(wifi_results, state);
}

static void add_access_point(desk_hud_wifi_state_t *state, const wifi_ap_record_t *record)
{
    if (!record->ssid[0]) return;
    const char *ssid = (const char *)record->ssid;
    size_t pos = 0;
    while (pos < state->count && strcmp(ssid, state->aps[pos].ssid) != 0) ++pos;
    if (pos < state->count) {
        if (record->rssi <= state->aps[pos].rssi) return;
        memmove(&state->aps[pos], &state->aps[pos + 1], (state->count - pos - 1) * sizeof(state->aps[0]));
        --state->count;
    }
    pos = 0;
    while (pos < state->count && state->aps[pos].rssi >= record->rssi) ++pos;
    if (pos == DESK_HUD_WIFI_MAX_APS) return;
    if (state->count < DESK_HUD_WIFI_MAX_APS) ++state->count;
    memmove(&state->aps[pos + 1], &state->aps[pos], (state->count - pos - 1) * sizeof(state->aps[0]));
    desk_hud_wifi_ap_t *ap = &state->aps[pos];
    memcpy(ap->ssid, ssid, DESK_HUD_WIFI_SSID_BYTES);
    ap->ssid[DESK_HUD_WIFI_SSID_BYTES] = '\0';
    ap->rssi = record->rssi;
    ap->secured = record->authmode != WIFI_AUTH_OPEN;
}

/* 汇总扫描结果并发布可选网络列表。 */
static void finish_scan(desk_hud_wifi_state_t *state, bool success)
{
    uint16_t count = 0;
    if (success) success = esp_wifi_scan_get_ap_num(&count) == ESP_OK;
    for (uint16_t i = 0; success && i < count; ++i) {
        wifi_ap_record_t record;
        success = esp_wifi_scan_get_ap_record(&record) == ESP_OK;
        if (success) add_access_point(state, &record);
    }
    esp_wifi_clear_ap_list();
    if (!success) state->count = 0;
    publish_wifi(state, success ? DESK_HUD_WIFI_SCAN_READY : DESK_HUD_WIFI_SCAN_FAILED);
}

/* 仅由配网任务切换射频状态，扫描和试连期间保持开启。 */
static bool update_radio(int64_t now, bool manual)
{
    static int64_t wake_start, next_wake, online_since;
    bool online = atomic_load(&connected);
    if (!online) online_since = 0;
    else if (!online_since) online_since = now;
    bool wake = atomic_exchange(&wake_requested, false);
    desk_hud_wifi_power_mode_t mode = desk_hud_network_get_power_mode();
    bool begin_window = wake || now >= next_wake || manual || atomic_load(&keep_awake);
    if (begin_window) {
        wake_start = now;
        next_wake = now + 900000000LL;
    }
    bool fetched = online_since && now - online_since >= 3000000 && atomic_load(&clock_ready) &&
                   atomic_load(&weather_generation) == atomic_load(&link_generation) &&
                   atomic_load(&market_generation) == atomic_load(&link_generation);
    /* 提前结束的窗口保持休眠，直到下一次定时或显式唤醒。 */
    bool window = (!atomic_load(&sleeping) || begin_window) && now - wake_start < 25000000 && (!fetched || now - wake_start < 3000000);
    bool run = manual || mode == DESK_HUD_WIFI_POWER_ALWAYS ||
               (mode == DESK_HUD_WIFI_POWER_ONDEMAND && (atomic_load(&keep_awake) || window));
    if (!run) {
        if (!atomic_load(&sleeping)) {
            esp_err_t err = esp_wifi_stop();
            if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) return false;
            atomic_store(&sleeping, true);
            atomic_store(&connected, false);
            atomic_fetch_add(&link_generation, 1);
            online_since = 0;
        }
        return false;
    }
    if (atomic_load(&sleeping)) {
        if (esp_wifi_start() != ESP_OK) {
            return false;
        }
        atomic_store(&sleeping, false);
        atomic_store(&reconnect, true);
    }
    return true;
}

/* 在后台执行扫描与连接请求。 */
/* 串行处理扫描、试连和凭据保存，向界面发布阶段变化。 */
static void wifi_task(void *arg)
{
    bool configured = arg != NULL;
    bool scan_running = false;
    bool manual_attempt = false;
    bool connect_started = false;
    int64_t manual_deadline = 0;
    int64_t scan_deadline = 0;
    int64_t next_connect = 0;
    desk_hud_wifi_state_t state = {0};
    wifi_request_t request;

    for (;;) {
        bool has_request = xQueueReceive(wifi_requests, &request, pdMS_TO_TICKS(50)) == pdTRUE;
        int64_t now = esp_timer_get_time();
        if (manual_attempt && now >= manual_deadline) {
            manual_attempt = false;
            publish_wifi(&state, DESK_HUD_WIFI_CONNECT_FAILED);
        }
        bool manual = has_request || manual_attempt || state.status == DESK_HUD_WIFI_SCANNING;
        if (!update_radio(now, manual)) {
            if (has_request) publish_wifi(&state, request.scan ? DESK_HUD_WIFI_SCAN_FAILED : DESK_HUD_WIFI_CONNECT_FAILED);
            continue;
        }
        if (has_request && request.scan && state.status != DESK_HUD_WIFI_SCANNING) {
            state.count = 0;
            scan_deadline = now + WIFI_SCAN_TIMEOUT_US;
            manual_attempt = false;
            publish_wifi(&state, DESK_HUD_WIFI_SCANNING);
        } else if (has_request && !request.scan && state.status != DESK_HUD_WIFI_SCANNING) {
            esp_err_t err = credentials_save(&request.credentials);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Wi-Fi credential save: %s", esp_err_to_name(err));
                publish_wifi(&state, DESK_HUD_WIFI_SAVE_FAILED);
                continue;
            }
            esp_wifi_disconnect();
            if (atomic_exchange(&connected, false)) atomic_fetch_add(&link_generation, 1);
            err = configure_station(&request.credentials);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Wi-Fi station config: %s", esp_err_to_name(err));
                publish_wifi(&state, DESK_HUD_WIFI_CONNECT_FAILED);
                continue;
            }
            configured = true;
            manual_attempt = true;
            manual_deadline = now + 25000000;
            connect_started = false;
            next_connect = now;
            atomic_store(&reconnect, true);
            publish_wifi(&state, DESK_HUD_WIFI_CONNECTING);
        }
        if (has_request) memset(&request.credentials, 0, sizeof(request.credentials));

        if (state.status == DESK_HUD_WIFI_SCANNING) {
            if (!scan_running) {
                atomic_store(&scan_status, -1);
                esp_err_t err = esp_wifi_scan_start(NULL, false);
                if (err == ESP_OK) scan_running = true;
                else if (err != ESP_ERR_WIFI_STATE || now >= scan_deadline) finish_scan(&state, false);
            } else {
                int done = atomic_exchange(&scan_status, -1);
                if (done >= 0 || now >= scan_deadline) {
                    if (done < 0) esp_wifi_scan_stop();
                    finish_scan(&state, done == 0);
                    scan_running = false;
                }
            }
            continue;
        }

        if (atomic_load(&connected)) {
            if (manual_attempt) publish_wifi(&state, DESK_HUD_WIFI_CONNECTED);
            manual_attempt = false;
            connect_started = false;
        } else if (configured && now >= next_connect && atomic_exchange(&reconnect, false)) {
            if (manual_attempt && connect_started) {
                publish_wifi(&state, DESK_HUD_WIFI_CONNECT_FAILED);
                manual_attempt = false;
            }
            next_connect = now + WIFI_RETRY_US;
            esp_err_t err = esp_wifi_connect();
            connect_started = err == ESP_OK;
            if (err != ESP_OK) {
                atomic_store(&reconnect, true);
                if (manual_attempt) publish_wifi(&state, DESK_HUD_WIFI_CONNECT_FAILED);
                manual_attempt = false;
                if (err != ESP_ERR_WIFI_CONN && err != ESP_ERR_WIFI_NOT_STARTED) ESP_LOGW(TAG, "Wi-Fi connect: %s", esp_err_to_name(err));
            }
        }
    }
}

/* 周期性获取桥接快照。 */
static bool fetch_weather(desk_hud_weather_t *out)
{
    static EXT_RAM_BSS_ATTR char body[1536];
    return fetch_http(CONFIG_DESK_HUD_WEATHER_URL, 5000, NULL, NULL, body, sizeof(body)) &&
           desk_hud_bridge_parse_open_meteo(body, CONFIG_DESK_HUD_WEATHER_CITY,
                                            CONFIG_DESK_HUD_WEATHER_CITY_ZH, out);
}

static atomic_uint poll_ms = 4000;

/* 根据页面与省电状态调整快照请求周期，单位毫秒。 */
void desk_hud_network_set_poll_interval_ms(uint32_t interval_ms)
{
    if (interval_ms < 1000) interval_ms = 1000;
    if (interval_ms > 30000) interval_ms = 30000;
    atomic_store(&poll_ms, interval_ms);
}

/* 在网络工作任务中处理重连和定时。 */
static void network_task(void *arg)
{
    (void)arg;
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = time_synced;
    bool sntp_started = false;
    static EXT_RAM_BSS_ATTR desk_hud_bridge_data_t fresh;
    bool has_valid_bridge = false;
    bool bridge_was_online = false;
    int64_t last_poll = -30000000;
    int64_t next_sntp = 0;
    unsigned last_generation = 0;
    desk_hud_weather_t weather = {0};
    desk_hud_server_stats_t server = {0};
    int64_t next_server = 0;
    int64_t next_weather = 0;
    int64_t next_market = 0;
    static EXT_RAM_BSS_ATTR market_result_t market;
    bool slow_poll = false;
    unsigned stalled_polls = 0;
    static EXT_RAM_BSS_ATTR bridge_result_t result;

    for (;;) {
        int64_t now = esp_timer_get_time();
        unsigned generation = atomic_load(&link_generation);
        if (generation != last_generation) {
            /* 新链路重新启动 SNTP，避免按需窗口一直等待上一次的同步周期。 */
            if (sntp_started) {
                esp_netif_sntp_deinit();
                sntp_started = false;
            }
            next_sntp = 0;
            last_generation = generation;
            next_server = 0;
            next_weather = 0;
            next_market = 0;
            atomic_store(&bridge_seen_on_link, false);
            slow_poll = false;
            stalled_polls = 0;
            last_poll = -30000000;
            bridge_was_online = false;
        }

        if (atomic_load(&connected)) {
            if (!sntp_started && now >= next_sntp) {
                esp_err_t err = esp_netif_sntp_init(&sntp);
                sntp_started = err == ESP_OK;
                if (!sntp_started) {
                    ESP_LOGW(TAG, "SNTP init: %s", esp_err_to_name(err));
                    next_sntp = now + 30000000;
                }
            }

            if (server_queue && now >= next_server) {
                static EXT_RAM_BSS_ATTR char probe_body[4096];
                desk_hud_server_stats_t sample;
                if (fetch_http_auth(CONFIG_DESK_HUD_SERVER_URL, 4000, NULL, "DeskHUD/1.0",
                                    probe_body, sizeof(probe_body), CONFIG_DESK_HUD_SERVER_TOKEN) &&
                    desk_hud_bridge_parse_server(probe_body, &sample)) server = sample;
                else server.stale = true;
                xQueueOverwrite(server_queue, &server);
                now = esp_timer_get_time();
                next_server = now + (atomic_load(&poll_ms) <= 3000 ? 15000000 : 60000000);
            }

            if (now >= next_weather) {
                desk_hud_weather_t sample;
                bool ok = fetch_weather(&sample);
                atomic_store(&weather_generation, generation);
                if (ok) weather = sample;
                else weather.stale = true;
                if (weather.valid) xQueueOverwrite(weather_queue, &weather);
                now = esp_timer_get_time();
                next_weather = now + (ok ? 600000000 : 30000000);
            }

            if (now >= next_market) {
                static EXT_RAM_BSS_ATTR char body[4096];
                static EXT_RAM_BSS_ATTR market_result_t sample;
                bool ok = fetch_http("https://hq.sinajs.cn/list=hf_NQ,hf_ES,hf_BTC,hf_GC,hf_HSI,nf_IF0,nf_IM0",
                                     5000, SINA_REFERER, BROWSER_AGENT, body, sizeof(body)) &&
                          desk_hud_bridge_parse_sina_quotes(body, sample.rows, &sample.count,
                                                           market.rows, market.count);
                if (ok) market = sample;
                else for (int i = 0; i < market.count; ++i) market.rows[i].stale = true;
                if (market.count) xQueueOverwrite(market_queue, &market);
                atomic_store(&market_generation, generation);
                now = esp_timer_get_time();
                next_market = now + (ok && atomic_load(&poll_ms) <= 3000 ? 5000000 : 15000000);
            }

            unsigned interval = slow_poll ? 30000 : atomic_load(&poll_ms);
            if (now - last_poll >= (int64_t)interval * 1000) {
                result.generation = generation;
                int64_t poll_start = esp_timer_get_time();
                bool online = poll_bridge(&fresh);
                if (!online && esp_timer_get_time() - poll_start >= 2500000 &&
                    generation == atomic_load(&link_generation)) {
                    ++stalled_polls;
                } else {
                    stalled_polls = 0;
                }
                if (!bridge_seen_on_link && stalled_polls >= 3) slow_poll = true;
                if (online) slow_poll = false;
                if (bridge_seen_on_link && stalled_polls >= 6) {
                    ESP_LOGW(TAG, "PC Bridge TCP stalled (%u timeouts), resetting Wi-Fi", stalled_polls);
                    stalled_polls = 0;
                    esp_wifi_disconnect();
                }
                if (online && fresh.online) {
                    bridge_seen_on_link = true;
                    result.data = fresh;
                    has_valid_bridge = true;
                } else if (has_valid_bridge) {
                    result.data.online = false;
                    if (result.data.weather.valid) result.data.weather.stale = true;
                    for (int i = 0; i < result.data.market_count; ++i) {
                        result.data.market[i].stale = true;
                    }
                }
                if (online != bridge_was_online) {
                    ESP_LOGI(TAG, "PC Bridge %s", online ? "online" : "offline");
                    bridge_was_online = online;
                }
                xQueueOverwrite(bridge_queue, &result);
                last_poll = now;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static QueueHandle_t create_result_queue(UBaseType_t item_size)
{
    /* 单槽队列保存最新结果，歌词含整块文本与时间索引，优先放入可按字节访问的 PSRAM。 */
    QueueHandle_t queue = xQueueCreateWithCaps(1, item_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (queue) return queue;

    return xQueueCreateWithCaps(1, item_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

/* 初始化无线网络及后台请求任务。 */
/* 初始化。 */
esp_err_t desk_hud_network_start(void)
{
    wifi_credentials_t credentials;
    nvs_handle_t handle;
    if (nvs_open(WIFI_NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        uint8_t saved;
        if (nvs_get_u8(handle, "power_mode", &saved) == ESP_OK && saved <= DESK_HUD_WIFI_POWER_BLE_ONLY)
            atomic_store(&power_mode, saved);
        nvs_close(handle);
    }
    credentials_load(&credentials);
    bool configured = credentials_valid(&credentials);
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "Network stack init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Event loop init");
    ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_sta(), ESP_ERR_NO_MEM, TAG, "STA interface");

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "Wi-Fi init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event, NULL),
                        TAG, "Wi-Fi handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, network_event, NULL),
                        TAG, "IP handler");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "STA mode");
    if (configured) {
        ESP_RETURN_ON_ERROR(configure_station(&credentials), TAG, "STA config");
    }
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "STA start");
    /* 采用 WIFI_PS_MIN_MODEM，允许 STA 在 DTIM 周期内休眠射频，兼顾省电与 BLE 共存下的 TCP 握手可靠性。 */
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_MIN_MODEM), TAG, "modem power save");

    market_queue = create_result_queue(sizeof(market_result_t));
    if (CONFIG_DESK_HUD_SERVER_URL[0]) server_queue = create_result_queue(sizeof(desk_hud_server_stats_t));
    weather_queue = create_result_queue(sizeof(desk_hud_weather_t));
    bridge_queue = create_result_queue(sizeof(bridge_result_t));
    kline_requests = xQueueCreate(1, sizeof(kline_request_t));
    kline_results = create_result_queue(sizeof(kline_result_t));
    lyrics_requests = xQueueCreate(1, sizeof(lyrics_request_t));
    lyrics_results = create_result_queue(sizeof(lyrics_result_t));
    wifi_requests = xQueueCreate(2, sizeof(wifi_request_t));
    wifi_results = create_result_queue(sizeof(desk_hud_wifi_state_t));
    TaskHandle_t kline_worker = NULL;
    TaskHandle_t lyrics_worker = NULL;
    TaskHandle_t network_worker = NULL;
    if ((!CONFIG_DESK_HUD_SERVER_URL[0] || server_queue) && market_queue && weather_queue && bridge_queue && kline_requests && kline_results && lyrics_requests && lyrics_results &&
        wifi_requests && wifi_results &&
        xTaskCreateWithCaps(kline_task, "hud_kline", 8192, NULL, 3, &kline_worker,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS &&
        xTaskCreateWithCaps(lyrics_task, "hud_lyrics", 8192, NULL, 3, &lyrics_worker,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS &&
        xTaskCreateWithCaps(network_task, "hud_network", 8192, NULL, 3, &network_worker,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS &&
        xTaskCreate(wifi_task, "hud_wifi", 4096, configured ? (void *)1 : NULL, 3, NULL) == pdPASS) {
        atomic_store(&network_ready, true);
        return ESP_OK;
    }

    if (kline_worker) vTaskDeleteWithCaps(kline_worker);
    if (lyrics_worker) vTaskDeleteWithCaps(lyrics_worker);
    if (network_worker) vTaskDeleteWithCaps(network_worker);

    QueueHandle_t *result_queues[] = {&server_queue, &market_queue, &weather_queue, &bridge_queue, &kline_results, &lyrics_results, &wifi_results};
    for (size_t i = 0; i < sizeof(result_queues) / sizeof(result_queues[0]); ++i) {
        if (*result_queues[i]) vQueueDeleteWithCaps(*result_queues[i]);
        *result_queues[i] = NULL;
    }
    QueueHandle_t *queues[] = {&kline_requests, &lyrics_requests, &wifi_requests};
    for (size_t i = 0; i < sizeof(queues) / sizeof(queues[0]); ++i) {
        if (*queues[i]) vQueueDelete(*queues[i]);
        *queues[i] = NULL;
    }
    return ESP_ERR_NO_MEM;
}

/* 查询网络任务记录的连接状态。 */
bool desk_hud_network_connected(void)
{
    return atomic_load(&connected);
}

/* 消费一次。 */
bool desk_hud_network_take_time_sync(void)
{
    return atomic_exchange(&time_sync_pending, false);
}

/* 获取最新桥接结果供本地任务合并。 */
bool desk_hud_network_read_server(desk_hud_server_stats_t *out)
{
    return out && server_queue && xQueueReceive(server_queue, out, 0) == pdTRUE;
}

bool desk_hud_network_read_weather(desk_hud_weather_t *out)
{
    return out && weather_queue && xQueueReceive(weather_queue, out, 0) == pdTRUE;
}

bool desk_hud_network_read_bridge(desk_hud_bridge_data_t *out)
{
    static EXT_RAM_BSS_ATTR bridge_result_t result;
    if (!bridge_queue || !atomic_load(&connected) ||
        xQueuePeek(bridge_queue, &result, 0) != pdTRUE ||
        result.generation != atomic_load(&link_generation)) {
        return false;
    }
    *out = result.data;
    return true;
}

/* 提交标的与周期，供后台异步请求蜡烛。 */
bool desk_hud_network_request_kline(const char *symbol, const char *interval)
{
    if (!interval || (strcmp(interval, "5m") && strcmp(interval, "1d"))) return false;
    static const char *const supported[] = {"NQ", "ES", "BTC", "GC", "HSI", "IF", "IM"};
    if (!atomic_load(&network_ready)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); ++i) {
        if (strcmp(symbol, supported[i]) == 0) {
            kline_request_t request = {.generation = atomic_fetch_add(&kline_generation, 1) + 1};
            strcpy(request.interval, interval);
            strcpy(request.symbol, supported[i]);
            return xQueueOverwrite(kline_requests, &request) == pdTRUE;
        }
    }
    return false;
}

/* 查询是否有行情结果等待界面处理。 */
bool desk_hud_network_kline_pending(void)
{
    return kline_results && uxQueueMessagesWaiting(kline_results) > 0;
}

/* 取回当前请求的图表数据。 */
bool desk_hud_network_read_kline(desk_hud_kline_t *out)
{
    static EXT_RAM_BSS_ATTR kline_result_t result;
    if (!kline_results || xQueueReceive(kline_results, &result, 0) != pdTRUE ||
        result.generation != atomic_load(&kline_generation)) {
        return false;
    }
    *out = result.data;
    return true;
}

/* 向配网任务投递扫描请求。 */
bool desk_hud_network_scan_wifi(void)
{
    wifi_request_t request = {.scan = true};
    return atomic_load(&network_ready) && xQueueSend(wifi_requests, &request, 0) == pdTRUE;
}

/* 提交选中的。 */
bool desk_hud_network_connect_wifi(const char *ssid, const char *password)
{
    if (!atomic_load(&network_ready) || !ssid[0] || strlen(ssid) > DESK_HUD_WIFI_SSID_BYTES ||
        strlen(password) > DESK_HUD_WIFI_PASSWORD_BYTES) return false;
    wifi_request_t request = {0};
    strcpy(request.credentials.ssid, ssid);
    strcpy(request.credentials.password, password);
    return xQueueSend(wifi_requests, &request, 0) == pdTRUE;
}

/* 查询是否有配网状态等待消费。 */
bool desk_hud_network_wifi_pending(void)
{
    return wifi_results && uxQueueMessagesWaiting(wifi_results) > 0;
}

/* 获取后台发布的配网阶段及扫描结果。 */
bool desk_hud_network_read_wifi(desk_hud_wifi_state_t *out)
{
    return wifi_results && xQueueReceive(wifi_results, out, 0) == pdTRUE;
}

/* 用当前曲名和艺人投递歌词查询。 */
bool desk_hud_network_request_lyrics(const char *title, const char *artist)
{
    if (!lyrics_requests || !title[0] || strlen(title) >= DESK_HUD_MUSIC_METADATA_BYTES ||
        strlen(artist) >= DESK_HUD_MUSIC_METADATA_BYTES) return false;
    lyrics_request_t request = {.generation = atomic_fetch_add(&lyrics_generation, 1) + 1};
    strcpy(request.title, title);
    strcpy(request.artist, artist);
    return xQueueOverwrite(lyrics_requests, &request) == pdTRUE;
}

/* 获取与当前请求匹配的歌词结果。 */
bool desk_hud_network_read_lyrics(desk_hud_lyrics_t *out)
{
    static EXT_RAM_BSS_ATTR lyrics_result_t result;
    if (!lyrics_results || xQueueReceive(lyrics_results, &result, 0) != pdTRUE ||
        result.generation != atomic_load(&lyrics_generation)) return false;
    *out = result.data;
    return true;
}

bool desk_hud_network_read_market(desk_hud_quote_t *rows, uint8_t *count)
{
    static EXT_RAM_BSS_ATTR market_result_t result;
    if (!rows || !count || !market_queue || xQueueReceive(market_queue, &result, 0) != pdTRUE) return false;
    memcpy(rows, result.rows, result.count * sizeof(*rows));
    *count = result.count;
    return true;
}
