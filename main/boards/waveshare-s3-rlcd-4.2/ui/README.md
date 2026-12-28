# RLCD App 化 UI 框架（页面框架）

工单 02 交付的硬件无关页面框架。目标：把板级 UI 从"写死的天气站三页轮换"演进为
"页面注册表驱动的多 App 结构"，且**同一份页面源码可编入真机与浏览器模拟器**（工单 03）。

> 状态：工单 43 后（integration 已含 P1 收官 + P2 音乐/录音机/图片 + P2 收官回归 +
> 工单 46 PageChrome + **工单 43 主页仪表盘**）。
> 内置 15 个 App（**主菜单** + **主页仪表盘（启动页/根页/对话页三位一体，工单 43）** +
> **备忘（轻量待办，工单 43，顶替 listdemo 菜单位置）** + **AI 对话（旧页，保留注册、
> 菜单隐藏）** + **设置** + **世界时钟** + **月历** + hello 示范页 + listdemo 列表删除
> 节奏演示页（菜单隐藏） + **番茄钟** + **Web 配置页** + **音乐（双源）** + **录音机** +
> **图片浏览**）；按键状态机（设备/模拟器同源）、全局兜底语义、
> 删除节奏组件、控制面（MCP `self.ui.*` / `self.settings.*` / `self.calendar.*` /
> `self.clock.*` / `self.webconfig.open` 工具 + 串口命令 `menuview`、`settings`、
> `cal`、`clock`、`pomo`、`music`、`rec`、`webcfg`）、主菜单弹簧滑动/网格双排布（NVS 持久化）、
> 设置页（音量/对比度/排布/时区/小时制/WiFi/SD/系统信息/版本，NVS 持久化 + 即时生效，
> 工单 07；textcfg 条目工单 08 升级为“打开Web配置”动作）、世界时钟页（点阵世界地图 +
> 三城市当地时间/日期，POSIX TZ 独立换算含 DST，NVS 持久化，工单 11）、月历页（整月
> 网格 + 农历/节气标签 + 日程高亮 + 底部“接下来 3 条”反白，工单 10）、**AI 对话页 +
> 对话流自动进出**（ChatFeed 服务 + ChatFlowPolicy，工单 06）、番茄钟收编为框架 App
> （工单 13）、Web 配置页（按需 HTTP 服务 + 屏显 URL/二维码 + 手机浏览器全量文本
> 配置，10 分钟无请求自动关闭，工单 08）、**音乐 App（工单 15，双源：本地 SD 播放
> 列表/播放/模式/删除节奏 + AI 推流歌词视图，legacy 音乐页与全部 legacy 控件清零）**、
> **录音机 App（工单 16）**、**图片浏览 App（工单 17）** 已落地。其余业务 App 见后续工单
> （`.scratch/rlcd-ui-rebuild/issues/`）。

---

## 1. 目录分层

```
ui/
├── framework/          # 硬件无关核心（只依赖 C++ 标准库；page.h 用前置声明脱离 LVGL）
│   ├── key_event.h             # 按键事件枚举（Key / KeyAction / KeyEvent）
│   ├── key_state_machine.h/.cc # 按键状态机（工单 04 移入：设备与模拟器同源共享）
│   ├── key_semantics.h/.cc     # 按键语义标签单一事实源（工单 54：提示行+文字牌同源）
│   ├── key_feedback_model.h/.cc# 按键视觉反馈纯逻辑模型（工单 54：凸起/牌/脉冲时序）
│   ├── delete_rhythm.h/.cc     # 列表删除节奏组件（工单 04：框架级、可复用、纯逻辑）
│   ├── chat_flow_policy.h/.cc  # 对话页自动进出策略（工单 06：纯逻辑、tick 计数驱动）
│   ├── log_sink.h              # 日志注入接口（LogSink / UiLogf）—— 不依赖 esp_log
│   ├── page.h                  # Page 生命周期接口（前置声明 lv_obj_t，不 include lvgl.h）
│   ├── page_registry.h/.cc     # 页面注册表（注册/查找/顺序）
│   ├── services.h              # Page↔Services 抽象接口（11 个服务 + 数据结构）
│   ├── app_context.h           # 服务束（页面构造时注入）
│   └── ui_router.h/.cc         # NavRouter 实现：页面激活/返回栈/按键分发/全局兜底
├── apps/               # 各 App 页面（硬件无关；可依赖 LVGL API + framework/services 头）
│   ├── page_tick_timer.h       # 页内 tick 定时器共享组件（工单 34：6 页 250ms 样板收敛；依赖 lvgl.h 故落 apps 层）
│   ├── key_feedback_overlay.h/.cc # 按键视觉反馈覆盖层（工单 54：顶部凸起+文字牌+双击反馈，PageChrome 同层）
│   ├── menu_model.h/.cc        # 主菜单纯逻辑（工单 05：注册表→条目/环绕/置灰/布局持久化）
│   ├── menu_page.h/.cc         # 主菜单页（工单 05：滑动弹簧动画 + 网格排布）
│   ├── chat_model.h/.cc          # 对话视图模型（工单 06；chat_page 已于 47 R3 拆除）
│   ├── pomodoro_model.h/.cc    # 番茄钟纯逻辑（工单 13：PomodoroSource 抽象 + 文案/进度/格式化映射）
│   ├── pomodoro_page.h/.cc     # 番茄钟页（工单 13：业务内核复用 managers/pomodoro_manager）
│   ├── music_model.h/.cc       # 音乐双源纯逻辑（工单 15：MusicEngine 状态机 + MusicSource/Feed 抽象 + 歌词/格式化）
│   ├── music_page.h/.cc        # 音乐页（工单 15：列表/本地播放/推流歌词三视图 + 删除节奏）
│   ├── recorder_model.h/.cc    # 录音机纯逻辑（工单 16：RecorderSource 抽象 + WAV 头/序号/守卫/格式化）
│   ├── wav_format.h/.cc        # WAV/RIFF 头解析单一实现（工单 34：music_player/recorder_model 两来源统一，宿主可测）
│   ├── recorder_page.h/.cc     # 录音机页（工单 16：列表+删除节奏 / 录音视图电平条+走时）
│   ├── settings_model.h/.cc    # 设置纯逻辑（工单 07：条目表/值域/编辑态机/校验，宿主可测）
│   ├── settings_page.h/.cc     # 设置页（工单 07：列表/编辑/信息三态 + 即时生效）
│   ├── webcfg_model.h/.cc      # Web 配置纯逻辑（工单 08：URL 组装/空闲超时态机/分发映射表）
│   ├── webcfg_page.h/.cc       # Web 配置页（工单 08：URL + lv_qrcode 二维码 + 运行状态）
│   ├── calendar_model.h/.cc    # 月历纯逻辑（工单 10：网格/农历标签/时间窗/格式化/解析，宿主可测）
│   ├── calendar_page.h/.cc     # 月历页（工单 10：整月网格 + 日程高亮 + 底部 3 条反白）
│   ├── dayview_model.h/.cc     # 日视图纯逻辑（工单 41：时间→像素线性映射/滚动窗/车道分配/日期步进，宿主可测）
│   ├── dayview_page.h/.cc      # 日视图页（工单 41：Outlook 风格单日时间线，月历子视图）
│   ├── home_model.h/.cc        # 主页纯逻辑（工单 43：Grok 风 24 情绪映射表/脸几何纯函数/时钟带两态文案/b2 状态行组合+注册表/组合规则引擎，宿主可测）
│   ├── face_view.h/.cc         # Grok 风表情绘制件（工单 43：圆角矩形脸+胶囊眼 LVGL 控件池，大小两尺寸同一体系）
│   ├── home_combination.h/.cc  # 主页中央区组合架构（工单 43：HomeCombination 接口+注册表+组合 1 dashboard）
│   ├── home_page.h/.cc         # 主页仪表盘页（工单 43：四段式布局/两态过渡/启动默认页/对话页）
│   ├── memo_model.h/.cc        # 备忘纯逻辑（工单 43：≤8 条校验/未完成过滤/行格式化，宿主可测）
│   ├── memo_page.h/.cc         # 备忘 App（工单 43：完整列表+完成勾选+删除节奏，顶替 listdemo 菜单位置）
│   ├── pics_model.h/.cc        # 图片浏览纯逻辑（工单 17：几何/缩放灰度/分类/抖动/解码预算，宿主可测）
│   ├── pics_page.h/.cc         # 图片浏览页（工单 17：单页双视图 列表+查看，1-bit 抖动上屏）
│   ├── worldclock_model.h/.cc  # 世界时钟纯逻辑（工单 11：POSIX TZ/城市表/投影/配置模型）
│   ├── worldclock_page.h/.cc   # 世界时钟页（工单 11：点阵地图 + 三城市时间/标点）
│   ├── hello_page.h/.cc        # 示范页（工单 02）
│   └── list_demo_page.h/.cc    # 列表删除节奏演示页（工单 04；DeleteRhythm 集成范例）
├── host/               # 真机绑定层（唯一允许依赖 ESP-IDF/xiaozhi 核心；模拟器不编译）
│   ├── device_services.h/.cc   # 11 个服务的真机实现（NVS/Board/Application/WeatherManager）+ ChatFeed/MusicFeed 桥接
│   ├── pic_store.h/.cc         # 图片浏览真机绑定（工单 17：FATFS 扫描 + esp_new_jpeg 解码）
│   ├── control_plane.h/.cc     # 控制面门面（工单 04；工单 34 域拆分后仅留公开 API 装配/委托）
│   ├── control/                # 控制面域模块（工单 34 拆分，新命令只碰自己域文件）
│   │   ├── control_context.h/.cc   # 内部共享上下文（display/router/registry 访问器 + 小工具）
│   │   ├── command_registry.h/.cc  # 串口命令注册表 + help 片段组装 + 串口监听任务
│   │   ├── nav_commands.h/.cc      # screen/back/home/menuview/status + MCP self.ui.*
│   │   ├── settings_commands.h/.cc # settings get/set + ApplySettingKeyValue + MCP self.settings.*
│   │   ├── webcfg_commands.h/.cc   # webcfg on/off/status/selftest + MCP self.webconfig.open
│   │   ├── clock_commands.h/.cc    # clock cities/list + MCP self.clock.set_cities
│   │   ├── weather_commands.h/.cc  # weather status/city/refresh/set/key/host + MCP self.weather.*
│   │   ├── calendar_commands.h/.cc # cal add/list/rm/clear + MCP self.calendar.*
│   │   ├── memo_commands.h/.cc     # memo add/list/done/clear + MCP self.memo.*（工单 43）
│   │   ├── pomodoro_commands.h/.cc # pomo start/pause/stop/status
│   │   ├── music_commands.h/.cc    # music 本地控制 + stream/streamstop（AI 推流）
│   │   ├── recorder_commands.h/.cc # rec status/start/stop/list/play/stopplay/del/tap
│   │   └── diag_commands.h/.cc     # key/voicetrig/qstat/micmap/refgain/heapstat/heapdump
│   ├── web_config_server.h/.cc # Web 配置 HTTP 服务（工单 08：esp_http_server + 空闲超时）
│   ├── webcfg_index.html       # 单文件配置页（EMBED_FILES 内嵌固件，零外部 CDN）
│   └── ui_host.h/.cc           # 宿主壳：服务+注册表+路由+按键状态机，桥接 Display/Schedule
└── tests/              # 宿主端断言测试（MinGW g++，不进任何固件目标）
    ├── test_framework.cc      # 注册表/路由/投递分离/按键分发/删除节奏/全局兜底/三通道一致性
    ├── audit_includes.py      # include 审计：强制 framework/apps 零硬件依赖
    ├── run_tests.ps1          # 一键跑测试 + 审计
    └── README.md              # （本文件在 ui/README.md）
```

**依赖方向（严格单向）**：`apps → framework ← host`。
`framework` 不 include `apps`/`host`/任何 ESP-IDF 头；`apps` 可 include `framework`
头、`<lvgl.h>` 与其它 `apps` 头（同层互引放行：页面消费纯逻辑 model、PageChrome/
PageTickTimer 等共享组件——白名单即 `audit_includes.py` 的 apps 头全集）；
只有 `host` 可以 include `application.h`/`board.h`/`custom_lcd_display.h`/`settings.h`/`managers/*` 等。
`ui/tests/audit_includes.py` 每次跑测强制校验这条边界。

---

## 2. 三个核心契约

### 2.1 Page 生命周期（`framework/page.h`）

每个 App 继承 `Page`，实现统一生命周期：

| 方法 | 何时调用 | 约定 |
|---|---|---|
| `Id()` | — | 唯一标识字符串字面量（`"hello"`/`"weather"`），进程生命周期稳定 |
| `Title()` | — | 主菜单显示名（工单 06） |
| `Build(parent)` | 激活时惰性调用（**可重入**，工单 23 起） | 在 `parent` 下建本页面根容器 + 全部控件；根容器**初始 HIDDEN**；被 `Destroy()` 回收后重进会再次调用——逻辑状态初始化放构造函数，不得放 Build |
| `OnEnter()` | 成为当前页 | **显示**根容器 + 刷新一次数据 |
| `OnLeave()` | 让出当前页 | **隐藏**根容器（可停页内动画/定时器） |
| `Destroy()` | 常驻预算驱逐时（`OnLeave` 之后） | 销毁整棵对象树 + 页内 lv_timer/动画 + 清"变化才写"渲染缓存；返回 `true`=已销毁可重建；默认实现返回 `false`=不支持销毁（永久驻留，向后兼容） |
| `OnKey(key)` | 当前页收到按键 | 返回 `true`=已消费；`false`=交全局兜底语义（工单 04） |
| `OnRedraw()` | 宿主周期投递（真机 1Hz/省电 0.2Hz） | 刷新时钟/运行时长等周期内容 |

**可见性由页面自己管**：框架核心不调用任何 LVGL API，只负责"何时调 Build/Enter/Leave/Key/Redraw/Destroy"。

**常驻内存预算（工单 23）**：`UiRouter::kMaxResidentPages = 1`——同时驻留（已 Build
未 Destroy）的页面上限。切页时**先销毁旧页再构建新页**（destroy-before-build，峰值
内存不叠加两棵对象树）；退出框架（返回栈空的 back）时**全部销毁**，内存回基线
水位（直击工单 10"退出框架 + WiFi TLS 重连"叠加窗口跌破 20KB 安全线的问题；
工单 14 起退出后宿主回调自动重建主菜单——根页面常驻，设备无 legacy 停留态）。
状态策略：`Destroy` 只清**视图**（对象树/定时器/动画/渲染缓存）；逻辑/业务状态归
页面成员自持，重进后由 `OnEnter` 既有语义决定复位（月历视图月/设置编辑态）或沿用
（hello 计数、listdemo 条目、菜单选中位）。驱逐/重建有 `page evicted` /
`page build begin|end` 日志（真机串口时间戳差 = 重建耗时，目标 <300ms）。

### 2.2 锁模型：调用方持锁（`framework` 绝不自锁）

- 框架生命周期 API（`UiRouter::Execute*`、页面 `Build/OnEnter/...`）约定为**"调用方已持显示锁"**。
- 真机侧：宿主壳的 executor 在 `Application::Schedule` 回主循环后、执行前包一层 `DisplayLockGuard`
  （见 `host/ui_host.cc` 的 `DeviceExecutor`）。
- 模拟器侧：单线程主循环 pump，天然无竞争，直接调。
- **页面代码内部绝不自锁**（不碰 `lvgl_port_lock`/`DisplayLockGuard`）——否则真机侧死锁。
  这条是硬约束：现固件已有 `showing_system_info_` 锁竞争前科（见探索笔记 02）。
- **UI 路径只读服务缓存，持显示锁时不做阻塞硬件读取**：页面/状态栏等运行在持显示锁
  上下文的代码，只消费服务接口的缓存快照；I2C/ADC/flash 等阻塞硬件采样一律由服务实现
  侧的后台任务完成并写入原子/互斥缓存（getter 纯读、永不阻塞）。依据：工单 35 真机三次
  并发事故的同源教训——EnvSensor 首版在 UI 线程读 SHTC3（I2C）与 DataUpdateTask 锁序
  反转死锁（修复 20f8e16：采样后台任务化），Battery 首版在 UI 线程读 ADC（oneshot +
  curve-fitting cali）挂死菜单 Build 致白屏（修复 e488258：后台采样 + atomic 缓存）。
  新增服务/页面时沿用该模式：硬件采样进后台任务，UI 侧只读缓存。

### 2.3 线程模型：投递 / 执行分离

`UiRouter` 把"分发"与"执行"拆成两侧：

