"""HTTP proxying, balancing, routing, stats and negative tests for chaproxy."""
import http.client
import json
import os
import socket
import sys
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import helpers as H  # noqa: E402


class HttpRoundRobinTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.a = H.Upstream("a")
        cls.b = H.Upstream("b")
        cls.port = H.free_port()
        cls.stats_port = H.free_port()
        cfg = H.make_config(
            cls.port,
            [{"name": "app", "servers": [cls.a.addr, cls.b.addr]}],
            stats_port=cls.stats_port,
            extra_lines=["health_check_interval_ms 0"],
        )
        cls.proxy = H.ProxyProc(cfg, port=cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.proxy.stop()
        cls.a.close()
        cls.b.close()

    def setUp(self):
        self.a.reset()
        self.b.reset()

    def test_round_robin_alternates(self):
        servers = []
        for _ in range(6):
            status, headers, body = H.http_request(self.port, "GET", "/rr")
            self.assertEqual(status, 200)
            data = json.loads(body)
            servers.append(data["server"])
            self.assertEqual(headers["x-chaproxy-attempts"], "1")
            self.assertTrue(headers["x-chaproxy-upstream"].startswith("127.0.0.1:"))
        self.assertEqual(servers, ["a", "b", "a", "b", "a", "b"])
        self.assertEqual(len(self.a.requests), 3)
        self.assertEqual(len(self.b.requests), 3)

    def test_query_string_preserved(self):
        status, _, body = H.http_request(self.port, "GET", "/items?page=2&sort=name")
        self.assertEqual(status, 200)
        data = json.loads(body)
        self.assertEqual(data["path"], "/items")
        self.assertEqual(data["query"], "page=2&sort=name")

    def test_post_body_and_forwarding_headers(self):
        payload = "hello=world&x=1"
        status, headers, body = H.http_request(
            self.port, "POST", "/submit?mode=full", body=payload,
            headers={"Content-Type": "application/x-www-form-urlencoded",
                     "X-Trace": "abc123"})
        self.assertEqual(status, 200)
        data = json.loads(body)
        self.assertEqual(data["method"], "POST")
        self.assertEqual(data["path"], "/submit")
        self.assertEqual(data["query"], "mode=full")
        self.assertEqual(data["body"], payload)
        hdrs = data["headers"]
        self.assertEqual(hdrs["content-length"], str(len(payload)))
        self.assertEqual(hdrs["content-type"], "application/x-www-form-urlencoded")
        self.assertEqual(hdrs["x-trace"], "abc123")
        self.assertEqual(hdrs["host"], "127.0.0.1:%d" % self.port)
        self.assertEqual(hdrs["x-forwarded-for"], "127.0.0.1")
        self.assertEqual(hdrs["x-forwarded-host"], "127.0.0.1:%d" % self.port)
        self.assertIn("chaproxy", hdrs.get("via", ""))
        self.assertEqual(hdrs.get("connection"), "keep-alive")

    def test_empty_post_gets_content_length_zero(self):
        status, _, body = H.http_request(self.port, "POST", "/empty", body=b"")
        self.assertEqual(status, 200)
        data = json.loads(body)
        self.assertEqual(data["headers"]["content-length"], "0")
        self.assertEqual(data["length"], 0)

    def test_head_request_has_no_body(self):
        status, headers, body = H.http_request(self.port, "HEAD", "/resource")
        self.assertEqual(status, 200)
        self.assertEqual(body, b"")
        self.assertIn("content-length", headers)
        self.assertGreater(int(headers["content-length"]), 0)

    def test_keepalive_reuses_connection(self):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            for i in range(3):
                conn.request("GET", "/ka/%d" % i)
                resp = conn.getresponse()
                data = resp.read()
                self.assertEqual(resp.status, 200)
                self.assertEqual(resp.getheader("Connection"), "keep-alive")
                self.assertEqual(json.loads(data)["path"], "/ka/%d" % i)
            # request Connection: close and the proxy closes after replying
            conn.request("GET", "/ka/final", headers={"Connection": "close"})
            resp = conn.getresponse()
            self.assertEqual(resp.status, 200)
            self.assertEqual(resp.getheader("Connection"), "close")
            resp.read()
        finally:
            conn.close()

    def test_http10_request_closes(self):
        raw = H.raw_exchange(self.port, b"GET /ten HTTP/1.0\r\nHost: legacy\r\n\r\n")
        status_line, headers, body = H.parse_raw_response(raw)
        self.assertTrue(status_line.startswith("HTTP/1.1 200"))
        self.assertEqual(headers.get("connection"), "close")
        data = json.loads(body)
        self.assertEqual(data["path"], "/ten")
        self.assertEqual(data["headers"]["host"], "legacy")

    def test_absolute_form_target(self):
        raw = H.raw_exchange(
            self.port,
            b"GET http://example.com/abs/path?q=1 HTTP/1.1\r\nHost: example.com\r\n"
            b"Connection: close\r\n\r\n")
        status_line, headers, body = H.parse_raw_response(raw)
        self.assertTrue(status_line.startswith("HTTP/1.1 200"))
        data = json.loads(body)
        self.assertEqual(data["path"], "/abs/path")
        self.assertEqual(data["query"], "q=1")
        self.assertEqual(data["headers"]["host"], "example.com")

    def test_chunked_request_body_is_decoded(self):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        try:
            s.sendall(b"POST /chunked-in HTTP/1.1\r\nHost: t\r\n"
                      b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
            s.sendall(b"5;ext=1\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: 1\r\n\r\n")
            chunks = []
            while True:
                data = s.recv(65536)
                if not data:
                    break
                chunks.append(data)
        finally:
            s.close()
        _, headers, body = H.parse_raw_response(b"".join(chunks))
        data = json.loads(body)
        self.assertEqual(data["body"], "hello world")
        self.assertEqual(data["headers"]["content-length"], "11")
        self.assertNotIn("transfer-encoding", data["headers"])

    def test_expect_100_continue(self):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        try:
            s.settimeout(5)
            s.sendall(b"POST /expect HTTP/1.1\r\nHost: t\r\nContent-Length: 5\r\n"
                      b"Expect: 100-continue\r\nConnection: close\r\n\r\n")
            first = s.recv(1024)
            self.assertTrue(first.startswith(b"HTTP/1.1 100 Continue\r\n\r\n"), first[:60])
            s.sendall(b"hello")
            rest = first[len(b"HTTP/1.1 100 Continue\r\n\r\n"):]
            while True:
                data = s.recv(65536)
                if not data:
                    break
                rest += data
        finally:
            s.close()
        _, _, body = H.parse_raw_response(rest)
        data = json.loads(body)
        self.assertEqual(data["body"], "hello")

    def test_chunked_response_is_streamed_and_keepalive_survives(self):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            conn.request("GET", "/chunked")
            resp = conn.getresponse()
            body = resp.read()
            self.assertEqual(resp.status, 200)
            self.assertEqual(body, b"first-second-third")
            self.assertEqual(resp.getheader("Transfer-Encoding"), "chunked")
            self.assertEqual(resp.getheader("Connection"), "keep-alive")
            conn.request("GET", "/after-chunked")
            resp2 = conn.getresponse()
            data = json.loads(resp2.read())
            self.assertEqual(data["path"], "/after-chunked")
        finally:
            conn.close()

    def test_response_without_length_closes_client(self):
        raw = H.raw_exchange(self.port, b"GET /nolength HTTP/1.1\r\nHost: t\r\n\r\n")
        status_line, headers, body = H.parse_raw_response(raw)
        self.assertTrue(status_line.startswith("HTTP/1.1 200"))
        self.assertEqual(headers.get("connection"), "close")
        self.assertEqual(body, b"no-length-body")

    def test_status_codes_pass_through_without_retry(self):
        status, headers, body = H.http_request(self.port, "GET", "/status/404")
        self.assertEqual(status, 404)
        self.assertEqual(body, b"status 404")
        self.assertEqual(headers["x-chaproxy-attempts"], "1")
        status, headers, body = H.http_request(self.port, "GET", "/status/503")
        self.assertEqual(status, 503)
        self.assertEqual(headers["x-chaproxy-attempts"], "1")
        self.assertEqual(len(self.a.requests) + len(self.b.requests), 2)

    def test_large_response_integrity(self):
        size = 1024 * 1024
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=15)
        try:
            conn.request("GET", "/large?n=%d" % size)
            resp = conn.getresponse()
            body = resp.read()
            self.assertEqual(resp.status, 200)
            self.assertEqual(len(body), size)
            pattern = b"0123456789abcdef"
            self.assertEqual(body, (pattern * (size // len(pattern) + 1))[:size])
            # the connection stays usable after a streamed body
            conn.request("GET", "/still-alive")
            resp2 = conn.getresponse()
            self.assertEqual(json.loads(resp2.read())["path"], "/still-alive")
        finally:
            conn.close()

    def test_large_request_body_integrity(self):
        size = 512 * 1024
        payload = (b"0123456789abcdef" * (size // 16))
        status, _, body = H.http_request(self.port, "POST", "/upload", body=payload,
                                         timeout=15)
        self.assertEqual(status, 200)
        data = json.loads(body)
        self.assertEqual(data["length"], size)
        self.assertEqual(data["body"].encode("latin-1"), payload)

    def test_pipelined_requests_get_in_order(self):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        try:
            s.settimeout(5)
            s.sendall(b"GET /first HTTP/1.1\r\nHost: t\r\n\r\n"
                      b"GET /second HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
            chunks = []
            while True:
                data = s.recv(65536)
                if not data:
                    break
                chunks.append(data)
        finally:
            s.close()
        raw = b"".join(chunks)
        first_end = raw.find(b"HTTP/1.1 200", 10)
        self.assertGreater(first_end, 0)
        first_body = raw[:first_end]
        second_body = raw[first_end:]
        self.assertIn(b'"/first"', first_body)
        self.assertIn(b'"/second"', second_body)


class UpstreamKeepAliveTests(unittest.TestCase):
    def setUp(self):
        self.up = H.Upstream("a")
        self.port = H.free_port()
        self.stats_port = H.free_port()

    def tearDown(self):
        self.up.close()

    def start(self, extra=None):
        lines = ["health_check_interval_ms 0"] + list(extra or [])
        cfg = H.make_config(self.port, [{"name": "app", "servers": [self.up.addr]}],
                            stats_port=self.stats_port, extra_lines=lines)
        proxy = H.ProxyProc(cfg, port=self.port)
        self.addCleanup(proxy.stop)
        return proxy

    def test_upstream_connection_is_reused_across_requests(self):
        self.start()
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            for i in range(8):
                conn.request("GET", "/reuse/%d" % i)
                resp = conn.getresponse()
                resp.read()
                self.assertEqual(resp.status, 200)
        finally:
            conn.close()
        self.assertEqual(len(self.up.requests), 8)
        self.assertEqual(self.up.connections, 1)

    def test_keepalive_shared_across_separate_clients(self):
        self.start()
        for i in range(4):
            status, _, body = H.http_request(self.port, "GET", "/separate/%d" % i)
            self.assertEqual(status, 200)
        self.assertEqual(len(self.up.requests), 4)
        self.assertEqual(self.up.connections, 1)

    def test_upstream_keepalive_disabled_opens_one_connection_per_request(self):
        self.start(["upstream_keepalive false"])
        for i in range(4):
            status, _, _ = H.http_request(self.port, "GET", "/fresh/%d" % i)
            self.assertEqual(status, 200)
        self.assertEqual(len(self.up.requests), 4)
        self.assertEqual(self.up.connections, 4)

    def test_connection_close_from_upstream_is_not_reused(self):
        self.start()
        for i in range(4):
            status, headers, body = H.http_request(self.port, "GET", "/closeme")
            self.assertEqual(status, 200)
            self.assertEqual(body, b"closing")
        self.assertEqual(self.up.connections, 4)

    def test_chunked_response_keeps_connection_reusable(self):
        self.start()
        status, _, body = H.http_request(self.port, "GET", "/chunked")
        self.assertEqual(status, 200)
        self.assertEqual(body, b"first-second-third")
        status, _, body = H.http_request(self.port, "GET", "/after")
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)["path"], "/after")
        self.assertEqual(self.up.connections, 1)


class WeightedRoundRobinTests(unittest.TestCase):
    def test_weights_are_respected(self):
        a = H.Upstream("a")
        b = H.Upstream("b")
        port = H.free_port()
        cfg = H.make_config(
            port,
            [{"name": "app", "servers": [(a.addr, 1), (b.addr, 2)]}],
            extra_lines=["health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            counts = {"a": 0, "b": 0}
            for _ in range(6):
                status, _, body = H.http_request(port, "GET", "/w")
                self.assertEqual(status, 200)
                counts[json.loads(body)["server"]] += 1
            self.assertEqual(counts, {"a": 2, "b": 4})
        finally:
            proxy.stop()
            a.close()
            b.close()


class LeastConnectionsTests(unittest.TestCase):
    def test_least_connections_avoids_busy_server(self):
        a = H.Upstream("a")
        b = H.Upstream("b")
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port,
            [{"name": "app", "servers": [a.addr, b.addr]}],
            algorithm="least_connections", stats_port=stats_port,
            extra_lines=["health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            results = []

            def slow_call():
                status, _, body = H.http_request(port, "GET", "/slow?ms=500")
                results.append((status, json.loads(body)["server"]))

            t = threading.Thread(target=slow_call)
            t.start()
            time.sleep(0.15)
            fast = []
            for _ in range(3):
                status, _, body = H.http_request(port, "GET", "/fast")
                self.assertEqual(status, 200)
                fast.append(json.loads(body)["server"])
            t.join(timeout=5)
            self.assertEqual(results, [(200, "a")])
            self.assertEqual(fast, ["b", "b", "b"])
            stats = proxy.stats(stats_port)
            self.assertEqual(stats["pools"][0]["algorithm"], "least_connections")
        finally:
            proxy.stop()
            a.close()
            b.close()


class RoutingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.web = H.Upstream("web")
        cls.api = H.Upstream("api")
        cls.v2 = H.Upstream("v2")
        cls.port = H.free_port()
        cfg = H.make_config(
            cls.port,
            [{"name": "web", "servers": [cls.web.addr]},
             {"name": "api", "servers": [cls.api.addr]},
             {"name": "v2", "servers": [cls.v2.addr]}],
            routes=[("/", "web"), ("/api/", "api"), ("/api/v2/", "v2")],
            extra_lines=["health_check_interval_ms 0"])
        cls.proxy = H.ProxyProc(cfg, port=cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.proxy.stop()
        cls.web.close()
        cls.api.close()
        cls.v2.close()

    def test_longest_prefix_wins(self):
        cases = [
            ("/", "web"),
            ("/index.html", "web"),
            ("/apix", "web"),
            ("/api/users", "api"),
            ("/api/", "api"),
            ("/api/v2/items", "v2"),
        ]
        for path, expected in cases:
            status, _, body = H.http_request(self.port, "GET", path)
            self.assertEqual(status, 200, path)
            self.assertEqual(json.loads(body)["server"], expected, path)
        self.assertEqual(len(self.v2.requests), 1)
        self.assertEqual(len(self.api.requests), 2)
        self.assertEqual(len(self.web.requests), 3)


class StatsEndpointTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.a = H.Upstream("a")
        cls.b = H.Upstream("b")
        cls.port = H.free_port()
        cls.stats_port = H.free_port()
        cfg = H.make_config(
            cls.port,
            [{"name": "app", "servers": [cls.a.addr, cls.b.addr]}],
            stats_port=cls.stats_port,
            extra_lines=["health_check_interval_ms 0"])
        cls.proxy = H.ProxyProc(cfg, port=cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.proxy.stop()
        cls.a.close()
        cls.b.close()

    def test_health_endpoint(self):
        status, headers, body = H.http_request(self.stats_port, "GET", "/health")
        self.assertEqual(status, 200)
        self.assertEqual(body.strip(), b"ok")
        status, _, body = H.http_request(self.stats_port, "GET", "/healthz")
        self.assertEqual(status, 200)

    def test_admin_index(self):
        status, _, body = H.http_request(self.stats_port, "GET", "/")
        self.assertEqual(status, 200)
        self.assertIn(b"/stats.json", body)
        self.assertIn(b"/metrics", body)

    def test_unknown_admin_path_404(self):
        status, _, _ = H.http_request(self.stats_port, "GET", "/nope")
        self.assertEqual(status, 404)

    def test_admin_post_405(self):
        status, _, body = H.http_request(self.stats_port, "POST", "/stats.json", body=b"x",
                                         headers={"Content-Length": "1"})
        self.assertEqual(status, 405)

    def test_admin_malformed_request_400(self):
        raw = H.raw_exchange(self.stats_port, b"BLAH\r\n\r\n")
        status_line, _, _ = H.parse_raw_response(raw)
        self.assertTrue(status_line.startswith("HTTP/1.1 400"), status_line)

    def test_stats_json_counts_requests(self):
        before_stats = self.proxy.stats(self.stats_port)
        before = before_stats["requests"]["total"]
        server_before = sum(s["requests"] for s in before_stats["pools"][0]["servers"])
        for _ in range(3):
            H.http_request(self.port, "GET", "/count")
        H.http_request(self.port, "GET", "/status/404")
        H.http_request(self.port, "GET", "/status/500")
        stats = self.proxy.stats(self.stats_port)
        self.assertEqual(stats["version"], "0.1.0")
        self.assertEqual(stats["mode"], "http")
        self.assertEqual(stats["algorithm"], "round_robin")
        self.assertEqual(stats["requests"]["total"], before + 5)
        self.assertEqual(stats["requests"]["succeeded"], before + 5)
        self.assertEqual(stats["requests"]["failed"], 0)
        self.assertGreaterEqual(stats["status_classes"]["2xx"], 3)
        self.assertGreaterEqual(stats["status_classes"]["4xx"], 1)
        self.assertGreaterEqual(stats["status_classes"]["5xx"], 1)
        pool = stats["pools"][0]
        self.assertEqual(pool["name"], "app")
        self.assertEqual(len(pool["servers"]), 2)
        total_server_requests = sum(s["requests"] for s in pool["servers"])
        self.assertEqual(total_server_requests, server_before + 5)
        for server in pool["servers"]:
            self.assertTrue(server["healthy"])
            self.assertEqual(server["state"], "healthy")
            self.assertEqual(server["weight"], 1)
            self.assertGreaterEqual(server["avg_latency_ms"], 0.0)

    def test_stats_text_and_metrics(self):
        for _ in range(2):
            H.http_request(self.port, "GET", "/metrics-check")
        status, _, body = H.http_request(self.stats_port, "GET", "/stats")
        self.assertEqual(status, 200)
        text = body.decode()
        self.assertIn("chaproxy 0.1.0", text)
        self.assertIn("pool app", text)
        self.assertIn(self.a.addr, text)
        status, _, body = H.http_request(self.stats_port, "GET", "/metrics")
        self.assertEqual(status, 200)
        metrics = body.decode()
        self.assertIn("chaproxy_build_info{version=\"0.1.0\"", metrics)
        self.assertIn("chaproxy_requests_total ", metrics)
        self.assertIn("chaproxy_server_healthy{pool=\"app\",server=\"%s\"} 1" % self.a.addr,
                      metrics)
        self.assertIn("chaproxy_server_requests_total{pool=\"app\",server=\"%s\"}" % self.a.addr,
                      metrics)
        self.assertIn("chaproxy_server_latency_seconds_sum{", metrics)

    def test_inband_stats_path_is_served_locally(self):
        before = len(self.a.requests) + len(self.b.requests)
        status, headers, body = H.http_request(self.port, "GET", "/__chaproxy/stats")
        self.assertEqual(status, 200)
        self.assertIn("application/json", headers["content-type"])
        data = json.loads(body)
        self.assertEqual(data["mode"], "http")
        self.assertEqual(len(self.a.requests) + len(self.b.requests), before)
        # keep-alive: the next request on the same connection goes to an upstream
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            conn.request("GET", "/__chaproxy/stats")
            conn.getresponse().read()
            conn.request("GET", "/after-inband")
            resp = conn.getresponse()
            self.assertEqual(resp.status, 200)
            self.assertEqual(json.loads(resp.read())["path"], "/after-inband")
        finally:
            conn.close()


class StatsTokenTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.up = H.Upstream("a")
        cls.port = H.free_port()
        cls.stats_port = H.free_port()
        cfg = H.make_config(
            cls.port,
            [{"name": "app", "servers": [cls.up.addr]}],
            stats_port=cls.stats_port,
            extra_lines=["stats_token secret-token", "health_check_interval_ms 0"])
        cls.proxy = H.ProxyProc(cfg, port=cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.proxy.stop()
        cls.up.close()

    def test_admin_requires_token(self):
        status, headers, _ = H.http_request(self.stats_port, "GET", "/stats.json")
        self.assertEqual(status, 401)
        self.assertIn("Bearer", headers.get("www-authenticate", "Bearer"))
        status, _, _ = H.http_request(self.stats_port, "GET", "/stats.json",
                                      headers={"Authorization": "Bearer wrong"})
        self.assertEqual(status, 401)
        status, _, _ = H.http_request(self.stats_port, "GET", "/stats.json",
                                      headers={"Authorization": "Bearer secret-token"})
        self.assertEqual(status, 200)
        status, _, _ = H.http_request(self.stats_port, "GET", "/stats.json?token=secret-token")
        self.assertEqual(status, 200)
        status, _, _ = H.http_request(self.stats_port, "GET", "/metrics",
                                      headers={"Authorization": "Bearer secret-token"})
        self.assertEqual(status, 200)
        # health stays open for liveness probes
        status, _, _ = H.http_request(self.stats_port, "GET", "/health")
        self.assertEqual(status, 200)

    def test_inband_stats_requires_token(self):
        status, _, _ = H.http_request(self.port, "GET", "/__chaproxy/stats")
        self.assertEqual(status, 401)
        status, _, _ = H.http_request(self.port, "GET", "/__chaproxy/stats?token=secret-token")
        self.assertEqual(status, 200)


class NegativeHttpTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.up = H.Upstream("a")
        cls.port = H.free_port()
        cls.stats_port = H.free_port()
        cfg = H.make_config(
            cls.port,
            [{"name": "app", "servers": [cls.up.addr]}],
            stats_port=cls.stats_port,
            routes=[("/api/", "app")],
            extra_lines=["max_body_bytes 1024", "health_check_interval_ms 0"])
        cls.proxy = H.ProxyProc(cfg, port=cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.proxy.stop()
        cls.up.close()

    def setUp(self):
        self.up.reset()

    def expect_status(self, payload, code, close=True):
        raw = H.raw_exchange(self.port, payload)
        status_line, headers, body = H.parse_raw_response(raw)
        self.assertTrue(status_line.startswith("HTTP/1.1 %d " % code),
                        "expected %d got %r body=%r" % (code, status_line, body[:120]))
        if close:
            self.assertEqual(headers.get("connection"), "close")
        return headers, body

    def test_malformed_request_line(self):
        self.expect_status(b"GARBAGE\r\n\r\n", 400)
        self.assertEqual(len(self.up.requests), 0)

    def test_missing_host_http11(self):
        self.expect_status(b"GET / HTTP/1.1\r\nUser-Agent: x\r\n\r\n", 400)

    def test_bad_content_length(self):
        self.expect_status(
            b"POST / HTTP/1.1\r\nHost: t\r\nContent-Length: abc\r\n\r\n", 400)

    def test_negative_content_length(self):
        self.expect_status(
            b"POST / HTTP/1.1\r\nHost: t\r\nContent-Length: -5\r\n\r\n", 400)

    def test_content_length_and_transfer_encoding(self):
        self.expect_status(
            b"POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 3\r\n"
            b"Transfer-Encoding: chunked\r\n\r\n", 400)

    def test_unsupported_transfer_encoding(self):
        self.expect_status(
            b"POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: gzip\r\n\r\n", 501)

    def test_duplicate_content_length(self):
        self.expect_status(
            b"POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 1\r\n"
            b"Content-Length: 2\r\n\r\n", 400)

    def test_duplicate_host(self):
        self.expect_status(
            b"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400)

    def test_header_without_colon(self):
        self.expect_status(b"GET / HTTP/1.1\r\nHost: t\r\nBrokenHeader\r\n\r\n", 400)

    def test_obsolete_line_folding(self):
        self.expect_status(
            b"GET / HTTP/1.1\r\nHost: t\r\nX-A: 1\r\n folded\r\n\r\n", 400)

    def test_unsupported_http_version(self):
        self.expect_status(b"GET / HTTP/2.0\r\nHost: t\r\n\r\n", 505)

    def test_oversized_header_block(self):
        big = b"GET / HTTP/1.1\r\nHost: t\r\nX-Big: " + b"a" * 40000 + b"\r\n\r\n"
        self.expect_status(big, 431)

    def test_body_over_limit_rejected(self):
        self.expect_status(
            b"POST /api/x HTTP/1.1\r\nHost: t\r\nContent-Length: 2048\r\n\r\n" + b"x" * 2048,
            413)

    def test_chunked_body_over_limit_rejected(self):
        payload = (b"POST /api/x HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n"
                   + b"800\r\n" + b"y" * 2048 + b"\r\n0\r\n\r\n")
        self.expect_status(payload, 413)

    def test_malformed_chunked_body(self):
        self.expect_status(
            b"POST /api/x HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n"
            b"zz\r\ndata\r\n0\r\n\r\n", 400)

    def test_no_route_returns_404(self):
        self.expect_status(b"GET /unrouted HTTP/1.1\r\nHost: t\r\n\r\n", 404)
        self.assertEqual(len(self.up.requests), 0)

    def test_unsupported_method_is_proxied(self):
        # unusual but well-formed methods are forwarded untouched
        status, _, body = H.http_request(self.port, "DELETE", "/api/thing")
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body)["method"], "DELETE")

    def test_client_errors_are_counted(self):
        H.raw_exchange(self.port, b"GARBAGE\r\n\r\n")
        H.raw_exchange(self.port, b"GET /unrouted HTTP/1.1\r\nHost: t\r\n\r\n")
        stats = self.proxy.stats(self.stats_port)
        self.assertGreaterEqual(stats["requests"]["client_errors"], 2)
        self.assertGreaterEqual(stats["status_classes"]["4xx"], 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
