# 证据日志（家长留言板）

> 只追加不改写历史。每条证据记录日期、命令、环境、结果与**证明边界**。状态只用枚举：`NOT_RUN`/`BLOCKED`/`FAIL`/`PASS`/`NOT_APPLICABLE_APPROVED`。
> 环境：Linux（Ubuntu），g++ 15.2.0，Python 3.14.4；pwsh 未安装；仓库基线 `0abbace5bec871254310fa74de018b6c5c4faa55`。

## 2026-12-28 基线（变更前）

| 项 | 命令/动作 | 结果 | 结论/边界 |
| --- | --- | --- | --- |
| E-BASE-01 | g++ 编译并运行 `ui/tests/test_framework.cc`（源清单同 `run_tests.ps1`） | 10549 checks, **2 failures**（`test_framework.cc:2083-2084` volume=`99999999999` 期望 100 实得 70） | 既有宿主失败，与家长留言无关；本次不得把它算作新增失败，也不修改该断言 |
| E-BASE-02 | `python3 audit_includes.py` | PASS（105 文件 0 违规） | 变更前基线 |
| E-BASE-03 | `python3 audit_contract.py` | PASS（legacy 0 / 15 页 / 按键单路径 / 10 API 端点过闸） | 变更前基线 |
| E-BASE-04 | `python3 audit_format.py` | PASS（180 文件，新增违例 0，存量豁免 12） | 变更前基线 |
| E-BASE-05 | sim core 宿主编译运行 | 311 checks, 1 failure（`test_sim_core.cc:763 fp != nullptr`，fixture 路径环境） | 既有环境问题，未修复 |

## 2026-12-28 开发与验证

### E-2026-12-28-01 桥接服务 RED → GREEN（T/C）

- 命令：`python3 -m unittest discover -s tools/parent_board_bridge -p 'test_*.py'`
- RED：占位骨架（MessageStore/服务器仅 404 桩）→ **14 tests, 14 failures**（HTTP 404/占位返回值，行为未实现），日志 `/tmp/opencode/bridge_red.log`。
- 实现后 GREEN：**Ran 14 tests ... OK**（真实 `ThreadingHTTPServer` + `urllib`，本地回环 127.0.0.1 随机端口 + 临时 SQLite），日志 `/tmp/opencode/bridge_final.log`。
- 覆盖：PB-BR-01…12（令牌分离/401、48 字节边界、client_id 幂等、since 分页、保留窗口 latest、H5 自包含、WxPusher 上行、公众号签名验证/文本入队/MsgId 幂等/非文本忽略）。
- CLI 冒烟：`timeout 2 python3 tools/parent_board_bridge/parent_board_bridge.py --host 127.0.0.1 --port 0 --db /tmp/opencode/pb_smoke.db --device-token dev-token-smoke-123456 --push-token push-token-smoke-123456` → 正常打印设备地址/令牌/H5 链接/回调说明后由 timeout 终止（退出 124 属预期）。
- 证明边界：本地回环 HTTP；**不是**真实微信公众号/WxPusher 账号、公网 HTTPS 或设备端拉取实测。

### E-2026-12-28-02 设备端纯逻辑/宿主测试 RED → GREEN（T）

- 新增用例先对占位实现运行：`parent_board_model` 桩导致多断言失败并触发越界断言（非单纯编译/环境失败），日志 `/tmp/opencode/host_red.log`。
- 实现后命令（等价 `run_tests.ps1` 的 Linux 手工编译）：
  `g++ -std=c++17 -Wall -Wextra -Werror -I main/boards/waveshare-s3-rlcd-4.2 -I main -I . <framework/apps/*.cc + parent_board_model.cc + test_framework.cc> -o /tmp/opencode/rlcd_ui_fw_test && /tmp/opencode/rlcd_ui_fw_test`
- 结果：**10715 checks, 2 failures**（仅基线 2 项既有 volume 断言；新增 166 checks 全部通过），日志 `/tmp/opencode/host_final.log`。
- 覆盖：PB-UT-01…20；含旧备忘/旧 WebConfig/旧掩码测试回归。
- 证明边界：宿主标准库环境；不会编译 ESP-IDF 代码，不能证明设备端 NVS/HTTP/任务运行。

