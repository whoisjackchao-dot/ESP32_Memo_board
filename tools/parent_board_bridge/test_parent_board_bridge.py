# -*- coding: utf-8 -*-
"""家长留言板中转服务 · 单元/契约测试（标准库 unittest，无第三方依赖）。

运行：python3 -m unittest discover -s tools/parent_board_bridge -p 'test_*.py' -v
"""

import hashlib
import json
import os
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import parent_board_bridge as pb  # noqa: E402


DEVICE_TOKEN = "dev-token-0123456789abcdef"
PUSH_TOKEN = "push-token-fedcba9876543210"
WECHAT_TOKEN = "wechat-token-12345678"


def wechat_signature(token, timestamp, nonce):
    return hashlib.sha1("".join(sorted([token, timestamp, nonce])).encode("utf-8")).hexdigest()


class BridgeHttpTest(unittest.TestCase):
    retain = 200

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db_path = os.path.join(self.tmp.name, "board.db")
        self.store = pb.MessageStore(self.db_path, retain=self.retain)
        self.server = pb.make_server(
            "127.0.0.1", 0, self.store,
            device_token=DEVICE_TOKEN, push_token=PUSH_TOKEN,
            wechat_token=WECHAT_TOKEN, wxpusher_app_id=97,
        )
        self.port = self.server.server_address[1]
        self.base = "http://127.0.0.1:%d" % self.port
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)
        self.store.close()
        self.tmp.cleanup()

    def request(self, method, path, token=None, body=None, raw_body=None, headers=None):
        hdrs = dict(headers or {})
        if token is not None:
            hdrs["Authorization"] = "Bearer " + token
        data = None
        if raw_body is not None:
            data = raw_body
        elif body is not None:
            data = json.dumps(body, ensure_ascii=False).encode("utf-8")
            hdrs.setdefault("Content-Type", "application/json")
        req = urllib.request.Request(self.base + path, data=data, headers=hdrs, method=method)
        try:
            with urllib.request.urlopen(req, timeout=5) as resp:
                return resp.status, resp.read().decode("utf-8"), dict(resp.headers)
        except urllib.error.HTTPError as exc:
            body_text = exc.read().decode("utf-8", errors="replace")
            headers_out = dict(exc.headers)
            code = exc.code
            exc.close()
            return code, body_text, headers_out

    def push(self, content, token=PUSH_TOKEN, client_id=None, path="/api/push"):
        body = {"content": content}
        if client_id is not None:
            body["client_id"] = client_id
        return self.request("POST", path, token=token, body=body)

    def poll(self, since=0, token=DEVICE_TOKEN):
        return self.request("GET", "/api/messages?since=%d" % since, token=token)


class TestStore(BridgeHttpTest):
    def test_token_persists_across_reopen(self):
        token = self.store.get_or_create_token("device_token")
        self.assertGreaterEqual(len(token), 24)
        self.store.close()
        self.store = pb.MessageStore(self.db_path)
        self.assertEqual(self.store.get_or_create_token("device_token"), token)

    def test_client_id_duplicate_returns_same_seq(self):
        seq1, latest1, dup1 = self.store.push("第一条", client_id="abc")
        seq2, latest2, dup2 = self.store.push("第二条", client_id="abc")
        self.assertEqual((seq1, latest1, dup1), (1, 1, False))
        self.assertEqual((seq2, latest2, dup2), (1, 1, True))
        self.assertEqual(len(self.store.fetch_since(0)), 1)


