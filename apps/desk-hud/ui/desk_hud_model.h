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
typedef enum {
    DESK_HUD_WIFI_POWER_ALWAYS = 0,
    DESK_HUD_WIFI_POWER_ONDEMAND = 1,
    DESK_HUD_WIFI_POWER_BLE_ONLY = 2,
} desk_hud_wifi_power_mode_t;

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
    /* 本地时分秒和日期文本，数组长度含结尾空字符。 */
    char time[9], date[11];
    /* 星期一为 0，星期日为 6。 */
    uint8_t weekday; /* Monday = 0 */
    /* Unix 时间戳，单位为秒，供分钟变化判断。 */
    uint64_t unix_time; /* JSON key: unix */
} desk_hud_clock_t;

/* 室外天气，stale 表示沿用旧观测。 */
typedef struct {
    /* 城市名、中文城市名、天气描述及数据来源分别独立存储。 */
    char city[33], city_zh[33], condition[16], source[16];
    /* 当前、最低及最高温使用摄氏度，相对湿度使用百分比。 */
    float temp_c, humidity_pct, low_c, high_c;
    /* valid 指示数据可显示；stale 指示沿用缓存观测。 */
    bool valid, stale;
} desk_hud_weather_t;

/* 板载温湿度样本。 */
typedef struct {
    /* 室内温度为摄氏度，相对湿度为百分比，读取前检查 valid。 */
    float temp_c, humidity_pct;
    /* 本次温湿度读取成功时为真；失败时数值字段不能用于显示。 */
    bool valid;
} desk_hud_indoor_t;

/* 设备电量与联网状态。 */
typedef struct {
    /* 滤波后的电池端电压，单位为毫伏，已折算分压比。 */
    uint16_t battery_mv;
    /* USB Serial/JTAG 主机连接状态，界面和省电判断共用。 */
    bool usb_connected;
    /* 按电压曲线估算的剩余电量，范围 0–100%。 */
    uint8_t battery_pct;
    /* 由电压趋势估计的充电状态，板上没有独立充电检测引脚。 */
    bool battery_charging;
    /* 当前是否采用低频刷新及采样周期。 */
    bool eco_mode;
    /* 电池样本有效、Wi-Fi 已连接及 Wi-Fi 状态有效分别独立表示。 */
    bool ble_connected, wifi_sleeping;
    desk_hud_wifi_power_mode_t wifi_power_mode;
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
    /* SSID 最多 32 字节，额外一字节保存字符串终止符。 */
    char ssid[DESK_HUD_WIFI_SSID_BYTES + 1];
    /* 接收信号强度，单位 dBm，数值越接近零通常信号越强。 */
    int8_t rssi;
    /* 标识接入点是否启用安全认证。 */
    bool secured;
} desk_hud_wifi_ap_t;

/* 当前配网状态与扫描结果。 */
typedef struct {
    /* 当前扫描、试连或保存阶段，供配网弹窗选择提示。 */
    desk_hud_wifi_status_t status;
    /* 扫描列表内有效接入点数量，最多 8 个。 */
    uint8_t count;
    /* 扫描条目按有效数量遍历。 */
    desk_hud_wifi_ap_t aps[DESK_HUD_WIFI_MAX_APS];
} desk_hud_wifi_state_t;

/* 可发送的媒体遥控操作。 */
typedef enum {
    DESK_HUD_MUSIC_PREVIOUS, DESK_HUD_MUSIC_PLAY_PAUSE, DESK_HUD_MUSIC_NEXT,
    DESK_HUD_MUSIC_VOLUME_DOWN, DESK_HUD_MUSIC_VOLUME_UP,
} desk_hud_music_command_t;

/* 播放器状态及毫秒进度。 */
typedef struct {
    /* 媒体连接和播放状态分开表示，已连接的播放器也可暂停。 */
    bool connected, playing;
    /* 播放位置与曲目总时长，均为毫秒。 */
    int64_t elapsed_ms, duration_ms;
    /* 曲名和艺人采用独立定长缓冲，容量按字节计。 */
    char title[DESK_HUD_MUSIC_METADATA_BYTES], artist[DESK_HUD_MUSIC_METADATA_BYTES];
    /* 播放器通过蓝牙元数据传来的当前歌词。 */
    char live_lyric[DESK_HUD_MUSIC_METADATA_BYTES];
} desk_hud_music_state_t;

/* 每行按 ms 定位播放时间，offset 指向 text 内的字节位置。 */
typedef struct {
    /* 有效歌词行数，范围 0–160。 */
    uint16_t count;
    /* 各行开始播放的毫秒位置，按非降序排列。 */
    uint32_t ms[DESK_HUD_LYRICS_MAX_LINES];
    /* 与时间数组一一对应，按字节定位正文池中的行首。 */
    uint16_t offset[DESK_HUD_LYRICS_MAX_LINES];
    /* 连续存放以空字符结束的各行，最大容量 8192 字节。 */
    char text[DESK_HUD_LYRICS_BODY_CAPACITY];
} desk_hud_lyrics_t;

/* 单个代理的任务摘要。 */
typedef struct {
    /* 代理当前为空闲、运行、等待输入或完成。 */
    desk_hud_ai_state_t state;
    /* 任务标题和状态来源，各自预留终止符。 */
    char title[121], source[16];
    /* 来源提供的更新时间戳，用于标注数据时间。 */
    uint64_t updated_at;
} desk_hud_ai_agent_t;

/* 两个代理的状态快照。 */
typedef struct {
    /* 两代理分别维护任务状态与标题。 */
    desk_hud_ai_agent_t codex, antigravity;
} desk_hud_ai_status_t;

