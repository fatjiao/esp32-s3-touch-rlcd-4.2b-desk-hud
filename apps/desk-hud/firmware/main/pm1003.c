#include "pm1003.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const uart_port_t port = UART_NUM_1;
static bool ready;

esp_err_t pm1003_init(void)
{
    const uart_config_t config = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (ready) return ESP_OK;
    esp_err_t err = uart_param_config(port, &config);
    if (err == ESP_OK)
        err = uart_set_pin(port, 2, 1, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err == ESP_OK)
        err = uart_driver_install(port, 256, 0, 0, NULL, 0);
    ready = err == ESP_OK;
    return err;
}

bool pm1003_read(uint16_t *pm25_ugm3)
{
    static const uint8_t query[] = {0x11, 0x02, 0x0B, 0x01, 0xE1};
    if (!ready || !pm25_ugm3 || uart_flush_input(port) != ESP_OK ||
        uart_write_bytes(port, query, sizeof(query)) != (int)sizeof(query)) return false;

    uint8_t buf[258];
    size_t used = 0;
    const TickType_t start = xTaskGetTickCount();
    const TickType_t timeout = pdMS_TO_TICKS(200);
    for (;;) {
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout) return false;
        if (used == sizeof(buf)) {
            --used;
            memmove(buf, buf + 1, used);
        }
        if (uart_read_bytes(port, buf + used, 1, timeout - elapsed) != 1) return false;
        used++;
        /* 尝试所有以当前字节结尾的候选帧，跳过噪声与错误长度。 */
        for (size_t i = 0; i + 8 <= used; i++) {
            const uint8_t *frame = buf + i;
            size_t len = frame[1];
            if (frame[0] != 0x16 || len < 5 || len + 3 != used - i || frame[2] != 0x0B)
                continue;
            uint8_t sum = 0;
            for (size_t j = 0; j < len + 2; j++) sum += frame[j];
            if ((uint8_t)(256 - sum) != frame[len + 2]) continue;
            *pm25_ugm3 = ((uint16_t)frame[5] << 8) | frame[6];
            return true;
        }
    }
}
