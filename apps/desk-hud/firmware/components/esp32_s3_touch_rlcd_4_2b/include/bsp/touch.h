#pragma once

#include "esp_err.h"
#include "esp_lcd_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *dummy;    /*!< Prepared for future use. */
} bsp_touch_config_t;

esp_err_t bsp_touch_new(const bsp_touch_config_t *config, esp_lcd_touch_handle_t *ret_touch);

/* Read the latest touch frame in display coordinates from the LVGL task. */
uint8_t bsp_touch_get_contacts(esp_lcd_touch_point_data_t *contacts, uint8_t capacity);

#ifdef __cplusplus
}
#endif