/* 统计时段内的用量与费用。 */
typedef struct {
    /* 本时段总 token 数及两代理各自的用量。 */
    uint64_t tokens, codex_tokens, antigravity_tokens;
    /* 本时段估算费用，单位为美元。 */
    double cost_usd;
    /* 两代理各自的用量占比，单位为百分比。 */
    uint8_t codex_pct, antigravity_pct;
} desk_hud_usage_total_t;

/* 按日汇总的用量。 */
typedef struct {
    /* 日汇总的日期，含字符串终止符。 */
    char date[11];
    /* 当天统计的 token 总数。 */
    uint64_t tokens;
} desk_hud_usage_day_t;

/* 日统计与月统计的数据来源。 */
typedef struct {
    /* 日统计与月统计分别记录来源标识。 */
    char daily[8], monthly[8];
} desk_hud_usage_agent_source_t;

/* 五小时和周配额窗口。 */
typedef struct {
    /* 两个窗口独立标记有效性，零配额仍可为有效读数。 */
    bool h5_valid, week_valid;
    /* 五小时及周窗口的百分比，各自配合有效标志使用。 */
    uint8_t h5_pct, week_pct;
    /* 两个统计窗口各自的重置时间文本。 */
    char h5_reset[8], week_reset[8];
} desk_hud_quota_agent_t;

/* 跨时段的用量、来源与配额。 */
typedef struct {
    /* 今日、本周累计及本月汇总，共用相同计量单位。 */
    desk_hud_usage_total_t today, week_total, month;
    /* 七个按日条目，供周趋势图逐日绘制。 */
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
    /* 报价标的及行情来源的文本标识。 */
    char symbol[13], source[16];
    /* 当前价格、百分比涨跌与最多 20 个趋势采样点。 */
    float price, change_pct, points[DESK_HUD_POINTS_MAX];
    /* 买价与卖价，仅在 has_book 为真时使用。 */
    float bid, ask;
    /* 来源提供的更新时间戳，用于标注数据时间。 */
    uint64_t updated_at;
    /* 走势数组实际有效点数，最多 20。 */
    uint8_t point_count;
    /* 依次标记报价可用、沿用旧数据及存在盘口。 */
    bool valid, stale, has_book;
} desk_hud_quote_t;

/* 单根蜡烛的开、高、低、收价格。 */
typedef struct {
    /* 五字符横轴标签，分时为 HH:MM，日线为 MM-DD。 */
    char t[6]; /* HH:MM */
    /* 依次为开、高、低、收，影线取高低，实体取开收。 */
    float o, h, l, c;
} desk_hud_kline_candle_t;

/* 同一标的与周期的蜡烛序列。 */
typedef struct {
    /* 整组蜡烛对应的标的，用于匹配当前弹窗。 */
    char symbol[8];
    /* 为真表示响应使用缓存行情。 */
    bool stale;
    /* 本序列有效蜡烛数，容量上限 84。 */
    size_t count;
    /* 桥接周期标识，支持 5m 和 1d。 */
    char interval[4];
    /* 源序列最多保存 84 根，界面从中选择 42 根以内的窗口。 */
    desk_hud_kline_candle_t candles[DESK_HUD_KLINE_MAX_CANDLES];
} desk_hud_kline_t;

/* 主机资源指标，各项独立标记有效性。 */
typedef struct {
    /* CPU、内存和磁盘用量以百分比表示，内存用量及容量、磁盘剩余量以 GB 表示。 */
    float cpu_pct, mem_pct, mem_used_gb, mem_total_gb, disk_pct, disk_free_gb;
    /* 主机连续运行时长，单位为分钟。 */
    uint64_t uptime_min;
    /* 各类主机指标独立标记可用性。 */
    bool cpu_valid, mem_valid, disk_valid, uptime_valid;
} desk_hud_pc_stats_t;

/* 匿名联合共享主机指标布局，解析和绘图均使用 host 视图。 */
typedef struct {
    union {
        desk_hud_pc_stats_t host;
        struct {
            float cpu_pct, mem_pct, mem_used_gb, mem_total_gb, disk_pct, disk_free_gb;
            uint64_t uptime_min;
            bool cpu_valid, mem_valid, disk_valid, uptime_valid;
        };
    };
    float load_1m;
    char summary[48];
    bool load_valid, valid, stale, all_ok;
} desk_hud_server_stats_t;

#define DESK_HUD_EXT_IO_COUNT 6

/* 扩展排针的互斥工作模式。 */
typedef enum {
    DESK_HUD_IO_LOW, DESK_HUD_IO_HIGH, DESK_HUD_IO_ADC, DESK_HUD_IO_PWM
} desk_hud_io_mode_t;

/* 单个排针的输出设置和采样结果。 */
typedef struct {
    /* 该排针当前的互斥模式，决定后续字段的解释。 */
    desk_hud_io_mode_t mode;
    /* PWM 模式支持 25%、50%、75% 三档占空比。 */
    uint8_t pwm_duty_pct;
    /* 经通道校准的引脚电压，单位毫伏。 */
    uint16_t adc_mv;
    /* 本通道采样及校准转换均成功时才可显示 adc_mv。 */
    bool adc_valid;
} desk_hud_ext_io_t;

static const uint8_t desk_hud_ext_pins[DESK_HUD_EXT_IO_COUNT] = {1, 2, 3, 17, 43, 44};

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
    desk_hud_server_stats_t server;
    desk_hud_ext_io_t ext_io[DESK_HUD_EXT_IO_COUNT];
    /* 行情数组中可遍历的有效条目数，最多 8 项。 */
    uint8_t market_count;
    /* 桥接服务可达状态，与 Wi-Fi 链路状态分别维护。 */
    bool bridge_online;
} desk_hud_snapshot_t;

#endif
