#!/usr/bin/env python3
"""End-to-end tests for ccurl — an HTTP/1.1 client library and CLI in C+.

Covers: unit (--selftest), flags, HTTP/1.1 framing, chunked, redirects,
cookies, gzip/deflate, multipart, Basic auth, keep-alive reuse, write-out,
progress/verbose output, HTTPS (OpenSSL, CA verification) and negative cases.
Everything runs against local servers on 127.0.0.1 — no external network.

Run from the repository root:
    python3 -m unittest tests/ccurl/test_ccurl.py -v
"""
import gzip
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps", "ccurl")
BIN = os.path.join(PROJ, "bin", "ccurl")
LIBBIN = os.path.join(PROJ, "bin", "ccurl-libclient")
sys.path.insert(0, HERE)
import http_test_server as srv  # noqa: E402


def ensure_built():
    if not (os.path.exists(BIN) and os.path.exists(LIBBIN)):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run(args, timeout=30):
    return subprocess.run([BIN] + args, capture_output=True, timeout=timeout)


def out(p):
    return p.stdout.decode("utf-8", "replace")


def err(p):
    return p.stderr.decode("utf-8", "replace")


class CcurlHTTPTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.server = srv.start_http_server()
        cls.port = cls.server.server_address[1]
        cls.base = f"http://127.0.0.1:{cls.port}"
        cls.tmp = tempfile.mkdtemp(prefix="ccurl-test-")

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def url(self, path):
        return self.base + path

    def temp(self, name):
        return os.path.join(self.tmp, name)

    # ---- basic CLI surface -------------------------------------------

    def test_help(self):
        p = run(["--help"])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        for needle in ("Usage: ccurl", "-X, --request", "-H, --header",
                       "-L, --location", "--compressed", "--selftest",
                       "Exit codes", "Examples:"):
            self.assertIn(needle, text)
        self.assertEqual(err(p), "")

    def test_version(self):
        p = run(["--version"])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertRegex(text, r"ccurl \d+\.\d+\.\d+")
        self.assertIn("http, https", text)
        self.assertIn("no HTTP/2", text)
        self.assertIn("OpenSSL", text)
        self.assertIn("zlib", text)

    def test_selftest(self):
        p = run(["--selftest"])
        self.assertEqual(p.returncode, 0, err(p))
        m = re.search(r"# selftest: (\d+) passed, 0 failed", out(p))
        self.assertIsNotNone(m, out(p))
        self.assertGreaterEqual(int(m.group(1)), 60)

    def test_selftest_verbose(self):
        p = run(["--selftest", "-v"])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertIn("ok 1 - ", text)
        self.assertIn("# all checks passed", text)

    def test_no_url_is_usage_error(self):
        p = run([])
        self.assertEqual(p.returncode, 48)
        self.assertIn("Usage: ccurl", err(p))

    def test_unknown_option(self):
        p = run(["--definitely-not-an-option", self.url("/hello")])
        self.assertEqual(p.returncode, 48)
        self.assertIn("is unknown", err(p))

    def test_short_unknown_option(self):
        p = run(["-Z", self.url("/hello")])
        self.assertEqual(p.returncode, 48)
        self.assertIn("unknown", err(p))

    # ---- GET / HEAD / output modes ------------------------------------

    def test_get_hello(self):
        p = run([self.url("/hello")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)
        self.assertEqual(err(p), "")

    def test_include_headers(self):
        p = run(["-i", self.url("/hello")])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertTrue(text.startswith("HTTP/1.1 200 OK\r\n"), text[:60])
        head, sep, body = text.partition("\r\n\r\n")
        self.assertEqual(sep, "\r\n\r\n")
        self.assertIn("Content-Length: 29", head)
        self.assertIn("Content-Type: text/plain", head)
        self.assertEqual(body.encode(), srv.GREETING)

    def test_head_headers_only(self):
        p = run(["-I", self.url("/head")])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertTrue(text.startswith("HTTP/1.1 200 OK"))
        self.assertIn("Content-Length: 11", text)
        self.assertNotIn("head-body!", text)

    def test_head_short_flag_with_other_flags(self):
        p = run(["-sS", "-I", self.url("/head")])  # clustered flags
        self.assertEqual(p.returncode, 0)
        self.assertTrue(out(p).startswith("HTTP/1.1 200 OK"))

    def test_close_delimited_body(self):
        p = run([self.url("/no-length")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "close-delimited body without content-length\n")

    def test_interim_100_continue_is_skipped(self):
        p = run([self.url("/interim")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "after interim\n")
        p = run(["-i", self.url("/interim")])
        self.assertNotIn("100 Continue", out(p))

    def test_connection_close_response(self):
        p = run([self.url("/close")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "closing after this response\n")

    # ---- methods, headers, bodies --------------------------------------

    def test_methods(self):
        for method in ("GET", "POST", "PUT", "DELETE", "PATCH", "OPTIONS"):
            p = run(["-X", method, self.url("/echo")])
            self.assertEqual(p.returncode, 0, err(p))
            self.assertIn(f"method: {method}", out(p), method)

    def test_method_lowercased_input_uppercased(self):
        p = run(["-X", "put", "-d", "x", self.url("/echo")])
        self.assertIn("method: PUT", out(p))

    def test_custom_headers_agent_referer(self):
        p = run(["-H", "X-Test: abc", "-H", "X-Second: two words",
                 "-A", "ccurl-test-agent", "-e", "https://ref.example/",
                 self.url("/echo")])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertIn("header: X-Test: abc", text)
        self.assertIn("header: X-Second: two words", text)
        self.assertIn("header: User-Agent: ccurl-test-agent", text)
        self.assertIn("header: Referer: https://ref.example/", text)

    def test_header_override_and_suppression(self):
        p = run(["-H", "User-Agent: custom-ua", "-H", "Accept;", self.url("/echo")])
        text = out(p)
        self.assertIn("header: User-Agent: custom-ua", text)
        self.assertNotIn("ccurl/1.0.0", text)
        self.assertNotIn("header: Accept:", text)

    def test_header_injection_rejected(self):
        p = run(["-H", "X-Bad: a\r\nInjected: yes", self.url("/hello")])
        self.assertEqual(p.returncode, 48)
        self.assertIn("invalid header", err(p))

    def test_post_data(self):
        p = run(["-d", "name=abc&x=1", self.url("/echo")])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertIn("method: POST", text)
        self.assertIn("header: Content-Type: application/x-www-form-urlencoded", text)
        self.assertIn("body: name=abc&x=1", text)

    def test_multiple_data_joined_with_ampersand(self):
        p = run(["-d", "a=1", "-d", "b=2", self.url("/echo")])
        self.assertIn("body: a=1&b=2", out(p))

    def test_data_from_file_strips_newlines(self):
        f = self.temp("data.txt")
        with open(f, "wb") as fh:
            fh.write(b"line1\nline2\r\n")
        p = run(["-d", "@" + f, self.url("/echo")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("body: line1line2", out(p))

    def test_data_binary_keeps_bytes(self):
        f = self.temp("bin.dat")
        payload = b"bin\x00ary\n\r\nend"
        with open(f, "wb") as fh:
            fh.write(payload)
        p = run(["--data-binary", "@" + f, self.url("/echo")])
        self.assertEqual(p.returncode, 0)
        text = out(p)
        self.assertIn("body_len: %d" % len(payload), text)
        self.assertIn("body_sha256: " + hashlib.sha256(payload).hexdigest(), text)

    def test_data_urlencode(self):
        p = run(["--data-urlencode", "q=a b&c=d", "--data-urlencode", "raw x/y",
                 self.url("/echo")])
        self.assertEqual(p.returncode, 0)
        self.assertIn("body: q=a%20b%26c%3Dd&raw%20x%2Fy", out(p))

    def test_data_urlencode_from_file(self):
        f = self.temp("enc.txt")
        with open(f, "wb") as fh:
            fh.write(b"a b+c")
        p = run(["--data-urlencode", "v@" + f, self.url("/echo")])
        self.assertIn("body: v=a%20b%2Bc", out(p))

    def test_upload_file_put(self):
        f = self.temp("upload.bin")
        payload = bytes(range(256)) * 17
        with open(f, "wb") as fh:
            fh.write(payload)
        p = run(["-T", f, self.url("/echo")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("method: PUT", text)
        self.assertIn("header: Content-Length: %d" % len(payload), text)
        self.assertIn("body_sha256: " + hashlib.sha256(payload).hexdigest(), text)
        self.assertIn("header: Content-Type: application/octet-stream", text)

    def test_upload_file_roundtrip_binary(self):
        f = self.temp("roundtrip.bin")
        payload = bytes((i * 31 + 7) & 0xFF for i in range(70000))
        with open(f, "wb") as fh:
            fh.write(payload)
        p = run(["-T", f, self.url("/echo-body")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, payload)

    def test_upload_file_trailing_slash_url_appends_name(self):
        f = self.temp("named.txt")
        with open(f, "wb") as fh:
            fh.write(b"named upload")
        p = run(["-T", f, "-w", "%{url_effective}\\n", self.url("/echo/")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("/echo/named.txt", out(p))

    def test_multipart_form(self):
        f = self.temp("sample.txt")
        with open(f, "wb") as fh:
            fh.write(b"file-content-123\n")
        p = run(["-F", "field=hello world", "-F", "file=@" + f, self.url("/echo")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("header: Content-Type: multipart/form-data; boundary=", text)
        self.assertIn("method: POST", text)
        self.assertIn('name="field"', text)
        self.assertIn("hello world", text)
        self.assertIn('name="file"; filename="sample.txt"', text)
        self.assertIn("Content-Type: text/plain", text)
        self.assertIn("file-content-123", text)

    def test_multipart_from_content_operator(self):
        f = self.temp("content.txt")
        with open(f, "wb") as fh:
            fh.write(b"literal part body")
        p = run(["-F", "part=<" + f, "-F", "typed=@%s;type=application/json" % f,
                 self.url("/echo")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("literal part body", text)
        self.assertIn("Content-Type: application/json", text)

    def test_multipart_missing_file_is_read_error(self):
        p = run(["-F", "f=@/nonexistent/file.txt", self.url("/echo")])
        self.assertEqual(p.returncode, 26)
        self.assertIn("(26)", err(p))

    def test_chunked_request_body(self):
        payload = "chunked-body-data!"
        p = run(["--chunked", "-d", payload, self.url("/chunked-request")])
        self.assertEqual(p.returncode, 0, err(p))
        expect = "len=%d sha256=%s" % (len(payload), hashlib.sha256(payload.encode()).hexdigest())
        self.assertIn(expect, out(p))

    def test_chunked_header_triggers_chunked_request(self):
        p = run(["-H", "Transfer-Encoding: chunked", "-d", "abc", self.url("/chunked-request")])
        self.assertEqual(p.returncode, 0)
        self.assertIn("len=3 sha256=" + hashlib.sha256(b"abc").hexdigest(), out(p))
        p = run(["-d", "abc", self.url("/echo")])
        self.assertNotIn("Transfer-Encoding: chunked", out(p))

    def test_chunked_response(self):
        p = run([self.url("/chunked")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(out(p), "first-chunk second-chunk third-chunk\n")
        p = run(["-i", self.url("/chunked")])
        self.assertIn("Transfer-Encoding: chunked", out(p))

    # ---- redirects -----------------------------------------------------

    def test_redirect_not_followed_by_default(self):
        p = run([self.url("/redirect/2")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, b"")

    def test_redirect_chain_followed(self):
        p = run(["-L", self.url("/redirect/3")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)
        p = run(["-L", "-w", "%{num_redirects} %{url_effective}\\n", self.url("/redirect/3")])
        self.assertIn("4 " + self.url("/hello"), out(p))

    def test_redirect_absolute_location(self):
        p = run(["-L", self.url("/redirect-abs")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)

    def test_redirect_loop_hits_max_redirs(self):
        p = run(["-L", "--max-redirs", "4", self.url("/redirect-loop")])
        self.assertEqual(p.returncode, 47)
        self.assertIn("(47)", err(p))

    def test_redirect_chain_over_limit(self):
        p = run(["-L", "--max-redirs", "2", self.url("/redirect/5")])
        self.assertEqual(p.returncode, 47)

    def test_redirect_307_preserves_post(self):
        p = run(["-L", "-X", "POST", "-d", "abc", self.url("/redirect-307")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("method: POST", text)
        self.assertIn("body: abc", text)

    def test_redirect_303_switches_to_get(self):
        p = run(["-L", "-X", "POST", "-d", "abc", self.url("/redirect-303")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("method: GET", text)
        self.assertIn("body_len: 0", text)

    def test_redirect_302_post_switches_to_get(self):
        p = run(["-L", "-X", "POST", "-d", "abc", self.url("/redirect-302-post")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("method: GET", out(p))

    def test_redirect_drops_authorization_on_cross_host(self):
        p = run(["-L", "-u", "user:pass", self.url("/redirect-cross")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("method: GET", text)
        self.assertNotIn("Authorization:", text)

    # ---- cookies -------------------------------------------------------

    def test_cookie_inline_string(self):
        p = run(["-b", "a=1; b=2", self.url("/cookies/echo")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "a=1; b=2\n")

    def test_cookie_jar_save_and_load(self):
        jar = self.temp("jar.txt")
        p = run(["-c", jar, self.url("/cookies/set")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertTrue(os.path.exists(jar))
        data = open(jar).read()
        self.assertIn("# Netscape HTTP Cookie File", data)
        self.assertIn("session\tabc123", data)
        self.assertIn("theme\tdark", data)
        p = run(["-b", jar, self.url("/cookies/echo")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "session=abc123; theme=dark\n")

    def test_cookie_session_persists_across_urls(self):
        p = run([self.url("/cookies/set"), self.url("/cookies/echo")])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("cookies set", text)
        self.assertIn("session=abc123; theme=dark", text)

    def test_secure_cookie_not_sent_over_http(self):
        jar = self.temp("jar-secure.txt")
        p = run(["-c", jar, self.url("/cookies/secure")])
        self.assertEqual(p.returncode, 0)
        self.assertNotIn("tok\txyz", open(jar).read())
        p = run(["-b", jar, self.url("/cookies/echo")])
        self.assertEqual(out(p).strip(), "")

    # ---- compression ---------------------------------------------------

    def test_compressed_gzip(self):
        p = run(["--compressed", self.url("/gzip")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.DATA_PAYLOAD)

    def test_compressed_deflate_zlib(self):
        p = run(["--compressed", self.url("/deflate")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.DATA_PAYLOAD)

    def test_compressed_deflate_raw(self):
        p = run(["--compressed", self.url("/deflate-raw")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.DATA_PAYLOAD)

    def test_compressed_sets_accept_encoding(self):
        p = run(["--compressed", "-i", self.url("/echo")])
        self.assertEqual(p.returncode, 0)
        self.assertIn("gzip, deflate", out(p))  # echoed request header

    def test_without_compressed_returns_raw_gzip(self):
        p = run([self.url("/gzip")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, gzip.compress(srv.DATA_PAYLOAD, compresslevel=6, mtime=0))

    def test_compressed_size_download_is_decoded(self):
        p = run(["--compressed", "-o", self.temp("gz.out"), "-w", "%{size_download}\\n",
                 self.url("/gzip")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(int(out(p).strip()), len(srv.DATA_PAYLOAD))

    def test_bad_gzip_fails_with_61(self):
        p = run(["--compressed", self.url("/bad-gzip")])
        self.assertEqual(p.returncode, 61)
        self.assertIn("(61)", err(p))

    def test_compressed_plain_response_passthrough(self):
        p = run(["--compressed", self.url("/hello")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, srv.GREETING)

    # ---- connection reuse ----------------------------------------------

    def test_keepalive_reuses_connection_across_urls(self):
        p = run([self.url("/conn-id"), self.url("/conn-id")])
        self.assertEqual(p.returncode, 0, err(p))
        lines = out(p).split()
        self.assertEqual(len(lines), 2)
        self.assertEqual(lines[0], lines[1], "second request should reuse the connection")

    def test_no_keepalive_opens_new_connection(self):
        p = run(["--no-keepalive", self.url("/conn-id"), self.url("/conn-id")])
        self.assertEqual(p.returncode, 0, err(p))
        lines = out(p).split()
        self.assertEqual(len(lines), 2)
        self.assertNotEqual(lines[0], lines[1])

    def test_reconnect_after_connection_close(self):
        p = run([self.url("/close"), self.url("/conn-id")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("closing after this response", out(p))
        self.assertIn("conn=", out(p))

    def test_writeout_reused_flag(self):
        p = run(["-w", "%{reused}\\n", self.url("/conn-id"), self.url("/conn-id")])
        self.assertEqual([l for l in out(p).splitlines() if l in ("0", "1")], ["0", "1"])

    # ---- write-out -----------------------------------------------------

    def test_write_out_variables(self):
        p = run(["-o", self.temp("wo.out"), "-w",
                 "%{http_code}|%{size_download}|%{http_version}|%{method}|%{remote_port}|%{content_type}\\n",
                 self.url("/hello")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(out(p), f"200|29|1.1|GET|{self.port}|text/plain; charset=utf-8\n")
        self.assertEqual(open(self.temp("wo.out"), "rb").read(), srv.GREETING)

    def test_write_out_time_variables_are_numeric(self):
        p = run(["-o", self.temp("wo2.out"), "-w",
                 "%{time_total} %{time_connect} %{time_starttransfer} %{speed_download}\\n",
                 self.url("/large?kb=16")])
        parts = out(p).strip().split()
        self.assertEqual(len(parts), 4)
        for v in parts:
            self.assertGreaterEqual(float(v), 0.0)

    # ---- output files ---------------------------------------------------

    def test_output_file(self):
        f = self.temp("out.bin")
        p = run(["-o", f, self.url("/hello")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, b"")
        self.assertEqual(open(f, "rb").read(), srv.GREETING)

    def test_remote_name_and_output_dir(self):
        d = self.temp("outdir")
        os.makedirs(d, exist_ok=True)
        p = run(["-O", "--output-dir", d, self.url("/hello")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(open(os.path.join(d, "hello"), "rb").read(), srv.GREETING)

    def test_remote_name_strips_query(self):
        d = self.temp("outdir2")
        os.makedirs(d, exist_ok=True)
        p = run(["-O", "--output-dir", d, self.url("/large?kb=2")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(open(os.path.join(d, "large"), "rb").read(), srv.large_payload(2))

    def test_dump_header_file(self):
        hf = self.temp("headers.txt")
        of = self.temp("body.txt")
        p = run(["-D", hf, "-o", of, self.url("/hello")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("HTTP/1.1 200 OK", open(hf).read())
        self.assertEqual(open(of, "rb").read(), srv.GREETING)

    def test_unwritable_output_returns_23(self):
        p = run(["-o", "/nonexistent-dir-ccurl/out.bin", self.url("/hello")])
        self.assertEqual(p.returncode, 23)
        self.assertIn("(23)", err(p))

    def test_large_download_integrity(self):
        p = run([self.url("/large?kb=512")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(hashlib.sha256(p.stdout).hexdigest(),
                         hashlib.sha256(srv.large_payload(512)).hexdigest())

    # ---- auth -----------------------------------------------------------

    def test_basic_auth_success(self):
        p = run(["-u", "user:pass", self.url("/auth")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(out(p), "authorized: user\n")

    def test_basic_auth_url_userinfo(self):
        p = run([f"http://user:pass@127.0.0.1:{self.port}/auth"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(out(p), "authorized: user\n")

    def test_basic_auth_failure_with_fail_flag(self):
        p = run(["-f", "-u", "user:wrong", self.url("/auth")])
        self.assertEqual(p.returncode, 22)
        self.assertEqual(out(p), "")
        self.assertIn("(22)", err(p))
        p = run(["-u", "user:wrong", self.url("/auth")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "unauthorized\n")

    # ---- fail flags ------------------------------------------------------

    def test_fail_on_http_error(self):
        p = run(["-f", self.url("/status/404")])
        self.assertEqual(p.returncode, 22)
        self.assertEqual(out(p), "")
        self.assertIn("(22)", err(p))

    def test_fail_with_body(self):
        p = run(["--fail-with-body", self.url("/status/500")])
        self.assertEqual(p.returncode, 22)
        self.assertEqual(out(p), "status 500\n")

    def test_fail_ok_on_success(self):
        p = run(["-f", self.url("/hello")])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, srv.GREETING)

    # ---- silent / verbose / progress ------------------------------------

    def test_silent_suppresses_errors(self):
        p = run(["-s", "-f", self.url("/status/404")])
        self.assertEqual(p.returncode, 22)
        self.assertEqual(err(p), "")

    def test_show_error_reports_with_silent(self):
        p = run(["-sS", "-f", self.url("/status/404")])
        self.assertEqual(p.returncode, 22)
        self.assertIn("(22)", err(p))

    def test_verbose_trace(self):
        p = run(["-v", self.url("/hello")])
        self.assertEqual(p.returncode, 0)
        e = err(p)
        self.assertIn("Trying", e)
        self.assertIn("Connected to 127.0.0.1", e)
        self.assertIn("> GET /hello HTTP/1.1", e)
        self.assertIn("> Host: 127.0.0.1:%d" % self.port, e)
        self.assertIn("< HTTP/1.1 200 OK", e)
        self.assertIn("< Content-Length: 29", e)
        self.assertEqual(p.stdout, srv.GREETING)

    def test_no_progress_when_stderr_is_not_a_tty(self):
        p = run([self.url("/large?kb=8")])
        self.assertEqual(p.returncode, 0)
        self.assertNotIn("Total", err(p))

    def test_forced_progress_meter(self):
        p = run(["--progress", "-o", self.temp("prog.out"), self.url("/large?kb=64")])
        self.assertEqual(p.returncode, 0, err(p))
        e = err(p)
        self.assertIn("Total", e)
        self.assertIn("100", e)
        self.assertIn("64.0k", e)

    def test_progress_bar_mode(self):
        p = run(["-#", "-o", self.temp("bar.out"), self.url("/large?kb=16")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("100.0%", err(p))
        self.assertIn("[", err(p))

    def test_silent_suppresses_progress(self):
        p = run(["-s", "--progress", "-o", self.temp("silent.out"), self.url("/hello")])
        self.assertEqual(err(p), "")

    # ---- repeat / multiple urls -----------------------------------------

    def test_multiple_urls_sequential(self):
        p = run([self.url("/hello"), self.url("/hello")])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING * 2)

    def test_error_in_first_url_sets_exit_code(self):
        p = run(["-f", self.url("/status/404"), self.url("/hello")])
        self.assertEqual(p.returncode, 22)
        self.assertIn(srv.GREETING.decode(), out(p))

    # ---- library client ---------------------------------------------------

    def test_libclient_get(self):
        p = subprocess.run([LIBBIN, self.url("/hello")], capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr.decode())
        text = out(p)
        self.assertIn("HTTP/1.1 200 OK", text)
        self.assertIn("body: 29 bytes", text)
        self.assertIn("hello from ccurl test server", text)

    def test_libclient_post_follow_compressed(self):
        p = subprocess.run([LIBBIN, "-X", "POST", "-d", "lib=1", "-L", "--compressed",
                            self.url("/redirect-307")], capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr.decode())
        text = out(p)
        self.assertIn("200 OK", text)
        self.assertIn("method: POST", text)
        self.assertIn("body: lib=1", text)

    def test_libclient_error_exit_code(self):
        p = subprocess.run([LIBBIN, "-X", "GET", self.url("/slow?ms=10")], capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 0)
        p = subprocess.run([LIBBIN, "ftp://example.com/"], capture_output=True, timeout=30)
        self.assertEqual(p.returncode, 1)
        self.assertIn("(1)", p.stderr.decode())

    # ---- negative cases ---------------------------------------------------

    def test_bad_url_returns_3(self):
        p = run(["http://exa mple.com/"])
        self.assertEqual(p.returncode, 3)
        self.assertIn("(3)", err(p))

    def test_unsupported_scheme_returns_1(self):
        p = run(["ftp://example.com/file"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("(1)", err(p))

    def test_resolve_failure_returns_6(self):
        p = run(["http://nonexistent-host.invalid/"])
        self.assertEqual(p.returncode, 6)
        self.assertIn("(6)", err(p))

    def test_connection_refused_returns_7(self):
        p = run(["http://127.0.0.1:1/"])
        self.assertEqual(p.returncode, 7)
        self.assertIn("(7)", err(p))

    def test_max_time_timeout_returns_28(self):
        t0 = time.monotonic()
        p = run(["-m", "0.25", self.url("/slow?ms=1500")])
        elapsed = time.monotonic() - t0
        self.assertEqual(p.returncode, 28)
        self.assertIn("(28)", err(p))
        self.assertLess(elapsed, 1.2, "timeout should fire promptly")

    def test_connect_timeout_flag_parses(self):
        p = run(["--connect-timeout", "2", self.url("/hello")])
        self.assertEqual(p.returncode, 0)
        p = run(["--connect-timeout", "abc", self.url("/hello")])
        self.assertEqual(p.returncode, 48)

    def test_missing_data_file_returns_26(self):
        p = run(["-d", "@/nonexistent/file.txt", self.url("/echo")])
        self.assertEqual(p.returncode, 26)
        self.assertIn("(26)", err(p))

    def test_missing_upload_file_returns_26(self):
        p = run(["-T", "/nonexistent/file.txt", self.url("/echo")])
        self.assertEqual(p.returncode, 26)

    def test_invalid_form_spec(self):
        p = run(["-F", "no-equals-sign", self.url("/echo")])
        self.assertEqual(p.returncode, 48)
        self.assertIn("invalid form spec", err(p))

    def test_invalid_max_time_value(self):
        p = run(["-m", "soon", self.url("/hello")])
        self.assertEqual(p.returncode, 48)


class CcurlHTTPSTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.certdir = tempfile.mkdtemp(prefix="ccurl-cert-")
        cls.cert, cls.key = srv.make_self_signed_cert(cls.certdir)
        cls.server = srv.start_https_server(cls.cert, cls.key)
        cls.port = cls.server.server_address[1]
        cls.host = f"127.0.0.1:{cls.port}"
        cls.base = f"https://{cls.host}"

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        shutil.rmtree(cls.certdir, ignore_errors=True)

    def test_https_insecure(self):
        p = run(["-k", self.base + "/hello"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)

    def test_https_with_cacert_ip(self):
        p = run(["--cacert", self.cert, self.base + "/hello"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)

    def test_https_with_cacert_dns_name(self):
        p = run(["--cacert", self.cert, f"https://localhost:{self.port}/hello"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)

    def test_https_verify_failure_returns_60(self):
        p = run([self.base + "/hello"])
        self.assertEqual(p.returncode, 60)
        self.assertIn("(60)", err(p))

    def test_https_wrong_hostname_fails_verification(self):
        # The cert is issued for localhost / 127.0.0.1 — not for this name.
        p = run(["--cacert", self.cert, f"https://localhost.localdomain:{self.port}/hello"])
        self.assertIn(p.returncode, (6, 60), err(p))

    def test_https_missing_cacert_returns_77(self):
        p = run(["--cacert", "/nonexistent/ca.pem", self.base + "/hello"])
        self.assertEqual(p.returncode, 77)
        self.assertIn("(77)", err(p))

    def test_https_verbose_reports_tls_version(self):
        p = run(["-k", "-v", self.base + "/hello"])
        self.assertEqual(p.returncode, 0)
        e = err(p)
        self.assertIn("TLS connection using TLSv1.", e)
        self.assertIn("verify: NONE", e)
        p = run(["--cacert", self.cert, "-v", self.base + "/hello"])
        self.assertIn("verify: OK", err(p))

    def test_https_redirect_chain(self):
        p = run(["-k", "-L", self.base + "/redirect/2"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.GREETING)

    def test_https_compressed_and_chunked(self):
        p = run(["-k", "--compressed", self.base + "/gzip"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertEqual(p.stdout, srv.DATA_PAYLOAD)
        p = run(["-k", self.base + "/chunked"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(out(p), "first-chunk second-chunk third-chunk\n")

    def test_https_secure_cookie_jar(self):
        jar = os.path.join(self.certdir, "https-jar.txt")
        p = run(["-k", "-c", jar, self.base + "/cookies/secure"])
        self.assertEqual(p.returncode, 0, err(p))
        self.assertIn("tok\txyz", open(jar).read())
        p = run(["-k", "-b", jar, self.base + "/cookies/echo"])
        self.assertEqual(out(p), "tok=xyz\n")

    def test_https_keepalive_reuse(self):
        p = run(["-k", self.base + "/conn-id", self.base + "/conn-id"])
        self.assertEqual(p.returncode, 0, err(p))
        lines = out(p).split()
        self.assertEqual(len(lines), 2)
        self.assertEqual(lines[0], lines[1])

    def test_https_timeout(self):
        p = run(["-k", "-m", "0.25", self.base + "/slow?ms=1500"])
        self.assertEqual(p.returncode, 28)

    def test_https_upload_post(self):
        f = os.path.join(self.certdir, "up.txt")
        with open(f, "wb") as fh:
            fh.write(b"secure upload")
        p = run(["-k", "-k", "-T", f, self.base + "/echo"])
        self.assertEqual(p.returncode, 0, err(p))
        text = out(p)
        self.assertIn("method: PUT", text)
        self.assertIn("body: secure upload", text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
