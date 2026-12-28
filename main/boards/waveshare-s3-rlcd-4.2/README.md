# Waveshare ESP32-S3-RLCD-4.2 · App 化 UI 固件

基于 xiaozhi-esp32 fork，为 Waveshare ESP32-S3-RLCD-4.2（400×300 1-bit 反射式黑白屏）重构的
「页面框架 + 多 App」固件：**开机直达主菜单**，双键统一导航，AI 语音是第一交互入口，
语音 / 串口 / Web 配置三通道收敛到同一命令分发器。同一份 UI 源码可编译出浏览器 WASM
模拟器（见 [`sim/README.md`](sim/README.md)）。

> 旧"天气站"三页轮换布局已在工单 14（P1 收尾）整体拆除；旧音乐页已在工单 15 以真
> 音乐 App（本地 SD 播放 + AI 推流歌词双源）原位替换，legacy 页面全部清零。
> 框架契约、页面生命周期、"如何新增一个 App"等开发者文档见 [`ui/README.md`](ui/README.md)。

---

## 硬件特性

| 部件 | 型号 | 说明 |
|---|---|---|
| 主控 | ESP32-S3-WROOM-1-N16R8 | 双核 LX7 @240MHz，16MB Flash + 8MB PSRAM，WiFi 2.4G + BLE5 |
| 屏幕 | 4.2" RLCD（ST7305） | 400×300，1-bit 单色反射式，SPI，阳光可读、静态近乎零功耗 |
| 温湿度 | SHTC3 | I2C，±0.2°C / ±2%RH |
| RTC | PCF85063 | I2C，纽扣电池备份，断电走时 |
| 音频 | ES8311（放）+ ES7210（拾）+ MAX98357A 功放 | 双麦；ES7210 slot1 = DAC 回环参考（AEC 用） |
| 存储 | SD 卡（SDMMC） | 挂载 `/sdcard`；本地音乐 `/sdcard/music/*.mp3|wav`（工单 15）、番茄钟白噪音 `/sdcard/white-noise/*.mp3` |
| 电源 | 锂电池 + USB-C 充电 | ADC 电量检测（GPIO4，3:1 分压，EMA 滤波） |
| 按键 | KEY（GPIO18，顶部左）+ PWR（电源键，顶部中）+ BOOT（GPIO0，顶部右） | 交互由 KEY/BOOT 两键 + 语音完成；PWR 单击上电 / 长按断电，固件不可读、不参与交互 |

---

## UI 架构总览

```
┌────────────────────────────────────────────────────────────────┐
│ 三通道控制面（同一分发器，行为绝对一致）                            │
│   语音 MCP 工具 ─┐                                              │
│   串口命令(115200)─┼─→ ui/host/control_plane → UiRouter 投递      │
│   Web 配置页动作 ─┘        （ui/host，真机绑定层）                 │
├────────────────────────────────────────────────────────────────┤
│ 页面框架（ui/framework，硬件无关）                                │
│   PageRegistry（注册表驱动主菜单） + UiRouter（激活/返回栈/按键分发）│
│   KeyStateMachine（松手短按/长按/双击，与模拟器同一份实现）          │
├────────────────────────────────────────────────────────────────┤
│ App 页面（ui/apps，只依赖 LVGL API + 抽象服务接口）                │
│   menu / home / weather / worldclock / calendar / dayview        │
│   / settings / pomodoro / music / recorder / pics / memo         │
│   / webcfg / hello / listdemo（注册 15 页，ui_host.cc）            │
├────────────────────────────────────────────────────────────────┤
│ Page↔Services 唯一新接缝（services.h 13 类）：NavRouter /          │
│ SettingsStore / WeatherProvider / CalendarStore / MemoStore /    │
│ AudioControl / ChatFeed / ClockProvider / BatteryProvider /      │
│ EnvSensorProvider / SystemControl / WebConfigControl / PicsProvider│
│   真机 = ui/host/device_services.cc；模拟器 = Mock（假数据注入）    │
├────────────────────────────────────────────────────────────────┤
│ 板级宿主：CustomLcdDisplay（RLCD 驱动 + LVGL flush 按帧批处理）    │
│   + data_update_task（NTP/日程提醒/省电/心跳）+ compat 占位层       │
└────────────────────────────────────────────────────────────────┘
```

目录分层（板级根目录）：

