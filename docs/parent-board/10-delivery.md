# 阶段 6：交付清单（家长留言板）

> 交付状态：**文档 + 本地代码/测试交付（待审）**；**不是**产品完整交付，不含刷机/发布/公网部署。
> 更新：2026-12-28。

## 交付件

| 类别 | 路径 | 说明 |
| --- | --- | --- |
| 中转服务 | `tools/parent_board_bridge/parent_board_bridge.py` | Python 标准库 HTTP + SQLite；H5/API/WxPusher/公众号明文回调/设备轮询 |
| 中转测试 | `tools/parent_board_bridge/test_parent_board_bridge.py` | 15 项 unittest + 真实本地 HTTP 套接字 |
| 中转说明 | `tools/parent_board_bridge/README.md` | 启动、设备配置、四条微信入口、FAQ/安全边界 |
| 常驻部署套件 | `tools/parent_board_bridge/deploy/` | Dockerfile + docker-compose.yml + deploy.sh + show_tokens.sh + README（家用 Linux mini PC，`restart: unless-stopped`、DB 卷、令牌 .env(600)、/healthz 健康检查；套件已本地验证，**实际部署因 mini PC 不在手头顺延**） |
| 设备纯逻辑 | `main/boards/waveshare-s3-rlcd-4.2/ui/apps/parent_board_model.{h,cc}` | URL/令牌/游标/退避/接收计划；宿主可测 |
| 设备轮询 | `main/boards/waveshare-s3-rlcd-4.2/ui/host/parent_board_client.{h,cc}` | 后台任务、esp_http_client、游标持久化、主页即时失效 |
| 控制面 | `main/boards/waveshare-s3-rlcd-4.2/ui/host/control/parent_commands.{h,cc}` | 串口 `parent` + MCP `self.parent.status/refresh` |
| 备忘/待机集成 | `services.h`、`memo_model.*`、`device_services.cc`、`mock_services.*`、`home_page`（既有消费） | `source` 字段、`AddFrom`、待机优先排序/“家· ”前缀 |
| 配置/Web | `webcfg_model.*`、`web_config_server.cc`、`webcfg_index.html` | `parent.url/token/enabled` 文本 key、掩码、校验、配置区块与配置后唤醒轮询 |
| 构建接入 | `main/CMakeLists.txt`、`sim/CMakeLists.txt`、`ui/tests/run_tests.ps1` | 新增 `.cc` 三处同步；`audit_includes.py` 白名单 |
| 测试 | `ui/tests/test_framework.cc`、`sim/tests/test_sim_core.cc` | 新增父子模型/配置/来源/模拟器断言 |
| 用户文档 | `README.md`、`docs/USER_MANUAL.md`、板级 `README.md` | 功能说明、MCP/串口/Web 配置、FAQ |
| 生命周期文档 | `docs/parent-board/` | 本目录（索引/需求/决策/ADR/契约/计划/测试矩阵/证据/就绪/验收/交付） |
| 英语打卡（整合） | 固件树 `english_*` 等 31 文件 + `docs/english-checkin.md` + `tools/english_mcp_sim.py` + `english-checkin/` | 来自 `Xiaozhi-EnglishBuddy` `feat/inkslate-english-checkin` 分支，已作为同一 `main` 功能合入（与家长留言板共存）；含后端/设计文档配套件 |

## 未交付/未授权

- **家用 mini PC 实际部署与 L1/L2 实测**（Docker 套件已就绪；用户 2026-12-28 说明 mini PC 不在手头/不在家 → 顺延，待拿到后执行）。
- 真机刷写、待机页实拍、NVS 重启保留、断网补达、内存水位实测（B01/B04）。
- 公网 HTTPS 部署、真实微信公众号/WxPusher 凭据验收（B02）；公众号安全/兼容模式（B05）。
- 个人微信 Hook（明确不做）。
- 向 GitHub 推送：2026-12-28 已按用户授权推送至 `https://github.com/whoisjackchao-dot/ESP32_Memo_board` main（Release 未发布）。

## 复现命令（本地）

