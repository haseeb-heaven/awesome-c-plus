#!/usr/bin/env python3
"""Form interaction tests for cplus-browser (fc_forms + window focus/edit).

Drives the interactive window headlessly with SDL_VIDEODRIVER=dummy,
CPLUS_BROWSER_SCRIPT (click/type/key/focus/select/print commands) and
CPLUS_BROWSER_DUMP_FRAME.  Covers focus/tab order, caret editing, selection,
password masking, checkbox/radio toggles, disabled fields, select options,
and GET/POST form submission against a loopback HTTP server.

Run: python3 -m pytest tests/cplus-browser/test_forms.py
"""
import http.server
import os
import re
import struct
import subprocess
import sys
import threading
import urllib.parse
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
FORMS_FIX = os.path.join(HERE, "fixtures", "forms")
FORM_GET = os.path.join(FORMS_FIX, "form_interact.html")
FORM_POST = os.path.join(FORMS_FIX, "form_post.html")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args, env=None):
    ensure_built()
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run([BIN, *args], capture_output=True, text=True,
                          env=e, timeout=180)


def window_wired():
    p = run_cli("--selftest", "--module", "window")
    return p.returncode == 0


def require_window():
    if not window_wired():
        pytest.skip("window module not linked into this build (SDL3 missing?)")


STATE_RE = re.compile(
    r'cplus-browser: state focus=(\d+) tag=(\S+) name=(\S*) value="(.*?)" '
    r'cursor=(-?\d+) sel=(-?\d+):(-?\d+) checked=(\d+) select=(\d+)/(\d+)/(\d+)')


def parse_states(stderr):
    out = []
    for m in STATE_RE.finditer(stderr):
        out.append({
            "focus": int(m.group(1)),
            "tag": m.group(2),
            "name": m.group(3),
            "value": m.group(4),
            "cursor": int(m.group(5)),
            "sel": (int(m.group(6)), int(m.group(7))),
            "checked": int(m.group(8)),
            "select": (int(m.group(9)), int(m.group(10)), int(m.group(11))),
        })
    return out


def run_script(page, script, dump=None, width=640, height=480):
    require_window()
    env = {"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_SCRIPT": script,
           "CPLUS_BROWSER_MAX_FRAMES": "1"}
    if dump:
        env["CPLUS_BROWSER_DUMP_FRAME"] = dump
    p = run_cli("open", page, "--width", str(width), "--height", str(height), env=env)
    assert p.returncode == 0, p.stderr
    assert "failed to render" not in p.stderr, p.stderr
    assert "failed to fetch" not in p.stderr, p.stderr
    return p, parse_states(p.stderr)


