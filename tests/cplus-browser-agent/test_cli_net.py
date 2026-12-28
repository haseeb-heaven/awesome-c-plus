"""End-to-end tests for cplus-browser-agent Wave 1 W1-9: net + CLI.

Two layers, all on loopback (zero external network):

  1. The built CLI binary (`apps/cplus-browser-agent/bin/cplus-browser-agent`)
     is checked for the option grammar surfaced by cb_cli.hp: help/version,
     validation ranges, aliases, usage errors and exit codes, output/`{n}` and
     cookie-jar rules.
  2. A small C+ probe compiled from the project's `src/base` + `src/net`
     modules exercises the HTTP/1.1 client against an in-process loopback
     server: headers/UA/language, gzip/deflate/brotli, chunked bodies,
     redirects, POST, cookies (-b, cookie files, Set-Cookie, JSON jar),
     timeouts, status codes, file:// fetches and self-signed TLS with
     --insecure.
"""
from __future__ import annotations

import base64
import functools
import gzip
import http.server
import json
import os
import shutil
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zlib
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
BIN = APP / "bin" / "cplus-browser-agent"
NET_SOURCES = [
    SRC / "base" / "cb_base.cp",
    SRC / "net" / "cb_net_url.cp",
    SRC / "net" / "cb_net_cookie.cp",
    SRC / "net" / "cb_net_decode.cp",
    SRC / "net" / "cb_net_http.cp",
]
PAYLOAD = b"hello cplus-browser-agent\n" * 3

HAVE_BROTLI_CLI = shutil.which("brotli") is not None


def _cplus() -> str:
    env = os.environ.get("CPLUS")
    if env:
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.is_file():
        return str(sdk)
    found = shutil.which("c+")
    if found:
        return found
    pytest.skip("C+ compiler not found (set CPLUS or install c+ 0.4.0-alpha)")


def _pkg_flags() -> tuple[list[str], bool]:
    flags: list[str] = []
    have_brotli = False
    if shutil.which("pkg-config"):
        for pkg, macro in (("openssl", None), ("zlib", None), ("libbrotlidec", "brotli")):
            probe = subprocess.run(
                ["pkg-config", "--exists", pkg], capture_output=True, text=True
            )
            if probe.returncode != 0:
                continue
            out = subprocess.run(
                ["pkg-config", "--cflags", "--libs", pkg], capture_output=True, text=True
            )
            flags.extend(out.stdout.split())
            if macro == "brotli":
                have_brotli = True
    else:
        flags.extend(["-lssl", "-lcrypto", "-lz"])
    return flags, have_brotli


@pytest.fixture(scope="session")
def binary() -> Path:
    newest = max(
        (p.stat().st_mtime for p in SRC.rglob("*") if p.is_file()),
        default=0.0,
    )
    build_sh = APP / "build.sh"
    newest = max(newest, build_sh.stat().st_mtime)
    if (not BIN.is_file()) or newest > BIN.stat().st_mtime:
        env = dict(os.environ)
        env["PATH"] = str(Path(_cplus()).parent) + os.pathsep + env.get("PATH", "")
        proc = subprocess.run(
            ["bash", str(build_sh), "--debug"],
            cwd=str(APP),
            capture_output=True,
            text=True,
            env=env,
            timeout=900,
        )
        assert proc.returncode == 0, proc.stdout[-2000:] + proc.stderr[-2000:]
    assert BIN.is_file() and os.access(BIN, os.X_OK)
    return BIN


def run_cli(binary: Path, *args: str, timeout: int = 30) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(binary), *args], capture_output=True, text=True, timeout=timeout
    )


# ---------------------------------------------------------------------------
# CLI grammar
# ---------------------------------------------------------------------------


def test_cli_version_and_help(binary: Path) -> None:
    for args in (("version",), ("--version",), ("-V",)):
        proc = run_cli(binary, *args)
        assert proc.returncode == 0
        assert proc.stdout.strip() == "cplus-browser-agent 0.1.0"
    for args in (("help",), ("--help",), ("-h",)):
        proc = run_cli(binary, *args)
        assert proc.returncode == 0
        text = proc.stdout
        for word in (
            "Usage: cplus-browser-agent",
            "html",
            "text",
            "links",
            "metadata",
            "markdown",
            "extract",
            "tables",
            "screenshot",
            "doctor",
            "--selector",
            "--html",
            "--cookie-jar",
            "--timings",
            "--insecure",
            "--timeout",
            "--no-javascript",
            "{n}",
        ):
            assert word in text, word


