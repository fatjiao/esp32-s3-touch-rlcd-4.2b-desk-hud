/* 管理排针的数字输出、ADC 采样与 LEDC PWM，同一引脚按当前模式使用。 */
#include "ext_io.h"
#include "bsp/esp32_s3_touch_rlcd_4_2b.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

static const char *TAG = "desk_hud_io";
static const adc_channel_t adc_channels[] = {ADC_CHANNEL_0, ADC_CHANNEL_1, ADC_CHANNEL_2};
static adc_cali_handle_t calibration[3];
static desk_hud_ext_io_t pins[DESK_HUD_EXT_IO_COUNT];
static bool pwm_ready;

/* 从复用功能切回数字输出并预置电平。 */
static esp_err_t digital_output(uint8_t gpio, bool high)
{
    /* GPIO43/44 原用于 UART0，先复位引脚复用，再按普通 GPIO 配置。 */
    if (gpio == 43 || gpio == 44) {
        esp_err_t err = gpio_reset_pin(gpio);
        if (err != ESP_OK) return err;
    }
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << gpio,
        .mode = GPIO_MODE_OUTPUT,
    };
    /* 先写输出锁存电平再使能输出，减少切换到输出瞬间出现反向电平的机会。 */
    esp_err_t err = gpio_set_level(gpio, high);
    return err == ESP_OK ? gpio_config(&config) : err;
}

/* 初始化扩展排针的输出状态。 */
/* 启动时将六路排针置低，并建立共享。 */
void desk_hud_ext_io_init(void)
{
    for (unsigned i = 0; i < DESK_HUD_EXT_IO_COUNT; i++) {
        esp_err_t err = digital_output(desk_hud_ext_pins[i], false);
        if (err != ESP_OK) ESP_LOGE(TAG, "IO%u startup LOW: %s",
                                   desk_hud_ext_pins[i], esp_err_to_name(err));
    }
    /* 六路共用 1 kHz、10 位 LEDC 定时器，通道号取排针数组下标，各路占空比独立。 */
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 1000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer);
    pwm_ready = err == ESP_OK;
    if (!pwm_ready) ESP_LOGE(TAG, "PWM timer: %s", esp_err_to_name(err));
}

