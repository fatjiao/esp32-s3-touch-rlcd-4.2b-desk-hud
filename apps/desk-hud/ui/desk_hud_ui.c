/* 在 ST7305 单色屏上组织 LVGL 页面，处理行情拖动、配网和媒体控制。 */
#include "desk_hud_ui.h"
#include "desk_hud_font_clock.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define HUD_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define HUD_EXT_BSS
#endif

LV_FONT_DECLARE(desk_hud_font_cn_14);
#ifndef DESK_HUD_FONT_CN
#define DESK_HUD_FONT_CN (&desk_hud_font_cn_14)
#endif

#ifndef DESK_HUD_FONT_CLOCK
#define DESK_HUD_FONT_CLOCK (&desk_hud_font_clock_52)
#endif

#define PAGE_COUNT 7
#define MUSIC_PAGE (PAGE_COUNT - 1)
#define KLINE_PLOT_WIDTH 316
#define KLINE_PLOT_HEIGHT 184
/* Indexed palette: transparent, white outline, black bolt, unused. */
static const uint8_t charging_pixels[] = {
    0,0,0,0, 255,255,255,255, 0,0,0,255, 0,0,0,0,
    0x00, 0x04,
    0x00, 0x19,
    0x00, 0x69,
    0x01, 0xa4,
    0x06, 0x94,
    0x1a, 0xa9,
    0x6a, 0xa4,
    0x15, 0xa4,
    0x06, 0x90,
    0x1a, 0x40,
    0x19, 0x00,
    0x04, 0x00,
};
static const lv_image_dsc_t charging_icon = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I2,
                .w = 8, .h = 12, .stride = 2 },
    .data_size = sizeof(charging_pixels), .data = charging_pixels,
};

static const uint8_t wifi_signal_pixels[] = {
    0,0,0,0, 0,0,0,255, 0,0,0,0, 0,0,0,0,
    0x00, 0x55, 0x55, 0x55, 0x00,
    0x05, 0x54, 0x00, 0x15, 0x50,
    0x15, 0x00, 0x00, 0x00, 0x54,
    0x54, 0x01, 0x55, 0x40, 0x15,
    0x10, 0x15, 0x55, 0x54, 0x04,
    0x00, 0x55, 0x00, 0x55, 0x00,
    0x01, 0x50, 0x00, 0x05, 0x40,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x55, 0x40, 0x00,
    0x00, 0x05, 0x55, 0x50, 0x00,
    0x00, 0x01, 0x00, 0x40, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x14, 0x00, 0x00,
    0x00, 0x00, 0x14, 0x00, 0x00,
};
static const lv_image_dsc_t wifi_signal_icon = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I2, .w = 20, .h = 14, .stride = 5 },
    .data_size = sizeof(wifi_signal_pixels), .data = wifi_signal_pixels,
};

static const uint8_t wifi_alert_pixels[] = {
    0,0,0,0, 0,0,0,255, 0,0,0,0, 0,0,0,0,
    0x54,
    0x54,
    0x54,
    0x54,
    0x54,
    0x54,
    0x54,
    0x54,
    0x54,
    0x54,
    0x00,
    0x00,
    0x54,
    0x54,
};
static const lv_image_dsc_t wifi_alert_icon = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I2, .w = 4, .h = 14, .stride = 1 },
    .data_size = sizeof(wifi_alert_pixels), .data = wifi_alert_pixels,
};

static const uint8_t bt_signal_pixels[] = {
    0,0,0,0, 0,0,0,255, 0,0,0,0, 0,0,0,0,
    0x00, 0x14, 0x00,
    0x00, 0x15, 0x00,
    0x00, 0x11, 0x40,
    0x14, 0x10, 0x50,
    0x05, 0x10, 0x50,
    0x01, 0x51, 0x40,
    0x00, 0x55, 0x00,
    0x00, 0x55, 0x00,
    0x01, 0x51, 0x40,
    0x05, 0x10, 0x50,
    0x14, 0x10, 0x50,
    0x00, 0x11, 0x40,
    0x00, 0x15, 0x00,
    0x00, 0x14, 0x00,
};
static const lv_image_dsc_t bt_signal_icon = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I2, .w = 12, .h = 14, .stride = 3 },
    .data_size = sizeof(bt_signal_pixels), .data = bt_signal_pixels,
};

#define BATTERY_FILL_WIDTH 22
#define QUOTA_SEGMENT_COUNT 10
#define USAGE_SHARE_WIDTH 144
#define USAGE_CHART_HEIGHT 64
#define USAGE_CHART_BASELINE 91
#define MUSIC_PROGRESS_WIDTH 104
#define WIFI_ROW_HEIGHT 34

typedef struct {
    lv_obj_t *reset, *percent, *segments[QUOTA_SEGMENT_COUNT];
} quota_window_t;

static const char *const pages[] = {"首页", "AI", "用量", "行情", "电脑", "IO", "音乐"};
static const uint8_t nav_bits[7][60] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x03, 0xfc, 0x00, 0x03, 0xfc, 0x00, 0x0f, 0x0f, 0x00, 0x0f, 0x0f, 0x00, 0x3c, 0x03, 0xc0, 0x3c, 0x03, 0xc0, 0x0f, 0xff, 0x00, 0x0f, 0xff, 0x00, 0x0f, 0x0f, 0x00, 0x0f, 0x0f, 0x00, 0x0f, 0x0f, 0x00, 0x0f, 0x0f, 0x00, 0x0f, 0x0f, 0x00, 0x0f, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x0f, 0xff, 0x00, 0x0f, 0xff, 0x00, 0x3c, 0x03, 0xc0, 0x3c, 0x03, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0x03, 0xc0, 0x3c, 0x03, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x0f, 0xff, 0x00, 0x0f, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xc0, 0x00, 0x03, 0xc0, 0x00, 0x03, 0xc0, 0x00, 0x03, 0xc0, 0x00, 0xf3, 0xc0, 0x00, 0xf3, 0xc0, 0x00, 0xf3, 0xc0, 0x00, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3f, 0xc0, 0x00, 0x3f, 0xc0, 0x00, 0x03, 0xc0, 0x00, 0x03, 0xc0, 0x00, 0x0f, 0xc0, 0x00, 0x0f, 0xc0, 0x03, 0x3c, 0xc0, 0x03, 0x3c, 0xc0, 0x0f, 0xf0, 0x00, 0x0f, 0xf0, 0x00, 0x3c, 0xc0, 0x00, 0x3c, 0xc0, 0x00, 0x30, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3f, 0xff, 0xc0, 0x3f, 0xff, 0xc0, 0x30, 0x00, 0xc0, 0x30, 0x00, 0xc0, 0x30, 0x00, 0xc0, 0x30, 0x00, 0xc0, 0x30, 0x00, 0xc0, 0x30, 0x00, 0xc0, 0x3f, 0xff, 0xc0, 0x3f, 0xff, 0xc0, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x03, 0xfc, 0x00, 0x03, 0xfc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x30, 0x00, 0x03, 0x30, 0x00, 0x0f, 0xff, 0x00, 0x0f, 0xff, 0x00, 0x3c, 0x03, 0xc0, 0x3c, 0x03, 0xc0, 0x0c, 0xf3, 0x00, 0x0c, 0xf3, 0x00, 0x3c, 0xf3, 0xc0, 0x3c, 0xf3, 0xc0, 0x0c, 0x03, 0x00, 0x0c, 0x03, 0x00, 0x0f, 0xff, 0x00, 0x0f, 0xff, 0x00, 0x00, 0xcc, 0x00, 0x00, 0xcc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xff, 0xc0, 0x03, 0xff, 0xc0, 0x03, 0x00, 0xc0, 0x03, 0x00, 0xc0, 0x03, 0xff, 0xc0, 0x03, 0xff, 0xc0, 0x03, 0x00, 0xc0, 0x03, 0x00, 0xc0, 0x03, 0x00, 0xc0, 0x03, 0x00, 0xc0, 0x0f, 0x0f, 0xc0, 0x0f, 0x0f, 0xc0, 0x3f, 0x0f, 0xc0, 0x3f, 0x0f, 0xc0, 0x3c, 0x0f, 0x00, 0x3c, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}
};
static uint8_t nav_pixels[7][2][68];
static lv_image_dsc_t nav_images[7][2];
static const char *const weekdays[] = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"};

#define HALFTONE_ROW_PAIR 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, \
                          0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22
#define HALFTONE_EIGHT_ROWS HALFTONE_ROW_PAIR, HALFTONE_ROW_PAIR, HALFTONE_ROW_PAIR, HALFTONE_ROW_PAIR

static const uint8_t halftone_pixels[] = {
    0xff, 0xff, 0xff, 0xff,  /* BGRA palette entry 0: opaque white */
    0x00, 0x00, 0x00, 0xff,  /* BGRA palette entry 1: opaque black */
    HALFTONE_EIGHT_ROWS, HALFTONE_EIGHT_ROWS, HALFTONE_EIGHT_ROWS, HALFTONE_EIGHT_ROWS,
    HALFTONE_EIGHT_ROWS, HALFTONE_EIGHT_ROWS, HALFTONE_EIGHT_ROWS, HALFTONE_EIGHT_ROWS,
};

static const lv_image_dsc_t halftone_image = {
    .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I1, .w = 64, .h = 64, .stride = 8},
    .data_size = sizeof(halftone_pixels),
    .data = halftone_pixels,
};

static HUD_EXT_BSS struct {
    lv_obj_t *root, *view, *tiles[PAGE_COUNT], *nav[PAGE_COUNT], *page_tag, *pill, *bt, *bt_alert, *wifi, *wifi_alert;
    lv_obj_t *battery, *battery_fill, *battery_bolt;
    lv_obj_t *clock, *seconds, *date, *weekday, *home_system;
    lv_obj_t *outdoor_title, *outdoor_temp, *outdoor_condition, *outdoor_cache;
    lv_obj_t *outdoor_range, *outdoor_humidity, *indoor_temp, *indoor_humidity;
    lv_obj_t *home_ai_state[2], *home_quote_symbol[2], *home_quote_change[2];
    lv_obj_t *cards[2], *ai_names[2], *ai_states[2], *titles[2], *updates[2], *bridge;
    lv_obj_t *bridge_sync;
    lv_obj_t *quota_view, *token_view, *usage_tabs[2], *quota_today;
    uint8_t quota_period;
    lv_obj_t *quota_period_btns[3];
    quota_window_t quota_windows[2][2];
    lv_obj_t *usage_period, *usage_tokens, *usage_cost;
    lv_obj_t *usage_share[2], *usage_share_fill[2];
    lv_obj_t *usage_bars[DESK_HUD_WEEK_DAYS], *usage_dates[DESK_HUD_WEEK_DAYS];
    lv_obj_t *rows[DESK_HUD_MARKET_MAX], *symbols[DESK_HUD_MARKET_MAX];
    lv_obj_t *prices[DESK_HUD_MARKET_MAX], *changes[DESK_HUD_MARKET_MAX];
    lv_obj_t *overlay, *detail_title, *detail_price, *detail_range, *detail_status;
    lv_obj_t *plot, *first_time, *last_time;
    desk_hud_kline_t chart;
    int start;
    bool daily;
    lv_obj_t *axis[3], *mid_time, *window, *period[2];
    /* 每个可见槽各用一个影线和一个实体对象，窗口平移时复用这 42 对对象。 */
    lv_obj_t *wicks[42], *bodies[42];
    bool server_tab;
    lv_obj_t *pc_tabs[2], *pc_title[3], *pc_footer, *pc_summary;
    lv_obj_t *pc_value[3], *pc_fill[3], *uptime;
    /* 值标签显示电池读数，状态标签显示电源状态，两者位于排针行上方。 */
    /* 同页切换控制列表与排针图，保留各路控制状态。 */
    lv_obj_t *io_ctrl_view, *io_map_view, *io_view_btn;
    lv_obj_t *io_battery_val, *io_battery_state;
    lv_obj_t *io_buttons[DESK_HUD_EXT_IO_COUNT][4], *io_readings[DESK_HUD_EXT_IO_COUNT];
    lv_obj_t *wifi_overlay, *wifi_list, *wifi_status, *wifi_entry, *wifi_ssid, *password, *keyboard;
    desk_hud_wifi_power_cb_t power_cb;
    lv_obj_t *mode_label, *wifi_scan, *wifi_connect;
    lv_obj_t *wifi_rows[DESK_HUD_WIFI_MAX_APS], *wifi_names[DESK_HUD_WIFI_MAX_APS];
    lv_obj_t *wifi_signal[DESK_HUD_WIFI_MAX_APS];
    /* 曲目信息与三行歌词独立持有控件，播放位置变化时可原位更新。 */
    lv_obj_t *music_title, *music_artist, *music_status, *music_progress, *music_lines[3];
    lv_obj_t *music_needle, *music_time, *music_play_caption;
    desk_hud_ext_io_cb_t io_callback;
    desk_hud_kline_request_cb_t kline_callback;
    desk_hud_wifi_scan_cb_t wifi_scan_callback;
    desk_hud_wifi_connect_cb_t wifi_connect_callback;
    desk_hud_music_command_cb_t music_callback;
    desk_hud_snapshot_t data;
    desk_hud_wifi_state_t wifi_data;
    desk_hud_wifi_ap_t wifi_selected;
    desk_hud_music_state_t music_data;
    char detail_symbol[13];
    uint8_t page;
    bool month, lyrics_loading;
} ui;

