#!/usr/bin/env python3
"""Wave 0 scaffold checks for cplus-browser (the C+ port of Falco).

Covers the CLI contract of the stub (--version, --help, --selftest, exit
codes), the frozen fc_*.hp contract headers, and the golden PNG corpus
captured from the upstream Falco binary.  Zero external network: fixtures are
static files and the golden capture tool only ever binds 127.0.0.1.

Run: python3 -m pytest tests/cplus-browser
"""
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
DIST = os.path.join(APP, "dist", "cplus-browser-macos-arm64")
FIX = os.path.join(HERE, "fixtures")
PAGES = os.path.join(FIX, "pages")
GOLDEN = os.path.join(FIX, "golden")
MANIFEST = os.path.join(GOLDEN, "manifest.json")



def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args):
    ensure_built()
    return subprocess.run([BIN, *args], capture_output=True, text=True)


def _headers():
    return sorted(f for f in os.listdir(os.path.join(APP, "src", "include"))
                  if f.endswith(".hp"))


# ---------------------------------------------------------------- CLI ----

def test_version():
    p = run_cli("--version")
    assert p.returncode == 0
    assert p.stdout.startswith("cplus-browser 0.1.0")
    assert "Falco" in p.stdout
    p2 = run_cli("-V")
    assert p2.returncode == 0 and p2.stdout == p.stdout


def test_help_lists_commands_and_options():
    p = run_cli("--help")
    assert p.returncode == 0
    for word in ("render", "open", "--selftest", "--version", "--help",
                 "--out", "--width", "--height", "--bg", "--css"):
        assert word in p.stdout, word


def test_no_args_prints_help():
    p = run_cli()
    assert p.returncode == 0
    assert "USAGE" in p.stdout


def test_selftest_passes():
    p = run_cli("--selftest")
    assert p.returncode == 0, p.stderr
    assert "fc_base: PASS (0 failures)" in p.stderr
    assert "selftest: PASS" in p.stderr
    assert "fc_dom" in p.stderr
    assert "fc_js        implemented" in p.stderr


def test_render_missing_input_exits_2():
    p = run_cli("render", "/nonexistent/page.html", "-o", "/tmp/never.png")
    assert p.returncode == 2
    assert "failed to read" in p.stderr
    assert "/nonexistent/page.html" in p.stderr


def test_open_missing_input_is_input_error_when_window_wired():
    p = run_cli("open", "page.html")
    wired = run_cli("--selftest", "--module", "window").returncode == 0
    if wired:
        assert p.returncode == 2
        assert "failed to read" in p.stderr
    else:
        assert p.returncode == 4
        assert "Wave 2" in p.stderr


def test_invalid_usage_exits_1():
    p = run_cli("--bogus")
    assert p.returncode == 1
    assert "invalid arguments" in p.stderr
    p2 = run_cli("render")
    assert p2.returncode == 1
    p3 = run_cli("render", "x.html", "--width", "abc")
    assert p3.returncode == 1


def test_default_render_subcommand_and_options_parse():
    missing = run_cli("/nonexistent/hello.html", "--width", "640", "--height", "480",
                      "--bg", "0x112233", "-o", "out.png")
    assert missing.returncode == 2
    td = tempfile.mkdtemp(prefix="cplus-browser-scaffold-")
    try:
        out = os.path.join(td, "out.png")
        p = run_cli(os.path.join(PAGES, "hello.html"), "--width", "640", "--height", "480",
                    "--bg", "0x112233", "-o", out)
        assert p.returncode == 0, p.stderr
        assert "640x480" in p.stderr
        assert out in p.stderr
        with open(out, "rb") as fh:
            head = fh.read(24)
        assert head[:8] == b"\x89PNG\r\n\x1a\n"
        assert struct.unpack(">II", head[16:24]) == (640, 480)
    finally:
        shutil.rmtree(td, ignore_errors=True)


def test_dist_binary_matches_bin():
    if sys.platform != "darwin" or os.uname().machine != "arm64":
        pytest.skip("dist/cplus-browser-macos-arm64 is the committed macOS arm64 release binary")
    ensure_built()
    assert os.path.exists(DIST), "dist release binary missing"
    with open(BIN, "rb") as a, open(DIST, "rb") as b:
        assert hashlib.sha256(a.read()).digest() == hashlib.sha256(b.read()).digest()


# ------------------------------------------------------------ headers ----

def test_contract_headers_exist_and_are_guarded():
    names = _headers()
    assert len(names) == 23, names
    for wave1 in ("fc_base.hp", "fc_cli.hp", "fc_dom.hp", "fc_html.hp",
                  "fc_css.hp", "fc_style.hp", "fc_layout.hp", "fc_canvas.hp",
                  "fc_fonts.hp", "fc_png.hp", "fc_paint.hp", "fc_svg.hp",
                  "fc_image.hp", "fc_net.hp"):
        assert wave1 in names, wave1
    for wave2 in ("fc_js.hp", "fc_bindings.hp", "fc_window.hp", "fc_forms.hp",
                  "fc_wasm.hp", "fc_webapi.hp", "fc_webruntime.hp",
                  "fc_security.hp", "fc_media.hp"):
        assert wave2 in names, wave2
    for name in names:
        with open(os.path.join(APP, "src", "include", name)) as fh:
            text = fh.read()
        guard = name.upper().replace(".", "_")
        assert f"#ifndef {guard}" in text, name
        assert f"#define {guard}" in text, name
        assert f"#endif" in text, name


