#ifndef DESK_HUD_MODEL_H
#define DESK_HUD_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DESK_HUD_MARKET_MAX 8
#define DESK_HUD_POINTS_MAX 20
#define DESK_HUD_KLINE_MAX_CANDLES 84
#define DESK_HUD_WEEK_DAYS 7
#define DESK_HUD_WIFI_MAX_APS 8
#define DESK_HUD_WIFI_SSID_BYTES 32
#define DESK_HUD_WIFI_PASSWORD_BYTES 64
#define DESK_HUD_MUSIC_METADATA_BYTES 128
#define DESK_HUD_LYRICS_BODY_CAPACITY 8192
#define DESK_HUD_LYRICS_MAX_LINES 160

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
    bool battery_charging;
    bool battery_valid, wifi_connected, wifi_valid;
} desk_hud_device_t;

typedef enum {
    DESK_HUD_WIFI_IDLE, DESK_HUD_WIFI_SCANNING, DESK_HUD_WIFI_SCAN_READY,
    DESK_HUD_WIFI_SCAN_FAILED, DESK_HUD_WIFI_CONNECTING, DESK_HUD_WIFI_CONNECTED,
    DESK_HUD_WIFI_CONNECT_FAILED, DESK_HUD_WIFI_SAVE_FAILED,
} desk_hud_wifi_status_t;

typedef struct {
    char ssid[DESK_HUD_WIFI_SSID_BYTES + 1];
    int8_t rssi;
    bool secured;
} desk_hud_wifi_ap_t;

typedef struct {
    desk_hud_wifi_status_t status;
    uint8_t count;
    desk_hud_wifi_ap_t aps[DESK_HUD_WIFI_MAX_APS];
} desk_hud_wifi_state_t;

typedef enum {
    DESK_HUD_MUSIC_PREVIOUS, DESK_HUD_MUSIC_PLAY_PAUSE, DESK_HUD_MUSIC_NEXT,
    DESK_HUD_MUSIC_VOLUME_DOWN, DESK_HUD_MUSIC_VOLUME_UP,
} desk_hud_music_command_t;

typedef struct {
    bool connected, playing;
    int64_t elapsed_ms, duration_ms;
    char title[DESK_HUD_MUSIC_METADATA_BYTES], artist[DESK_HUD_MUSIC_METADATA_BYTES];
    char live_lyric[DESK_HUD_MUSIC_METADATA_BYTES];
} desk_hud_music_state_t;

typedef struct {
    uint16_t count;
    uint32_t ms[DESK_HUD_LYRICS_MAX_LINES];
    uint16_t offset[DESK_HUD_LYRICS_MAX_LINES];
    char text[DESK_HUD_LYRICS_BODY_CAPACITY];
} desk_hud_lyrics_t;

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
    bool h5_valid, week_valid;
    uint8_t h5_pct, week_pct;
    char h5_reset[8], week_reset[8];
} desk_hud_quota_agent_t;

typedef struct {
    desk_hud_usage_total_t today, week_total, month;
    desk_hud_usage_day_t week[DESK_HUD_WEEK_DAYS];
    struct {
        desk_hud_usage_agent_source_t codex, antigravity;
    } source;
    struct {
        desk_hud_quota_agent_t codex, antigravity;
    } quota;
} desk_hud_usage_t;

typedef struct {
    char symbol[13], source[16];
    float price, change_pct, points[DESK_HUD_POINTS_MAX];
    float bid, ask;
    uint64_t updated_at;
    uint8_t point_count;
    bool valid, stale, has_book;
} desk_hud_quote_t;

typedef struct {
    char t[6]; /* HH:MM */
    float o, h, l, c;
} desk_hud_kline_candle_t;

typedef struct {
    char symbol[8];
    bool stale;
    size_t count;
    char interval[4];
    desk_hud_kline_candle_t candles[DESK_HUD_KLINE_MAX_CANDLES];
} desk_hud_kline_t;

typedef struct {
    float cpu_pct, mem_pct, mem_used_gb, mem_total_gb, disk_pct, disk_free_gb;
    uint64_t uptime_min;
    bool cpu_valid, mem_valid, disk_valid, uptime_valid;
} desk_hud_pc_stats_t;

#define DESK_HUD_EXT_IO_COUNT 4

typedef enum {
    DESK_HUD_IO_LOW, DESK_HUD_IO_HIGH, DESK_HUD_IO_ADC, DESK_HUD_IO_PWM
} desk_hud_io_mode_t;

typedef struct {
    desk_hud_io_mode_t mode;
    uint8_t pwm_duty_pct;
    uint16_t adc_mv;
    bool adc_valid;
} desk_hud_ext_io_t;

static const uint8_t desk_hud_ext_pins[DESK_HUD_EXT_IO_COUNT] = {1, 2, 3, 17};

typedef struct {
    desk_hud_clock_t clock;
    desk_hud_weather_t weather;
    desk_hud_indoor_t indoor;
    desk_hud_device_t device;
    desk_hud_ai_status_t ai_status;
    desk_hud_usage_t ai_usage;
    desk_hud_quote_t market[DESK_HUD_MARKET_MAX];
    desk_hud_pc_stats_t pc;
    desk_hud_ext_io_t ext_io[DESK_HUD_EXT_IO_COUNT];
    uint8_t market_count;
    bool bridge_online;
} desk_hud_snapshot_t;

#endif
