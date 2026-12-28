#!/usr/bin/env bash
# 家长留言板中转服务 · mini PC 一键部署（Docker Compose）
# 在 mini PC 上、deploy/ 目录内执行：bash deploy.sh [本机局域网IP]
set -euo pipefail
cd "$(dirname "$0")"

LAN_IP="${1:-}"

command -v docker >/dev/null || { echo "错误：未安装 docker"; exit 1; }
docker compose version >/dev/null 2>&1 || { echo "错误：缺少 docker compose 插件"; exit 1; }

# 数据目录：容器内以 uid 1000（bridge）读写
mkdir -p data
if [ "$(id -u)" -ne 1000 ] && [ ! -w data ]; then
  echo "data/ 当前用户不可写，尝试 sudo chown 1000:1000 ..."
  sudo chown 1000:1000 data
fi

# 首次部署生成令牌（8..64 位可打印 ASCII；与设备侧 webcfg 校验一致）
if [ ! -f .env ]; then
  DEVICE_TOKEN="pbdev-$(tr -dc 'A-Za-z0-9' < /dev/urandom | head -c 24)"
  PUSH_TOKEN="pbpush-$(tr -dc 'A-Za-z0-9' < /dev/urandom | head -c 24)"
  umask 077
  printf 'DEVICE_TOKEN=%s\nPUSH_TOKEN=%s\n' "$DEVICE_TOKEN" "$PUSH_TOKEN" > .env
  umask 022
  echo "已生成 .env（权限 600，含设备/家长令牌）"
else
  echo ".env 已存在，沿用既有令牌"
fi

docker compose up -d --build

sleep 2
docker compose ps

echo
if [ -n "$LAN_IP" ]; then
  BASE="http://$LAN_IP:8787"
else
  BASE="http://<本机局域网IP>:8787"
fi
echo "部署完成。配置信息（令牌可用 bash show_tokens.sh 查看）："
echo "  设备 webcfg parent.url   = $BASE"
echo "  设备 webcfg parent.token = \$DEVICE_TOKEN（.env 内 pbdev- 开头）"
echo "  家长 H5 链接             = $BASE/parent?token=\$PUSH_TOKEN（.env 内 pbpush- 开头）"
echo "本机自检：curl -s -H \"Authorization: Bearer \$(grep DEVICE_TOKEN .env | cut -d= -f2)\" $BASE/api/messages"
