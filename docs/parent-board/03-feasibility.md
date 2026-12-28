# 阶段 0：可行性核查（家长留言板）

> 日期：2026-12-28；版本：v1
> 结论范围：**仓库源码阅读（提交 0abbace）、公开项目/官方文档调研、本机宿主级隔离测试**；**不是** ESP32 真机、微信真实通道或公网部署的端到端验收。

## 1. 证据等级约定

按 dayu `evidence.md`：实测 / 类型或源码 / 官方文档 / 拟定设计 / 未验证。每条结论标等级、来源与条件；来源不替代等级（上游实机声明不算本次实测）。

## 2. 已核实事实（仓库源码，等级=源码）

| ID | 事实 | 定位 |
| --- | --- | --- |
| E01 | InkSlate 是 Waveshare ESP32-S3-RLCD-4.2 的 xiaozhi-esp32 固件；开机默认页是 `home` 主页（待机画面），右列渲染 `MemoStore` 未完成项 | `README.md`、`main/boards/waveshare-s3-rlcd-4.2/ui/host/ui_host.cc`、`ui/apps/home_page.cc` |
| E02 | 备忘上限 8 条、每条 ≤48 UTF-8 字节；持久化 NVS `ns="memo" key="items"` JSON `[{"c","d"}]`；主页空闲只显示 2 条未完成项、溢出 `+N` | `ui/apps/memo_model.h`、`ui/host/device_services.cc` |
| E03 | 备忘现有入口：MCP `self.memo.*`、串口 `memo`、Web `/api/memo`、备忘 App；备忘写入后有 `NotifyMemoChanged` 即时投递主页（Web 路径不投递、等分钟 tick） | `ui/host/control/memo_commands.cc`、`ui/host/web_config_server.cc` |
| E04 | Web 配置 HTTP 服务仅按需开启、10 分钟无请求自动关闭；`/api/*` 全部要求随窗口失效的会话 token；运行期内存瞬态约 19–22K，平台空闲约 31–32K（AGENTS 内存红线） | `ui/host/web_config_server.cc`、`ui/host/web_config_server.h`、板级 `README.md`、`AGENTS.md` |
| E05 | 已有设备后台 HTTPS 轮询先例：`QWeatherClient` 用 `esp_http_client` + TLS 证书束 + 8K 栈任务，开机错峰 45s，语音/推流时让路，失败退避，UI 线程只读缓存 | `ui/host/qweather_client.cc/.h` |
| E06 | 测试体系：宿主纯逻辑 g++ 断言 + 模拟器 + Python 审计（include/contract/format/buildcfg/secrets）；`check_all.ps1` 依赖 pwsh | `ui/tests/`、`sim/tests/`、`scripts/check_all.ps1` |
| E07 | 主构建的源文件列表是显式枚举（`main/CMakeLists.txt`、`sim/CMakeLists.txt`、`ui/tests/run_tests.ps1`），新增 `.cc` 必须同步加入 | 上述文件 |
| E08 | 项目内没有既有的“家长留言/微信入站/留言中转”实现；仅有 `self.memo.*` 与 Web 备忘编辑 | 全仓 grep（2026-12-28） |

## 3. 外部调研（来源=官方文档/GitHub，等级=官方文档或上游声明）

| ID | 来源 | 要点 | 可借鉴 |
| --- | --- | --- | --- |
| S01 | `songshupine/ha_im_plugin`（GitHub README） | 微信/企业微信/飞书等 → HA 集成暂存（版本号递增并持久化）→ 设备定时轮询 HA 取消息 → 写留言板，版本不变不刷 | **持久游标/版本号去重**、设备主动轮询而非常驻 HTTP 服务、失败保留原留言 |
| S02 | `xiaojie-yahu/xiaozhi-esp32-music-wechat`（README + `main/message_pusher.cc`） | 小智语音 → WxPusher → 微信；方向是设备到微信（出站） | 不能直接满足“微信→设备”，但说明 WxPusher 可作微信触达通道 |
| S03 | WxPusher 官方文档（`wxpusher.zjiecode.com/docs`，更新 2026-12-18） | 标准推送支持**上行消息**：用户向公众号发 `#<appID> 内容`，WxPusher 以 `action=send_up_cmd` POST 回调开发者服务器；回调需公网可达 | 可作为“父母用微信发留言”的真实官方路径之一；回调用独立 push token 保护 |
| S04 | 微信开放文档《接收普通消息》《消息与事件推送介绍》《消息加解密说明》（2026-03/12） | 公众号用户发消息 → 微信 POST XML 到配置 URL；GET 用 `sha1(sort(token,timestamp,nonce))` 验证；5 秒内须响应且重试 3 次，建议 `MsgId` 排重；默认明文模式，官方推荐安全模式 | 支持明文回调 + `MsgId` 幂等；文档明确提示明文安全系数低，需公网 HTTPS，作为可选入口而非默认 |
| S05 | `sunsky007007-tech/esp32-voice-memory`（GitHub README） | 小智 + 墨水屏 + 本地网页管理 + 13 个 MCP 工具 + 170 项宿主机断言（上游自述） | 本地优先、宿主可测、网页管理端思路 |
| S06 | `qiujun8023/slate`、`eastwoodnet/openinkdashboard`（GitHub README） | 面向 400×300 黑白屏的信息看板，后端渲染/外部 HTTP 推送数据上屏 | 留言是“外部数据源 → 设备”的一条内容流；设备端只做最小消费 |
| S07 | `heisenstudio/InkMessageBoard`、`jeason-j/LilyGo-EPD47-TXTSHOW_SERVER` | MQTT / WebSocket 推送文字到墨水屏；后者提到可对接 HA、公众号、MQTT | MQTT 需常驻 Broker 与设备 MQTT 栈；InkSlate 无现成 MQTT 客户端接入点，暂不选 |

