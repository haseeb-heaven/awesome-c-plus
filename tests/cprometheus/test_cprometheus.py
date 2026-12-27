#!/usr/bin/env python3
"""End-to-end tests for cprometheus — a Prometheus-compatible collector in C+.

Covers the exposition parser, the scrape client, the in-memory TSDB, the
PromQL subset (selectors, matchers, rate/increase/irate/delta, aggregations,
scalar arithmetic), the HTTP API, /metrics, the UI, the config file and the
negative paths (bad input, unreachable targets, HTTP errors, timeouts).

Run: python3 -m unittest tests/cprometheus/test_cprometheus.py -v
"""
import http.server
import json
import os
import shutil
import socket
import socketserver
import subprocess
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "cprometheus")
BIN = os.path.join(PROJ, "bin", "cprometheus")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run_cli(*args, stdin=None, timeout=20):
    return subprocess.run([BIN, *args], input=stdin, capture_output=True,
                          text=True, timeout=timeout)


def free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def http_get(url, timeout=5):
    try:
        with urllib.request.urlopen(url, timeout=timeout) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


def http_post(url, data, timeout=5):
    body = urllib.parse.urlencode(data).encode()
    req = urllib.request.Request(url, data=body, method="POST",
                                 headers={"Content-Type": "application/x-www-form-urlencoded"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


class Exporter:
    """A tiny Prometheus exposition endpoint with configurable behaviour."""

    def __init__(self, body=None, status=200, delay=0.0, dynamic=False):
        self.body = body
        self.status = status
        self.delay = delay
        self.dynamic = dynamic
        self.hits = 0
        self.lock = threading.Lock()
        self.port = free_port()
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                with outer.lock:
                    outer.hits += 1
                    hit = outer.hits
                if outer.delay:
                    time.sleep(outer.delay)
                if outer.path_filter and not self.path.startswith(outer.path_filter):
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                if outer.dynamic:
                    body = outer.render_dynamic(hit)
                else:
                    body = outer.body if isinstance(outer.body, bytes) else (outer.body or "").encode()
                self.send_response(outer.status)
                self.send_header("Content-Type", "text/plain; version=0.0.4; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self.path_filter = None
        class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
            daemon_threads = True
            allow_reuse_address = True

        self.httpd = Server(("127.0.0.1", self.port), Handler)
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    def render_dynamic(self, hit):
        payload = (
            "# HELP http_requests_total Total HTTP requests\n"
            "# TYPE http_requests_total counter\n"
            f'http_requests_total{{job="api",method="GET"}} {hit * 10}\n'
            f'http_requests_total{{job="api",method="POST"}} {hit * 3}\n'
            "# TYPE temp_c gauge\n"
            f'temp_c{{room="lab"}} {20 + hit}\n'
        )
        return payload.encode()

    def url(self, path="/metrics"):
        return f"http://127.0.0.1:{self.port}{path}"

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


class Cprom:
    """A running `cprometheus serve` process."""

    def __init__(self, config=None, targets=None, interval="200ms", retention=200,
                 timeout="1s", extra=None):
        self.port = free_port()
        args = [BIN, "serve", "--listen", f"127.0.0.1:{self.port}",
                "--scrape-interval", interval, "--scrape-timeout", timeout,
                "--retention-points", str(retention)]
        if config:
            args += ["--config", config]
        for t in targets or []:
            args += ["--target", t]
        if extra:
            args += extra
        self.log_path = tempfile.mktemp(prefix="cprom-log-")
        self.log = open(self.log_path, "w")
        self.proc = subprocess.Popen(args, stdout=self.log, stderr=subprocess.STDOUT)
        self.base = f"http://127.0.0.1:{self.port}"
        self.wait_ready()

    def wait_ready(self, timeout=8.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("cprometheus exited early: " + self.logs())
            try:
                code, body = http_get(self.base + "/-/ready", timeout=1)
                if code == 200 and "Ready" in body:
                    return
            except Exception:
                pass
            time.sleep(0.05)
        raise RuntimeError("cprometheus did not become ready: " + self.logs())

    def logs(self):
        self.log.flush()
        try:
            with open(self.log_path) as f:
                return f.read()
        except OSError:
            return ""

    def query(self, expr, t=None):
        url = self.base + "/api/v1/query?" + urllib.parse.urlencode({"query": expr})
        if t is not None:
            url += "&time=" + urllib.parse.quote(str(t))
        code, body = http_get(url)
        return code, json.loads(body)

    def query_range(self, expr, start, end, step):
        url = self.base + "/api/v1/query_range?" + urllib.parse.urlencode(
            {"query": expr, "start": start, "end": end, "step": step})
        code, body = http_get(url)
        return code, json.loads(body)

    def wait_for(self, predicate, timeout=6.0, what="condition"):
        deadline = time.time() + timeout
        last = None
        while time.time() < deadline:
            try:
                res = predicate()
                if res:
                    return res
                last = res
            except Exception as e:  # noqa: BLE001
                last = e
            time.sleep(0.1)
        raise AssertionError(f"timed out waiting for {what} (last={last!r})\n{self.logs()}")

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        self.log.close()
        try:
            os.unlink(self.log_path)
        except OSError:
            pass

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.stop()


GOOD_EXPO = """# HELP req_total Total requests
# TYPE req_total counter
req_total{job="api",method="GET"} 42
req_total{job="api",method="POST"} 3.5 1700000000000
# a plain comment
temp_c 21.5
"""


class CliTests(unittest.TestCase):
    def test_version(self):
        r = run_cli("--version")
        self.assertEqual(r.returncode, 0)
        self.assertIn("cprometheus 0.1.0", r.stdout)

    def test_help_lists_commands_and_routes(self):
        r = run_cli("--help")
        self.assertEqual(r.returncode, 0)
        for word in ["serve", "scrape", "parse", "query", "targets", "selftest",
                     "/api/v1/query", "/metrics"]:
            self.assertIn(word, r.stdout)

    def test_selftest_passes(self):
        r = run_cli("--selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("checks passed", r.stdout)
        passed, total = r.stdout.strip().splitlines()[-1].split()[1].split("/")
        self.assertEqual(passed, total)
        self.assertGreaterEqual(int(total), 80)

    def test_unknown_command_is_usage_error(self):
        r = run_cli("frobnicate")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown command", r.stderr)

    def test_scrape_requires_url(self):
        r = run_cli("scrape")
        self.assertEqual(r.returncode, 2)
        self.assertIn("URL required", r.stderr)

    def test_query_requires_expression(self):
        r = run_cli("query")
        self.assertEqual(r.returncode, 2)
        self.assertIn("expression required", r.stderr)


class ParseTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cprom-parse-")
        self.path = os.path.join(self.tmp, "metrics.txt")
        with open(self.path, "w") as f:
            f.write(GOOD_EXPO)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_parse_text_summary(self):
        r = run_cli("parse", self.path)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("samples: 3", r.stdout)
        self.assertIn("families: 2", r.stdout)
        self.assertIn("counter=1", r.stdout)
        self.assertIn('req_total{job="api",method="GET"} 42', r.stdout)
        self.assertIn("req_total{job=\"api\",method=\"POST\"} 3.5 1700000000000", r.stdout)

    def test_parse_json(self):
        r = run_cli("parse", self.path, "--format", "json")
        self.assertEqual(r.returncode, 0, r.stderr)
        doc = json.loads(r.stdout)
        self.assertTrue(doc["ok"])
        self.assertEqual(doc["samples"], 3)
        self.assertEqual(doc["families"], 2)
        self.assertEqual(doc["types"]["counter"], 1)
        self.assertEqual(doc["types"]["untyped"], 1)
        self.assertEqual(doc["metrics"][0]["labels"], {"job": "api", "method": "GET"})
        self.assertEqual(doc["metrics"][0]["value"], "42")
        self.assertEqual(doc["metrics"][1]["timestamp"], 1700000000000)

    def test_parse_stdin(self):
        r = run_cli("parse", "-", "--format", "json", stdin=GOOD_EXPO)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)["samples"], 3)

    def test_parse_no_path_reads_stdin(self):
        r = run_cli("parse", stdin="single_metric 7\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("samples: 1", r.stdout)
        self.assertIn("single_metric 7", r.stdout)

    def test_parse_escapes_specials_and_empty_labels(self):
        text = ('m{l="a\\"b\\\\c\\nd"} NaN\n'
                'm2 +Inf\nm3 -Inf\nm4 1.5e3\nm5{} 9\n')
        r = run_cli("parse", "--format", "json", stdin=text)
        self.assertEqual(r.returncode, 0, r.stderr)
        doc = json.loads(r.stdout)
        self.assertEqual(doc["samples"], 5)
        vals = {m["name"]: m["value"] for m in doc["metrics"]}
        self.assertEqual(vals["m"], "NaN")
        self.assertEqual(vals["m2"], "+Inf")
        self.assertEqual(vals["m3"], "-Inf")
        self.assertEqual(vals["m4"], "1500")
        self.assertEqual(doc["metrics"][0]["labels"]["l"], 'a"b\\c\nd')

    def test_parse_negative_invalid_inputs(self):
        bad_inputs = [
            "x{a=\"b\"} abc\n",          # non-numeric value
            "x{a=\"b\" 1\n",              # unterminated label set
            "x{a=\"b\",a=\"c\"} 1\n",     # duplicate label
            "1bad 1\n",                   # invalid metric name
            "x{a=\"b\"} 1 123 extra\n",   # trailing tokens
            "x{a=\"b\"} 1 notanint\n",    # bad timestamp
            "x{a=\"b\"}\n",               # missing value
            "# TYPE x nonsense\nx 1\n",   # unknown type
            "# TYPE x counter\n# TYPE x gauge\nx 1\n",  # duplicate TYPE
            "x{a=\"b\\q\"} 1\n",          # bad escape
            "x{a=\"b} 1\n",               # unterminated quote
            "x{a=b} 1\n",                 # unquoted label value
            "x{a=\"1\",b=\"2\",c=\"3\",d=\"4\",e=\"5\",f=\"6\",g=\"7\",h=\"8\",i=\"9\",j=\"10\",k=\"11\",l=\"12\",m=\"13\"} 1\n",  # too many labels
        ]
        for text in bad_inputs:
            r = run_cli("parse", "-", "--format", "json", stdin=text)
            self.assertNotEqual(r.returncode, 0, f"expected failure for {text!r}")
            doc = json.loads(r.stdout)
            self.assertFalse(doc["ok"], f"expected ok:false for {text!r}")
            self.assertTrue(doc["error"])

    def test_parse_text_negative_reports_line(self):
        r = run_cli("parse", "-", stdin="ok_metric 1\nbroken value here\n")
        self.assertEqual(r.returncode, 1)
        self.assertIn("line 2", r.stderr)

    def test_parse_missing_file(self):
        r = run_cli("parse", "/nonexistent/file.txt")
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot open", r.stderr)

    def test_parse_unknown_option(self):
        r = run_cli("parse", "--bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)


class ScrapeTests(unittest.TestCase):
    def test_scrape_text_and_json(self):
        exp = Exporter(body=GOOD_EXPO)
        try:
            r = run_cli("scrape", exp.url())
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("HTTP 200", r.stdout)
            self.assertIn("samples: 3", r.stdout)
            self.assertIn('req_total{job="api",method="GET"} 42', r.stdout)

            r = run_cli("scrape", exp.url(), "--format", "json")
            self.assertEqual(r.returncode, 0, r.stderr)
            doc = json.loads(r.stdout)
            self.assertTrue(doc["ok"])
            self.assertEqual(doc["samples"], 3)
        finally:
            exp.stop()

    def test_scrape_custom_path(self):
        exp = Exporter(body="custom_metric 5\n")
        exp.path_filter = "/custom"
        try:
            r = run_cli("scrape", exp.url("/custom"), "--format", "json")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(json.loads(r.stdout)["samples"], 1)
        finally:
            exp.stop()

    def test_scrape_http_error_status(self):
        exp = Exporter(body="m 1\n", status=503)
        try:
            r = run_cli("scrape", exp.url(), "--format", "json")
            self.assertEqual(r.returncode, 1)
            doc = json.loads(r.stdout)
            self.assertFalse(doc["ok"])
            self.assertEqual(doc["status"], 503)
        finally:
            exp.stop()

    def test_scrape_connection_refused(self):
        port = free_port()
        r = run_cli("scrape", f"http://127.0.0.1:{port}/metrics")
        self.assertEqual(r.returncode, 1)
        self.assertIn("connect", r.stderr)

    def test_scrape_timeout(self):
        exp = Exporter(body="m 1\n", delay=1.5)
        try:
            t0 = time.time()
            r = run_cli("scrape", exp.url(), "--timeout", "200ms")
            elapsed = time.time() - t0
            self.assertEqual(r.returncode, 1)
            self.assertIn("timed out", r.stderr)
            self.assertLess(elapsed, 1.4)
        finally:
            exp.stop()

    def test_scrape_rejects_malformed_body(self):
        exp = Exporter(body="not valid at all\n")
        try:
            r = run_cli("scrape", exp.url())
            self.assertEqual(r.returncode, 1)
            self.assertIn("line 1", r.stderr)
        finally:
            exp.stop()

    def test_scrape_rejects_https_and_bad_url(self):
        r = run_cli("scrape", "https://127.0.0.1:443/metrics")
        self.assertEqual(r.returncode, 1)
        self.assertIn("unsupported URL scheme", r.stderr)
        r = run_cli("scrape", "not a url")
        self.assertEqual(r.returncode, 1)

    def test_scrape_bad_timeout_flag(self):
        r = run_cli("scrape", "http://127.0.0.1:1/metrics", "--timeout", "zap")
        self.assertEqual(r.returncode, 2)
        self.assertIn("bad --timeout", r.stderr)


class ServeE2ETests(unittest.TestCase):
    def setUp(self):
        self.exp = Exporter(dynamic=True)
        self.cprom = Cprom(targets=[f"127.0.0.1:{self.exp.port}"])
        self.cprom.wait_for(
            lambda: self.cprom.query("http_requests_total")[1]["data"]["result"],
            what="first scrape", timeout=8)

    def tearDown(self):
        self.cprom.stop()
        self.exp.stop()

    def test_health_ready_ui_metrics(self):
        code, body = http_get(self.cprom.base + "/-/healthy")
        self.assertEqual(code, 200)
        self.assertIn("Healthy", body)
        code, body = http_get(self.cprom.base + "/-/ready")
        self.assertEqual(code, 200)
        self.assertIn("Ready", body)

        code, ui = http_get(self.cprom.base + "/")
        self.assertEqual(code, 200)
        self.assertIn("cprometheus", ui)
        self.assertIn("api/v1/query", ui)
        self.assertIn("<form", ui)

        code, metrics = http_get(self.cprom.base + "/metrics")
        self.assertEqual(code, 200)
        self.assertIn("cprometheus_build_info{version=\"0.1.0\"} 1", metrics)
        self.assertIn("cprometheus_tsdb_series", metrics)
        self.assertIn('up{job="target",instance="127.0.0.1:%d"} 1' % self.exp.port, metrics)
        self.assertIn("http_requests_total", metrics)
        # Our own exposition output must round-trip through the parser.
        r = run_cli("parse", "-", "--format", "json", stdin=metrics)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_targets_api(self):
        code, body = http_get(self.cprom.base + "/api/v1/targets")
        self.assertEqual(code, 200)
        doc = json.loads(body)
        self.assertEqual(doc["status"], "success")
        active = doc["data"]["activeTargets"]
        self.assertEqual(len(active), 1)
        t = active[0]
        self.assertEqual(t["health"], "up")
        self.assertEqual(t["labels"]["job"], "target")
        self.assertEqual(t["labels"]["instance"], f"127.0.0.1:{self.exp.port}")
        self.assertIn("/metrics", t["scrapeUrl"])
        self.assertEqual(t["lastError"], "")
        self.assertGreaterEqual(t["scrapes"], 1)

    def test_instant_query_selector_and_matchers(self):
        code, doc = self.cprom.query('http_requests_total{method="GET"}')
        self.assertEqual(code, 200)
        self.assertEqual(doc["status"], "success")
        self.assertEqual(doc["data"]["resultType"], "vector")
        res = doc["data"]["result"]
        self.assertEqual(len(res), 1)
        self.assertEqual(res[0]["metric"]["__name__"], "http_requests_total")
        self.assertEqual(res[0]["metric"]["method"], "GET")
        self.assertEqual(res[0]["metric"]["job"], "target")
        # Prometheus default honour_labels=false: a scraped job label is renamed
        self.assertEqual(res[0]["metric"]["exported_job"], "api")
        self.assertGreater(float(res[0]["value"][1]), 0)

        code, doc = self.cprom.query('http_requests_total{method=~"P.*"}')
        self.assertEqual(len(doc["data"]["result"]), 1)
        self.assertEqual(doc["data"]["result"][0]["metric"]["method"], "POST")

        code, doc = self.cprom.query('http_requests_total{method!="GET"}')
        self.assertEqual(len(doc["data"]["result"]), 1)

        code, doc = self.cprom.query('{__name__="temp_c"}')
        self.assertEqual(len(doc["data"]["result"]), 1)
        self.assertEqual(doc["data"]["result"][0]["metric"]["room"], "lab")

        code, doc = self.cprom.query('no_such_metric')
        self.assertEqual(doc["status"], "success")
        self.assertEqual(doc["data"]["result"], [])

    def test_aggregations_and_rate(self):
        code, doc = self.cprom.query("sum(http_requests_total)")
        self.assertEqual(len(doc["data"]["result"]), 1)
        total = float(doc["data"]["result"][0]["value"][1])
        self.assertGreater(total, 0)
        code, doc = self.cprom.query("sum by (job) (http_requests_total)")
        res = doc["data"]["result"]
        self.assertEqual(len(res), 1)
        self.assertEqual(res[0]["metric"]["job"], "target")
        self.assertNotIn("__name__", res[0]["metric"])
        self.assertAlmostEqual(float(res[0]["value"][1]), total, places=3)

        code, doc = self.cprom.query("count(http_requests_total)")
        self.assertEqual(float(doc["data"]["result"][0]["value"][1]), 2.0)
        code, doc = self.cprom.query("avg(temp_c) * 2")
        self.assertGreater(float(doc["data"]["result"][0]["value"][1]), 40.0)

        # wait for at least 2 samples so rate has a span
        self.cprom.wait_for(
            lambda: float((self.cprom.query('rate(http_requests_total{method="GET"}[1m])')[1]
                           ["data"]["result"] or [{"value": [0, "0"]}])[0]["value"][1]) > 0,
            what="rate > 0", timeout=6)
        code, doc = self.cprom.query('increase(http_requests_total{method="GET"}[1m])')
        self.assertGreater(float(doc["data"]["result"][0]["value"][1]), 0)
        code, doc = self.cprom.query('sum by (job) (rate(http_requests_total[1m]))')
        self.assertEqual(len(doc["data"]["result"]), 1)

    def test_query_range(self):
        self.cprom.wait_for(
            lambda: len((self.cprom.query_range("http_requests_total", time.time() - 3,
                                                time.time(), "100ms")[1]["data"]["result"]
                         or [{"values": []}])[0]["values"]) >= 2,
            what="two samples for a range query", timeout=6)
        now = time.time()
        code, doc = self.cprom.query_range("http_requests_total", now - 2, now, "100ms")
        self.assertEqual(code, 200)
        self.assertEqual(doc["data"]["resultType"], "matrix")
        self.assertGreaterEqual(len(doc["data"]["result"]), 1)
        values = doc["data"]["result"][0]["values"]
        self.assertGreaterEqual(len(values), 2)
        self.assertLessEqual(len(values), 21)
        # timestamps must be increasing
        ts = [float(v[0]) for v in values]
        self.assertEqual(ts, sorted(ts))

    def test_series_labels_and_tsdb_status(self):
        q = urllib.parse.quote('http_requests_total{method="GET"}')
        code, body = http_get(self.cprom.base + f"/api/v1/series?match[]={q}")
        self.assertEqual(code, 200)
        doc = json.loads(body)
        self.assertEqual(len(doc["data"]), 1)
        self.assertEqual(doc["data"][0]["__name__"], "http_requests_total")

        code, body = http_get(self.cprom.base + "/api/v1/labels")
        labels = json.loads(body)["data"]
        for name in ["__name__", "job", "instance", "method"]:
            self.assertIn(name, labels)

        code, body = http_get(self.cprom.base + "/api/v1/label/method/values")
        self.assertEqual(json.loads(body)["data"], ["GET", "POST"])

        code, body = http_get(self.cprom.base + "/api/v1/status/tsdb")
        stats = json.loads(body)["data"]
        self.assertGreater(stats["headStats"]["numSeries"], 0)
        self.assertGreater(stats["samplesIngested"], 0)
        self.assertEqual(stats["scrapeErrorsTotal"], 0)

        code, body = http_get(self.cprom.base + "/api/v1/status/buildinfo")
        self.assertEqual(json.loads(body)["data"]["version"], "0.1.0")

    def test_post_query_and_cli_query(self):
        code, body = http_post(self.cprom.base + "/api/v1/query",
                               {"query": "sum by (job) (http_requests_total)"})
        self.assertEqual(code, 200)
        self.assertEqual(json.loads(body)["status"], "success")

        r = run_cli("query", "--url", self.cprom.base, "sum(http_requests_total)")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)["status"], "success")

        r = run_cli("query", "--url", self.cprom.base, "--time", str(int(time.time())), "temp_c")
        self.assertEqual(r.returncode, 0, r.stderr)

        r = run_cli("targets", "--url", self.cprom.base)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)["data"]["activeTargets"][0]["health"], "up")

    def test_api_negative_cases(self):
        code, body = http_get(self.cprom.base + "/api/v1/query")
        self.assertEqual(code, 400)
        self.assertEqual(json.loads(body)["errorType"], "bad_data")

        code, body = http_get(self.cprom.base + "/api/v1/query?query=" + urllib.parse.quote("sum("))
        self.assertEqual(code, 400)
        self.assertEqual(json.loads(body)["status"], "error")

        code, body = http_get(self.cprom.base + "/api/v1/query?query=" +
                              urllib.parse.quote("bogus(http_requests_total)"))
        self.assertEqual(code, 400)
        self.assertIn("unknown function", json.loads(body)["error"])

        code, body = http_get(self.cprom.base + "/api/v1/query?query=" +
                              urllib.parse.quote("http_requests_total{a=~\"[\"}"))
        self.assertEqual(code, 400)

        code, body = http_get(self.cprom.base + "/api/v1/query?query=up&time=notatime")
        self.assertEqual(code, 400)

        code, body = http_get(self.cprom.base + "/api/v1/series")
        self.assertEqual(code, 400)
        self.assertIn("match[]", json.loads(body)["error"])

        code, body = http_get(self.cprom.base + "/api/v1/query_range?query=up")
        self.assertEqual(code, 400)

        now = time.time()
        code, body = http_get(self.cprom.base + "/api/v1/query_range?" + urllib.parse.urlencode(
            {"query": "up", "start": now, "end": now - 10, "step": "1s"}))
        self.assertEqual(code, 400)
        self.assertIn("must not be before", json.loads(body)["error"])

        code, body = http_get(self.cprom.base + "/api/v1/query_range?" + urllib.parse.urlencode(
            {"query": "up", "start": 0, "end": 100000, "step": "1s"}))
        self.assertEqual(code, 400)
        self.assertIn("maximum resolution", json.loads(body)["error"])

        code, body = http_get(self.cprom.base + "/api/v1/query_range?" + urllib.parse.urlencode(
            {"query": "up", "start": now - 5, "end": now, "step": "0s"}))
        self.assertEqual(code, 400)

        code, body = http_get(self.cprom.base + "/api/v1/does-not-exist")
        self.assertEqual(code, 404)
        self.assertEqual(json.loads(body)["errorType"], "not_found")

        req = urllib.request.Request(self.cprom.base + "/-/healthy", method="PUT")
        try:
            urllib.request.urlopen(req, timeout=5)
            self.fail("PUT should be rejected")
        except urllib.error.HTTPError as e:
            self.assertEqual(e.code, 405)

    def test_config_file_labels_and_cli_failure(self):
        exp = Exporter(body="cfg_metric{kind=\"x\"} 7\n")
        cfg = tempfile.mktemp(prefix="cprom-cfg-", suffix=".yaml")
        port = free_port()
        try:
            with open(cfg, "w") as f:
                f.write(
                    "global:\n"
                    "  scrape_interval: 200ms\n"
                    "  scrape_timeout: 1s\n"
                    "scrape_configs:\n"
                    "  - job_name: 'exporters'\n"
                    "    scrape_interval: 200ms\n"
                    "    metrics_path: /metrics\n"
                    "    static_configs:\n"
                    "      - targets: ['127.0.0.1:%d']\n"
                    "        labels:\n"
                    "          env: test\n"
                    "          region: eu\n" % exp.port)
            with Cprom(config=cfg) as cp:
                cp.wait_for(lambda: cp.query("cfg_metric")[1]["data"]["result"],
                            what="config target scrape", timeout=8)
                code, doc = cp.query("cfg_metric")
                metric = doc["data"]["result"][0]["metric"]
                self.assertEqual(metric["job"], "exporters")
                self.assertEqual(metric["env"], "test")
                self.assertEqual(metric["region"], "eu")
                self.assertEqual(metric["kind"], "x")
                self.assertEqual(float(doc["data"]["result"][0]["value"][1]), 7.0)
        finally:
            exp.stop()
            for p in (cfg,):
                try:
                    os.unlink(p)
                except OSError:
                    pass

    def test_config_errors_exit_2(self):
        tmp = tempfile.mkdtemp(prefix="cprom-badcfg-")
        try:
            cases = {
                "bad_duration.yaml": "global:\n  scrape_interval: soon\n",
                "https.yaml": ("scrape_configs:\n  - job_name: x\n    scheme: https\n"
                               "    static_configs:\n      - targets: ['a:1']\n"),
                "bad_target.yaml": ("scrape_configs:\n  - job_name: x\n"
                                    "    static_configs:\n      - targets: ['nope']\n"),
            }
            for name, text in cases.items():
                path = os.path.join(tmp, name)
                with open(path, "w") as f:
                    f.write(text)
                r = subprocess.run([BIN, "serve", "--listen", f"127.0.0.1:{free_port()}",
                                    "--config", path], capture_output=True, text=True, timeout=10)
                self.assertEqual(r.returncode, 2, f"{name}: {r.stderr}")
            r = subprocess.run([BIN, "serve", "--listen", f"127.0.0.1:{free_port()}",
                                "--config", os.path.join(tmp, "missing.yaml")],
                               capture_output=True, text=True, timeout=10)
            self.assertEqual(r.returncode, 2)
            self.assertIn("config error", r.stderr)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_invalid_serve_flags(self):
        r = subprocess.run([BIN, "serve", "--listen", "nohostport"], capture_output=True, text=True, timeout=10)
        self.assertEqual(r.returncode, 2)
        r = subprocess.run([BIN, "serve", "--scrape-interval", "0"], capture_output=True, text=True, timeout=10)
        self.assertEqual(r.returncode, 2)
        r = subprocess.run([BIN, "serve", "--retention-points", "9999"], capture_output=True, text=True, timeout=10)
        self.assertEqual(r.returncode, 2)


class FailureModeTests(unittest.TestCase):
    def test_down_target_reports_up_zero(self):
        good = Exporter(body="good_metric 1\n")
        dead_port = free_port()
        with Cprom(targets=[f"127.0.0.1:{good.port}", f"127.0.0.1:{dead_port}"]) as cp:
            try:
                cp.wait_for(lambda: cp.query("good_metric")[1]["data"]["result"], what="good scrape")
                cp.wait_for(lambda: cp.query(f'up{{instance="127.0.0.1:{dead_port}"}}')[1]
                            ["data"]["result"], what="dead target series")
                code, doc = cp.query("up")
                by_inst = {r["metric"]["instance"]: r["value"][1] for r in doc["data"]["result"]}
                self.assertEqual(by_inst[f"127.0.0.1:{dead_port}"], "0")
                self.assertEqual(by_inst[f"127.0.0.1:{good.port}"], "1")

                code, body = http_get(cp.base + "/api/v1/targets")
                targets = {t["labels"]["instance"]: t for t in json.loads(body)["data"]["activeTargets"]}
                down = targets[f"127.0.0.1:{dead_port}"]
                self.assertEqual(down["health"], "down")
                self.assertNotEqual(down["lastError"], "")
                self.assertGreaterEqual(down["errors"], 1)
                code, body = http_get(cp.base + "/api/v1/status/tsdb")
                self.assertGreaterEqual(json.loads(body)["data"]["scrapeErrorsTotal"], 1)
            finally:
                good.stop()

    def test_malformed_target_body_marks_down(self):
        bad = Exporter(body="this is not prometheus text\n")
        with Cprom(targets=[f"127.0.0.1:{bad.port}"], interval="150ms") as cp:
            try:
                cp.wait_for(lambda: cp.query("up")[1]["data"]["result"], what="up series")
                code, doc = cp.query(f'up{{instance="127.0.0.1:{bad.port}"}}')
                self.assertEqual(doc["data"]["result"][0]["value"][1], "0")
                code, body = http_get(cp.base + "/api/v1/targets")
                t = json.loads(body)["data"]["activeTargets"][0]
                self.assertEqual(t["health"], "down")
                self.assertIn("line 1", t["lastError"])
            finally:
                bad.stop()

    def test_slow_target_times_out_and_is_marked_down(self):
        slow = Exporter(body="slow_metric 1\n", delay=1.5)
        with Cprom(targets=[f"127.0.0.1:{slow.port}"], interval="200ms", timeout="200ms") as cp:
            try:
                cp.wait_for(lambda: cp.query("up")[1]["data"]["result"], what="up series", timeout=8)
                code, doc = cp.query("up")
                self.assertEqual(doc["data"]["result"][0]["value"][1], "0")
                code, body = http_get(cp.base + "/api/v1/targets")
                t = json.loads(body)["data"]["activeTargets"][0]
                self.assertEqual(t["health"], "down")
                self.assertIn("timed out", t["lastError"].lower())
            finally:
                slow.stop()

    def test_retention_drops_old_samples(self):
        exp = Exporter(dynamic=True)
        with Cprom(targets=[f"127.0.0.1:{exp.port}"], interval="100ms", retention=3) as cp:
            try:
                cp.wait_for(lambda: cp.query("http_requests_total")[1]["data"]["result"], what="scrape")
                time.sleep(1.0)
                code, body = http_get(cp.base + "/api/v1/status/tsdb")
                stats = json.loads(body)["data"]
                self.assertGreater(stats["samplesDropped"], 0)
                code, doc = cp.query_range("http_requests_total", time.time() - 10, time.time(), "100ms")
                for row in doc["data"]["result"]:
                    # Range steps reuse the last retained sample within the
                    # lookback window, so allow up to retention + 2 evaluated
                    # points across a scrape boundary.
                    self.assertLessEqual(len(row["values"]), 5)
            finally:
                exp.stop()

    def test_http_metric_endpoint_with_extra_label_and_distinct_metrics(self):
        exp = Exporter(body=(
            "# TYPE http_requests_total counter\n"
            'http_requests_total{method="GET"} 1\n'
            'http_requests_total{method="POST"} 2\n'
            'gauge_c 5\n'))
        with Cprom(targets=[f"127.0.0.1:{exp.port}"]) as cp:
            try:
                cp.wait_for(lambda: cp.query("gauge_c")[1]["data"]["result"], what="scrape")
                code, doc = cp.query("sum by (method) (http_requests_total)")
                self.assertEqual(len(doc["data"]["result"]), 2)
                code, doc = cp.query("count(http_requests_total)")
                self.assertEqual(doc["data"]["result"][0]["value"][1], "2")
                code, doc = cp.query("max(http_requests_total)")
                self.assertEqual(doc["data"]["result"][0]["value"][1], "2")
            finally:
                exp.stop()


if __name__ == "__main__":
    unittest.main()
