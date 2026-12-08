# Desk HUD（工作桌面提示台）架构与分期派单规范

目标硬件：**Waveshare ESP32-S3-Touch-RLCD-4.2B**（4.2 寸 400×300，1-bit 黑白无背光反射屏 ST7305 + CST836U 触摸 + PCF85063A RTC + SHTC3 温湿度 + 电池 ADC）。

## 1. 总体架构（三层解耦）

```text
apps/desk-hud/
├── prototype/                # 400×300 1-bit 浏览器交互原型（已就绪，用于先定排版）
│   └── index.html
├── pc-bridge/                # Windows 局域网轻量数据桥接服务（Python FastAPI/stdlib HTTP）
│   ├── server.py             # GET /api/v1/snapshot（统一聚合 JSON，2~10s 缓存）
│   ├── collectors/
│   │   ├── ai_usage.py       # 读取本机 ccusage-sync/out/ 或 ccusage CLI
│   │   ├── ai_status.py      # 读取本机 Codex state_5.sqlite / 进程状态 & Antigravity 状态
│   │   ├── weather.py        # 室外天气抓取（可配城市）
│   │   └── market.py         # 自选股市行情抓取（美股 / A股 / 指数 / 加密，可配置）
│   └── config.example.json
├── ui/                       # 纯 LVGL 9.5.0 C/C++ UI 层（零 ESP32 硬件依赖！）
│   ├── desk_hud_ui.h / .c    # 4 页 Tileview（时钟+温湿度 / AI状态 / AI用量 / 行情+分时详情）
│   └── desk_hud_model.h      # 与 PC Bridge 对齐的轻量数据结构体
├── simulator/                # PC 端 400×300 1-bit LVGL 模拟器（SDL2，复用 ui/ 实现 1:1 实时同步预览）
└── firmware/                 # ESP-IDF v6.0.2 真机固件（复用官方 esp32_s3_touch_rlcd_4_2b + esp_rlcd_st7305 + ui/）
```

## 2. 4 页核心功能与交互约定

| 页序 | 页面 | 核心信息 | 交互方式 |
| --- | --- | --- | --- |
| 0 | **时钟总览 (`HOME`)** | 超大时间 + 日期星期 + 室外天气 + 板载 SHTC3 室内温湿度 + 底部 AI/行情摘要条 | 左右滑切页；点按底部摘要条直达 AI 状态或行情页；点按天气刷新 |
| 1 | **AI 对话状态 (`AI LIVE`)** | Codex 与 Antigravity 实时状态（`RUNNING` / `WAIT INPUT` / `DONE` / `IDLE`）、任务标题与耗时；`WAIT INPUT` / `RUNNING` 反白高亮 | 左右滑切页；点按卡片展开/标记已读 |
| 2 | **AI 用量 (`USAGE`)** | 对接本机 `ccusage`：今日/本月总 Token 与折算费用、Codex vs Antigravity 占比条、近 7 日柱状图 | 点按总计卡片在「今日 / 本月」之间切换 |
| 3 | **股市行情 (`MARKET`)** | 4~5 个自选标的（名称、现价、涨跌幅：反白黑底=涨，白底黑框=跌） | 点按任意标的出现 1-bit 迷你分时折线浮层，再点返回 |

- **全局顶部状态栏（28 px）**：当前页签 + AI 实时胶囊（任意页都能一眼看到 `WAIT INPUT` / `RUNNING`）+ Wi-Fi 状态 + 电池电量（GPIO4 ADC）。
- **物理按键**：`USER`（GPIO18）短按循环切页。
- **PC 离线降级**：局域网连不上 PC Bridge 时，状态栏显示 `OFFLINE`，首页自动保留板载 **PCF85063A RTC 时钟 + SHTC3 室内温湿度**，不报错不白屏。

## 3. 分期派单计划（确认原型后依次派给 Codex）

1. **派单 1（PC 数据桥接 + 共享 LVGL UI + PC 400×300 实时模拟器）**
   - 交付可运行的 `pc-bridge/`（读取真实本机 AI 用量、Codex 状态、天气、自选行情）+ `ui/`（纯 LVGL 9.5.0）+ `simulator/`（Windows 下运行弹出 400×300 1-bit 实时预览窗，直接连本地 `pc-bridge` 联调）。
2. **派单 2（ESP-IDF `v6.0.2` 真机固件集成与构建验收）**
   - 在 `firmware/` 集成微雪官方 `esp32_s3_touch_rlcd_4_2b`、`esp_rlcd_st7305` 与 `ui/`，实现 Wi-Fi 配网/连接、HTTP 轮询 `pc-bridge`、RTC NTP 校时、SHTC3 采集、CST836U 触摸滑动/点按、GPIO18 切页、GPIO4 电池采样；本地跑通 `idf.py set-target esp32s3 && idf.py build` 输出可直接烧录的固件。