static HUD_EXT_BSS desk_hud_lyrics_t music_lyrics;

/* 反转黑白样式。 */
static void invert(lv_obj_t *obj, bool inverted)
{
    lv_obj_set_style_bg_color(obj, inverted ? lv_color_black() : lv_color_white(), 0);
    lv_obj_set_style_text_color(obj, inverted ? lv_color_white() : lv_color_black(), 0);
}

/* 处理页面滑动手势。 */
static void page_gesture(lv_event_t *event)
{
    (void)event;
    if (!lv_obj_has_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN) ||
        !lv_obj_has_flag(ui.wifi_overlay, LV_OBJ_FLAG_HIDDEN)) return;

    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir != LV_DIR_TOP && dir != LV_DIR_BOTTOM) return;
    lv_indev_wait_release(indev);
    if (dir == LV_DIR_TOP && ui.page + 1 < PAGE_COUNT) desk_hud_ui_set_page(ui.page + 1);
    if (dir == LV_DIR_BOTTOM && ui.page > 0) desk_hud_ui_set_page(ui.page - 1);
}

/* 用重复的 64×64 黑白网点表现明暗层次，适配单色像素。 */
/* 用黑白网点覆盖率模拟灰阶。 */
static void set_halftone(lv_obj_t *obj)
{
    lv_obj_set_style_bg_image_src(obj, &halftone_image, 0);
    lv_obj_set_style_bg_image_tiled(obj, true, 0);
}

/* 创建按像素定位的容器。 */
static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int border)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(obj, lv_color_black(), 0);
    lv_obj_set_style_border_width(obj, border, 0);
    lv_obj_set_style_border_post(obj, true, 0);
    invert(obj, false);
    return obj;
}

/* 创建定宽文字标签。 */
static lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, const char *text)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, w);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    lv_label_set_text(obj, text);
    return obj;
}

/* 绑定点击事件。 */
static void click(lv_obj_t *obj, lv_event_cb_t callback, uintptr_t value)
{
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(obj, callback, LV_EVENT_CLICKED, (void *)value);
}

/* 切换控件可见性。 */
static void hide(lv_obj_t *obj, bool hidden)
{
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

/* 将按钮与其标题和点击回调关联。 */
static lv_obj_t *action(lv_obj_t *parent, int x, int y, int w, int h, const char *text,
                        lv_event_cb_t callback, uintptr_t value)
{
    lv_obj_t *button = box(parent, x, y, w, h, 1);
    lv_obj_t *caption = label(button, 2, (h - 16) / 2, w - 4, text);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    click(button, callback, value);
    return button;
}

static void set_text(lv_obj_t *obj, const char *text)
{
    if (strcmp(lv_label_get_text(obj), text) != 0) lv_label_set_text(obj, text);
}

static const char *state_name(desk_hud_ai_state_t state)
{
    switch (state) {
        case DESK_HUD_RUNNING: return "运行中";
        case DESK_HUD_WAIT_INPUT: return "待确认";
        case DESK_HUD_DONE: return "已完成";
        default: return "空闲";
    }
}

/* 判断代理是否处于活动状态。 */
static bool active(desk_hud_ai_state_t state)
{
    return state == DESK_HUD_RUNNING || state == DESK_HUD_WAIT_INPUT;
}

static void title_text(lv_obj_t *obj, const char *title)
{
#ifdef DESK_HUD_FONT_CN
    lv_label_set_text(obj, title);
#else
    char ascii[121];
    size_t out = 0;
    for (size_t i = 0; title[i] && out < sizeof(ascii) - 1; i++) {
        unsigned char ch = (unsigned char)title[i];
        if (ch < 128) ascii[out++] = (char)ch;
        else if ((ch & 0xc0) != 0x80) ascii[out++] = '?';
    }
    ascii[out] = '\0';
    lv_label_set_text(obj, ascii);
#endif
}

static const char *home_weather_condition(const char *condition)
{
    static const struct { const char *code, *name; } conditions[] = {
        {"Clear", "晴"}, {"Cloudy", "多云"}, {"Fog", "雾"},
        {"Snow", "雪"}, {"Storm", "雷雨"}, {"Rain", "雨"},
    };
    for (unsigned i = 0; i < sizeof(conditions) / sizeof(conditions[0]); i++) {
        if (strcmp(condition, conditions[i].code) == 0) return conditions[i].name;
    }
    return condition[0] ? condition : "--";
}

/* 更新首页页面控件。 */
static void render_home(void)
{
    const desk_hud_snapshot_t *d = &ui.data;
    const char *time = strlen(d->clock.time) == 8 ? d->clock.time : "--:--:--";
    char text[64];
    snprintf(text, sizeof(text), "%.5s", time);
    set_text(ui.clock, text);
    hide(ui.seconds, d->device.eco_mode);
    if (!d->device.eco_mode) set_text(ui.seconds, time + 5);
    set_text(ui.date, d->clock.date[0] ? d->clock.date : "---- -- --");
    set_text(ui.weekday, d->clock.date[0] && d->clock.weekday < 7 ? weekdays[d->clock.weekday] : "--");

    if (d->pc.cpu_valid || d->pc.mem_valid) {
        char cpu[8] = "--", mem[8] = "--";
        if (d->pc.cpu_valid) snprintf(cpu, sizeof(cpu), "%.0f%%", d->pc.cpu_pct);
        if (d->pc.mem_valid) snprintf(mem, sizeof(mem), "%.0f%%", d->pc.mem_pct);
        snprintf(text, sizeof(text), "CPU %s  MEM %s", cpu, mem);
        set_text(ui.home_system, text);
    } else set_text(ui.home_system, d->bridge_online ? "PC 桥接在线" : "PC 桥接离线");

    const desk_hud_weather_t *weather = &d->weather;
    const char *city = weather->city_zh[0] ? weather->city_zh : weather->city;
    snprintf(text, sizeof(text), "室外%s%s", city[0] ? " · " : "", city);
    set_text(ui.outdoor_title, text);
    if (weather->valid) {
        snprintf(text, sizeof(text), "%.1f°", weather->temp_c);
        set_text(ui.outdoor_temp, text);
        set_text(ui.outdoor_condition, home_weather_condition(weather->condition));
        snprintf(text, sizeof(text), "%.0f~%.0f°", weather->low_c, weather->high_c);
        set_text(ui.outdoor_range, text);
        snprintf(text, sizeof(text), "湿%.0f%%", weather->humidity_pct);
        set_text(ui.outdoor_humidity, text);
    } else {
        set_text(ui.outdoor_temp, "--°");
        set_text(ui.outdoor_condition, "无数据");
        set_text(ui.outdoor_range, "--~--°");
        set_text(ui.outdoor_humidity, "湿--%");
    }
    set_text(ui.outdoor_cache, weather->valid && weather->stale ? "缓存" : "");

    if (d->indoor.valid) {
        snprintf(text, sizeof(text), "%.1f°", d->indoor.temp_c);
        set_text(ui.indoor_temp, text);
        snprintf(text, sizeof(text), "%.0f%%", d->indoor.humidity_pct);
        set_text(ui.indoor_humidity, text);
    } else {
        set_text(ui.indoor_temp, "--°");
        set_text(ui.indoor_humidity, "--%");
    }


    set_text(ui.home_ai_state[0], state_name(d->ai_status.codex.state));
    set_text(ui.home_ai_state[1], state_name(d->ai_status.antigravity.state));
    unsigned shown = 0;
    for (unsigned pass = 0; pass < 2 && shown < 2; pass++) {
        for (unsigned i = 0; i < d->market_count && i < DESK_HUD_MARKET_MAX && shown < 2; i++) {
            const desk_hud_quote_t *q = &d->market[i];
            if (!q->valid || q->stale != (pass == 1)) continue;
            set_text(ui.home_quote_symbol[shown], q->symbol);
            snprintf(text, sizeof(text), "%+.2f%%%s", q->change_pct, q->stale ? " *" : "");
            set_text(ui.home_quote_change[shown], text);
            shown++;
        }
    }
    for (unsigned i = shown; i < 2; i++) {
        set_text(ui.home_quote_symbol[i], i == 0 ? "等待桥接数据" : "");
        set_text(ui.home_quote_change[i], "");
    }
}

/* 更新代理状态页面控件。 */
static void render_ai(void)
{
    const desk_hud_snapshot_t *d = &ui.data;
    const desk_hud_ai_agent_t *agents[] = {&d->ai_status.codex, &d->ai_status.antigravity};
    unsigned lead = agents[1]->state == DESK_HUD_WAIT_INPUT ||
                    (!active(agents[0]->state) && agents[1]->state != DESK_HUD_IDLE);
    const char *names[] = {"CODEX", "AGY"};
    for (unsigned i = 0; i < 2; i++) {
        const desk_hud_ai_agent_t *agent = agents[i];
        bool highlighted = active(agent->state);
        invert(ui.cards[i], highlighted);
        lv_color_t text_color = highlighted ? lv_color_white() : lv_color_black();
        lv_obj_set_style_text_color(ui.ai_names[i], text_color, 0);
        lv_obj_set_style_border_color(ui.ai_states[i], text_color, 0);
        lv_obj_set_style_text_color(ui.ai_states[i], text_color, 0);
        lv_obj_set_style_text_color(ui.titles[i], text_color, 0);
        lv_obj_set_style_text_color(ui.updates[i], text_color, 0);
        lv_label_set_text(ui.ai_states[i], state_name(agent->state));
        title_text(ui.titles[i], agent->title[0] ? agent->title : "暂无进行中的任务");
        uint64_t age = d->clock.unix_time > agent->updated_at ? d->clock.unix_time - agent->updated_at : 0;
        if (agent->updated_at) {
            lv_label_set_text_fmt(ui.updates[i], "%" PRIu64 "秒前更新  %s", age, agent->source);
        } else lv_label_set_text(ui.updates[i], "--");
    }
    lv_label_set_text_fmt(ui.pill, "%s %s", names[lead], state_name(agents[lead]->state));
    invert(ui.pill, active(agents[lead]->state));
    lv_label_set_text(ui.bridge_sync, d->bridge_online ? "???" : "????");
    lv_label_set_text(ui.bridge, d->bridge_online ? "PC 桥接：在线" : "PC 桥接：离线");
}

/* 更新配额窗口页面控件。 */
static void render_quota_window(quota_window_t *window, bool valid, unsigned percent, const char *reset)
{
    if (percent > 100) percent = 100;
    char value[5] = "--";
    if (valid) snprintf(value, sizeof(value), "%u%%", percent);
    set_text(window->percent, value);
    set_text(window->reset, reset);
    unsigned filled = valid ? percent * QUOTA_SEGMENT_COUNT / 100 : 0;
    for (unsigned i = 0; i < QUOTA_SEGMENT_COUNT; i++) {
        lv_obj_t *segment = window->segments[i];
        lv_color_t color = i < filled ? lv_color_black() : lv_color_white();
        if (!lv_color_eq(lv_obj_get_style_bg_color(segment, LV_PART_MAIN), color)) {
            lv_obj_set_style_bg_color(segment, color, 0);
            lv_obj_set_style_bg_image_opa(segment, i < filled ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        }
    }
}

static void format_tokens(char *text, size_t size, uint64_t tokens, const char *unit)
{
    if (tokens >= 1000000000) {
        snprintf(text, size, "%.3gB %s", (double)tokens / 1000000000, unit);
    } else if (tokens >= 1000000) {
        int decimals = tokens < 100000000 && tokens % 1000000 != 0 ? 1 : 0;
        snprintf(text, size, "%.*fM %s", decimals, (double)tokens / 1000000, unit);
    } else {
        snprintf(text, size, "%" PRIu64 " %s", tokens, unit);
    }
}

static bool has_daily_usage_source(const char *source)
{
    return source[0] && strcmp(source, "missing") != 0;
}

/* 更新当日配额页面控件。 */
static void render_quota_today(const desk_hud_usage_t *usage)
{
    const desk_hud_usage_total_t *periods[] = {&usage->today, &usage->week_total, &usage->month};
    const desk_hud_usage_total_t *total = periods[ui.quota_period];
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *btn = ui.quota_period_btns[i];
        bool selected = ui.quota_period == i;
        lv_obj_set_style_bg_color(btn, selected ? lv_color_black() : lv_color_white(), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), selected ? lv_color_white() : lv_color_black(), 0);
    }
    bool monthly = ui.quota_period == 2 && (has_daily_usage_source(usage->source.codex.monthly) ||
                                            has_daily_usage_source(usage->source.antigravity.monthly));
    if (!monthly && !total->tokens && total->cost_usd == 0 &&
        !has_daily_usage_source(usage->source.codex.daily) &&
        !has_daily_usage_source(usage->source.antigravity.daily)) {
        set_text(ui.quota_today, "--");
        return;
    }

    char tokens[32], text[64];
    format_tokens(tokens, sizeof(tokens), total->tokens, "tok");
    snprintf(text, sizeof(text), "%s  $%.2f", tokens, total->cost_usd);
    set_text(ui.quota_today, text);
}