### E-2026-12-28-03 模拟器核心回归与静态审计（T/D）

- sim core 手工编译（同 `sim/tests/run_sim_tests.ps1` 阶段 1 清单）并运行：**317 checks, 1 failure**（仅基线 `test_sim_core.cc:763 fp != nullptr`；新增 MockMemo `AddFrom` 6 断言通过），日志 `/tmp/opencode/sim_core3.log`。运行产物 `rlcd_t16_capture/` 已清理出 /tmp。
- `audit_includes.py`：**PASS**（107 文件 0 违规），日志 `/tmp/opencode/audit_includes3.log`。
- `audit_contract.py`：**PASS**（58 禁用符号 0 出现 / 15 页注册 / 按键单路径 / 10 个 `/api/*` 端点全过 token 闸门 + 1 静态页豁免），日志 `/tmp/opencode/audit_contract3.log`。
- `audit_format.py`：**PASS**（186 文件，新增违例 0，存量豁免 12），日志 `/tmp/opencode/audit_format3.log`。
- `audit_build_config.py`：**PASS**（6/6），日志 `/tmp/opencode/audit_buildcfg3.log`。
- `scripts/audit_secrets.py`：追踪文件 556 个、7 模式、**0 命中**（`/tmp/opencode/audit_secrets3.log`）；注意该脚本只扫 `git ls-files` 追踪文件，不覆盖本次未跟踪新文件。另用同模式表扫描 `git ls-files --others --exclude-standard`（全部未跟踪文本文件，含 docs/README/代码/测试）：**22 个文件 0 命中**。
- 前端语法：抽取 `webcfg_index.html` 内联 `<script>`（12701 字符）执行 `node --check` → **通过**；`git diff --check` → 通过（无空白错误）。
- 证明边界：静态/宿主级；未跑 LVGL 渲染快照（缺 cmake/lvgl 源或未执行）、未跑 QR 验证、未跑真机 SDK 配置审计（pwsh 缺失）。

### E-2026-12-28-04 设备固件构建尝试（D/C，结果见下）

- 环境发现：`/home/shiwenc/esp/esp-idf` 为 **ESP-IDF v5.5.5**（`tools/cmake/version.cmake`；仓库 AGENTS 期望 v5.5.6）。`export.sh` 因 openocd 缺 `libusb-1.0.so.0` 激活失败；手动设置 `IDF_PATH/IDF_PYTHON_ENV_PATH/PATH` 后可运行 `idf.py --version`（输出 v5.5.5）。
- 准备：复制 `secret_config.h.example` → `secret_config.h`（gitignored）；执行 `python $IDF_PATH/tools/idf.py set-target esp32s3`（日志 `/tmp/opencode/idf_set_target.log`）。组件管理器开始下载 65 个依赖（`managed_components/`，已下 13 个约 217MB），在 `espressif/esp-sr (2.3.1)` 阶段长时间停滞（`/tmp/tmplse8_a6x/component.zip.tmp` 停在约 42MB 不再增长、进程低 CPU 等待）；持续约 8 分钟后仍未完成 `set-target`，人工终止（退出码 143），**未进入 `idf.py build`**。
- 结论：PB-BUILD-01 / G4 记 **BLOCKED**（组件下载停滞未完成 + 本机 IDF 5.5.5≠仓库期望 5.5.6）；**未获得**设备侧编译通过证据，不能宣称固件已可构建/可烧录。解除条件：在 ESP-IDF v5.5.6 环境完成组件拉取（提供组件缓存/可用镜像）后执行 `idf.py set-target esp32s3` + `idf.py build`。
- 副作用与清理：构建尝试修改了受跟踪的 `dependencies.lock`（仅 `idf.version: 5.5.6→5.5.5`），已 `git checkout -- dependencies.lock` 恢复；本次生成的 `build/`、`managed_components/`、`sdkconfig`、`secret_config.h` 已移除（均为本次新建或被 gitignore 的产物），避免残留半成品。

### E-2026-12-28-05 未执行/阻塞项（H）

- PB-HIL-01…04：**BLOCKED**。无真机、未获刷机授权、无真实微信/WxPusher/公众号凭据与公网 HTTPS 部署；不伪造结果。
- LVGL 渲染/截图、真机内存水位（B04）：**NOT_RUN**（无真机/未构建固件）。

