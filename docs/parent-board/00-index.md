# 家长留言板 · 文档索引（唯一入口）

> 更新：2026-12-28；当前阶段：**阶段 4/5 本地验证完成，待真机/真实通道验收**；当前节点：**M4（BLOCKED 于 G4/G5）**
> 本目录是 InkSlate 新增“家长留言板”功能的 dayu 生命周期文档。产品能力**尚未在真机/真实微信通道验收**。

## 一屏状态

| 字段 | 内容 |
| --- | --- |
| 当前阶段 | 阶段 4/5：本地桥接/宿主/审计可执行项已通过；真机验收与设备构建 BLOCKED |
| 当前节点 | M4：收口；M1–M3 代码/本地测试完成，M3 真机项未交付 |
| 本会话目标 | 已实现并本地验证：中转收留言 → 设备拉取（纯逻辑/客户端代码）→ 写入 memo → 待机页优先显示 |
| 已冻结 | 最小互操作契约 `contracts/M1-parent-board-contract.md`（2026-12-28，项目内拟定稿） |
| 待批准 | Q01 微信入口最终产品形态（本次仅隔离实现验证）；Q05 烧录/发布/公网部署均未授权 |
| 阻塞 | G4/B03 设备构建（IDF 5.5.5≠5.5.6；esp-sr 组件下载停滞）；B01 无真机；B02 无真实公众号/WxPusher 凭据与公网 HTTPS；B04 内存未实测 |
| 下一步 | Phase 0 完成、Phase 1 Docker 部署套件就绪（`tools/parent_board_bridge/deploy/`）；**mini PC 不在手头（用户 2026-12-28：不在家）→ 部署与联调测试顺延，先做产品与代码设计收口**；刷机仍在后续单独授权门（先不刷机） |
| 文档版本 | 00-index v6；02-requirements v1+R13 已实施；契约 v2；11-landing-plan v2（Phase 0 完成 + Phase 1 套件就绪，部署顺延）；ADR P01–P05；证据 E-01…E-08；验收见 06/07/09 |

## 文档地图

| 文件 | 职责 |
| --- | --- |
| `01-decisions.md` | 决策登记（Q 编号、批准边界、未决项） |
| `02-requirements.md` | 需求（R）与验收门槛（G），已确认/拟定分节 |
| `03-feasibility.md` | 阶段 0 可行性、证据分级、环境基线、缺口台账、同类项目调研 |
| `04-adr.md` | ADR：架构与微信入口选择、未选方案与回退条件 |
| `05-plan.md` | 里程碑 M1–M4、MEC、DoR、演示脚本与明确未交付 |
| `contracts/README.md` | 契约冻结时间表 |
| `contracts/M1-parent-board-contract.md` | 留言中转 ↔ 设备 最小互操作契约（v1） |
| `06-test-matrix.md` | 用例、层次（T/C/H/D）与执行状态 |
| `07-evidence-log.md` | 证据日志（带日期、命令、结果与范围） |
| `08-readiness.md` | 故事 DoR 核对与外部授权 |
| `09-acceptance.md` | 验收门槛判定（含 BLOCKED/未交付） |
| `10-delivery.md` | 交付清单与 manifest / 哈希（文档交付 ≠ 产品完整交付） |
| `11-landing-plan.md` | 时间落地方案：mini PC 常驻 H5、满 8 覆盖、先不刷机的 D0–D3 排期与验收门 |

## 交接（最后更新：2026-12-28）

- 阶段/节点：阶段 4/5 本地验证完成 / M4（G4、G5 BLOCKED）
- 本次完成：桥接服务（15 tests OK）；设备纯逻辑/备忘来源/配置/策略 A 覆盖（宿主 10726 checks, 0 failures；2026-12-28 合并英语打卡 overlay 的 Linux ParseIntStrict 饱和修复顺带消除原 2 个基线失败）；sim core 346 checks, 0 failures（含 MockEnglish）；include/contract/format/buildcfg/secrets 审计通过；文档与契约 v2 交付；Phase 1 Docker 部署套件就绪（部署顺延）；英语打卡功能已合入同一 main
- 本次未完成：设备固件构建（E-04：esp-sr 组件下载停滞，IDF 版本 5.5.5≠5.5.6）；真机刷写/待机显示/NVS/断网补达/内存；真实微信通道与公网部署
- 下一步：在 ESP-IDF v5.5.6 组件齐备环境执行 `idf.py set-target esp32s3`、按 AGENTS 追加板型 5 行、`idf.py build`；获授权后按 `06-test-matrix.md` PB-HIL-* 验收
- 待用户决定：Q05 后续是否授权刷机/公网部署/Release（当前明确先不刷机）；Q07 是否需公众号安全/兼容模式；Phase 1 待拿到 mini PC（Linux+Docker、可 ssh）后部署；已推送：`https://github.com/whoisjackchao-dot/ESP32_Memo_board` main
- 不要重复询问：本次已授权在本地仓库分析与实现该功能；不授权刷机、发布、调用付费服务
- 已知不可信：上游同类项目声明不等于本项目实测；本机宿主/桥接测试不等于 ESP32 真机运行；`dependencies.lock` 已恢复原值，构建目录已清理