static void quota_period_clicked(lv_event_t *event)
{
    lv_obj_t *target = lv_event_get_target_obj(event);
    ui.quota_period = (ui.quota_period + 1) % 3;
    for (unsigned i = 0; i < 3; i++) {
        if (target == ui.quota_period_btns[i]) ui.quota_period = i;
    }
    render_quota_today(&ui.data.ai_usage);
}

/* 更新累计用量页面控件。 */
static void render_token_total(void)
{
    const desk_hud_usage_t *usage = &ui.data.ai_usage;
    const desk_hud_usage_total_t *total = ui.month ? &usage->month : &usage->today;
    char text[32];
    set_text(ui.usage_period, ui.month ? "本月" : "今日");
    format_tokens(text, sizeof(text), total->tokens, "tok");
    set_text(ui.usage_tokens, text);
    snprintf(text, sizeof(text), "$%.2f USD", total->cost_usd);
    set_text(ui.usage_cost, text);

    const unsigned shares[] = {total->codex_pct, total->antigravity_pct};
    for (unsigned i = 0; i < 2; i++) {
        unsigned percent = shares[i] <= 100 ? shares[i] : 100;
        snprintf(text, sizeof(text), "%u%%", percent);
        set_text(ui.usage_share[i], text);
        unsigned width = (USAGE_SHARE_WIDTH * percent + 50) / 100;
        if (width) lv_obj_set_width(ui.usage_share_fill[i], width);
        hide(ui.usage_share_fill[i], width == 0);
    }
}

/* 更新用量页面控件。 */
static void render_usage(void)
{
    const desk_hud_usage_t *usage = &ui.data.ai_usage;

    const desk_hud_quota_agent_t *quotas[] = {&usage->quota.codex, &usage->quota.antigravity};
    for (unsigned i = 0; i < 2; i++) {
        const desk_hud_quota_agent_t *quota = quotas[i];
        render_quota_window(&ui.quota_windows[i][0], quota->h5_valid, quota->h5_pct, quota->h5_reset);
        render_quota_window(&ui.quota_windows[i][1], quota->week_valid, quota->week_pct, quota->week_reset);
    }

    render_quota_today(usage);
    render_token_total();
    uint64_t peak = 0;
    for (unsigned i = 0; i < DESK_HUD_WEEK_DAYS; i++) {
        if (usage->week[i].tokens > peak) peak = usage->week[i].tokens;
    }
    for (unsigned i = 0; i < DESK_HUD_WEEK_DAYS; i++) {
        const desk_hud_usage_day_t *day = &usage->week[i];
        size_t date_length = strlen(day->date);
        const char *date = date_length ? day->date : "--";
        if (date_length == 10) date += 5;
        set_text(ui.usage_dates[i], date);

        lv_obj_t *bar = ui.usage_bars[i];
        if (day->tokens) {
            int height = (int)((double)day->tokens / (double)peak * USAGE_CHART_HEIGHT + 0.5);
            if (!height) height = 1;
            lv_obj_set_height(bar, height);
            lv_obj_set_y(bar, USAGE_CHART_BASELINE - height);
        }
        hide(bar, day->tokens == 0);
    }
}

static void format_music_time(char *text, size_t size, int64_t milliseconds)
{
    int64_t seconds = milliseconds / 1000;
    snprintf(text, size, "%02" PRId64 ":%02" PRId64, seconds / 60, seconds % 60);
}

/* 更新媒体页面控件。 */
static void render_music(void)
{
    const desk_hud_music_state_t *music = &ui.music_data;
    bool connected = music->connected;
    hide(ui.bt_alert, ui.data.device.ble_connected || ui.music_data.connected);
    bool playing = connected && music->playing;
    int64_t elapsed = connected && music->elapsed_ms > 0 ? music->elapsed_ms : 0;
    int64_t duration = connected && music->duration_ms > 0 ? music->duration_ms : 0;
    if (duration && elapsed > duration) elapsed = duration;

    set_text(ui.music_title, connected && music->title[0] ? music->title : "暂无播放");
    set_text(ui.music_artist, connected && music->artist[0] ? music->artist : "—");
    set_text(ui.music_status, connected ? "已连" : "待配");
    set_text(ui.music_play_caption, playing ? "暂停" : "播放");
    hide(ui.music_needle, !playing);

    char elapsed_text[24], duration_text[24] = "--:--";
    format_music_time(elapsed_text, sizeof(elapsed_text), elapsed);
    if (duration) format_music_time(duration_text, sizeof(duration_text), duration);
    char time[sizeof(elapsed_text) + sizeof(duration_text) + 3];
    snprintf(time, sizeof(time), "%s / %s", elapsed_text, duration_text);
    set_text(ui.music_time, time);
    const int32_t track_width = MUSIC_PROGRESS_WIDTH - 2;
    int32_t fill = duration ? (int32_t)((double)elapsed / (double)duration * track_width) : 0;
    lv_obj_set_width(ui.music_progress, fill);
    hide(ui.music_progress, fill == 0);

    const desk_hud_lyrics_t *lyrics = &music_lyrics;
    int count = connected ? lyrics->count : 0;
    int current = -1;
    for (int i = 0; i < count && lyrics->ms[i] <= elapsed; i++) {
        current = i;
    }
    for (int i = 0; i < 3; i++) {
        int line = current + i - 1;
        const char *text = "";
        if (line >= 0 && line < count) {
            text = lyrics->text + lyrics->offset[line];
        } else if (i == 1 && connected && count == 0 && music->live_lyric[0]) {
            text = music->live_lyric;
        } else if (i == 1) {
            text = connected && (ui.lyrics_loading || count) ? "等待歌词…" : "暂无歌词";
        }
        set_text(ui.music_lines[i], text);
    }
}

/* 更新行情详情价格页面控件。 */
static void render_detail_price(void)
{
    for (unsigned i = 0; i < ui.data.market_count && i < DESK_HUD_MARKET_MAX; i++) {
        const desk_hud_quote_t *quote = &ui.data.market[i];
        if (quote->valid && strcmp(quote->symbol, ui.detail_symbol) == 0) {
            lv_label_set_text_fmt(ui.detail_price, "%.2f   %+.2f%%%s", quote->price, quote->change_pct,
                                  quote->stale ? "   缓存" : "");
            return;
        }
    }
    lv_label_set_text(ui.detail_price, "--");
}

static bool detail_shows(const char *symbol)
{
    return ui.overlay && symbol && !lv_obj_has_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN) &&
           strcmp(symbol, ui.detail_symbol) == 0;
}

static void show_detail_status(const char *text)
{
    hide(ui.plot, true);
    lv_label_set_text(ui.detail_status, text);
    hide(ui.detail_status, false);
    lv_label_set_text(ui.detail_range, "高 --   低 --");
}

/* 将价格映射到由上至下递增的像素坐标。 */
static int candle_y(float price, float low, float high)
{
    if (high == low) return KLINE_PLOT_HEIGHT / 2;
    double fraction = ((double)high - price) / ((double)high - low);
    return 2 + (int)((KLINE_PLOT_HEIGHT - 5) * fraction + 0.5);
}

static const char *chart_interval(void)
{
    return ui.daily ? "1d" : "5m";
}

/* 将可见区间的蜡烛映射到图表坐标。 */
/* 以可见蜡烛的高低价重算纵轴及图元位置。 */
static void draw_window(void)
{
    /* 每窗最多 42 根。价格纵轴和影线只使用当前窗口数据，较短序列的多余控件在下方隐藏。 */
    size_t count = ui.chart.count < 42 ? ui.chart.count : 42;
    const desk_hud_kline_candle_t *candles = ui.chart.candles + ui.start;
    float low = candles[0].l, high = candles[0].h;
    for (size_t i = 1; i < count; i++) {
        if (candles[i].l < low) low = candles[i].l;
        if (candles[i].h > high) high = candles[i].h;
    }
    for (size_t i = 0; i < count; i++) {
        const desk_hud_kline_candle_t *candle = &candles[i];
        int x = 12 + (int)i * 7;
        int wick_top = candle_y(candle->h, low, high);
        int wick_bottom = candle_y(candle->l, low, high);
        lv_obj_set_pos(ui.wicks[i], x, wick_top);
        lv_obj_set_height(ui.wicks[i], wick_bottom - wick_top + 1);
        bool rising = candle->c >= candle->o;
        int top = candle_y(rising ? candle->c : candle->o, low, high);
        int bottom = candle_y(rising ? candle->o : candle->c, low, high);
        if (bottom - top < 2) {
            /* Keep even a doji's white interior visible between its borders. */
            top = (top + bottom) / 2 - 1;
            bottom = top + 2;
        }
        lv_obj_set_pos(ui.bodies[i], x - 2, top);
        lv_obj_set_height(ui.bodies[i], bottom - top + 1);
        invert(ui.bodies[i], !rising);
        hide(ui.wicks[i], false);
        hide(ui.bodies[i], false);
    }
    for (size_t i = count; i < 42; i++) {
        hide(ui.wicks[i], true);
        hide(ui.bodies[i], true);
    }
    for (int i = 0; i < 3; i++)
        lv_label_set_text_fmt(ui.axis[i], "%.2f", high - (high - low) * i / 2);
    lv_label_set_text_fmt(ui.window, "%d-%d/%d", ui.start + 1, ui.start + (int)count, (int)ui.chart.count);
    lv_label_set_text(ui.mid_time, candles[count / 2].t);
    lv_label_set_text(ui.first_time, candles[0].t);
    lv_label_set_text(ui.last_time, count > 1 ? candles[count - 1].t : "");
    lv_label_set_text_fmt(ui.detail_range, "高 %.2f   低 %.2f", high, low);
    hide(ui.detail_status, true);
    hide(ui.plot, false);
}

/* 在显示锁内更新图表并选择最新一窗。 */
void desk_hud_ui_set_kline(const desk_hud_kline_t *chart)
{
    if (!chart || !detail_shows(chart->symbol) || strcmp(chart->interval, chart_interval())) return;
    if (!chart->count || chart->count > DESK_HUD_KLINE_MAX_CANDLES) {
        desk_hud_ui_set_kline_error(chart->symbol, chart->interval);
        return;
    }
    ui.chart = *chart;
    /* 初次打开从最新一窗开始；不足一窗时从序列首项绘制。 */
    ui.start = chart->count > 42 ? chart->count - 42 : 0;
    draw_window();
}

/* 根据拖动距离平移可见蜡烛窗口，浏览已获取的历史数据。 */
/* 按手势或按钮输入平移行情窗口。 */
static void pan_chart(lv_event_t *event)
{
    if (ui.chart.count <= 42) return;
    bool older = !lv_event_get_user_data(event);
    static lv_point_t origin;
    static bool drag_pending;
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        lv_indev_get_point(lv_indev_active(), &origin);
        drag_pending = true;
        return;
    }
    if (code == LV_EVENT_RELEASED) {
        if (!drag_pending) return;
        drag_pending = false;
        lv_point_t end;
        lv_indev_get_point(lv_indev_active(), &end);
        int dx = end.x - origin.x;
        int dy = end.y - origin.y;
        if (LV_ABS(dx) < 24 || LV_ABS(dx) <= LV_ABS(dy)) return;
        older = dx > 0;
    }
    if (code == LV_EVENT_GESTURE) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) return;
        drag_pending = false;
        lv_indev_wait_release(lv_indev_active());
        older = dir == LV_DIR_RIGHT;
    }
    /* 每次前后移动 14 根并限制起始下标，连续窗口保留重叠部分方便对照。 */
    ui.start = LV_CLAMP(0, ui.start + (older ? -14 : 14), (int)ui.chart.count - 42);
    draw_window();
}

/* 将请求失败反馈给对应的图表弹窗。 */
void desk_hud_ui_set_kline_error(const char *symbol, const char *interval)
{
    if (detail_shows(symbol) && !strcmp(interval, chart_interval())) show_detail_status("K线数据暂不可用");
}

static void format_book_price(char *text, size_t size, float value)
{
    int length = snprintf(text, size, "%.2f", value);
    if (length > 0 && (size_t)length < size && text[length - 1] == '0') {
        text[length - 1] = '\0';
    }
}

/* 更新行情页面控件。 */
static void render_market(void)
{
    int pitch = ui.data.market_count == DESK_HUD_MARKET_MAX ? 31 : 35;
    for (unsigned i = 0; i < DESK_HUD_MARKET_MAX; i++) {
        const desk_hud_quote_t *q = &ui.data.market[i];
        hide(ui.rows[i], i >= ui.data.market_count);
        lv_obj_set_y(ui.rows[i], 23 + (int)i * pitch);
        lv_label_set_text_fmt(ui.symbols[i], "%s%s", q->symbol, q->stale ? " *" : "");
        if (q->valid) {
            if (q->has_book) {
                char bid[48], ask[48];
                format_book_price(bid, sizeof(bid), q->bid);
                format_book_price(ask, sizeof(ask), q->ask);
                lv_label_set_text_fmt(ui.prices[i], "%s/%s", bid, ask);
            } else {
                lv_label_set_text_fmt(ui.prices[i], "%.2f", q->price);
            }
            lv_label_set_text_fmt(ui.changes[i], "%+.2f%%", q->change_pct);
        } else {
            lv_label_set_text(ui.prices[i], "--");
            lv_label_set_text(ui.changes[i], "--");
        }
        invert(ui.changes[i], q->valid && q->change_pct > 0);
    }
    if (!lv_obj_has_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN)) render_detail_price();
}