def test_cli_no_args_prints_help(binary: Path) -> None:
    proc = run_cli(binary)
    assert proc.returncode == 0
    assert "cplus-browser-agent COMMAND" in proc.stdout


def test_cli_selftest_includes_net_checks(binary: Path) -> None:
    proc = run_cli(binary, "selftest")
    assert proc.returncode == 0, proc.stderr
    assert "selftest:" in proc.stdout
    assert "0 failed" in proc.stdout


def test_cli_unknown_command_and_flag(binary: Path) -> None:
    proc = run_cli(binary, "definitely-not-a-command")
    assert proc.returncode == 2
    assert "unknown command" in proc.stderr
    proc = run_cli(binary, "text", "--bogus")
    assert proc.returncode == 2
    assert "unexpected argument" in proc.stderr


@pytest.mark.parametrize(
    "argv",
    [
        ("text", "--html", "x", "--viewport", "640"),
        ("text", "--html", "x", "--viewport", "640x480", "--width", "100"),
        ("text", "--html", "x", "--width", "abc"),
        ("text", "--html", "x", "--height", "0"),
        ("text", "--html", "x", "--concurrency", "0"),
        ("text", "--html", "x", "--concurrency", "65"),
        ("text", "--html", "x", "--quality", "0"),
        ("text", "--html", "x", "--quality", "101"),
        ("text", "--html", "x", "--scale", "0"),
        ("text", "--html", "x", "--scale", "9"),
        ("text", "--html", "x", "--timeout", "0"),
        ("text", "--html", "x", "--clock-ms", "nope"),
        ("text", "--html", "x", "--output"),
    ],
)
def test_cli_rejects_bad_option_values(binary: Path, argv: tuple[str, ...]) -> None:
    proc = run_cli(binary, *argv)
    assert proc.returncode == 2
    assert proc.stderr.strip()


def test_cli_requires_url_or_html(binary: Path) -> None:
    proc = run_cli(binary, "text")
    assert proc.returncode == 2
    assert '"url" or "html" is needed' in proc.stderr


def test_cli_multiple_urls_need_output_template(binary: Path) -> None:
    proc = run_cli(binary, "text", "--html", "x", "-o", "/tmp/out.txt", "http://a.test/", "http://b.test/")
    assert proc.returncode == 2
    assert "use {n} in --output for multiple URLs" in proc.stderr


def test_cli_cookie_jar_conflict(binary: Path) -> None:
    proc = run_cli(binary, "text", "--html", "x", "-o", "/tmp/same.out", "--cookie-jar", "/tmp/same.out", "http://a.test/")
    assert proc.returncode == 2
    assert "separate cookie jar path" in proc.stderr
    proc = run_cli(binary, "text", "--html", "x", "--cookie-jar", "/tmp/j.json", "http://a.test/", "http://b.test/")
    assert proc.returncode == 2
    assert "separate cookie jar path" in proc.stderr


@pytest.mark.parametrize(
    "opts",
    [
        ["--no-js"],
        ["--no-javascript"],
        ["--timeout-ms", "2500"],
        ["--wait-selector", "#main"],
        ["--viewport", "800x600", "--scale", "2", "--full-page", "--transparent"],
        ["-H", "X-A: 1", "-H", "X-B: 2", "-b", "a=1", "-A", "custom-ua/1"],
        ["--language", "en-US", "--insecure", "--format", "png", "--quality", "70"],
        ["--spec", '{"title":"h1"}', "--selector", "body", "--main-only"],
        ["--json", "--timings"],
        ["--paper", "A4", "--margin", "10pt", "--landscape", "--print-background"],
        ["--delay-ms", "0", "--advance-ms", "10", "--settle-ms", "20"],
        ["--block", "image", "--block", "script", "--dark"],
        ["--sync", "--seed", "abc", "--timezone", "UTC", "--clock-ms", "0"],
        ["--outputs", "html,text", "--actions", "[]", "--script", "1+1"],
    ],
)
def test_cli_accepts_documented_flag_surface(binary: Path, opts: list[str]) -> None:
    proc = run_cli(binary, "text", "--html", "<p>hi</p>", *opts)
    # Either implemented (0) or an honest Wave 1 pending message (1) — never a usage error.
    assert proc.returncode in (0, 1), proc.stderr
    assert "unexpected argument" not in proc.stderr
    assert "invalid value" not in proc.stderr