| 路径 | 职责 |
|---|---|
| `waveshare-s3-rlcd-4.2.cc` | 板定义：I2C/传感器/SD/按键原始事件/MCP 工具（system.info、disp.*、pomodoro.*） |
| `custom_lcd_display.*` | 显示核心类：RLCD 驱动、LVGL、AI 消息/推流音乐桥接、省电 |
| `rlcd_driver.*` | ST7305 SPI 驱动（像素映射、整屏刷新、对比度 VCOM） |
| `compat_ui.cc` | 基类占位控件（隐藏）+ 全局低电量弹窗（浮于所有页面之上） |
| `data_update_task.cc` | 全局后台任务：框架重绘心跳 / NTP / 时间跳变保护 / 日程到点提醒 / 电池采样+低电量弹窗 / 省电检测 |
| `managers/` | 传感器、SD 卡、番茄钟内核、本地音乐播放内核（music_player，工单 15）、时间同步（time_sync）、时区 |
| `ui/framework/` | 硬件无关框架核心（可整体编入模拟器，include 审计强制零 ESP 依赖） |
| `ui/apps/` | 各 App 页面 + 纯逻辑模型（model 宿主可测） |
| `ui/host/` | 真机绑定：服务实现、控制面（MCP+串口）、Web 配置服务、宿主壳 ui_host |
| `ui/tests/` | 宿主断言测试 + include 审计 + contract 审计（不进固件） |
| `sim/` | 浏览器 WASM / Windows SDL 模拟器 + 模拟器测试 |
| `assets/` | 字体（alibaba 系列）、状态栏图标、天气图标、点阵世界地图 |

---

## App 清单与主菜单槽位表

主菜单 9 个固定槽位（注册表驱动：**页面已注册即点亮，未注册置灰占位**），
非槽位页面按注册序追加在末尾（隐藏名单除外）。当前固件注册 **15 个页面**
（9 槽位全点亮 + menu 自身 + 追加 5 页；源码实数核定 `ui/host/ui_host.cc`
注册表，工单 51/Q-05）。可见菜单 **12 条** = 9 槽位 + hello/memo/webcfg
（dayview/listdemo 在隐藏名单，网格排布 4×3 单页不翻页）：

| # | 槽位 id | 名称 | 状态 | 说明 |
|---|---|---|---|---|
| 1 | `home` | 主页 | ✅ | 主页仪表盘（工单 43）：时钟带/天气带/表情中区/备忘右列；AI 对话能力内嵌主页（旧独立 chat 页已随工单 47 拆除），对话激活（双击 BOOT/唤醒词）自动进入，结束自动退回；开机默认页 |
| 2 | `weather` | 天气 | ✅ | 和风直连：实况行 + 增强行（湿度/UV/风/日出日落）+ 今天起 5 列预报 |
| 3 | `worldclock` | 世界时钟 | ✅ | 点阵世界地图 + 三城市时间（NVS 持久化，POSIX TZ 自动夏令时） |
| 4 | `calendar` | 月历 | ✅ | 公历+农历+节气网格、日程高亮、1 小时内反白、底部"接下来 3 条日程" |
| 5 | `music` | 音乐 | ✅ | 双源音乐 App（工单 15）：本地 SD 列表/播放/模式/删除 + AI 推流歌词视图 |
| 6 | `pomodoro` | 番茄钟 | ✅ | 专注/休息倒计时 + SD 白噪音（业务内核 PomodoroManager 复用） |
| 7 | `recorder` | 录音机 | ✅ | 麦克风旁路采集写 WAV 到 SD（与唤醒词共存）+ 列表/回放/删除节奏（工单 16） |
| 8 | `pics` | 图片浏览 | ✅ | JPEG 解码 + Floyd/Bayer 抖动 1-bit 上屏，cover/contain，单页双视图（工单 17） |
| 9 | `settings` | 设置 | ✅ | 音量/对比度/菜单排布/天气城市/时区/12·24小时制/WiFi/SD卡/系统信息/版本/Web配置入口 |
| 追加 | `hello` | 示范页 | ✅ | 框架示范页（演示/验收用，工单 18 决策保留在菜单末尾） |
| 追加 | `memo` | 备忘 | ✅ | 无日期纯待办清单（≤8 条，NVS 持久化；主页右列同步、双击勾选，工单 43 顶替 listdemo 菜单位） |
| 追加 | `webcfg` | Web配置 | ✅ | 服务开启后显示 URL + 二维码（三入口：语音/串口/设置页） |
| 隐藏 | `dayview` | 日视图 | ✅ | 月历的单日时间线子视图（工单 41；入口 = 月历 KEY 长按/语音/串口，不进主菜单） |
| 隐藏 | `listdemo` | 列表演示 | ✅ | 列表交互（含删除节奏）演示页（工单 43 起不进菜单；保留注册供框架渲染测试） |

菜单排布：滑动（弹簧缓动，默认）/ 网格（4×3 分页），NVS 记忆（`ui/menu_layout`）。

---

## 按键终稿（全 App 统一语义）

全局规则：**短按一律松手时判定**（长按不会先误触发短按）；页面未消费的按键走全局兜底。
机身顶部 3 键（正面看屏幕从左到右：KEY — PWR — BOOT）：固件只读取 KEY（GPIO18）与 BOOT（GPIO0）；PWR 为电源锁存键（单击上电 / 长按断电），不接 GPIO、固件不可读，不参与交互。

