#pragma once

#include "desk_hud_model.h"

typedef struct {
    desk_hud_weather_t weather;
    desk_hud_ai_status_t ai_status;
    desk_hud_usage_t ai_usage;
    desk_hud_quote_t market[DESK_HUD_MARKET_MAX];
    desk_hud_pc_stats_t pc;
    uint8_t market_count;
    bool online;
} desk_hud_bridge_data_t;

bool desk_hud_bridge_parse(const char *json, desk_hud_bridge_data_t *out);
bool desk_hud_bridge_parse_kline(const char *json, const char *symbol, desk_hud_kline_t *out);
bool desk_hud_bridge_parse_lyrics(const char *json, desk_hud_lyrics_t *out);