- **投递侧（任意线程）**：`NavigateTo` / `GoBack` / `GoHome` / `PostKey` / `PostRedraw` / `PostCommand`。
  把命令交给注入的 `executor`，由 executor 保证"稍后在 UI 线程执行"。
  - 真机 executor = `Application::Schedule(...)` + `DisplayLockGuard`（回主循环持锁执行）。
  - executor **绝不允许内联同步执行**（否则 `OnKey` 内导航会重入）。
  - 框架未激活时 `PostKey`/`PostRedraw` 内部短路（默认固件按键路径**零额外开销**）。
- **执行侧（UI 线程 + 持锁）**：`ExecuteNavigate` / `ExecuteBack` / `ExecuteHome` / `ExecuteKey` / `ExecuteRedraw`。

因此**四个入口（按键 / MCP 工具 / 串口 / Web 配置）都调同一个投递 API**，行为一致
（spec 用户故事 43；MCP/串口已接入，见 §2.6，Web 配置页在后续工单）。

### 2.4 按键链路与全局兜底（工单 04）

```
iot_button 原始按下/松开（板级 .cc，去抖后）
  → host::PostRawKey(key, pressed)                    [ui_host.cc，互斥锁保护]
  → KeyStateMachine（ui/framework，设备与模拟器同一份 .cc）
      · 短按：一律松手判定，且等双击窗口(400ms)期满无第二击才发
      · 长按：按住到阈值即发（双键统一 550ms，2026-12-19 用户调优两轮终值；原 BOOT 800/KEY 700），
        一次按住只发一次
      · 双击：窗口内第二击按下即发；该序列两击均不再发短按，
        第二击即使长按也不发长按（双击已终结序列）；三连击 = 双击 + 独立短按
      · Tick 由按需启动的 esp_timer(10ms) 驱动，无按键序列时零唤醒
  → 语义 KeyEvent → UiRouter::PostKey → ExecuteKey
      · **KeyObserver 单点注入（工单 54）**：页面分发前先通知观察者
        （KeyFeedbackOverlay：顶部凸起/文字牌/双击反馈，见 §2.19）
  → 当前页 OnKey
  → 页面未消费 → 路由全局兜底（ApplyGlobalFallback，spec 修订终稿，工单 30）：
      · BOOT 长按 = 回主菜单（ExecuteHome：直达 menu 并清空返回栈；已在主菜单则无操作）
      · BOOT 双击 = AudioControl::ToggleChat()（开始/停止对话；对话中即打断）
      · 其余键未消费即静默丢弃（BOOT 短按=下一项 / KEY 长按=确定 属页面语义）
```

页面想覆盖兜底语义（如月历页 KEY 长按=回今天）就在 `OnKey` 里消费并返回 `true`。
兜底 AudioControl 由宿主注入：真机 `router.SetFallbackAudio(DeviceAudio())`，
模拟器 `SetFallbackAudio(&mocks_.audio)` —— 两端语义同源。

### 2.5 列表删除节奏（DeleteRhythm，框架级复用组件）

spec 终稿统一节奏，`framework/delete_rhythm.h`（纯逻辑、宿主可测、回绕安全）：

**长按 KEY 进待删（行闪烁）→ 再长按 KEY 真删 → BOOT 短按取消 → 4 秒无操作自动取消**

集成模式（完整范例见 `apps/list_demo_page.cc`，后续音乐/录音/图片列表照抄）：
```cpp
// 构造时绑定回调（数据/视觉动作在页面，节奏判定在组件）
rhythm_.on_enter_pending = [this] { RefreshList(); };   // 开始闪烁选中行
rhythm_.on_cancel        = [this] { RefreshList(); };   // 停止闪烁
rhythm_.on_confirm       = [this] { DeleteSelected(); };// 真删
rhythm_.can_enter        = [this] { return !items_.empty(); };  // 页面闸门

bool OnKey(const KeyEvent& key) override {
    if (rhythm_.OnKey(key, NowMs())) return true;  // 节奏已消费
    // ... 页面自身语义（短按导航等）
}
void OnRedraw() override { rhythm_.Tick(NowMs()); RefreshList(); }  // 超时兜底
```
闪烁视觉：待删态选中行以 `rhythm_.BlinkVisible(now)`（250ms 半周期）在
"反白/正常"间交替；listdemo 用一个 250ms 的 `lv_timer`（OnEnter 恢复/OnLeave 暂停）
驱动重绘，比 1Hz OnRedraw 更顺滑，且 Tick 超时判定更精确。
待删态收到**其它语义键**：取消待删并放行（页面继续正常处理该键）。
**屏显纪律（工单 43 R2 批注 1）**：待删态的用户引导**只由底部 5×7 提示行承载**——
页面在待删态把提示行切到 `DeleteRhythm::kPendingHint`（"Hold K delete  B cancel
4s auto"，单一来源常量），取消/确认后回切视图文案；行内状态行不再重复节奏文案
（memo/music/recorder/pics 已统一；listdemo 为节奏教学示范页保留行内文案）。

### 2.6 控制面与 legacy 共存边界（工单 04 建立；工单 14 收敛为单路径）

**控制面**（`host/control_plane.cc` 门面 + `host/control/` 各域命令模块，工单 34 拆分）
——MCP 与串口共用同一组处理函数（`HandleNavigate/HandleBack` 等，按域落在
`control/*_commands.cc`），内部只调 `UiRouter::NavigateTo/GoBack` 投递入口：

| 通道 | 入口 | 线程 |
|---|---|---|
| MCP 语音 | `self.ui.navigate(page)` / `self.ui.home`（回主菜单，工单 30） / `self.ui.back`（工具描述带页面 id 枚举与三者选路指引）；`self.settings.get(key)` / `self.settings.set(key,value)`（工单 07，描述带 key 枚举与值域）；`self.webconfig.open`（工单 08，开 Web 配置服务+跳 QR 页） | 协议接收线程 → 投递 |
| 串口 | `screen <page>` / `home`（工单 30） / `back` / `menuview slide|grid` / `settings [get <key>|set <key> <值>]`（工单 07，参数保留大小写） / `webcfg on|off|status`（工单 08） / `key <boot|user> <down|up>` / `status` / `help`（USB-Serial-JTAG） | ui_console 任务 → 投递 |
| 按键 | §2.4 链路 | iot_button/esp_timer → 投递 |
| Web 配置页 | POST /api/settings 等 REST 端点 → `ApplySettingKeyValue`（与串口/MCP **同一函数**，见 §2.12） | httpd 任务 → 投递 |

`menuview`（工单 05）：写 SettingsStore（NVS `ns="ui" key="menu_layout"`，值
`slide`/`grid`）后经 `UiRouter::PostTask` 把"重读并应用排布"投递到 UI 线程即时生效；
不带参数查询当前排布。设置页 UI（工单 07，已落地）与 MCP `self.settings.set` 写同一
ns/key 即自动生效，无需新胶合。

`settings`（工单 07）：与 MCP `self.settings.get/set` 共用同一组处理函数
（`HandleSettingsGet/HandleSettingsSet`）；值类 key 的校验/持久化复用
`SettingsModel`（与设置页 UI 完全同一套值域），落盘后经 `SystemControl::ApplySetting`
即时生效。**参数保留原始大小写**（POSIX TZ 串如 `PST8PDT` 大小写敏感，不走
TrimLower）。key 清单与值域见 §2.8。

`key <boot|user> <down|up>`（工单 05 真机验收脚本用）：远程按键注入，与 iot_button
回调走**同一条** `host::PostRawKey` 链路（同源状态机 → 语义事件 → 页面），仅省去
GPIO 去抖；长按时序由发送侧控制（down/up 间隔 = 按住时长），配合
`scripts/rlcd_serial_send.py` 的 `命令@延时` 后缀可脚本化走查全部按键语义。

串口共存决策：本板 USB 口同时是日志口（sdkconfig primary=UART0 +
secondary=USB_SERIAL_JTAG）。esp_console REPL 仅当 primary console 为 USB-JTAG
时才编译（IDF 约束），且会引入 linenoise/改控制台配置；故采用**静默行监听**：
RX 走 `usb_serial_jtag` 驱动环形缓冲，输出全走日志通道（`CMD> xxx` + 结果行），
命令与回执都留在串口抓取日志里，与日志输出天然共存，不改任何 sdkconfig。

**legacy 共存边界（工单 15 contract 后 legacy 全清零）**：
- 旧天气站三页轮换、`IsFrameworkPageActive()` 双路径守卫、`SetLegacyPagesVisible`
  显隐机制已随工单 14 contract 整体拆除；旧音乐页（`music_ui.cc` +
  `host/legacy_music_page.*` 过渡包装 + Display 持有的 `music_*` 控件树 +
  DataUpdateTask 的温湿度/状态栏/AI 卡片喂数）已随工单 15 整体拆除
  （审计脚本 `ui/tests/audit_contract.py` 守门，58 个禁用符号 + 6 个禁用文件零出现）。
- **开机默认 = 框架主菜单**（`ui_host.cc` Initialize 末尾 `ExecuteNavigate(menu)`），
  框架常驻激活；按键语义事件唯一来源 = KeyStateMachine（单路径）。
- 退出框架（返回栈空的 GoBack / `back` 命令；工单 30 起 BOOT 长按兜底=回主菜单，
  不再退出框架）：当前页 →
  nullptr → 宿主回调**自动重新导航回主菜单**（与模拟器 sim_app 同款门面策略，
  主菜单即根页面，设备永不停在黑屏/无主状态）。
- AI 推流音乐（application.cc `PlayMusicFromUrl` 链路，零改动保留）：
  `SwitchToMusicPage/SwitchToWeatherPage` 走统一路由（NavigateTo("music")/GoBack），
  `SetMusicInfo/SetMusicLyric/SetMusicProgress` 桥接进 MusicFeed 缓存，
  由框架音乐页推流视图轮询呈现（见 §2.16）。

### 2.7 主菜单（工单 05）

`apps/menu_page.*`（渲染）+ `apps/menu_model.*`（纯逻辑，宿主可测）。注册 id
`"menu"`，最先注册；**开机默认直达**（模拟器与真机同款门面页，工单 14 起真机
boot 亦直达菜单），亦经 `screen menu` / MCP navigate 进入。

**条目生成（注册表驱动）**：spec 主菜单顺序的 9 个固定槽位在前——
`home` 主页（工单 43 由 `chat` 槽位更名升格）/ `weather` 天气 / `worldclock` 世界时钟 /
`calendar` 月历 / `music` 音乐 / `pomodoro` 番茄钟 / `recorder` 录音机 / `pics` 图片浏览 /
`settings` 设置（**槽位 id 即后续工单的注册契约**：注册后槽位自动点亮）；
注册表中非槽位、非菜单自身的页面按注册序追加在末尾（hello/memo/webcfg 走此通道，
工单 05 决策：追加展示而非隐藏）；**例外：`MenuModel::IsMenuHidden` 隐藏名单**
（工单 41/43 决策：`dayview` 是月历的单日子视图、`chat` 是工单 43 被主页升格替代的
旧对话页、`listdemo` 的菜单位置由备忘 App 顶替——三者注册表可达（`screen <id>` /
MCP navigate）但不占菜单条目，listdemo 供框架渲染测试——保持 12 条、网格排布
4×3 单页不翻页，不扰动工单 35 菜单视觉验收基线）。未注册槽位 = **置灰占位**：可选中、进入被拒
（KEY 长按时底部提示"尚未上线"+ `reject_count` 计数）。

**键位**：BOOT 短按=下一项、KEY 短按=上一项（两端环绕）；KEY 长按=进入选中
App（`NavigateTo`）；BOOT 长按/双击不消费 → 全局兜底（主菜单上 BOOT 长按 =
home 幂等无操作，工单 30；双击 = AI 对话——主菜单即根页面，不吞键）。

**排布**：滑动（默认，水平条目带弹簧缓动动画：自写二阶欠阻尼曲线 ζ=0.5、
过冲≈18%、480ms，动画中再导航从当前位置重定目标）/ 网格（4×3 分页）。
持久化 NVS `ns="ui" key="menu_layout"` 值 `slide`/`grid`；切换入口：串口
`menuview slide|grid`、模拟器面板按钮（`_sim_menu_layout`）、设置页 UI（工单 07）。

**1-bit 置灰视觉**：2×2 棋盘抖动图块平铺（阈值管线下呈中性灰）。半透明混合
（LV_OPA）在 RGB565→1-bit 阈值化后不可控（50% 混合仍判白），故不用。

**LVGL 单色性能优化（真机）**：`custom_lcd_display.cc` 的 flush 回调按帧批处理——
像素先累积进 DispBuffer，帧末（`lv_display_flush_is_last`）才 `RLCD_Display()`
整屏推送；优化前每次脏区 flush 都推一次整屏（动画一帧多推 → 卡顿）。
`-DRLCD_FLUSH_BATCH=OFF` 回退基线做 A/B；实测计数经 `status` 命令读取
（flush/整屏/末帧/峰/平均耗时/帧隔）。

