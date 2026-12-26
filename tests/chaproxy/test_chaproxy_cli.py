"""CLI, config validation, selftest and lifecycle tests for chaproxy."""
import os
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import helpers as H  # noqa: E402

MINIMAL = """listen 127.0.0.1:18080
upstream app
  server 127.0.0.1:19001
  server 127.0.0.1:19002 weight=2
route / app
"""


def run_cli(args, timeout=15):
    H.ensure_built()
    return subprocess.run([H.BIN] + args, capture_output=True, text=True, timeout=timeout)


class CliTests(unittest.TestCase):
    def test_help(self):
        p = run_cli(["--help"])
        self.assertEqual(p.returncode, 0)
        for text in ("chaproxy", "HTTP + TCP load balancer", "--config", "--check",
                     "--selftest", "--version", "SIGTERM", "/stats.json", "/metrics"):
            self.assertIn(text, p.stdout)

    def test_version(self):
        p = run_cli(["--version"])
        self.assertEqual(p.returncode, 0)
        self.assertIn("chaproxy 0.1.0", p.stdout)
        self.assertIn("Modern C+", p.stdout)

    def test_selftest(self):
        p = run_cli(["--selftest"])
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("selftest: OK", p.stdout)
        self.assertIn("0 failed", p.stdout)
        # embedded unit suite is substantial
        self.assertNotIn("FAIL:", p.stdout)

    def test_no_arguments_prints_usage_error(self):
        p = run_cli([])
        self.assertEqual(p.returncode, 2)
        self.assertIn("--config", p.stderr)

    def test_unknown_option(self):
        p = run_cli(["--bogus"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown option", p.stderr)

    def test_config_flag_without_value(self):
        p = run_cli(["--config"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("requires a file path", p.stderr)

    def test_check_valid_config(self):
        with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
            f.write(MINIMAL)
            path = f.name
        try:
            p = run_cli(["--config", path, "--check"])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("config OK", p.stdout)
            self.assertIn("pools=1", p.stdout)
            self.assertIn("servers=2", p.stdout)
            self.assertIn("routes=1", p.stdout)
            self.assertIn("algorithm=round_robin", p.stdout)
        finally:
            os.unlink(path)

    def test_check_uses_equals_form(self):
        with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
            f.write(MINIMAL)
            path = f.name
        try:
            p = run_cli(["--config=" + path, "--check"])
            self.assertEqual(p.returncode, 0, p.stderr)
        finally:
            os.unlink(path)

    def test_check_default_route_added(self):
        cfg = "listen 127.0.0.1:18080\nupstream app\nserver 127.0.0.1:19001\n"
        with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
            f.write(cfg)
            path = f.name
        try:
            p = run_cli(["--config", path, "--check"])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("routes=1", p.stdout)
        finally:
            os.unlink(path)

    def test_check_tcp_mode(self):
        cfg = ("listen 127.0.0.1:18080\nmode tcp\nupstream echo\n"
               "server 127.0.0.1:19001\n")
        with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
            f.write(cfg)
            path = f.name
        try:
            p = run_cli(["--config", path, "--check"])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("mode=tcp", p.stdout)
            self.assertIn("servers=1", p.stdout)
        finally:
            os.unlink(path)

    def test_missing_config_file(self):
        p = run_cli(["--config", "/nonexistent/chaproxy.conf", "--check"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("cannot open config", p.stderr)

    def test_directory_as_config(self):
        d = tempfile.mkdtemp()
        try:
            p = run_cli(["--config", d, "--check"])
            self.assertEqual(p.returncode, 2)
            self.assertIn("config error", p.stderr)
        finally:
            os.rmdir(d)


class ConfigNegativeTests(unittest.TestCase):
    def assert_rejected(self, text, needle):
        with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
            f.write(text)
            path = f.name
        try:
            p = run_cli(["--config", path, "--check"])
            self.assertEqual(p.returncode, 2, "expected rejection, got: %s" % p.stdout)
            self.assertIn(needle, p.stderr)
        finally:
            os.unlink(path)

    def test_unknown_directive(self):
        self.assert_rejected("listen 127.0.0.1:18080\nfrobnicate 1\n", "unknown directive")

    def test_line_number_in_error(self):
        self.assert_rejected("listen 127.0.0.1:18080\n\nfrobnicate 1\n", "line 3")

    def test_route_unknown_upstream(self):
        self.assert_rejected(
            "upstream app\nserver 127.0.0.1:19001\nroute / nope\n", "unknown upstream")

    def test_no_upstreams(self):
        self.assert_rejected("listen 127.0.0.1:18080\n", "no upstream")

    def test_upstream_without_servers(self):
        self.assert_rejected("upstream app\nroute / app\n", "has no servers")

    def test_invalid_server_address(self):
        self.assert_rejected("upstream app\nserver garbage\n", "invalid server address")

    def test_invalid_weight(self):
        self.assert_rejected(
            "upstream app\nserver 127.0.0.1:19001 weight=0\n", "invalid server option")

    def test_duplicate_upstream(self):
        self.assert_rejected(
            "upstream app\nserver 127.0.0.1:19001\nupstream app\n"
            "server 127.0.0.1:19002\n", "duplicate upstream")

    def test_unknown_mode(self):
        self.assert_rejected("mode udp\n", "unknown mode")

    def test_unknown_algorithm(self):
        self.assert_rejected("algorithm fastest\n", "unknown algorithm")

    def test_retries_out_of_range(self):
        self.assert_rejected("retries 99\n", "retries expects")

    def test_timeout_out_of_range(self):
        self.assert_rejected("connect_timeout_ms 0\n", "connect_timeout_ms expects")

    def test_max_connections_out_of_range(self):
        self.assert_rejected("max_connections 99999\n", "max_connections expects")

    def test_duplicate_listen(self):
        self.assert_rejected(
            "listen 127.0.0.1:18080\nlisten 127.0.0.1:18081\n", "duplicate listen")

    def test_route_in_tcp_mode(self):
        self.assert_rejected(
            "upstream app\nserver 127.0.0.1:19001\nroute / app\nmode tcp\n",
            "only valid in http mode")

    def test_server_before_upstream(self):
        self.assert_rejected("server 127.0.0.1:19001\n", "must follow an upstream")

    def test_stats_same_port_as_listen(self):
        self.assert_rejected(
            "listen 127.0.0.1:18080\nstats_listen 127.0.0.1:18080\nupstream a\n"
            "server 127.0.0.1:19001\n", "different port")

    def test_unterminated_quote(self):
        self.assert_rejected('stats_token "abc\n', "unterminated quote")

    def test_invalid_health_path(self):
        self.assert_rejected("health_check_path healthz\n", "health_check_path")

    def test_invalid_expected_status(self):
        self.assert_rejected("health_check_expected_status 700\n", "expects 0")

    def test_bad_listen_port(self):
        self.assert_rejected("listen 127.0.0.1:99999\n", "invalid listen address")

    def test_unresolvable_server(self):
        self.assert_rejected(
            "upstream app\nserver nonexistent.invalid:80\n", "cannot resolve")


class LifecycleTests(unittest.TestCase):
    def test_bind_in_use_exits_nonzero(self):
        import socket
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind(("127.0.0.1", 0))
        s.listen(1)
        port = s.getsockname()[1]
        try:
            with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
                f.write("listen 127.0.0.1:%d\nupstream app\nserver 127.0.0.1:19001\n" % port)
                path = f.name
            try:
                p = run_cli(["--config", path], timeout=10)
                self.assertEqual(p.returncode, 1)
                self.assertIn("cannot bind", p.stderr)
            finally:
                os.unlink(path)
        finally:
            s.close()

    def test_stats_bind_in_use_exits_nonzero(self):
        import socket
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind(("127.0.0.1", 0))
        s.listen(1)
        sp = s.getsockname()[1]
        lp = H.free_port()
        try:
            cfg = H.make_config(lp, [{"name": "app", "servers": ["127.0.0.1:19001"]}],
                                stats_port=sp)
            with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
                f.write(cfg)
                path = f.name
            try:
                p = run_cli(["--config", path], timeout=10)
                self.assertEqual(p.returncode, 1)
                self.assertIn("cannot bind", p.stderr)
            finally:
                os.unlink(path)
        finally:
            s.close()

    def test_sigterm_graceful_shutdown(self):
        lp = H.free_port()
        cfg = H.make_config(lp, [{"name": "app", "servers": ["127.0.0.1:19001"]}])
        proxy = H.ProxyProc(cfg, port=lp)
        try:
            proxy.proc.terminate()
            rc = proxy.proc.wait(timeout=5)
            self.assertEqual(rc, 0)
            log = proxy.stderr()
            self.assertIn("listening on", log)
            self.assertIn("chaproxy stopped", log)
        finally:
            proxy.stop()

    def test_sigint_graceful_shutdown(self):
        import signal
        lp = H.free_port()
        cfg = H.make_config(lp, [{"name": "app", "servers": ["127.0.0.1:19001"]}])
        proxy = H.ProxyProc(cfg, port=lp)
        try:
            proxy.proc.send_signal(signal.SIGINT)
            rc = proxy.proc.wait(timeout=5)
            self.assertEqual(rc, 0)
        finally:
            proxy.stop()

    def test_quiet_mode_suppresses_info_logs(self):
        lp = H.free_port()
        cfg = H.make_config(lp, [{"name": "app", "servers": ["127.0.0.1:19001"]}])
        proxy = H.ProxyProc(cfg, args=["--quiet"], port=lp)
        try:
            time.sleep(0.2)
            self.assertNotIn("listening on", proxy.stderr())
        finally:
            proxy.stop()


if __name__ == "__main__":
    unittest.main(verbosity=2)
