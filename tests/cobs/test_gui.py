"""GUI smoke tests: the SDL3 control panel opens a real window and renders."""
import json
import subprocess
import time

import sys
import pytest

from cobs_util import BIN, LOCKED_REASON, ensure_built, run_json, screen_locked, wait_for

if sys.platform != "darwin":
    pytest.skip("cobs is macOS-only", allow_module_level=True)

pytestmark = pytest.mark.skipif(screen_locked(), reason=LOCKED_REASON)


def _find_gui_window():
    proc, payload = run_json("list", "windows", "--json", timeout=60)
    if proc.returncode != 0 or not payload or not payload.get("ok"):
        return None
    for w in payload["windows"]:
        if w.get("onscreen") and "cobs" in (w.get("title") or "").lower():
            return w
    return None


def test_gui_opens_a_rendered_window(tmp_path):
    ensure_built()
    proc = subprocess.Popen([str(BIN), "gui"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        win = wait_for(_find_gui_window, timeout=20, interval=0.5)
        assert win is not None, "the cobs GUI window never appeared"
        assert win["width"] >= 900 and win["height"] >= 600
        assert "record" in win["title"].lower()

        shot = tmp_path / "gui.png"
        subprocess.run(["screencapture", "-x", "-o", "-l", str(win["id"]), str(shot)],
                       capture_output=True, timeout=30)
        assert shot.exists() and shot.stat().st_size > 15_000, "window capture produced no real pixels"
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    gone = wait_for(lambda: _find_gui_window() is None, timeout=10, interval=0.3)
    assert gone is True, "GUI window should close with the process"


def test_gui_rejects_unknown_option():
    proc = subprocess.run([str(BIN), "gui", "--nope"], capture_output=True, text=True, timeout=30)
    assert proc.returncode == 1
    assert "unknown gui option" in proc.stderr


def test_gui_scripted_record_end_to_end(tmp_path):
    """Drive the real GUI event loop: click Start recording, wait, click Stop."""
    ensure_built()
    script = tmp_path / "gui-script.txt"
    script.write_text("# start at logical (395, 276), wait 3 s, click again, quit\n"
                      "wait 2.5\n"
                      "click 395 276\n"
                      "wait 3.0\n"
                      "click 395 276\n"
                      "wait 1.5\n"
                      "quit\n")
    out = tmp_path / "gui-e2e.mp4"
    proc = subprocess.run([str(BIN), "gui", "--output", str(out), "--script", str(script)],
                          capture_output=True, text=True, timeout=90)
    assert proc.returncode == 0, proc.stderr
    assert out.exists(), f"GUI did not write {out}: {proc.stderr}"
    assert out.stat().st_size > 20_000
    check = run_json("inspect", out, "--json")[1]
    assert check["ok"] is True and check["validation_ok"] is True
    assert check["samples"] >= 30
    assert 800 <= check["width"] <= 1920 and 600 <= check["height"] <= 1200
    assert check["keyframes"] >= 1


def test_gui_scripted_keyboard_shortcuts(tmp_path):
    """Press R, wait, press R again (keyboard path instead of the mouse)."""
    ensure_built()
    script = tmp_path / "gui-keys.txt"
    script.write_text("wait 2.5\nkey r\nwait 2.5\nkey r\nwait 1.2\nquit\n")
    out = tmp_path / "gui-keys.mp4"
    proc = subprocess.run([str(BIN), "gui", "--output", str(out), "--script", str(script)],
                          capture_output=True, text=True, timeout=90)
    assert proc.returncode == 0, proc.stderr
    assert out.exists()
    check = run_json("inspect", out, "--json")[1]
    assert check["validation_ok"] is True
    assert check["samples"] >= 20
