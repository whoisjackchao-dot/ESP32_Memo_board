# 测试矩阵（家长留言板）

状态枚举：`NOT_RUN` / `BLOCKED` / `FAIL` / `PASS` / `NOT_APPLICABLE_APPROVED`。执行记录与命令见 `07-evidence-log.md`。
更新：2026-12-28（本地可执行项已回填；设备构建与真机项见状态）。

## 桥接服务（T=单元/HTTP 测试，C=本地真实套接字契约）

| 用例 | 层 | 断言 | 状态 |
| --- | --- | --- | --- |
| PB-BR-01 | T | 无/错 device token 的 `GET /api/messages` → 401，不返回留言 | PASS |
| PB-BR-02 | T | 正确 device token，`since=0` 返回按 seq 升序留言与 latest | PASS |
| PB-BR-03 | T | `since` 为最新 seq 时返回空 messages，latest 不变 | PASS |
| PB-BR-04 | T | 非法 `since`（负/非数字）→ 400 | PASS |
| PB-BR-05 | T | push 无/错 token → 401；正确 token 写入成功并返回 seq；device token 不能 push | PASS |
| PB-BR-06 | T | 空/纯空白/49 字节内容（UTF-8）→ 400 且不入库；48 字节边界通过 | PASS |
| PB-BR-07 | T | 相同 `client_id` 重复提交返回同一 seq，不新增记录 | PASS |
| PB-BR-08 | T | 保留窗口裁剪后 `latest` 不下降，旧 seq 不再返回 | PASS |
| PB-BR-09 | T | H5 `/parent?token=<push>` 返回 200 自包含页面，无外部 http(s) 资源；错/无 token 403 | PASS |
| PB-BR-10 | T | WxPusher 上行 JSON 入队；错 token 拒绝；appId 不匹配/其它 action 忽略；重复回调幂等 | PASS |
| PB-BR-11 | T | 公众号 GET 签名正确返回 echostr、错误 403；POST 文本 XML 入队且 `MsgId` 重复幂等；非文本不入队；响应 success | PASS |
| PB-BR-12 | C | 起真实本地 HTTPServer，用 urllib 走完 push→poll→幂等→错误路径（非 mock handler） | PASS（15 项测试全部经真实套接字） |
| PB-BR-13 | T | H5 页面：内容变化（input）重置 `pendingId`（client_id），避免失败后改内容再发被幂等重放吞掉新内容 | PASS（新增 test_parent_page_resets_dedup_id_when_text_changes，RED→GREEN） |

## 设备端纯逻辑（T=宿主 g++ 断言）

