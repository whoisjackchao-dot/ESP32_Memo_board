# 家长留言板 · mini PC Docker 部署（Phase 1）

目标：家用 x86 mini PC（Linux + Docker、固定局域网 IP）上常驻中转服务，家庭内手机与 ESP32 设备均可访问，**不做公网暴露**。

## 前置条件（mini PC）

- Docker + `docker compose` 插件；Docker 服务开机自启（`sudo systemctl enable docker`，一般装完已默认）
- 固定局域网 IP（已确认），与手机/设备同网段、无 AP 隔离
- 端口 8787 未被占用（`ss -tlnp | grep 8787`）
- 若启用防火墙（ufw/firewalld）：仅对家庭网段放行 8787/TCP（如 `sudo ufw allow from 192.168.1.0/24 to any port 8787 proto tcp`）

## 部署步骤

在本机（开发机）执行：

```bash
# 1. 传输整个桥接目录（含 deploy/）到 mini PC
ssh <user>@<miniPC-IP> mkdir -p ~/inkslate-parent-board
scp -r tools/parent_board_bridge <user>@<miniPC-IP>:~/inkslate-parent-board/
```

在 mini PC 上执行：

```bash
cd ~/inkslate-parent-board/parent_board_bridge/deploy
bash deploy.sh <miniPC-IP>        # 传入局域网 IP 用于打印配置卡；缺省也可
bash show_tokens.sh               # 查看生效令牌（与 .env 一致）
```

首次部署会：生成 `.env`（权限 600，含 `DEVICE_TOKEN`/`PUSH_TOKEN`）→ 构建镜像 → `restart: unless-stopped` 常驻启动 → DB 持久化在 `deploy/data/parent_board.db`。

## 验证（对应 L1 验收门）

```bash
# mini PC 本机
curl -s http://127.0.0.1:8787/api/messages -H "Authorization: Bearer <DEVICE_TOKEN>"
# 期望 {"ok": true, "messages": [...], "latest": N}；错误令牌应返回 401

# 重启自恢复
sudo reboot   # 重新登录后 docker compose ps 应为 Up (healthy)
```

手机（家庭 Wi-Fi）浏览器打开家长 H5 链接提交一条留言，再用上面的 curl 确认入库。

## 配置卡（部署后填写并妥善保管，勿外传）

| 项 | 值 |
| --- | --- |
| mini PC 局域网 IP | （填写） |
| 设备 `parent.url` | `http://<miniPC-IP>:8787` |
| 设备 `parent.token` | `.env` 内 `pbdev-` 开头 |
| 家长 H5 链接 | `http://<miniPC-IP>:8787/parent?token=<PUSH_TOKEN>` |

设备侧配置（不刷机阶段可先录入 webcfg，但旧固件不会拉取；刷机授权后才生效）：
Web 配置页「家长留言板」填入 `parent.url` + `parent.token`，启用开关打开。

## 运维

- 查看日志：`docker compose logs --tail 50`（HTTP 访问日志已静默，不记录正文/令牌）
- 升级代码：重新 `scp` 覆盖 `parent_board_bridge.py` 后 `docker compose up -d --build`
- 停止：`docker compose down`（数据保留在 `deploy/data/`）
- **彻底清除/回滚**：`docker compose down && rm -rf data .env`（删除留言与令牌，设备配置同步清空即可断开）

## 明确不做

- 不做公网端口映射/域名/HTTPS；H5 与设备接口仅限家庭局域网
- 不使用真实公众号/WxPusher 凭据（回调接口保留但未启用）