**SRAM 预算（工单 19 硬指标 minimal internal ≥20KB）**：LVGL 小对象在
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048` 规则下全落内部 RAM。菜单初版同时建
两套排布 + 圆点（~100 对象）把 minimal 拉到 19.9KB（破线，且与两次静默重启时间
重叠）。对策：① 只构建当前排布控件（滑动 44 对象 / 网格 36 对象互斥，切换时销毁
另一套）；② 去圆点对象（位置用右上计数表达）。实测（COM10，最终固件）：菜单
激活 free 34.7KB / minimal 29.3KB（优化前 22.0/19.9；legacy 基线 48.7/33.5，
240s 空闲零漂移）。

**动画帧率实测**：真机弹簧动画 ≈6–14fps（S3 SW 渲染 + lvgl_port 50ms 周期，
渲染受限；动画期间每帧整屏推送=1），模拟器 30fps。主观手感需人工目视（见
工单 05 Comments 遗留 1）；候选提速手段（lv_snapshot 预渲染/关抗锯齿/降帧）
记录在工单 Comments，未实施。

### 2.8 设置 App（工单 07）

`apps/settings_page.*`（渲染，三态：列表/编辑/信息）+ `apps/settings_model.*`
（纯逻辑，宿主可测）。注册 id `"settings"`（§2.7 槽位契约，注册即点亮主菜单槽位）。

**条目表（key 即 MCP `self.settings.*` / 串口 `settings` 的对外契约）**：

| key | 类型 | 取值 | 存储（NVS ns="ui"） | 即时生效路径 |
|---|---|---|---|---|
| `volume` | int | 0-100（step 5） | 无自有 key：codec NVS `audio/output_volume`（AudioControl 自持久化） | `AudioControl::SetVolume` |
| `contrast` | int | 13-21（0x0D-0x15，缺省 17=0x11 出厂最佳） | `contrast`（int） | PostTask → `rlcd()->SetContrast`（VCOM 0xC0，与 flush 同占 SPI 故投递 UI 线程） |
| `menu_layout` | choice | slide/grid | `menu_layout`（工单 05 契约） | PostTask → `MenuPage::ReloadLayoutFromSettings` |
| `timezone` | choice+自定义 | 预设 CST-8/JST-9/KST-9/PST8PDT/MST7MDT/CST6CDT/EST5EDT/UTC0；MCP/串口另接受任意 POSIX TZ 串 | `timezone`（string） | 统一入口 `managers/timezone_config.h::ApplyTimezoneEnv()`（setenv+tzset，NVS 优先）；data_update_task/sensor_manager/DeviceSystem 三处调用，防 NTP 同步覆盖 |
| `hour_format` | choice | 24/12 | `hour_format`（string） | 音乐页时钟分钟内跟随（data_update_task 每分钟读）；设置页标题时钟即时 |
| `wifi` | action | reconfig（热点配网，同 `self.disp.network` 路径）/ disconnect（停连接不删凭据） | 不落盘 | `WifiBoard::EnterWifiConfigMode` / `WifiManager::StopStation` |
| `sdcard` | action | remount（无卡/失败有屏上错误提示） | 不落盘 | `SdcardManager::remount()`（工单 07 新增） |
| `sysinfo` | info（只读） | CPU/内存/电池/WiFi/运行时长，数据源与 `self.system.info` 一致 | — | — |
| `version` | info（只读） | 固件版本（esp_app_desc） | — | — |
| `textcfg` | action（工单 08 由 info 引导升级） | open（打开 Web 配置：启动 HTTP 服务 + 跳 webcfg 页，见 §2.12；复杂文本配置的唯一舒适通道，spec 用户故事 38） | 不落盘 | `WebConfigControl::Open` + `NavigateTo("webcfg")` |

**键位（工单 07 终稿）**：
- 列表态：BOOT 短按=下一项 / KEY 短按=上一项（环绕 + 7 行滚动窗口）；
  KEY 长按=进入条目；BOOT 长按**不消费** → 全局兜底回主菜单（工单 30）；
- 值编辑态：BOOT 短按=减 / KEY 短按=加（数值 ±step 截断 / 选项循环）；
  KEY 长按=确认（持久化 + `SystemControl::ApplySetting` 即时生效）；
  BOOT 长按=取消回列表（**本页消费**，优先于全局兜底）；
- 信息视图：KEY 长按 / BOOT 长按 = 返回列表（均消费）；短按无动作；
- BOOT 双击任何态不消费 → 全局兜底 ToggleChat。

**SystemControl 服务（工单 07 新增，framework/services.h 扩展）**：
`ApplySetting(key)`（持久化后的即时生效分发）+ `RemountSdcard` + `WifiReconfigure`
/ `WifiDisconnect` + `GetSystemInfo()`（SystemInfoSnapshot，与 self.system.info
同数据源）。真机绑定 `DeviceSystem()`（需先 `DeviceSystemBind(display, router,
registry)`，ui_host::Initialize 完成）；模拟器 `MockSystem`（动作计数 + 可注入
SD 失败/快照内容）。开机恢复：对比度在 ui_host::Initialize（持显示锁）读 NVS
应用，缺省 17 与 RLCD_Init 序列写入值一致（未设置时视觉零变化）。

### 2.9 世界时钟 App（工单 11；工单 45 v2 昼夜地图 + 底部信息区；R3 Unifont 字体）

`apps/worldclock_page.*`（渲染）+ `apps/worldclock_model.*`（纯逻辑，宿主可测）+
`assets/map/ui_img_world_map.c`（离线生成点阵地图资产）+ `main/lunar/solar_position.*`
（工单 45 太阳位置纯函数，lunar 模块纯增量）。注册 id `"worldclock"`
（§2.7 槽位契约，注册即点亮主菜单槽位）。

**布局（400×300，工单 45 v2）**：
- y0..159 **昼夜世界地图**：点阵底图（海洋黑/陆地白）+ 运行时昼夜合成
  （`lv_canvas` RGB565 缓冲，夜半球 Bayer 4×4 点状抖动）+ 三城市反白圆点标点；
  工单 46 反色状态栏盖在地图顶端北极洋面区（y0..23）。
- y160 1px 分隔线；
- y161..288 **底部信息区**（R3 重排——用户 round2 批注"空间挤/显示不全"：删日期行、
  出/落各占一行、行距 22px、文本换 Unifont 1bpp）：三城市列（x=4/136/268，宽 128）：
  行1 y162 h20 城市名（`font_uni16_global`，工单 47 R2；用户配置保留中文）/ 行2 y186 h16 `HH:MM`+`DST` /
  行3 y208 h16 [出图标]`HH:MM`（极区/无效整行 `POLAR DAY`/`POLAR NIGHT`/`--`）/
  行4 y230 h16 [落图标]`HH:MM` / 行5 y252 h16 [昼长图标]`HH:MM`+`UTC±X`。
  除城市名外全部文本 = **GNU Unifont 16.0.04 子集字体** `font_uni16_global`
  （`assets/fonts/font_uni16_global.c`：1bpp 8×16/adv 8/line_height 16；源
  `assets/unifont/unifont-16.0.04-subset.hex` ASCII 95 行原样抽取 + 工单 48 R2
  ↑/↓ 两字形增补（上游 subset 无码点、自绘 Unifont 视觉语言，脚本 EXTRA_GLYPHS
  显式声明，主页日出日落文字行消费）；生成脚本
  `scripts/generate_unifont_glyphs.py` 确定性可复现；许可 **GPLv2+ 字体嵌入例外**
  或 OFL-1.1 双许可，评估/署名/校验和见 `assets/unifont/README.md`——字形位图作为
  数据嵌入不传染固件 MITNC-1.0 代码）。**换字体根因**：`font_puhui_16_4` 为 4bpp 抗锯齿
  轮廓字体，灰阶笔画经本机 1-bit 阈值管线（RGB565<0x7FFF→黑）被侵蚀（冒号/加号/
  数字细边缺像素 = 用户所见"显示不全"）；Unifont 原生位图逐像素精确（渲染断言
  §11.6：'2' '0' ':' 'U' 四字形与 hex 源位图逐位一致）。图标 12×10 白-on-黑
  （`assets/icons/ui_img_wc_sunrise/sunset/daylen.c`，`scripts/generate_wc_sun_icons.py`）；
- y272..288 **UTC 行**（Unifont 居中 `UTC 12:00 07-01 Wed`）；
- y289..299 工单 46 底部 5×7 提示行（PageChrome）。
键位：本页**不消费任何键**——BOOT 长按=全局兜底回主菜单（工单 30）、BOOT 双击=
AI 对话（城市配置不做屏上文本输入，spec 用户故事 38）。

**昼夜晨昏线（工单 45）**：太阳赤纬 δ / 直射点经度由 `main/lunar/solar_position`
（截断 VSOP87D，与节气引擎 `solar_terms_data.h` 同源；δ/λ 对 astral 参考 ±0.01°、
直射点经度对太阳正午 ±0.05°、日出日落 ±3 分钟，宿主断言 645 项）算出。昼夜分级按
太阳天顶角：0=白天（≤90.833°，含折射 34'+视半径 16'）/ 1=民用晨昏（..96°）/ 2=夜
（>96°）。`ComposeNightMap`（worldclock_model 纯函数）把夜半球做点状抖动合成——
陆地 16→10→4/16 白点、海洋 0→1/16 稀疏点（地图轮廓与晨昏线全域可读），城市标点
半径 6px 静区保底图为昼（标点不被夜填充吞没）。宿主断言：昼夜分级几何手推、抖动
密度契约（4×4 块计数）、全图合成确定性 + stride + 静区。

**日出日落/昼长（工单 45）**：`CitySunInfoFor`（worldclock_model，本地天文计算，
零 API）按城市当地民用日求真太阳正午（牛顿迭代）+ 升降时刻（赤纬精化）→ 当地墙钟
（PosixTz 换算含 DST）。极昼/极夜降级为 `POLAR DAY`/`POLAR NIGHT` + `24:00`/`00:00`
（R2 英文）。宿主断言对 astral 3.2 机械转录的 6 城样例 ±3 分钟 + 合成极区城市极昼/极夜。

**每分钟更新不全屏闪烁**：1Hz OnRedraw 分钟戳变化才动作——文本"变化才写 label"、
昼夜地图分钟戳变化才重合成（64k 像素 ~2ms）并 invalidate 画布。晨昏线随分钟西移
~0.28px，仅细带像素翻转（渲染测试断言地图区 diff <4000px、底部时间列随分钟跳字）。

**地图资产**：`scripts/generate_world_map.py`（纯标准库、确定性可复现）从
Natural Earth 110m land/lakes shapefile（**公有领域**；源 zip 与许可记录入库于
`assets/mapdata/`）生成：等距圆柱投影 400×160（纬度 +85..-59 裁掉两极空带，
10/9 px/度经纬同比例）→ 4×4 超采样覆盖率 + Bayer 4×4 有序抖动（海岸线点阵
渐变、内陆实心）→ RGB565 纯黑白 C 数组（128KB，与 icons/*.c 同格式）。**不选
I1 索引格式**的原因：RGB565 渲染管线下 LVGL bin decoder 会把 I1 整幅转
ARGB8888（瞬时 ~256KB RAM），RGB565 源则零解码直绘。

**时区换算（DST 正确）**：自实现 POSIX TZ 解析 + civil 历法算法（`PosixTz`，
纯函数、零 C 库时区依赖），每城市独立换算。**不用 setenv+localtime_r**：进程
TZ 只有一个槽位且 setenv 非线程安全（data_update_task/MCP 线程并发调
localtime_r，工单 07 已记录该坑）。文法全覆盖：`[+|-]hh[:mm[:ss]]` offset、
`Jn`/`n`/`Mm.n.d` 切换规则、`/time` 可负可超 24h（以色列式 `/26`）、`<...>`
引用名、南半球跨年 DST 窗口。内置城市表 72 城（中英名+别名+经纬度+POSIX TZ，
含 EU/US/AU/NZ/EG/IL 等 M 规则 DST；无 DST 国家纯 offset）。名称匹配：中文
精确、英文/别名大小写不敏感且忽略空格/连字符。宿主断言覆盖柏林切换日前后各
一秒、德里 +5:30、悉尼跨年 DST、±14/−11 日期变更线、闰年 J/n 规则差异。

**NVS 契约（工单 08 Web 页写同名 key）**：ns=`"ui"`（与工单 07 设置同 ns），
key=`clock.city1` / `clock.city2` / `clock.city3`，值=城市规范中文名；缺省
北京/新德里/柏林（spec 用户故事 22）。存储残留未知名 → 该槽回退缺省（不崩）。

**配置通道（三入口同一校验/持久化）**：MCP `self.clock.set_cities(c1,c2,c3)`
（描述带可用城市名示例）；串口 `clock cities <c1> <c2> <c3>`（空格分词+贪心
最长匹配，兼容 "new york" 多词英文名；不带参数=查询；`clock list [关键词]`=
全表/候选）；Web 配置页（工单 08，直接写同名 NVS key）。未知城市名**整体拒绝**
（不部分写）+ 回执候选清单。落盘后经 `UiRouter::PostTask` 投递
`WorldClockPage::ReloadCities` 即时生效（与 menuview/settings 同模式）。

**每分钟更新（工单 45 昼夜后升级）**：见上"每分钟更新不全屏闪烁"段——文本"变化
才写 label"（脏区局部失效）+ 昼夜画布分钟戳变化才重合成。晨昏线随分钟西移，地图
仅细带像素翻转（渲染断言 §11.11：地图区 diff <4000px，非整屏重抖动）；真机
`status` flush 计数见工单 11/45 Comments。

**时间未同步降级（工单 45 R2 全英文）**：`ClockProvider::IsTimeSynced=false` → 时间列
"Syncing"、日出日落/昼长/UTC 行"--"（出/落/昼长图标隐藏）、昼夜地图退回纯底图
（不叠加夜半球——无可信时刻）；城市名/标点照常。

---

### 2.10 AI 对话呈现（工单 06 → 43 三位一体 → 47 R3 旧页拆除）

**工单 47 R3 拆除**：legacy `apps/chat_page.*` 自 43 起零运行时消费（主页对话态
承载全部对话呈现；串口 `screen chat` 与菜单隐藏槽位一并退役），页面/注册/sim 视图
断言/截图 03 号位全移除——纠缠盘点结论：仅注册表+串口别名+隐藏名单+sim 直构+
审计清单五处浅引用，无组件借用（歌词/表情/策略均不依赖本页），干净拆除。
幸存件：`apps/chat_model.*`（ChatViewModel 纯逻辑，主页对话态消费 StateText/
EmotionText）+ `framework/chat_flow_policy.*`（粘性根页策略，chat_page_id=home）。

**长文本策略（保尾滚动窗口，主页转录同款）**：转录按字节预算
（768B ≈13 行）从最旧一条整条丢弃；仅剩一条仍超预算时头部截断加 `…`；
所有截断落 UTF-8 字符边界（中文不切半字）。新文本到达自动贴底跟随。

**数据源 = ChatFeed 服务**（services.h 第 8 个服务，接口只扩展不破坏）：
`GetState/GetEmotion/GetMessages/GetEmotionImage(默认 nullptr)`。页面 250ms
`lv_timer` 轮询快照（OnEnter 恢复/OnLeave 暂停，同 listdemo 模式），
不回调不订阅——投递/执行分离契约下最简且线程安全。

**桥接（真机，device_services.cc DeviceChatFeed）**：
- 状态：直读 `Application::GetDeviceState()`；"思考中"= Listening + thinking
  情绪（xiaozhi 无独立 thinking 设备态）；
- 转录/情绪：`custom_lcd_display.cc` 的 `SetChatMessage/SetEmotion/
  ClearChatMessages` 各加一行 `ChatFeedOn*` 桥接调用——工单 14 起对话页是该
  数据的唯一框架消费者（legacy 音乐页 AI 卡片同步更新，为唯一幸存消费者）；
  连续 user 消息若为前缀延长视为流式 STT 精化，替换而非追加；容量 12 条；
- 表情图：`Board::GetDisplay()->GetTheme()` → `LvglTheme::emoji_collection()`
  （assets 分区 twemoji mmap，与音乐页 SetEmotion 同一资产管线，零体积增量）。
  模拟器 MockChatFeed 用 xiaozhi-fonts 编译期 C 数组 `emoji_*_32`（同源图像）。

**自动进出（ChatFlowPolicy × UiRouter::ExecuteRedraw）**：框架激活时每个
1Hz redraw tick 喂策略——对话激活（BOOT 双击兜底 ToggleChat 或唤醒词，同一
状态源）且不在对话页 → 自动 `ExecuteNavigate("chat")`（压返回栈）；对话结束
连续 3 个不活跃 tick（≈3s 宽限防抖）→ 自动 `ExecuteBack()` 回拉起前页面。
用户手动进对话页 → 永不自动退出；自动进入后用户手动离开 → 本轮对话不再拉回。
工单 14 起框架常驻激活，对话页是开机期文案（激活码/配网指引/升级进度）的
呈现面（ChatFeedBridge 把 activating/wifi-configuring/upgrading 映射为对话活跃）。
`UiRouter::SetChatFlow(feed)` 未注入时行为与工单 05 前完全一致。

**打断**：播报中 BOOT 双击 → 页面不消费 → 全局兜底 `ToggleChat` →
Application `AbortSpeaking` 链路（工单 04 语义复用，零新代码）。

---

### 2.11 月历 App（工单 10）

`apps/calendar_page.*`（渲染）+ `apps/calendar_model.*`（纯逻辑，宿主可测）。
注册 id `"calendar"`（§2.7 槽位契约，注册即点亮主菜单槽位）。

**页面结构（400×300，工单 41 R2 两档几何）**：标题行（"2026年12月" + 右"今天
MM-DD"；**档0 收起态若有 1 小时内开始的日程 → 右标签换反白紧凑行**"今15:00开会"
（`FormatScheduleLine` 复用，收起态不丢 imminent 信息；不自动展开——反射屏全刷慢，
分钟边界自动换档会整网格跳变））→ 周表头（**周一起始**）→ 整月网格 → 底部 5×7
按键提示行（y289，文案单处常量 `kHintText`，工单 41 R2 需求 2）。
- **档0（默认，日程条收起）**：网格 ≤6 行×**41px**——16px 字体两行（line_height
  20×2）+ 1px 余量，公历日 + 农历/节气标签**完整渲染不裁切**（R2 需求 1；旧 32px
  格裁掉农历下半，render 10.1b 逐像素护栏）；
- **档1（KEY 双击展开日程条）**：网格 ≤6 行×31px（格内仅公历日——农历 intentional
  让位非裁切，收起即恢复）+ 分隔线 y226 + "接下来 3 条日程"3 行×20px（y227..286，
  1 小时内开始整行反白，spec 用户故事 27）。换档 = 行/格 const 样式指针原位换 +
  格文本行模式重写，零控件创建销毁；**开关不持久化**（OnEnter 复位收起，会话级
  视图态，决策记录见工单 41 R2 Comments）。

**农历/节气标签**：工单 09 引擎 `LunarCalendar::DisplayLabel`（优先级：节气 >
初一/十五月名 > 农历日名；覆盖 1901-2099，界外留空）。按 09 Comments 对接提示
**按月缓存**：标签随 `BuildMonth` 整月一次算出存进 `cells_`，仅翻月/跨日/日程
变更时重建（整月构建 ~1ms，见工单 Comments 实测）。

**视觉语义（1-bit 反白约定）**：今天 = 整格反白；有日程 = 白描边；今天+有日程 =
反白+黑描边；日程条/标题提示中 **1 小时内开始的日程反白**（[0,60) 分钟窗，仅定时
条目；全天条目永不反白）。

**键位**（工单 41 R2 重排；BOOT 长按全局语义不动）：BOOT 短按=下月 / KEY 短按=上月
（跨年回绕）/ **KEY 长按=跳转选中日期的日视图**（dayview 页；选中日期 = 视图月含
今天则今天、否则视图月 1 日）/ **KEY 双击=日程条开关（档0⇄档1）** / BOOT 长按不
消费 → 全局兜底回主菜单（工单 30）/ BOOT 双击 → 全局兜底 AI 对话。原"回今天"键
（工单 10 KEY 长按 → R1 KEY 双击）R2 移除：OnEnter 恒回今天所在月 + 标题行恒显
"今天 MM-DD" + 日视图往返亦回今天（决策记录见工单 41 R2 Comments）。

**数据层（CalendarStore 真机实现落地，替换工单 02 的桩）**：
`host/device_services.cc::NvsCalendarStore` —— NVS ns `"calendar"` key `"items"`
JSON 数组 `[{"d":"YYYY-MM-DD","t":"HH:MM","c":"内容"}]`（t 空串=全天），容量 20
条；排序/校验/格式化全走 `CalendarModel`（与模拟器 MockCalendar、控制面、legacy
卡片同一契约实现）。**旧 memo 一次性迁移**：首次访问且时间已同步时，旧
`memo/items` 带 HH:MM 条目 → 迁移日当天定时日程；无时间/内容条目丢弃；迁移后
写 `calendar/migrated=1` 并清除旧 key（决策记录见工单 10 Comments）。

**控制面**：MCP `self.calendar.add(date,time,content)` / `list` / `remove(index)`
/ `clear` + 串口 `cal add <YYYY-MM-DD> [HH:MM] <内容>` / `cal list` /
`cal rm <序号>` / `cal clear`（同一组处理函数，spec 用户故事 43）。`list` 响应头
带设备当前时间（AI 换算相对日期的锚点）。变更后：月历页与日视图页（工单 41）
经 `PostTask(InvalidateEvents)` 即时失效缓存（工单 14 起 legacy 日程卡已随天气站
拆除，月历页底部条为唯一屏上呈现）。旧 `self.memo.*` 四工具已移除。

**到点提醒**：`data_update_task` 每分钟匹配（定时条目 日期==今天 && HH:MM==现在）
→ `Application::Alert`（弹窗+提示音，对齐旧备忘闹钟体验）；**提醒后不删除条目**
（日程是持久数据，与旧 memo"提醒即删"不同）；同一绝对分钟防重触发；任务独立
于页面框架，任意页面下都生效。

**（历史）legacy 日程卡**：天气站右下日程卡（工单 10）已随天气站在工单 14 拆除；
"接下来 3 条日程"（`CalendarModel::FormatScheduleBlock`）由月历页底部条承载。

**刷新策略（性能契约）**：翻月只重写 42 个既有 label 的文本/样式（零控件创建
销毁，SRAM 增量 ~55 个 LVGL 对象）；1Hz OnRedraw 仅在**绝对分钟戳**变化时重读
事件缓存 + 刷新底部 3 行（网格不动）；跨日重建网格。注意分钟锚点必须用绝对
时间戳（`CalendarModel::ToMinutes`）而非 `tm_min`——同分钟值跨小时跳变会漏刷新
（渲染测试 10.4 抓出的真实缺陷）。
### 2.12 Web 配置页（工单 08）

`apps/webcfg_page.*`（渲染：URL + LVGL 二维码 + 运行状态/倒计时）+
`apps/webcfg_model.*`（纯逻辑，宿主可测：URL 组装 / 空闲超时状态机 /
配置项→分发路径映射表）+ `host/web_config_server.*`（esp_http_server 本体，
仅真机）+ `host/webcfg_index.html`（单文件中文配置页，EMBED_FILES 内嵌固件，
符号 `_binary_webcfg_index_html_start/_end`，零外部 CDN、内网离线可用）。
注册 id `"webcfg"`（非槽位页面 → 主菜单末尾追加段）。

**三入口开启（spec 用户故事 39，同一宿主实现 WebConfigServer 单例）**：
MCP `self.webconfig.open` / 串口 `webcfg on|off|status` / 设置页 `textcfg`
条目（KEY 长按 ×2 确认"打开Web配置"）。开启后屏显访问 URL + 二维码
（`CONFIG_LV_USE_QRCODE=y`，sim/lv_conf.h 同步 `LV_USE_QRCODE 1`），手机扫码
直达配置页。webcfg 页内 KEY 长按 = 开/关服务；BOOT 长按 = 回主菜单（全局兜底，工单 30）。
**QR 开关持久化载体（工单 31）**：板级 `config.json` 的 `sdkconfig_append`
（release.py 流程）+ 根 `AGENTS.md` 构建清单（手工 idf.py 流程），
`ui/tests/audit_build_config.py` 守门——只写本地 sdkconfig（gitignored）会让
新克隆构建 `#if LV_USE_QRCODE` 整段裁掉、真机只剩白底框（P1 走查 C 组教训）。

