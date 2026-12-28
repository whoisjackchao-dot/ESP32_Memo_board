# C-PB-01 家长留言板最小互操作契约 v1

> 状态：**v2 项目内冻结（2026-12-28，Phase 0 已实施并通过宿主/模拟器测试）**；v1 的“满 8 暂缓接收”已被取代。
> 变更记录：2026-12-28 用户批准方向“家用 x86 mini PC 常驻 H5 作为微信入口；备忘满 8 后依次覆盖旧留言堆栈；先不刷机”，并在 A（家长留言优先）/B（严格 FIFO）中选择 **A**。v2 落地：满 8 覆盖旧留言堆栈并推进游标，不再 deferred。
> 适用范围：`tools/parent_board_bridge`（Python 中转）↔ InkSlate 固件（ESP32-S3）。
> 结论范围：本地契约测试可判定；真实公网/微信通道与设备端真机未验证。

## 1. 角色与令牌

- **device token**：设备用于 `GET /api/messages` 轮询；泄露不能写入留言。
- **push token**：家长 H5、`POST /api/push`、WxPusher/公众号 webhook 用于写入；泄露不能读取留言。
- 令牌长度 8–64（生成值 ≥24 字节随机），仅可打印 ASCII `0x21..0x7e`，无空白/控制符；比较必须使用常量时间比较（设备/桥接两边都不得早退泄露长度以外的内容）。
- 鉴权头优先：`Authorization: Bearer <token>`；桥接同时接受 query `token`（用于不便设置头的微信回调 URL/curl），设备只用头，不把令牌放 URL。

## 2. 设备轮询：`GET {base_url}/api/messages?since=<cursor>`

请求头：`Authorization: Bearer <device_token>`、`Accept: application/json`、`User-Agent: inkslate-parent/1.0`。
`since`：非负十进制整数，设备上次已处理的最大 seq（首次 0）。

成功响应 `200 application/json`：

```json
{
  "ok": true,
  "messages": [
    {"seq": 1, "content": "晚上早点睡", "created_at": 1766900000}
  ],
  "latest": 1
}
```

- `messages` 按 `seq` 升序；仅返回保留窗口内且 `seq > since` 的留言（保留最近 200 条，可由桥接参数配置）；`content` 已去除首尾空白且 UTF-8 字节数 1–48。
- `latest`：桥接曾分配的最大 seq（0 表示从未有留言）；即使保留窗口裁剪也单调不减。
- 未授权：`401 {"ok":false,"error":"unauthorized"}`；`since` 非法：`400 {"ok":false,"error":"invalid_since"}`；其它错误：`{"ok":false,"error":"..."}`。
- 幂等：相同 `since` 重复请求返回相同未确认窗口的留言；不要求服务器端“已读”状态变更。

## 3. 写入：`POST {base_url}/api/push`

请求头：`Authorization: Bearer <push_token>`、`Content-Type: application/json`。
请求体：

```json
{"content":"晚上早点睡","sender":"爸爸","client_id":"可选的幂等键"}
```

- `content` 必填；两端按 UTF-8 字节裁剪/校验，规则 = 去除首尾空白后非空且 ≤48 字节（与 `MemoModel::kMaxContentBytes` 相同）。
- `client_id` 可选，1–64 字符；相同 `client_id` 重复提交返回首次分配的同一 `seq`（幂等）。
- 成功：`200 {"ok":true,"seq":1,"latest":1}`；非法内容：`400 {"ok":false,"error":"invalid_content",...}`；未授权：`401`。
- 不得记录 `content` 正文到桥接/设备日志（只记长度/序号）。

## 4. 微信内 H5 留言页

- `GET /parent?token=<push_token>`：返回自包含移动端 HTML（无外部资源），令牌错误/缺失返回 403 文本；页面使用 `token` 调 `POST /api/push`（`Authorization: Bearer`）。
- 页面提交的 `client_id` 在单次点击期间保持稳定，重复点击/超时重试不产生重复留言。

## 5. Webhook 适配

- **WxPusher 上行**：`POST /webhook/wxpusher?token=<push_token>`，JSON `{"action":"send_up_cmd","data":{"content":"...","uid":"...","time":...}}`；仅处理 `action=send_up_cmd`。若桥接配置 `--wxpusher-app-id`，`data.appId` 必须相等，否则忽略。`client_id = "wxpusher:" + sha256(uid|time|content)` 前缀；处理成功返回 200 JSON（或 `ignored:true`）。
- **微信公众号明文回调（可选）**：`GET/POST /wechat/callback`，使用独立 `wechat_token`（8–32 可打印字符）。GET 校验 `sha1(sort(token,timestamp,nonce)) == signature` 后原样返回 `echostr`；POST 校验同一签名后解析 XML，仅 `MsgType=text` 入队，`client_id="wechat:"+MsgId`（无 `MsgId` 用内容哈希），任何情况 5 秒内响应 `success`。不实现安全/兼容模式（见 B05）。

