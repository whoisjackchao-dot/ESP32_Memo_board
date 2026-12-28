#!/usr/bin/env bash
# 读取中转 DB 内的持久化令牌（本地管理员自查用；不要把输出贴到公开场合）
set -euo pipefail
cd "$(dirname "$0")"
docker compose exec -T parent-board python3 -c "
import sqlite3, json
conn = sqlite3.connect('/data/parent_board.db')
meta = dict(conn.execute(\"SELECT key, value FROM meta WHERE key LIKE '%token%'\"))
print(json.dumps(meta, ensure_ascii=False, indent=2))
"