def test_cli_json_error_envelope_is_valid_json(binary: Path) -> None:
    proc = run_cli(binary, "text", "--json", "--html", "<p>hi</p>")
    data = json.loads(proc.stdout)
    if proc.returncode == 0:
        assert data["request_id"] == "1"
        assert "content" in data
    else:
        assert proc.returncode == 1
        assert data["error"]["code"]
        assert "Wave 1" in data["error"]["message"]
        assert data["request_id"] == "1"


def test_cli_extract_positional_spec_fallback(binary: Path) -> None:
    proc = run_cli(binary, "extract", "--html", "<h1>Hi</h1>", "http://x.test/", '{"title":"h1"}')
    assert proc.returncode in (0, 1)
    assert "needs --spec" not in proc.stderr


def test_cli_doctor_reports_net(binary: Path) -> None:
    proc = run_cli(binary, "doctor")
    assert proc.returncode == 0
    assert "net: HTTP/1.1 over OpenSSL" in proc.stdout
    assert "gzip/deflate" in proc.stdout
    assert "context-dot-dev/blood-browser v0.1.1" in proc.stdout


# ---------------------------------------------------------------------------
# Net probe
# ---------------------------------------------------------------------------

PROBE_TEMPLATE = r'''/* net probe compiled by test_cli_net.py */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include "@@INC@@/cb_base.hp"
#include "@@INC@@/cb_net.hp"

int main(int argc, char **argv) {
    CbHttpOpts opts;
    CbHttpResponse resp;
    CbCookieJar jar;
    char err[256];
    const char *headers[64];
    uint32_t hn = 0;
    const char * CPLUS_NULLABLE url = NULL;
    const char * CPLUS_NULLABLE cookie_file = NULL;
    const char * CPLUS_NULLABLE jar_out = NULL;
    const char * CPLUS_NULLABLE post_body = NULL;
    int i;
    CbNetError rc;
    if (argc < 3 || strcmp(argv[1], "fetch") != 0) {
        fprintf(stderr, "usage: netprobe fetch URL [options]\n");
        return 2;
    }
    url = argv[2];
    cb_http_opts_init(&opts);
    cb_cookie_jar_init(&jar);
    for (i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--insecure") == 0) opts.insecure = 1;
        else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) opts.timeout_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "--ua") == 0 && i + 1 < argc) opts.user_agent = argv[++i];
        else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) opts.accept_language = argv[++i];
        else if (strcmp(argv[i], "--header") == 0 && i + 1 < argc) headers[hn++] = argv[++i];
        else if (strcmp(argv[i], "--cookie") == 0 && i + 1 < argc) cb_cookie_jar_add_pair(&jar, argv[++i]);
        else if (strcmp(argv[i], "--cookie-file") == 0 && i + 1 < argc) cookie_file = argv[++i];
        else if (strcmp(argv[i], "--jar-out") == 0 && i + 1 < argc) jar_out = argv[++i];
        else if (strcmp(argv[i], "--post") == 0 && i + 1 < argc) post_body = argv[++i];
        else if (strcmp(argv[i], "--no-redirect") == 0) opts.follow_redirects = 0;
    }
    opts.headers = headers;
    opts.header_count = hn;
    if (post_body) { opts.method = "POST"; opts.body = post_body; opts.body_len = strlen(post_body); }
    if (cookie_file) {
        rc = cb_cookie_jar_load_file(&jar, cookie_file);
        printf("cookie_file_rc=%d\n", (int)rc);
    }
    memset(&resp, 0, sizeof(resp));
    rc = cb_http_fetch(url, &opts, &jar, &resp, err, sizeof(err));
    printf("rc=%d\n", (int)rc);
    if (err[0]) printf("err=%s\n", err);
    if (rc == CB_NET_OK) {
        printf("status=%d\nfinal=%s\ncontent_type=%s\nbody_len=%zu\nheaders=%u\n", resp.status,
               resp.final_url ? resp.final_url : "", resp.content_type ? resp.content_type : "",
               resp.body_len, (unsigned)resp.header_count);
        printf("---BODY---\n");
        if (resp.body_len > 0 && resp.body) {
            size_t w = fwrite(resp.body, 1, resp.body_len, stdout);
            (void)w;
        }
        printf("\n---END---\n");
        cb_http_response_drop(&resp);
    }
    printf("jar_count=%u\n", (unsigned)jar.count);
    if (jar_out) {
        rc = cb_cookie_jar_save_file(&jar, jar_out, 1);
        printf("jar_save_rc=%d\n", (int)rc);
    }
    cb_cookie_jar_drop(&jar);
    return rc == CB_NET_OK ? 0 : 1;
}
'''


