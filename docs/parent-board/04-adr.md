# ADR（家长留言板）

## ADR-P01：设备主动轮询自托管留言中转，而非设备常驻 HTTP 入站

| 字段 | 内容 |
| --- | --- |
| 问题 | 微信侧消息如何可靠进入 InkSlate 的备忘并在待机页显示？ |
| 证据 | 源码 E04：webcfg 为短窗口/扫码 token/内存瞬态约 19–22K；E05：天气客户端已用 `esp_http_client` 后台轮询 + TLS + 退避 + 让路；S01：同类墨水屏项目采用“上游暂存 + 设备定时轮询 + 持久版本号去重” |
| 候选 | A. 设备常驻 HTTP 接收端（局域网直接 POST）；B. 自托管中转 + 设备主动轮询（选定）；C. MQTT Broker 推送；D. 仅依靠小智云端 MCP |
| 选定 | **B**：Python 标准库中转保存留言（SQLite，单调 seq，未取走不丢），设备后台任务按 `since` 拉取并写 `MemoStore`。 |
| 未选定 | A：长时间占内部 SRAM、需固定 token、绕过现有 webcfg 短窗口安全设计；C：InkSlate 无现成 MQTT 客户端接入点，引入新网络栈与 Broker 运维；D：官方小智云不提供面向家长的通用入站接口，且依赖设备激活与外部云。 |
| 用户批准状态 | **已批准方向（2026-12-28，用户）**：家用 x86 mini PC 常驻 H5 中转 + 设备主动轮询；不包含刷机/公网部署/发布 |
| 关联 | R02–R04、R06–R09、R13、M1/M3、G1/G4/G5 |
| 回退条件 | 若用户要求“零中转/纯局域网直推”，需重新评审是否新增低功耗长连接或按需唤醒方案；**不自动退回 A 的常驻 httpd** |
| 实际验证状态 | 中转 HTTP/契约测试：PASS（15 tests）；设备纯逻辑/宿主：PASS（10726 checks, 0 failures）；设备真机：未验证（B01） |

## ADR-P02：中转提供多入口，但以“微信内 H5 + 通用 webhook”为默认可验证路径

| 字段 | 内容 |
| --- | --- |
| 问题 | 个人微信无官方入站 API，父母如何“通过微信”留言？ |
| 证据 | 官方文档 S04：公众号回调需公网 URL、5 秒响应、`MsgId` 排重，默认明文但推荐安全模式；WxPusher 官方文档 S03：标准推送支持 `send_up_cmd` 上行回调（用户发 `#appID 内容` 给公众号）；S02 的小智项目只是设备→微信出站 |
| 候选 | A. 仅公众号回调；B. 仅 WxPusher 上行；C. 仅个人微信 Hook；D. **H5（微信内打开）+ 通用推送 webhook + WxPusher 上行 + 公众号明文回调（可选）** |
| 选定 | **D**：H5 无需公众号资质即可在微信内使用并提交到中转；`POST /api/push` 供企业微信/快捷指令/HA 转发；WxPusher 上行与公众号明文回调作为官方通道适配。 |
| 未选定 | 仅 A：需要认证公众号与公网 HTTPS，门槛高且明文/加密模式复杂；仅 B：要求父母关注 WxPusher 公众号并使用指令格式；C：个人微信 Hook 违反平台规则且账号风险高，明确不做（Q06）。 |
| 用户批准状态 | **已批准（2026-12-28，用户）**：以家用 x86 mini PC 常驻 H5（微信内打开）作为默认微信入口；WxPusher/公众号/通用 webhook 保留为可选，不宣称任一官方通道已完成真实账号验证（B02） |
| 关联 | R02、R06、R07、M1、G1/G5、B02/B05 |
| 回退条件 | 真实 WxPusher/公众号回调格式或权限变化时，保留 H5 与通用 webhook 作为降级可验证入口；公众号安全模式需求触发时另立故事补齐（B05） |
| 实际验证状态 | 本地 HTTP 契约测试：PASS（15 tests，含令牌分离/幂等/保留窗口/H5 自包含/改内容重置 client_id）；真实微信通道：未验证 |

## ADR-P03：家长来源进入现有 `MemoStore`，待机页优先显示并带前缀