| 按键 | 操作 | 全局语义（兜底） |
|---|---|---|
| BOOT（GPIO0，顶部右） | 短按 | 下一项 / 右移 |
| BOOT | 长按 550ms（2026-12-19 用户调优两轮终值，原 800ms） | 回主菜单（工单 30 修订终稿：直达主菜单并清返回栈；已在主菜单则无操作） |
| BOOT | 双击 | 开始/停止 AI 对话（对话中 = 打断播报） |
| KEY（GPIO18，顶部左） | 短按 | 上一项 / 左移 |
| KEY | 长按 550ms（2026-12-19 用户调优两轮终值，原 700ms） | 确定 / 选择 / 进入 |
| KEY | 双击 | 预留（音乐页工单 15 起启用：列表=播放选中曲 / 播放=模式循环） |

页面内特化（详见 `ui/README.md` 各 App 小节）：

- **主菜单**：BOOT/KEY 短按循环浏览（两端环绕），KEY 长按进入选中 App；置灰槽位进入被拒。
- **月历**：BOOT 短按下月、KEY 短按上月、KEY 长按回今天。
- **设置**：列表态 KEY 长按进入编辑；编辑态 BOOT 短按=-/KEY 短按=+、KEY 长按=确认、BOOT 长按=取消。
- **音乐**（工单 15，KEY 双击首次启用）：列表态 KEY 双击=播放选中曲、KEY 长按=删除节奏；
  播放态 BOOT 短按=暂停/恢复、KEY 短按=下一曲、KEY 双击=模式循环、KEY 长按=回列表；
  推流歌词态 KEY 长按=切本地列表（推流继续）。
- **列表删除统一节奏**（listdemo/音乐列表，后续录音/图片同）：长按 KEY 进待删（行闪烁）→ 再长按 KEY 真删 → BOOT 短按取消 → 4 秒无操作自动取消。
- 与唤醒词（"你好小智"）并存，语音永远是第一入口。

按键链路为**单路径**：iot_button 原始按下/松开 → `KeyStateMachine`（与模拟器同源实现）→
路由分发当前页 → 未消费走全局兜底。不存在第二套按键语义分支。

---

## AI 语音工具（MCP，AI 可见共 27 个）

语音、串口、Web 三通道同分发（spec 用户故事 43）。`self.*` 工具全清单：

### 导航与设置（控制面注册）

| 工具 | 参数 | 说明 |
|---|---|---|
| `self.ui.navigate` | `page`：menu/home/settings/calendar/dayview/worldclock/weather/hello/listdemo/memo/pomodoro/recorder/webcfg/music/pics（15 注册页；设备端工具描述由 PageIdList() 动态生成） | 打开/切换页面（"打开天气"；页面 id `menu` 也可开主菜单） |
| `self.ui.home` | — | 直达主菜单并清返回栈（"回主菜单/打开菜单"专用，工单 30） |
| `self.ui.back` | — | 仅返回上一级（单步退栈，不直达主菜单）；无历史时回主菜单 |
| `self.settings.get` | `key`（空串=列出全部）：volume/contrast/menu_layout/timezone/hour_format/sysinfo/version | 读设置（sysinfo/version 只读） |
| `self.settings.set` | `key`,`value`：volume 0-100 / contrast 13-21 / menu_layout slide·grid / timezone POSIX TZ / hour_format 24·12 / wifi reconfig·disconnect / sdcard remount / textcfg open | 写设置并立即生效；文本类配置引导走 Web 配置页 |
| `self.webconfig.open` | — | 开启 Web 配置页（屏显 URL+二维码，10 分钟无请求自动关闭） |

### 日程 / 时钟 / 天气（控制面注册）

| 工具 | 参数 | 说明 |
|---|---|---|
| `self.calendar.add` | `date`(YYYY-MM-DD 必填), `time`(HH:MM 可空=全天), `content`(≤48字节) | 添加日程（NVS 持久化，到点弹窗+提示音，提醒后不删条目；上限 20 条） |
| `self.calendar.list` | — | 列出全部日程（响应头带设备当前时间，供 AI 换算相对日期） |
| `self.calendar.remove` | `index`(1 起始，先 list 查号) | 删除一条 |
| `self.calendar.clear` | — | 清空 |
| `self.clock.set_cities` | `city1`,`city2`,`city3` | 世界时钟三城市（NVS 持久化，自动 DST） |
| `self.weather.refresh` | — | 手动触发和风直连刷新（后台执行不阻塞） |
| `self.weather.set_city` | `city` | 设置天气城市（GeoAPI 重解析 + NVS 持久化） |
| `self.weather.update` | `city`,`text`,`temp`[,`update_time`] | AI 覆盖入口：把 AI 查到的天气直接写上屏 |
| `self.parent.status` | — | 家长留言板状态（开关/配置/中转/游标/计数/最近错误；不含令牌与留言正文） |
| `self.parent.refresh` | — | 立即请求后台拉取家长留言（写入备忘并刷新待机主页） |

### 番茄钟 / 系统（板级注册）

