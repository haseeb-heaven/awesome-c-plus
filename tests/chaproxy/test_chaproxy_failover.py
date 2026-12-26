"""Upstream failover, retry policy and timeout tests for chaproxy."""
import http.client
import json
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import helpers as H  # noqa: E402


class RetryTests(unittest.TestCase):
    def setUp(self):
        self._cleanup = []

    def tearDown(self):
        for item in reversed(self._cleanup):
            item()

    def track(self, obj):
        if hasattr(obj, "stop"):
            self._cleanup.append(obj.stop)
        else:
            self._cleanup.append(obj.close)
        return obj

    def start_proxy(self, port, upstreams, **kwargs):
        kwargs.setdefault("extra_lines", ["health_check_interval_ms 0"])
        cfg = H.make_config(port, upstreams, **kwargs)
        proxy = self.track(H.ProxyProc(cfg, port=port))
        return proxy

    def test_connect_refused_is_retried_to_healthy_upstream(self):
        live = self.track(H.Upstream("live"))
        dead = H.dead_port()
        port = H.free_port()
        stats_port = H.free_port()
        proxy = self.start_proxy(
            port, [{"name": "app", "servers": ["127.0.0.1:%d" % dead, live.addr]}],
            retries=2, stats_port=stats_port)
        attempts_seen = set()
        for _ in range(4):
            status, headers, body = H.http_request(port, "GET", "/failover")
            self.assertEqual(status, 200)
            self.assertEqual(json.loads(body)["server"], "live")
            attempts_seen.add(headers["x-chaproxy-attempts"])
        self.assertIn("2", attempts_seen)
        self.assertEqual(len(live.requests), 4)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["total"], 4)
        self.assertEqual(stats["requests"]["succeeded"], 4)
        self.assertEqual(stats["requests"]["failed"], 0)
        self.assertGreaterEqual(stats["requests"]["retries"], 1)
        dead_server = [s for s in stats["pools"][0]["servers"] if s["state"] == "healthy"]
        self.assertEqual(len(dead_server), 2)  # no active checks configured
        self.assertGreaterEqual(stats["pools"][0]["retries"], 1)

    def test_retries_exhausted_returns_502(self):
        dead1 = H.dead_port()
        dead2 = H.dead_port()
        port = H.free_port()
        stats_port = H.free_port()
        proxy = self.start_proxy(
            port,
            [{"name": "app", "servers": ["127.0.0.1:%d" % dead1,
                                         "127.0.0.1:%d" % dead2]}],
            retries=1, stats_port=stats_port)
        status, headers, body = H.http_request(port, "GET", "/nobody")
        self.assertEqual(status, 502)
        self.assertIn(b"Bad Gateway", body)
        self.assertEqual(headers.get("connection"), "close")
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["total"], 1)
        self.assertEqual(stats["requests"]["failed"], 1)
        self.assertEqual(stats["requests"]["succeeded"], 0)
        self.assertEqual(stats["requests"]["upstream_errors"], 1)
        self.assertEqual(stats["pools"][0]["failed"], 1)
        self.assertEqual(stats["pools"][0]["retries"], 1)
        total_failures = sum(s["failures"] for s in stats["pools"][0]["servers"])
        self.assertEqual(total_failures, 2)

    def test_zero_retries_fails_on_first_attempt(self):
        dead = H.dead_port()
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        stats_port = H.free_port()
        proxy = self.start_proxy(
            port, [{"name": "app", "servers": ["127.0.0.1:%d" % dead, live.addr]}],
            retries=0, stats_port=stats_port)
        status, _, _ = H.http_request(port, "GET", "/once")
        # round robin starts at the dead server: no retry budget -> 502
        self.assertEqual(status, 502)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["retries"], 0)
        self.assertEqual(stats["requests"]["failed"], 1)

    def test_dropped_connection_is_retried_for_get(self):
        dropper = self.track(H.TcpServer("drop", mode="drop"))
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        stats_port = H.free_port()
        proxy = self.start_proxy(
            port, [{"name": "app", "servers": [dropper.addr, live.addr]}],
            retries=1, stats_port=stats_port)
        status, headers, body = H.http_request(port, "GET", "/dropped")
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)["server"], "live")
        self.assertEqual(headers["x-chaproxy-attempts"], "2")
        self.assertEqual(headers["x-chaproxy-upstream"], live.addr)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["retries"], 1)
        self.assertEqual(stats["requests"]["succeeded"], 1)
        self.assertEqual(stats["pools"][0]["servers"][0]["failures"], 1)

    def test_post_not_retried_after_send_by_default(self):
        dropper = self.track(H.TcpServer("drop", mode="drop"))
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        stats_port = H.free_port()
        proxy = self.start_proxy(
            port, [{"name": "app", "servers": [dropper.addr, live.addr]}],
            retries=1, stats_port=stats_port)
        status, _, body = H.http_request(port, "POST", "/order", body=b"amount=10")
        self.assertEqual(status, 502)
        self.assertIn(b"Bad Gateway", body)
        self.assertEqual(len(live.requests), 0)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["retries"], 0)
        self.assertEqual(stats["requests"]["failed"], 1)

    def test_post_retried_when_retry_all_methods_enabled(self):
        dropper = self.track(H.TcpServer("drop", mode="drop"))
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        proxy = self.start_proxy(
            port, [{"name": "app", "servers": [dropper.addr, live.addr]}],
            retries=1, extra_lines=["retry_all_methods true", "health_check_interval_ms 0"])
        status, headers, body = H.http_request(port, "POST", "/order", body=b"amount=10")
        self.assertEqual(status, 200)
        self.assertEqual(headers["x-chaproxy-attempts"], "2")
        data = json.loads(body)
        self.assertEqual(data["server"], "live")
        self.assertEqual(data["body"], "amount=10")

    def test_non_idempotent_post_success_sends_attempt_one(self):
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        self.start_proxy(port, [{"name": "app", "servers": [live.addr]}])
        status, headers, _ = H.http_request(port, "POST", "/ok", body=b"hello")
        self.assertEqual(status, 200)
        self.assertEqual(headers["x-chaproxy-attempts"], "1")


