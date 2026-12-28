# InkSlate · 墨石板

**微雪 ESP32-S3-RLCD-4.2（4.2" 400×300 1-bit 反射屏）的 AI 桌面终端固件**——App 化仪表盘 UI + 完整小智 AI 语音能力。

*An app-style 1-bit dashboard firmware with a full AI voice assistant for the Waveshare ESP32-S3-RLCD-4.2 reflective LCD, built on [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) (MIT).*

<p align="center">
  <img src="docs/screenshots/29_home_idle.png" alt="主页仪表盘" width="48%">
  <img src="docs/screenshots/30_home_chat.png" alt="对话态" width="48%">
  <img src="docs/screenshots/04_weather.png" alt="天气 v2" width="48%">
  <img src="docs/screenshots/07_worldclock.png" alt="世界时钟昼夜地图" width="48%">
</p>

## ✨ 特性

> 一块放在桌面的 4.2 英寸反射屏：抬头看时间天气，开口吩咐小智，顺手记事、学习、听歌。

### 🖥️ 桌面仪表盘
- **主页仪表盘**：一屏看清时间、日期、日出日落与九宫格天气（温度、体感、湿度、风、降水、气压、能见度、云量等），日程与备忘并排显示；对话时原地切换为头像与文字。
- **天气**：实时天气、7 天预报与 24 小时逐时趋势（温度曲线 + 降水概率）。
- **世界时钟**：昼夜晨昏线世界地图，三城市时间、日出日落与昼长一屏掌握。
- **农历与日程**：完整农历、节气与单日时间轴日程，临近事项高亮提醒。

### 🎙️ AI 语音助手
- **开口即用**：唤醒“你好小智”即可对话，用语音完成导航、备忘、日程、天气、番茄钟、音乐、录音、亮度音量、英语打卡与家长留言板等操作。
- **个性化设置**：绑定小智账号后可按设备更换大模型、音色、记忆与角色设定。

### 📚 学习与家庭
- **英语打卡**：打开即进入每日微任务——新词学习卡、词义/语境/拼写小测、即时反馈与错题再练，完成全部任务自动打卡。
- **家长留言板**：父母在微信中打开留言页即可留言；设备定时收取并写入备忘，待机主页以“家· ”前缀优先显示（多条最新在前）。备忘满 8 条时自动覆盖旧项，新留言始终可见。

### 🎵 娱乐与工具
- **音乐与录音**：TF 卡本地音乐播放（mp3/wav）、AI 推流歌词页与录音回放。
- **图片浏览与番茄钟**：1-bit 图片相册与专注计时器，工作休息两相宜。
- **设置**：对比度、音量、时区、小时制等常用选项，改完立即生效。

### 📱 手机配置
- **扫码配网**：开机屏幕展示配网二维码，手机浏览器即可完成 WiFi、天气、备忘、家长留言板等设置，无需电脑。

### 🎛️ 实体交互
- **两键顺手操作**：BOOT / KEY 两键完成导航、确认与语音开关；按键有凸起反馈，长按浮现功能名并立即执行，双击触发页内快捷动作，减少误操作。

## 🖥️ 没有硬件？浏览器直接玩

WASM 模拟器**免构建**：双击打开

```
main/boards/waveshare-s3-rlcd-4.2/sim/dist/standalone/index.html
```

键盘 `B`/`→` = BOOT 键，`K`/`←` = KEY 键；**按住**触发长按（550ms，可看凸起+词牌反馈），连按两下 = 双击，`P` = 导出 PNG。右侧面板可注入天气/日程/备忘等演示数据、切换全部页面状态。

## 🔧 硬件

