# ESP32-S3-Touch-RLCD-4.2B Desk HUD

把 Waveshare ESP32-S3-Touch-RLCD-4.2B 放在桌边，一眼看时间、环境、AI 任务和期货行情，也可以控制扩展引脚和 iPhone 音乐。板卡负责显示、触摸和本地外设，电脑上的 Python 桥接服务负责聚合桌面与网络数据。

![ESP-IDF v6.0.2](https://img.shields.io/badge/ESP--IDF-v6.0.2-32576a) ![LVGL 9.5](https://img.shields.io/badge/LVGL-9.5-32576a) ![400×300 单色 RLCD](https://img.shields.io/badge/RLCD-400x300_1bit-333333) ![源码可阅](https://img.shields.io/badge/source-available-526b52)

| 七页巡览 | 全屏 K 线 | 黑胶与同步歌词 |
| :---: | :---: | :---: |
| ![七个导航图标依次点亮](docs/media/tour-pages.gif) | ![平移历史行情并切换周期](docs/media/kline-demo.gif) | ![播放进度与三行演示歌词](docs/media/music-lyrics.gif) |

动图取自浏览器原型的演示数据。三段动画分别展示左栏切页、每次平移 14 根 K 线，以及播放时逐句高亮的歌词。

## 硬件小白 5 步零基础点亮教程

![从准备数据线到 iPhone 音乐控制的五个环节](docs/media/quickstart-flow.svg)

**准备清单**　Waveshare ESP32-S3-Touch-RLCD-4.2B、一根**支持数据传输的 USB-C 线**和一台 Windows 电脑。纯充电线只能供电。16～32 GB FAT32 microSD 卡可选。下载并解压本仓库到无空格的英文目录，例如 `C:\desk-hud`。

### 1 · 先在电脑上玩

安装 Python 3，在仓库根目录打开 PowerShell，运行下方命令，保留这个窗口。在同一台电脑上打开 [400×300 实时预览](http://127.0.0.1:8765/)，点左侧图标切页，再点行情行打开 K 线。此步无需开发板。

```powershell
python apps/desk-hud/pc-bridge/server.py --host 0.0.0.0 --port 8765
```

### 2 · 安装编译环境

安装 VS Code，在扩展面板搜索 **ESP-IDF**，安装 Espressif 发布的扩展。按 Ctrl+Shift+P，通过 ESP-IDF 的安装向导安装工具链并选择 **v6.0.2**。用「文件 → 打开文件夹」选择仓库中的 `apps/desk-hud/firmware`，在 ESP-IDF 命令中将目标芯片设为 **esp32s3**。

### 3 · 告诉板子怎样找到电脑

电脑连接家里的 Wi-Fi，打开 PowerShell 输入 `ipconfig`，找到当前无线局域网适配器的 **IPv4 地址**。在 VS Code 按 Ctrl+Shift+P，打开 **ESP-IDF: SDK Configuration Editor**，找到 **Desk HUD Configuration**。填入 2.4 GHz Wi-Fi 名称、密码，并将快照地址设为 `http://<电脑IP>:8765/api/v1/snapshot`，将地址中的 `<电脑IP>`（含尖括号）替换为刚查到的 IPv4 地址，保存。凭据留在本机。

烧录后也可点屏幕顶栏 Wi-Fi，点「扫描」搜索热点，选中后用软键盘输入密码。这里扫描的是附近热点。

### 4 · 插线并烧录

先打开 Windows 设备管理器的「端口（COM 和 LPT）」，插入开发板，记下新增的 COM 号。在 VS Code 底栏选这个端口，烧录方式选 **UART**。点 ESP-IDF 的火苗烧录按钮，按提示编译并烧录；也可在命令面板选择 **Build, Flash and Monitor**。第一次构建会下载组件。看到板子重启后，在环境光下查看首页时钟，点左栏检查切页。

以后只改应用代码、分区布局相同时，在固件目录的 ESP-IDF 终端运行 `idf.py -p COMx app-flash`（换成实际端口）。只写应用可缩短更新时间，耗时取决于编译缓存和串口速率。

### 5 · 连 iPhone，设置电脑登录自启

在 iPhone「设置 → 蓝牙」中选择 **fatjiao DeskHUD** 配对，播放一首歌并打开板子的音乐页。声音从手机或耳机输出，板子显示曲名、控制播放，PC Bridge 按曲名和歌手查询同步歌词。

要让 Bridge 随 Windows 登录静默启动，先关闭手动运行的服务。按 Win+R 输入 `shell:startup`，在打开的文件夹新建快捷方式。目标填入以下格式，将两个路径换成本机实际的完整路径（用 `where.exe pythonw` 查找无窗口解释器）。双击快捷方式后打开预览页确认服务已启动。

```text
"C:\Python\pythonw.exe" "C:\desk-hud\apps\desk-hud\pc-bridge\server.py" --host 0.0.0.0 --port 8765
```

### 小白常见排坑

| 现象 | 怎么处理 |
| --- | --- |
| 找不到 COM 口 | 换已确认可传数据的线，直接插电脑 USB 口，拔插对照设备管理器。 |
| 烧录卡在连接阶段 | 关闭占用串口的监视器。按住 BOOT，短按并松开 RESET，再松开 BOOT。重新确认下载模式下的 COM 号并烧录。 |
| 顶栏显示 WiFi正常但没有数据 | 确认电脑与板子在同一可互访的 2.4 GHz Wi-Fi，关闭访客网络隔离。在电脑浏览器用局域网 IP 打开快照地址，应看到 JSON。允许专用网络中的板子通过防火墙访问 TCP 8765，保持 Bridge 运行。 |
| 网易云有声音却没有歌词 | 确认音乐页已有曲名和歌手，电脑能联网。若 iPhone 网易云版本提供「蓝牙设备显示歌词」，可尝试开启。板上三行歌词依赖 Bridge 查到匹配的带时间戳歌词，可换一首歌核对。 |

## 硬件与读屏

4.2 英寸 ST7305 反射式 LCD 通过 SPI3 显示 400×300 像素的 1-bit 黑白画面，无背光，请在环境光下使用。ESP32-S3 配备 16 MB Flash、8 MB OPI PSRAM、2.4 GHz Wi-Fi 和 BLE 5。CST836U 电容触摸、PCF85063A 实时时钟与 SHTC3 温湿度传感器共享 I²C（SDA GPIO 13、SCL GPIO 14）。触摸使用轮询，无独立 RST 或 INT。完整接口见[硬件基线](docs/HARDWARE.md)。

## 导航与状态

- 左侧 44×300 导航栏从上到下是首页、AI、用量、行情、电脑、IO、音乐。每个定制黑白图标有 44×42 的触控区，当前页显示黑底白图标。
- 右侧顶部 356×26 状态条显示当前页签。轻点 AI 状态胶囊直达 AI 页，轻点 Wi-Fi 状态打开配网。iOS 风格电池图标旁显示分段校准后的百分比，闪电由 USB 状态与电压趋势推断。板卡通过 GPIO 4 的 1/3 分压采样估算电量，没有独立充电状态脚。
- 上下滑动手势 / 左侧图标点按单帧无撕裂瞬切，适配无 TE 引脚的 16 Hz 反射屏。短按 USER（GPIO 18）也可切页。触摸每 10 ms 轮询一次。64×64 的 25% 稀疏网点模拟灰阶，LVGL 使用 `LV_DISPLAY_RENDER_MODE_DIRECT` 局部脏区重绘，同一帧只提交一次 SPI 发送。
- 14 px、1-bit 字库覆盖 ASCII、20,992 个基本区汉字、日语平假名／片假名／半角片假名、中日标点，以及西班牙语所需的 Latin-1 重音字符和倒标点。

## 七个页面

| 页 | 屏幕内容与操作 |
| --- | --- |
| 1 · 首页 | 网点灰底的 Bento 仪表盘。左侧反色大时钟卡显示日期、星期胶囊、时分秒和 PC 的 CPU／内存摘要。右侧两卡分别显示桥接服务从 Open-Meteo 获取的室外天气和板载 SHTC3 实测温湿度。点底部 AI 助手或期货卡进入对应页面。时钟支持 RTC 和联网校时。 |
| 2 · AI 状态 | Codex、Antigravity 各占一张圆角卡。状态胶囊旁显示任务标题，长标题单行省略。更新时间和来源帮助判断任务状态是否仍有效。底部状态条显示 PC Bridge 的连接情况。数据由电脑端采集或通过状态上报接口写入。 |
| 3 · 用量与额度 | 点「剩余额度」查看 Codex／AGY 双列数据。每列显示 5 小时与每周窗口的剩余百分比、重置倒计时和十格网点进度条，底部汇总今日 Token 和费用。点「Token统计」切换今日／本月统计、占比条和近七天柱状图。额度由 PC Bridge 读取本机数据，约 20 秒刷新，采集异常时使用可用缓存。 |
| 4 · 行情 | NQ、ES、BTC、GC、HSI、IF、IM 七行主力期货显示买一、卖一和涨跌幅。桥接端以约两秒节奏更新新浪行情，实际新鲜度取决于交易时段和上游。点任意行查看该合约的全屏 K 线。 |
| 5 · 电脑 | CPU、内存和磁盘各有进度条，同时列出已用／总内存 GB、剩余磁盘 GB 和系统运行时长。指标来自运行 PC Bridge 的电脑。 |
| 6 · IO | GPIO 1、2、3、17 各占一行。点「低」「高」输出电平，点「ADC」读取电压，点「PWM」输出并显示占空比。初次选择 PWM 为 50%，重复点按在 25%、50%、75% 间循环。GPIO 17 禁用 ADC 以避开 ADC2 与 Wi-Fi 冲突。接口为 3.3 V 逻辑，不耐 5 V。 |
| 7 · 音乐 | 与 iPhone 蓝牙配对后，通过 Apple Media Service（AMS）获取曲名和进度，通过蓝牙媒体控制操作手机，无需板载发声。黑底白卡上有同心纹路黑胶、播放唱针、蓝牙状态胶囊和进度条。桥接端按歌曲查询网易云 LRC，全宽区域同步显示前后共三行歌词，当前行黑底高亮，长文本平滑循环滚动。底部五键依次为音量减、上一首、播放／暂停、下一首、音量加，支持 HID 媒体键。 |

### 全屏 K 线

点行情行后，图表覆盖整个 400×300 屏幕。点「5分」或「日线」切换周期，每次最多请求 84 根历史 OHLC，单屏显示最多 42 根。高、中、低三条参考线对应右侧价格轴，左、中、右时间刻度标出当前区间。在图表内左右滑动，或点底部 `<`、`>`，每次平移 14 根，纵轴随可见数据重新计算。关闭弹窗返回行情表。

### 全屏 Wi-Fi 配网

点顶栏 Wi-Fi，扫描并选择附近的 2.4 GHz 热点。使用屏内键盘切换小写、大写和符号输入密码，提交连接。凭据保存在板上 NVS，重启后可复用。

## 在电脑上启动 PC Bridge

在仓库根目录运行以下命令，再用同一台电脑的浏览器打开[实时原型预览](http://127.0.0.1:8765/)。预览读取桥接数据，板上触摸、ADC 和蓝牙功能需要真机验证。

```powershell
python apps/desk-hud/pc-bridge/server.py --host 0.0.0.0 --port 8765
```

板卡和电脑需处于可互访的可信局域网，并允许板卡访问电脑的 TCP 8765 端口。只在本机预览可把监听地址改为 127.0.0.1。按需将 pc-bridge 下的 config.example.json 复制为 config.json，按本机情况填写城市、行情列表和用量数据路径。

| HTTP 接口 | 用途 |
| --- | --- |
| GET / | 浏览器原型 |
| GET /api/v1/health | 服务健康检查 |
| GET /api/v1/snapshot | 获取 AI 状态、用量、天气、盘口和电脑指标的聚合快照 |
| POST /api/v1/ai-status | 上报 AI 任务状态 |
| GET /api/v1/kline?symbol=IF&interval=5m&limit=84 | 查询合约 OHLC，周期支持 5m 和 1d |
| GET /api/v1/lyrics?title=歌名&artist=歌手 | 查询歌曲同步歌词，参数使用 URL 编码 |

## 构建、烧录与验收

使用纯 ASCII、无空格路径，在已激活 ESP-IDF v6.0.2 的终端中执行。工程使用 LVGL 9.5.0，启用 MINIMAL_BUILD 和 ccache。首次构建需要下载组件。

```powershell
cd apps/desk-hud/firmware
idf.py set-target esp32s3
idf.py menuconfig
idf.py build
idf.py size
```

在 **Desk HUD Configuration** 中设置 Wi-Fi SSID、密码及 PC Bridge snapshot URL，例如 `http://192.168.1.100:8765/api/v1/snapshot`，把地址换成电脑的局域网 IP。生成的 sdkconfig 和固件产物可能含有凭据，请保存在本机。

通过设备管理器确认板卡端口后，将 COMx 替换为实际端口。首次安装或分区表变化时运行完整烧录。相同布局下更新应用可用 app-flash。factory 应用分区起点为 0x10000，容量为 3 MiB。

```powershell
idf.py -p COMx flash monitor
# 后续仅更新应用
idf.py -p COMx app-flash
```

串口使用 115200 波特率。自动下载失败时按住 BOOT 接入 USB，出现下载端口后松开。在环境光下逐页检查导航、两种弹窗、K 线平移和板载温湿度。对照电脑预览检查桥接数据，再用配对的 iPhone 播放带歌词的歌曲验证媒体键与歌词同步。

## 仓库目录

| 路径 | 内容 |
| --- | --- |
| apps/desk-hud/firmware/ | ESP-IDF 工程、板级驱动、网络、蓝牙及扩展 IO |
| apps/desk-hud/ui/ | LVGL 页面、交互、数据模型与点阵字库 |
| apps/desk-hud/pc-bridge/ | Python HTTP 服务、采集器、配置样例及测试 |
| apps/desk-hud/prototype/ | 由 PC Bridge 提供的浏览器预览 |
| docs/ | 硬件基线、应用规格及 reference 下的官方原理图 |