/* 更新主机状态页面控件。 */
static void render_pc(void)
{
    const desk_hud_server_stats_t *server = &ui.data.server;
    bool cloud = ui.server_tab;
    const desk_hud_pc_stats_t empty = {0};
    const desk_hud_pc_stats_t *pc = cloud ? (server->valid ? &server->host : &empty) : &ui.data.pc;
    invert(ui.pc_tabs[0], !cloud);
    invert(ui.pc_tabs[1], cloud);
    lv_label_set_text(ui.pc_title[2], cloud ? "根盘空间" : "C 盘空间");
    bool alarm = cloud && server->valid && !server->all_ok;
    invert(ui.pc_footer, alarm);
    lv_obj_set_style_text_color(ui.pc_summary, alarm ? lv_color_white() : lv_color_black(), 0);
    lv_obj_set_style_text_color(ui.uptime, alarm ? lv_color_white() : lv_color_black(), 0);
    set_text(ui.pc_summary, cloud ? (server->valid ? server->summary : "未配置或未连上云端探针") : "运行时间");
    lv_obj_set_width(ui.pc_summary, cloud && server->valid ? 168 : 310);
    hide(ui.uptime, cloud && !server->valid);
    const float values[] = {pc->cpu_pct, pc->mem_pct, pc->disk_pct};
    const bool valid[] = {pc->cpu_valid, pc->mem_valid, pc->disk_valid};
    for (unsigned i = 0; i < 3; i++) {
        float pct = values[i] < 0 ? 0 : values[i] > 100 ? 100 : values[i];
        lv_obj_set_width(ui.pc_fill[i], (int)(3.06f * pct + 0.5f));
        hide(ui.pc_fill[i], !valid[i] || pct < 0.15f);
        if (!valid[i]) lv_label_set_text(ui.pc_value[i], "--");
    }
    if (valid[0]) lv_label_set_text_fmt(ui.pc_value[0], "%.1f%%", pc->cpu_pct);
    if (valid[1]) lv_label_set_text_fmt(ui.pc_value[1], "%.1f%%   %.1f/%.1f GB",
                                       pc->mem_pct, pc->mem_used_gb, pc->mem_total_gb);
    if (valid[2]) lv_label_set_text_fmt(ui.pc_value[2], "%.1f%%   剩余 %.1f GB",
                                       pc->disk_pct, pc->disk_free_gb);
    if (pc->uptime_valid) {
        uint64_t minutes = pc->uptime_min;
        const char *cache = cloud && server->stale ? "[缓存]" : "";
        if (minutes >= 1440) lv_label_set_text_fmt(ui.uptime, "运行 %" PRIu64 "天%" PRIu64 "时%s",
                                                  minutes / 1440, minutes / 60 % 24, cache);
        else lv_label_set_text_fmt(ui.uptime, "运行 %" PRIu64 "时%" PRIu64 "分%s",
                                   minutes / 60, minutes % 60, cache);
    } else lv_label_set_text(ui.uptime, "--");
}

/* 更新排针状态行页面控件。 */
static void render_io_row(unsigned row)
{
    const desk_hud_ext_io_t *io = &ui.data.ext_io[row];
    for (unsigned mode = 0; mode < 4; mode++) {
        invert(ui.io_buttons[row][mode], mode == io->mode);
    }
    lv_obj_t *reading = ui.io_readings[row];
    switch (io->mode) {
        case DESK_HUD_IO_HIGH: lv_label_set_text(reading, "3.3V"); break;
        case DESK_HUD_IO_ADC:
            if (io->adc_valid) lv_label_set_text_fmt(reading, "%u mV", (unsigned)io->adc_mv);
            else lv_label_set_text(reading, "-- mV");
            break;
        case DESK_HUD_IO_PWM:
            lv_label_set_text_fmt(reading, "PWM %u%%", (unsigned)io->pwm_duty_pct);
            break;
        default: lv_label_set_text(reading, "0V"); break;
    }
}

static void select_io(lv_event_t *event)
{
    uintptr_t index = (uintptr_t)lv_event_get_user_data(event);
    unsigned row = index / 4;
    desk_hud_io_mode_t mode = index % 4;
    desk_hud_ext_io_t *io = &ui.data.ext_io[row];
    if (mode == io->mode && mode != DESK_HUD_IO_PWM) return;
    uint8_t duty = 0;
    if (mode == DESK_HUD_IO_PWM) {
        duty = io->mode == mode ? (io->pwm_duty_pct == 75 ? 25 : io->pwm_duty_pct + 25) : 50;
    }
    if (ui.io_callback) ui.io_callback(desk_hud_ext_pins[row], mode, duty);
    *io = (desk_hud_ext_io_t){.mode = mode, .pwm_duty_pct = duty};
    render_io_row(row);
}

static void page_marker(uint8_t page)
{
    ui.page = page;
    lv_label_set_text(ui.page_tag, pages[page]);
    for (unsigned i = 0; i < PAGE_COUNT; i++) {
        invert(ui.nav[i], i == page);
        lv_image_set_src(lv_obj_get_child(ui.nav[i], 0), &nav_images[i][i == page]);
    }
    hide(ui.overlay, true);
    if (page == MUSIC_PAGE) render_music();
}

static void tile_changed(lv_event_t *event)
{
    (void)event;
    lv_obj_t *tile = lv_tileview_get_tile_active(ui.view);
    for (uint8_t i = 0; i < PAGE_COUNT; i++) {
        if (tile == ui.tiles[i]) page_marker(i);
    }
}

/* 切换目标页。ST7305 无 TE 同步，关闭过渡动画可减少中间帧撕裂。 */
/* 跳到选定页面。 */
static void jump(lv_event_t *event)
{
    desk_hud_ui_set_page((uintptr_t)lv_event_get_user_data(event));
}

static void toggle_period(lv_event_t *event)
{
    (void)event;
    ui.month = !ui.month;
    render_token_total();
}

static void show_usage_view(bool tokens)
{
    hide(ui.quota_view, tokens);
    hide(ui.token_view, !tokens);
    invert(ui.usage_tabs[0], !tokens);
    invert(ui.usage_tabs[1], tokens);
}

static void select_usage_view(lv_event_t *event)
{
    show_usage_view((uintptr_t)lv_event_get_user_data(event) != 0);
}

static void refresh_chart(void)
{
    ui.chart.count = 0;
    lv_label_set_text(ui.window, "");
    lv_label_set_text(ui.detail_title, ui.detail_symbol);
    for (int i = 0; i < 2; i++) {
        bool selected = i == (int)ui.daily;
        invert(ui.period[i], selected);
        lv_obj_set_style_text_color(lv_obj_get_child(ui.period[i], 0),
                                    selected ? lv_color_white() : lv_color_black(), 0);
    }
    show_detail_status("加载 K线...");
    if (ui.kline_callback) ui.kline_callback(ui.detail_symbol, chart_interval());
    else desk_hud_ui_set_kline_error(ui.detail_symbol, chart_interval());
}

static void switch_chart(lv_event_t *event)
{
    bool daily = lv_event_get_user_data(event) != NULL;
    if (daily == ui.daily) return;
    ui.daily = daily;
    refresh_chart();
}

static void open_quote(lv_event_t *event)
{
    uintptr_t index = (uintptr_t)lv_event_get_user_data(event);
    if (index >= ui.data.market_count || index >= DESK_HUD_MARKET_MAX) return;
    const char *symbol = ui.data.market[index].symbol;
    if (!symbol[0]) return;
    snprintf(ui.detail_symbol, sizeof(ui.detail_symbol), "%s", symbol);
    lv_obj_move_foreground(ui.overlay);
    hide(ui.overlay, false);
    ui.daily = false;
    render_detail_price();
    refresh_chart();

}

static void close_quote(lv_event_t *event)
{
    (void)event;
    hide(ui.overlay, true);
}

static bool wifi_busy(void)
{
    return ui.wifi_data.status == DESK_HUD_WIFI_SCANNING ||
           ui.wifi_data.status == DESK_HUD_WIFI_CONNECTING;
}

static const char *wifi_status_text(void)
{
    if (ui.data.device.wifi_sleeping && !wifi_busy())
        return ui.data.device.wifi_power_mode == DESK_HUD_WIFI_POWER_BLE_ONLY ? "仅蓝牙省电" : "按需休眠中";
    switch (ui.wifi_data.status) {
        case DESK_HUD_WIFI_SCANNING: return "正在扫描";
        case DESK_HUD_WIFI_SCAN_READY:
            return ui.wifi_data.count ? "请选择网络" : "未找到网络";
        case DESK_HUD_WIFI_SCAN_FAILED: return "扫描失败，请重试";
        case DESK_HUD_WIFI_CONNECTING: return "正在连接";
        case DESK_HUD_WIFI_CONNECTED: return "连接成功";
        case DESK_HUD_WIFI_CONNECT_FAILED: return "连接失败，请重试";
        case DESK_HUD_WIFI_SAVE_FAILED: return "保存失败，请重试";
        default: return "点扫描查找网络";
    }
}

static void show_wifi_keyboard(bool show)
{
    hide(ui.keyboard, !show);
    hide(ui.wifi_list, show);
    lv_obj_set_y(ui.wifi_entry, show ? 66 : 252);
    lv_keyboard_set_textarea(ui.keyboard, show ? ui.password : NULL);
}

/* 更新配网页面控件。 */
static void render_wifi(void)
{
    bool selected = ui.wifi_selected.ssid[0] != '\0';
    bool busy = wifi_busy();
    set_text(ui.wifi_status, wifi_status_text());
    hide(ui.wifi_scan, busy);
    hide(ui.wifi_connect, !selected || busy);
    hide(ui.wifi_entry, !selected || !ui.wifi_selected.secured);
    lv_obj_set_height(ui.wifi_list, selected && ui.wifi_selected.secured ? 184 : 225);
    set_text(ui.wifi_ssid, ui.wifi_selected.ssid);
    for (unsigned i = 0; i < DESK_HUD_WIFI_MAX_APS; i++) {
        const desk_hud_wifi_ap_t *ap = &ui.wifi_data.aps[i];
        bool available = i < ui.wifi_data.count && ap->ssid[0];
        hide(ui.wifi_rows[i], !available);
        if (!available) continue;
        set_text(ui.wifi_names[i], ap->ssid);
        lv_label_set_text_fmt(ui.wifi_signal[i], "%s  %d dBm",
                              ap->secured ? "已加密" : "无密码", (int)ap->rssi);
        invert(ui.wifi_rows[i], selected && strcmp(ui.wifi_selected.ssid, ap->ssid) == 0);
    }
}

static void open_wifi(lv_event_t *event)
{
    (void)event;
    render_wifi();
    lv_obj_move_foreground(ui.wifi_overlay);
    hide(ui.wifi_overlay, false);
}

static void close_wifi(lv_event_t *event)
{
    (void)event;
    show_wifi_keyboard(false);
    lv_textarea_set_text(ui.password, "");
    ui.wifi_selected = (desk_hud_wifi_ap_t){0};
    hide(ui.wifi_overlay, true);
}

static void scan_wifi(lv_event_t *event)
{
    (void)event;
    if (wifi_busy()) return;
    if (!ui.wifi_scan_callback || !ui.wifi_scan_callback()) {
        set_text(ui.wifi_status, "未能开始扫描，请重试");
        return;
    }
    ui.wifi_data = (desk_hud_wifi_state_t){.status = DESK_HUD_WIFI_SCANNING};
    ui.wifi_selected = (desk_hud_wifi_ap_t){0};
    show_wifi_keyboard(false);
    lv_textarea_set_text(ui.password, "");
    render_wifi();
    lv_obj_scroll_to_y(ui.wifi_list, 0, LV_ANIM_OFF);
}

static void edit_wifi_password(lv_event_t *event)
{
    (void)event;
    if (!wifi_busy() && ui.wifi_selected.secured) show_wifi_keyboard(true);
}

static void select_wifi(lv_event_t *event)
{
    uintptr_t index = (uintptr_t)lv_event_get_user_data(event);
    if (wifi_busy() || index >= ui.wifi_data.count || index >= DESK_HUD_WIFI_MAX_APS) return;
    const desk_hud_wifi_ap_t *ap = &ui.wifi_data.aps[index];
    if (!ap->ssid[0]) return;
    if (strcmp(ui.wifi_selected.ssid, ap->ssid) != 0) {
        lv_textarea_set_text(ui.password, "");
        lv_keyboard_set_mode(ui.keyboard, LV_KEYBOARD_MODE_USER_1);
    }
    ui.wifi_selected = *ap;
    render_wifi();
    set_text(ui.wifi_status, ap->secured ? "请输入密码" : "无密码，点连接");
    show_wifi_keyboard(ap->secured);
}

