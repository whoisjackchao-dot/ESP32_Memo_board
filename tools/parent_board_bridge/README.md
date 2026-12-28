# 家长留言板中转服务（Parent Board Bridge）

把**父母在微信侧的留言**可靠地送到 **InkSlate（小智）** 的备忘录，并在待机主页显示。

- 零第三方依赖：只用 Python 3 标准库（`http.server` + `sqlite3`）。
- 设备**主动轮询**：InkSlate 固件每约 20 秒用自己的 device token 拉取新留言，不需要公网 IP、不需要在设备上常驻 HTTP 服务。
- 留言持久化在 SQLite：设备离线/重启不丢；按单调 `seq` 去重，`client_id/MsgId` 幂等。
- 令牌分离：`device token` 只读，`push token` 只写；日志不记录令牌与留言正文。

完整契约见 `docs/parent-board/contracts/M1-parent-board-contract.md`。

---

## 1. 启动

```bash
cd tools/parent_board_bridge
python3 parent_board_bridge.py --host 0.0.0.0 --port 8787 --db ./parent_board.db
```

首次启动会自动生成 `device_token` 和 `push_token` 并持久化在 SQLite `meta` 表（重启不变），启动日志会打印：

```
设备轮询地址（parent.url）：http://127.0.0.1:8787
设备令牌（parent.token，勿公开）：<device_token>
家长 H5 链接（把主机换成设备可达地址）：http://127.0.0.1:8787/parent?token=<push_token>
```

生产/长期使用建议显式固定令牌（并保存在安全位置）：

```bash
python3 parent_board_bridge.py --host 0.0.0.0 --port 8787 --db ./parent_board.db \
  --device-token "$(openssl rand -hex 16)" \
  --push-token "$(openssl rand -hex 16)"
```

也可用环境变量：`PARENT_BOARD_DEVICE_TOKEN`、`PARENT_BOARD_PUSH_TOKEN`、`PARENT_BOARD_WECHAT_TOKEN`、`PARENT_BOARD_WXPUSHER_APP_ID`。

> 令牌要求 8–64 位可打印 ASCII、不含空白；`--wechat-token` 为 8–32 位。
> 把主机地址换成设备/父母手机**实际可达**的地址（局域网 IP、Tailscale IP 或公网域名）。
> 家用 Linux mini PC 常驻部署推荐直接用 Docker Compose 套件：见 [`deploy/README.md`](deploy/README.md)。

---

## 2. 在设备上配置

### 方式 A：Web 配置页（推荐）

1. 设备上语音说“打开网页配置”或串口 `webcfg on`，手机扫码打开配置页；
2. 找到「家长留言板（微信留言）」；
3. 填「中转地址」（如 `http://192.168.1.10:8787`）、「设备令牌」（bridge 打印的 device token）；
4. 勾选「启用」→ 保存。

### 方式 B：串口（115200）

```
parent url http://192.168.1.10:8787
parent token <device_token>
parent on
parent status
parent poll      # 立即拉取一轮
```

配置存 NVS `ns="parent"`（`url` / `token` / `enabled` / `cursor`）；Web 配置页只回传 token 掩码。
语音工具：`self.parent.status`、`self.parent.refresh`（不提供语音设置令牌）。

> HTTP 明文只建议在可信家庭内网使用；跨公网请用 HTTPS（反向代理 Caddy/Nginx + 证书）。
> 设备端 `parent.url` 仅接受 `http(s)://host[:port][/path]`，拒绝 userinfo/query/fragment/空白。

---

## 3. 父母如何用微信留言（四条路径任选）

### 路径 A：微信内打开 H5 留言页（最简单，无需公众号）

把 `http://<可达地址>:8787/parent?token=<push_token>` 发给父母/发到家庭微信群，父母在微信里点开即可输入留言并发送（移动端适配、微信内置浏览器可用、无外部 CDN）。

- 页面限制 48 UTF-8 字节（约 16 个汉字，与设备备忘上限一致）；
- 持续点击/网络重试沿用同一 `client_id`，不会重复留言；
- 页面本身不含令牌，令牌来自链接 query；请像密码一样保管该链接。

### 路径 B：WxPusher 上行回调（父母在微信公众号里发指令）