**QR 内容与几何（工单 31 建立；工单 60 变更）**：QR 编码 = **扫码串**
`GetScanUrl()` = 裸地址 + `?t=<会话 token>`；屏显 URL 文本行仍是**裸地址**
（token 不上文本行——屏显可拍照/肩窥）。几何：裸地址 ≤23B 时 v2/25 模块/5px；
带 token 的扫码串 ≤38B → **v3/29 模块/4px**（lv_qrcode 的 `scale = 画布/模块数`
整数除法 + 居中余量 4px），静区 = 白底环 20px + 画布余量 4px = **6 模块** ≥
ISO 18004 的 4。token 取 12 hex（48 bit）正是为守住 v3/4px（16 hex 会把最坏 IP
顶到 v3 容量边界 42B 零余量，再长即 v4/3px）。`webcfg_page.cc` 常量、
`WebConfigModel::QrGeometryFor`（宿主形态断言，覆盖整条长度包络）与
`sim/tests/verify_qr.py`（版本无关化 + 模块 ≥4px/版本 ≤3/静区 ≥4 模块下限 +
QR 内容读测试写出的 sidecar `rlcd_sim_webcfg_url.txt`）三处互为镜像，改布局须同步。

**安全口径（工单 08 决策"仅局域网、无鉴权" → 工单 60 加固，处置与理由见 ADR-0002）**：

| 维度 | 口径 |
|---|---|
| 会话 token（S-07） | 每次 Start 生成 12 位 hex（`esp_random` 48 bit）嵌进 QR（`?t=`）；**全部 `/api/*`（10 端点）入口第一句过 `GateToken`**，无/错/窗口外 → **403 + `error:"token_required"`**，不构造快照、不执行写入、**不刷新空闲计时**（不受信对端不能靠打 API 续命窗口）。唯一豁免 = `GET /`（内嵌静态页，零秘密）；机械守门 = `audit_contract.py` D 段逐个 handler 断言 |
| token 生命周期 | = 服务窗口（`WebConfigModel::Open(now,token)` 存 / `Close()`、空闲 `Tick()` 超时清；重开必换新）。降级默认：token 缺失或形态非法 → 记空 token = **全拒** |
| token 出口 | QR（屏）+ 串口 `webcfg status`（本地物理接口，ADR-0001 基线排除物理接触）；**不进** MCP 回执 / 屏显文本行 / 日志（云端会话在基线③内，boot.log 会归档流转） |
| CSRF/Origin/Content-Type 栈 | **跳过**——token 是页面 JS 显式拼接的 query 参数（不存 cookie、HTML 内无 token 常量），跨源简单 POST 拿不到 token → CSRF 前提不成立；叠 Origin/Referer 会在局域网代理/隐私浏览器下误拒，强制 `application/json` 会引入 OPTIONS 预检。复评触发：引入 cookie/HTTP Basic 等浏览器自动凭据（ADR-0002 §2） |
| GET 掩码（S-05） | 秘密类 = 表驱动 `TextKey::secret`（当前仅 `weather.api_key`）→ `text.<key>` 只回**掩码形**（前 4 + `***`；≤4 全掩；未配置 = `""`）+ `secrets.<key>.configured` 布尔，**原值不出设备**；写回保护：以 `***` 结尾的值拒写（防把掩码存回去毁掉真 Key），显式清除走空值路径；前端输入框恒留空 = 不修改 + 独立「清除」按钮 |
| host 白名单（S-06） | 仅放行官方后缀 `qweatherapi.com`（专用 API Host，二级标签随机 → 按后缀）与 `qweather.com`（api/devapi/geoapi，官方 2026 起逐步停服）——来源 = 当期官方文档 `dev.qweather.com/docs/configuration/api-host/`（2026-12-27 核实，中英双版；证据 `evidence/t60/round1/qw_api_host_{zh,en}.txt`）。**双闸**：① 写入闸 `WebConfigModel::SetTextValue`（Web/串口/MCP 三通道同一函数，拒绝态文案 `WeatherHostAllowedHint()` 同源）② 执行闸 `QWeatherClient::LoadConfig`（NVS 脏值/出厂默认非官方域 → 视同未配置，**绝不发 `X-QW-Api-Key`**）。判据：归一化（剥 scheme/截路径/小写/去尾点）+ 主机名结构校验（拒端口/userinfo/空标签/首尾 `-`/非 ASCII）+ 后缀**点边界**匹配（拒 `evilqweatherapi.com`、`qweatherapi.com.evil.net`、裸 IP）。落盘 = 归一化形 |
| host 读取口径 | 半敏感（官方文档："API Host 本身是身份认证的一部分"）→ **不掩码**，但需持 token 才可见（用户要能核对自己填的 Host） |
| 空闲自动关闭 | 语义不变：10 分钟无请求（`WebConfigModel::kIdleTimeoutMs`，esp_timer 5s 周期 Tick，uint32 回绕安全）→ 停服务 + 退 webcfg 页（返回拉起前页面）；`webcfg off` 同样联动退页。工单 60 追加：超时即 token 失效 |
| selftest（票 32 契约） | **持 token，不开豁免通道**（豁免 = 生产代码多一条无 token 放行分支）；7 项 → **13 项**：新增 无 token 读=403 / 无 token 改=403 且状态零改动 / 错 token=403 / 静态页豁免=200 / Key 掩码原值零出现 / 非官方 host 拒写且 NVS 零改动 / 官方 host 归一化放行 |
| 23 号截图基线 | 真机 token 随机 → QR 字节不可复现；**23 号仍是字节基线**（`MockWebConfig::kMockToken` 确定性 → 可复现，本轮一次性重抓 v2→v3），"每次不同"维度由**形态断言**覆盖（宿主 `QrGeometryFor` 包络 + sim §12.2b 换 token 重渲染：几何恒定/图案指纹改变/同 token 复现 + verify_qr 版本无关化）。计数仍 **32 张**；变更归因 = 差异仅限 QR 框 8044px + 时钟行 78px，其余区域 0 像素（`evidence/t60/round1/diff_23_regions.py`） |

**REST 端点（分发映射表 = `WebConfigModel::ClassifyKey`，宿主测试断言）**——除 `GET /`
外全部需 `?t=<token>`（工单 60）：

| 端点 | 载荷 | 分发路径 |
|---|---|---|
| `GET /` | — | 内嵌 HTML 配置页（**唯一免 token**：静态页零秘密；页面自行从 `location.search` 读 `?t=` 并在后续请求透传） |
| `GET /api/config` | — | 全量快照（settings/text/wifi/calendar/memo/info/倒计时）；**秘密类只回掩码形** + `secrets.<key>.configured`（工单 60 S-05） |
| `POST /api/settings` | `{key,value}` | 值类 key（volume/contrast/menu_layout/timezone/hour_format）→ `control_plane::ApplySettingKeyValue`——与串口 `settings set` / MCP `self.settings.set` **同一函数**（spec 用户故事 43），落盘 + 即时生效；设置页列表 1Hz 签名比较自动同步 |
| `POST /api/text` | `{key,value}` | 文本类 key（下表契约）→ `WebConfigModel::SetTextValue`（写 SettingsStore，超长/未知拒绝，两端空白清理；工单 60 追加：秘密类掩码形拒写 + `weather.api_host` 官方域白名单 + 归一化落盘） |
| `POST /api/wifi` | `{ssid,password}` | SsidManager（NVS ns="wifi"，与热点配网同一存储）+ 1s 后 StopStation/StartStation 重连（应答先送达；IP 可能变化） |
| `GET/POST /api/calendar` | `{action:add\|remove\|clear,...}` | CalendarStore（工单 10 已合入：`NvsCalendarStore` 经 `Ready()` 默认 true 接通）；`Ready()=false` 的实现仍优雅返回"未就绪" |
| `GET/POST /api/memo` | `{action:add\|done\|undone\|remove\|clear,...}` | MemoStore（工单 43 备忘批量编辑区；校验走 `MemoModel`，与语音/串口/App 同一判据；Web 写入不投递 UI 失效——备忘 App 250ms 轮询自同步） |
| `GET /api/info` | — | 固件信息（与 self.system.info 同数据源） |
| `POST /api/reboot` | — | 应答后 1s `esp_restart()` |

**文本类 key 契约（工单 08 定稿；工单 11 世界时钟 / 工单 12 天气消费同名 key，
勿另起炉灶）**——均经 SettingsStore（真机 NVS）：

| Web/REST key | ns | NVS key | 上限 | 消费方 |
|---|---|---|---|---|
| `weather.api_key` | `ui` | `weather.api_key` | 64B | 工单 12 **已按此契约落地**（和风 Key；未设置回退编译期 secret_config.h，占位值视为未配置）。**工单 60：`secret=true`** → GET 只回掩码形（前 4 + `***`）+ `configured`，原值不出设备；掩码形写回被拒（清除走空值） |
| `weather.api_host` | `ui` | `weather.apihost` | 128B | 工单 12 已落地。**NVS key 修正**：原契约 NVS key 与 Web key 同名（16 字符）超 NVS 15 字符上限，真机 `nvs_set_str` 报 KEY_TOO_LONG 且 `Settings::SetString` 的 ESP_ERROR_CHECK 会 abort；Web/REST key 不变，物理落盘 key 改 `weather.apihost`（消费方一律经 `WebConfigModel::Get/SetTextValue` 以 Web key 访问）。**工单 60：官方域白名单双闸 + 归一化落盘**（`https://ABC.qweatherapi.com/x` → `abc.qweatherapi.com`；非官方域拒写，客户端侧亦不发 Key），读取需持 token |
| `weather.city` | `ui` | `weather.city` | 64B | 工单 12 **已按此契约落地**（天气城市；空 = 默认苏州） |
| `clock.city1/2/3` | `ui` | `clock.city1/2/3` | 64B | 工单 11 **已按此契约落地**（世界时钟三城市；空 = 用默认 北京/新德里/柏林） |

**线程/锁**：httpd handler 在 httpd 任务——值写 NVS/codec 任意线程安全；UI 动作
（对比度 VCOM/排布重载/退页）一律经 `UiRouter::PostTask` 投递 UI 线程持锁执行。
`httpd_stop`/`esp_timer_stop` 在服务锁外调用（handler 结束需拿同一把锁，持锁
停服会死锁）。token 闸门判据 `WebConfigServer::AuthorizeToken` 持服务锁转发到
apps 层 `WebConfigModel::Authorize`（httpd 任务上下文，与 `NotifyRequest` 同锁）。
HTTP 服务本体不进模拟器：`MockWebConfig` 以占位 URL（TEST-NET `http://192.0.2.1/`）
+ **确定性** token（`kMockToken="0a1b2c3d4e5f"`，真机每次 Start 随机）渲染 QR，
脚注明示"仅真机"；Mock 的扫码串形态与生产公式同源（sim §12.2 断言
`GetScanUrl() == WebConfigModel::BuildScanUrl(url, token)`，防口径漂移）。

### 2.13 天气 App（工单 12 创建；工单 44 v2 五段紧凑布局 + 24h 折线图；工单 58 API v1 迁移）

`apps/weather_model.*`（纯逻辑，宿主可测：QWeather 现象代码/文案 → 6 类图标
归并、16 方位 compass → 中文八向、降级状态机、文案格式化、civil 星期算法、
**手写最小 JSON 解析器** + v1 三端点解析纯函数【v7 遗留解析保留为 test-only
新旧并行验证参照】）+ `apps/weather_page.*`（注册 id `weather`，槽位自动
点亮）+ `apps/hour_chart_model.*` / `apps/hour_chart.*`（工单 44：24h 温度/
降水折线图——纯函数几何模型 + LVGL 渲染组件，项目首个图表组件，可复用）+
`host/qweather_client.*`（真机直连客户端，仅设备编译）+
`assets/weather/ui_img_weather_*.c`（6 类 48×48 点阵图标 + `_inv` 反色变体，
生成脚本 `scripts/generate_weather_icons.py`，RGB565 与既有 icons 同格式）。

