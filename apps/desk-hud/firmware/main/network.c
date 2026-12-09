#include "network.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define BRIDGE_BODY_CAPACITY 4096
#define WIFI_RETRY_US 2000000LL

static const char *TAG = "desk_hud_net";
static atomic_bool connected;
static atomic_bool reconnect = true;
static atomic_bool time_sync_pending;
static atomic_uint link_generation;
static QueueHandle_t bridge_queue;

typedef struct {
    unsigned generation;
    desk_hud_bridge_data_t data;
} bridge_result_t;

static struct {
    size_t length;
    bool overflow;
    char body[BRIDGE_BODY_CAPACITY];
} response;

static void network_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        atomic_store(&connected, true);
        ESP_LOGI(TAG, "Wi-Fi connected, IP=" IPSTR, IP2STR(&ev->ip_info.ip));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        atomic_store(&reconnect, true);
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

static void time_synced(struct timeval *tv)
{
    (void)tv;
    atomic_store(&time_sync_pending, true);
}

static esp_err_t http_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data_len <= 0) {
        return ESP_OK;
    }

    size_t length = (size_t)event->data_len;
    if (response.overflow || length >= sizeof(response.body) - response.length) {
        response.overflow = true;
        return ESP_FAIL;
    }
    memcpy(response.body + response.length, event->data, length);
    response.length += length;
    return ESP_OK;
}

static bool poll_bridge(desk_hud_bridge_data_t *out)
{
    const esp_http_client_config_t config = {
        .url = CONFIG_DESK_HUD_BRIDGE_URL,
        .timeout_ms = 1500,
        .disable_auto_redirect = true,
        .event_handler = http_event,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return false;
    }

    response.length = 0;
    response.overflow = false;
    esp_err_t err = esp_http_client_perform(client);
    bool success = err == ESP_OK && esp_http_client_get_status_code(client) == 200 &&
                   esp_http_client_is_complete_data_received(client) && !response.overflow &&
                   memchr(response.body, '\0', response.length) == NULL;
    esp_http_client_cleanup(client);
    if (!success) {
        return false;
    }

    response.body[response.length] = '\0';
    return desk_hud_bridge_parse(response.body, out) && out->online;
}

static void network_task(void *arg)
{
    (void)arg;
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = time_synced;
    bool sntp_started = false;
    bool bridge_was_online = false;
    int64_t next_connect = 0;
    int64_t next_poll = 0;
    int64_t next_sntp = 0;
    unsigned last_generation = 0;
    static bridge_result_t result;

    for (;;) {
        int64_t now = esp_timer_get_time();
        unsigned generation = atomic_load(&link_generation);
        if (generation != last_generation) {
            last_generation = generation;
            next_poll = 0;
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

            if (now >= next_poll) {
                result.generation = generation;
                bool online = poll_bridge(&result.data);
                if (!online) {
                    result.data = (desk_hud_bridge_data_t){0};
                }
                if (online != bridge_was_online) {
                    ESP_LOGI(TAG, "PC Bridge %s", online ? "online" : "offline");
                    bridge_was_online = online;
                }
                xQueueOverwrite(bridge_queue, &result);
                next_poll = now + (int64_t)CONFIG_DESK_HUD_POLL_INTERVAL_MS * 1000;
            }
        } else if (now >= next_connect && atomic_exchange(&reconnect, false)) {
            next_connect = now + WIFI_RETRY_US;
            esp_err_t err = esp_wifi_connect();
            if (err != ESP_OK) {
                atomic_store(&reconnect, true);
                ESP_LOGW(TAG, "Wi-Fi connect: %s", esp_err_to_name(err));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t desk_hud_network_start(void)
{
    const char *ssid = CONFIG_DESK_HUD_WIFI_SSID;
    const char *password = CONFIG_DESK_HUD_WIFI_PASSWORD;
    if (!ssid[0]) {
        ESP_LOGI(TAG, "Wi-Fi SSID is empty. Starting offline");
        return ESP_OK;
    }

    wifi_config_t config = {0};
    ESP_RETURN_ON_FALSE(strlen(ssid) <= sizeof(config.sta.ssid) &&
                        strlen(password) <= sizeof(config.sta.password),
                        ESP_ERR_INVALID_ARG, TAG, "Wi-Fi credentials exceed field limits");
    memcpy(config.sta.ssid, ssid, strlen(ssid));
    memcpy(config.sta.password, password, strlen(password));
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition mismatch (%s), erasing and re-initializing", esp_err_to_name(nvs_err));
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS erase");
        nvs_err = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(nvs_err, TAG, "NVS init");
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "Network stack init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Event loop init");
    ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_sta(), ESP_ERR_NO_MEM, TAG, "STA interface");

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "Wi-Fi init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_START,
                                                  network_event, NULL), TAG, "Wi-Fi start handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                                  network_event, NULL), TAG, "Wi-Fi handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, network_event, NULL),
                        TAG, "IP handler");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "STA mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "STA config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "STA start");
    ESP_LOGI(TAG, "Wi-Fi STA started, connecting to SSID \"%s\"", ssid);

    bridge_queue = xQueueCreate(1, sizeof(bridge_result_t));
    ESP_RETURN_ON_FALSE(bridge_queue, ESP_ERR_NO_MEM, TAG, "Bridge queue");
    if (xTaskCreate(network_task, "hud_network", 6144, NULL, 3, NULL) != pdPASS) {
        vQueueDelete(bridge_queue);
        bridge_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool desk_hud_network_connected(void)
{
    return atomic_load(&connected);
}

bool desk_hud_network_take_time_sync(void)
{
    return atomic_exchange(&time_sync_pending, false);
}

bool desk_hud_network_read_bridge(desk_hud_bridge_data_t *out)
{
    static bridge_result_t result;
    if (!bridge_queue || !atomic_load(&connected) ||
        xQueuePeek(bridge_queue, &result, 0) != pdTRUE ||
        result.generation != atomic_load(&link_generation)) {
        return false;
    }
    *out = result.data;
    return true;
}