## 6. 设备配置/NVS 契约（C-PB-02）

| Web/REST key | SettingsStore ns | NVS key | 最大字节 | secret | 语义 |
| --- | --- | --- | --- | --- | --- |
| `parent.url` | `parent` | `url` | 160 | 否 | 中转基址；仅 `http(s)://host[:port][/path]`，无 userinfo/query/fragment/空白；落盘去尾部 `/`；空=清除 |
| `parent.token` | `parent` | `token` | 64 | 是 | 设备轮询 token；8–64 可打印 ASCII；空=清除；GET 快照只回掩码 `前4+***` |
| `parent.enabled` | `parent` | `enabled` | 1 | 否 | `1` 启用 / `0` 或空 关闭 |
| （内部）游标 | `parent` | `cursor` | — | — | 十进制非负整数（string），默认 `0`；不通过 Web/串口暴露 |

- 配置读取每次轮询重新读取，因此改配置后立即生效；`POST /api/text` 写入 `parent.*` 后唤醒轮询任务。
- 设备行前缀：主页家长项为 `家· `，普通项仍为 `· `；备忘 App 家长项为 `[ ] 家· ` / `[x] 家· `。
- 轮询调度：基础 20s；失败退避 20/40/80/160/300s 上限；开机延迟 30s；语音连接/聆听/播报或音乐推流期间推迟 60s；HTTP 超时 8s；响应体上限 16 KiB；HTTP 200 且 JSON `ok=true` 才处理。
- 设备接收处理：
  1. `seq <= cursor` 忽略（重复）；
  2. 内容非法（空/超 48 字节）跳过，游标推进到该 seq（防毒消息阻塞）；
  3. 合法留言追加为 `MemoItem{content, done=false, source=1}`；**备忘满 8 条时不再 deferred**，改由 `MemoStore::AddParentMessage` 在同一把锁内原子覆盖一条旧项并追加新家长留言（策略 A，2026-12-28 用户确认）：
     - ① 最旧的家长来源条目（含已勾选——优先清理旧留言堆栈）；
     - ② 若没有家长留言，覆盖最旧的已完成普通备忘；
     - ③ 若仍没有，覆盖最旧的未完成普通备忘；
     - 被覆盖旧项从 NVS/备忘/待机显示永久移除（桥接 SQLite 仍保留最近 200 条）；写入 NVS 失败则本次不生效、不推进该条游标；
  4. 全部合法留言处理完成后，游标取 max(处理后游标, server `latest`)；同一批多条合法留言在满 8 时依次逐条覆盖；
  5. 至少接受 1 条后立即失效待机主页缓存（`HomePage::InvalidateData`）；
  6. 游标持久化到 NVS `parent/cursor`（每次拉取后若变化写一次）。
  7. `parent status` 的“覆盖旧留言”计数为最近一次拉取覆盖的旧项数；不再存在“待接收/deferred”状态。

## 7. 备忘来源与显示契约（C-PB-03）

- `MemoItem` 追加字段 `int source = 0`（0=普通，1=家长）；`MemoStore` 追加 `virtual bool AddFrom(content, source)`，默认实现等价 `Add(content)`（保持旧 Mock 兼容）；追加 `virtual bool AddParentMessage(content, MemoItem* evicted=nullptr)`，默认委托 `AddFrom(content, kSourceParent)`，真机 `NvsMemoStore` 与 `MockMemo` 覆盖为策略 A 原子覆盖。
- `MemoModel::SelectParentOverwriteVictim(items)` 为覆盖优先级单一实现（空列表返回 -1；① 最旧家长来源（含已完成）② 最旧已完成普通 ③ 最旧未完成普通）。
- NVS JSON 追加可选 `"s":0|1`；旧数据无 `"s"` 解析为 0；保存普通项可省略或写 0，家长项写 1。
- 待机显示顺序：未完成且 `source=1` 的项按插入逆序（最新在前）→ 未完成且 `source!=1` 的项按插入序；总行数仍 2（空闲）/5（对话）；溢出数 = 未完成总数 − 行数（下限 0）。
- 家长来源不改变 8 条/48 字节限制，不改变 `FormatListText` 的编号与完成标记语义。

## 8. 明确不做

- 不做个人微信 Hook/逆向读取；不做多用户账号/云端多租户；不做留言已读回执/撤回/编辑；不做公众号加密模式（本轮）；不改现有 Web `/api/*` 的会话 token 鉴权；不向设备暴露任何新入站 HTTP 端口。