/* 为排针建立与共享。 */
static esp_err_t start_adc(unsigned i)
{
    adc_oneshot_unit_handle_t adc = bsp_battery_adc_handle();
    if (!adc) return ESP_ERR_INVALID_STATE;
    const adc_oneshot_chan_cfg_t config = {
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    /* IO1/2/3 共用电池的 ADC1 单元，但各自使用对应通道和匹配衰减、位宽的校准句柄。 */
    const adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .chan = adc_channels[i],
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    esp_err_t err = adc_oneshot_config_channel(adc, adc_channels[i], &config);
    if (err == ESP_OK && !calibration[i]) {
        err = adc_cali_create_scheme_curve_fitting(&cal, &calibration[i]);
    }
    return err;
}

/* 切换前释放原模式占用的引脚资源，避免 PWM 输出干扰 ADC 采样。 */
/* 切换指定排针的输出、PWM。 */
void desk_hud_ext_io_set(uint8_t gpio, desk_hud_io_mode_t mode, uint8_t duty)
{
    unsigned i = 0;
    while (i < DESK_HUD_EXT_IO_COUNT && desk_hud_ext_pins[i] != gpio) i++;
    if (i == DESK_HUD_EXT_IO_COUNT || (unsigned)mode > DESK_HUD_IO_PWM ||
        (mode == DESK_HUD_IO_ADC && i >= 3) ||
        (mode == DESK_HUD_IO_PWM && duty != 25 && duty != 50 && duty != 75)) return;

    esp_err_t err = ESP_OK;
    /* 同一 PWM 通道只改占空比；跨模式时才停止 LEDC 或释放 RTC GPIO。 */
    if (pins[i].mode == DESK_HUD_IO_PWM && mode == DESK_HUD_IO_PWM) {
        err = ledc_set_duty_and_update(LEDC_LOW_SPEED_MODE, i, 1024U * duty / 100, 0);
        if (err == ESP_OK) pins[i].pwm_duty_pct = duty;
        else ESP_LOGW(TAG, "IO%u PWM duty: %s", gpio, esp_err_to_name(err));
        return;
    }
    if (pins[i].mode == DESK_HUD_IO_PWM) {
        err = ledc_stop(LEDC_LOW_SPEED_MODE, i, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "IO%u PWM stop: %s", gpio, esp_err_to_name(err));
            return;
        }
    } else if (pins[i].mode == DESK_HUD_IO_ADC) {
        rtc_gpio_deinit(gpio);
    }

    if (mode == DESK_HUD_IO_ADC) {
        /* 先关闭数字驱动使引脚呈高阻，再接入 ADC，即使校准失败也避免向外部模拟源输出电平。 */
        const gpio_config_t input = {.pin_bit_mask = 1ULL << gpio, .mode = GPIO_MODE_DISABLE};
        err = gpio_config(&input);
        if (err == ESP_OK) err = start_adc(i);
        /* Keep the input high impedance if the shared unit or calibration is unavailable. */
        pins[i] = (desk_hud_ext_io_t){.mode = mode};
    } else if (mode == DESK_HUD_IO_PWM && pwm_ready) {
        const ledc_channel_config_t channel = {
            .gpio_num = gpio, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = i,
            .timer_sel = LEDC_TIMER_0, .duty = 1024U * duty / 100,
        };
        err = ledc_channel_config(&channel);
        if (err == ESP_OK) pins[i] = (desk_hud_ext_io_t){.mode = mode, .pwm_duty_pct = duty};
        else ledc_stop(LEDC_LOW_SPEED_MODE, i, 0);
    } else if (mode == DESK_HUD_IO_PWM) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        err = digital_output(gpio, mode == DESK_HUD_IO_HIGH);
        if (err == ESP_OK) pins[i] = (desk_hud_ext_io_t){.mode = mode};
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "IO%u mode %d: %s", gpio, mode, esp_err_to_name(err));
        if (mode != DESK_HUD_IO_ADC) {
            digital_output(gpio, false);
            pins[i] = (desk_hud_ext_io_t){0};
        }
    }
}

/* 采集处于 ADC 模式的扩展引脚电压。 */
/* 读取模拟通道并将校准电压写入六路状态快照。 */
void desk_hud_ext_io_sample(desk_hud_ext_io_t out[DESK_HUD_EXT_IO_COUNT])
{
    adc_oneshot_unit_handle_t adc = bsp_battery_adc_handle();
    for (unsigned i = 0; i < 3; i++) {
        if (pins[i].mode != DESK_HUD_IO_ADC) continue;
        int raw, mv;
        pins[i].adc_valid = adc && calibration[i] &&
            adc_oneshot_read(adc, adc_channels[i], &raw) == ESP_OK &&
            adc_cali_raw_to_voltage(calibration[i], raw, &mv) == ESP_OK && mv >= 0 && mv <= UINT16_MAX;
        pins[i].adc_mv = pins[i].adc_valid ? (uint16_t)mv : 0;
    }
    memcpy(out, pins, sizeof(pins));
}

/* 判断是否需要启动页面。 */
bool desk_hud_ext_io_has_adc(void)
{
    for (unsigned i = 0; i < DESK_HUD_EXT_IO_COUNT; ++i)
        if (pins[i].mode == DESK_HUD_IO_ADC) return true;
    return false;
}

/* 复制缓存状态供界面刷新，无须触发。 */
void desk_hud_ext_io_cached(desk_hud_ext_io_t out[DESK_HUD_EXT_IO_COUNT])
{
    memcpy(out, pins, sizeof(pins));
}
