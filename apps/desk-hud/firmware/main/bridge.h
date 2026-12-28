/* 声明桥接 JSON 到快照、K 线和歌词模型的解析接口。 */
#pragma once

#include "desk_hud_model.h"

typedef struct {
    desk_hud_weather_t weather;
    desk_hud_ai_status_t ai_status;
    desk_hud_usage_t ai_usage;
    desk_hud_quote_t market[DESK_HUD_MARKET_MAX];
    desk_hud_pc_stats_t pc;
    desk_hud_server_stats_t server;
    uint8_t market_count;
    bool online;
} desk_hud_bridge_data_t;

/* 从桥接响应提取各页面共用的快照字段。 */
/* 将桥接。 */
bool desk_hud_bridge_parse_open_meteo(const char *json, const char *city, const char *city_zh,
                                      desk_hud_weather_t *out);
/* 仅发布蓝牙消息实际携带的数据段。 */
typedef struct {
    uint64_t unix_time;
    desk_hud_ai_status_t ai_status;
    desk_hud_usage_t ai_usage;
    desk_hud_pc_stats_t pc;
    desk_hud_server_stats_t server;
    bool has_unix, has_ai, has_usage, has_pc, has_server;
} desk_hud_ble_pc_data_t;

/* 解析直连探针响应。 */
bool desk_hud_bridge_parse_server(const char *json, desk_hud_server_stats_t *out);
bool desk_hud_bridge_parse_pc_ble(const char *json, desk_hud_ble_pc_data_t *out);
bool desk_hud_bridge_parse(const char *json, desk_hud_bridge_data_t *out);
/* 将行情响应转换为有界蜡烛数组。 */
/* 确认标的和全部蜡烛合法后返回整批行情。 */
bool desk_hud_bridge_parse_kline(const char *json, const char *symbol, desk_hud_kline_t *out);
/* 将歌词整理为时间戳和正文偏移索引。 */
/* 校验歌词行序、容量和文本后建立毫秒索引。 */
bool desk_hud_bridge_parse_lyrics(const char *json, desk_hud_lyrics_t *out);

bool desk_hud_bridge_parse_sina_quotes(const char *text, desk_hud_quote_t *rows, uint8_t *count,
                                       const desk_hud_quote_t *prev, uint8_t prev_count);
bool desk_hud_bridge_parse_sina_kline(const char *jsonp, const char *symbol, const char *interval,
                                      desk_hud_kline_t *out);
bool desk_hud_bridge_parse_yahoo_kline(const char *json, const char *symbol, const char *interval,
                                       desk_hud_kline_t *out);
bool desk_hud_bridge_parse_lrc(const char *lrc, desk_hud_lyrics_t *out);
bool desk_hud_bridge_parse_netease_search_id(const char *json, char *song_id, size_t cap);
bool desk_hud_bridge_parse_netease_lyric(const char *json, desk_hud_lyrics_t *out);
bool desk_hud_bridge_parse_lrclib_search(const char *json, desk_hud_lyrics_t *out);