[Waveshare ESP32-S3-RLCD-4.2](https://www.waveshare.net/wiki/ESP32-S3-RLCD-4.2)：ESP32-S3 16MB Flash / 8MB PSRAM，4.2" 400×300 单色反射屏（ST7305），双麦 ES7210 + 喇叭 ES8311，BOOT/KEY 两键，TF 卡座（音乐/录音/图片可选）。

### 真机实拍

照片中的开发板装在 3D 打印保护壳内（带折叠支架）。反射屏无背光，以下为室内自然光下的实际显示效果：

| 主页仪表盘 | 天气页 | 世界时钟 |
|:---:|:---:|:---:|
| ![主页仪表盘](docs/screenshots/hw_front_home.jpg) | ![天气页](docs/screenshots/hw_front_weather.jpg) | ![世界时钟](docs/screenshots/hw_front_worldclock.jpg) |

| 背面（喇叭孔 + 折叠支架） | 侧面（TF 卡座 / USB-C） |
|:---:|:---:|
| ![背面](docs/screenshots/hw_back.jpg) | ![侧面](docs/screenshots/hw_side.jpg) |

## 🚀 烧录与构建

### 在线烧录（免构建，推荐）

打开 [鹿戴马固件中心 · InkSlate 页面](https://www.16302.com/firmwarehub/zyTYq4n)，选择版本 →「单设备烧录」→ 按提示选串口连接（桌面版 Chrome / Edge）；自备本地 bin 走 [本地烧录](https://www.16302.com/localinit)，识别不到串口用 [烧写诊断向导](https://www.16302.com/flashdoctor)。

### 源码构建（开发者）

依赖：**ESP-IDF v5.5.6**、Windows + PowerShell（脚本为 pwsh；Linux/macOS 可参照手动步骤）。

```powershell
# 1. 一键引导（幂等）：set-target + sdkconfig 板型四行 + secret_config.h 模板复制
pwsh -File scripts/setup_build.ps1

# 2. 天气功能（可选）：编辑 main/boards/waveshare-s3-rlcd-4.2/secret_config.h
#    填入 QWeather API Key/Host（https://dev.qweather.com 免费订阅即可，含 24h 接口）
#    也可以烧录后在 Web 配置页里填（存 NVS，重刷不丢）

# 3. 构建
. <你的IDF路径>/export.ps1
idf.py build

# 4. 烧录（COMx 换成你的串口）
idf.py -p COMx flash
```

本板 USB-Serial-JTAG 有已知怪癖：烧录报 `Could not open COMx` 时用兜底脚本 `python scripts/rlcd_flash.py --port COMx`；烧完停在下载模式（屏不亮）时断电重上电。串口验证用 `scripts/rlcd_serial_capture.py`（不要用 `idf.py monitor`）。详见 [AGENTS.md](AGENTS.md) 与板级 [README](main/boards/waveshare-s3-rlcd-4.2/README.md)。

首次开机：屏幕出配网 QR 码 → 手机扫码进 Web 配置页 → 填 WiFi → 待命可用（语音对话无需注册；定制模型/音色见下节）。

## 🔑 服务申请（均可免费）

### 天气数据 · 和风天气 QWeather

1. 在 [和风天气开发平台](https://dev.qweather.com/) 注册账号（免费订阅即可）
2. 控制台 → 项目管理 → 创建项目，获得 **API Key**；同时记下账号专属的 **API Host**（形如 `xxxx.qweatherapi.com`）
3. 免费订阅覆盖本固件用到的全部接口：实时天气、7 天预报、24 小时逐小时，以及气压/能见度/云量等扩展指标
4. 填入设备：开机扫配网 QR 码进 Web 配置页 →「天气」栏填 Key/Host/城市（存 NVS，重刷不丢）；填写细节见 [USER_MANUAL §7](docs/USER_MANUAL.md)
5. 不填也能用：天气区显示申请引导，其余功能不受影响

> 注：v1.4 起固件使用 QWeather **v1 API**（`/weather/v1/current|daily|hourly`）；旧 v7 API 将于 2027-08-31 停服、2026-12-20 起新注册账号不可用——本仓库实现即 v1，申请 Key 后无需额外操作。

### 小智 AI · 注册与设备绑定

- **不注册直接用**：配网后设备自动连 [小智官方服务器](https://xiaozhi.me)，语音对话开箱即用
- **注册解锁定制**：在 xiaozhi.me 注册并登录控制台，绑定设备后可按设备修改**大模型、音色、记忆与角色设定**等
- **绑定方式（4 位激活码）**：设备处于未绑定状态时，开机会在屏幕显示并语音播报 4 位激活码；在官网输入该码即完成绑定
- **看不到激活码？** 激活码是"未绑定设备"的一次性绑定仪式：设备若已绑定（或想换绑定账号），先在控制台解绑该设备，或重置设备身份（擦除 NVS 后重刷，见 [AGENTS.md](AGENTS.md)），下次开机即重新弹码
- **自建服务器**（开发者可选）：部署 [xiaozhi-esp32-server](https://github.com/xinnan-tech/xiaozhi-esp32-server) 后，把设备 OTA 地址指向自建端点（NVS `wifi.ota_url`，开发向操作），走 websocket 协议、无需激活码

## 🎛️ 按键

| 键 | 短按 | 长按 550ms | 双击 |
|---|---|---|---|
| **BOOT** | 下一项/下一页 | 回主页/主菜单（全局兜底） | 语音对话开关 |
| **KEY** | 上一项 | 确认/进入（列表页进入待删节奏） | 页内次要动作（播放/勾选/滚动…） |

按下即有**顶部凸起**视觉反馈；长按到阈值瞬间浮出**语义词牌**（显示该页该键长按功能）并立即执行；双击出语义词牌+双脉冲。完整键位表见 [docs/USER_MANUAL.md](docs/USER_MANUAL.md)。

## 📖 文档

- [docs/USER_MANUAL.md](docs/USER_MANUAL.md) —— 用户手册（开箱/配网/按键/9 App/语音指令大全/串口命令/Web 配置/SD 目录/FAQ）
- [docs/english-checkin.md](docs/english-checkin.md) —— 英语打卡 App（M1/M2）：页面键位、MCP/串口契约、测试命令与明确限制
- [main/boards/waveshare-s3-rlcd-4.2/README.md](main/boards/waveshare-s3-rlcd-4.2/README.md) —— 板级开发文档
- [main/boards/waveshare-s3-rlcd-4.2/ui/README.md](main/boards/waveshare-s3-rlcd-4.2/ui/README.md) —— UI 框架架构（页面契约/锁模型/新增 App 指南）
- [main/boards/waveshare-s3-rlcd-4.2/sim/README.md](main/boards/waveshare-s3-rlcd-4.2/sim/README.md) —— 模拟器（WASM/SDL、测试体系）
- [docs/screenshots/](docs/screenshots/) —— 全部 32 张页面截图（v1.3 基线：Unifont 点阵小字 + 按键反馈瞬时态）+ 5 张真机实拍（`hw_*.jpg`）
- [AGENTS.md](AGENTS.md) —— AI 辅助开发（agent）约定

## 🧪 测试

宿主测试 + 模拟器渲染断言全在仓库内：`pwsh -File scripts/check_all.ps1`（clean shell 运行；format/host 10180/sim 296+2334/QR/lunar 74802 项）。

## 🙏 致谢与许可

**MIT License**（见 [LICENSE](LICENSE)）。

- 基于 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)（Terrence / 78 及全体贡献者，MIT）；板级支持源自 [ZhouhaoJiang/xiaozhi-esp32](https://github.com/ZhouhaoJiang/xiaozhi-esp32) 分支
- [GNU Unifont](https://unifoundry.com/unifont/) 16.0.04 点阵字体（© Roman Czyborra et al.，OFL-1.1 / GPLv2+字体嵌入例外；字形位图作为数据嵌入，见 `main/boards/waveshare-s3-rlcd-4.2/assets/unifont/`）
- [LVGL](https://lvgl.io)、[QWeather API](https://dev.qweather.com)、Espressif ESP-IDF 组件生态
