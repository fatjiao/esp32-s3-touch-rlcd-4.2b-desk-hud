# AGENTS.md — ESP32-S3-Touch-RLCD-4.2B 开发协作规范

本仓库用于 **Waveshare ESP32-S3-Touch-RLCD-4.2B**（4.2 英寸 400×300 黑白无背光反射式触摸屏）开发板的固件与应用开发，由 **Antigravity 负责需求拆解、派单与验收，Codex 负责工程实现与本地构建验证**。

## 1. 硬件与官方参考基线

- 开始编码前必须先阅读 `docs/HARDWARE.md`；凡涉及未列出的引脚、I²C 地址、屏幕刷新时序或电源配置，以微雪官方仓库 `https://github.com/waveshareteam/ESP32-S3-Touch-RLCD-4.2B` 及 `docs/reference/ESP32-S3-Touch-RLCD-4.2.pdf` 为准，**严禁猜测 GPIO 或套用其他板卡（如 AMOLED-2.16 / RLCD-4.2C）的引脚**。
- 关键差异提醒（极易踩坑）：
  - 屏幕为 **ST7305 1-bit 单色反射式 LCD（400×300，无背光，SPI3）**，UI 设计必须考虑高对比度黑白显示与局部/整帧刷新策略，不要按彩色/背光屏逻辑写代码。
  - 共享 I²C 为 **SDA `GPIO 13` / SCL `GPIO 14`**，触摸芯片 **CST836U 无 RST/INT 引脚（纯 I²C 轮询）**。
  - 音频 MCLK 为 **`GPIO 16`**，PA 为 **`GPIO 46`**，ES7210 语音采集走 4 槽 TDM。
  - 板载无 IMU，电池仅支持 `GPIO 4`（ADC1_CH3）1/3 分压电压估算，无硬件充电状态脚。

## 2. 仓库目录约定

- `apps/<app-name>/`：每个独立固件或演示应用单独建子目录，不把多个工程文件混在根目录。
- `docs/`：硬件基线、架构设计、烧录与测试记录；`docs/reference/` 存放官方原理图等只读参考文件。
- `vendor/`：可选存放官方仓库镜像或第三方库（已加入 `.gitignore`，避免污染主仓库）。

## 3. 工程路径与工具链规则

- 保持所有源码与工程目录为 **纯 ASCII 且无空格**，防止 ESP-IDF / CMake / Arduino CLI 在 Windows 下出现路径转义或编码问题。
- 官方验证工具链：ESP-IDF `v6.0.2` / Arduino-ESP32 `3.3.12` / LVGL `9.5.0`；Arduino 编译请对齐官方 FQBN：`esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc`。
- 涉及烧录串口前，需先确认 COM 口并在指令允许范围内操作，严禁盲刷未知串口设备。
- 禁止修改 `~/.codex/config.toml` 或 `~/.lark-cli` 配置。

## 4. 派单交付与回传要求

每次完成 Antigravity 派发或用户直接下发的开发任务后，最终回复必须结构化包含：
1. **实际改动文件与核心变更摘要**
2. **已执行的编译 / 静态检查 / 单元测试 / 烧录命令与真实输出**（含目标芯片配置、Flash/PSRAM 分区或构建产物大小）
3. **硬件实测步骤与注意事项**（如环境光下观察效果、是否需按住 BOOT 上电、串口波特率、观察预期）
4. **未覆盖风险或需要用户确认的事项**
