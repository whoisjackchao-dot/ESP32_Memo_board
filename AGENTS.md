# AGENTS.md

InkSlate（墨石板）——xiaozhi-esp32 在 Waveshare ESP32-S3-RLCD-4.2（400×300 1-bit 反射屏 ST7305）上的 App 化 UI 重构。交互风格参考 hookby/waveshare-rlcd-mic，代码全部自写（保持 MITNC-1.0，禁止从 GPL 项目搬码）。

> 本文件是 AI 辅助开发（agent harness）约定文档。文中"工单 NN"指开发期 issue tracker（`.scratch/`，目录懒创建、不随仓库分发，见 `docs/agents/issue-tracker.md`）。

## 构建

- ESP-IDF v5.5.6；下文 `<IDF_DIR>` 换成你的安装目录，工具路径 `IDF_TOOLS_PATH=<IDF_DIR>\tools`
- 板型：`CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2=y`（附加 `CONFIG_USE_WECHAT_MESSAGE_STYLE=n`、`CONFIG_USE_DEVICE_AEC=y`、`CONFIG_LV_USE_QRCODE=y`，写在 `sdkconfig` 末尾；三项与板级 `config.json` 的 `sdkconfig_append` 保持同步——QR 开关缺失时 webcfg 页二维码整段被编译裁掉，只剩白底框）
- 一键引导（幂等，已完成步骤自动跳过）：`pwsh -File scripts/setup_build.ps1` —— `sdkconfig` 缺失/target 不对时 `idf.py set-target esp32s3`、上述 4 行板型配置查重后追加 sdkconfig 末尾、`secret_config.h`（gitignored，含天气 API Key/Host、时区、NTP）缺失时从 example 复制
- 编译（pwsh）：

```powershell
$env:IDF_TOOLS_PATH='<IDF_DIR>\tools'
. '<IDF_DIR>\esp-idf\export.ps1'
idf.py build *> build.log; $LASTEXITCODE   # 长输出落日志后读尾部
```

- 手工兜底（setup_build.ps1 不可用时）：`idf.py set-target esp32s3` → 手工把上述 4 行板型配置追加到 `sdkconfig` 末尾（先查重）→ 复制 `main/boards/waveshare-s3-rlcd-4.2/secret_config.h.example` 为 `secret_config.h`
- 测试门禁：`pwsh -File scripts/check_all.ps1`（格式审计+宿主+lunar+sim+QR 全量快速套件）；**必须在 clean shell 跑**——IDF `export.ps1` 环境内会因工具链 DLL entry-point 冲突使 host/sim 段误报 `0xC0000139`（非代码回归）；pre-commit 钩子自动跑 `-Fast` 子集（约 30s；重装 `pwsh -File scripts/install_hooks.ps1`，单次跳过 `git commit --no-verify`）
- 外部 API 验收纪律：涉及第三方 API 的改动，验收必须含**真凭据实调项**（占位 Key 通过不算数）
- 国内网络：工具下载用 `$env:IDF_GITHUB_ASSETS='dl.espressif.cn/github_assets'`，pip 用清华源
- 烧录：优先 `idf.py -p COMx flash`（默认 DTR/RTS 复位实测可进下载模式）；若报 `Could not open COMx` / 连不上，用兜底脚本 `python scripts/rlcd_flash.py --port COMx`（强制 `--before usb_reset`，地址自动读 `build/flasher_args.json`，分区表改动后加 `--erase-first` 先整片擦除——注意会连 NVS 一起擦掉，WiFi 凭据需重新配网）；烧完停在下载模式（app 不跑、屏不亮）时 PWR 断电重上电
- 串口验证不要用 `idf.py monitor`（交互式永不退出），用 `python scripts/rlcd_serial_capture.py --port COMx --seconds 45 --out boot.log --reset-first`（先硬复位再定时抓 115200 日志，自动退出）；**注意：脚本关闭串口的瞬间板子会复位一次**（Windows 驱动复位 USB-Serial-JTAG，非固件缺陷）——每次脚本会话结束=设备重启，跨会话比较 uptime/内存水位时须按独立 boot 处理
- 分区预算（`partitions/v2/16m.csv`）：ota_0/ota_1 各 6MiB（app 当前 ~4.92MiB，余量 ~18%）；assets 3.875MiB；新增功能注意预算，assets 烧录偏移由分区表自动解析（`esptool_py_flash_to_partition`），勿硬编码地址
- 内存红线（真机验证纪律）：boot 最小内部空闲 SRAM ≥25K、会话态 ≥15K、天气/TLS 瞬态谷点 ≥20480

## 卫生规则

- 验证证据与浏览器走查产物一律写入仓库**外**的本地笔记目录；仓库只收交付文档与代码（`docs/screenshots/` 是交付物，例外入库）
- 下载/构建/soak 类长输出命令一律先 `*> <log>` 或 `| Out-File <log>` 落日志再读尾部，不直排 stdout
- 日志/证据发布前脱敏：API Key、WiFi SSID/密码不得入库

## Agent skills

### Issue tracker

Issues 以本地 markdown 文件存于 `.scratch/<feature>/`（懒创建）。See `docs/agents/issue-tracker.md`.

### Triage labels

使用默认五个角色标签（needs-triage / needs-info / ready-for-agent / ready-for-human / wontfix）。See `docs/agents/triage-labels.md`.

### Domain docs

单上下文布局：根目录 `GLOSSARY.md` + `docs/adr/`（懒创建）。See `docs/agents/domain.md`.
