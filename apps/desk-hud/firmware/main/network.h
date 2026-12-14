/* 声明 Wi-Fi 管理、时间同步及桥接请求接口，供主任务提交请求和读取结果。 */
#pragma once

#include "bridge.h"
#include "esp_err.h"

/* 初始化无线网络及后台请求任务。 */
esp_err_t desk_hud_network_start(void);
void desk_hud_network_set_poll_interval_ms(uint32_t interval_ms);
bool desk_hud_network_connected(void);
bool desk_hud_network_take_time_sync(void);
bool desk_hud_network_read_bridge(desk_hud_bridge_data_t *out);
bool desk_hud_network_request_kline(const char *symbol, const char *interval);
bool desk_hud_network_kline_pending(void);
bool desk_hud_network_read_kline(desk_hud_kline_t *out);
bool desk_hud_network_scan_wifi(void);
bool desk_hud_network_connect_wifi(const char *ssid, const char *password);
bool desk_hud_network_wifi_pending(void);
bool desk_hud_network_read_wifi(desk_hud_wifi_state_t *out);
bool desk_hud_network_request_lyrics(const char *title, const char *artist);
bool desk_hud_network_read_lyrics(desk_hud_lyrics_t *out);
