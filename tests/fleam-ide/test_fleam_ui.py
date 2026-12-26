"""Real-window tests for Fleam IDE (SDL3).

`--ui-demo DIR folder` opens the actual 1440x900 SDL3 window, drives the
Scripted tour through the editor (find/replace, completion popup, hover card,
compiler diagnostics, a live debug session at a breakpoint, a run, the
shortcut table) and saves each rendered frame with SDL_RenderReadPixels.
That needs a display; on a headless Linux box these tests skip.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

from fleam_harness import BIN, DEMO, binary, env_with_tools

HAS_DISPLAY = sys.platform == "darwin" or bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))
EXPECTED = [
    "01-editor", "02-find-replace", "03-autocomplete", "04-hover",
    "05-diagnostics", "05-problems-panel", "06-debugger", "07-run", "08-shortcuts",
]


def bmp_info(path):
    """Returns (width, height, bits) from a BMP header."""
    with open(path, "rb") as f:
        hdr = f.read(54)
    if hdr[:2] != b"BM":
        raise AssertionError("not a BMP: %s" % path)
    w = int.from_bytes(hdr[18:22], "little")
    h = int.from_bytes(hdr[22:26], "little")
    bits = int.from_bytes(hdr[28:30], "little")
    return w, h, bits


@unittest.skipUnless(HAS_DISPLAY, "needs a display (SDL3 window)")
class WindowRender(unittest.TestCase):
    def test_window_renders_every_panel(self):
        tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-ui-"))
        proj = tmp / "demo"
        proj.mkdir()
        for f in DEMO.iterdir():
            if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
                (proj / f.name).write_text(f.read_text())
        out = tmp / "shots"
        r = subprocess.run(
            [str(binary()), "--ui-demo", str(out), str(proj)],
            capture_output=True, text=True, timeout=180, env=env_with_tools(),
        )
        try:
            self.assertEqual(r.returncode, 0, r.stderr[-2000:])
            for name in EXPECTED:
                f = out / (name + ".bmp")
                self.assertTrue(f.exists(), "missing frame " + name)
                w, h, bits = bmp_info(f)
                self.assertGreaterEqual(w, 1280, name)
                self.assertGreaterEqual(h, 800, name)
                self.assertEqual(bits, 32, name)
                self.assertGreater(f.stat().st_size, 200000, name)
            # the frames must differ from each other (each panel drew something different)
            a = (out / "01-editor.bmp").read_bytes()
            b = (out / "06-debugger.bmp").read_bytes()
            self.assertNotEqual(a, b)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_gui_process_stays_up(self):
        tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-gui-"))
        proj = tmp / "demo"
        proj.mkdir()
        for f in DEMO.iterdir():
            if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
                (proj / f.name).write_text(f.read_text())
        p = subprocess.Popen([str(binary()), str(proj)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env_with_tools())
        try:
            time.sleep(2.5)
            self.assertIsNone(p.poll(), "the IDE window exited right after start")
        finally:
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