**页面布局（400×300，工单 44 紧凑化 + 工单 48 R2 头部整合终选 + 工单 59 归属行）**：
① 反色头部区 y0..95（PageChrome 反色栏 中区=城市 kCustom + 白底头部行 y24..95：
反色图标/48px 大温度/现象/体感中列两行/更新戳六态右对齐顶行 + **图标化指标格
两行**——湿度/UV | 风 + 日出日落竖对，12×10 黑-on-白图标 `ComposeWeatherMetrics`
短值配对，generate_metric_icons.py 经 generate_weather_icons.py emit_c(inverted=True)
管线；底边带恒空白——R2 的 B 位归属行已随 R4 二次批注撤销，迁 ④ 提示带）
→ ② 5 列预报
y98..199（星期/图标/"高温/低温"合并行/现象）→ ③ 24h 折线图区 y202..287
（HourChart：绘图区 52px = 48 R2 增强行让位增益；温度折线 2px 圆角 + 每 3h
时间标签 5×7 + 最高/最低温 16px 标注 + 当前时刻竖虚线标记随分钟 tick + 降水
概率底部细柱 0..100%→0..14px；24h 无数据整块隐藏优雅降级）→ ④ 5×7 提示行
+ **归属行右端**（工单 59 R4，用户二次批注："By QWeather 放屏幕右下角跟快捷键
提示放一行贴下边缘"——PageChrome 静态文案 `kAttributionText` 右对齐 ink
x328..393 与 hint 居中串零重叠【全页 hint 盘点票 59 Comments】；门控 = 渲染
QWeather 数据的页面（home/weather）数据态 && attributions 非空，条款偏差
【屏上品牌名≠数组 URL 内容】用户 2026-12-27 裁决接受并落档）。
旧版独立"数据来源"署名行（44）与独立增强信息一行（44②→48 R2 撤除）已删除；
v1 时代归因义务由 ④ 提示带归属行承接（59，条款 docs/terms/attribution/）。

**直连链路（`QWeatherClient` 后台 FreeRTOS 任务，不阻塞 UI 线程）**：
GeoAPI `/geo/v2/city/lookup`（城市名→经纬度，**结果缓存 NVS**
`weather.locid/loclat/loclon/lcity`，城市不变零请求；LocationID 自票 58 起
退役为缓存参照——v1 只认经纬度）→ `/weather/v1/current/{lat}/{lon}` +
`/weather/v1/daily/{lat}/{lon}?days=5`（取 5 天；今天条目回填日出日落
astro.*，UV 由 current.uvIndex 直填）+ `/weather/v1/hourly/{lat}/{lon}?hours=24`
（工单 44 折线图数据源；**独立请求独立成败**——失败/HTTP 4xx 只隐藏折线图区，
current/daily 不受影响；周期请求数 3，30 分钟周期不变）。三 URL 均带
`lang=zh&localTime=true`（本地时间形态——更新戳/日期/日出日落语义依赖）。
鉴权 header `X-QW-Api-Key`（官方文档对 v1 端点同款示例；JWT 需 Ed25519 签名
不引入）；TLS 经 `esp_crt_bundle`；响应 gzip 经 zlib 解压。30 分钟周期 +
`RequestRefresh` 手动触发（语音 `self.weather.refresh` / 串口 `weather refresh` /
页内 KEY 长按同入口）；完成经 `RequestRedraw` 投递 UI 线程即时上屏。语音会话
期间推迟 60s、网络未就绪推迟 30s、从未成功失败 2 分钟短重试。

**API 选型**：**天气 API v1**（`/weather/v1/current|daily|hourly`，工单 58 自
WebAPI v7 迁移——v7 于 2027-08-31 停服、2026-12-20 起新用户不可用，onboarding
断裂驱动插队）。v1 差异与对策（票 58 三查结论）：① 按量计费每月前 5 万次免费，
三端点同档（v7 时代"24h 需高档位"拆分不复存在）；② `condition.code` 与 v7
`icon` 同一码表——6 类图标归并映射零修改；③ 成功响应无 code 信封（HTTP 状态码 +
problem+json 错误 body）→ 解析函数改结构校验，HTTP 层拒绝路径不变（票 44/53
降级契约保持）。单位换算全部入解析层（风速 m/s→km/h、能见度 m→km、湿度/云量/
pop [0,1]→%、风向 16 方位 compass 代码→中文八向 `WindDirCnFromCompass`），
`services.h` 展示契约不变，页面/主页横幅消费端零改动。v7 参照解析器已随票 59
退役删除（票 58 Phase D 真机 v1 实调绿后条件成就；等价性验证结论归档
evidence/t58/round1/parallel_verification.md）。归因透传（票 59，R4 用户二次
批注终态）：`metadata.attributions` → `WeatherNow.attribution`（数组逗号拼接
全量透传，入 "天气归因" 日志留证）→ **仅作显示门控**——屏上文案为 PageChrome
静态 "By QWeather"（home/weather 数据态显示；条款偏差【品牌名≠数组 URL 内容】
用户 2026-12-27 裁决接受，"特殊设备例外"协商列可选待办，票 59 Comments）。
解析层纯函数 + 固定样例宿主测试的架构决策不变（工单 12 选型时预留的"只改
weather_model.cc 解析段"路径兑现）。

**降级（交付物 6，状态机 `ClassifyWeatherStatus`）**：无 Key 且无数据 →
居中引导页（Web 配置页/`webcfg on` 填 Key）；已配置无数据 → "正在获取…/
暂不可用"；断网/超时 → 缓存照常显示 + "缓存 · 更新于 HH:MM / MM-DD HH:MM 更新"
标记（工单 40 绝对时间戳；旧相对"N 分钟前"因真机 nano-printf 不支持 %lld 屏显
乱码而废除，根因见 `weather_model.h` 注释）。均不白屏。

**唯一数据源（工单 14 contract）**：旧 `WeatherManager` 镜像缓存已随 legacy
天气站拆除，`QWeatherClient` 缓存是天气数据唯一来源（框架天气页 /
`self.weather.*` / 串口 `weather` 全部读它）。`self.weather.update` 保留为
AI 覆盖入口（写统一缓存 + 刷屏）。

**MCP/串口**：`self.weather.refresh` / `self.weather.set_city` /
`self.weather.update`（控制面注册，与板级旧注册点合并）；串口
`weather [status|city [名字]|refresh|set <city> <text> <temp> [time]|key <值>|host <值>]`
（`set` = `self.weather.update` 的串口等价通道）。

### 2.14 录音机 App（工单 16）

`apps/recorder_page.*`（渲染：列表视图 + 录音视图双容器切换）+
`apps/recorder_model.*`（纯逻辑，宿主可测：WAV 头构建/解析、rec_NNNN 序号滚动、
空间守卫、时长上限、格式化）+ `managers/recorder_manager.*`（设备业务内核，
仅真机编译）。注册 id `"recorder"`（§2.7 槽位契约，注册即点亮主菜单槽位）。

**采集 = AudioService 麦克风旁路 tap**（`audio_service.h SetInputTap`，与
`CONFIG_USE_AUDIO_DEBUGGER` 旁路同一观测点模式）：tap 在 `ReadAudioData` 内
只读复制 16kHz PCM（wake_word/processor Feed 之前），**纯旁路不抢占**——
唤醒词/AFE 数据供给完全不变（硬验收：录音全程"你好小智"仍可唤醒）。
本板 input_reference 双声道时数据为 [mic,ref] 交错，manager 取偶数下标 = MIC1
（工单 27 micmap 实测定案的槽序）。**绝不另开 `codec->InputData` 读任务**
（会与 AudioInputTask 抢 I2S，探索笔记 03 §6 红线）。

**数据流**：tap（audio_input 任务，memcpy 级）→ 96KB PSRAM SPSC 环形缓冲
（3s 水位，满则丢新 + drop 计数观测）→ `rec_writer` 任务（优先级 3）drain →
fwrite `/sdcard/record/rec_NNNN.wav`。44 字节占位头开写、收尾回填实际大小；
断电残留 = 0 数据段头，播放器安全跳过。录音缓冲全 PSRAM（内存红线）。

**守卫链**（与 MockRecorder 同序，文案收 message）：SD 未挂载拒 →
statvfs 空间 <2MB 拒 → 忙碌拒（录音中/播放中）→ 序号满员拒（1..9999 取
最大+1，空洞不复用）→ 单条 10 分钟强制收尾保存；录音途中每落盘 ~10s 数据
复查剩余空间，耗尽自动收尾；fwrite 失败提前收尾（优雅降级，全部有屏显文案）。

**录音中进入 AI 对话的策略（工单 16 决策 = 暂停而非拒绝）**：唤醒词是硬验收，
对话不可能也不应被拒。设备态非 idle（Connecting/Listening/Speaking）期间
writer 任务丢弃旁路数据不落盘（走时冻结、电平归零），页面显示
"已暂停（对话中）"+ HOLD 标；回 idle 自动续录——文件仍是连续合法 WAV。

**回放** = 独立任务（`rec_play`，优先级 2）：WAV PCM → 声道转换 →
esp_ae_rate_cvt 重采样（16k→codec 24k）→ `codec->OutputData`（番茄钟白噪音
同模式，不走 AudioService 播放队列）；语音会话期间让路暂停
（pomodoro_manager 互斥策略同款先例）；播放期间 `SetExternalPlaybackActive(true)`
防省电定时器关输出。与工单 15 音乐 App 互不干扰：两侧都只在语音态让路 +
OutputData 内部 data_if_mutex_ 串行化 I2S 写；录音页 OnLeave 即停回放。
录音与回放互斥（录音中拒播、播放中拒录）。

**页面布局/键位**（400×300 黑底白字，font_uni16_global（工单 47 R2）+ alibaba_black_64 走时大字（47 R4 用户批注回退保留））：
- 列表视图：标题（条数）→ 动作行"开始录音" + 6 文件行滚动窗口
  （`rec_NNNN.wav MM:SS 大小`，选中反白）→ 状态行（待删提示/播放进度/消息/
  无卡引导）→ 键位提示两行；
- 录音视图：状态行（录音中/已暂停）+ REC 250ms 闪烁标 + 64px 走时 +
  "上限 10:00" 提示 + 电平条（320×16 白填充，dB 映射 -50..0dB→0..100，
  快 attack 慢 release）+ 消息行；
- 键位：BOOT 短按=下一项 / KEY 短按=上一项（环绕）；KEY 长按=动作行开始录音 /
  文件行进删除节奏（**DeleteRhythm 统一节奏**：待删闪烁→再长按确认→BOOT 短按
  取消→4s 超时）；KEY 双击=播放/停止播放（框架原预留键位，本页启用）；
  录音视图 KEY 长按=停止并保存；BOOT 长按（回主菜单）/ BOOT 双击（AI 对话）
  不消费 → 全局兜底。**录音是后台业务态**：BOOT 长按离开页面录音继续，
  重进页面自动回录音视图；回放随 OnLeave 停止。

**刷新**：页内 250ms lv_timer（=DeleteRhythm 闪烁半周期，OnEnter 恢复/
OnLeave 暂停）同时驱动走时/电平/REC 闪烁/播放进度/待删超时；宿主 1Hz
OnRedraw 兜底；控件值变化才写（1-bit 屏脏区即整屏推送）。

**数据源 = RecorderSource 抽象**（recorder_model.h，对位工单 13 PomodoroSource）：
真机 `DeviceRecorder()` 桥接 RecorderManager（State 枚举数值对齐 + 双侧
static_assert）；模拟器 `MockRecorder`（MockClock 驱动拨钟即加速 +
SetSdAvailable/SetFreeBytes/SetLevel/SetChatPaused 注入面 + SetCaptureDir
宿主落盘真实 WAV 验证文件头/时长/大小）。

**串口命令**（控制面，与页面共用 RecorderManager 单例）：
`rec [status|start|stop|list|play <序号>|stopplay|del <序号>]`——start/play
成功自动跳录音机页（pomo start 同款导航决策）；status 附电平/drop 计数/消息。

### 2.15 图片浏览 App（工单 17）

`apps/pics_page.*`（渲染，**单页双视图**：列表 ↔ 查看）+ `apps/pics_model.*`
（纯逻辑，宿主可测：cover/contain 几何、区域平均缩放+灰度、照片/图形分类、
Floyd-Steinberg/Bayer 4×4 抖动、JPEG 文件名过滤、解码预算规划）+
`host/pic_store.*`（真机 PicsProvider：FATFS 扫描 + esp_new_jpeg 解码，仅设备编译）。
注册 id `"pics"`（§2.7 槽位契约，注册即点亮主菜单槽位）。

**数据源（PicsProvider，services.h 第 11 个服务，接口只扩展）**：目录候选
`/sdcard/pic → pics → photo → photos` 取第一个存在者；`.jpg/.jpeg` 大小写不敏感
过滤（`PicIsJpegFileName`，拒点文件/多重扩展名伪装）；文件名升序。降级文案：
无卡（"未检测到 SD 卡"）/ 目录不存在 / 目录无图，均不白屏。

**大图不 OOM（PSRAM 预算化解码）**：esp_new_jpeg 整文件输入（≤4MB 硬顶，超过
优雅报错）→ `PicPlanDecodeScale8` 规划解码期降采样（scale 尺寸 8 倍数、≥原图
1/8、中间 RGB888 ≤600KB 且尽量 ≥2× 显示框）→ 精确缩放/抖动归共享纯管线。
48MP 全景峰值 ≈ 文件 4MB + 中间 0.6MB + canvas 0.2MB ≈ 4.8MB PSRAM（8MB 预算内）。
解码耗时/PSRAM free 前后值有 `PicStore` 日志（性能与峰值证据，串口可抓）。

**查看视图渲染管线（全整数、三端逐字节一致）**：RGB888 → `PicComputeGeometry`
（contain=等比缩小不放大居中留边 / cover=满幅居中裁剪）→ `PicToGrayScaled`
（区域平均缩小/最近邻放大 + BT.601 整数灰度）→ `PicClassify`（中间调占比
≥15% → 照片）→ 抖动（**照片 Floyd-Steinberg / 图形 Bayer 4×4**，自动判别可
手动锁定）→ canvas RGB565 纯黑白像素 → 阈值管线 → 1-bit 屏。解码产物缓存
（`PicDecoded`）跨 cover/contain 与抖动切换复用（零重解码），换图/`Destroy`
才释放（工单 23 渲染缓存契约）。

**键位（决策记录见工单 17 Comments）**：
- 列表视图：BOOT 短按=下一项 / KEY 短按=上一项（环绕，7 行滚动窗口）；
  **KEY 长按=删除节奏**（spec 用户故事 36 统一节奏，同 listdemo：待删闪烁 →
  再长按真删文件 → BOOT 短按取消 → 4s 自动取消）；**KEY 双击=打开查看视图**
  （KEY 双击全局预留不绑定 → 页面自有语义；KEY 长按已被删除节奏占用）；
  BOOT 长按/双击不消费 → 全局兜底（回主菜单 / AI 对话）。
- 查看视图：BOOT 短按=下一张 / KEY 短按=上一张（环绕，含错误态可跳过）；
  KEY 长按=cover/contain 切换；KEY 双击=抖动模式循环（自动→Floyd→Bayer）；
  **BOOT 长按=回列表**（本页消费，覆盖全局兜底——查看→列表→主菜单逐级回退）；
  BOOT 双击不消费 → 全局 AI 对话。

**同步解码与视觉反馈**：解码在 UI 线程同步执行（数百 ms～1s 级；按键经投递
队列排队不丢、不崩溃）；解码前先呈现"正在载入 <名>…"并 `lv_refr_now` 强刷
一帧（反射屏慢刷需即时反馈）。损坏/非 JPEG/超大文件 → 查看视图错误态
（canvas 全黑 + "无法显示"文案），BOOT/KEY 短按可跳过。

**模拟器（工单 17）**：`sim/core/pic_fixtures.*`（生成脚本
`scripts/generate_pic_fixtures.py`，5 个内置 JPEG：photo 照片类/lines 线稿类/
tiny 24×24/big 1600×1200/broken 损坏）+ `MockPics`（拔卡注入
`_sim_pics_sd`、恢复 fixture `_sim_pics_reset`）+ `sim/core/pic_decoder.*`
（LVGL 树内置 ChaN TJpgDec，`LV_USE_TJPGD=1` 模拟器专用差异，见 sim/lv_conf.h
对齐清单；真机走 esp_new_jpeg，页面与缩放/抖动管线两端同源）。渲染断言
（test_sim_render §16）：同图同参数两次渲染**逐字节一致**（缓存命中与驱逐
重解码两条路径）、cover/contain 几何、自动分类（photo→Floyd/lines→Bayer）、
删除节奏闪烁/真删、损坏文件错误态、无卡降级。

### 2.16 音乐 App（工单 15，双源）

`apps/music_model.*`（纯逻辑，宿主可测：**MusicEngine 本地播放状态机** +
MusicSource/MusicFeed 抽象 + 歌词拆分/进度格式化/模式映射纯函数）+
`apps/music_page.*`（注册 id `music`，槽位自动点亮；列表/本地播放/推流歌词
三视图互斥显隐）+ `managers/music_player.*`（真机本地解码引擎，仅设备编译）。