## 4. 小智 KB 适用边界

已读 `xiaozhi-esp32-kb/references/APPLICABILITY.md`：本 KB 适用于小智生态，但**禁止**把 KB 的硬件接线、音频链路、云协议外推到非小智硬件；InkSlate 虽基于 xiaozhi-esp32，但其硬件（Waveshare ESP32-S3-RLCD-4.2 / ST7305 / ES7210+ES8311）与小智 KB 的面包板接线不同。本功能只涉及通用的设备 HTTP 轮询 + 本地 NVS/UI，不引用 KB 的硬件/音频/云协议结论。KB 内也没有“家长留言板”内容。

## 5. 环境基线

| 项 | 值 | 证明边界 |
| --- | --- | --- |
| 仓库/提交 | `Sheldo-G/inkslate` @ `0abbace5bec871254310fa74de018b6c5c4faa55`（main，2026-12-28 clone） | 仅该提交 |
| OS/工具 | Linux；g++ 15.2.0；Python 3.14.4；pwsh **未安装** | 宿主级编译/测试；非 Windows 原构建脚本路径 |
| 模拟器 | cmake/ninja 位于 `~/.espressif/tools`；`managed_components/` 未拉取 | 尚未跑 LVGL 渲染测试 |
| ESP-IDF | `/home/shiwenc/esp/esp-idf` 存在（release/v5.5 分支提交 e48ca657）；工具链在 `~/.espressif/tools` | 设备构建尚未执行，见 B03 |
| 基线宿主测试 | 10549 checks，**2 failures（既有）**：`volume="99999999999"` 期望 100 实得 70 | 与本次无关的既有平台差异，不计本次回归但不得掩盖 |
| 基线审计 | include / contract / format 全通过 | 变更前基线 |
| 基线 sim core | 311 checks，1 failure：`test_sim_core.cc:763 fp != nullptr`（fixture 路径依赖） | 既有环境问题；本次未修复 |

## 6. 方案依赖与关键约束

1. **设备端不能依靠常驻 Web 配置服务**：短窗口 + token + 内存红线（E04）使其不适合长期接收微信侧推送。
2. **设备可做主动 HTTPS/HTTP 客户端轮询**：已有天气直连先例（E05），失败退避与语音让路有成熟模式。
3. **备忘是唯一落点**：直接复用 `MemoStore`/NVS 与主页右列；不新建独立页面。需要解决两件事：
   - 新家长留言可能被已有未完成备忘挤到第 3 条而不在空闲主页显示 → 需“家长来源”标记与待机排序/前缀；
   - 备忘满 8 条时不能静默丢留言 → 中转按游标保留未取走留言，设备满时暂停推进游标。
4. **微信入口必须旁路中转**：个人微信无官方入站 API（WxPusher 官方文档亦区分入站能力）；官方可行路径是 WxPusher 上行回调、公众号回调、或微信内 H5 页面。三者都需要一个可达的中转服务，因此交付一个零第三方依赖的 Python 中转。
5. **安全**：中转分离两个令牌（设备只读轮询 token、家长/回调写 token）；设备只连用户配置的 http/https 地址；令牌类配置沿用 Web 掩码（secret=true）；不记录留言正文与令牌到日志。
6. **构建/测试**：新增纯逻辑文件必须加入三处构建清单并满足 include/format 审计。

## 7. 缺口台账

| ID | 缺口 | 需要的证据（可执行动作） | 当前处理 |
| --- | --- | --- | --- |
| B01 | 无真机验证待机页上屏与 NVS 持久化 | 真机刷入后用桥接推 3 条留言（含空/满/超长/断网），拍照 + 串口 `parent status` + 重启后复查 | 只声明宿主/桥接级验证；不宣称真机通过 |
| B02 | 无真实微信凭据与公网 HTTPS | 配置真实公众号/WxPusher 回调到公网 HTTPS bridge，发送留言观察 seq 与设备显示 | 只用本地 HTTP 与构造回调请求做契约测试 |
| B03 | 设备固件构建未执行 | 加载 ESP-IDF v5.5.6 环境执行 `idf.py build` 并记录结果 | 若本机无法完成 → 标 `BLOCKED`（解除条件：依赖齐备） |
| B04 | 设备轮询任务内部 SRAM 瞬态未实测 | 真机 boot 后开 parent 轮询，串口 `heapstat` 观察最小空闲与最大块，门槛沿用 ≥25K boot / ≥15K 会话 / ≥20K 瞬态 | 不声称满足内存红线；复用天气客户端已验证模式，待真机确认 |
| B05 | 公众号安全/兼容模式未实现 | 若选公众号正式通道，需实现 AES 解密/回包加签并用官方样例向量验证 | 当前仅明文模式 + 文档警示；不作为默认推荐 |
| B06 | 个人微信 Hook 未支持 | 评估合规风险与封号风险后再议 | 明确排除，不做 |