static void connect_wifi(lv_event_t *event)
{
    (void)event;
    if (wifi_busy() || !ui.wifi_selected.ssid[0]) return;
    const char *password = ui.wifi_selected.secured ? lv_textarea_get_text(ui.password) : "";
    size_t length = strlen(password);
    if (ui.wifi_selected.secured &&
        (length < 8 || length > DESK_HUD_WIFI_PASSWORD_BYTES ||
         (length == DESK_HUD_WIFI_PASSWORD_BYTES && strspn(password, "0123456789abcdefABCDEF") != length))) {
        set_text(ui.wifi_status, "请输入8至63位密码或64位十六进制密钥");
        show_wifi_keyboard(true);
        return;
    }
    if (!ui.wifi_connect_callback || !ui.wifi_connect_callback(ui.wifi_selected.ssid, password)) {
        set_text(ui.wifi_status, "未能开始连接，请重试");
        return;
    }
    ui.wifi_data.status = DESK_HUD_WIFI_CONNECTING;
    show_wifi_keyboard(false);
    lv_textarea_set_text(ui.password, "");
    render_wifi();
}

static const char *const wifi_keys_lower[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "z", "x", "c", "v", "b", "n", "m", "\n",
    "大写", "符号", "空格", "退格", "完成", ""
};

static const char *const wifi_keys_upper[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "Z", "X", "C", "V", "B", "N", "M", "\n",
    "小写", "符号", "空格", "退格", "完成", ""
};

static const char *const wifi_keys_symbols[] = {
    "!", "@", "#", "$", "%", "^", "&", "*", "\n",
    "(", ")", "-", "_", "=", "+", "[", "]", "\n",
    "{", "}", "\\", "|", ";", ":", "'", "\"", "\n",
    ",", ".", "<", ">", "/", "?", "`", "~", "\n",
    "小写", "大写", "空格", "退格", "完成", ""
};

#define WIFI_COMMAND_KEY (LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT)
/* Control maps omit row breaks and start with 36 or 32 character keys. */
static const lv_buttonmatrix_ctrl_t wifi_keys_letters_ctrl[] = {
    [36] = WIFI_COMMAND_KEY, [37] = WIFI_COMMAND_KEY, [38] = WIFI_COMMAND_KEY,
    [39] = WIFI_COMMAND_KEY, [40] = WIFI_COMMAND_KEY,
};
static const lv_buttonmatrix_ctrl_t wifi_keys_symbols_ctrl[] = {
    [32] = WIFI_COMMAND_KEY, [33] = WIFI_COMMAND_KEY, [34] = WIFI_COMMAND_KEY,
    [35] = WIFI_COMMAND_KEY, [36] = WIFI_COMMAND_KEY,
};
#undef WIFI_COMMAND_KEY

static void wifi_key_pressed(lv_event_t *event)
{
    lv_obj_t *keyboard = lv_event_get_current_target(event);
    const char *key = lv_buttonmatrix_get_button_text(keyboard, lv_buttonmatrix_get_selected_button(keyboard));
    lv_obj_t *password = lv_keyboard_get_textarea(keyboard);
    if (!key || !password) return;
    if (strcmp(key, "大写") == 0) lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_USER_2);
    else if (strcmp(key, "小写") == 0) lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_USER_1);
    else if (strcmp(key, "符号") == 0) lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_USER_3);
    else if (strcmp(key, "完成") == 0) show_wifi_keyboard(false);
    else if (strcmp(key, "退格") == 0) lv_textarea_delete_char(password);
    else lv_textarea_add_text(password, strcmp(key, "空格") == 0 ? " " : key);
}

/* 创建配网页面控件。 */
static const char *mode_text(void)
{
    static const char *const labels[] = {"模式:常驻", "模式:按需", "模式:仅蓝牙"};
    return labels[ui.data.device.wifi_power_mode];
}

static void cycle_mode(lv_event_t *event)
{
    (void)event;
    ui.data.device.wifi_power_mode = (ui.data.device.wifi_power_mode + 1) % 3;
    set_text(ui.mode_label, mode_text());
    if (ui.power_cb) ui.power_cb(ui.data.device.wifi_power_mode);
}

void desk_hud_ui_set_wifi_power_cb(desk_hud_wifi_power_cb_t cb)
{
    ui.power_cb = cb;
}