| 工具 | 参数 | 说明 |
|---|---|---|
| `self.pomodoro.start` | `minutes`(1-120，默认25), `white_noise`(bool，默认true) | 启动并自动跳番茄钟页；白噪音放 SD `/sdcard/white-noise/` |
| `self.pomodoro.stop` | — | 停止；若正停留在番茄钟页则自动返回 |
| `self.pomodoro.pause` | — | 暂停/恢复 |
| `self.pomodoro.status` | — | 剩余时间与状态 |
| `self.system.info` | — | CPU/运行时长/SRAM/PSRAM/电池/WiFi（自然语言返回，AI 可播报） |
| `self.disp.network` | — | 重新配网 |
| `self.disp.switch` | `mode`: music/weather/pomodoro | 兼容入口，等价 `self.ui.navigate` |

### xiaozhi 核心自带（计入 27）

`self.get_device_status`、`self.audio_speaker.set_volume(volume 0-100)`、
`self.music.play_url(url,title,artist,lyric,lyric_url)`（AI 推流音乐，自动切音乐页）、
`self.screen.set_theme`。

> 另有 7 个 `user_only` 工具（reboot / upgrade_firmware / screen.snapshot 等）仅供
> xiaozhi.me 服务端管理通道，不出现在 AI 的 tools/list（27 个，5 页分页）里。
> 工单 18 真机核对基线为 25；家长留言板新增 self.parent.status/refresh 两个后为 27
>（含工单 30 的 self.ui.home 与兼容入口 self.disp.switch）。

---

## 串口命令全表（115200，与 MCP 工具同分发）

USB-Serial-JTAG 口静默行监听：直接发命令行，回显以 `ControlPlane` 标签输出。

| 命令 | 说明 |
|---|---|
| `screen <页面id>` / `navigate <页面id>` | 打开页面；不带参数 = 列出可用页面 |
| `back` | 返回上一页（无历史回主菜单） |
| `menuview slide\|grid` | 主菜单排布切换（NVS 持久化） |
| `settings [get <key> \| set <key> <值>]` | 设置读写；不带参数 = 列出全部 |
| `cal add <YYYY-MM-DD> [HH:MM] <内容>` / `cal list` / `cal rm <序号>` / `cal clear` | 日程（add 不带时间 = 全天条目） |
| `clock cities [c1 c2 c3]` / `clock list [关键词]` | 世界时钟三城市读写 / 候选城市查询 |
| `weather [status\|city [名]\|refresh\|set <city> <text> <temp> [time]\|key <值>\|host <值>]` | 天气状态/城市/刷新/AI 覆盖写入/Key/Host |
| `pomo start [分钟] [0\|1]` / `pause` / `stop` / `status` | 番茄钟 |
| `webcfg on\|off\|status\|selftest` | Web 配置服务开关与状态 |
| `parent status` / `parent on\|off` / `parent url <地址>` / `parent token <令牌>` / `parent poll` | 家长留言板：中转地址/设备令牌/启用开关（NVS `parent.*`，与 Web 同一校验）；`poll` 立即拉取；令牌不回显 |
| `key <boot\|user> <down\|up>` | 远程按键原始事件注入（验收脚本用；down 后延时再 up 可模拟长按/双击） |
| `voicetrig [文本]` | 远程触发语音会话/TTS（音频链路验收） |
| `qstat` | 音频队列水位快照 |
| `micmap [0\|1\|2] [秒] [音量]` | ES7210 4-slot 电平测绘（AEC 参考链路诊断）。工单 29 已修复崩溃路径：内部内存 <36KB 或最大块 <8KB 时拒绝执行（防 DMA 分配失败触发 esp_codec_dev 故意写空 panic）；复原路径回放生产 open/close 序列归还 TX DMA 链并做堆核算（残留 >2KB 显式告警）。真机 42 次运行（PA-on/off 各 10 连续）零崩溃、micmap 后 voicetrig 会话正常 |
| `refgain [db]` | MIC3 回环参考 PGA 运行期 A/B（诊断用，重开输入后恢复生产值 30dB） |
| `heapstat` | 内部 SRAM 水位（free/min/largest）+ WiFi rssi（工单 33 环境取证）+ 全部任务栈历史高水位 |
| `heapdump` | 内部堆空闲块直方图（工单 33）：摘要行 total_free/free_blocks/largest/alloc_blocks + 逐区域明细（输出较长），碎片化治理前后对照用 |
| `status` | 当前页面/框架状态/可用页面/空闲内存/刷屏统计 |
| `help` | 命令帮助 |

脚本化验收工具（仓库 `scripts/`）：`rlcd_serial_capture.py`（定时抓日志）、
`rlcd_serial_send.py`（`命令@延时` 批量注入）、`t26_session_loop.py` / `t26_soak.py`
（会话内存裁决）、`t24_leak_check.py`（MQTT 泄漏签名裁决）、`rlcd_flash.py`（烧录兜底）。

---

## Web 配置页

复杂文本（WiFi 密码、和风 Key、城市名）不在两键屏上输入，走手机 Web 页（spec 用户故事 38/39）：

