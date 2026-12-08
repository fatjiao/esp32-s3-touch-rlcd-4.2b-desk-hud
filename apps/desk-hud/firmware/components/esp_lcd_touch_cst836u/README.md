# ESP LCD Touch CST836U Controller

This component integrates the CST836U touch controller with `esp_lcd_touch`.

| Touch controller | Communication interface | Component name | I2C address |
| --- | --- | --- | --- |
| CST836U | I2C | `esp_lcd_touch_cst836u` | `0x15` |

The driver reports up to two simultaneous contacts.

## Add to project

Place `esp_lcd_touch_cst836u` in the project's `components` directory and add it
to the consuming component's `REQUIRES` or `PRIV_REQUIRES`. The component
manifest declares the `espressif/esp_lcd_touch` dependency.

Use ESP-IDF 6.0.2 and set `CONFIG_ESP_LCD_TOUCH_MAX_POINTS` to at least 2.

## Example use

Initialize the I2C master bus (`i2c_bus`) in your board code before creating the panel IO.
Set the reset and interrupt pins to `GPIO_NUM_NC` for polling. The driver uses
separate register writes and reads with a STOP between them.

```c
#include "esp_lcd_touch_cst836u.h"

esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_CST836U_CONFIG();
io_config.scl_speed_hz = 400000;
esp_lcd_panel_io_handle_t io = NULL;
ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus, &io_config, &io));

const esp_lcd_touch_config_t tp_cfg = {
    .x_max = 400,
    .y_max = 300,
    .rst_gpio_num = GPIO_NUM_NC,
    .int_gpio_num = GPIO_NUM_NC,
};
esp_lcd_touch_handle_t tp = NULL;
ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_cst836u(io, &tp_cfg, &tp));
```

Poll the controller and read the cached coordinates and tracking IDs.

```c
ESP_ERROR_CHECK(esp_lcd_touch_read_data(tp));

esp_lcd_touch_point_data_t points[2];
uint8_t point_count = 0;
ESP_ERROR_CHECK(esp_lcd_touch_get_data(tp, points, &point_count, 2));
```

Entries in `points[0]` through `points[point_count - 1]` contain the reported
`x`, `y`, and `track_id`. When the LVGL port handles polling, call only
`esp_lcd_touch_get_data()` from the LVGL task. Set the optional
`process_coordinates` callback for board-specific correction.

Call `esp_lcd_touch_del()` and then `esp_lcd_panel_io_del()` before deleting
the I2C bus.