1. 在 [WxPusher](https://wxpusher.zjiecode.com/) 创建标准推送应用，记下 `appId`；
2. 把该应用的事件回调地址设为：`https://<可达地址>/webhook/wxpusher?token=<push_token>`；
3. 启动 bridge 时带 `--wxpusher-app-id <appId>`（只接受该应用的回调）；
4. 父母向 WxPusher 公众号发送 `#<appId> 留言内容`，WxPusher 以 `action=send_up_cmd` 回调，本服务取 `data.content` 入队。

> 回调需公网可达（HTTPS）；重试按 `(uid,time,content)` 哈希幂等。

### 路径 C：微信公众号明文回调（可选，门槛较高）

1. 准备一个公网 `http(s)` 可达地址（公众号要求 80/443；建议 HTTPS）；
2. 启动 bridge 加 `--wechat-token <8..32位Token>`；
3. 公众号后台「消息与事件推送」服务器 URL 填 `https://<域名>/wechat/callback`，Token 与 `--wechat-token` 相同，消息加解密方式选**明文模式**；
4. 父母向公众号发送文本消息即可入队。

> 微信官方推荐安全/兼容模式，明文模式安全系数低；本服务目前只实现明文模式（B05 未实现加密），仅在你能接受该风险时使用。处理逻辑 5 秒内返回 `success`，按 `MsgId` 幂等。

### 路径 D：通用 HTTP 推送（企业微信机器人/快捷指令/Home Assistant/脚本）

```bash
curl -X POST "http://<可达地址>:8787/api/push" \
  -H "Authorization: Bearer <push_token>" \
  -H "Content-Type: application/json" \
  -d '{"content":"晚上早点睡","sender":"妈妈","client_id":"optional-dedup-key"}'
```

返回 `{"ok":true,"seq":1,"latest":1}`。任何能发 HTTP 的微信侧自动化（企业微信自建应用回调转发、iOS 快捷指令、Home Assistant `rest_command` 等）都可接到这里。

---

## 4. 数据与接口速查

| 方法与路径 | 鉴权 | 说明 |
| --- | --- | --- |
| `GET /healthz` | 无 | 存活检查 |
| `GET /parent?token=<push_token>` | push | 微信内 H5 留言页 |
| `POST /api/push` | push（Bearer 或 `?token=`） | 写入留言 `{content,sender?,client_id?}` |
| `GET /api/messages?since=<seq>` | device（仅 Bearer） | 设备轮询，返回 `{ok,messages:[{seq,content,created_at}],latest}` |
| `POST /webhook/wxpusher?token=<push_token>` | push（query） | WxPusher `send_up_cmd` 上行回调（可选校验 appId） |
| `GET/POST /wechat/callback` | 微信签名（`--wechat-token`） | 公众号服务器验证 / 明文文本消息回调 |

- 内容校验：trim 后非空且 UTF-8 ≤48 字节；超长/空返回 400 `invalid_content`。
- 保留最近 `--retain` 条（默认 200）；`latest` 单调不回退。
- 设备侧：拉取到留言写入 `MemoStore`（`source=1`），待机主页优先显示（前缀“家· ”，多条时最新在前）。备忘满 8 条时**不再等待清理**：由设备原子覆盖一条旧项（策略 A：① 最旧家长留言（含已勾选）② 最旧已完成普通备忘 ③ 最旧未完成普通备忘），再追加新留言并推进游标；被覆盖项从设备端永久移除（本服务 SQLite 仍保留最近 200 条，不会自动回灌）。NVS 保存失败则本次不生效且不推进游标。

---

## 5. 常见问题与边界

- **设备拉不到**：确认设备与 bridge 网络互通、`parent.enabled=1`、`parent.url` 不带尾 `/`、device token 与 bridge 一致；串口 `parent status` 看 `最近错误`（HTTP 401/连接失败/超时）。
- **留言显示但没在待机页**：确认设备在 `home` 主页；待机空闲右列只显示 2 行未完成项——家长留言会优先显示（多条最新在前），普通备忘排在其后或计入 `+N`。
- **留言满了会覆盖谁**：备忘满 8 条时按策略 A 自动覆盖：① 最旧家长留言（含已勾选）② 最旧已完成普通备忘 ③ 最旧未完成普通备忘；`parent status` 的“覆盖旧留言”为最近一次拉取覆盖数。被覆盖项从设备端永久移除，不会出现在待机页/备忘 App；中转 SQLite 仍保留最近 200 条。想保住某条重要普通备忘：提前删掉不需要的旧条腾出空位；不要把重要备忘勾选为已完成（已完成普通备忘会先于未完成普通备忘被覆盖）。
- **重复留言**：同一 `client_id`/`MsgId` 幂等返回首次 `seq`；不同 `client_id` 的相同文本视为两条合法留言。
- **单点依赖**：bridge 停机期间父母会看到发送失败；已入库留言不丢，恢复后设备自动补拉。
- **安全**：不要把 `push_token` 贴到公开群/公网页面；泄露后重新生成（重新指定 `--push-token` 并在设备更新 device token 如需要）。bridge 日志不打印请求行/正文/令牌。
- **测试**：`python3 -m unittest discover -s tools/parent_board_bridge -p 'test_*.py' -v`（需从仓库根或本目录运行；标准库，无外部依赖）。
