#pragma once

#include "desk_hud_model.h"

void desk_hud_ext_io_init(void);
/* Call set and sample under the LVGL lock after startup. */
void desk_hud_ext_io_set(uint8_t gpio_num, desk_hud_io_mode_t mode, uint8_t pwm_duty_pct);
void desk_hud_ext_io_sample(desk_hud_ext_io_t out[DESK_HUD_EXT_IO_COUNT]);