1. **三入口开启**：语音"打开网页配置" / 串口 `webcfg on` / 设置页「Web配置」条目。
2. 屏幕（webcfg 页）显示 **URL + 二维码**，手机扫码直达（同一局域网）。二维码里带
   本次服务窗口的**会话令牌**（`?t=`），扫码即自动持证；手动输入屏显地址只能打开
   静态页面，读写配置的请求一律 403（工单 60）。
3. 页面覆盖：WiFi 凭据、天气 Key/Host/城市、世界时钟三城市、音量/对比度/时区/小时制、
   日程批量增删、备忘批量编辑、家长留言板（中转地址/设备令牌/启用开关）、固件信息、远程重启。
4. **10 分钟无请求自动关闭**；仅限局域网访问（用完即关不留尾巴）。**工单 60 加固**
   （处置与理由见 `docs/adr/0002-webcfg-config-plane-hardening.md`）：
   ① 全部 `/api/*` 端点需扫码得到的会话令牌，无/错令牌 → 403（CSRF 顺带消解）；
   ② 和风 API Key **只写不读**——GET 只回掩码形（前 4 + `***`）与"已配置"布尔，
   原值不出设备，页面输入框留空 = 不修改；
   ③ 天气 API Host 只接受和风官方域名（`*.qweatherapi.com` / `*.qweather.com`），
   配置页与设备执行双闸——防止把 API Key 发往自建/自签域名。
5. **内存警示（工单 32 裁决，2026-12-07）**：webcfg 服务运行 + 请求处理存在
   ~19-22K 内部 SRAM 瞬态；在当前平台期水位（空闲 ≈31-32K）下，合成请求突发与
   `webcfg selftest`（环回并发）的谷点会破 15KB 会话线（实测 9400 / 84），功能均
   优雅降级、selftest 全过（工单 60 起 selftest 由 7 项扩为 **13 项**：新增无/错
   令牌 403、静态页豁免、Key 掩码原值零出现、非官方 host 拒写等反向断言，
   **持令牌**跑真实路径、不开豁免通道）；优化移交 P3（与平台期 forensic 同票）。

---

## 浏览器模拟器

同一份 `ui/framework` + `ui/apps` 源码编译为 WASM，浏览器双击 `sim/wasm/web/index.html`
即得 400×300 黑白屏实时渲染：键盘模拟两实体键（含长按/双击）、模拟数据注入
（假天气/假日程/低电量）、PNG 截图导出。视觉验收不烧录。用法与键位映射见
[`sim/README.md`](sim/README.md)。

宿主断言测试（秒级，不烧录）：`pwsh -File ui/tests/run_tests.ps1`
（框架/模型宿主断言 + include 审计 + contract 审计 + 构建配置审计；断言数以
`run_tests.ps1` 实跑输出为准，工单 51 时点 10316 checks）。

**截图集导出工具（工单 18）**：`cmake --build sim/build/native --target rlcd_sim_shots`
后 `rlcd_sim_shots.exe <输出目录>`——脚本化走查 15 页 + 关键状态（主页两态/删除节奏闪烁/
天气极值/月历反白/日视图时间线/音乐双模式/备忘列表/按键反馈瞬时态）导出 32 张 400×300 PNG；设计基线入库于
[`docs/screenshots/`](../../../docs/screenshots/)（源码 `sim/tools/screenshot_dump.cc`）。
**23 号（`23_webcfg_qr.png`）口径（工单 60）**：QR 内容 = 裸地址 + 会话令牌，真机令牌每次
开启随机 → 真机 QR 字节不可复现；23 号仍是**字节基线**（模拟器用确定性 mock 令牌，可复现；
工单 60 一次性重抓：v2/25 模块/5px → v3/29 模块/4px，静区 4 → 6 模块），"每次不同"维度由
**形态断言**覆盖（宿主 `WebConfigModel::QrGeometryFor` 长度包络 + sim §12.2b 换令牌重渲染 +
`sim/tests/verify_qr.py` 版本无关化）。基线计数仍 **32 张**。

---

## 天气数据（和风直连）

- **数据源**：设备直连和风天气 API v1（工单 58 自 WebAPI v7 迁移——v7 于 2027-08-31
  停服、2026-12-20 起新用户不可用）：GeoAPI 城市解析（经纬度）+ current 实况 +
  daily 预报取 5 天 + hourly 逐小时，鉴权 header `X-QW-Api-Key`，TLS + gzip；后台任务
  30 分钟周期 + 手动触发，不阻塞 UI。
  **开机首刷错峰（工单 18）**：首拉延迟到开机后约 45s（原 15s+5s），避开激活 TLS /
  MCP tools/list 分页 / NTP 的 burst 窗口（实测重叠可把 boot min 打到 11.7K）。
- **配置链**：NVS（ns=`ui`：`weather.api_key` / `weather.api_host`(物理 key `weather.apihost`，
  NVS 15 字符上限) / `weather.city`）为准——Web 配置页 / 串口 `weather key|host|city` /
  语音 `self.weather.set_city` 三通道写入；未设置回退编译期 `secret_config.h` 出厂默认
  （占位值视为未配置 → 天气页显示引导页，提示先配 Key）。
