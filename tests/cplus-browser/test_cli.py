#!/usr/bin/env python3
"""CLI integration tests for cplus-browser (Wave 1 stream W1-10).

Covers the fc_cli.hp option grammar: render/open/--selftest/--version/--help,
--viewport, --full-page, --width/--height/--bg/--css, bare <input>, exit codes,
and (when the Wave 1 pipeline modules are linked into the binary) an actual
file -> PNG render.  Zero network: only local fixture files are used.

Run: python3 -m pytest tests/cplus-browser/test_cli.py
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
PAGES = os.path.join(HERE, "fixtures", "pages")
REGRESSIONS = os.path.join(HERE, "fixtures", "regressions")
HELLO = os.path.join(PAGES, "hello.html")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args):
    ensure_built()
    return subprocess.run([BIN, *args], capture_output=True, text=True)


def _is_stub():
    p = run_cli("render", "/nonexistent/definitely-missing.html", "-o", "/tmp/x.png")
    return p.returncode == 3 and "not wired yet" in p.stderr


def _png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    assert head[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    return struct.unpack(">II", head[16:24])


# ---------------------------------------------------------------- basics ----

def test_version_short_and_long_match():
    a = run_cli("--version")
    b = run_cli("-V")
    assert a.returncode == 0 and b.returncode == 0
    assert a.stdout == b.stdout
    assert a.stdout.startswith("cplus-browser ")
    assert "Falco" in a.stdout


def test_help_documents_w1_cli_flags():
    p = run_cli("--help")
    assert p.returncode == 0
    for flag in ("render", "open", "--out", "--width", "--height",
                 "--viewport", "--full-page", "--bg", "--css", "--selftest",
                 "--version", "--help", "--module"):
        assert flag in p.stdout, flag


def test_no_args_prints_help_and_succeeds():
    p = run_cli()
    assert p.returncode == 0
    assert "USAGE" in p.stdout


def test_unknown_flag_is_usage_error():
    p = run_cli("--definitely-not-a-flag")
    assert p.returncode == 1
    assert "invalid arguments" in p.stderr


def test_render_without_input_is_usage_error():
    assert run_cli("render").returncode == 1
    assert run_cli("open").returncode == 1
    assert run_cli("render", "a.html", "b.html").returncode == 1


def test_bad_numeric_options_are_usage_errors():
    for args in (("render", "x.html", "--width", "abc"),
                 ("render", "x.html", "--height", "0"),
                 ("render", "x.html", "--width", "-5"),
                 ("render", "x.html", "--viewport", "800"),
                 ("render", "x.html", "--viewport", "0x600"),
                 ("render", "x.html", "--viewport", "800x"),
                 ("render", "x.html", "--bg", "nothex")):
        assert run_cli(*args).returncode == 1, args


# ------------------------------------------------------------- selftest ----

def test_selftest_base_module_passes():
    p = run_cli("--selftest", "--module", "base")
    assert p.returncode == 0, p.stderr
    assert "fc_base: PASS (0 failures)" in p.stderr
    assert "selftest: PASS" in p.stderr


def test_selftest_unknown_module_is_usage_error():
    p = run_cli("--selftest", "--module", "nope")
    assert p.returncode == 1
    assert "unknown" in p.stderr


def test_selftest_runs_and_lists_modules():
    p = run_cli("--selftest")
    assert p.returncode == 0, p.stderr
    assert "fc_base: PASS (0 failures)" in p.stderr
    assert "module status:" in p.stderr
    assert "selftest: PASS" in p.stderr


# ----------------------------------------------------------------- open ----

def _window_wired():
    return run_cli("--selftest", "--module", "window").returncode == 0


def _run_failing_display(*args):
    ensure_built()
    env = os.environ.copy()
    env["SDL_VIDEODRIVER"] = "definitely-no-such-driver"
    return subprocess.run([BIN, *args], capture_output=True, text=True, env=env)


def test_open_reports_window_stub_or_display_error():
    if _window_wired():
        p = _run_failing_display("open", HELLO)
        assert p.returncode == 4
        assert "window failed" in p.stderr or "no display" in p.stderr
    else:
        p = run_cli("open", HELLO)
        assert p.returncode == 4
        assert "Wave 2" in p.stderr
    assert "open" not in p.stdout


def test_window_flag_is_open():
    if _window_wired():
        p = _run_failing_display("--window", HELLO)
    else:
        p = run_cli("--window", HELLO)
    assert p.returncode == 4


# --------------------------------------------------------------- render ----

def test_render_stub_or_missing_input_exit_codes():
    stub = _is_stub()
    p = run_cli("render", "/nonexistent/definitely-missing.html", "-o", "/tmp/x.png")
    if stub:
        assert p.returncode == 3
        assert "Wave 0 scaffold" in p.stderr
        assert "/nonexistent/definitely-missing.html" in p.stderr
    else:
        assert p.returncode == 2
        assert "failed to read" in p.stderr


def test_bare_input_is_render():
    p = run_cli("/nonexistent/definitely-missing.html", "--width", "640",
                "--height", "480", "-o", "/tmp/bare.png")
    if _is_stub():
        assert p.returncode == 3
        assert "640x480" in p.stderr
        assert "/tmp/bare.png" in p.stderr
    else:
        assert p.returncode == 2


def test_viewport_sets_width_and_height():
    p = run_cli("render", "/nonexistent/x.html", "--viewport", "320x240",
                "-o", "/tmp/vp.png")
    if _is_stub():
        assert p.returncode == 3
        assert "320x240" in p.stderr
    else:
        assert p.returncode == 2
    low = run_cli("render", "/nonexistent/x.html", "--viewport", "320X240",
                  "-o", "/tmp/vp.png")
    assert low.returncode == p.returncode


def test_full_page_flag_is_accepted():
    p = run_cli("render", "/nonexistent/x.html", "--viewport", "800x600",
                "--full-page", "-o", "/tmp/fp.png")
    if _is_stub():
        assert p.returncode == 3
        assert "full-page" in p.stderr
    else:
        assert p.returncode == 2


def test_render_writes_png_when_pipeline_is_wired():
    stub = _is_stub()
    td = tempfile.mkdtemp(prefix="cplus-browser-cli-")
    try:
        out = os.path.join(td, "hello.png")
        p = run_cli("render", HELLO, "--width", "800", "--height", "600",
                    "--bg", "0xFFFFFF", "-o", out)
        if stub:
            assert p.returncode == 3
            return
        assert p.returncode == 0, p.stderr
        assert "Rendered to" in p.stderr
        assert os.path.isfile(out)
        w, h = _png_size(out)
        assert w == 800 and h >= 600, (w, h)
        # deterministic: same bytes on a second run
        out2 = os.path.join(td, "hello2.png")
        p2 = run_cli("render", HELLO, "--width", "800", "--height", "600",
                     "--bg", "0xFFFFFF", "-o", out2)
        assert p2.returncode == 0, p2.stderr
        with open(out, "rb") as a, open(out2, "rb") as b:
            assert a.read() == b.read()
    finally:
        shutil.rmtree(td, ignore_errors=True)


def test_render_is_byte_deterministic_across_runs():
    stub = _is_stub()
    td = tempfile.mkdtemp(prefix="cplus-browser-det-")
    try:
        digests = []
        for i in range(4):
            out = os.path.join(td, f"hello{i}.png")
            p = run_cli("render", HELLO, "--width", "800", "--height", "600",
                        "--bg", "0xFFFFFF", "-o", out)
            if stub:
                assert p.returncode == 3
                return
            assert p.returncode == 0, p.stderr
            with open(out, "rb") as fh:
                digests.append(hashlib.sha256(fh.read()).hexdigest())
        assert len(set(digests)) == 1, digests
    finally:
        shutil.rmtree(td, ignore_errors=True)


def test_render_css_flag_and_full_page_when_wired():
    stub = _is_stub()
    td = tempfile.mkdtemp(prefix="cplus-browser-cli-")
    try:
        css = os.path.join(td, "extra.css")
        with open(css, "w") as fh:
            fh.write("body { background: #ff0000; }\n")
        out = os.path.join(td, "styled.png")
        p = run_cli("render", HELLO, "--css", css, "--viewport", "400x300",
                    "--full-page", "-o", out)
        if stub:
            assert p.returncode == 3
            return
        assert p.returncode == 0, p.stderr
        w, h = _png_size(out)
        assert w == 400 and h >= 1
        # a missing CSS file only warns, the render still succeeds
        out2 = os.path.join(td, "nocss.png")
        p2 = run_cli("render", HELLO, "--css", os.path.join(td, "missing.css"),
                     "--viewport", "400x300", "-o", out2)
        assert p2.returncode == 0, p2.stderr
        assert "warning" in p2.stderr
    finally:
        shutil.rmtree(td, ignore_errors=True)


def test_render_svg_degenerate_arc_fixture_does_not_trap():
    """An SVG arc with huge radii produces non-finite angles; must not trap."""
    stub = _is_stub()
    fixture = os.path.join(REGRESSIONS, "svg-degenerate-arc.html")
    td = tempfile.mkdtemp(prefix="cplus-browser-svgarc-")
    try:
        out = os.path.join(td, "arc.png")
        p = run_cli("render", fixture, "--viewport", "400x300", "-o", out)
        if stub:
            assert p.returncode == 3
            return
        assert p.returncode == 0, p.stderr
        assert "floating-point conversion" not in p.stderr
        w, h = _png_size(out)
        assert w == 400 and h >= 300, (w, h)
    finally:
        shutil.rmtree(td, ignore_errors=True)


def test_render_numeric_overflow_fixture_does_not_trap():
    """Out-of-range CSS numbers (z-index, flex-grow) must clamp, not crash."""
    stub = _is_stub()
    fixture = os.path.join(REGRESSIONS, "numeric-overflow.html")
    td = tempfile.mkdtemp(prefix="cplus-browser-num-")
    try:
        out = os.path.join(td, "overflow.png")
        p = run_cli("render", fixture, "--viewport", "800x600", "-o", out)
        if stub:
            assert p.returncode == 3
            return
        assert p.returncode == 0, p.stderr
        assert "floating-point conversion" not in p.stderr
        w, h = _png_size(out)
        assert w == 800 and h >= 600, (w, h)
    finally:
        shutil.rmtree(td, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(subprocess.call([sys.executable, "-m", "pytest", __file__, "-q"]))
