# ESP32-S3-Touch-RLCD-4.2B 硬件基线文档

> 所有引脚与外设参数均核对自微雪官方仓库 [`waveshareteam/ESP32-S3-Touch-RLCD-4.2B`](https://github.com/waveshareteam/ESP32-S3-Touch-RLCD-4.2B)（`examples/arduino/libraries/board_config/src/bsp/esp32_s3_touch_rlcd_4_2b.h`、`display.h` 与 `.github/product.json`），官方原理图已离线保存在 `docs/reference/ESP32-S3-Touch-RLCD-4.2.pdf`。

## 1. 核心规格

| 模块 | 型号 / 规格 | 备注 |
| --- | --- | --- |
| 主控 MCU | ESP32-S3（双核 LX7 @ 240 MHz） | 16 MB Flash / 8 MB OPI PSRAM，Wi-Fi 2.4 GHz + BLE 5 |
| 显示屏 | 4.2 英寸 **400 × 300** 黑白反射式 LCD（RLCD） | 驱动芯片 **ST7305**，1-bit 单色，**无背光**（依赖环境光反射显示），SPI3 @ 40 MHz |
| 触摸芯片 | **CST836U** 电容触摸（最多支持 5 点） | 挂在共享 I²C 总线，**轮询模式（无 RST / INT GPIO）** |
| RTC 时钟 | **PCF85063A** | 共享 I²C 总线 |
| 温湿度传感器 | **SHTC3** | 共享 I²C 总线 |
| 音频子系统 | **ES8311** Codec + **ES7210** 双麦 ADC + PA 功放 | I²S (`I2S_NUM_1`) + 共享 I²C |
| 存储卡 | microSD（SDMMC 1-bit） | 挂载点 `/sdcard` |
| 电池采样 | VBAT 1/3 分压至 ADC（`R21=200k` / `R23=100k`） | 仅电压估算，**无硬件充放电状态检测** |
| IMU | 无（`BSP_CAPS_IMU = 0`） | 注意与 AMOLED 系列板区分 |

## 2. 官方核验引脚表（`esp32_s3_touch_rlcd_4_2b.h`）

### 显示（ST7305，400×300，1-bit 单色，SPI3 @ 40 MHz）
| 宏定义 | GPIO | 说明 |
| --- | --- | --- |
| `BSP_LCD_CS` | `GPIO 40` | SPI 片选 |
| `BSP_LCD_DC` | `GPIO 5` | 数据/命令选择 |
| `BSP_LCD_MOSI` | `GPIO 12` | SPI MOSI |
| `BSP_LCD_PCLK` | `GPIO 11` | SPI SCLK |
| `BSP_LCD_RST` | `GPIO 41` | 屏幕复位 |
| `BSP_LCD_BACKLIGHT` | `NC` | 反射式屏幕无背光 |
| 分辨率 / 色深 | `400 × 300`，`1 bpp` | `BSP_LCD_COLOR_FORMAT_MONO`，LVGL 缓冲高度默认 `300` |

### 共享 I²C（`I2C_NUM_0`，400 kHz）与触摸（CST836U）
| 宏定义 | GPIO | 说明 |
| --- | --- | --- |
| `BSP_I2C_SDA` | `GPIO 13` | 共享 I²C 数据线（注意：不是 GPIO 15） |
| `BSP_I2C_SCL` | `GPIO 14` | 共享 I²C 时钟线 |
| `BSP_LCD_TOUCH_RST` | `NC` | 未接 GPIO，软件轮询 |
| `BSP_LCD_TOUCH_INT` | `NC` | 未接 GPIO，软件轮询 |

> 共享 I²C 设备：CST836U 触摸、PCF85063A RTC、SHTC3 温湿度、ES8311 & ES7210 音频控制。

### 音频（ES8311 + ES7210 + PA，`I2S_NUM_1`）
| 宏定义 | GPIO | 说明 |
| --- | --- | --- |
| `BSP_I2S_MCLK` | `GPIO 16` | I²S MCLK（注意：不是 GPIO 42） |
| `BSP_I2S_SCLK` | `GPIO 9` | I²S BCLK / SCLK |
| `BSP_I2S_LCLK` | `GPIO 45` | I²S LRCK / WS |
| `BSP_I2S_DOUT` | `GPIO 8` | 播放数据输出（ESP32-S3 → ES8311） |
| `BSP_I2S_DSIN` | `GPIO 10` | 录音数据输入（ES7210 → ESP32-S3） |
| `BSP_POWER_AMP_IO` | `GPIO 46` | 功放使能 |

> ES7210 语音采集采用 4 槽 TDM：`MIC1`、`MIC3`（回声参考）、`MIC2`、未用 `MIC4`；音乐播放默认单声道 24 kHz 16-bit。

### microSD（SDMMC 1-bit）
| 宏定义 | GPIO | 说明 |
| --- | --- | --- |
| `BSP_SD_CLK` | `GPIO 38` | SDMMC CLK |
| `BSP_SD_CMD` | `GPIO 21` | SDMMC CMD |
| `BSP_SD_D0` | `GPIO 39` | SDMMC D0 |

> 官方 BSP 注明：`R7` 未贴（NC），`GPIO 17` 未连接且无 GPIO 片选。

### 按键与电池采样
| 宏定义 | GPIO | 说明 |
| --- | --- | --- |
| `BSP_BOOT_BUTTON_IO` | `GPIO 0` | 低电平有效（下载模式 / 按键） |
| `BSP_USER_BUTTON_IO` | `GPIO 18` | 低电平有效，内部上拉 |
| `BSP_BATTERY_ADC_IO` | `GPIO 4` | `ADC1_CH3`，`VBAT = adc_mv * 3` |

### 背面 2×8 扩展排针

| GPIO | Desk HUD 支持模式 | 备注 |
| --- | --- | --- |
| 1 | LOW / HIGH / ADC / PWM | ADC1_CH0 |
| 2 | LOW / HIGH / ADC / PWM | ADC1_CH1 |
| 3 | LOW / HIGH / ADC / PWM | ADC1_CH2。GPIO 3 是启动绑带脚，复位时避免外部强拉 |
| 17 | LOW / HIGH / PWM | R7 未贴，ADC2 与 Wi-Fi 冲突，禁用 ADC |
| 43、44 | LOW / HIGH / PWM | 启动时重置 UART0 引脚复用 |

扩展 IO 页每约 5 秒更新滤波电压与估算电量。USB 状态来自 USB Serial/JTAG 主机连接，充电状态由电压趋势估算。

上述引脚是 **3.3V 逻辑，不耐 5V**。固件启动后将 全部六路 设为 LOW。接入外部模拟电压前先选择 ADC 并共地，切换回输出前先断开外部电压源。ADC1 与 GPIO 4 电池采样共用单元，扩展引脚使用独立通道和校准。PWM 为 1 kHz，占空比为 25%、50% 或 75%。

## 3. 官方框架与本机工具链基线（2026-12-08 巡检）

- **官方 ESP-IDF 基线**：**ESP-IDF `v6.0.2`** + 官方组件 `esp32_s3_touch_rlcd_4_2b` + `esp_rlcd_st7305` + **LVGL `9.5.0`**（官方仓库 `examples/factory/` 包含完整出厂应用源码，含小智 AI / 天气 / 音乐 / 相册 / 传感器）。
- **官方 Arduino 基线**：**Arduino-ESP32 `3.3.12`** + 公共库 `examples/arduino/libraries/board_config` + **LVGL `9.5.0`**。
  - 官方验证 FQBN：`esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc`
- **本机现状（已就绪）**：
  - **ESP-IDF `v6.0.2`（`esp32s3` 工具链）已安装完成**：
    - `IDF_PATH`: `C:\Espressif\v6.0.2\esp-idf`
    - `IDF_TOOLS_PATH`: `C:\Espressif\tools`
    - `IDF_PYTHON_ENV_PATH`: `C:\Espressif\tools\python_env\idf6.0_py3.11_env`
    - PowerShell 激活脚本：`C:\Espressif\tools\Microsoft.v6.0.2.PowerShell_profile.ps1`
    - EIM / VS Code 配置索引：`C:\Espressif\tools\eim_idf.json`
    - VS Code 插件已安装：`espressif.esp-idf-extension`（v2.3.0）、`ms-vscode.cpptools`（v1.35.6）
  - 本机另有 Arduino IDE（内置旧版 `arduino-cli 0.29.0` 与 `esp32:esp32 2.0.5`），但本板后续主线采用 **VS Code + ESP-IDF `v6.0.2`**。
- **出厂恢复固件**：官方仓库 `firmware/` 目录提供 `FactoryOnly` 完整镜像（擦除后从 `0x0` 烧录）。
- **注**：本机企业加密策略会给落盘 PDF 添加 `%TSD-Hea` 透明加密头（Windows 阅读器可正常打开，但沙箱脚本无法解析原始 PDF 字节），编码请优先以本文档和官方仓库源码为准。
