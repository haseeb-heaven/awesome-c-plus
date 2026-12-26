"""Active health-check tests for chaproxy."""
import json
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import helpers as H  # noqa: E402


def traffic_requests(upstream, health_path="/health"):
    """Requests the proxy sent as real traffic (health probes hit /health and
    are logged too, so they are excluded)."""
    return [r for r in upstream.requests if r["path"].split("?")[0] != health_path]


def wait_for(predicate, timeout=5.0, interval=0.05):
    deadline = time.time() + timeout
    while time.time() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    return predicate()


class HealthCheckTests(unittest.TestCase):
    def setUp(self):
        self._cleanup = []

    def tearDown(self):
        for fn in reversed(self._cleanup):
            fn()

    def track(self, obj):
        self._cleanup.append(obj.stop if hasattr(obj, "stop") else obj.close)
        return obj

    def server_state(self, stats_port, addr):
        stats = json.loads(H.http_request(stats_port, "GET", "/stats.json")[2])
        for pool in stats["pools"]:
            for server in pool["servers"]:
                if server["address"] == addr:
                    return server
        raise AssertionError("server %s not found" % addr)

    def test_unhealthy_server_is_ejected_and_recovers(self):
        a = self.track(H.Upstream("a", health_status=200))
        b = self.track(H.Upstream("b", health_status=500))
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [a.addr, b.addr]}],
            retries=0, stats_port=stats_port,
            extra_lines=[
                "health_check_interval_ms 100",
                "health_check_timeout_ms 500",
                "health_check_path /health",
                "healthy_threshold 2",
                "unhealthy_threshold 2",
            ])
        proxy = self.track(H.ProxyProc(cfg, port=port))

        def b_unhealthy():
            return self.server_state(stats_port, b.addr)["state"] == "unhealthy"

        self.assertTrue(wait_for(b_unhealthy, 5.0), "b never became unhealthy")
        state = self.server_state(stats_port, b.addr)
        self.assertFalse(state["healthy"])
        self.assertGreaterEqual(state["health_failures"], 2)
        self.assertGreaterEqual(state["health_checks"], 2)

        # all traffic now goes to the healthy server
        a.reset()
        b.reset()
        for _ in range(6):
            status, headers, body = H.http_request(port, "GET", "/healthy-only")
            self.assertEqual(status, 200)
            self.assertEqual(json.loads(body)["server"], "a")
            self.assertEqual(headers["x-chaproxy-upstream"], a.addr)
        self.assertEqual(len(traffic_requests(b)), 0)

        # metrics expose the ejected state
        _, _, metrics = H.http_request(stats_port, "GET", "/metrics")
        self.assertIn(
            ('chaproxy_server_healthy{pool="app",server="%s"} 0' % b.addr).encode(), metrics)

        # the upstream recovers; after two passing checks it is used again
        b.health_status = 200

        def b_healthy():
            return self.server_state(stats_port, b.addr)["state"] == "healthy"

        self.assertTrue(wait_for(b_healthy, 5.0), "b never recovered")
        a.reset()
        b.reset()
        for _ in range(6):
            status, _, _ = H.http_request(port, "GET", "/recovered")
            self.assertEqual(status, 200)
        self.assertGreater(len(traffic_requests(b)), 0)
        state = self.server_state(stats_port, b.addr)
        self.assertGreaterEqual(state["state_changes"], 2)
        self.assertIn("is now unhealthy", proxy.stderr())
        self.assertIn("is now healthy", proxy.stderr())

    def test_health_check_path_and_expected_status(self):
        # /healthz answers 200; the default /health would answer 200 too, so
        # this upstream only returns 200 on the path we configured.
        a = H.Upstream("a", health_status=200, health_path="/healthz")
        a.health_path = "/healthz"
        self.track(a)
        b = H.Upstream("b", health_status=204)
        self.track(b)
        c = H.Upstream("c", health_status=204)
        self.track(c)
        port = H.free_port()
        stats_port = H.free_port()
        # health_check_path /healthz: a passes, b and c fail (their health_path
        # is /health, so /healthz echoes 200 with JSON body -> unexpected path
        # still returns 200; instead use expected_status to separate them).
        cfg = H.make_config(
            port,
            [{"name": "app", "servers": [b.addr, c.addr]}],
            stats_port=stats_port, retries=0,
            extra_lines=[
                "health_check_interval_ms 100",
                "health_check_path /health",
                "health_check_expected_status 204",
                "healthy_threshold 1",
                "unhealthy_threshold 1",
            ])
        self.track(H.ProxyProc(cfg, port=port))
        def checked(addr):
            return self.server_state(stats_port, addr)["health_checks"] >= 1
        self.assertTrue(wait_for(lambda: checked(b.addr), 4.0))
        state = self.server_state(stats_port, b.addr)
        self.assertTrue(state["healthy"])
        self.assertEqual(state["health_failures"], 0)

        # now expect 200: the 204 upstreams fail
        port2 = H.free_port()
        stats2 = H.free_port()
        cfg2 = H.make_config(
            port2, [{"name": "app", "servers": [a.addr]}],
            stats_port=stats2, retries=0,
            extra_lines=[
                "health_check_interval_ms 100",
                "health_check_path /healthz",
                "health_check_expected_status 200",
                "healthy_threshold 1",
                "unhealthy_threshold 1",
            ])
        self.track(H.ProxyProc(cfg2, port=port2))
        self.assertTrue(wait_for(
            lambda: self.server_state(stats2, a.addr)["health_checks"] >= 2, 4.0))
        a_paths = {r["path"] for r in a.requests}
        self.assertIn("/healthz", a_paths)
        self.assertTrue(self.server_state(stats2, a.addr)["healthy"])

    def test_any_2xx_expected_status(self):
        up = H.Upstream("up", health_status=204)
        self.track(up)
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [up.addr]}],
            stats_port=stats_port, retries=0,
            extra_lines=[
                "health_check_interval_ms 100",
                "health_check_expected_status 0",
                "healthy_threshold 1", "unhealthy_threshold 1",
            ])
        self.track(H.ProxyProc(cfg, port=port))
        self.assertTrue(wait_for(
            lambda: self.server_state(stats_port, up.addr)["health_checks"] >= 2, 4.0))
        self.assertTrue(self.server_state(stats_port, up.addr)["healthy"])

    def test_interval_zero_disables_active_checks(self):
        up = H.Upstream("up", health_status=500)
        self.track(up)
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [up.addr]}],
            stats_port=stats_port, retries=0,
            extra_lines=["health_check_interval_ms 0", "unhealthy_threshold 1"])
        self.track(H.ProxyProc(cfg, port=port))
        time.sleep(0.4)
        state = self.server_state(stats_port, up.addr)
        self.assertTrue(state["healthy"])
        self.assertEqual(state["health_checks"], 0)

    def test_fail_open_serves_traffic_when_all_unhealthy(self):
        a = H.Upstream("a", health_status=500)
        b = H.Upstream("b", health_status=500)
        self.track(a)
        self.track(b)
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [a.addr, b.addr]}],
            stats_port=stats_port, retries=0,
            extra_lines=[
                "health_check_interval_ms 100",
                "unhealthy_threshold 1",
                "fail_open true",
            ])
        self.track(H.ProxyProc(cfg, port=port))
        self.assertTrue(wait_for(
            lambda: self.server_state(stats_port, a.addr)["state"] == "unhealthy" and
            self.server_state(stats_port, b.addr)["state"] == "unhealthy", 4.0))
        status, _, body = H.http_request(port, "GET", "/still-served")
        self.assertEqual(status, 200)
        self.assertIn(json.loads(body)["server"], ("a", "b"))

    def test_fail_closed_returns_503_when_all_unhealthy(self):
        a = H.Upstream("a", health_status=500)
        b = H.Upstream("b", health_status=500)
        self.track(a)
        self.track(b)
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "app", "servers": [a.addr, b.addr]}],
            stats_port=stats_port, retries=0,
            extra_lines=[
                "health_check_interval_ms 100",
                "unhealthy_threshold 1",
                "fail_open false",
            ])
        self.track(H.ProxyProc(cfg, port=port))
        self.assertTrue(wait_for(
            lambda: self.server_state(stats_port, a.addr)["state"] == "unhealthy" and
            self.server_state(stats_port, b.addr)["state"] == "unhealthy", 4.0))
        a.reset()
        b.reset()
        status, _, body = H.http_request(port, "GET", "/nope")
        self.assertEqual(status, 503)
        self.assertIn(b"Service Unavailable", body)
        self.assertIn(b"no healthy upstream servers", body)
        self.assertEqual(len(traffic_requests(a)), 0)
        self.assertEqual(len(traffic_requests(b)), 0)
        stats = json.loads(H.http_request(stats_port, "GET", "/stats.json")[2])
        self.assertEqual(stats["requests"]["failed"], 1)
        self.assertEqual(stats["requests"]["upstream_errors"], 1)

    def test_tcp_health_check(self):
        live = self.track(H.TcpServer("live", mode="echo"))
        dead = H.dead_port()
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "echo", "servers": [live.addr, "127.0.0.1:%d" % dead]}],
            mode="tcp", stats_port=stats_port, retries=0,
            routes=[],
            extra_lines=[
                "health_check_interval_ms 100",
                "health_check_timeout_ms 300",
                "health_check_protocol tcp",
                "unhealthy_threshold 1",
                "healthy_threshold 1",
            ])
        self.track(H.ProxyProc(cfg, port=port))

        def dead_unhealthy():
            return self.server_state(stats_port, "127.0.0.1:%d" % dead)["state"] == "unhealthy"
        self.assertTrue(wait_for(dead_unhealthy, 4.0), "dead tcp server stayed healthy")
        self.assertTrue(wait_for(
            lambda: self.server_state(stats_port, live.addr)["health_checks"] >= 2, 4.0))
        state = self.server_state(stats_port, live.addr)
        self.assertTrue(state["healthy"])

        # tcp connections now only land on the live echo server
        for _ in range(4):
            import socket
            s = socket.create_connection(("127.0.0.1", port), timeout=3)
            try:
                s.sendall(b"ping")
                self.assertEqual(s.recv(64), b"live:ping")
            finally:
                s.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