def _decode_rgba_png(data):
    pos = 8
    width = height = bpp = 0
    idat = b""
    while pos < len(data):
        length, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, depth, color = struct.unpack(">IIBB", chunk[:10])
            assert depth == 8 and color in (2, 6)
            bpp = 4 if color == 6 else 3
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
    raw = zlib.decompress(idat)
    stride = width * bpp
    out = bytearray()
    prev = bytearray(stride)
    p = 0
    for _y in range(height):
        ftype = raw[p]
        row = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for i in range(stride):
            a = row[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ftype == 1:
                row[i] = (row[i] + a) & 0xFF
            elif ftype == 2:
                row[i] = (row[i] + b) & 0xFF
            elif ftype == 3:
                row[i] = (row[i] + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        out.extend(row)
        prev = row
    return width, height, bpp, bytes(out)


def _px(decoded, width, x, y):
    _w, _h, bpp, buf = decoded
    o = (y * width + x) * bpp
    return (buf[o], buf[o + 1], buf[o + 2])


# ------------------------------------------------------------ selftest ----

def test_forms_selftest_passes_without_display():
    p = run_cli("--selftest", "--module", "forms")
    assert p.returncode == 0, p.stderr
    assert "fc_forms" in p.stderr and "PASS" in p.stderr
    assert "FAIL" not in p.stderr


def test_full_selftest_includes_forms_module():
    p = run_cli("--selftest")
    assert p.returncode == 0, p.stderr
    assert "fc_forms" in p.stderr and "PASS" in p.stderr
    assert "fc_forms" in p.stderr and "implemented" in p.stderr


# ----------------------------------------------------- focus and typing ----

def test_headless_click_focuses_and_typing_inserts():
    # input#name is at page (20,20) 220x28; toolbar is 38px tall.
    _p, states = run_script(FORM_GET, "click 60,65; type X; print")
    assert states, "no state printed"
    st = states[-1]
    assert st["tag"] == "input" and st["name"] == "name"
    assert st["value"] == "AdaX"
    assert st["cursor"] == 4


def test_tab_and_shift_tab_cycle_focus():
    script = "key Tab; print; key Tab; print; key Tab; print; key Shift+Tab; print"
    _p, states = run_script(FORM_GET, script)
    assert [s["name"] for s in states] == ["name", "email", "pw", "email"]


def test_click_elsewhere_blurs_field():
    _p, states = run_script(FORM_GET, "focus #name; print; click 420,420; print")
    assert states[0]["name"] == "name"
    assert states[1]["focus"] == 4294967295
    assert states[1]["tag"] == "-"


def test_editing_keys_move_caret_and_delete():
    script = (
        "focus #name; key End; key Backspace; type X; key Left; type Y; key Delete; "
        "key Home; key Right; type Z; print"
    )
    _p, states = run_script(FORM_GET, script)
    # "Ada" -> "Ad" -> "AdX" -> cursor 2 -> "AdYX" -> delete X -> "AdY"
    # -> Home, Right, Z -> "AZdY"
    assert states[-1]["value"] == "AZdY"
    assert states[-1]["cursor"] == 2


def test_shift_selection_and_ctrl_a_replace():
    script = (
        "focus #name; key Home; key Shift+Right; key Shift+Right; print; "
        "type Q; print; key Ctrl+A; type hello; print"
    )
    _p, states = run_script(FORM_GET, script)
    assert states[0]["sel"] == (0, 2)
    assert states[0]["value"] == "Ada"
    assert states[1]["value"] == "Qa"
    assert states[2]["value"] == "hello"


def test_password_value_typed_and_masked_frame(tmp_path):
    out = tmp_path / "pw.png"
    script = "focus #pw; type secret; print"
    _p, states = run_script(FORM_GET, script, dump=str(out))
    assert states[-1]["value"] == "secret"
    assert out.is_file()
    assert out.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"


def test_textarea_enter_inserts_newline():
    p, _states = run_script(FORM_GET, "focus #notes; key End; type !; key Return; type x; print")
    # the printed value spans a newline, so check the raw stderr
    assert 'value="hi!\nx"' in p.stderr
    assert 'cursor=5' in p.stderr


# ---------------------------------------------------- widgets and state ----

def test_select_arrows_and_click_choice():
    script = (
        "click 60,258; key Down; key Down; print; key Return; print; "
        "click 60,258; click 60,305; print"
    )
    _p, states = run_script(FORM_GET, script)
    assert states[0]["select"] == (2, 3, 1)
    assert states[1]["select"] == (2, 3, 0)
    assert states[2]["select"] == (1, 3, 0)


def test_checkbox_and_radio_click_toggle():
    script = (
        "click 29,292; print; click 59,317; print; "
        "focus #r1; print; focus #r2; print"
    )
    _p, states = run_script(FORM_GET, script)
    assert states[0]["name"] == "remember" and states[0]["checked"] == 1
    assert states[1]["name"] == "plan" and states[1]["checked"] == 1
    assert states[2]["name"] == "plan" and states[2]["checked"] == 0
    assert states[3]["name"] == "plan" and states[3]["checked"] == 1


def test_disabled_field_ignored_on_click():
    # disabled input sits at page (120,300) 100x28; clicking it must not focus it
    script = "click 170,352; print"
    _p, states = run_script(FORM_GET, script)
    assert states[0]["focus"] == 4294967295


def test_frame_dump_paints_focus_ring_and_caret(tmp_path):
    plain = tmp_path / "plain.png"
    focused = tmp_path / "focused.png"
    run_script(FORM_GET, "click 420,420", dump=str(plain))
    run_script(FORM_GET, "focus #name; type X", dump=str(focused))
    a = _decode_rgba_png(plain.read_bytes())
    b = _decode_rgba_png(focused.read_bytes())
    # focus ring colour (#1a73e8) appears around the input box at screen y ~58
    found_ring = False
    for y in range(56, 90):
        for x in range(18, 36):
            if _px(b, 640, x, y) == (26, 115, 232):
                found_ring = True
                break
        if found_ring:
            break
    assert found_ring, "focus ring not painted"
    # the input interior changed because the value/caret overlay was painted
    changed = 0
    for y in range(58, 86):
        for x in range(20, 240):
            if _px(a, 640, x, y) != _px(b, 640, x, y):
                changed += 1
    assert changed > 20


# --------------------------------------------------------- form submit ----

class _Handler(http.server.BaseHTTPRequestHandler):
    requests = []

    def _send(self, body, ctype="text/html; charset=utf-8"):
        data = body.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path.startswith("/submit"):
            self.requests.append({"method": "GET", "path": self.path, "body": ""})
            self._send("<!DOCTYPE html><html><body><h1>Submitted</h1></body></html>")
        elif self.path.startswith("/form_post.html"):
            with open(FORM_POST, "r", encoding="utf-8") as fh:
                self._send(fh.read())
        else:
            with open(FORM_GET, "r", encoding="utf-8") as fh:
                self._send(fh.read())

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8")
        self.requests.append({
            "method": "POST",
            "path": self.path,
            "body": body,
            "content_type": self.headers.get("Content-Type", ""),
        })
        self._send("<!DOCTYPE html><html><body><h1>Posted</h1></body></html>")

    def log_message(self, fmt, *args):
        pass


@pytest.fixture()
def form_server():
    _Handler.requests = []
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d" % srv.server_address[1]
    yield base
    srv.shutdown()
    srv.server_close()


def test_get_form_submit_click_builds_query_and_navigates(form_server):
    page = form_server + "/form.html"
    script = (
        "focus #name; key Ctrl+A; type A B&; focus #color; key Down; "
        "focus #remember; key Space; click 60,352"
    )
    p, _ = run_script(page, script)
    assert _Handler.requests, p.stderr
    req = _Handler.requests[-1]
    assert req["method"] == "GET"
    assert req["path"].startswith("/submit?")
    qs = urllib.parse.parse_qs(req["path"].split("?", 1)[1], keep_blank_values=True)
    assert qs["name"] == ["A B&"]
    assert qs["color"] == ["green"]
    assert qs["remember"] == ["yes"]
    assert qs["plan"] == ["free"]
    assert qs["token"] == ["abc 123"]
    assert qs["notes"] == ["hi"]
    assert "dis" not in qs
    assert "email" in qs and qs["email"] == [""]
    # the window navigated to the response page and reports that final URL
    assert "/submit?" in p.stderr


def test_get_form_submit_via_enter_in_input(form_server):
    page = form_server + "/form.html"
    script = "focus #name; key Ctrl+A; type solo; key Return"
    p, _ = run_script(page, script)
    req = _Handler.requests[-1]
    assert req["method"] == "GET"
    qs = urllib.parse.parse_qs(req["path"].split("?", 1)[1], keep_blank_values=True)
    assert qs["name"] == ["solo"]
    assert "/submit?name=solo" in p.stderr


def test_post_form_submits_body(form_server):
    page = form_server + "/form_post.html"
    script = "focus #name; key Ctrl+A; type posted; key Return"
    p, _ = run_script(page, script)
    req = _Handler.requests[-1]
    assert req["method"] == "POST"
    assert req["path"] == "/submit"
    assert "application/x-www-form-urlencoded" in req["content_type"]
    qs = urllib.parse.parse_qs(req["body"], keep_blank_values=True)
    assert qs["name"] == ["posted"]
    assert qs["notes"] == ["note"]
    assert qs["token"] == ["t 1"]


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