static void build_wifi(void)
{
    ui.wifi_overlay = box(ui.root, 0, 0, 400, 300, 0);
    lv_obj_add_flag(ui.wifi_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_font(ui.wifi_overlay, DESK_HUD_FONT_CN, 0);
    lv_obj_t *mode = action(ui.wifi_overlay, 10, 6, 148, 34, mode_text(), cycle_mode, 0);
    ui.mode_label = lv_obj_get_child(mode, 0);
    ui.wifi_scan = action(ui.wifi_overlay, 166, 6, 72, 34, "扫描", scan_wifi, 0);
    ui.wifi_connect = action(ui.wifi_overlay, 242, 6, 72, 34, "连接", connect_wifi, 0);
    action(ui.wifi_overlay, 318, 6, 72, 34, "关闭", close_wifi, 0);
    ui.wifi_status = label(ui.wifi_overlay, 10, 45, 380, "");
    ui.wifi_list = box(ui.wifi_overlay, 10, 64, 380, 225, 0);
    lv_obj_add_flag(ui.wifi_list, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(ui.wifi_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(ui.wifi_list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(ui.wifi_list, lv_color_black(), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(ui.wifi_list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(ui.wifi_list, 3, LV_PART_SCROLLBAR);
    for (unsigned i = 0; i < DESK_HUD_WIFI_MAX_APS; i++) {
        /* 扫描结果使用列表内的相对坐标，滚动列表时上方连接按钮保持原位。 */
        lv_obj_t *row = box(ui.wifi_list, 0, i * WIFI_ROW_HEIGHT, 374, WIFI_ROW_HEIGHT - 2, 1);
        ui.wifi_rows[i] = row;
        ui.wifi_names[i] = label(row, 7, 8, 246, "");
        lv_obj_set_height(ui.wifi_names[i], 16);
        ui.wifi_signal[i] = label(row, 255, 8, 111, "");
        lv_obj_set_style_text_align(ui.wifi_signal[i], LV_TEXT_ALIGN_RIGHT, 0);
        click(row, select_wifi, i);
    }
    ui.wifi_entry = box(ui.wifi_overlay, 10, 252, 380, 38, 0);
    ui.wifi_ssid = label(ui.wifi_entry, 0, 10, 148, "");
    lv_obj_set_height(ui.wifi_ssid, 16);
    ui.password = lv_textarea_create(ui.wifi_entry);
    lv_obj_remove_style_all(ui.password);
    lv_textarea_set_one_line(ui.password, true);
    lv_obj_set_pos(ui.password, 154, 0);
    lv_obj_set_size(ui.password, 226, 36);
    invert(ui.password, false);
    lv_obj_set_style_bg_opa(ui.password, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.password, lv_color_black(), 0);
    lv_obj_set_style_border_width(ui.password, 1, 0);
    lv_obj_set_style_pad_hor(ui.password, 6, 0);
    lv_obj_set_style_pad_ver(ui.password, 7, 0);
    lv_obj_set_style_text_font(ui.password, DESK_HUD_FONT_CN, 0);
    lv_obj_set_style_border_side(ui.password, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(ui.password, 1, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(ui.password, lv_color_black(), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_textarea_set_password_mode(ui.password, true);
    lv_textarea_set_password_show_time(ui.password, 0);
    lv_textarea_set_password_bullet(ui.password, "*");
    lv_textarea_set_max_length(ui.password, DESK_HUD_WIFI_PASSWORD_BYTES);
    lv_textarea_set_placeholder_text(ui.password, "点此输入密码");
    lv_obj_set_style_text_opa(ui.password, LV_OPA_COVER, LV_PART_TEXTAREA_PLACEHOLDER);
    click(ui.password, edit_wifi_password, 0);

    ui.keyboard = lv_keyboard_create(ui.wifi_overlay);
    lv_obj_remove_style_all(ui.keyboard);
    lv_obj_set_pos(ui.keyboard, 10, 112);
    lv_obj_set_size(ui.keyboard, 380, 178);
    lv_obj_set_style_pad_gap(ui.keyboard, 3, 0);
    lv_obj_set_style_text_font(ui.keyboard, DESK_HUD_FONT_CN, LV_PART_ITEMS);
    lv_obj_set_style_text_color(ui.keyboard, lv_color_black(), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(ui.keyboard, lv_color_white(), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(ui.keyboard, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_width(ui.keyboard, 1, LV_PART_ITEMS);
    lv_obj_set_style_border_color(ui.keyboard, lv_color_black(), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(ui.keyboard, lv_color_black(), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(ui.keyboard, lv_color_white(), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_keyboard_set_map(ui.keyboard, LV_KEYBOARD_MODE_USER_1, wifi_keys_lower, wifi_keys_letters_ctrl);
    lv_keyboard_set_map(ui.keyboard, LV_KEYBOARD_MODE_USER_2, wifi_keys_upper, wifi_keys_letters_ctrl);
    lv_keyboard_set_map(ui.keyboard, LV_KEYBOARD_MODE_USER_3, wifi_keys_symbols, wifi_keys_symbols_ctrl);
    lv_keyboard_set_mode(ui.keyboard, LV_KEYBOARD_MODE_USER_1);
    lv_obj_remove_event_cb(ui.keyboard, lv_keyboard_def_event_cb);
    lv_obj_add_event_cb(ui.keyboard, wifi_key_pressed, LV_EVENT_VALUE_CHANGED, NULL);
    hide(ui.keyboard, true);
    hide(ui.wifi_overlay, true);
}

static lv_obj_t *home_label(lv_obj_t *parent, int x, int y, int w, const lv_font_t *font,
                            const char *text)
{
    lv_obj_t *obj = label(parent, x, y, w, text);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_height(obj, font->line_height);
    return obj;
}

/* 创建首页页面控件。 */
static void build_home(lv_obj_t *tile)
{
    set_halftone(tile);
    const lv_font_t *font_cn = DESK_HUD_FONT_CN;
    const lv_font_t *font_20 = font_cn;
    const lv_font_t *font_24 = font_cn;
#if LV_FONT_MONTSERRAT_20
    font_20 = &lv_font_montserrat_20;
#endif
#if LV_FONT_MONTSERRAT_24
    font_24 = &lv_font_montserrat_24;
#endif
    const lv_font_t *font_clock = DESK_HUD_FONT_CLOCK;
    /* 左侧 198×184 像素留给时钟，右侧上下排列室外天气和室内读数，底部两卡显示代理与行情摘要。 */
    lv_obj_t *clock = box(tile, 8, 8, 198, 184, 0);
    lv_obj_set_style_radius(clock, 12, 0);
    invert(clock, true);
    ui.date = home_label(clock, 8, 14, 130, font_cn, "");
    lv_obj_t *weekday = box(clock, 140, 10, 48, 24, 0);
    lv_obj_set_style_radius(weekday, LV_RADIUS_CIRCLE, 0);
    ui.weekday = home_label(weekday, 0, (24 - font_cn->line_height) / 2, 48, font_cn, "");
    lv_obj_set_style_text_align(ui.weekday, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *time_row = box(clock, 0, 54, 198, 64, 0);
    lv_obj_set_style_bg_opa(time_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(time_row, lv_color_white(), 0);
    lv_obj_set_flex_flow(time_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(time_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(time_row, 2, 0);
    ui.clock = home_label(time_row, 0, 0, LV_SIZE_CONTENT, font_clock, "");
    ui.seconds = home_label(time_row, 0, 0, LV_SIZE_CONTENT, &desk_hud_font_clock_22, "");
    box(clock, 8, 138, 182, 1, 0);
    ui.home_system = home_label(clock, 8, 152, 182, font_cn, "");

    lv_obj_t *outdoor = box(tile, 214, 8, 134, 106, 2);
    lv_obj_set_style_radius(outdoor, 12, 0);
    ui.outdoor_title = home_label(outdoor, 8, 6, 116, font_cn, "");
    ui.outdoor_temp = home_label(outdoor, 8, 32, 73, font_24, "");
    ui.outdoor_condition = home_label(outdoor, 81, 34, 43, font_cn, "");
    ui.outdoor_cache = home_label(outdoor, 81, 50, 43, font_cn, "");
    lv_obj_set_style_text_align(ui.outdoor_condition, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_align(ui.outdoor_cache, LV_TEXT_ALIGN_RIGHT, 0);
    ui.outdoor_range = home_label(outdoor, 8, 66, 71, font_cn, "");
    ui.outdoor_humidity = home_label(outdoor, 79, 66, 45, font_cn, "");
    lv_obj_set_style_text_align(ui.outdoor_humidity, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *indoor = box(tile, 214, 122, 134, 70, 2);
    lv_obj_set_style_radius(indoor, 12, 0);
    home_label(indoor, 8, 4, 118, font_cn, "室内 · SHTC3");
    ui.indoor_temp = home_label(indoor, 8, 23, 72, font_20, "");
    ui.indoor_humidity = home_label(indoor, 8, 44, 118, font_20, "");
    lv_obj_set_style_text_align(ui.indoor_humidity, LV_TEXT_ALIGN_LEFT, 0);

    lv_obj_t *ai = box(tile, 8, 200, 166, 66, 2);
    lv_obj_t *market = box(tile, 182, 200, 166, 66, 2);
    lv_obj_set_style_radius(ai, 10, 0);
    lv_obj_set_style_radius(market, 10, 0);
    home_label(ai, 8, 2, 166, font_cn, "AI 助手 ▸");
    home_label(market, 8, 2, 166, font_cn, "实时行情 ▸");
    const char *names[] = {"Codex", "AGY"};
    for (unsigned i = 0; i < 2; i++) {
        const int y = 18 + 16 * (int)i;
        home_label(ai, 8, y, 81, font_cn, names[i]);
        ui.home_ai_state[i] = home_label(ai, 89, y, 65, font_cn, "");
        lv_obj_set_style_text_align(ui.home_ai_state[i], LV_TEXT_ALIGN_RIGHT, 0);
        ui.home_quote_symbol[i] = home_label(market, 8, y, 72, font_cn, "");
        ui.home_quote_change[i] = home_label(market, 80, y, 74, font_cn, "");
        lv_obj_set_style_text_align(ui.home_quote_change[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    click(ai, jump, 1);
    click(market, jump, 3);
}

/* 创建代理状态页面控件。 */
static void build_ai(lv_obj_t *tile)
{
    const char *names[] = {"CODEX", "ANTIGRAVITY"};
    for (unsigned i = 0; i < 2; i++) {
        /* 两张代理卡片按 112 像素间距排列，底部保留桥接状态区。 */
        lv_obj_t *card = ui.cards[i] = box(tile, 8, 8 + 112 * i, 340, 104, 2);
        lv_obj_set_style_radius(card, 10, 0);
        ui.ai_names[i] = label(card, 9, 8, 220, names[i]);
        ui.ai_states[i] = label(card, 262, 8, 64, "");
        lv_obj_set_height(ui.ai_states[i], 20);
        lv_obj_set_style_border_width(ui.ai_states[i], 1, 0);
        lv_obj_set_style_radius(ui.ai_states[i], 6, 0);
        lv_obj_set_style_text_align(ui.ai_states[i], LV_TEXT_ALIGN_CENTER, 0);
        ui.titles[i] = label(card, 10, 38, 316, "");
#ifdef DESK_HUD_FONT_CN
        lv_obj_set_style_text_font(ui.titles[i], DESK_HUD_FONT_CN, 0);
#endif
        lv_obj_set_height(ui.titles[i], 22);
        lv_label_set_long_mode(ui.titles[i], LV_LABEL_LONG_DOT);
        ui.updates[i] = label(card, 10, 72, 316, "");
        lv_obj_set_height(ui.updates[i], 20);
    }
    lv_obj_t *bridge_card = box(tile, 8, 232, 340, 34, 2);
    lv_obj_set_style_radius(bridge_card, 10, 0);
    ui.bridge_sync = label(bridge_card, 214, 6, 110, "");
    lv_obj_set_style_text_align(ui.bridge_sync, LV_TEXT_ALIGN_RIGHT, 0);
    ui.bridge = label(bridge_card, 9, 6, 204, "");
}

/* 创建配额页面控件。 */
static void build_quota(lv_obj_t *view)
{
    const char *names[] = {"CODEX", "ANTIGRAVITY"};
    const char *periods[] = {"5h 剩余", "周 剩余"};
    for (unsigned i = 0; i < 2; i++) {
        /* 两列各宽 166 像素，水平步距 174 像素，中间留出 8 像素分隔。 */
        lv_obj_t *card = box(view, 8 + 174 * i, 0, 166, 188, 2);
        lv_obj_set_style_radius(card, 10, 0);
        lv_obj_t *head = box(card, 0, 0, 162, 24, 0);
        invert(head, true);
        lv_obj_t *name = label(head, 0, 3, 162, names[i]);
        lv_obj_set_style_text_color(name, lv_color_white(), 0);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
#if LV_FONT_MONTSERRAT_16
        lv_obj_set_style_text_font(name, &lv_font_montserrat_16, 0);
#endif
        box(card, 8, 100, 146, 1, 1);
        for (unsigned j = 0; j < 2; j++) {
            quota_window_t *window = &ui.quota_windows[i][j];
            int y = 30 + 82 * (int)j;
            label(card, 8, y, 88, periods[j]);
            window->reset = label(card, 78, y, 76, "");
            lv_obj_set_style_text_align(window->reset, LV_TEXT_ALIGN_RIGHT, 0);
            window->percent = label(card, 8, y + 16, 146, "--");
            lv_obj_set_style_text_align(window->percent, LV_TEXT_ALIGN_CENTER, 0);
#if LV_FONT_MONTSERRAT_26
            lv_obj_set_style_text_font(window->percent, &lv_font_montserrat_26, 0);
#elif LV_FONT_MONTSERRAT_24
            lv_obj_set_style_text_font(window->percent, &lv_font_montserrat_24, 0);
#endif
            for (unsigned segment = 0; segment < QUOTA_SEGMENT_COUNT; segment++) {
                window->segments[segment] = box(card, 7 + 15 * segment, y + 46, 13, 13, 1);
                set_halftone(window->segments[segment]);
            }
        }
    }

    lv_obj_t *today = box(view, 8, 194, 340, 30, 1);
    lv_obj_set_style_radius(today, 8, 0);
    const lv_font_t *font = DESK_HUD_FONT_CN;
    int y = (26 - font->line_height) / 2;
    lv_obj_add_flag(today, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(today, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(today, quota_period_clicked, LV_EVENT_CLICKED, NULL);
    const char *summary_periods[] = {"本日", "本周", "本月"};
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *btn = box(today, 6 + 40 * i, 3, 38, 22, 1);
        ui.quota_period_btns[i] = btn;
        lv_obj_set_style_radius(btn, 5, 0);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(btn, LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(btn, quota_period_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *caption = home_label(btn, 0, 0, 36, font, summary_periods[i]);
        lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(caption);
    }
    ui.quota_today = home_label(today, 130, y, 202, font, "--");
    lv_obj_set_style_text_align(ui.quota_today, LV_TEXT_ALIGN_RIGHT, 0);
}

/* 创建用量统计页面控件。 */
static void build_token_stats(lv_obj_t *view)
{
    lv_obj_t *total = box(view, 8, 0, 166, 92, 2);
        lv_obj_set_style_radius(total, 10, 0);
    ui.usage_period = label(total, 8, 6, 52, "");
    lv_obj_t *hint = label(total, 70, 6, 84, "点按切换");
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_RIGHT, 0);
    ui.usage_tokens = label(total, 8, 24, 166, "");
#if LV_FONT_MONTSERRAT_24
    lv_obj_set_style_text_font(ui.usage_tokens, &lv_font_montserrat_24, 0);
#endif
    ui.usage_cost = label(total, 8, 56, 166, "");
    click(total, toggle_period, 0);

    lv_obj_t *shares = box(view, 182, 0, 166, 92, 2);
        lv_obj_set_style_radius(shares, 10, 0);
    const char *names[] = {"CODEX 占比", "ANTIGRAVITY 占比"};
    for (unsigned i = 0; i < 2; i++) {
        int y = 6 + 35 * (int)i;
        label(shares, 8, y, 126, names[i]);
        ui.usage_share[i] = label(shares, 116, y, 38, "");
        lv_obj_set_style_text_align(ui.usage_share[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_t *track = box(shares, 8, y + 18, USAGE_SHARE_WIDTH + 2, 9, 1);
        ui.usage_share_fill[i] = box(track, 0, 0, USAGE_SHARE_WIDTH, 7, 0);
        invert(ui.usage_share_fill[i], true);
    }

    /* 上方并排展示用量与占比，下方 340 像素宽的区域容纳七天柱图。 */
    lv_obj_t *chart = box(view, 8, 100, 340, 126, 2);
        lv_obj_set_style_radius(chart, 10, 0);
    label(chart, 8, 4, 166, "近 7 天用量");
    box(chart, 8, USAGE_CHART_BASELINE, 320, 1, 1);
    for (unsigned i = 0; i < DESK_HUD_WEEK_DAYS; i++) {
        int x = 8 + 46 * (int)i;
        ui.usage_bars[i] = box(chart, x + 11, USAGE_CHART_BASELINE - 1, 29, 1, 0);
        invert(ui.usage_bars[i], true);
        ui.usage_dates[i] = label(chart, x, USAGE_CHART_BASELINE + 3, 46, "");
        lv_obj_set_style_text_align(ui.usage_dates[i], LV_TEXT_ALIGN_CENTER, 0);
    }
}

/* 创建用量页面控件。 */
static void build_usage(lv_obj_t *tile)
{
    ui.usage_tabs[0] = action(tile, 8, 8, 166, 26, "剩余额度", select_usage_view, 0);
    ui.usage_tabs[1] = action(tile, 182, 8, 166, 26, "Token统计", select_usage_view, 1);
    ui.quota_view = box(tile, 0, 40, 356, 226, 0);
    ui.token_view = box(tile, 0, 40, 356, 226, 0);
    build_quota(ui.quota_view);
    build_token_stats(ui.token_view);
    show_usage_view(false);
}

/* 创建行情页面控件。 */
static void build_market(lv_obj_t *tile)
{
    label(tile, 10, 3, 336, "实时期货 · 买一/卖一 · 点按看5mK线");
    for (unsigned i = 0; i < DESK_HUD_MARKET_MAX; i++) {
        /* 每行占 35 像素，32 像素行高之外的留白用于辨别相邻报价。 */
        lv_obj_t *row = ui.rows[i] = box(tile, 8, 23 + i * 35, 340, 32, 2);
        lv_obj_set_style_radius(row, 10, 0);
        ui.symbols[i] = label(row, 8, 4, 68, "");
        ui.prices[i] = label(row, 80, 6, 160, "");
        ui.changes[i] = label(row, 244, 5, 84, "");
        lv_obj_set_style_text_align(ui.changes[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_bg_opa(ui.changes[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ui.changes[i], 1, 0);
        lv_obj_set_style_border_color(ui.changes[i], lv_color_black(), 0);
        click(row, open_quote, i);
    }
    ui.overlay = box(ui.root, 0, 0, 400, 300, 0);
    lv_obj_set_style_text_font(ui.overlay, DESK_HUD_FONT_CN, 0);
    lv_obj_add_flag(ui.overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(ui.overlay, LV_OBJ_FLAG_GESTURE_BUBBLE);
    ui.detail_title = label(ui.overlay, 8, 13, 40, "");
    ui.detail_price = label(ui.overlay, 48, 13, 178, "");
    /* 详情框使用弹窗坐标，上方留给标的与价格，下方留给周期及窗口操作。 */
    lv_obj_t *frame = box(ui.overlay, 8, 42, 384, 208, 2);
    lv_obj_set_style_radius(frame, 8, 0);
    ui.plot = box(frame, 2, 1, 376, 202, 0);
    for (int i = 0; i < 3; i++) {
        int y = 2 + i * 90;
        invert(box(ui.plot, 0, y, 310, 1, 0), true);
        ui.axis[i] = label(ui.plot, 312, LV_CLAMP(0, y - 7, 167), 64, "");
        lv_obj_set_style_text_align(ui.axis[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    ui.mid_time = label(ui.plot, 130, 184, 64, "");
    lv_obj_add_event_cb(ui.overlay, pan_chart, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(ui.overlay, pan_chart, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(ui.overlay, pan_chart, LV_EVENT_GESTURE, NULL);
    /* Draw all wicks first so the bodies cover the middle of each wick. */
    for (size_t i = 0; i < 42; i++) {
        ui.wicks[i] = box(ui.plot, 0, 0, 1, 1, 0);
        invert(ui.wicks[i], true);
    }
    for (size_t i = 0; i < 42; i++) {
        ui.bodies[i] = box(ui.plot, 0, 0, 5, 3, 1);
    }
    ui.first_time = label(ui.plot, 0, 184, 70, "");
    ui.last_time = label(ui.plot, KLINE_PLOT_WIDTH - 70, 184, 70, "");
    lv_obj_set_style_text_align(ui.last_time, LV_TEXT_ALIGN_RIGHT, 0);
    ui.detail_status = label(frame, 6, 59, KLINE_PLOT_WIDTH, "");
    lv_obj_set_style_text_align(ui.detail_status, LV_TEXT_ALIGN_CENTER, 0);
    ui.detail_range = label(ui.overlay, 8, 265, 212, "");
    ui.period[0] = action(ui.overlay, 230, 6, 48, 30, "5分", switch_chart, 0);
    ui.period[1] = action(ui.overlay, 282, 6, 48, 30, "日线", switch_chart, 1);
    action(ui.overlay, 334, 6, 58, 30, "关闭", close_quote, 0);
    action(ui.overlay, 220, 256, 38, 36, "<", pan_chart, 0);
    ui.window = label(ui.overlay, 260, 265, 90, "");
    lv_obj_set_style_text_align(ui.window, LV_TEXT_ALIGN_CENTER, 0);
    action(ui.overlay, 354, 256, 38, 36, ">", pan_chart, 1);
    hide(ui.overlay, true);
}

static void select_pc_tab(lv_event_t *event)
{
    ui.server_tab = (uintptr_t)lv_event_get_user_data(event) != 0;
    render_pc();
}

/* 创建主机状态页面控件。 */
static void build_pc(lv_obj_t *tile)
{
    ui.pc_tabs[0] = action(tile, 8, 6, 166, 26, "本机 PC", select_pc_tab, 0);
    ui.pc_tabs[1] = action(tile, 182, 6, 166, 26, "云端 Hermes", select_pc_tab, 1);
    const char *names[] = {"CPU 占用", "内存占用", "C 盘空间"};
    for (unsigned i = 0; i < 3; i++) {
        /* 每项资源占 64 像素，数值和用量条放在同一卡片内。 */
        lv_obj_t *row = box(tile, 8, 38 + 64 * i, 340, 58, 2);
        lv_obj_set_style_radius(row, 10, 0);
        ui.pc_title[i] = label(row, 9, 5, 105, names[i]);
        ui.pc_value[i] = label(row, 114, 5, 212, "");
        lv_obj_set_style_text_align(ui.pc_value[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_t *track = box(row, 9, 30, 316, 17, 2);
        ui.pc_fill[i] = box(track, 3, 3, 0, 11, 0);
        invert(ui.pc_fill[i], true);
    }
    ui.pc_footer = box(tile, 8, 230, 340, 38, 2);
    ui.pc_summary = label(ui.pc_footer, 7, 7, 168, "");
    lv_label_set_long_mode(ui.pc_summary, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    ui.uptime = label(ui.pc_footer, 177, 7, 151, "");
    lv_obj_set_style_text_align(ui.uptime, LV_TEXT_ALIGN_RIGHT, 0);
}

/* 按背面所见从左到右排列，上行为 A 排，下行为 B 排。 */
static const struct {
    const char *name, *role;
    bool controlled;
} io_header[2][8] = {
    {{"VBUS","5V",false}, {"GND","地",false}, {"IO19","D-",false}, {"IO20","D+",false},
     {"IO43","U0TX",true}, {"IO44","U0RX",true}, {"IO13","SDA",false}, {"IO14","SCL",false}},
    {{"3V3","3.3V",false}, {"GND","地",false}, {"IO0","BOOT",false}, {"IO1","AD0",true},
     {"IO2","AD1",true}, {"IO3","AD2",true}, {"IO17","PWM",true}, {"IO18","KEY",false}}
};

/* 文字和插孔共用格内中心线。 */
static lv_obj_t *pin_caption(lv_obj_t *parent, int x, int y, int w, const char *text)
{
    lv_obj_t *caption = label(parent, x, y, w, text);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    return caption;
}

/* 插孔朝向中线，黑底标出六路可控 IO。 */
static void build_io_map(lv_obj_t *view)
{
    label(view, 8, 0, 184, "背面 2×8 排针图 (2.54mm)");
    lv_obj_t *legend = label(view, 196, 0, 152, "黑底 = 本页可控 6 路");
    lv_obj_set_style_text_align(legend, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *housing = box(view, 8, 21, 340, 164, 2);
    lv_obj_set_style_radius(housing, 8, 0);
    box(housing, 6, 74, 328, 1, 1);
    for (int col = 0; col < 8; col++) {
        int x = 6 + col * 41;
        lv_obj_t *number = pin_caption(housing, x, 2, 39, "");
        lv_label_set_text_fmt(number, "%d", col + 1);
        for (int row = 0; row < 2; row++) {
            int border = col == 0 ? 2 : 1;
            bool black = io_header[row][col].controlled;
            lv_obj_t *cell = box(housing, x, row ? 77 : 17, 39, 54, border);
            lv_obj_set_style_radius(cell, 5, 0);
            invert(cell, black);
            /* LVGL 子坐标从边框内缘起算。 */
            int w = 39 - 2 * border;
            lv_obj_t *name = pin_caption(cell, 0, (row ? 18 : 2) - border, w, io_header[row][col].name);
            lv_obj_t *role = pin_caption(cell, 0, (row ? 34 : 18) - border, w, io_header[row][col].role);
            lv_color_t ink = black ? lv_color_white() : lv_color_black();
            lv_obj_set_style_text_color(name, ink, 0);
            lv_obj_set_style_text_color(role, ink, 0);
            lv_obj_t *hole = box(cell, 14 - border, (row ? 4 : 39) - border, 11, 11, 1);
            invert(hole, black);
            lv_obj_set_style_border_color(hole, ink, 0);
            invert(box(hole, 2, 2, 5, 5, 0), !black);
        }
    }
    lv_obj_set_style_text_letter_space(pin_caption(housing, 6, 137, 328, "A排(上): 5V/USB/串口/I2C  B排(下): 3.3V/IO/按键"), -1, 0);
    lv_obj_t *notes = box(view, 8, 189, 340, 39, 1);
    lv_obj_set_style_radius(notes, 8, 0);
    label(notes, 8, 2, 324, "1.第1列实测 5V/3.3V、第2列为 GND，防反插烧毁");
    lv_obj_set_style_text_letter_space(label(notes, 8, 19, 324, "2.逻辑 3.3V 不耐 5V；IO1~3 含 ADC，IO13/14 共用 I2C"), -1, 0);
}

/* 切换本页内容，并同步按钮底色和文字。 */
static void toggle_io_view(lv_event_t *event)
{
    (void)event;
    bool map = lv_obj_has_flag(ui.io_map_view, LV_OBJ_FLAG_HIDDEN);
    hide(ui.io_ctrl_view, map);
    hide(ui.io_map_view, !map);
    invert(ui.io_view_btn, map);
    lv_obj_t *caption = lv_obj_get_child(ui.io_view_btn, 0);
    lv_obj_set_style_text_color(caption, map ? lv_color_white() : lv_color_black(), 0);
    lv_label_set_text(caption, map ? "返回IO" : "引脚图");
}

/* 创建扩展排针页面控件。 */
static void build_io(lv_obj_t *tile)
{
    /* 顶端 30 像素高的状态栏显示电池读数，六行排针从 y=42 开始，避免与状态栏重叠。 */
    lv_obj_t *bar = box(tile, 8, 6, 254, 30, 1);
    lv_obj_set_style_radius(bar, 8, 0);
    ui.io_battery_val = label(bar, 8, 5, 142, "电池 --");
    ui.io_battery_state = label(bar, 150, 5, 96, "--");
    lv_obj_set_style_text_align(ui.io_battery_state, LV_TEXT_ALIGN_RIGHT, 0);
    ui.io_view_btn = action(tile, 268, 6, 80, 30, "引脚图", toggle_io_view, 0);
    lv_obj_set_style_radius(ui.io_view_btn, 8, 0);
    lv_obj_remove_flag(ui.io_view_btn, LV_OBJ_FLAG_GESTURE_BUBBLE);
    ui.io_ctrl_view = box(tile, 0, 42, 356, 232, 0);
    ui.io_map_view = box(tile, 0, 42, 356, 232, 0);
    build_io_map(ui.io_map_view);
    hide(ui.io_map_view, true);
    const char *modes[] = {"低", "高", "ADC", "PWM"};
    for (unsigned row = 0; row < DESK_HUD_EXT_IO_COUNT; row++) {
        lv_obj_t *card = box(ui.io_ctrl_view, 8, 38 * row, 340, 34, 1);
        lv_obj_set_style_radius(card, 10, 0);
        lv_obj_t *name = label(card, 7, 6, 46, "");
        lv_label_set_text_fmt(name, "IO%u", (unsigned)desk_hud_ext_pins[row]);
        for (unsigned mode = 0; mode < 4; mode++) {
            bool disabled = row >= 3 && mode == DESK_HUD_IO_ADC;
            lv_obj_t *button = box(card, 50 + 50 * mode, 2, 46, 28, 1);
            lv_obj_t *caption = label(button, 0, 3, 44, disabled ? "无AD" : modes[mode]);
            lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
            ui.io_buttons[row][mode] = button;
            if (!disabled) click(button, select_io, row * 4 + mode);
        }
        ui.io_readings[row] = label(card, 250, 6, 78, "");
        lv_obj_set_style_text_align(ui.io_readings[row], LV_TEXT_ALIGN_RIGHT, 0);
    }
}

static void music_command(lv_event_t *event)
{
    if (ui.music_callback && ui.music_data.connected) {
        ui.music_callback((desk_hud_music_command_t)(uintptr_t)lv_event_get_user_data(event));
    }
}

/* 创建媒体页面控件。 */
static void build_music(lv_obj_t *tile)
{
    lv_obj_set_style_bg_color(tile, lv_color_black(), 0);
    lv_obj_t *record_card = box(tile, 8, 8, 86, 86, 0);
    lv_obj_set_style_radius(record_card, 14, 0);
    lv_obj_t *record = box(record_card, 8, 8, 72, 72, 0);
    lv_obj_set_style_radius(record, LV_RADIUS_CIRCLE, 0);
    invert(record, true);
    lv_obj_t *groove = box(record, 9, 9, 54, 54, 1);
    lv_obj_set_style_radius(groove, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(groove, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(groove, lv_color_white(), 0);
    lv_obj_t *record_label = box(record, 24, 24, 24, 24, 0);
    lv_obj_set_style_radius(record_label, LV_RADIUS_CIRCLE, 0);
    lv_obj_t *spindle = box(record_label, 9, 9, 6, 6, 0);
    lv_obj_set_style_radius(spindle, LV_RADIUS_CIRCLE, 0);
    invert(spindle, true);
    ui.music_needle = box(record, 43, 12, 15, 14, 0);
    lv_obj_set_style_bg_opa(ui.music_needle, LV_OPA_TRANSP, 0);
    box(ui.music_needle, 0, 0, 14, 2, 0);
    box(ui.music_needle, 0, 0, 2, 13, 0);
    hide(ui.music_needle, true);

    lv_obj_t *info = box(tile, 102, 8, 246, 86, 0);
    lv_obj_set_style_radius(info, 14, 0);
    ui.music_title = label(info, 12, 8, 162, "暂无播放");
    lv_label_set_long_mode(ui.music_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_letter_space(ui.music_title, 1, 0);
    ui.music_artist = label(info, 12, 30, 222, "—");
    ui.music_status = label(info, 184, 8, 50, "待配");
    lv_obj_set_style_radius(ui.music_status, 10, 0);
    lv_obj_set_style_bg_opa(ui.music_status, LV_OPA_COVER, 0);
    invert(ui.music_status, true);
    lv_obj_set_style_text_align(ui.music_status, LV_TEXT_ALIGN_CENTER, 0);
    invert(box(info, 12, 52, 222, 1, 0), true);

    lv_obj_t *lyric_card = box(tile, 8, 102, 340, 112, 0);
    lv_obj_set_style_radius(lyric_card, 14, 0);
    /* 三行歌词的纵坐标相对歌词卡片固定，滚动时替换上一句、当前句和下一句。 */
    const int lyric_y[] = {12, 42, 80};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *line = ui.music_lines[i] = label(lyric_card, 8, lyric_y[i], 324, "");
        lv_obj_set_height(line, i == 1 ? 28 : 22);
        lv_obj_set_style_pad_top(line, i == 1 ? 6 : 3, 0);
        lv_label_set_long_mode(line, i == 1 ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_set_style_radius(ui.music_lines[1], LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ui.music_lines[1], lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ui.music_lines[1], LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(ui.music_lines[1], lv_color_white(), 0);

    lv_obj_t *progress = box(info, 12, 66, MUSIC_PROGRESS_WIDTH, 8, 1);
    lv_obj_set_style_radius(progress, LV_RADIUS_CIRCLE, 0);
    ui.music_progress = box(progress, 0, 0, 0, 6, 0);
    invert(ui.music_progress, true);
    lv_obj_set_style_radius(ui.music_progress, LV_RADIUS_CIRCLE, 0);
    hide(ui.music_progress, true);
    ui.music_time = label(info, 126, 62, 108, "00:00 / --:--");
    lv_obj_set_style_text_align(ui.music_time, LV_TEXT_ALIGN_RIGHT, 0);

    const struct { int x, width; const char *text; } controls[] = {
        {65, 56, "|<"}, {126, 104, "播放"}, {235, 56, ">|"}, {10, 58, "音-"}, {296, 52, "音+"},
    };
    for (unsigned i = 0; i < sizeof(controls) / sizeof(controls[0]); i++) {
        lv_obj_t *button = action(tile, controls[i].x, 224, controls[i].width, 42,
                                  controls[i].text, music_command, i);
        lv_obj_set_style_radius(button, 8, 0);
        if (i == DESK_HUD_MUSIC_PLAY_PAUSE) {
            ui.music_play_caption = lv_obj_get_child(button, 0);
            invert(button, true);
            lv_obj_set_style_border_color(button, lv_color_white(), 0);
            lv_obj_set_style_text_color(ui.music_play_caption, lv_color_white(), 0);
        }
    }

}

static void root_deleted(lv_event_t *event)
{
    (void)event;
    memset(&ui, 0, sizeof(ui));
    music_lyrics.count = 0;
}

/* 创建页面对象并绑定交互事件。 */
/* 在显示锁内建立根控件、七个页面与导航。 */
void desk_hud_ui_init(lv_obj_t *parent)
{
    if (!parent) return;
    if (ui.root) lv_obj_delete(ui.root);
    ui.root = box(parent, 0, 0, 400, 300, 0);
    lv_obj_add_event_cb(ui.root, root_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_text_font(ui.root, DESK_HUD_FONT_CN, 0);
    lv_obj_t *tag_box = box(ui.root, 48, 3, 56, 20, 0);
    lv_obj_set_style_radius(tag_box, 4, 0);
    invert(tag_box, true);
    ui.page_tag = label(tag_box, 2, 2, 52, "");
    lv_obj_set_style_text_align(ui.page_tag, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(ui.page_tag, lv_color_white(), 0);
    ui.pill = label(ui.root, 108, 3, 132, "");
    lv_obj_set_style_radius(ui.pill, 4, 0);
    lv_obj_set_height(ui.pill, 20);
    lv_label_set_long_mode(ui.pill, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_pad_hor(ui.pill, 4, 0);
    lv_obj_set_style_pad_top(ui.pill, 2, 0);
    lv_obj_set_style_border_width(ui.pill, 1, 0);
    lv_obj_set_style_border_color(ui.pill, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ui.pill, LV_OPA_COVER, 0);
    click(ui.pill, jump, 1);
    ui.bt = box(ui.root, 248, 2, 28, 22, 0);
    lv_obj_set_style_bg_opa(ui.bt, LV_OPA_TRANSP, 0);
    lv_obj_t *bt_signal = lv_image_create(ui.bt);
    lv_image_set_src(bt_signal, &bt_signal_icon);
    lv_obj_set_pos(bt_signal, 4, 4);
    lv_obj_remove_flag(bt_signal, LV_OBJ_FLAG_CLICKABLE);
    ui.bt_alert = lv_image_create(ui.bt);
    lv_image_set_src(ui.bt_alert, &wifi_alert_icon);
    lv_obj_set_pos(ui.bt_alert, 18, 4);
    lv_obj_remove_flag(ui.bt_alert, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    click(ui.bt, jump, MUSIC_PAGE);
    ui.wifi = box(ui.root, 280, 2, 38, 22, 0);
    lv_obj_set_style_bg_opa(ui.wifi, LV_OPA_TRANSP, 0);
    lv_obj_t *wifi_signal = lv_image_create(ui.wifi);
    lv_image_set_src(wifi_signal, &wifi_signal_icon);
    lv_obj_set_pos(wifi_signal, 6, 4);
    lv_obj_remove_flag(wifi_signal, LV_OBJ_FLAG_CLICKABLE);
    ui.wifi_alert = lv_image_create(ui.wifi);
    lv_image_set_src(ui.wifi_alert, &wifi_alert_icon);
    lv_obj_set_pos(ui.wifi_alert, 28, 4);
    lv_obj_remove_flag(ui.wifi_alert, LV_OBJ_FLAG_CLICKABLE);
    click(ui.wifi, open_wifi, 0);
    ui.battery = label(ui.root, 320, 5, 38, "");
    lv_obj_set_height(ui.battery, 18);
    lv_label_set_long_mode(ui.battery, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(ui.battery, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *battery_frame = box(ui.root, 362, 7, 28, 13, 2);
    lv_obj_set_style_radius(battery_frame, 3, 0);
    ui.battery_fill = box(battery_frame, 1, 1, 0, 7, 0);
    invert(ui.battery_fill, true);
    ui.battery_bolt = lv_image_create(ui.root);
    lv_image_set_src(ui.battery_bolt, &charging_icon);
    lv_obj_set_pos(ui.battery_bolt, 372, 8);
    hide(ui.battery_bolt, true);
    lv_obj_t *battery_terminal = box(ui.root, 390, 11, 4, 5, 0);
    invert(battery_terminal, true);
    box(ui.root, 44, 25, 356, 1, 1);

    ui.view = lv_tileview_create(ui.root);
    lv_obj_remove_flag(ui.view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(ui.view, page_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_set_pos(ui.view, 44, 26);
    lv_obj_set_size(ui.view, 356, 274);
    lv_obj_set_style_text_font(ui.view, DESK_HUD_FONT_CN, 0);
    lv_obj_set_style_bg_color(ui.view, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(ui.view, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui.view, 0, 0);
    lv_obj_set_style_pad_all(ui.view, 0, 0);
    lv_obj_set_style_radius(ui.view, 0, 0);
    lv_obj_set_scrollbar_mode(ui.view, LV_SCROLLBAR_MODE_OFF);
    for (unsigned i = 0; i < PAGE_COUNT; i++) {
        lv_dir_t dirs = i == 0 ? LV_DIR_BOTTOM : i == PAGE_COUNT - 1 ? LV_DIR_TOP : LV_DIR_VER;
        ui.tiles[i] = lv_tileview_add_tile(ui.view, 0, i, dirs);
        lv_obj_set_style_text_font(ui.tiles[i], DESK_HUD_FONT_CN, 0);
        lv_obj_set_style_bg_color(ui.tiles[i], lv_color_white(), 0);
        lv_obj_set_style_bg_opa(ui.tiles[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ui.tiles[i], 0, 0);
        lv_obj_set_style_pad_all(ui.tiles[i], 0, 0);
        lv_obj_set_style_radius(ui.tiles[i], 0, 0);
        lv_obj_add_flag(ui.tiles[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_remove_flag(ui.tiles[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    build_home(ui.tiles[0]);
    build_ai(ui.tiles[1]);
    build_usage(ui.tiles[2]);
    build_market(ui.tiles[3]);
    build_pc(ui.tiles[4]);
    build_io(ui.tiles[5]);
    build_music(ui.tiles[MUSIC_PAGE]);
    for (unsigned i = 0; i < PAGE_COUNT; i++) {
        ui.nav[i] = box(ui.root, 0, 3 + 42 * i, 44, 42, 0);
        for (unsigned selected = 0; selected < 2; selected++) {
            uint8_t *pixels = nav_pixels[i][selected];
            memset(pixels, selected ? 0 : 255, 4);
            memset(pixels + 4, selected ? 255 : 0, 4);
            pixels[3] = pixels[7] = 255;
            memcpy(pixels + 8, nav_bits[i], sizeof(nav_bits[i]));
            nav_images[i][selected] = (lv_image_dsc_t){
                .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I1,
                           .w = 20, .h = 20, .stride = 3},
                .data_size = 68, .data = pixels
            };
        }
        lv_obj_t *icon = lv_image_create(ui.nav[i]);
        lv_obj_set_pos(icon, 11, 11);
        click(ui.nav[i], jump, i);
        if (i) invert(box(ui.root, 0, 3 + 42 * i, 42, 1, 0), true);
    }
    invert(box(ui.root, 42, 0, 2, 300, 0), true);
    lv_obj_add_event_cb(ui.view, tile_changed, LV_EVENT_VALUE_CHANGED, NULL);
    build_wifi();
    lv_obj_move_foreground(ui.overlay);
    lv_obj_move_foreground(ui.wifi_overlay);
    desk_hud_ui_set_page(0);
    desk_hud_ui_update(&ui.data);
}

/* 按最新快照更新各页显示。 */
/* 在显示锁内把设备快照同步到页面控件。 */
void desk_hud_ui_update(const desk_hud_snapshot_t *data)
{
    if (!ui.root || !data) return;
    bool sleep_changed = ui.data.device.wifi_sleeping != data->device.wifi_sleeping ||
                         ui.data.device.wifi_power_mode != data->device.wifi_power_mode;
    if (data != &ui.data) ui.data = *data;
    set_text(ui.mode_label, mode_text());
    if (sleep_changed) set_text(ui.wifi_status, wifi_status_text());
    hide(ui.wifi_alert, (data->device.wifi_valid && data->device.wifi_connected) || data->device.wifi_sleeping);
    hide(ui.bt_alert, ui.data.device.ble_connected || ui.music_data.connected);
    unsigned battery_pct = data->device.battery_pct <= 100 ? data->device.battery_pct : 100;
    if (data->device.battery_valid) {
        lv_label_set_text_fmt(ui.battery, "%u%%", battery_pct);
    } else lv_label_set_text(ui.battery, "--");
    const desk_hud_device_t *dev = &data->device;
    const char *state = "--";
    if (dev->battery_valid) {
        lv_label_set_text_fmt(ui.io_battery_val, "电池 %umV %u%%", (unsigned)dev->battery_mv, battery_pct);
        state = dev->eco_mode ? "省电·电池" :
                !dev->usb_connected && !dev->battery_charging ? "放电中·电池" :
                battery_pct == 100 ? "已满电·USB" :
                dev->battery_charging ? "充电中·USB" : "供电·USB";
    } else lv_label_set_text(ui.io_battery_val, "电池 --");
    set_text(ui.io_battery_state, state);
    unsigned fill = (BATTERY_FILL_WIDTH * battery_pct + 50) / 100;
    lv_obj_set_width(ui.battery_fill, fill ? fill : 1);
    hide(ui.battery_bolt, !data->device.battery_valid || !data->device.battery_charging);
    hide(ui.battery_fill, !data->device.battery_valid || battery_pct == 0);
    render_home();
    render_ai();
    render_usage();
    render_market();
    render_pc();
    for (unsigned i = 0; i < DESK_HUD_EXT_IO_COUNT; i++) render_io_row(i);
}

/* 直接定位指定磁贴以避免逐帧滑动。 */
void desk_hud_ui_set_page(uint8_t page)
{
    if (!ui.root || page >= PAGE_COUNT) return;
    lv_obj_update_layout(ui.view);
    /* 直接定位目标页，省去单色屏逐帧刷出滑动中间位置时的画面割裂。 */
    lv_tileview_set_tile_by_index(ui.view, 0, page, LV_ANIM_OFF);
    page_marker(page);
}

/* 处理按键导航并切到下一页面。 */
void desk_hud_ui_next_page(void)
{
    desk_hud_ui_set_page((ui.page + 1) % PAGE_COUNT);
}

/* 返回当前页索引供采样和联网策略使用。 */
uint8_t desk_hud_ui_get_page(void)
{
    return ui.page;
}

/* 注册界面选择排针模式时调用的固件入口。 */
void desk_hud_ui_set_ext_io_cb(desk_hud_ext_io_cb_t callback)
{
    ui.io_callback = callback;
}

/* 注册请求标的及周期的异步入口。 */
void desk_hud_ui_set_kline_request_cb(desk_hud_kline_request_cb_t callback)
{
    ui.kline_callback = callback;
}

/* 注册扫描和连接回调供配网弹窗使用。 */
void desk_hud_ui_set_wifi_callbacks(desk_hud_wifi_scan_cb_t scan, desk_hud_wifi_connect_cb_t connect)
{
    ui.wifi_scan_callback = scan;
    ui.wifi_connect_callback = connect;
}

/* 在显示锁内更新配网弹窗状态。 */
void desk_hud_ui_set_wifi(const desk_hud_wifi_state_t *state)
{
    if (!ui.root || !state) return;
    /* A previous connection can recover just before the worker starts a queued scan. */
    if (ui.wifi_data.status == DESK_HUD_WIFI_SCANNING && state->status == DESK_HUD_WIFI_CONNECTED) return;
    ui.wifi_data = *state;
    if (ui.wifi_data.count > DESK_HUD_WIFI_MAX_APS) ui.wifi_data.count = DESK_HUD_WIFI_MAX_APS;
    for (unsigned i = 0; i < ui.wifi_data.count; i++) {
        ui.wifi_data.aps[i].ssid[DESK_HUD_WIFI_SSID_BYTES] = '\0';
    }
    if (state->status == DESK_HUD_WIFI_CONNECTED) {
        ui.wifi_selected = (desk_hud_wifi_ap_t){0};
        show_wifi_keyboard(false);
        lv_textarea_set_text(ui.password, "");
    }
    if (!lv_obj_has_flag(ui.wifi_overlay, LV_OBJ_FLAG_HIDDEN)) render_wifi();
}

/* 注册播放控制键的固件回调。 */
void desk_hud_ui_set_music_command_cb(desk_hud_music_command_cb_t callback)
{
    ui.music_callback = callback;
}

/* 将播放进度和可选的新歌词同步到音乐页。 */
void desk_hud_ui_set_music(const desk_hud_music_state_t *state, const desk_hud_lyrics_t *lyrics, bool loading)
{
    if (!ui.root || !state) return;
    if (lyrics && lyrics->count && lyrics->count <= DESK_HUD_LYRICS_MAX_LINES) {
        music_lyrics = *lyrics;
    } else if (lyrics || strcmp(ui.music_data.title, state->title) != 0 ||
               strcmp(ui.music_data.artist, state->artist) != 0 || !state->connected) {
        music_lyrics.count = 0;
    }
    ui.music_data = *state;
    ui.lyrics_loading = loading;
    if (ui.page == MUSIC_PAGE) render_music();
}

/* 查询行情详情是否打开以调整轮询周期。 */
bool desk_hud_ui_kline_open(void)
{
    return ui.overlay && !lv_obj_has_flag(ui.overlay, LV_OBJ_FLAG_HIDDEN);
}
