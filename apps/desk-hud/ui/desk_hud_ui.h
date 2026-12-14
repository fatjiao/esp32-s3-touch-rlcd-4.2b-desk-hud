/* 声明 LVGL 页面更新接口及触摸操作回调，供固件接入数据和设备控制。 */
#ifndef DESK_HUD_UI_H
#define DESK_HUD_UI_H

#include <lvgl.h>
#include "desk_hud_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional: define DESK_HUD_FONT_CN to a font pointer with CJK and ASCII glyphs.
 * Override DESK_HUD_FONT_CLOCK to select a large numeric font.
 * Call from the LVGL thread. The UI owns a copy of the latest snapshot. */
typedef void (*desk_hud_ext_io_cb_t)(uint8_t gpio_num, desk_hud_io_mode_t mode, uint8_t pwm_duty_pct);
/* Called on the LVGL thread. Queue the request and return without waiting on I/O. */
typedef void (*desk_hud_kline_request_cb_t)(const char *symbol, const char *interval);
typedef bool (*desk_hud_wifi_scan_cb_t)(void);
typedef bool (*desk_hud_wifi_connect_cb_t)(const char *ssid, const char *password);
typedef void (*desk_hud_music_command_cb_t)(desk_hud_music_command_t command);

void desk_hud_ui_set_ext_io_cb(desk_hud_ext_io_cb_t callback);
void desk_hud_ui_set_kline_request_cb(desk_hud_kline_request_cb_t callback);
void desk_hud_ui_set_kline(const desk_hud_kline_t *kline);
void desk_hud_ui_set_kline_error(const char *symbol, const char *interval);
void desk_hud_ui_set_wifi_callbacks(desk_hud_wifi_scan_cb_t scan, desk_hud_wifi_connect_cb_t connect);
void desk_hud_ui_set_wifi(const desk_hud_wifi_state_t *state);
void desk_hud_ui_set_music_command_cb(desk_hud_music_command_cb_t callback);
/* Pass lyrics when the timeline changes. A zero count clears the current timeline. */
void desk_hud_ui_set_music(const desk_hud_music_state_t *state, const desk_hud_lyrics_t *lyrics, bool loading);
/* 创建页面对象并绑定交互事件。 */
void desk_hud_ui_init(lv_obj_t *parent);
/* 按最新快照更新各页显示。 */
void desk_hud_ui_update(const desk_hud_snapshot_t *data);
void desk_hud_ui_set_page(uint8_t page);
bool desk_hud_ui_kline_open(void);
void desk_hud_ui_next_page(void);
uint8_t desk_hud_ui_get_page(void);

#ifdef __cplusplus
}
#endif
#endif