**双音源架构**：
- **本地 SD 播放**（spec 用户故事 30）：`/sdcard/music` 的 mp3/wav。播放路径 =
  白噪音先例（pomodoro_manager WhiteNoiseTask）的扩展：mp3 经
  `esp_audio_simple_dec`、wav 走自写 RIFF PCM16 头解析（仅 format=1/bits=16，
  非法头跳曲）→ 声道转换 → `esp_ae_rate_cvt` 重采样到 codec 输出率（24kHz）→
  `codec->OutputData()` 直写。**缓冲纪律（内存红线）**：文件/解码/PCM/重采样缓冲
  全部 PSRAM（`heap_caps_malloc(MALLOC_CAP_SPIRAM)` + `PsramVector<int16_t>`
  经工单 26 的 OutputData PSRAM 重载），内部 RAM 仅任务栈 8KB（白噪音同款量级，
  水位实测见工单 Comments）。时长：wav 由 data size/byte_rate 精确；mp3 由首帧
  码率估算（CBR 准/VBR 尽力，仅进度条分母，曲终以解码 EOF 为准）。
- **AI 推流播放**（spec 用户故事 31）：application.cc `PlayMusicFromUrl` 链路
  **零改动保留**。数据桥接 = ChatFeed 同款模式：`CustomLcdDisplay::SetMusicInfo/
  SetMusicLyric/SetMusicProgress` → `MusicFeedOn*`（device_services.cc
  MusicFeedBridge 互斥缓存，不碰 LVGL）；active 直读
  `Application::IsMusicPlaying()`（推流生命周期唯一事实源）。歌词三行拆分算法
  从 legacy SetMusicLyric 原样迁入 `MusicModel::SplitLyric`（纯函数，宿主断言）。

**互斥让路（spec 用户故事 32，白噪音让路先例同款语义）**：解码循环每帧检查
`Application::GetDeviceState()` 与 `IsMusicPlaying()`——语音会话
（Connecting/Listening/Speaking）或推流播放中 → `SetExternalPlaybackActive(false)`
+ `EnableOutput(false)` 让出 I2S + 引擎 `SetYielded(true)`（页面显示"会话中 ·
自动暂停"，position 冻结），会话结束自动恢复走时；**让路期间用户手动暂停 →
让路结束不再自动恢复**（用户意图优先，引擎语义，宿主断言覆盖）。反向：用户在
推流播放中选本地曲目 → `DeviceMusic::PlayAt` 先 `Application::StopMusicPlayback()`
（硬停推流，ToggleChat 同款语义）再启本地——两音源永不并发声。

**视图仲裁（页面 250ms tick 边沿检测）**：OnEnter 时推流 active → 歌词视图，
本地播放/暂停中 → 播放视图，否则列表；推流 inactive→active **边沿**自动切歌词
视图（"放首歌"即来即显）；active→inactive 边沿且仍在歌词视图 → 回落本地视图；
歌词视图 KEY 长按手动切走后**不被轮询拉回**（边沿语义，推流后台继续）。本地
播放自然停止（once 曲终）→ 播放视图自动回列表。推流自然结束 application 调
`SwitchToWeatherPage` → 正停留在音乐页才 GoBack（用户在其它页不被打扰）。

**键位**（KEY 双击全局预留 → 本页首次启用）：
- 列表：BOOT 短按=下一项 / KEY 短按=上一项（环绕 + 6 行滚动窗口）/
  KEY 双击=播放选中曲 / KEY 长按=删除节奏（§2.5 统一节奏，删文件 + 引擎同步，
  删正在播放曲目 → 停播）；空列表删除闸门拒绝；
- 本地播放：BOOT 短按=暂停/恢复 / KEY 短按=下一曲（回绕）/ KEY 双击=模式循环
  （once 单曲→next 顺序→loop 循环，NVS ns="music" key="mode" 持久化）/
  KEY 长按=回列表（**播放继续后台出声**）；
- 推流歌词：KEY 长按=切本地列表（推流继续）；其余不消费 → 全局兜底
  （BOOT 长按=主菜单 / BOOT 双击=ToggleChat，既有语义会停推流）。

**无卡降级（无 TF 卡验收路径）**：SdReady=false → 列表视图空态三行引导
（"未插入 SD 卡"/插卡路径提示/"也可以对 AI 说'放首歌'在线收听（无需 SD 卡）"），
不崩溃；推流模式完全不依赖 SD。

**控制面**：串口 `music scan|play [序号]|pause|next|stop|mode [once|next|loop]|
status`（本地控制，与页面同一 MusicEngine）+ `music stream <url> [title]
[artist] [lyric_url]` / `music streamstop`（= 语音"放首歌"的串口等价触发，
直调 `Application::PlayMusicFromUrl/StopMusicPlayback`，真机验收主力通道）。
MCP 音乐工具未新增（推流已由既有 `self.music.play_url` 覆盖，本地控制暂串口/按键）。

**模拟器**：MockMusicSource（MusicEngine + MockClock 惰性走时 + 确定性时长
180s+序号×15s + 到点自动切曲；SetSdReady/SetYielded/SetTracks 注入面）+
MockMusicFeed（40s 脚本化推流演示：歌词 5 段滚动 + 进度 + 自然结束 on_ended
接线 GoBack，对位真机 SwitchToWeatherPage）；WASM 面板"音乐（工单 15）"区块 +
`sim_music_*` 导出。渲染快照断言：列表/播放/推流歌词/空态四视图 + 删除节奏
闪烁 + 让路像素变化（sim/tests/test_sim_render.cc §15）。

### 2.17 日视图 App（工单 41，Outlook 风格单日时间线）

`apps/dayview_page.*`（渲染）+ `apps/dayview_model.*`（纯逻辑，宿主可测）。
注册 id `"dayview"`——**月历的子视图，不进主菜单**（§2.7 隐藏名单，决策见工单 41
Comments）；入口三通道：月历页 KEY 长按（选中日期）/ MCP `self.ui.navigate`
（描述带 dayview 语义提示）/ 串口 `screen dayview`（语音直达 = 今天）。

**页面结构（400×300）**：标题行（"今天 2026年12月5日 周六" + 右农历标签，09 引擎）
→ 分隔线 → 全天区（0..2 行：全天/无时间条目独立呈现，≥3 条时首条 + 溢出汇总行）
→ 时间轴视口（余高 223..262px 三档，随全天区行数换 const 样式档位）→ 5×7 提示行。
时间轴 = 960px 内容层（24h × 40px/h）经视口裁剪：小时行（文本 + 顶边 1px 时刻线）
+ 日程块（开始时间线性落位 `y = min*2/3`，**无结束时间字段 → 默认 30 分钟块 = 20px**，
决策记录）+ 当前时间线（反白时刻牌 + 2px 白横线，仅视图日=今天显示）。

**重叠日程**：块区间 [start, start+30) 传递重叠成簇，簇内贪心最左可用道并排
（Outlook 语义，同簇等宽均分、4px 隙、车道上限 4）；宿主断言覆盖双块/三块链式/
首尾相接不重叠/同时刻（sim render 10D + 宿主 TestDayViewModelLayout）。

**滚动窗**：进页/切日一次性重锚（今天 = now 居中；他日有日程 = 首条前 1h；他日
无日程 = 6:00），之后不自动跟随；KEY 双击 = 下滚 3h，触底回绕 0:00（单向循环
可达全日，决策记录）。滚动只改内容层 y（单对象位移）。

**键位**：BOOT 短按=次日 / KEY 短按=前日（`ShiftDate` days-from-civil 逆变换，
跨月/跨年/闰年确定）/ KEY 双击=下滚 3h / KEY 长按=返回月历（GoBack）/
BOOT 长按、BOOT 双击不消费 → 全局兜底。

**高亮语义与月历一致**：1 小时内开始的块反白（复用 `CalendarModel::IsImminent`，
绝不重写；全天条目永不反白）。

**刷新策略（工单 25/33 纪律）**：控件一次建齐（24 小时行 + 20 块池 + 全天 2 行 +
时间线 2 件），切日/滚动只改文本/位置/样式指针，零创建销毁；小时行与三档视口几何
烘入编译期 const 样式，仅块池携带位置本地属性（≤20 个）；**分钟级时间线移动走
PageTickTimer（1s，工单 34 组件）+ 1Hz OnRedraw 双保险**，绝对分钟戳守卫（工单 10
决策 7），只重定位时间线 2 控件 + imminent 反白重判 + 日程签名比较重读（月历页
同款每分钟纪律，未变零重排）——渲染测试 10D.6 逐像素断言
移动带外零变化（局部脏区，不整页重排）；跨日（开着过午夜）经天数戳检测整页重排；
控制面日程变更经 `InvalidateEvents()`（PostTask 投递，保持滚动位）。

**数据源**：`CalendarStore::List()`（与月历同一份缓存读取纪律：UI 只读缓存）。
**模拟器**：MockCalendar 复用（`sim_add_event` 注入）+ WASM 面板"日视图演示"
预设（本机今天 13:45 + 全天/已过/反白重叠对/跨窗/深夜边界全套）+ `navigateTo('dayview')`。
渲染快照断言 sim/tests/test_sim_render.cc §10D（线性映射落位/车道并排/反白/
时间线像素与分钟移动带外零变化/滚动回绕/切日/月历跳转往返/空日/驱逐重建/
控制面投递）；截图基线 docs/screenshots/27-28。

### 2.18 主页仪表盘 App（工单 43：启动页/根页/对话页三位一体）

`apps/home_page.*`（四段式布局渲染）+ `apps/home_model.*`（纯逻辑：Grok 风表情
映射表/脸几何/时钟带文案/b2 状态行组合/组合规则引擎，宿主可测）+
`apps/face_view.*`（Grok 风表情 LVGL 绘制件）+ `apps/home_combination.*`
（中央区组合架构：接口 + 注册表 + 组合 1 dashboard）+ `apps/memo_model.*` /
`apps/memo_page.*`（备忘数据纯逻辑 + 备忘 App）。注册 id `"home"`（§2.7 首槽位，
工单 43 由 `chat` 更名）；**开机默认直达**（ui_host/sim_app 的 boot navigate 与
退出框架回调落点均由 menu 改为 home，audit_contract 守门）。

**四段式布局（400×300，工单 ASCII 定稿）**：

```
空闲态                          对话态
┌───────────────────┐          ┌───────────────────┐
│      14:30        │          │ 14:30 Sun 12-13 晴 25°│ ← a 小态单行(y0..21)
│   Sun 2026-12-13  │ ← a 大钟态├─────────┬─────────┤
│ ☀25° 日出06:32 …  │   (y0..137)│ ┌─────┐ │ 日程     │
├─────────┬─────────┤          │ │◉ ◉ ▽│ │·15:00开会│
│ ┌─────┐ │ 日程     │          │ └─────┘ │·明天牙医 │
│ │◉ ◉ │ │·15:00开会│          │ 对话文字 │ 备忘     │
│ └─────┘ │ 备忘     │          │ (滚动)  │·给妈打电话│
│ (小头像) │·给妈打电话│          ├─────────┴─────────┤
├─────────┴─────────┤          │[WiFi][🔋85][REC]… │ ← b2 图标状态行(y265..288)
│[WiFi][🔋85][REC]… │          │ hint row (5×7 EN)  │ ← b1 提示行(y289..)
│ hint row (5×7 EN) │          └───────────────────┘
└───────────────────┘
```

（R4 终选视觉：ASCII 中的分隔线已替换为**反色白底圆角横幅**（a 区，两端圆角
12px，黑字+黑-on-白天气图标）+ **左右列 2px 圆角细框**（c 区）；b2/b1 不变。
终选形态两态全景与角部特写见 evidence/t43/round4 验收页。）

- **a 时钟带两态**（工单 48 R2 终选 = 两行分置 + 日出落文字行）：大钟态 = 64px
  HH:MM（alibaba_black_64；47 R4 用户批注回退 B5 保留原大字）+ 日期星期行 + 天气行（weather App 同源 48px 反色图标
  + 气温原生 32px 变体 font_uni_d32_temp（工单 47 R2，scale 2 预生成））+ **日出日落文字行 "↑06:32 ↓17:45"**（font_uni16_global Unifont
  1bpp 逐像素精确，↑/↓ 为 48 R2 增补字形；天气行与日出落行垂直分行 = 用户选定
  候选①，旧同带同行重叠缺陷根除）；小态 = 单行 `HH:MM 周缩 MM-DD 现象 温度`
  （日出落让位）。几何常量收敛 `HomeGeometry`（kIdleBandH=137 / kChatBandH=21）。
- **b2 图标状态行**：20×20 A8 白图标（`assets/icons/ui_img_status_icons.c`，
  generate_menu_icons.py 生成，与主菜单图标同纪律）；常驻 WiFi 三态 + 电池
  （图标+%，充电=闪电镂空）；条件图标仅运行时出现（录音机/Web 配置/番茄钟，
  数据源 = RecorderSource/WebConfigControl/PomodoroSource 只读快照）；**无闪烁**。
  **可扩展注册机制**：`home_model.cc kStatusIconTable` 描述符表（probe+fill）——
  新图标三步：StatusIconId 加枚举 / 表加一行 / home_page.cc 资产映射加 case。
- **b1 提示行**：PageChrome 组件（工单 46），`SetBarVisible(false)` 隐藏反色
  状态栏（主页的状态栏就是 a 时钟带）；提示行两态文案 `kHintIdle/kHintChat`。
  **空格风格（全仓规则，工单 43 R2 批注 2）**：提示行分段一律**双空格**分隔、
  不用逗号——`2x B chat  Hold B menu` / `B/K scroll  2x B stop  Hold B menu`；
  最后 4 处逗号残留（menu/calendar/dayview/webcfg）已在 pre-v1.2 清理轮改齐，
  现全仓统一。
- **两态过渡（Q6-A）**：对话进入→时钟带收缩+左列头像放大/文字上屏+右列备忘
  窗口 2→5 行；对话退出→清文字/头像缩回/时钟带展开；右列日程+备忘**语义与
  顺序不动**（行数两档几何见 `Combo1Geometry`）。

**Grok 风表情体系**（用户指定参照：圆润主体+胶囊眼睛，资产自绘弃用旧 twemoji）：
`FaceSpecFor(emotion)` 24 情绪映射表（xiaozhi 21 基础 + fear/disgusted/microchip_ai
扩展；未知回退 neutral）→ `FaceGeometryFor(spec, box)` 纯整数几何 → `FaceView`
控件池绘制（脸板+眼×2+嘴+点缀共 12 件，Build 一次建齐）。**默认无嘴**纪律；
映射一行式：neutral 胶囊眼无嘴 / happy 眼收+微笑 / laughing ∩闭眼+张嘴 /
funny ∩+吐舌+泪 / sad 垂眼+倒弧 / angry V 斜眼+倒弧 / crying ∪闭眼+泪 /
loving ∩+微笑+心 / embarrassed 小眼躲闪+汗 / surprised 圆点眼+小圆口 /
shocked 特大圆点+张嘴 / thinking 视线上移无嘴 / winking 单眼∩+微笑 /
cool 横条眼+平嘴 / relaxed ∩+小微笑 / delicious ∩+吐舌 / kissy 嘟眼+小圆口+心 /
confident 微抬眼+微笑 / sleepy 垂条眼+z / silly 大小眼+吐舌 / confused 大小眼+平嘴 /
fear 瞪远小眼+汗 / disgusted 斜条眼+倒弧 / microchip_ai 宽距条眼+长平嘴。
验收：sim render §19.3 断言 24 情绪**两尺寸两两逐像素互异** + 同情绪确定；
画廊联络表见 evidence/t43/round1 验收页（用户验收第一焦点）。

**组合架构（中央区可替换）**：`HomeCombination` 接口（Build/Update/Destroy，
数据经 `HomeCenterData` 快照单点注入）+ `HomeCombinationRegistry`（id 去重注册）+
规则引擎 `HomeRuleSelect`（**优先级层**：对话中 > imminent 日程 > 默认组合；
**参数层** `HomeRuleParams`：默认组合 id/层级启用开关，本轮内置默认值，未来经
SettingsStore 参数化零改框架）。本轮唯一组合 = `dashboard`（组合 1）。
**如何新增组合**：① 继承 HomeCombination 实现三方法（几何自定或复用
Combo1Geometry 两档纪律）；② HomePage 构造处 `combos_.Register(...)`；
③ 需要时扩 HomeRuleParams/规则层指向新 id。框架（home_page/规则引擎）零改动；
宿主断言见 test_framework.cc §21（优先级/参数层/兜底）。

