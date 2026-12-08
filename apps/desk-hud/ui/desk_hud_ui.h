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

void desk_hud_ui_set_ext_io_cb(desk_hud_ext_io_cb_t callback);
void desk_hud_ui_init(lv_obj_t *parent);
void desk_hud_ui_update(const desk_hud_snapshot_t *data);
void desk_hud_ui_set_page(uint8_t page);
void desk_hud_ui_next_page(void);
uint8_t desk_hud_ui_get_page(void);

#ifdef __cplusplus
}
#endif
#endif