| 字段 | 内容 |
| --- | --- |
| 问题 | 如何既“推送到 xiaozhi 的备忘录”又保证新留言在待机页可见？ |
| 证据 | E01/E02/E03：主页右列只显示未完成前 2 行；MemoItem 仅 content+done；NVS JSON 可向后兼容扩展字段；主页有 `InvalidateData` 投递机制 |
| 候选 | A. 不加标记直接 Add（简单但可能被挤到第 3 条不可见，且无法区分来源）；B. 独立留言板页面（偏离“进入备忘录”）；C. **MemoItem 增可选 `source`（0 普通/1 家长，NVS `"s"`，缺省 0）；新增 `MemoStore::AddFrom` 默认兼容；待机显示家长未完成项（最新在前）优先，行前缀“家· ”；写入后 `InvalidateData` 即时刷新** |
| 选定 | **C** |
| 未选定 | A：不满足 R04 的可见性保证；B：与 R03 不符且增加页面/导航维护面 |
| 用户批准状态 | 技术方案为内部可逆实现；界面前缀/排序体验待用户审阅（不阻塞本地实现） |
| 关联 | R03、R04、R10–R12、M2/M3 |
| 回退条件 | 若用户不喜欢来源前缀或优先排序，可改前缀/排序策略而不改存储与桥接契约（`source` 字段可忽略） |
| 实际验证状态 | 宿主纯逻辑测试：PASS（PB-UT-11…16 来源/排序/前缀）；真机渲染：未验证 |

## ADR-P04：满 8 时按策略 A 原子覆盖旧留言堆栈（2026-12-28 用户选 A）

| 字段 | 内容 |
| --- | --- |
| 问题 | 备忘上限 8 条；新家长留言到达且已满时如何处理，既不丢新留言也不扩大存储限制？ |
| 证据 | 备忘硬约束 8 条/48 字节（旧契约）；用户 2026-12-28 指示“满 8 后依次覆盖旧留言堆栈”并在 A/B 中选 **A**；`NvsMemoStore` 已有互斥锁与单次 JSON 写 NVS 模式（可原子完成） |
| 候选 | A. **策略 A**：① 最旧家长留言（含已勾选）② 最旧已完成普通备忘 ③ 最旧未完成普通备忘；B. 严格 FIFO（插入序最旧）；C. 满时 deferred 等待用户清理（v1 旧行为） |
| 选定 | **A**：新增纯函数 `MemoModel::SelectParentOverwriteVictim` 作为优先级单一实现；新增 `MemoStore::AddParentMessage(content, evicted*)`（默认委托 `AddFrom` 保持旧 Mock 兼容）；`NvsMemoStore` 与 `MockMemo` 在锁内一次完成“选淘汰项→删→追加→写 NVS”；`PlanIngest` v2 不再 deferred，满 8 也接收并推进游标；NVS 保存失败不推进游标、不丢旧项 |
| 未选定 | B：会误删未完成的普通用户备忘；C：满 8 后留言无限堆积、父母看不到未送达反馈 |
| 用户批准状态 | **已批准并定稿（2026-12-28，用户选 A）**；不包含刷机/真机验收 |
| 关联 | R13、M2/M3、PB-UT-09/10/21/22/23、PB-HIL-03、契约 v2 §6/§7 |
| 回退条件 | 若用户改选 B 或希望保留旧项供回看，只需调整 `SelectParentOverwriteVictim` 优先级（B 改为返回 0），存储/契约其余不变 |
| 实际验证状态 | 宿主 10726 checks PASS（0 failures）；sim core 346 checks PASS（0 failures）；真机 NVS 并发/失败注入未验证（BLOCKED） |

## ADR-P05：家用 Linux mini PC 以 Docker Compose 常驻中转（2026-12-28 用户确认 Docker 可用）

| 字段 | 内容 |
| --- | --- |
| 问题 | 家用 x86 mini PC 上如何可靠常驻 bridge（开机自启、崩溃重启、令牌/数据持久化）？ |
| 证据 | 用户环境确认：mini PC 为 Linux + Docker 可用、固定局域网 IP、无 AP 隔离、可 ssh；bridge 为纯 Python 标准库单文件；令牌持久化在 SQLite `meta` 表 |
| 候选 | A. 裸机 systemd 直接跑 python3；B. **Docker Compose**（`python:3.12-slim`、`restart: unless-stopped`、卷挂载 DB）；C. 仅手动前台运行 |
| 选定 | **B**：`tools/parent_board_bridge/deploy/` 提供 Dockerfile + docker-compose.yml + deploy.sh（首启生成 600 权限 .env 令牌）+ show_tokens.sh + README；端口 8787 仅 LAN；DB 卷持久化令牌/留言；HEALTHCHECK 打 `/healthz`；日志轮转 5m×3，访问日志已静默（不落 query 令牌） |
| 未选定 | A：依赖 mini PC 系统 Python 版本与手工 unit 维护；C：无开机自启/崩溃恢复 |
| 用户批准状态 | **已确认环境**（2026-12-28）；部署执行因 mini PC 不在手头顺延（不在家），待拿到后执行并验收 L1 |
| 关联 | Q01、Q05、M1/Phase 1、L1 验收门、`deploy/README.md` |
| 回退条件 | 若 mini PC 不便用 Docker，可退回 A：同一脚本与端口参数，用 systemd unit 常驻（deploy/README 的参数可直接套用） |
| 实际验证状态 | 套件本地验证 PASS（bash -n、compose YAML 解析、回环冒烟：push/poll/401/幂等）；**镜像构建、容器运行、开机自启与跨设备访问未验证**（待 mini PC 实测） |
