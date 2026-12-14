#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* 初始化 PM1003 查询串口。 */
esp_err_t pm1003_init(void);

/* 查询 PM2.5 浓度，读取失败时保留输出值。 */
bool pm1003_read(uint16_t *pm25_ugm3);
