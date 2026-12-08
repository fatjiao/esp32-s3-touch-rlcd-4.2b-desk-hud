#ifndef DESK_HUD_MODEL_H
#define DESK_HUD_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#define DESK_HUD_MARKET_MAX 8
#define DESK_HUD_POINTS_MAX 20
#define DESK_HUD_WEEK_DAYS 7

typedef enum {
    DESK_HUD_IDLE, DESK_HUD_RUNNING, DESK_HUD_WAIT_INPUT, DESK_HUD_DONE
} desk_hud_ai_state_t;

/* JSON null maps to valid=false (or the corresponding *_valid flag). */
typedef struct {
    char time[9], date[11];
    uint8_t weekday; /* Monday = 0 */
    uint64_t unix_time; /* JSON key: unix */
} desk_hud_clock_t;

typedef struct {
    char city[33], city_zh[33], condition[16], source[16];
    float temp_c, humidity_pct, low_c, high_c;
    bool valid, stale;
} desk_hud_weather_t;

typedef struct {
    float temp_c, humidity_pct;
    bool valid;
} desk_hud_indoor_t;

typedef struct {
    uint8_t battery_pct;
    bool battery_valid, wifi_connected, wifi_valid;
} desk_hud_device_t;

typedef struct {
    desk_hud_ai_state_t state;
    char title[121], source[16];
    uint64_t updated_at;
} desk_hud_ai_agent_t;

typedef struct {
    desk_hud_ai_agent_t codex, antigravity;
} desk_hud_ai_status_t;

typedef struct {
    uint64_t tokens, codex_tokens, antigravity_tokens;
    double cost_usd;
    uint8_t codex_pct, antigravity_pct;
} desk_hud_usage_total_t;

typedef struct {
    char date[11];
    uint64_t tokens;
} desk_hud_usage_day_t;

typedef struct {
    char daily[8], monthly[8];
} desk_hud_usage_agent_source_t;

typedef struct {
    desk_hud_usage_total_t today, month;
    desk_hud_usage_day_t week[DESK_HUD_WEEK_DAYS];
    struct {
        desk_hud_usage_agent_source_t codex, antigravity;
    } source;
} desk_hud_usage_t;

typedef struct {
    char symbol[13], source[16];
    float price, change_pct, points[DESK_HUD_POINTS_MAX];
    uint64_t updated_at;
    uint8_t point_count;
    bool valid, stale;
} desk_hud_quote_t;

typedef struct {
    desk_hud_clock_t clock;
    desk_hud_weather_t weather;
    desk_hud_indoor_t indoor;
    desk_hud_device_t device;
    desk_hud_ai_status_t ai_status;
    desk_hud_usage_t ai_usage;
    desk_hud_quote_t market[DESK_HUD_MARKET_MAX];
    uint8_t market_count;
    bool bridge_online;
} desk_hud_snapshot_t;

#endif
