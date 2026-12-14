/* 定义固件与界面共享的数据模型。有效标志用于区分缺失数据和数值零。 */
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

/* 代理任务状态。 */
typedef enum {
    DESK_HUD_IDLE, DESK_HUD_RUNNING, DESK_HUD_WAIT_INPUT, DESK_HUD_DONE
} desk_hud_ai_state_t;

/* JSON null maps to valid=false (or the corresponding *_valid flag). */
/* 本地显示时间及 Unix 时间戳。 */
typedef struct {
    char time[9], date[11];
    uint8_t weekday; /* Monday = 0 */
    uint64_t unix_time; /* JSON key: unix */
} desk_hud_clock_t;

/* 室外天气，stale 表示沿用旧观测。 */
typedef struct {
    char city[33], city_zh[33], condition[16], source[16];
    float temp_c, humidity_pct, low_c, high_c;
    bool valid, stale;
} desk_hud_weather_t;

/* 板载温湿度样本。 */
typedef struct {
    float temp_c, humidity_pct;
    bool valid;
    uint16_t pm25_ugm3;
    bool pm25_valid;
} desk_hud_indoor_t;

static inline const char *desk_hud_pm25_grade(uint16_t value)
{
    if (value <= 35) return "优";
    if (value <= 75) return "良";
    if (value <= 115) return "轻度";
    if (value <= 150) return "中度";
    return "重度";
}

/* 设备电量与联网状态。 */
typedef struct {
    uint8_t battery_pct;
    bool battery_charging;
    bool battery_valid, wifi_connected, wifi_valid;
} desk_hud_device_t;

/* 配网扫描、连接和保存阶段。 */
typedef enum {
    DESK_HUD_WIFI_IDLE, DESK_HUD_WIFI_SCANNING, DESK_HUD_WIFI_SCAN_READY,
    DESK_HUD_WIFI_SCAN_FAILED, DESK_HUD_WIFI_CONNECTING, DESK_HUD_WIFI_CONNECTED,
    DESK_HUD_WIFI_CONNECT_FAILED, DESK_HUD_WIFI_SAVE_FAILED,
} desk_hud_wifi_status_t;

/* 扫描到的接入点，RSSI 单位为 dBm。 */
typedef struct {
    char ssid[DESK_HUD_WIFI_SSID_BYTES + 1];
    int8_t rssi;
    bool secured;
} desk_hud_wifi_ap_t;

/* 当前配网状态与扫描结果。 */
typedef struct {
    desk_hud_wifi_status_t status;
    uint8_t count;
    desk_hud_wifi_ap_t aps[DESK_HUD_WIFI_MAX_APS];
} desk_hud_wifi_state_t;

/* 可发送的媒体遥控操作。 */
typedef enum {
    DESK_HUD_MUSIC_PREVIOUS, DESK_HUD_MUSIC_PLAY_PAUSE, DESK_HUD_MUSIC_NEXT,
    DESK_HUD_MUSIC_VOLUME_DOWN, DESK_HUD_MUSIC_VOLUME_UP,
} desk_hud_music_command_t;

/* 播放器状态及毫秒进度。 */
typedef struct {
    bool connected, playing;
    int64_t elapsed_ms, duration_ms;
    char title[DESK_HUD_MUSIC_METADATA_BYTES], artist[DESK_HUD_MUSIC_METADATA_BYTES];
    char live_lyric[DESK_HUD_MUSIC_METADATA_BYTES];
} desk_hud_music_state_t;

/* 每行按 ms 定位播放时间，offset 指向 text 内的字节位置。 */
typedef struct {
    uint16_t count;
    uint32_t ms[DESK_HUD_LYRICS_MAX_LINES];
    uint16_t offset[DESK_HUD_LYRICS_MAX_LINES];
    char text[DESK_HUD_LYRICS_BODY_CAPACITY];
} desk_hud_lyrics_t;

/* 单个代理的任务摘要。 */
typedef struct {
    desk_hud_ai_state_t state;
    char title[121], source[16];
    uint64_t updated_at;
} desk_hud_ai_agent_t;

/* 两个代理的状态快照。 */
typedef struct {
    desk_hud_ai_agent_t codex, antigravity;
} desk_hud_ai_status_t;

/* 统计时段内的用量与费用。 */
typedef struct {
    uint64_t tokens, codex_tokens, antigravity_tokens;
    double cost_usd;
    uint8_t codex_pct, antigravity_pct;
} desk_hud_usage_total_t;

/* 按日汇总的用量。 */
typedef struct {
    char date[11];
    uint64_t tokens;
} desk_hud_usage_day_t;

/* 日统计与月统计的数据来源。 */
typedef struct {
    char daily[8], monthly[8];
} desk_hud_usage_agent_source_t;

/* 五小时和周配额窗口。 */
typedef struct {
    bool h5_valid, week_valid;
    uint8_t h5_pct, week_pct;
    char h5_reset[8], week_reset[8];
} desk_hud_quota_agent_t;

/* 跨时段的用量、来源与配额。 */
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

/* 行情快照，has_book 表示存在盘口数据。 */
typedef struct {
    char symbol[13], source[16];
    float price, change_pct, points[DESK_HUD_POINTS_MAX];
    float bid, ask;
    uint64_t updated_at;
    uint8_t point_count;
    bool valid, stale, has_book;
} desk_hud_quote_t;

/* 单根蜡烛的开、高、低、收价格。 */
typedef struct {
    char t[6]; /* HH:MM */
    float o, h, l, c;
} desk_hud_kline_candle_t;

/* 同一标的与周期的蜡烛序列。 */
typedef struct {
    char symbol[8];
    bool stale;
    size_t count;
    char interval[4];
    desk_hud_kline_candle_t candles[DESK_HUD_KLINE_MAX_CANDLES];
} desk_hud_kline_t;

/* 主机资源指标，各项独立标记有效性。 */
typedef struct {
    float cpu_pct, mem_pct, mem_used_gb, mem_total_gb, disk_pct, disk_free_gb;
    uint64_t uptime_min;
    bool cpu_valid, mem_valid, disk_valid, uptime_valid;
} desk_hud_pc_stats_t;

#define DESK_HUD_EXT_IO_COUNT 4

/* 扩展排针的互斥工作模式。 */
typedef enum {
    DESK_HUD_IO_LOW, DESK_HUD_IO_HIGH, DESK_HUD_IO_ADC, DESK_HUD_IO_PWM
} desk_hud_io_mode_t;

/* 单个排针的输出设置和采样结果。 */
typedef struct {
    desk_hud_io_mode_t mode;
    uint8_t pwm_duty_pct;
    uint16_t adc_mv;
    bool adc_valid;
} desk_hud_ext_io_t;

static const uint8_t desk_hud_ext_pins[DESK_HUD_EXT_IO_COUNT] = {1, 2, 3, 17};

/* 界面一次更新所用的综合快照。 */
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