- **降级**：断网/超时保留缓存并标记"缓存 · 更新于 HH:MM / MM-DD HH:MM 更新"（工单 40 绝对时间戳）；语音会话期间拉取自动让路 60s。
- `self.weather.update` 保留为 AI 覆盖入口（AI 查到的天气直接上屏）。

---

## 数据存储（NVS）

| Namespace | Key | 类型 | 说明 |
|---|---|---|---|
| `wifi` | `ssid`, `password` | string | WiFi 凭据（配网写入） |
| `ui` | `menu_layout` | string | `slide`/`grid`（缺省 slide） |
| `ui` | `contrast` | int | 屏幕对比度 VCOM 13..21（缺省 17 出厂最佳） |
| `ui` | `timezone` | string | POSIX TZ（缺省 `CST-8`） |
| `ui` | `hour_format` | string | `24`/`12`（缺省 24） |
| `ui` | `weather.api_key` / `weather.apihost` / `weather.city` | string | 和风配置（Web 页/串口/语音写入） |
| `ui` | `clock.city1..3` | string | 世界时钟三城市 |
| `ui` | GeoAPI 城市解析缓存 | string | LocationID/经纬度（城市不变零请求） |
| `calendar` | `items` | JSON | 日程数组 `[{"d":"2026-12-06","t":"15:00","c":"开会"}]`，`t` 空串=全天 |
| `calendar` | `migrated` | int | 旧 memo 一次性迁移完成标志 |
| `audio`(核心) | `output_volume` | int | 音量（AudioControl 即持久化） |

---

## 内存预算现状与红线（工单 19/23/24/25/26/27 治理成果）

第一期经历完整的内部 SRAM 治理闭环：**19** 定位唤醒词 PCM 缓冲滞留内部 RAM（迁 PSRAM，
minimal 从 152B 拉回 33KB）并立 **20KB 安全线**；**23** 建立页面常驻预算
（`kMaxResidentPages=1`，destroy-before-build + LRU + 退出全回收，页面切换峰值 = 单页
对象树）；**24** 修复 MQTT 失败路径泄漏死亡螺旋；**25** 回线（日历页 const 样式化
16.9→12.45KB、MCP 工具描述指针化 -9KB、任务栈瘦身，soak minimal 19548→20716 达标）；
**26** 语音会话足迹治理（AEC SR_HIGH_PERF、音频队列 PSRAM 化、分块刷屏消除 15K 瞬态、
LVGL 栈 8192）；**27** 修复 AEC 自触发循环（ES7210 MIC3 回环参考 PGA 被驱动重置为 0dB，
EnableInput 补写 30dB）。工单 14 拆除 legacy 天气站再回收常驻对象树与喂数路径。

**红线数值（回归必测，任一破线 = 回归失败）：**

| 红线 | 线值 | P1 实测（evidence/t14） | P2 收官静窗实测（工单 18，2026-12-07） | P3 工单 33 Wave1 后（2026-12-12） |
|---|---|---|---|---|
| boot 稳态 minimal internal free（AFE 探针） | ≥ 25KB (25600B) | **33468B** | **33468B** ✓ | **33468B** ✓（逐字节复现，AFE#1 创建瞬态为 boot 谷底） |
| boot 全程 min（含开机 TLS burst 瞬态） | ≥ 25KB | 26296-33468（12-06） | **16.3-17.6K**（8 次静窗 boot 带）；12-12 复测最差 **632B**（天气拉取窗） | **33468B** ✓（天气拉取瞬态 -20.6K→-7K，深谷消失；qw_http_* 打点佐证） |
| ≥10min soak（页面轮换+会话+TLS 叠加）minimal | ≥ 20KB (20480B) | 见 r5 soak 裁决 | 见工单 18 Comments（t26_soak 36min） | **33468B**（t26_soak 12 轮/32min 总裁决 GREEN：A 会话窗 min(free)=52139、B 零向下漂移、C 零坏签名零洪流、D 覆盖 1419s） |
| 语音会话窗 min(free) | ≥ 15KB (15360B) | **18044B**（12 采样） | **11.9-15.0K**；12-12 复测 **11483B**（RED） | **54439B** ✓（t26_session_loop GREEN，12 采样） |
| 推流会话 min | ≥ 15KB | 24172-30004（12-06 静窗） | **6688**（esp-aes 分配失败→优雅错误路径）；12-12 复测 **756B**（esp-aes 失败，整曲 7.8KB 即断） | **31412B** ✓（min(minimal) 口径；整曲 545KB 播放零失败；≥10 次冷启动成功率见工单 33） |
| MQTT 失败路径 | 零泄漏螺旋签名 | t24_leak_check 裁决 | t24_leak_check 裁决（工单 18 复跑） | GREEN（t26_soak 12 轮 C 项：零复位零坏签名，B 项零向下漂移） |
| AEC 自触发 | voicetrig 后零自身 TTS 复述 | GREEN（无 RED 签名） | GREEN（sweepC/D 会话零自触发） | GREEN（w1_session1：STT/TTS 语义正常，工单 27 修复不回退） |