**对话生命周期适配**：`UiRouter::SetChatFlow(feed, HomePage::kPageId,
/*sticky=*/true)`——ChatFlowPolicy 粘性根页模式（`SetStickyChatPage`）：
对话结束**不跳页**（kExitChat 抑制），主页自身回空闲态；在其它页对话激活仍
自动拉起主页（压栈），BOOT 双击全局兜底在主页 = 原地进对话（返回栈不变）。
navigate/串口 `screen home|主页|首页` 别名 + MCP navigate 描述指引"回主页"；
`self.ui.home`/串口 `home`/BOOT 长按 = 主菜单（工单 30 语义不变）。

**备忘（轻量待办，Q7 定稿）**：`MemoStore` 服务（framework/services.h 第 12 接口）
+ 真机 `NvsMemoStore`（NVS ns="memo" key="items" JSON `[{"c","d"}]`，插入序，
≤8 条；旧 memo 数据已工单 10 迁移清空无冲突）+ 模拟器 MockMemo。语义：无日期
无提醒纯待办；完成项从主页右列过滤、备忘 App 内 [x] 可见可撤销。四入口同一
契约：MCP `self.memo.add/list/done/clear` + 串口 `memo add|list|done|clear` +
Web 配置页备忘区块（/api/memo GET/POST）+ 备忘 App（菜单顶替 listdemo 槽位；
KEY 双击勾选 / KEY 长按删除节奏 / 两键打不了字新增走语音·Web）。

**LRU 关系决策（工单 43 交付物 6）**：主页**不豁免销毁**——`Destroy()=true`
低成本重建（控件池 ~45 对象、零位图缓存，与月历 ~55 对象同量级；重建目标
<300ms，`page build begin|end` 日志串口可测）。理由：kMaxResidentPages=1 的
红线是"任意时刻至多一棵页面对象树"（工单 19/23 实测 minimal internal ≥20KB 的
依据），豁免主页 = 双树常驻 = 红线回退；启动页身份只决定 boot navigate 与退出
框架回调落点，与驻留策略正交。内存预估（Phase D 真机复核）：home Build 增量
≈10-14KB internal（菜单实测 ~10KB/44 对象参照），boot 基线 ≥25K / 会话 ≥15K
红线预留复核项见工单 43 Phase D 清单。

**模拟器**：MockMemo + WASM 面板"主页仪表盘"区块（演示预设 homePreset =
固定 2026-12-13 14:30 + 日程 3 条含 imminent + 备忘 5 条 + 晴 25° 日出日落；
24 表情下拉；备忘增/完成/清空；b2 条件态 录音/Web 配置开关）+ `sim_memo_*` /
`sim_rec_start|stop` / `sim_webcfg_open|close` 导出。渲染快照断言
test_sim_render.cc §19（两态过渡/表情全集两两互异/状态行组合/无闪烁/备忘溢出
边界/双击原地进对话/驱逐重建）+ §20（备忘 App 勾选/删除节奏/空态/重建）。

**R2-R4 视觉结构迭代与终选固化（2026-12-14）**：R2 出三候选（A 三区细框 /
B 时钟带反色横幅 / C 横幅+细框；待删提示行化与提示行空格风格同轮落实）→
R3 用户批注试圆角（A-round / C-round 两档，半径 6px）→ R3.5 半径三档对比
（9/12/15，`SetFrameRadius` 探索参数）→ **R4 用户终选 round3b ② = C-round
@12px 横幅圆角端（"这个效果好"），固化为默认唯一形态**：反色白底圆角横幅
（黑字 + `ui_img_weather_inv_*` 黑-on-白天气图标变体，generate_weather_icons.py
同源生成）+ 左右列 2px 圆角细框（半径 `kFrameRadiusPx = 12`、`kRoundBorderPx = 2`；
角部 = LVGL AA 圆角经 1-bit 阈值化干净阶梯，特写检视无需手工修型）；对话小态
同结构同半径收缩；band_sep 分隔线与组合内 split 竖线随终选拆除（框即分区语言）。
**探索开关处置决策（R4）**：六档 `HomeVisualStyle` 枚举、`SetVisualStyle` /
`SetRoundBanner` / `SetFrameRadius`、`sim_home_style` / `sim_home_round_banner` /
`sim_home_frame_radius` 导出、面板风格/半径按钮**全部拆除**——终选即唯一形态，
不留测试钩子（形态断言走渲染快照 §19.10 像素特征：横幅白底/圆角框笔画/旧分隔
线位置让位）；R1-R3b 过程产物（截图/验收页）保留在 evidence/t43/ 供考古。
验收页 round4：终选两态全景 + 角部特写，图①与用户选中图**逐像素一致**（构建期断言）。

### 2.19 按键视觉反馈（KeyFeedback，工单 54：顶部凸起 + 长按文字牌 + 双击反馈）

**目标**：减少错误操作——按下即有视觉确认、长按执行前/时明确展示将发生什么。
框架级组件（PageChrome 同层，apps/），**页面零代码**（只声明语义标签）。

**注入单点**：`UiRouter::SetKeyObserver`——`ExecuteKey` 在页面分发**前**通知观察者，
设备 Button / 模拟器键盘 / 串口 `key` 注入三端同源（全部经 KeyStateMachine →
PostKey → ExecuteKey）。覆盖层挂 `lv_screen_active()`（宿主壳 ui_root **之后**建）
→ 恒渲染在全部页面树之上：页面切换/重建/长按导航瞬间文字牌浮在新页面之上。

**时序契约**（`framework/key_feedback_model.*` 纯逻辑，宿主 §27 / sim §22 断言；
行为参数参照 hookby key_feedback.cpp 自写，GPL 零代码搬运）：
- **按下即现**：kPressDown 瞬间凸起冒头（2px），按住按 easeOutCubic 在阈值时长内
  压到 8px（缓解"短按等双击窗口"的感知延迟——短按语义本身不变）；
- **阈值执行同瞬出牌**：kLongPress（状态机在阈值 Tick 即发 = 长按本就阈值执行，
  现状审计结论）→ 凸起下方浮出文字牌（该页该键长按语义词大写），**且动作同瞬
  执行**；牌悬停 **0.5s 自动消失**（松手与否不影响寿命）；按住顶点可选"呼吸"
  （深度 96%~100% 以 900ms 周期起伏）；
- **松手回弹**：p(u)=exp(-3u)·cos(2πu)，150ms 内回缩→过零→微回弹→归零，
  起点 = 松手瞬间实际深度（轻点不弹跳）；
- **双击**：kDoubleClick（第二击按下瞬间）→ 凸起双脉冲（300ms 衰减双高斯）+
  反馈牌（语义词或通用 2X，候选档）；第二击长按被状态机抑制 → 模型不可能收到
  该按压的长按牌（抑制边界断言）；
- **长按后短按抑制**：状态机 long_fired 松手不补短按（既有语义，双层断言）。

**语义标签单一事实源**（`framework/key_semantics.*`）：每页每视图声明一个
`KeySemantics{lead, boot_long, user_long, boot_double, user_double, tail}`——
- 提示行 = `ComposeHintLine(声明)`（段序归一 lead→Hold B→Hold K→2x B→2x K→tail，
  双空格分隔；旧 "K x2" 写法归一为 "2x K"），经 `PageChrome::SetKeySemantics` /
  `Build(root, page_id, sem)` 呈现（菜单页自带提示行，手动 Publish + 拼装）；
- 文字牌 = 声明词 ASCII 大写（`PlateWordFor`），未声明的动作不出牌；
- 声明经 `KeySemanticsBoard`（进程级值语义公告板）按页 id 发布；覆盖层在
  长按/双击事件到达瞬间（页面分发前）按当前页 id 取词——导航型长按的牌词取
  动作执行**前**的页面语义；
- 审计断言：宿主 §26（黄金拼装串 / `Compose(kPendingSem)==kPendingHint` 恒等 /
  大写取词 / 公告板语义）+ sim §22.8（全页 `chrome().hint_text()==Compose(board)`
  + 行宽 ≤66 预算）。待删态 = `DeleteRhythm::kPendingSem`（牌 DEL→DELETE 两段）。
- chat 旧页（菜单隐藏 legacy）保留中文行内提示不迁移。

**渲染与局部刷新纪律**：凸起 = 400×14 `lv_canvas`（ARGB8888，**二值 alpha**——
1-bit 阈值管线对中间灰不可控，禁用半透）逐列抛物线剖面 d(x)=D·(1-t²) + Bayer 4×4
抖动边；文字牌 = 独立 label（font_uni16_global）。两者各自小脏区 invalidate，
反馈带（y0..40）外零像素变化（sim §22 断言）；帧定时器 33ms 按需启停
（静息暂停，对位真机按键 Tick 零唤醒纪律）；静息态覆盖层**零像素**
（开/关两帧逐字节相等 = 全页无回归前提）。

**对比度方案（票面关键设计）**：屏幕顶部底色随页面而变（PageChrome 反色栏=白底 /
主菜单状态栏=黑底 / 主页顶缘=黑底），单色凸起必有一种底上不可辨——固化形态自带
异色描边，无需查询页面底色：**实心黑凸 + 白描边**（白栏黑体自辨 / 黑栏白线勾拱）。
R1 候选 B（反色白凸+黑描边）/ C（空心拱线）经用户浏览器走查后落选拆除。

**凸位（Round 2 用户裁决 + 追加调优六轮终值）**：**K 凸左（x165）/ B 凸右（x255）**——用户
2026-12-19 模拟器实测原话："模拟器测试后发现 key 和 boot 按钮的反馈位置反了，请对调一下
这两个按键反馈区的位置"（整个反馈区随键走：凸起+文字牌+双击脉冲全套）；同日追加调优
六轮轨迹：x150/240（R2 对调值）→ +10 → x160/250 → −20 → x140/230 → +45 → x185/275 →
−10 → x175/265 → −5 → x170/260 → −5 → **x165/255**（K 左 B 右格局全程不变）。几何边界
断言（sim §22）：两凸间距 90 ≥ 底宽 60 不重叠、B 右缘 285 ≤398、牌夹取域内不越界。
与 hookby 同板项目注释（其坐标系"K 左 B 右"）一致；真机轮与物理键位对照复核注记保留
（PWR 电源锁存不可读，反馈只覆盖 BOOT/KEY 两键）。

**Round 2 固化（用户选定 A+P1+D2+呼吸开+K左B右）**：R1 探索开关（形态三档 /
牌两档 / 双击两档 / 呼吸档 / 凸位交换 + WASM 面板按钮 + sim 导出）已按 43 R4
纪律**全部拆除**——终态即唯一形态，不留测试钩子；形态断言走渲染快照像素特征
（sim §22：白底栏黑凸体增益 + 黑底栏白描边增益）。WASM 面板只留"按住 B/K 走查"
说明（键盘/屏幕按钮本就同源注入）。仅保留测试静息缝 `SetEnabled`（非探索开关：
既有逐字节基线在静息态跑，§22 专段开启）。

**内存增量**：画布 ARGB8888 400×14 ≈ 22KB（真机 ≥2048B 规则自动落 PSRAM）+
内部 RAM ≈ 6 个 LVGL 小对象（<1KB）+ 模型/公告板静态数据 <1KB；常驻，不随页面销毁。

---

## 3. Page ↔ Services（唯一新接缝）

页面只依赖 11 个抽象服务接口（`framework/services.h`）+ LVGL API。构造时经 `AppContext` 注入。

| 服务 | 职责 | 真机绑定（`host/device_services.cc`） | 状态 |
|---|---|---|---|
| `NavRouter` | 跳页/返回/查当前页 | `UiRouter`（框架实现） | ✅ |
| `SettingsStore` | 持久化 KV | NVS（`Settings` 薄封装） | ✅ |
| `ClockProvider` | 单调钟/墙钟/同步态 | `esp_timer` + `time`/TZ | ✅ |
| `BatteryProvider` | 电量/充电态 | `Board::GetBatteryLevel`（10s 缓存） | ✅ |
| `AudioControl` | 音量/AI 对话 | `AudioCodec` + `Application` | ✅ |
| `ChatFeed` | 对话状态/转录/情绪/表情图 | `Application` 状态机 + Display 桥接 + theme emoji（工单 06） | ✅ |
| `SystemControl` | 对比度/时区生效/SD/WiFi/系统信息（工单 07） | `DeviceSystemControl`（需 `DeviceSystemBind` 注入 display/router/registry） | ✅ |
| `WebConfigControl` | Web 配置服务开关/URL/倒计时（工单 08） | `DeviceWebConfig()` → `WebConfigServer` 单例（需 `Bind(router, display)`，ui_host::Initialize 完成） | ✅ |
| `WeatherProvider` | 实况/预报/城市/配置态/刷新态 | `QWeatherClient`（`host/qweather_client.*`：和风 v1 直连 + 后台任务 + NVS 缓存，工单 12；工单 14 起为唯一数据源；工单 58 自 v7 迁移） | ✅ |
| `CalendarStore` | 日程增删查（`Ready()` 就绪探测，工单 08 扩展） | NVS JSON（ns="calendar"，含旧 memo 一次性迁移，工单 10） | ✅ |
| `PicsProvider` | 图片目录列表/删除/JPEG 解码（工单 17） | `host/pic_store.cc`（SdcardManager + FATFS + esp_new_jpeg，大图按预算解码期降采样） | ✅ |

> ⚠️ = 注入点真实存在、页面可安全调用，但真机实现为桩/部分（工单 09/12 补全）。
> 模拟器（工单 03）为每个接口提供 Mock 绑定（假数据注入），页面代码零改动切换。

页面用法示例（见 `apps/hello_page.cc`）：
```cpp
if (ctx_.nav)   ctx_.nav->GoBack();          // 返回
if (ctx_.audio) ctx_.audio->ToggleChat();    // AI 对话
uint32_t ms = ctx_.clock ? ctx_.clock->Millis() : 0;
```
**服务指针可能为 nullptr**（未绑定/桩），页面使用前必须判空。

---

## 4. 如何新增一个 App

以新增"世界时钟"App（`worldclock`）为例：

**① 建页面文件** `ui/apps/worldclock_page.h` / `.cc`（硬件无关，只 include framework + `<lvgl.h>`）：
```cpp
// worldclock_page.h
#include <lvgl.h>
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"
namespace rlcd_ui {
class WorldClockPage : public Page {
public:
    static constexpr const char* kPageId = "worldclock";
    explicit WorldClockPage(const AppContext& ctx) : ctx_(ctx) {}
    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "世界时钟"; }
    void Build(lv_obj_t* parent) override;   // 建控件，根容器初始 HIDDEN（可重入）
    void OnEnter() override;                 // 显示 + 刷新
    void OnLeave() override;                 // 隐藏
    bool OnKey(const KeyEvent& key) override;// 处理按键，消费返回 true
    void OnRedraw() override;                // 周期刷新时间
    bool Destroy() override;                 // 工单 23：销毁对象树/定时器，清渲染缓存，返回 true
private:
    AppContext ctx_;
    lv_obj_t* root_ = nullptr;
    // ... 控件指针
};
}
```
`.cc` 里 `Build` 创建 `root_ = lv_obj_create(parent)` 并 `lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN)`；
`OnEnter` 用 `lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN)` 显示、`OnLeave` 反向。
颜色/字体沿用板级已链接的字体（见 hello_page，避免新增大体积字体链接）。

**`Destroy()` 是常驻内存预算的一等公民（工单 23，§2.1）**：新页面**必须**覆写——
`lv_obj_delete(root_)` 级联销毁整棵树，页内 `lv_timer` 用 `lv_timer_delete`、动画用
`lv_anim_delete`，全部控件指针置空，"文本变化才写"类渲染缓存一并清空（否则重建后
跳写 → 空白）。**逻辑状态初始化放构造函数，不放 Build**（Build 会被重复调用）。
不覆写 = 永久驻留内存（默认 opt-out，仅作兼容逃生门，新页面不许用）。

**② 加进 CMake 源列表**（`main/CMakeLists.txt`，`file(GLOB)` 不感知子目录新文件，**必须手动加**）：
```cmake
if(CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2)
    list(APPEND SOURCES
        ...
        "boards/waveshare-s3-rlcd-4.2/ui/apps/worldclock_page.cc"   # ← 新增
    )
endif()
```

**③ 在宿主壳注册**（`ui/host/ui_host.cc` 的 `Initialize`，注册顺序 = 主菜单顺序）：
```cpp
static WorldClockPage worldclock_page(ctx);
g_registry.Register(&worldclock_page);
```

**④ 写宿主断言测试**（`ui/tests/test_framework.cc`）：用 `FakePage`/真实页面验证
生命周期序列、按键消费、返回栈行为（只断言外部行为，不断言内部实现）。

**⑤ 跑验证**：`pwsh -File ui/tests/run_tests.ps1`（宿主测试 + include 审计）→
`idf.py build`（设备编译）。