def test_all_headers_compile_together():
    """Every frozen header must be self-contained and include-clean."""
    ensure_built()
    cplus = os.environ.get("CPLUS")
    if not cplus:
        cand = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+")
        cplus = cand if os.path.isfile(cand) else shutil.which("c+")
    assert cplus and os.path.isfile(cplus), "c+ 0.4.0-alpha compiler not found"
    includes = "\n".join(f'#include "include/{h}"' for h in _headers())
    probe = f"""#include <stdio.h>
{includes}
int main(void) {{ puts("headers-ok"); return 0; }}
"""
    # c+ resolves quoted includes relative to the including source file, so
    # the probe must live under apps/cplus-browser/src (cleaned up afterwards).
    td = tempfile.mkdtemp(prefix="_headers_probe_", dir=os.path.join(APP, "src"))
    try:
        src = os.path.join(td, "probe.cp")
        out = os.path.join(td, "probe")
        with open(src, "w") as fh:
            fh.write(probe.replace('"include/', '"../include/'))
        env = dict(os.environ)
        env["CPLUS"] = cplus
        p = subprocess.run(
            [cplus, "--no-werror", "--sanitize=none", src, "-o", out],
            capture_output=True, text=True, env=env)
        assert p.returncode == 0, p.stderr[-3000:]
        r = subprocess.run([out], capture_output=True, text=True)
        assert r.returncode == 0 and r.stdout.strip() == "headers-ok"
    finally:
        shutil.rmtree(td, ignore_errors=True)


def test_base_and_cli_are_the_wave0_and_w1_10_sources():
    """Wave 0 ships fc_base + main; W1-10 adds src/cli/fc_cli.cp."""
    src = os.path.join(APP, "src")
    cp_files = []
    for dirpath, _dirs, files in os.walk(src):
        cp_files.extend(os.path.relpath(os.path.join(dirpath, f), src)
                        for f in files if f.endswith(".cp"))
    assert "base/fc_base.cp" in cp_files and "main.cp" in cp_files, cp_files
    assert "cli/fc_cli.cp" in cp_files, cp_files
    for wave2 in ("wasm/",
                  "webapi/", "webruntime/", "security/", "media/"):
        assert not any(f.startswith(wave2) for f in cp_files), (wave2, cp_files)


# ------------------------------------------------------------- goldens ----

def _png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    assert head[:8] == b"\x89PNG\r\n\x1a\n", path
    return struct.unpack(">II", head[16:24])


def test_golden_manifest_pins_upstream():
    with open(MANIFEST) as fh:
        m = json.load(fh)
    up = m["upstream"]
    assert up["repo"] == "https://github.com/poxk/Falco"
    assert up["tag"] == "v1.0.0"
    assert up["version"].startswith("falco 1.0.0")
    assert len(up["commit"]) == 40
    assert up["binary_patch"] == "legacy-html-parser"
    assert m["viewport"] == {"width": 800, "height": 600}
    assert len(m["fixtures"]) == 14


def test_every_fixture_has_a_valid_golden():
    with open(MANIFEST) as fh:
        m = json.load(fh)
    pages = sorted(f for f in os.listdir(PAGES) if f.endswith(".html"))
    assert sorted(e["page"] for e in m["fixtures"]) == pages
    seen = set()
    for e in m["fixtures"]:
        path = os.path.join(GOLDEN, e["golden"])
        assert os.path.isfile(path), path
        w, h = _png_size(path)
        assert (w, h) == (e["width"], e["height"])
        assert w == 800 and h >= 600, (e["page"], w, h)
        with open(path, "rb") as fh:
            digest = hashlib.sha256(fh.read()).hexdigest()
        assert digest == e["sha256"], e["page"]
        assert os.path.getsize(path) == e["bytes"]
        seen.add(digest)
    # the goldens must be real renders, not 14 copies of one blank image
    assert len(seen) >= 12, f"only {len(seen)} distinct golden images"


def test_capture_tool_is_offline_and_present():
    tool = os.path.join(HERE, "tools", "capture_goldens.py")
    assert os.path.isfile(tool)
    with open(tool) as fh:
        text = fh.read()
    assert "127.0.0.1" in text
    assert "ThreadingHTTPServer" in text
    assert os.path.isfile(os.path.join(HERE, "tools", "upstream-legacy-parser.patch"))


def test_plan_document_exists_with_wave_plan():
    plan = os.path.join(ROOT, "docs", "plans", "falco-port.md")
    with open(plan) as fh:
        text = fh.read()
    assert "cplus-browser" in text
    assert "77,381" in text
    assert "Wave 1" in text and "Wave 2" in text
    assert "fc_net.hp" in text


if __name__ == "__main__":
    sys.exit(subprocess.call([sys.executable, "-m", "pytest", __file__, "-q"]))