> **工单 33 forensic 结论（2026-12-12，取代工单 18 水位注记）**：平台期下移主因 =
> **固件结构性常驻增长，非环境**。当日受控 A/B：RSSI -39 与 -85 两态空闲平台期同为
> 20.7-20.8K（环境假设对平台期排除；弱 RF 只加深瞬态谷点：-85 日 boot min 632B vs
> -39 日 2808B，并伴随 OTA TLS 失败）。历史 12-06→12-07"同固件"下移实为 **P2 合并点
> 增量**：t15 boot_merge.log（12-07 01:09 合并树首 boot）静态基座已 -19.1K
> （board_ctor_begin 251331→232203）、平台期 32683——44-51K 数据出自合并前分支构建；
> 12-07→12-12 再降 ~11K = t35 常驻任务（batt_cache/env_sensor）+ 菜单重做等累积。
> 最大单项 = 任务栈内部常驻（opus_codec 单体 24KB）。Wave1 六个音频/传感任务栈迁
> PSRAM（工单 37/38 WithCaps 模式）：平台期 20.7K→**59.5K**、largest 7168→**25600B**、
> free_blocks=28，四红线全数恢复（evidence/t33 base_*/w1_* 前后对照）。
> micmap t29 守卫（free≥36KB）在新平台期下恢复空闲态可执行。

观测工具：串口 `heapstat`（水位+rssi+全任务栈高水位）、`heapdump`（内部堆空闲块
直方图，工单 33）、`status`（刷屏统计）、`HeapProbe` boot 阶段打点 +
`qw_http_headers/body` 天气拉取瞬态打点（工单 33）、`qstat`（音频队列）。
页面驻留最重 = 菜单页（t35 视觉重做后 ~15-20KB，LVGL 小对象全落内部堆——
下一阶段碎片化治理候选：LVGL 池迁 PSRAM）；日历页 ~12.4KB（t25 瘦身后），
重建耗时 ≤60ms（全页 <300ms 目标内）。

---

## 分区与固件尺寸（`partitions/v2/16m.csv`）

| 分区 | 大小 | 现状 |
|---|---|---|
| ota_0 / ota_1 | 各 6MiB (0x600000) | app 实测 0x4bf730（4.75MiB，工单 33 Wave1 构建），**余量 21%**（0x1408d0） |
| assets | 3.875MiB (0xC20000 @ 0x3E0000) | generated_assets.bin ~2.7MB（emoji 等，运行时 mmap） |
| nvs / otadata | — | 常规 |

assets 烧录偏移由分区表自动解析（`esptool_py_flash_to_partition`），勿硬编码地址。

---

## 构建 / 烧录速查

完整环境说明（ESP-IDF v5.5.6、板型配置、国内镜像、烧录兜底、串口验证）见仓库根
[`AGENTS.md`](../../../AGENTS.md)。最短路径：

```powershell
$env:IDF_TOOLS_PATH='<IDF_DIR>\tools'
. '<IDF_DIR>\esp-idf\export.ps1'
idf.py build
idf.py -p COM10 flash          # 失败时兜底: python scripts/rlcd_flash.py --port COM10
# 串口验证（勿用 idf.py monitor，交互式不退出）:
python scripts/rlcd_serial_capture.py --port COM10 --seconds 45 --out boot.log --reset-first
```

首次编译前：`secret_config.h.example` 复制为 `secret_config.h`（和风 Key/Host、时区、NTP）。

**组件依赖版本治理（工单 51/Q-02）**：`main/idf_component.yml` 声明版本**范围**
（`~`/`>=` 等），仓库根 `dependencies.lock` 锁定**解析结果**并已入库——可复现构建
由 lock 治理（同一 commit 任何机器/CI 解析出同一组件版本集），克隆后直接构建、
无需人工干预。**升级步骤（单列执行，不与功能提交混批）**：

1. 需放宽/调整范围时改 `main/idf_component.yml`（保持范围式声明，勿随意钉死单版本）；
2. 删除 `dependencies.lock` 与 `managed_components/` → `idf.py reconfigure` 重新解析生成 lock；
3. 审查 `git diff dependencies.lock`：逐项核对版本跳变与上游 changelog（跨大版本升级单独评估）;
4. 全量门禁 `pwsh -File scripts/check_all.ps1` + 设备构建 `idf.py build` EXIT=0；涉及
   渲染/UI 组件（lvgl/esp_lvgl_port 等）另跑 WASM 重建 + 截图基线核对；
5. yml 与 lock 同一提交（message 注明组件名与旧→新版本），真机烧录轮复验后合入。

---

## 省电与功耗

- 5 分钟无操作（按键/对话）进入省电：后台任务与框架重绘心跳 1s → 5s 降频；任意活动即恢复。
- RLCD 静态显示几乎不耗电；刷屏按 LVGL 帧批处理（每帧仅一次整屏 SPI 推送，工单 05）。
- WiFi 省电：连接后 LOW_POWER (MAX_MODEM)。