class TestAuthAndPoll(BridgeHttpTest):
    def test_poll_requires_device_token(self):
        code, body, _ = self.poll(token=None)
        self.assertEqual(code, 401)
        self.assertIn("unauthorized", body)
        code, _, _ = self.poll(token=PUSH_TOKEN)
        self.assertEqual(code, 401)

    def test_push_requires_push_token(self):
        code, _, _ = self.push("你好", token=None)
        self.assertEqual(code, 401)
        code, _, _ = self.push("你好", token=DEVICE_TOKEN)
        self.assertEqual(code, 401)
        # 设备令牌不能写，push 令牌不能读
        code, _, _ = self.poll(token=DEVICE_TOKEN)
        self.assertEqual(code, 200)

    def test_push_poll_since_and_latest(self):
        code, body, _ = self.poll(0)
        self.assertEqual(code, 200)
        self.assertEqual(json.loads(body), {"ok": True, "messages": [], "latest": 0})

        code, body, _ = self.push("  晚上早点睡 \n", client_id="m1")
        self.assertEqual(code, 200)
        data = json.loads(body)
        self.assertEqual((data["ok"], data["seq"], data["latest"]), (True, 1, 1))

        code, body, _ = self.poll(0)
        data = json.loads(body)
        self.assertEqual(code, 200)
        self.assertEqual(data["latest"], 1)
        self.assertEqual(data["messages"][0]["seq"], 1)
        self.assertEqual(data["messages"][0]["content"], "晚上早点睡")

        code, body, _ = self.poll(1)
        data = json.loads(body)
        self.assertEqual(code, 200)
        self.assertEqual(data["messages"], [])
        self.assertEqual(data["latest"], 1)

        self.assertEqual(self.poll(-1)[0], 400)
        code, _, _ = self.request("GET", "/api/messages?since=abc", token=DEVICE_TOKEN)
        self.assertEqual(code, 400)

    def test_content_validation_48_bytes(self):
        for bad in ("", "   ", "\n\t", "买" * 17, "x" * 49):
            code, body, _ = self.push(bad)
            self.assertEqual(code, 400, bad)
            self.assertIn("invalid_content", body)
        ok48 = "买" * 16  # 48 UTF-8 bytes
        code, body, _ = self.push(ok48)
        self.assertEqual(code, 200)
        self.assertEqual(json.loads(body)["seq"], 1)

    def test_idempotent_client_id(self):
        c1, b1, _ = self.push("带伞", client_id="cid-1")
        c2, b2, _ = self.push("带伞", client_id="cid-1")
        self.assertEqual((c1, c2), (200, 200))
        self.assertEqual(json.loads(b1)["seq"], json.loads(b2)["seq"])
        self.assertEqual(json.loads(b2)["latest"], 1)


class TestRetention(BridgeHttpTest):
    retain = 2

    def test_retention_keeps_latest_window(self):
        for i in range(3):
            self.assertEqual(self.push("留言%d" % i)[0], 200)
        code, body, _ = self.poll(0)
        data = json.loads(body)
        self.assertEqual(code, 200)
        self.assertEqual([m["seq"] for m in data["messages"]], [2, 3])
        self.assertEqual(data["latest"], 3)
        # 被裁剪的旧 seq 不再返回；游标可推进到 latest
        code, body, _ = self.poll(1)
        self.assertEqual([m["seq"] for m in json.loads(body)["messages"]], [2, 3])


class TestH5(BridgeHttpTest):
    def test_parent_page_requires_push_token_and_is_self_contained(self):
        code, body, _ = self.request("GET", "/parent")
        self.assertEqual(code, 403)
        code, body, _ = self.request("GET", "/parent?token=" + PUSH_TOKEN)
        self.assertEqual(code, 200)
        self.assertIn("给小智留言", body)
        self.assertIn("/api/push", body)
        self.assertNotIn("http://", body)
        self.assertNotIn("https://", body)
        self.assertNotIn(PUSH_TOKEN, body)  # 页面本身不硬编码令牌，从 URL 取
        code, _, _ = self.request("GET", "/parent?token=wrong")
        self.assertEqual(code, 403)

    def test_parent_page_resets_dedup_id_when_text_changes(self):
        # 失败后改了内容再发必须换新 client_id；否则同 client_id 幂等重放返回旧 seq
        # 且新内容不会入库（产品边界：重复点击不重复，改内容算新留言）。
        code, body, _ = self.request("GET", "/parent?token=" + PUSH_TOKEN)
        self.assertEqual(code, 200)
        self.assertIn('msg.addEventListener("input", function () { pendingId = null; update(); })',
                      body)

    def test_healthz(self):
        code, body, _ = self.request("GET", "/healthz")
        self.assertEqual(code, 200)
        self.assertTrue(json.loads(body)["ok"])


