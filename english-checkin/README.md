# 英语打卡（English Check-in）· 配套件

本目录收录“英语打卡”功能的配套件；**固件本体已直接整合进本仓库固件树**（不再以独立分支/覆盖层形式存在）：

- 固件侧源码：`main/boards/waveshare-s3-rlcd-4.2/ui/apps/english_{model,tools,page}.*`、
  `ui/host/control/english_commands.*`、`ui/framework/services.h`、`ui/host/device_services.*` 等
  （与家长留言板功能共存于同一 `main` 分支）
- 功能说明（页面键位 / MCP 与串口契约 / 测试命令）：[`docs/english-checkin.md`](../docs/english-checkin.md)
- MCP 等价软件模拟工具：[`tools/english_mcp_sim.py`](../tools/english_mcp_sim.py)
- 本目录：
  - `backend/` —— 口袋外教（EnglishBuddy）后端服务与测试（FastAPI + SQLAlchemy；含 2026-12-28 的北京时间打卡/设备级幂等修复）
  - `docs/specs/` —— 顶层设计、小智 AI 语音打卡设计方案、设备端 UI 设计
  - `docs/plans/` —— 云端后端与固件/语音链路实施计划

## 状态与边界

- 固件模块为**纯本地**、自编样本词库（3–6 年级共 80 词）、无音频、无真实未成年人数据；与 `backend/` **尚未联调**。
- 宿主/模拟器已验证：`test_english.cc` 7392 checks / 0 failures；sim core 346 checks / 0 failures（含家长留言板）；
  宿主框架测试 10726 checks / 0 failures；4 项静态审计 + 秘密扫描通过；`tools/english_mcp_sim.py` PASS。
- **未验证**：设备 `idf.py build`/烧录、真机 NVS/屏幕、小智云端真实 MCP 往返、真实学生试用。
- `backend/` 的 pytest 需 `fastapi/sqlalchemy/pydantic-settings/python-multipart/httpx/pytest` 依赖；
  本机未安装这些依赖，未在本仓库重跑（来源分支记录 29 passed）。
