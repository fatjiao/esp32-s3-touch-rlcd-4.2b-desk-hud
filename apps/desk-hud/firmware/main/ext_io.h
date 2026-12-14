/* 声明扩展排针的模式设置和模拟电压采样接口。 */
#pragma once

#include "desk_hud_model.h"

/* 初始化扩展排针的输出状态。 */
void desk_hud_ext_io_init(void);
/* Call set and sample under the LVGL lock after startup. */
/* 切换前释放原模式占用的引脚资源，避免 PWM 输出干扰 ADC 采样。 */
void desk_hud_ext_io_set(uint8_t gpio_num, desk_hud_io_mode_t mode, uint8_t pwm_duty_pct);
/* 采集处于 ADC 模式的扩展引脚电压。 */
bool desk_hud_ext_io_has_adc(void);
void desk_hud_ext_io_cached(desk_hud_ext_io_t out[DESK_HUD_EXT_IO_COUNT]);
void desk_hud_ext_io_sample(desk_hud_ext_io_t out[DESK_HUD_EXT_IO_COUNT]);