就这些——**框架代码零改动**。App 可独立增删，不影响框架和其它 App。

---

## 5. 构建 / 测试 / 真机验收

### 宿主端（不烧录，秒级）
```powershell
pwsh -File main/boards/waveshare-s3-rlcd-4.2/ui/tests/run_tests.ps1
```
= MinGW g++ 编 `framework/*.cc`（page_registry/ui_router/delete_rhythm/chat_flow_policy）+
`apps/menu_model.cc` + `apps/pomodoro_model.cc` + `apps/music_model.cc` +
`apps/recorder_model.cc` + `apps/pics_model.cc` +
`apps/settings_model.cc` + `apps/chat_model.cc` + `apps/calendar_model.cc` +
`apps/dayview_model.cc` + `apps/worldclock_model.cc` + `apps/weather_model.cc` + `apps/webcfg_model.cc` +
`main/lunar/lunar_calendar.cc` + `test_framework.cc` 跑断言 + `audit_includes.py` +
`audit_contract.py` 审计。
当前：6679 checks 全绿，80 文件 0 硬件依赖违规，contract 审计（工单 15：legacy
全清零/14 页注册完整/按键单路径）0 违规。
（按键状态机、MockPomodoro 倒计时引擎、MockMusic 播放状态机/推流脚本、
MockRecorder/MockPics 边界用例在 `sim/tests/test_sim_core.cc`，跑
`pwsh -File main/boards/waveshare-s3-rlcd-4.2/sim/tests/run_sim_tests.ps1`；
渲染快照断言含世界时钟页地图/标点/DST/未同步/分钟跳字局部刷新、月历页
网格/农历/高亮/反白/翻月/回今天/边界注入、webcfg 页 QR/URL/键位开关、
天气页 5 列布局/6 类图标互异/极值/长城市名/缺字段/缓存标记/未配置引导/
KEY 长按刷新、音乐页 列表/播放/推流歌词/空态四视图 + 删除节奏闪烁 + 让路像素变化。）
KEY 长按刷新、录音机页（工单 16）槽位点亮/列表渲染/删除节奏闪烁/播放状态行/
录音视图走时+电平条/对话自动暂停/无卡拒录/10 分钟上限/驱逐重建、
**图片浏览页列表/查看/抖动字节级稳定性/cover-contain/自动分类/
删除节奏/损坏文件/无卡降级（工单 17 §16）、日视图页（工单 41）时间→像素线性
映射落位/重叠车道并排/1 小时反白/当前时间线像素与分钟移动带外零变化/滚动回绕/
切日/月历跳转往返/空日/控制面投递/驱逐重建（§10D）**。）

### 设备端（默认固件 = 框架常驻，工单 14 contract）
```powershell
idf.py build      # 开机直达主菜单；legacy 天气站已拆除（见 §2.6 收敛说明）
```
默认固件开机即主菜单（与模拟器同款门面）；KEY 长按进入选中 App、BOOT 长按回主菜单
（工单 30 修订终稿：直达 menu 并清返回栈，菜单页上无操作，永不迷路）、BOOT 双击
开始/停止 AI 对话（对话激活时
chat flow 自动进对话页，结束宽限后自动退回）。串口 `menuview slide|grid` 切换
主菜单排布（NVS 持久化，见 §2.7）；`status` 附带 1-bit 刷新实测统计
（flush 批处理优化验收数据，见 §2.7）。

hello 页（`screen hello` / MCP navigate 进入）键位：
- BOOT 短按 → 计数 +1；KEY 短按 → 计数 -1
- BOOT 长按 → 返回（hello 页自行消费，调 `NavRouter::GoBack()`）
- BOOT 双击 → `AudioControl::ToggleChat()`（AI 对话）
- KEY 双击 → 预留不消费
- `OnRedraw`（1Hz）→ 刷新"开机 N 秒"

listdemo 页（`screen listdemo` / MCP navigate 进入）键位见 §2.5 与页面源码头注释。

> 工单 02 的 `RLCD_UI_HELLO_TEST` 临时验收开关已随 contract 阶段移除
> （开机默认即框架主菜单，hello 页走常规导航进入）。
> 按键为单路径：语义事件唯一来源 = KeyStateMachine，无 legacy 分支与守卫。

---

## 6. 与其它工单的接口

- **工单 03（模拟器）**：复用 `framework/` + `apps/` 全部源码，另写 Mock services + SDL/WASM 宿主壳
  （executor = 主循环队列，单线程无需锁）。1-bit flush 阈值管线复刻见探索笔记 05。
  **已交付**：`sim/`（WASM 浏览器版 + SDL2/Win32 原生版 + 宿主测试），构建/键位/注入见 `sim/README.md`。
- **工单 04（NavRouter 按键）**：**已交付**——按键状态机（`framework/key_state_machine.*`，
  设备/模拟器同源）、全局兜底（`UiRouter::ApplyGlobalFallback` + `SetFallbackAudio`）、
  删除节奏组件（`framework/delete_rhythm.*` + `apps/list_demo_page.*` 范例）、
  控制面首版（`host/control_plane.*`：MCP `self.ui.navigate/back` + 串口 `screen/back/status/help`）。
- **工单 05（主菜单）**：**已交付**——`apps/menu_model.*`（纯逻辑）+ `apps/menu_page.*`
  （滑动弹簧/网格双排布、置灰占位、注册表驱动）、串口 `menuview slide|grid`、
  NVS `ui/menu_layout` 持久化、`UiRouter::PostTask` 扩展投递口、真机 flush 按帧批处理
  （`custom_lcd_display.cc`，`-DRLCD_FLUSH_BATCH=OFF` 回退基线）。模拟器开机直达主菜单。
- **工单 07（设置 App）**：**已交付**——`apps/settings_model.*`（条目表/值域/编辑态机，
  宿主可测）+ `apps/settings_page.*`（列表/编辑/信息三态）、`SystemControl` 服务
  （framework 扩展 + `DeviceSystem()` 真机绑定 + `MockSystem`）、MCP
  `self.settings.get/set`（key 枚举与值域写进描述）、串口 `settings` 命令（与 MCP
  同一分发函数）、`SdcardManager::remount()`、data_update_task 时区 NVS 优先 +
  12/24 小时制跟随。详见 §2.8。
- **工单 08（Web 配置页）**：**已交付**——`apps/webcfg_model.*` + `apps/webcfg_page.*` +
  `host/web_config_server.*` + 内嵌 `webcfg_index.html`、`WebConfigControl` 服务
  （framework 扩展 + `DeviceWebConfig()` + `MockWebConfig`）、MCP `self.webconfig.open`、
  串口 `webcfg on|off|status|selftest`、设置页 `textcfg` 条目升级为"打开Web配置"动作、
  `CalendarStore::Ready()` 就绪探测（工单 10 已合入：`NvsCalendarStore` 经默认
  `Ready()=true` 自动接入 Web 日程端点）。**text/weather/clock 的 NVS key 契约见
  §2.12 表格（ns="ui" + 点分 key，与工单 11 落地实现一致）——工单 12（天气消费
  `weather.api_key/api_host/city`）按契约读写即自动接入 Web 配置页，无需再动 08 的代码。**
- **工单 11（世界时钟 App）**：**已交付**——`apps/worldclock_model.*`（自实现 POSIX TZ
  解析/换算 + 72 城内置表 + 等距圆柱投影 + 三城市配置模型，宿主可测）+
  `apps/worldclock_page.*`（点阵地图 + 标点 + 三城市时间/日期行）+
  `assets/map/ui_img_world_map.c`（Natural Earth 公有领域 shapefile 离线生成，
  脚本 `scripts/generate_world_map.py`，源数据与许可入库 `assets/mapdata/`）+
  MCP `self.clock.set_cities(c1,c2,c3)` + 串口 `clock cities|list`（与设置页/Web 页
  同一 NVS 契约 ns="ui" key=clock.city1..3）。详见 §2.9。
- **工单 05+（控制面扩展）**：weather 的 MCP 工具与串口命令
  继续加在控制面（工单 34 起按域落在 `host/control/<域>_commands.cc`：串口命令经
  `RegisterCommand`/`RegisterHelpFragment` 注册进命令注册表，MCP 工具在各域
  `Register*McpTools`；新域在 `control_plane.cc` 的 InitializeControlPlane 按序接线），
  全部走同一 `UiRouter` 投递入口。菜单排布设置项写 NVS `ui/menu_layout` 即与
  `menuview`/设置页 UI 自动互通（工单 07 已验证）。文本类配置（WiFi 密码/天气
  Key/城市名）的 Web 配置页已落地（§2.12），设置页 `textcfg` 条目即开启入口。
  **工单 12 已落地**：`self.weather.refresh/set_city/update` + 串口 `weather`
  （status/city/refresh/key/host）均在控制面，与 Web 页同 NVS 契约。
- **工单 10（月历 App）**：**已交付**——`apps/calendar_model.*`（网格/农历标签/
  时间窗/格式化/解析纯逻辑）+ `apps/calendar_page.*`（整月网格 + 日程高亮 +
  底部 3 条反白）、`NvsCalendarStore`（设备 CalendarStore 落地 + 旧 memo 一次性
  迁移）、MCP `self.calendar.*` + 串口 `cal`、data_update_task 到点提醒（不删
  条目）、legacy MEMO 卡改日程卡、`main/lunar/` 接入设备 CMake。详见 §2.11。
  工单 08 的 Web 日程端点直接消费 `CalendarStore` 接口与本 README 的 NVS 契约。
- **后续 App 工单（16-17）**：注册页面 id 用 §2.7 槽位表（recorder/pics），
  注册后主菜单槽位自动点亮，无需改菜单代码。
- **工单 12（天气 App）**：**已交付**——`apps/weather_model.*`（6 类图标映射/
  降级状态机/格式化/v7 解析纯函数 + 手写 JSON 解析器）+ `apps/weather_page.*`
  （实况行/增强行/5 列预报/署名）+ `host/qweather_client.*`（v7 直连 + 30 分钟
  后台任务 + GeoAPI NVS 缓存 + legacy 镜像）+ 6 类点阵图标资产 +
  MCP `self.weather.refresh/set_city/update` + 串口 `weather` + NVS Key/Host/城市
  三通道配置（换 Key 不重编译）。详见 §2.13。
- **工单 13（番茄钟收编）**：**已交付**——`apps/pomodoro_model.*`（PomodoroSource
  抽象 + 纯逻辑文案/进度/格式化映射）+ `apps/pomodoro_page.*`（注册 id `pomodoro`，
  槽位自动点亮）。业务内核复用 `managers/pomodoro_manager`（倒计时任务/白噪音 SD
  播放/语音态让路不动，新增自然结束回调 + 结束提示音）；真机绑定
  `host/device_services.cc::DevicePomodoro()`，模拟器 `sim/core MockPomodoro`
  （Mock 时钟驱动，浏览器可加速走查全流程）。旧 legacy 番茄钟页已拆除
  （pomodoro_ui.cc / MODE_POMODORO / SetupPomodoroUI / UpdatePomodoroDisplay /
  DataUpdateTask 番茄钟轮询），legacy 轮变为 天气/音乐 两页；`self.pomodoro.*`
  工具签名与返回文案不变，start 自动跳新页、stop 在页时 GoBack。
- **工单 15（音乐 App 双源）**：**已交付**——`apps/music_model.*`（MusicEngine
  本地播放状态机 + MusicSource/MusicFeed 抽象 + 歌词拆分/进度/模式纯函数，宿主
  可测）+ `apps/music_page.*`（注册 id `music`，槽位点亮；列表/本地播放/推流歌词
  三视图 + DeleteRhythm 删除节奏）+ `managers/music_player.*`（真机 mp3/wav 解码
  任务，PSRAM 缓冲，白噪音让路先例扩展）+ `host/device_services.cc`
  DeviceMusic/DeviceMusicFeed/MusicFeedBridge（ChatFeed 同款桥接）+ 串口 `music`
  命令。旧音乐页（music_ui.cc + legacy_music_page.* + Display music_* 控件树 +
  DataUpdateTask 喂数）整体拆除，legacy 全清零。详见 §2.16。
- **第二期列表类 App（录音/图片）**：删除交互直接复用 `DeleteRhythm`，
  集成模式照抄 `apps/list_demo_page.cc`（§2.5）或音乐页（工单 15 实战范例）。
- **工单 41（日视图，P3 收尾）**：**已交付**——`apps/dayview_model.*`（时间→像素
  线性映射/滚动窗/重叠车道/日期步进/格式化纯函数）+ `apps/dayview_page.*`（注册 id
  `dayview`，月历子视图不进主菜单）+ 月历页键位重排（KEY 长按=进日视图、KEY 双击=
  回今天；工单 10 原语义移位，Comments 已同步）+ `MenuModel::IsMenuHidden` 隐藏名单 +
  控制面日程变更同步失效日视图（calendar 域）+ navigate 工具描述 dayview 语义提示
  （nav 域）+ WASM 面板日视图演示预设。反白/时间窗判定**复用**月历
  `CalendarModel::IsImminent`（零重写）；当前时间线分钟级移动走工单 34
  `PageTickTimer`。详见 §2.17。

---

## 7. 已知约束 / 注意

- **SRAM**（见工单 19/23）：框架默认休眠时仅多 1 个空 root 容器 + 少量静态对象；页面控件
  **仅在激活时才 Build 分配 LVGL 对象**，且常驻预算 `kMaxResidentPages=1`（离页即销毁、
  退出框架全量销毁，§2.1）——稳态常驻 = 当前页一棵树。新增 App 必须覆写 `Destroy()`，
  单页 Build 增量参考：月历 ~17KB（55 对象，最大页）、菜单 ~10KB（44 对象）。
- **字体**：英文/数字/符号与中文正文统一走 **`font_uni16_global`**（GNU Unifont 16 1bpp，
  逐像素精确——工单 45 实证：PuHui 4bpp 抗锯齿轮廓的灰阶笔画经 1-bit 阈值管线细边被
  侵蚀；工单 47 R1 起为全局唯一 Unifont 资产：ASCII+增补+GB2312 一级∪UI 补字∪GB2312
  行1-5 全角标点 = 4061 全角（47 R3 B6 扩标点：fallback=NULL 后全角逗号句号等不再靠
  PuHui 兜底），SPARSE_TINY（汉字 ≥0x4E00）+ FORMAT0_TINY 连续段（标点/半角增补）双
  cmap。**47 R3 B6 收尾**：`.fallback=NULL`（决策 c 终态）+ `LV_USE_FONT_PLACEHOLDER=y`
  （缺字 = tofu 可见 cues，非静默跳过）；**PuHui 正文字体清零**——font_puhui_16_4/
  alibaba_puhui_16/24 全删（zzz 点缀改三黑块物件组合后零引用）；**大字库保留**：
  alibaba_black_64/alibaba_puhui_48 按 47 R4 用户批注回退 B5 后继续承载六大字点位；
  twemoji emoji_*_32 仅 sim mock 契约保留编译，真机无消费方
  （xiaozhi LvglTheme 集合为上游组件资产，另票评估）。**大字号预生成变体（决策 a 管线保留）**：
  `font_uni_d32_temp`（scale 2：home 温度 chip，R2 验收保留）；**47 R4 用户批注回退**：
  64/48px 六大字点位（home 大钟/番茄倒计时/录音走时/天气大温度/hello 标题/音乐已播时长）
  恢复 alibaba_black_64/alibaba_puhui_48 原字体原几何（批注原话"保留原来的大字字体，
  新的字体在小字上用就好"）——`--scale K` 预生成管线与逐位断言能力保留在生成器/历史提交，
  大字替换不再推进。**行高栅格规则
  （47 决策 d）**：16px 交换 label h16 + y+2 保墨迹中心；行容器型 label 保高度加 PAD_TOP+2；
  K× 变体 line_height=16K、墨迹中心守恒逐点校准（d32 的 y 偏移见 home 注释）。
  提示行 5×7（font_hint_5x7）本身 1bpp crisp，白名单保留不换。
  新字体资产走 `scripts/generate_unifont_glyphs.py` 确定性抽取（码点集最小化、
  来源+许可+校验和入库 assets/unifont/）；铺开批次与验收见工单 47 Comments。
- **分区**：`partitions/v2/16m.csv` app 槽 6MiB，v1.2 时基线 ~4.85MiB（余量 18%）。
- **页面语义不变量**（工单 50 教训）：合并/重命名页面或改变其语义（如 43 起主页即对话页）时，
  必须审计所有依赖该语义的策略（`ChatFlowPolicy` 自动进入/回弹判定、nav 别名、LRU 驻留等）——
  隐式假设被上游工单打破不会有编译错误，只在真机上以行为回弹暴露。