class TestWxPusher(BridgeHttpTest):
    def wx_body(self, content, app_id=97, uid="UID_x", ts=1766900000, action="send_up_cmd"):
        return {"action": action, "data": {"uid": uid, "appId": app_id, "appName": "demo",
                                            "time": ts, "content": content}}

    def test_wxpusher_uplink_enqueues_and_is_idempotent(self):
        url = "/webhook/wxpusher?token=" + PUSH_TOKEN
        code, body, _ = self.request("POST", url, body=self.wx_body("妈妈：带钥匙"))
        self.assertEqual(code, 200)
        data = json.loads(body)
        self.assertTrue(data["ok"])
        self.assertEqual(data["seq"], 1)
        # 微信/平台重试：同 payload 幂等
        code, body, _ = self.request("POST", url, body=self.wx_body("妈妈：带钥匙"))
        self.assertEqual(json.loads(body)["seq"], 1)
        self.assertEqual(self.poll(0)[0], 200)
        msgs = json.loads(self.poll(0)[1])["messages"]
        self.assertEqual(len(msgs), 1)
        self.assertEqual(msgs[0]["content"], "妈妈：带钥匙")

    def test_wxpusher_rejects_bad_token_and_ignores_other(self):
        bad = "/webhook/wxpusher?token=wrong"
        self.assertEqual(self.request("POST", bad, body=self.wx_body("x"))[0], 401)
        url = "/webhook/wxpusher?token=" + PUSH_TOKEN
        code, body, _ = self.request("POST", url, body=self.wx_body("x", app_id=98))
        self.assertEqual(code, 200)
        self.assertTrue(json.loads(body).get("ignored"))
        self.assertEqual(json.loads(self.poll(0)[1])["messages"], [])
        code, body, _ = self.request("POST", url, body=self.wx_body("x", action="app_subscribe"))
        self.assertEqual(code, 200)
        self.assertTrue(json.loads(body).get("ignored"))
        self.assertEqual(json.loads(self.poll(0)[1])["messages"], [])


class TestWeChatCallback(BridgeHttpTest):
    ts = "1766900000"
    nonce = "nonceabc"

    def signed_query(self, extra=""):
        sig = wechat_signature(WECHAT_TOKEN, self.ts, self.nonce)
        return "signature=%s&timestamp=%s&nonce=%s%s" % (sig, self.ts, self.nonce, extra)

    def text_xml(self, content="晚上早点睡", msg_type="text", msg_id="123456789"):
        return ("<xml><ToUserName><![CDATA[gh_x]]></ToUserName>"
                "<FromUserName><![CDATA[oParent]]></FromUserName>"
                "<CreateTime>1766900000</CreateTime><MsgType><![CDATA[%s]]></MsgType>"
                "<Content><![CDATA[%s]]></Content><MsgId>%s</MsgId></xml>"
                % (msg_type, content, msg_id)).encode("utf-8")

    def test_wechat_verify_and_text_message(self):
        q = self.signed_query("&echostr=hello123")
        code, body, _ = self.request("GET", "/wechat/callback?" + q)
        self.assertEqual(code, 200)
        self.assertEqual(body, "hello123")

        bad = "signature=bad&timestamp=%s&nonce=%s&echostr=x" % (self.ts, self.nonce)
        self.assertEqual(self.request("GET", "/wechat/callback?" + bad)[0], 403)

        q = self.signed_query()
        code, body, _ = self.request(
            "POST", "/wechat/callback?" + q, raw_body=self.text_xml(),
            headers={"Content-Type": "text/xml"})
        self.assertEqual(code, 200)
        self.assertEqual(body, "success")
        msgs = json.loads(self.poll(0)[1])["messages"]
        self.assertEqual(len(msgs), 1)
        self.assertEqual(msgs[0]["content"], "晚上早点睡")

        # 同 MsgId 重试幂等
        code, body, _ = self.request(
            "POST", "/wechat/callback?" + q, raw_body=self.text_xml(),
            headers={"Content-Type": "text/xml"})
        self.assertEqual(code, 200)
        self.assertEqual(len(json.loads(self.poll(0)[1])["messages"]), 1)

        # 非文本消息忽略但仍返回 success
        code, body, _ = self.request(
            "POST", "/wechat/callback?" + q,
            raw_body=self.text_xml(content="", msg_type="image", msg_id="999"),
            headers={"Content-Type": "text/xml"})
        self.assertEqual((code, body), (200, "success"))
        self.assertEqual(len(json.loads(self.poll(0)[1])["messages"]), 1)

    def test_wechat_rejects_bad_signature(self):
        code, _, _ = self.request(
            "POST", "/wechat/callback?signature=bad&timestamp=1&nonce=2",
            raw_body=self.text_xml(), headers={"Content-Type": "text/xml"})
        self.assertEqual(code, 403)
        self.assertEqual(json.loads(self.poll(0)[1])["messages"], [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