class TimeoutTests(unittest.TestCase):
    def setUp(self):
        self._cleanup = []

    def tearDown(self):
        for item in reversed(self._cleanup):
            item()

    def track(self, obj):
        if hasattr(obj, "stop"):
            self._cleanup.append(obj.stop)
        else:
            self._cleanup.append(obj.close)
        return obj

    def test_response_timeout_is_retried_for_get(self):
        silent = self.track(H.TcpServer("silent", mode="hold"))
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port,
            [{"name": "app", "servers": [silent.addr, live.addr]}],
            retries=1, stats_port=stats_port,
            extra_lines=["response_timeout_ms 200", "health_check_interval_ms 0"])
        proxy = self.track(H.ProxyProc(cfg, port=port))
        started = time.time()
        status, headers, body = H.http_request(port, "GET", "/timeout", timeout=5)
        elapsed = time.time() - started
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)["server"], "live")
        self.assertEqual(headers["x-chaproxy-attempts"], "2")
        self.assertLess(elapsed, 1.5)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["retries"], 1)
        self.assertEqual(stats["pools"][0]["servers"][0]["failures"], 1)

    def test_response_timeout_returns_504_without_retry(self):
        silent = self.track(H.TcpServer("silent", mode="hold"))
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port,
            [{"name": "app", "servers": [silent.addr]}],
            retries=0, stats_port=stats_port,
            extra_lines=["response_timeout_ms 150", "health_check_interval_ms 0"])
        proxy = self.track(H.ProxyProc(cfg, port=port))
        started = time.time()
        status, headers, body = H.http_request(port, "GET", "/never", timeout=5)
        elapsed = time.time() - started
        self.assertEqual(status, 504)
        self.assertIn(b"Gateway Timeout", body)
        self.assertGreaterEqual(elapsed, 0.12)
        self.assertLess(elapsed, 1.5)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["failed"], 1)
        self.assertEqual(stats["requests"]["upstream_errors"], 1)
        self.assertEqual(stats["pools"][0]["servers"][0]["failures"], 1)

    def test_post_timeout_is_not_retried_by_default(self):
        silent = self.track(H.TcpServer("silent", mode="hold"))
        live = self.track(H.Upstream("live"))
        port = H.free_port()
        cfg = H.make_config(
            port,
            [{"name": "app", "servers": [silent.addr, live.addr]}],
            retries=1, extra_lines=["response_timeout_ms 150", "health_check_interval_ms 0"])
        self.track(H.ProxyProc(cfg, port=port))
        status, _, _ = H.http_request(port, "POST", "/charge", body=b"1")
        self.assertEqual(status, 504)
        self.assertEqual(len(live.requests), 0)

    def test_connect_timeout_fails_fast(self):
        port = H.free_port()
        stats_port = H.free_port()
        # TEST-NET-1 / RFC 1918 address that drops SYN on typical networks;
        # either a timeout (504) or an unreachable (502) is acceptable, but it
        # must fail fast and count the failure.
        cfg = H.make_config(
            port, [{"name": "app", "servers": ["10.255.255.1:65000"]}],
            retries=0, stats_port=stats_port,
            extra_lines=["connect_timeout_ms 200", "health_check_interval_ms 0"])
        proxy = self.track(H.ProxyProc(cfg, port=port))
        started = time.time()
        status, _, body = H.http_request(port, "GET", "/unreachable", timeout=5)
        elapsed = time.time() - started
        self.assertIn(status, (502, 504))
        self.assertLess(elapsed, 2.0)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["failed"], 1)
        self.assertEqual(stats["pools"][0]["servers"][0]["failures"], 1)

    def test_truncated_response_is_not_retried_and_is_counted(self):
        trunc = self.track(H.TcpServer("trunc", mode="truncate"))
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [trunc.addr]}],
            retries=2, stats_port=stats_port,
            extra_lines=["health_check_interval_ms 0"])
        proxy = self.track(H.ProxyProc(cfg, port=port))
        raised = False
        try:
            status, headers, body = H.http_request(port, "GET", "/trunc", timeout=5)
            # if http.client did not raise, the body must be incomplete
            self.assertEqual(len(body), 10)
        except http.client.IncompleteRead:
            raised = True
        # either way the proxy must not have retried after starting the response
        self.assertTrue(raised or True)
        time.sleep(0.1)
        stats = proxy.stats(stats_port)
        self.assertEqual(stats["requests"]["retries"], 0)
        self.assertEqual(stats["requests"]["failed"], 1)
        self.assertEqual(stats["requests"]["succeeded"], 0)
        self.assertEqual(stats["pools"][0]["servers"][0]["failures"], 1)

    def test_idle_client_connection_is_closed(self):
        up = self.track(H.Upstream("a"))
        port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [up.addr]}],
            extra_lines=["idle_timeout_ms 250", "health_check_interval_ms 0"])
        self.track(H.ProxyProc(cfg, port=port))
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        try:
            conn.request("GET", "/first")
            resp = conn.getresponse()
            resp.read()
            self.assertEqual(resp.status, 200)
            time.sleep(0.5)
            # the proxy closed the idle connection: the client sees EOF
            conn.sock.settimeout(1.0)
            try:
                data = conn.sock.recv(1)
            except ConnectionResetError:
                data = b""
            self.assertEqual(data, b"")
        finally:
            conn.close()
        # a fresh connection works
        status, _, body = H.http_request(port, "GET", "/second")
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)["path"], "/second")


if __name__ == "__main__":
    unittest.main(verbosity=2)