### E-2026-12-28-06 Phase 0 策略 A 覆盖：契约 v2 + TDD RED → GREEN（T）

- 用户确认**选项 A**（最旧家长留言（含已勾选）→ 最旧已完成普通 → 最旧未完成普通）；契约 `M1-parent-board-contract.md` §6/§7 升级为 **v2 冻结**（满 8 不再 deferred，改由 `MemoStore::AddParentMessage` 单锁原子覆盖并推进游标）。
- RED：先提交占位实现 `SelectParentOverwriteVictim` 返回 -1、`PlanIngest` 仍 v1 行为 → 宿主编译因占位越界断言中止、sim core 新增 5 失败（`/tmp/opencode/host_v2_red.log`、`/tmp/opencode/sim_v2_red.log`），失败原因均为功能缺失而非环境问题。
- GREEN 实现：`memo_model.{h,cc}` 淘汰选择纯函数；`services.h` `MemoStore::AddParentMessage` 默认委托 `AddFrom`（旧实现零改动兼容）；`device_services.cc` `NvsMemoStore` 同锁内完成“选淘汰项→删→追加→一次写 NVS”（保存失败 NVS 原内容不变）；`parent_board_model.cc` `PlanIngest` v2（不再 deferred，`free_slots` 仅保留兼容）；`parent_board_client.cc` 满走覆盖路径、失败不推进游标、状态/日志改为“覆盖旧留言”计数；`mock_services.{h,cc}` 同步覆盖接口。
- 回归结果：宿主 **10726 checks, 2 failures**（仅基线 volume 2 项，较变更前 +11 checks 且基线失败未增加）；sim core **339 checks, 1 failure**（仅基线 `fp != nullptr`）；桥接 14 tests OK；format/includes/contract/buildcfg/secrets 审计全部 PASS。日志 `/tmp/opencode/host_v2_green.log`、`/tmp/opencode/sim_v2_green.log`。
- 新增用例：PB-UT-21（淘汰选择 6 场景）、PB-UT-22（默认兼容委托 + MockMemo 原子覆盖/evicted）、PB-UT-23（满 8 混合来源覆盖后 size=8/新项在末尾/旧项移除）；PB-UT-09/10 按策略 A 更新预期。
- 证明边界：宿主标准库 + 模拟器环境；**不证明** ESP32 NVS 实际写入、真机显示与并发时序（PB-HIL-03 仍 BLOCKED）。

### E-2026-12-28-07 Phase 1 部署套件与本地冒烟（T/D）

- 交付 `tools/parent_board_bridge/deploy/`：Dockerfile（python:3.12-slim、非 root、HEALTHCHECK 请求 `/healthz`）、docker-compose.yml（`restart: unless-stopped`、端口 8787、DB 卷持久化令牌/留言、日志轮转）、deploy.sh（首启生成 600 权限 .env 令牌 → `docker compose up -d --build`）、show_tokens.sh、README（ssh 步骤/验证/配置卡/回滚）。
- 本机验证：`bash -n` 两脚本语法通过；compose YAML 解析断言通过；令牌生成（30/31 位可打印 ASCII）通过；**回环冒烟与容器启动参数完全一致**：push（家长令牌）→ `{"ok":true,"seq":1}`、poll（设备令牌）→ 留言返回、错误令牌 → 401、同 `client_id` 重推幂等（seq 仍 1）。
- 证明边界：本机无 Docker，**未验证镜像构建、容器内运行、开机自启与跨设备访问**（待 mini PC 实测，见 L1 验收门）；冒烟曾出现 401 为测试脚本孤儿进程占用端口所致（已定位并清理，非服务缺陷），复跑全绿。

### E-2026-12-28-08 产品/代码设计收口（离线，T/D）