```bash
# 桥接测试
python3 -m unittest discover -s tools/parent_board_bridge -p 'test_*.py' -v
# 宿主测试（Linux 手动等价 run_tests.ps1 编译命令见 07-evidence-log.md）
# 审计
python3 main/boards/waveshare-s3-rlcd-4.2/ui/tests/audit_includes.py
python3 main/boards/waveshare-s3-rlcd-4.2/ui/tests/audit_contract.py
python3 main/boards/waveshare-s3-rlcd-4.2/ui/tests/audit_format.py
python3 main/boards/waveshare-s3-rlcd-4.2/ui/tests/audit_build_config.py
python3 scripts/audit_secrets.py
```

## 版本标识

- 基线提交：`0abbace5bec871254310fa74de018b6c5c4faa55`（`Sheldo-G/inkslate` main，2026-12-28 clone）
- 家长留言板提交 `ea080d0`（50 files changed, +3768/−26）；2026-12-28 后续提交整合英语打卡功能（来自 `Xiaozhi-EnglishBuddy` `feat/inkslate-english-checkin`，同一 `main`，与家长留言板共存）；均**推送到 `https://github.com/whoisjackchao-dot/ESP32_Memo_board` 的 `main`**（用户授权；远端原占位 Initial commit 被本项目完整历史替换）；**未打 tag、未发布 Release**。
- `dependencies.lock` 在构建尝试中被组件管理器改写为 IDF 5.5.5，已恢复为基线（不纳入交付）；`build/`、`managed_components/`、`sdkconfig`、`secret_config.h` 清理完毕。

## Manifest（SHA-256，2026-12-28 工作区内容）

| 文件 | SHA-256 |
| --- | --- |
| `tools/parent_board_bridge/parent_board_bridge.py` | `065d7965792894b6a4033d99772fcc78edcee7d5f784b9e1fea902ab00779c18` |
| `tools/parent_board_bridge/test_parent_board_bridge.py` | `0b212c053d509286211c2cfa03d5ebbb96e9a9699302d59732751abd42e6e04c` |
| `tools/parent_board_bridge/README.md` | `c5788969f7ca02a80effa61ceb6373399d8c3d152d3ca4000508f2ff931ddfe9` |
| `tools/parent_board_bridge/deploy/Dockerfile` | `037cef50a8ca5e6ed04891ae2e5181b586361eafcc17fca53e0014cba1bd411c` |
| `tools/parent_board_bridge/deploy/docker-compose.yml` | `2ff3619a89378fd9245bea60bf2111c2d8ca2cd7ecd65fc8d79a7e0d96d60a94` |
| `tools/parent_board_bridge/deploy/deploy.sh` | `de9b0e407c9e7ff4d0d2bd6a11cf1dd09211e221f07752065da5dae0f8ba36fd` |
| `tools/parent_board_bridge/deploy/show_tokens.sh` | `9a52638247fda7521cfdd7de888b24c10038099c82a125f2704f2cb12a283db4` |
| `tools/parent_board_bridge/deploy/README.md` | `33bedf1b818c5d719dcf00347eb6c43fc4edf1239998455fa6f573b16fb76977` |
| `ui/apps/parent_board_model.h` | `3e3f6d82ad50cb37577f13971990fc5069dd49743b05f0567545967875034323` |
| `ui/apps/parent_board_model.cc` | `5fd3d6192f219a067185a043b92ace06726ab0b702cb10ec28dc79cea6671cde` |
| `ui/host/parent_board_client.h` | `363ff413fe387e806edcbe491c9200d60a8e52be634e0df7eb24255b895385d5` |
| `ui/host/parent_board_client.cc` | `f2bcb4fdc81eaf3704cae22ddeaf7731c96a813fcd1fa67aa14b266e07214c59` |
| `ui/host/control/parent_commands.h` | `fd1dbddae4f6dc94c9e7a033a81b9478c389757dea7e7a7e344367b0dc2d6d34` |
| `ui/host/control/parent_commands.cc` | `30678a9b2f549d3a56edee229dfa99e05753bdbdc569fa7a38d7545d2980ef88` |
| `ui/host/webcfg_index.html` | `a604e5983edeb6fc8ae4fefd41f5a334406126b15f17627d9869c629fa59809e` |
| `docs/parent-board/contracts/M1-parent-board-contract.md` | `e5e3394f266f9c138acfb6ff2ba071f5e597260de0c509752c90aa56325b9db1` |

> 上表路径相对 `main/boards/waveshare-s3-rlcd-4.2/`（`tools/...` 与契约相对仓库根）。哈希绑定 2026-12-28 工作区内容；文档后续编辑不会改变代码产物哈希。
