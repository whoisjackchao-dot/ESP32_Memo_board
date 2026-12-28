#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""家长留言板中转服务（Python 标准库，零第三方依赖）。

职责：
  1. 接收家长侧留言（微信内 H5 页面 / 通用 Bearer API / WxPusher 上行 / 公众号明文回调）；
  2. 用 SQLite 持久化留言（单调 seq、client_id 幂等、保留最近 N 条）；
  3. 给 InkSlate 设备提供只读轮询接口 `GET /api/messages?since=<seq>`。

令牌分离：device token 只读；push token 只写。本服务不记录留言正文与令牌到日志。

运行（示例）：
  python3 parent_board_bridge.py --host 0.0.0.0 --port 8787 --db ./parent_board.db
"""

import argparse
import hashlib
import hmac
import http.server
import json
import os
import secrets
import sqlite3
import sys
import threading
import time
import urllib.parse
import xml.etree.ElementTree as ET

MEMO_MAX_BYTES = 48
RAW_BODY_MAX_BYTES = 16384
WECHAT_BODY_MAX_BYTES = 65536
DEFAULT_RETAIN = 200
TOKEN_MIN_LEN = 8
TOKEN_MAX_LEN = 64
WECHAT_TOKEN_MAX_LEN = 32
TRIM_CHARS = " \t\r\n"


def is_valid_token(token, max_len=TOKEN_MAX_LEN):
    if not isinstance(token, str):
        return False
    if not (TOKEN_MIN_LEN <= len(token) <= max_len):
        return False
    return all(0x21 <= ord(ch) <= 0x7E for ch in token)


def validate_content(raw):
    """与固件 MemoModel::ValidateContent 同口径：trim 后非空且 UTF-8 ≤48 字节。"""
    if not isinstance(raw, str):
        raise ValueError("invalid_content")
    trimmed = raw.strip(TRIM_CHARS)
    if not trimmed:
        raise ValueError("invalid_content")
    if len(trimmed.encode("utf-8")) > MEMO_MAX_BYTES:
        raise ValueError("invalid_content")
    return trimmed


def parse_nonneg_int(raw):
    if isinstance(raw, int):
        return raw if raw >= 0 else None
    if not isinstance(raw, str) or not raw:
        return None
    if not raw.isascii() or not raw.isdigit():
        return None
    value = int(raw)
    if value > (1 << 63) - 1:
        return None
    return value


class MessageStore:
    """SQLite 留言存储。线程安全（RLock 串行化）；seq 单调递增且裁剪后不回退。"""

    def __init__(self, path, retain=DEFAULT_RETAIN):
        if not isinstance(retain, int) or retain < 1:
            raise ValueError("retain must be >= 1")
        self.path = path
        self.retain = retain
        self._lock = threading.RLock()
        self._conn = sqlite3.connect(path, check_same_thread=False, timeout=5.0)
        self._conn.row_factory = sqlite3.Row
        with self._lock:
            self._conn.execute(
                "CREATE TABLE IF NOT EXISTS messages ("
                "seq INTEGER PRIMARY KEY AUTOINCREMENT, "
                "content TEXT NOT NULL, "
                "sender TEXT NOT NULL DEFAULT '', "
                "client_id TEXT UNIQUE, "
                "created_at INTEGER NOT NULL, "
                "source TEXT NOT NULL DEFAULT 'api')"
            )
            self._conn.execute(
                "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)"
            )
            self._conn.commit()

    def close(self):
        with self._lock:
            self._conn.close()

    def get_or_create_token(self, key):
        with self._lock:
            row = self._conn.execute("SELECT value FROM meta WHERE key = ?", (key,)).fetchone()
            if row is not None:
                return row["value"]
            token = secrets.token_urlsafe(24)  # 32 URL-safe chars
            self._conn.execute(
                "INSERT INTO meta(key, value) VALUES(?, ?)", (key, token))
            self._conn.commit()
            return token

    def set_meta(self, key, value):
        with self._lock:
            self._conn.execute(
                "INSERT INTO meta(key, value) VALUES(?, ?) "
                "ON CONFLICT(key) DO UPDATE SET value = excluded.value", (key, value))
            self._conn.commit()

    def latest(self):
        with self._lock:
            row = self._conn.execute(
                "SELECT seq FROM sqlite_sequence WHERE name = 'messages'").fetchone()
            if row is not None:
                return int(row["seq"])
            row = self._conn.execute("SELECT COALESCE(MAX(seq), 0) AS m FROM messages").fetchone()
            return int(row["m"])

    def push(self, content, sender="", client_id=None, source="api"):
        trimmed = validate_content(content)
        if client_id is not None:
            if not isinstance(client_id, str) or not (1 <= len(client_id) <= 64):
                raise ValueError("invalid_client_id")
        if not isinstance(sender, str):
            sender = ""
        sender = sender.strip(TRIM_CHARS)[:64]
        if not isinstance(source, str) or not source:
            source = "api"
        source = source[:16]
        now = int(time.time())
        with self._lock:
            if client_id is not None:
                row = self._conn.execute(
                    "SELECT seq FROM messages WHERE client_id = ?", (client_id,)).fetchone()
                if row is not None:
                    return int(row["seq"]), self.latest(), True
            try:
                cur = self._conn.execute(
                    "INSERT INTO messages(content, sender, client_id, created_at, source) "
                    "VALUES(?, ?, ?, ?, ?)",
                    (trimmed, sender, client_id, now, source))
                seq = int(cur.lastrowid)
                duplicate = False
            except sqlite3.IntegrityError:
                row = self._conn.execute(
                    "SELECT seq FROM messages WHERE client_id = ?", (client_id,)).fetchone()
                if row is None:
                    raise
                seq = int(row["seq"])
                duplicate = True
            # 保留最近 retain 条（按 seq 从新到旧）
            self._conn.execute(
                "DELETE FROM messages WHERE seq NOT IN "
                "(SELECT seq FROM messages ORDER BY seq DESC LIMIT ?)", (self.retain,))
            self._conn.commit()
            return seq, self.latest(), duplicate

    def fetch_since(self, since, limit=None):
        with self._lock:
            sql = ("SELECT seq, content, sender, created_at, source FROM messages "
                   "WHERE seq > ? ORDER BY seq ASC")
            params = [since]
            if limit is not None:
                sql += " LIMIT ?"
                params.append(limit)
            rows = self._conn.execute(sql, params).fetchall()
            return [dict(row) for row in rows]


PARENT_PAGE_HTML = """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>给小智留言</title>
<style>
  body{font-family:-apple-system,BlinkMacSystemFont,"Segoe UI","PingFang SC","Microsoft YaHei",sans-serif;
       background:#f2f3f5;margin:0;padding:16px;color:#111;}
  .card{max-width:560px;margin:0 auto;background:#fff;border-radius:14px;padding:18px;
        box-shadow:0 2px 12px rgba(0,0,0,.08);}
  h1{font-size:20px;margin:0 0 8px;}
  .hint{color:#666;font-size:14px;line-height:1.6;margin:8px 0;}
  .ok{color:#0a7a3d;}.err{color:#c62828;}
  textarea{width:100%;box-sizing:border-box;min-height:120px;font-size:17px;padding:10px;
           border:1px solid #cfd4da;border-radius:10px;outline:none;resize:vertical;}
  textarea:focus{border-color:#2b7de9;}
  button{width:100%;margin-top:12px;padding:12px;border:0;border-radius:10px;
         background:#2b7de9;color:#fff;font-size:17px;}
  button:disabled{background:#a9bfe0;}
</style>
</head>
<body>
<div class="card">
  <h1>给小智留言</h1>
  <p class="hint">留言会进入小智的备忘录，显示在家里的待机屏幕上。</p>
  <textarea id="msg" placeholder="例如：晚上早点睡"></textarea>
  <div class="hint" id="count">0 / 48 字节</div>
  <button id="send" type="button">发送留言</button>
  <p id="result" class="hint"></p>
  <p class="hint">发送后约 20 秒内会出现在小智待机屏上；重复点击不会产生重复留言。</p>
</div>
<script>
(function () {
  "use strict";
  var token = new URLSearchParams(location.search).get("token") || "";
  var msg = document.getElementById("msg");
  var count = document.getElementById("count");
  var result = document.getElementById("result");
  var btn = document.getElementById("send");
  function bytes(s) {
    if (window.TextEncoder) { return new TextEncoder().encode(s).length; }
    return unescape(encodeURIComponent(s)).length;
  }
  var pendingId = null;
  function update() {
    var n = bytes(msg.value.trim());
    count.textContent = n + " / 48 字节";
    count.className = n > 48 ? "hint err" : "hint";
    btn.disabled = !token || n === 0 || n > 48;
  }
  // 内容变化即视为新留言：清空待重试的 client_id，避免改内容后被幂等重放吞掉。
  msg.addEventListener("input", function () { pendingId = null; update(); });
  update();
  btn.addEventListener("click", function () {
    var content = msg.value.trim();
    var n = bytes(content);
    if (!token) { result.textContent = "链接缺少令牌，请使用完整留言链接"; result.className = "hint err"; return; }
    if (n === 0 || n > 48) { result.textContent = "请填写 1–48 字节的留言"; result.className = "hint err"; return; }
    if (!pendingId) {
      pendingId = "h5-" + Date.now().toString(36) + "-" + Math.random().toString(36).slice(2, 10);
    }
    btn.disabled = true;
    result.textContent = "发送中…";
    result.className = "hint";
    fetch("/api/push", {
      method: "POST",
      headers: {"Content-Type": "application/json", "Authorization": "Bearer " + token},
      body: JSON.stringify({content: content, client_id: pendingId, sender: "微信H5"})
    }).then(function (res) {
      return res.json().catch(function () { return {ok: false, error: "bad_response"}; })
        .then(function (data) { return {res: res, data: data}; });
    }).then(function (r) {
      if (r.res.ok && r.data.ok) {
        result.textContent = "已发送（编号 " + r.data.seq + "），稍后会显示在小智上。";
        result.className = "hint ok";
        msg.value = "";
        pendingId = null;
      } else {
        result.textContent = "发送失败：" + (r.data.error || r.res.status);
        result.className = "hint err";
      }
    }).catch(function () {
      result.textContent = "网络错误，请重试（重复发送不会重复留言）";
      result.className = "hint err";
    }).then(function () { update(); });
  });
})();
</script>
</body>
</html>
"""


def wechat_signature(token, timestamp, nonce):
    joined = "".join(sorted([token, timestamp, nonce]))
    return hashlib.sha1(joined.encode("utf-8")).hexdigest()


class ParentBoardHandler(http.server.BaseHTTPRequestHandler):
    server_version = "ParentBoardBridge/1.0"
    sys_version = ""

    # 不打印 requestline（可能携带 query token）与留言正文
    def log_message(self, fmt, *args):
        return

    # ---------- 响应/请求工具 ----------
    def _send(self, status, body, content_type="application/json; charset=utf-8", extra=None):
        if isinstance(body, str):
            body = body.encode("utf-8")
        try:
            self.send_response(status)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Referrer-Policy", "no-referrer")
            for key, value in (extra or {}).items():
                self.send_header(key, value)
            self.end_headers()
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def _json(self, status, obj):
        self._send(status, json.dumps(obj, ensure_ascii=False))

    def _query(self):
        qs = urllib.parse.urlsplit(self.path).query
        return urllib.parse.parse_qs(qs, keep_blank_values=True)

    def _query_one(self, key):
        vals = self._query().get(key)
        return vals[0] if vals else None

    def _presented_token(self):
        auth = self.headers.get("Authorization", "")
        parts = auth.split(None, 1)
        if len(parts) == 2 and parts[0].lower() == "bearer":
            return parts[1].strip()
        return self._query_one("token") or ""

    def _authorized(self, expected, allow_query=True):
        if not isinstance(expected, str) or not expected:
            return False
        auth = self.headers.get("Authorization", "")
        parts = auth.split(None, 1)
        presented = ""
        if len(parts) == 2 and parts[0].lower() == "bearer":
            presented = parts[1].strip()
        elif allow_query:
            presented = self._query_one("token") or ""
        return hmac.compare_digest(
            presented.encode("utf-8"), expected.encode("utf-8"))

    def _read_body(self, max_bytes=RAW_BODY_MAX_BYTES):
        raw_len = self.headers.get("Content-Length")
        if raw_len is None:
            raise ValueError("missing_content_length")
        try:
            length = int(raw_len)
        except (TypeError, ValueError):
            raise ValueError("invalid_content_length")
        if length <= 0 or length > max_bytes:
            raise ValueError("body_out_of_range")
        data = self.rfile.read(length)
        if len(data) != length:
            raise ValueError("short_body")
        return data.decode("utf-8")

    def _json_body(self):
        text = self._read_body(RAW_BODY_MAX_BYTES)
        obj = json.loads(text)
        if not isinstance(obj, dict):
            raise ValueError("json_object_required")
        return obj

    # ---------- GET ----------
    def do_GET(self):
        path = urllib.parse.urlsplit(self.path).path
        try:
            if path == "/healthz":
                return self._json(200, {"ok": True})
            if path == "/parent":
                return self._handle_parent_page()
            if path == "/api/messages":
                return self._handle_messages()
            if path == "/wechat/callback":
                return self._handle_wechat_verify()
            return self._json(404, {"ok": False, "error": "not_found"})
        except Exception:
            return self._json(500, {"ok": False, "error": "internal_error"})

    def _handle_parent_page(self):
        if not self._authorized(self.server.push_token, allow_query=True):
            return self._send(403, "禁止访问：留言链接令牌无效", "text/plain; charset=utf-8")
        csp = ("default-src 'none'; style-src 'unsafe-inline'; "
               "script-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; "
               "form-action 'none'")
        return self._send(200, PARENT_PAGE_HTML, "text/html; charset=utf-8", {"Content-Security-Policy": csp})

    def _handle_messages(self):
        if not self._authorized(self.server.device_token, allow_query=True):
            return self._json(401, {"ok": False, "error": "unauthorized"})
        since = parse_nonneg_int(self._query_one("since"))
        if since is None:
            return self._json(400, {"ok": False, "error": "invalid_since"})
        messages = [
            {"seq": m["seq"], "content": m["content"], "created_at": m["created_at"]}
            for m in self.server.store.fetch_since(since)
        ]
        return self._json(200, {"ok": True, "messages": messages,
                                "latest": self.server.store.latest()})

    def _verify_wechat(self):
        token = self.server.wechat_token
        if not token:
            return False
        signature = self._query_one("signature") or ""
        timestamp = self._query_one("timestamp") or ""
        nonce = self._query_one("nonce") or ""
        if not signature or not timestamp or not nonce:
            return False
        expected = wechat_signature(token, timestamp, nonce)
        return hmac.compare_digest(expected.encode("ascii"), signature.encode("utf-8"))

    def _handle_wechat_verify(self):
        if not self.server.wechat_token:
            return self._json(404, {"ok": False, "error": "wechat_callback_disabled"})
        if not self._verify_wechat():
            return self._send(403, "invalid signature", "text/plain; charset=utf-8")
        echostr = self._query_one("echostr") or ""
        return self._send(200, echostr, "text/plain; charset=utf-8")

    # ---------- POST ----------
    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        try:
            if path == "/api/push":
                return self._handle_push()
            if path == "/webhook/wxpusher":
                return self._handle_wxpusher()
            if path == "/wechat/callback":
                return self._handle_wechat_message()
            return self._json(404, {"ok": False, "error": "not_found"})
        except ValueError as exc:
            return self._json(400, {"ok": False, "error": str(exc) or "invalid_request"})
        except Exception:
            return self._json(500, {"ok": False, "error": "internal_error"})

    def _handle_push(self):
        if not self._authorized(self.server.push_token, allow_query=True):
            return self._json(401, {"ok": False, "error": "unauthorized"})
        obj = self._json_body()
        content = obj.get("content")
        sender = obj.get("sender") if isinstance(obj.get("sender"), str) else ""
        client_id = obj.get("client_id")
        if client_id is not None and not isinstance(client_id, str):
            raise ValueError("invalid_client_id")
        seq, latest, _dup = self.server.store.push(
            content, sender=sender, client_id=client_id, source="api")
        return self._json(200, {"ok": True, "seq": seq, "latest": latest})

    def _handle_wxpusher(self):
        if not self._authorized(self.server.push_token, allow_query=True):
            return self._json(401, {"ok": False, "error": "unauthorized"})
        obj = self._json_body()
        if obj.get("action") != "send_up_cmd":
            return self._json(200, {"ok": True, "ignored": True})
        data = obj.get("data")
        if not isinstance(data, dict):
            return self._json(200, {"ok": True, "ignored": True})
        if self.server.wxpusher_app_id is not None:
            if str(data.get("appId")) != str(self.server.wxpusher_app_id):
                return self._json(200, {"ok": True, "ignored": True})
        content = data.get("content")
        if not isinstance(content, str):
            raise ValueError("invalid_content")
        uid = data.get("uid") if isinstance(data.get("uid"), str) else ""
        ts = data.get("time") if data.get("time") is not None else ""
        digest = hashlib.sha256(
            ("%s|%s|%s" % (uid, ts, content.strip(TRIM_CHARS))).encode("utf-8")).hexdigest()
        client_id = "wxpusher:" + digest[:32]
        seq, latest, _dup = self.server.store.push(
            content, sender="WxPusher", client_id=client_id, source="wxpusher")
        return self._json(200, {"ok": True, "seq": seq, "latest": latest})

    def _handle_wechat_message(self):
        if not self.server.wechat_token:
            return self._json(404, {"ok": False, "error": "wechat_callback_disabled"})
        if not self._verify_wechat():
            return self._send(403, "invalid signature", "text/plain; charset=utf-8")
        try:
            body = self._read_body(WECHAT_BODY_MAX_BYTES)
        except ValueError:
            return self._send(200, "success", "text/plain; charset=utf-8")
        upper = body[:256].upper()
        if "<!DOCTYPE" in upper or "<!ENTITY" in upper:
            return self._send(200, "success", "text/plain; charset=utf-8")
        try:
            root = ET.fromstring(body)
        except ET.ParseError:
            return self._send(200, "success", "text/plain; charset=utf-8")
        if root.tag != "xml":
            return self._send(200, "success", "text/plain; charset=utf-8")
        msg_type = (root.findtext("MsgType") or "").strip()
        content = root.findtext("Content")
        if msg_type == "text" and isinstance(content, str):
            try:
                validate_content(content)
                msg_id = (root.findtext("MsgId") or "").strip()
                if msg_id:
                    client_id = "wechat:" + msg_id
                    if len(client_id) > 64:
                        client_id = "wechat:" + hashlib.sha256(msg_id.encode()).hexdigest()[:32]
                else:
                    client_id = "wechat:" + hashlib.sha256(content.encode()).hexdigest()[:32]
                self.server.store.push(
                    content, sender="WeChat", client_id=client_id, source="wechat")
            except ValueError:
                pass  # 无效内容直接忽略，仍回 success 避免微信重试风暴
        return self._send(200, "success", "text/plain; charset=utf-8")


class _ThreadingServer(http.server.ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True


def make_server(host, port, store, device_token, push_token, wechat_token=None,
                wxpusher_app_id=None):
    """构造 HTTP 服务器（port=0 时由 OS 分配，测试用）。"""
    if not is_valid_token(device_token) or not is_valid_token(push_token):
        raise ValueError("device_token/push_token must be 8..64 printable ASCII chars")
    if wechat_token is not None and not is_valid_token(wechat_token, WECHAT_TOKEN_MAX_LEN):
        raise ValueError("wechat_token must be 8..32 printable ASCII chars")
    srv = _ThreadingServer((host, port), ParentBoardHandler)
    srv.store = store
    srv.device_token = device_token
    srv.push_token = push_token
    srv.wechat_token = wechat_token
    srv.wxpusher_app_id = str(wxpusher_app_id) if wxpusher_app_id is not None else None
    return srv


def build_parser():
    parser = argparse.ArgumentParser(
        description="家长留言板中转服务：接收微信侧留言，供 InkSlate 设备轮询拉取")
    parser.add_argument("--host", default="0.0.0.0", help="监听地址（默认 0.0.0.0）")
    parser.add_argument("--port", type=int, default=8787, help="监听端口（默认 8787）")
    parser.add_argument("--db", default="parent_board.db", help="SQLite 文件路径")
    parser.add_argument("--retain", type=int, default=DEFAULT_RETAIN,
                        help="保留最近多少条留言（默认 200）")
    parser.add_argument("--device-token", default=os.environ.get("PARENT_BOARD_DEVICE_TOKEN"),
                        help="设备只读轮询令牌（缺省自动生成并持久化）")
    parser.add_argument("--push-token", default=os.environ.get("PARENT_BOARD_PUSH_TOKEN"),
                        help="家长/回调写入令牌（缺省自动生成并持久化）")
    parser.add_argument("--wechat-token", default=os.environ.get("PARENT_BOARD_WECHAT_TOKEN"),
                        help="公众号服务器配置 Token（可选，启用明文回调）")
    parser.add_argument("--wxpusher-app-id", default=os.environ.get("PARENT_BOARD_WXPUSHER_APP_ID"),
                        help="WxPusher 应用 ID（可选，校验回调 data.appId）")
    return parser


def resolve_tokens(store, args, parser):
    def pick(value, key):
        if value:
            if not is_valid_token(value):
                parser.error("%s 需为 8..64 位可打印 ASCII 且不含空白" % key)
            store.set_meta(key, value)
            return value
        token = store.get_or_create_token(key)
        if not is_valid_token(token):  # 兼容旧库中的非规范令牌
            token = secrets.token_urlsafe(24)
            store.set_meta(key, token)
        return token

    device_token = pick(args.device_token, "device_token")
    push_token = pick(args.push_token, "push_token")
    if device_token == push_token:
        parser.error("device_token 与 push_token 不能相同")
    wechat_token = args.wechat_token or None
    if wechat_token is not None and not is_valid_token(wechat_token, WECHAT_TOKEN_MAX_LEN):
        parser.error("wechat_token 需为 8..32 位可打印 ASCII 且不含空白")
    return device_token, push_token, wechat_token


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        store = MessageStore(args.db, retain=args.retain)
    except (sqlite3.Error, ValueError) as exc:
        parser.error("无法打开数据库：%s" % exc)
    device_token, push_token, wechat_token = resolve_tokens(store, args, parser)
    srv = make_server(args.host, args.port, store, device_token, push_token,
                      wechat_token=wechat_token, wxpusher_app_id=args.wxpusher_app_id)
    port = srv.server_address[1]
    shown_host = "127.0.0.1" if args.host in ("0.0.0.0", "::") else args.host
    base = "http://%s:%d" % (shown_host, port)
    print("家长留言板中转已启动：%s（监听 %s:%d）" % (base, args.host, port), flush=True)
    print("设备轮询地址（parent.url）：%s" % base, flush=True)
    print("设备令牌（parent.token，勿公开）：%s" % device_token, flush=True)
    print("家长 H5 链接（把主机换成设备可达地址）：%s/parent?token=%s" % (base, push_token),
          flush=True)
    print("通用推送：POST /api/push（Authorization: Bearer <push token>）", flush=True)
    print("WxPusher 上行回调：POST /webhook/wxpusher?token=<push token>", flush=True)
    if wechat_token:
        print("公众号回调（明文）：%s/wechat/callback（Token 已配置）" % base, flush=True)
    else:
        print("公众号回调未启用（--wechat-token 可启用明文回调）", flush=True)
    print("留言保存在 %s；保留最近 %d 条；日志不记录正文/令牌。" % (args.db, args.retain),
          flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n已停止。", flush=True)
    finally:
        srv.server_close()
        store.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
