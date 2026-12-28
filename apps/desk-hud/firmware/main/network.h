/* 声明 Wi-Fi 管理、时间同步及桥接请求接口，供主任务提交请求和读取结果。 */
#pragma once

#include "sdkconfig.h"
#include "bridge.h"

#ifndef CONFIG_DESK_HUD_SERVER_URL
#define CONFIG_DESK_HUD_SERVER_URL ""
#endif
#ifndef CONFIG_DESK_HUD_SERVER_TOKEN
#define CONFIG_DESK_HUD_SERVER_TOKEN ""
#endif

/* 消费最近一次云端探针读数。 */
bool desk_hud_network_read_server(desk_hud_server_stats_t *out);
#include "esp_err.h"

/* 初始化无线网络及后台请求任务。 */
/* 初始化。 */
/* 设置持久化模式，并向无线任务提交临时唤醒提示。 */
void desk_hud_network_set_power_mode(desk_hud_wifi_power_mode_t mode);
desk_hud_wifi_power_mode_t desk_hud_network_get_power_mode(void);
void desk_hud_network_set_activity_hints(bool usb_connected, bool need_live_net);
bool desk_hud_network_is_sleeping(void);
void desk_hud_network_wake_now(void);

esp_err_t desk_hud_network_start(void);
/* 根据页面与省电状态调整快照请求周期，单位毫秒。 */
void desk_hud_network_set_poll_interval_ms(uint32_t interval_ms);
/* 查询网络任务记录的连接状态。 */
bool desk_hud_network_connected(void);
/* 消费一次。 */
bool desk_hud_network_take_time_sync(void);
/* 获取最新桥接结果供本地任务合并。 */
bool desk_hud_network_read_weather(desk_hud_weather_t *out);
bool desk_hud_network_read_bridge(desk_hud_bridge_data_t *out);
/* 提交标的与周期，供后台异步请求蜡烛。 */
bool desk_hud_network_request_kline(const char *symbol, const char *interval);
/* 查询是否有行情结果等待界面处理。 */
bool desk_hud_network_kline_pending(void);
/* 取回当前请求的图表数据。 */
bool desk_hud_network_read_kline(desk_hud_kline_t *out);
/* 向配网任务投递扫描请求。 */
bool desk_hud_network_scan_wifi(void);
/* 提交选中的。 */
bool desk_hud_network_connect_wifi(const char *ssid, const char *password);
/* 查询是否有配网状态等待消费。 */
bool desk_hud_network_wifi_pending(void);
/* 获取后台发布的配网阶段及扫描结果。 */
bool desk_hud_network_read_wifi(desk_hud_wifi_state_t *out);
/* 用当前曲名和艺人投递歌词查询。 */
bool desk_hud_network_request_lyrics(const char *title, const char *artist);
/* 获取与当前请求匹配的歌词结果。 */
bool desk_hud_network_read_lyrics(desk_hud_lyrics_t *out);

bool desk_hud_network_read_market(desk_hud_quote_t *rows, uint8_t *count);
