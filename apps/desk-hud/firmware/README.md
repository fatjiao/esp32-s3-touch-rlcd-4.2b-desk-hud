# Desk HUD 真机固件

适用于 Waveshare ESP32-S3-Touch-RLCD-4.2B。工程使用 ESP-IDF v6.0.2、LVGL 9.5.0、16 MB Flash、8 MB OPI PSRAM 和官方的 3 MiB factory 分区。四页界面直接编译 `../ui`。

## VS Code 配置与构建

在 VS Code 打开本目录，选择 ESP-IDF v6.0.2，使用命令面板的 **ESP-IDF: Open ESP-IDF Terminal**。首次配置时运行：

```powershell
idf.py set-target esp32s3
idf.py menuconfig
```

也可使用命令面板的 **ESP-IDF: SDK Configuration Editor**。进入 **Desk HUD Configuration**：

- **Wi-Fi SSID / Wi-Fi password** 填写 2.4 GHz 网络凭据。SSID 留空时启用离线模式。
- **PC Bridge snapshot URL** 填写 PC 的局域网 IPv4 地址，例如 `http://192.168.1.28:8765/api/v1/snapshot`。
- **PC Bridge poll interval (ms)** 默认 2000。**POSIX time zone** 默认 `CST-8`（UTC+8）。

在 PC 上从本目录运行 `python ../pc-bridge/server.py --host 0.0.0.0`。确认 PC 和板卡在可互访的局域网，Windows 防火墙允许该端口，并用浏览器访问配置中的 URL 确认返回 JSON。首次构建需要从 Component Registry 获取依赖。

```powershell
idf.py build
idf.py size
```

## 烧录与真机验收

用 USB 数据线连接板卡，在设备管理器核对新出现的 COM 口，再将下方 `COMx` 替换为该端口。串口监视器使用 115200 波特率。若自动进入下载模式失败，按住 BOOT 接入 USB，待下载端口出现后松开，再运行烧录命令。

```powershell
idf.py -p COMx flash monitor
```

1. 在环境光下检查 400×300 黑白画面，左右滑屏并逐次短按 USER，确认四页均可切换。
2. 用空 SSID 构建启动，核对 `OFFLINE`、持续走动的 RTC 时钟、SHTC3 读数和电量。电池百分比来自电压估算，首次有效样本约需 5 秒。
3. 用有效 Wi-Fi 配置启动。查看 `Wi-Fi has an IP address`、`PC Bridge online` 和 `SNTP time saved to RTC` 日志，核对本地时间、天气、AI 状态/用量和行情。
4. 停止并恢复 PC Bridge，再断开并恢复 Wi-Fi。确认远端数据离线后恢复，室内温湿度、电量、时钟、触摸和 USER 键在此期间继续工作。

官方 BSP 的 `pcf_init()` 每次初始化会写入工厂测试时间（2026-04-22 23:59:00）。离线冷启动从该时间开始走时。联网完成 SNTP 后，固件使用已校时的系统时钟并向 RTC 写入本地时间。运行期间断网后，已校时的系统时钟继续走时。