- 用户说明（2026-12-28）：mini PC 不在手头（不在家），部署与联调今天做不了 → Phase 1/2 顺延，更新 Q05/00-index/11-landing-plan 记录；聚焦离线产品与代码设计审查。
- 设备端集成代码静态审查（宿主测试未编译的 host 层）：核对 `ParentBoardClient` 依赖的 `Application::GetDeviceState/IsMusicPlaying`、`CustomLcdDisplay::NotifyUserActivity`、`HomePage::kPageId/InvalidateData`、`UiRouter::PostTask`、`DeviceSettings/DeviceMemo/LogHeapProbe`、`WebConfigModel::GetTextValue`、`control_context` 的 `TrimLower/TrimArg`、`RegisterCommand`、`DataParentBoard` 均存在且签名匹配；TLS `crt_bundle_attach` 与既有 `QWeatherClient` 同款；`NvsMemoStore` 的 `RawIndexOfLocked/LoadJsonLocked/SaveJsonLocked` 均为既有私有方法。结论：未发现编译级阻断，但**未经设备编译器/真机验证**（ESP-IDF 构建仍 BLOCKED，见 E-04）。
- v1 残留措辞清理：`parent_board_client.h` 头注释（AddFrom/满时停止 → AddParentMessage/策略 A）；`parent_commands.cc` MCP 描述（deferred → overwritten + 策略 A 说明）；桥接 README 第 4/5 节、板级 README FAQ、`README.md`、`docs/USER_MANUAL.md` 同步为“满 8 覆盖策略 A”与 Docker 套件入口。
- H5 产品边界修复（TDD）：发现“发送失败后改内容再发仍复用旧 `client_id`，幂等重放会返回旧 seq 且新内容不入库”。先加断言 `test_parent_page_resets_dedup_id_when_text_changes`（RED：断言失败），改 `PARENT_PAGE_HTML` 为 input 事件重置 `pendingId`（GREEN）。`python3 -m unittest discover -s tools/parent_board_bridge -p 'test_*.py'` → **15 tests OK**；提取内联 JS `node --check` 通过。
- 文档：新增 ADR-P04（策略 A 覆盖）与 ADR-P05（Docker Compose 常驻），回填 ADR-P01–P03 实际验证状态；`10-delivery.md` 更新交付表/未交付项/Manifest SHA-256；`06-test-matrix.md` 新增 PB-BR-13。
- 证明边界：纯本地静态/单元验证；不证明设备端编译通过、真机 NVS/HTTP 行为或 mini PC/微信内实际访问。

### E-2026-12-28-09 英语打卡功能并入同一 main（T/D，2026-12-28）

- 用户指示：把 `Xiaozhi-EnglishBuddy` 的 `feat/inkslate-english-checkin` 内容作为一个功能并入 `ESP32_Memo_board` 同一 `main`（非独立分支）。
- 整合：以分支 `english-checkin/inkslate-overlay.patch`（基线 `0abbace`，与本仓库一致）做 `git apply --3way`，31 文件（英文打卡 App/工具/页面、MCP/串口命令、NVS store、模拟器/渲染/测试、审计白名单等），4 处冲突（`main/CMakeLists.txt`、`sim/CMakeLists.txt`、`control_plane.cc`、`audit_includes.py`）均为“双方各自追加条目”，手工合并保留家长留言板 + 英语打卡两者；同步带入 `docs/english-checkin.md`、`tools/english_mcp_sim.py`（调整根路径解析）、`english-checkin/`（backend + specs/plans + README）。
- 验证（合并后）：宿主框架 **10726 checks, 0 failures**（overlay 的 Linux `ParseIntStrict` 饱和修复顺带消除原 2 个 volume 基线失败）；英语目标测试 **7392 checks, 0 failures**；sim core **346 checks, 0 failures**（含 MockMemo 覆盖 + MockEnglish）；MCP 软件模拟 **PASS（268 checks, 30 records）**；audit_format/includes/contract/build_config/secrets **全部 PASS**。
- 未执行/边界：sim render 快照（需 LVGL/managed_components 未拉取）、后端 pytest（本机缺 fastapi 等依赖）、ESP-IDF 设备构建与真机验收（仍 BLOCKED）未验证；不宣称设备/真实云端通过。
- 未发现既有测试回退；已推送至 `whoisjackchao-dot/ESP32_Memo_board` main。

## 收尾清单（阶段 6）

- 工作区变更与基线提交：见 `10-delivery.md`；未提交、未推送、未发布。
- 关键文件 SHA-256（生成后回填）：见 `10-delivery.md` Manifest。