@pytest.fixture(scope="session")
def netprobe(tmp_path_factory: pytest.TempPathFactory) -> Path:
    tmpdir = tmp_path_factory.mktemp("netprobe")
    src = tmpdir / "netprobe.cp"
    src.write_text(PROBE_TEMPLATE.replace("@@INC@@", str(SRC / "include")), encoding="utf-8")
    exe = tmpdir / "netprobe"
    flags, have_brotli = _pkg_flags()
    cplus = Path(_cplus())
    sdk_lib = cplus.resolve().parent.parent / "lib"
    runtime = sdk_lib / "libcplus_runtime.a"
    safecrt = sdk_lib / "libcplus_safecrt.a"
    assert runtime.is_file(), f"missing C+ runtime archive: {runtime}"
    objdir = tmpdir / "obj"
    objdir.mkdir()
    sources = [*NET_SOURCES, src]
    common = ["--default", "--no-werror", "--sanitize=none", "-I", str(SRC / "include")]
    if have_brotli:
        common.append("-DCB_HAVE_BROTLI")
    common += flags

    from concurrent.futures import ThreadPoolExecutor

    def compile_one(s: Path) -> tuple[str, subprocess.CompletedProcess]:
        out = objdir / (s.stem + ".o")
        proc = subprocess.run(
            [str(cplus), "-c", str(s), *common, "-o", str(out)],
            capture_output=True,
            text=True,
            timeout=600,
        )
        return s.name, proc

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(compile_one, sources))
    for name, proc in results:
        assert proc.returncode == 0, f"{name} failed:\n{proc.stdout[-1500:]}\n{proc.stderr[-3000:]}"
    linker = shutil.which("clang") or shutil.which("cc")
    assert linker, "no C compiler available to link the net probe"
    link_cmd = [linker, *[str(objdir / (s.stem + ".o")) for s in sources], str(runtime)]
    if safecrt.is_file():
        link_cmd.append(str(safecrt))
    link_cmd += [*flags, "-lm", "-o", str(exe)]
    link = subprocess.run(link_cmd, capture_output=True, text=True, timeout=120)
    assert link.returncode == 0, link.stdout[-1500:] + link.stderr[-3000:]
    return exe


def run_probe(probe: Path, *args: str, timeout: int = 20) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(probe), "fetch", *args], capture_output=True, text=True, timeout=timeout
    )
    out = proc.stdout
    fields: dict = {}
    body = ""
    head, sep, rest = out.partition("---BODY---\n")
    for line in head.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            fields[k] = v
    if sep:
        body, _, _ = rest.partition("\n---END---")
        fields["body"] = body
    for line in rest.splitlines():
        if line.startswith("jar_count=") or line.startswith("jar_save_rc="):
            k, v = line.split("=", 1)
            fields[k] = v
    fields["exit"] = proc.returncode
    net_rc = int(fields["rc"]) if "rc" in fields else proc.returncode
    return net_rc, fields