| 用例 | 层 | 断言 | 状态 |
| --- | --- | --- | --- |
| PB-UT-01 | T | `ParentBoardModel::NormalizeBaseUrl` 接受 http/https + host + port + path 并去尾 `/`；scheme/host 小写 | PASS |
| PB-UT-02 | T | 拒绝空主机、非 http(s)、userinfo、query、fragment、空白、超 160 字节、坏端口；失败不覆盖输出；空输入=清除 | PASS |
| PB-UT-03 | T | `ValidateToken`：8–64 可打印 ASCII 通过；空/过短/过长/空白/换行/非 ASCII 拒绝 | PASS |
| PB-UT-04 | T | `BuildMessagesUrl` 生成 `base/api/messages?since=N`；base 尾 `/` 归一 | PASS |
| PB-UT-05 | T | `ParseCursor` 接受非负十进制与空串(0)；拒绝负号/字母/溢出 | PASS |
| PB-UT-06 | T | `NextDelayMs` 成功=20s；连续失败 20/40/80/160/300/300s | PASS |
| PB-UT-07 | T | `PlanIngest` 正常多条按序 accepted，内容 trim，游标到最大 seq | PASS |
| PB-UT-08 | T | `PlanIngest` 跳过空/超 48 字节毒消息并推进游标；48 字节边界接受 | PASS |
| PB-UT-09 | T | `PlanIngest`（v2 策略 A）容量不足不再 deferred：accepted 全部合法留言，deferred=0，游标推进到最后 seq | PASS |
| PB-UT-10 | T | `PlanIngest` 空消息且 latest>cursor（保留裁剪）→ 游标推进到 latest；free_slots=0 也接受留言（由存储覆盖） | PASS |
| PB-UT-11 | T | `PlanIngest` 忽略 seq<=cursor 重复/乱序输入稳定按 seq 处理 | PASS |
| PB-UT-12 | T | `MemoModel::HomeDisplayIndices` 家长未完成项最新在前，随后普通未完成项插入序 | PASS |
| PB-UT-13 | T | 家长+普通混合溢出计数 = 未完成总数 − 行数（下限 0） | PASS |
| PB-UT-14 | T | `FormatHomeLine` 家长 `家· 内容`、普通仍 `· 内容`；UTF-8 截断不切半字 | PASS |
| PB-UT-15 | T | `FormatAppLine` 家长 `[ ] 家· 内容` / `[x] 家· 内容`；普通格式回归不变 | PASS |
| PB-UT-16 | T | `MemoStore::AddFrom` 默认实现委托 Add（宿主 spy）；MockMemo 记录 source（sim core +6 断言） | PASS |
| PB-UT-17 | T | WebConfigModel 文本 key `parent.url/token/enabled` 分类、ns/key/长度、secret 掩码规则 | PASS |
| PB-UT-18 | T | `SetTextValue` 归一化 `parent.url`、校验 `parent.token`/`parent.enabled`；非法拒写且旧值保留 | PASS |
| PB-UT-19 | T | 既有备忘测试（默认顺序/格式/48 字节/8 条）全部保持 | PASS |
| PB-UT-20 | T | 既有 WebConfig 文本 key/掩码/白名单回归不破（宿主测试同一二进制） | PASS |
| PB-UT-21 | T | `MemoModel::SelectParentOverwriteVictim` 策略 A：最旧家长（含已勾选）→ 最旧已完成普通 → 最旧未完成普通；空列表 -1 | PASS（新增 `TestMemoParentOverwriteSelection`） |
| PB-UT-22 | T | `MemoStore::AddParentMessage` 默认兼容委托 AddFrom；`MockMemo` 满 8 原子覆盖、evicted 输出、非满直接追加 | PASS（宿主 spy + sim core `TestMockMemoParentOverwrite`） |
| PB-UT-23 | T | 满 8 混合来源/完成态覆盖后：size 仍 8、新家长留言在末尾、被覆盖项从 MockMemo 移除 | PASS（sim core） |

## 审计/构建/真机

| 用例 | 层 | 断言 | 状态 |
| --- | --- | --- | --- |
| PB-AUD-01 | D | `audit_includes.py` 通过（新 apps 模型已在白名单且无 ESP 依赖） | PASS（107 文件 0 违规） |
| PB-AUD-02 | D | `audit_contract.py` 通过（既有页面/按键/token 闸门不破） | PASS（10 个 `/api/*` 端点全过闸 + 1 静态页豁免） |
| PB-AUD-03 | D | `audit_format.py` / `audit_build_config.py` / secrets（本机可用部分）通过 | PASS（format 186 文件新增违例 0；buildcfg 6/6；secrets 追踪面 0 命中 + 未跟踪新文件手工扫描 0 命中） |
| PB-BUILD-01 | D/C | ESP-IDF v5.5.6 `idf.py build` 通过（环境不具备则 BLOCKED） | **BLOCKED**：本机 IDF 5.5.5；`set-target esp32s3` 组件下载在 `espressif/esp-sr (2.3.1)` 停滞，未进入编译即终止并清理（E-2026-12-28-04） |
| PB-HIL-01 | H | 真机配置指向中转，H5 推送 1 条留言，待机主页出现“家· 内容”，串口 `parent status` 成功 | BLOCKED（无真机/未获刷机授权） |
| PB-HIL-02 | H | 真机重启后留言仍在 NVS，待机仍显示 | BLOCKED（无真机） |
| PB-HIL-03 | H | 真机备忘满 8 时按策略 A 覆盖：新留言上屏、被覆盖项移除、游标前进；NVS 保存失败不丢旧项 | BLOCKED（无真机） |
| PB-HIL-04 | H | 真机断网 30s 后恢复：留言补达；父任务内存水位满足 AGENTS 红线 | BLOCKED（无真机） |

## 既有基线（不属本次用例）

| 项 | 结果 | 说明 |
| --- | --- | --- |
| 宿主基线 | 10549 checks, 2 failures（volume `99999999999` 期望 100 实得 70） | 变更前已失败；Phase 0 后 10726 checks 仍为同 2 项；2026-12-28 合并英语打卡 overlay（Linux ParseIntStrict 饱和修复）后 **10726 checks, 0 failures** |
| sim core 基线 | 311 checks, 1 failure（`test_sim_core.cc:763 fp != nullptr` fixture 路径环境） | 变更前已失败；合并英语打卡 overlay 后 **346 checks, 0 failures**（含 MockEnglish 新增用例） |