---

## 故障排查

| 症状 | 排查 |
|---|---|
| 天气页显示引导页/不更新 | `weather status` 看 Key 配置与最近错误 → `webcfg on` 手机填 Key/Host → `weather refresh`；会话期间拉取自动让路 60s |
| 时间不准 | 联网后 NTP 自动同步（指数退避 5 次）；每 24h 重校准；检测到时间被篡改（偏差>2h）自动从 RTC 恢复；时区 `settings set timezone <TZ>` |
| 日程提醒不响 | `cal list` 确认条目带时间（全天条目不提醒）+ NTP 已同步；日志有"🔔 日程提醒"；提醒后条目不删除 |
| AI 对话自己跟自己聊 | 不应出现（工单 27 已修）；若复现：`refgain 30` 临时验证 + `micmap 0` 测绘回环参考电平，详见工单 27 Comments |
| 按键无反应 | `key boot down`/`key boot up` 串口注入验证链路；`status` 看当前页面 |
| 屏幕太淡/太深 | `settings set contrast 13..21`（VCOM，越高越深，缺省 17） |
| 低电量弹窗 | 放电 <20% 弹出（浮于所有页面之上）+ 提示音；回升 ≥25% 或充电自动隐藏 |
| WiFi 连不上 | 语音/串口 `settings set wifi reconfig` 重新配网；仅支持 2.4GHz |
| 连不上服务器 | `status` + 日志看 MQTT；工具面 `tools/list` 应为 27 个（5 页分页） |
| 家长留言收不到/不显示 | `parent status` 看开关/配置/最近错误；确认已部署 `tools/parent_board_bridge` 且设备可达、令牌一致；待机页显示“家· ”前缀；备忘满 8 条时按策略 A 自动覆盖旧项（最旧家长留言→最旧已完成普通→最旧未完成普通，`parent status` 显示“覆盖旧留言”计数） |
| 跑串口脚本后设备重启 | 预期：PC 端脚本**关闭串口**的瞬间 Windows 驱动复位本机 USB-Serial-JTAG（工单 18 实测三次秒级对齐）；非固件缺陷，人工使用不受影响 |

---

## 功能状态

**第一期已交付（P1，工单 01-14）**：页面框架 + 浏览器模拟器 + 主菜单（滑动/网格）+
AI 对话页 + 天气 App + 世界时钟 + 月历（农历/节气/日程）+ 设置 + Web 配置页 +
番茄钟收编 + 三通道控制面（MCP 24 工具/串口/按键同分发）+ 分区再平衡 +
内存治理闭环（19/23/24/25/26/27）+ legacy 天气站拆除（开机直达主菜单）。

**第二期（P2，工单 15-18）**：音乐 App（SD 本地双源播放，替换 legacy 音乐页）、
录音机（16kHz WAV 写 SD + 回放/删除）、图片浏览（JPEG 抖动 1-bit）、P2 收尾回归与文档。

**第三期 backlog**：Outlook 风格单日时间线。

---

## 相关文档与链接

- **最终用户手册（工单 18）**：[`docs/USER_MANUAL.md`](../../../docs/USER_MANUAL.md)
  （开箱/配网/按键/9 App/语音指令大全/串口/Web 配置/SD 卡/模拟器/常见问题）
- **页面截图集（设计基线）**：[`docs/screenshots/`](../../../docs/screenshots/)
- 框架开发者文档：[`ui/README.md`](ui/README.md)（契约/新增 App 指南/各 App 细节）
- 模拟器：[`sim/README.md`](sim/README.md)
- 构建环境：仓库根 [`AGENTS.md`](../../../AGENTS.md)
- [小智 ESP32 原项目](https://github.com/78/xiaozhi-esp32) ·
  [Waveshare Wiki](https://www.waveshare.com/wiki/ESP32-S3-RLCD-4.2) ·
  [ESP-IDF 编程指南](https://docs.espressif.com/projects/esp-idf/zh_CN/latest/)

## 许可证

本项目原创代码以 MITNC-1.0 发布（见 [LICENSE](../../../LICENSE)）；源自 xiaozhi-esp32 的部分仍适用其 MIT 许可（见 [LICENSE-xiaozhi-esp32](../../../LICENSE-xiaozhi-esp32)）。图形资产来自公有领域素材离线生成；农历/节气算法自写；
未从任何 GPL 项目移植代码。

---

**最后更新：** 2026-12-27（工单 51/Q-05：页数/服务数以源码实数核定——注册 15 页/
可见菜单 12 条/services.h 13 类；chat 残留三处清零（架构图/槽位表/navigate 参数表），
chat 页已随工单 43 主页升格 + 47 拆除退役）
（前次：2026-12-07 工单 18：P2 收官回归——按键终稿全表复测、
内存红线静窗复基线 + 天气首刷错峰、用户手册/截图集/人工补测清单交付）