class _LoopbackHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args) -> None:  # noqa: D401 - silence
        pass

    def _send(self, code: int, body: bytes, headers: dict | None = None) -> None:
        self.send_response(code)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _echo(self, extra: dict | None = None) -> None:
        parsed = urllib.parse.urlparse(self.path)
        payload = {
            "path": self.path,
            "method": self.command,
            "headers": {k.lower(): v for k, v in self.headers.items()},
        }
        if self.command == "POST":
            n = int(self.headers.get("Content-Length", "0"))
            payload["body"] = self.rfile.read(n).decode("utf-8", "replace")
        payload.update(extra or {})
        self._send(200, json.dumps(payload).encode(), {"Content-Type": "application/json"})

    def do_GET(self) -> None:
        path = urllib.parse.urlparse(self.path).path
        if path.startswith("/echo") or path.startswith("/sub/echo"):
            self._echo()
        elif path == "/gzip":
            self._send(200, gzip.compress(PAYLOAD), {"Content-Encoding": "gzip"})
        elif path == "/deflate":
            self._send(200, zlib.compress(PAYLOAD), {"Content-Encoding": "deflate"})
        elif path == "/br":
            if not HAVE_BROTLI_CLI:
                self._send(501, b"no brotli")
                return
            body = subprocess.run(
                ["brotli", "-c"], input=PAYLOAD, capture_output=True, check=True
            ).stdout
            self._send(200, body, {"Content-Encoding": "br"})
        elif path == "/chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for part in (b"abc", b"defgh", b"ij"):
                self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
            self.wfile.write(b"0\r\n\r\n")
        elif path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "echo?from=redirect")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/redirect-chain":
            self.send_response(301)
            self.send_header("Location", "/redirect")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/loop":
            self.send_response(302)
            self.send_header("Location", "/loop")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/setcookie":
            self.send_response(302)
            self.send_header("Set-Cookie", "sess=abc123; Path=/; HttpOnly")
            self.send_header("Location", "/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/setcookie-sub":
            self.send_response(302)
            self.send_header("Set-Cookie", "sub=xyz; Path=/sub")
            self.send_header("Location", "/sub/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/setcookie-secure":
            self._send(200, b"ok", {"Set-Cookie": "sec=1; Secure; Path=/"})
        elif path == "/setcookie-expired":
            self._send(200, b"ok", {"Set-Cookie": "old=1; Max-Age=0; Path=/"})
        elif path == "/setcookie-domain":
            self.send_response(302)
            self.send_header("Set-Cookie", "dom=1; Domain=example.invalid; Path=/")
            self.send_header("Location", "/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/slow":
            time.sleep(1.5)
            self._send(200, b"late")
        elif path == "/status404":
            self._send(404, b"missing page", {"Content-Type": "text/html"})
        elif path == "/text":
            self._send(200, b"hello", {"Content-Type": "text/plain; charset=utf-8"})
        else:
            self._send(404, b"not found")

    def do_POST(self) -> None:
        path = urllib.parse.urlparse(self.path).path
        if path == "/post-redirect":
            n = int(self.headers.get("Content-Length", "0"))
            self.rfile.read(n)
            self.send_response(303)
            self.send_header("Location", "/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self._echo()


class _ThreadingHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


@pytest.fixture(scope="session")
def http_base() -> str:
    srv = _ThreadingHTTPServer(("127.0.0.1", 0), _LoopbackHandler)
    port = srv.server_address[1]
    thread = threading.Thread(target=srv.serve_forever, daemon=True)
    thread.start()
    yield f"http://127.0.0.1:{port}"
    srv.shutdown()
    srv.server_close()


def test_net_get_headers_ua_language(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(
        netprobe,
        f"{http_base}/echo",
        "--header",
        "X-One: alpha",
        "--header",
        "X-Two: beta",
        "--ua",
        "probe-ua/1.0",
        "--lang",
        "en-GB",
    )
    assert rc == 0, f
    assert f["status"] == "200"
    assert f["content_type"] == "application/json"
    data = json.loads(f["body"])
    h = data["headers"]
    assert h["x-one"] == "alpha"
    assert h["x-two"] == "beta"
    assert h["user-agent"] == "probe-ua/1.0"
    assert h["accept-language"] == "en-GB"
    assert h["accept-encoding"] == "gzip, deflate, br"


def test_net_default_user_agent(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/echo")
    assert rc == 0
    data = json.loads(f["body"])
    assert data["headers"]["user-agent"] == "cplus-browser-agent/0.1.0"


def test_net_gzip_deflate_decode(netprobe: Path, http_base: str) -> None:
    for path in ("/gzip", "/deflate"):
        rc, f = run_probe(netprobe, f"{http_base}{path}")
        assert rc == 0, (path, f)
        assert f["body"] == PAYLOAD.decode()


@pytest.mark.skipif(not HAVE_BROTLI_CLI, reason="brotli CLI needed to make a br fixture")
def test_net_brotli_decode(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/br")
    assert rc == 0, f
    assert f["body"] == PAYLOAD.decode()


def test_net_chunked_decode(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/chunked")
    assert rc == 0, f
    assert f["body"] == "abcdefghij"


def test_net_follows_relative_redirects(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/redirect-chain")
    assert rc == 0, f
    assert f["status"] == "200"
    data = json.loads(f["body"])
    assert data["path"] == "/echo?from=redirect"
    assert f["final"] == f"{http_base}/echo?from=redirect"


def test_net_no_redirect_option(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/redirect", "--no-redirect")
    assert rc == 0, f
    assert f["status"] == "302"


def test_net_redirect_loop_fails(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/loop")
    assert rc == 8
    assert f["rc"] == "8"
    assert "too many redirects" in f["err"]


def test_net_post_body_and_redirect_303(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--post", "x=1&y=2")
    assert rc == 0
    data = json.loads(f["body"])
    assert data["method"] == "POST"
    assert data["body"] == "x=1&y=2"
    assert data["headers"]["content-type"] == "application/x-www-form-urlencoded"
    assert data["headers"]["content-length"] == "7"
    rc, f = run_probe(netprobe, f"{http_base}/post-redirect", "--post", "a=b")
    assert rc == 0
    assert json.loads(f["body"])["method"] == "GET"


def test_net_setcookie_jar_and_reload(netprobe: Path, http_base: str, tmp_path: Path) -> None:
    jar = tmp_path / "jar.json"
    rc, f = run_probe(netprobe, f"{http_base}/setcookie", "--jar-out", str(jar))
    assert rc == 0, f
    data = json.loads(f["body"])
    assert data["headers"]["cookie"] == "sess=abc123"
    assert f["jar_save_rc"] == "0"
    saved = json.loads(jar.read_text(encoding="utf-8"))
    assert isinstance(saved, list)
    assert saved[0]["name"] == "sess"
    assert saved[0]["value"] == "abc123"
    assert saved[0]["http_only"] is True
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(jar))
    assert rc == 0
    assert json.loads(f["body"])["headers"]["cookie"] == "sess=abc123"


def test_net_cookie_cli_pairs(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie", "a=1; b=2")
    assert rc == 0
    assert json.loads(f["body"])["headers"]["cookie"] == "a=1; b=2"


def test_net_cookie_file_formats(netprobe: Path, http_base: str, tmp_path: Path) -> None:
    name_value = tmp_path / "cookies.txt"
    name_value.write_text("x=one\ny=two\n", encoding="utf-8")
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(name_value))
    assert rc == 0
    cookie = json.loads(f["body"])["headers"]["cookie"]
    assert "x=one" in cookie and "y=two" in cookie

    netscape = tmp_path / "netscape.txt"
    netscape.write_text(
        "# Netscape HTTP Cookie File\n"
        "127.0.0.1\tFALSE\t/\tFALSE\t0\tn1\tv1\n"
        "#HttpOnly_127.0.0.1\tFALSE\t/\tFALSE\t0\tn2\tv2\n",
        encoding="utf-8",
    )
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(netscape))
    assert rc == 0
    cookie = json.loads(f["body"])["headers"]["cookie"]
    assert "n1=v1" in cookie and "n2=v2" in cookie

    json_map = tmp_path / "cookies.json"
    json_map.write_text(json.dumps({"j1": "a", "j2": "b"}), encoding="utf-8")
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(json_map))
    assert rc == 0
    cookie = json.loads(f["body"])["headers"]["cookie"]
    assert "j1=a" in cookie and "j2=b" in cookie


def test_net_cookie_path_secure_domain_rules(netprobe: Path, http_base: str, tmp_path: Path) -> None:
    jar = tmp_path / "jar.json"
    rc, f = run_probe(netprobe, f"{http_base}/setcookie-sub", "--jar-out", str(jar))
    assert rc == 0
    data = json.loads(f["body"])
    assert data["path"] == "/sub/echo"
    assert data["headers"]["cookie"] == "sub=xyz"
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(jar))
    assert rc == 0
    assert "cookie" not in json.loads(f["body"])["headers"]

    jar2 = tmp_path / "jar2.json"
    rc, f = run_probe(netprobe, f"{http_base}/setcookie-secure", "--jar-out", str(jar2))
    assert rc == 0
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(jar2))
    assert rc == 0
    assert "cookie" not in json.loads(f["body"])["headers"]

    jar3 = tmp_path / "jar3.json"
    rc, f = run_probe(netprobe, f"{http_base}/setcookie-expired", "--jar-out", str(jar3))
    assert rc == 0
    rc, f = run_probe(netprobe, f"{http_base}/echo", "--cookie-file", str(jar3))
    assert rc == 0
    assert "cookie" not in json.loads(f["body"])["headers"]

    jar4 = tmp_path / "jar4.json"
    rc, f = run_probe(netprobe, f"{http_base}/setcookie-domain", "--jar-out", str(jar4))
    assert rc == 0
    assert "cookie" not in json.loads(f["body"])["headers"]


def test_net_timeout(netprobe: Path, http_base: str) -> None:
    t0 = time.monotonic()
    rc, f = run_probe(netprobe, f"{http_base}/slow", "--timeout", "300")
    elapsed = time.monotonic() - t0
    assert rc == 7, f
    assert f["rc"] == "7"
    assert "timeout" in f["err"]
    assert elapsed < 1.4


def test_net_status_and_content_type(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, f"{http_base}/status404")
    assert rc == 0
    assert f["status"] == "404"
    assert f["content_type"] == "text/html"
    assert f["body"] == "missing page"
    rc, f = run_probe(netprobe, f"{http_base}/text")
    assert rc == 0
    assert f["content_type"] == "text/plain; charset=utf-8"
    assert f["body"] == "hello"


def test_net_bad_dns_and_bad_url(netprobe: Path, http_base: str) -> None:
    rc, f = run_probe(netprobe, "http://127.0.0.1:1/")
    assert rc in (3, 7), f
    rc, f = run_probe(netprobe, "not a url at all")
    assert rc in (1, 2)
    proc = subprocess.run(
        [str(netprobe), "fetch"], capture_output=True, text=True, timeout=10
    )
    assert proc.returncode == 2


def test_net_file_fetch(netprobe: Path, tmp_path: Path) -> None:
    html_file = tmp_path / "page.html"
    html_file.write_text("<h1>local</h1>", encoding="utf-8")
    rc, f = run_probe(netprobe, f"file://{html_file}")
    assert rc == 0, f
    assert f["status"] == "200"
    assert f["content_type"] == "text/html; charset=utf-8"
    assert f["body"] == "<h1>local</h1>"
    rc, f = run_probe(netprobe, str(html_file))
    assert rc == 0, f
    assert f["body"] == "<h1>local</h1>"
    rc, f = run_probe(netprobe, str(tmp_path / "missing.html"))
    assert rc != 0


def _make_cert(tmp_path: Path) -> tuple[Path, Path] | None:
    openssl = shutil.which("openssl")
    if not openssl:
        return None
    cert = tmp_path / "cert.pem"
    key = tmp_path / "key.pem"
    proc = subprocess.run(
        [
            openssl,
            "req",
            "-x509",
            "-newkey",
            "rsa:2048",
            "-nodes",
            "-keyout",
            str(key),
            "-out",
            str(cert),
            "-days",
            "1",
            "-subj",
            "/CN=127.0.0.1",
        ],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        return None
    return cert, key


def test_net_tls_insecure_and_verify(netprobe: Path, tmp_path: Path) -> None:
    certs = _make_cert(tmp_path)
    if not certs:
        pytest.skip("openssl CLI unavailable to create a self-signed certificate")
    cert, key = certs

    class TlsHandler(_LoopbackHandler):
        def do_GET(self) -> None:
            if urllib.parse.urlparse(self.path).path == "/echo":
                self._echo()
            else:
                self._send(200, b"secure hello", {"Content-Type": "text/plain"})

    class TlsServer(_ThreadingHTTPServer):
        pass

    srv = TlsServer(("127.0.0.1", 0), TlsHandler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(certfile=str(cert), keyfile=str(key))
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    port = srv.server_address[1]
    thread = threading.Thread(target=srv.serve_forever, daemon=True)
    thread.start()
    try:
        url = f"https://127.0.0.1:{port}/echo"
        rc, f = run_probe(netprobe, url)
        assert rc == 4, f
        assert "TLS" in f["err"] or "tls" in f["err"].lower()
        rc, f = run_probe(netprobe, url, "--insecure")
        assert rc == 0, f
        assert f["status"] == "200"
        assert json.loads(f["body"])["path"] == "/echo"
    finally:
        srv.shutdown()
        srv.server_close()
