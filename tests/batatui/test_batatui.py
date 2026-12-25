#!/usr/bin/env python3
"""End-to-end tests for batatui — a terminal UI toolkit in C+.

Run: python3 -m unittest tests/batatui/test_batatui.py -v
"""
import fcntl
import json
import os
import pty
import select
import signal
import struct
import subprocess
import termios
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "cli-devtools", "batatui")
BIN = os.path.join(PROJ, "bin", "batatui")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class BatatuiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def run_bin(self, *args, check=True):
        p = subprocess.run([BIN, *args], capture_output=True, text=True, timeout=60)
        if check and p.returncode != 0:
            self.fail(f"batatui {' '.join(args)} failed ({p.returncode}): {p.stderr}")
        return p

    def snapshot(self, frame=0, w=80, h=24, screen="dashboard"):
        out = self.run_bin("snapshot", "--frame", str(frame), "--width", str(w),
                           "--height", str(h), "--screen", screen).stdout
        return out.rstrip("\n").split("\n")

    def test_version_and_help(self):
        p = self.run_bin("--version")
        self.assertIn("batatui 0.1.0", p.stdout)
        p = self.run_bin("--help")
        self.assertIn("snapshot", p.stdout)
        self.assertIn("demo", p.stdout)

    def test_snapshot_dimensions(self):
        for w, h in [(80, 24), (100, 30), (60, 16), (40, 12)]:
            lines = self.snapshot(frame=3, w=w, h=h)
            self.assertEqual(len(lines), h, f"height mismatch for {w}x{h}")
            for ln in lines:
                self.assertLessEqual(len(ln), w, f"line wider than {w}: {ln!r}")
            # outer border corners present
            self.assertTrue(lines[0].startswith("┌"), lines[0])
            self.assertTrue(lines[0].endswith("┐"), lines[0])
            self.assertTrue(lines[-1].startswith("└"), lines[-1])
            self.assertTrue(lines[-1].endswith("┘"), lines[-1])

    def test_dashboard_contains_all_widgets(self):
        text = "\n".join(self.snapshot(frame=12, w=96, h=28))
        for needle in ["live dashboard", "CPU", "Memory", "Processes", "Events",
                       "PID", "NAME", "USER", "CPU%", "batatui", "kernel_task",
                       "frame 0012", "running", "↑/↓ select", "p pause", "q quit"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        # gauge bar glyphs and percent
        self.assertIn("█", text)
        self.assertIn("%", text)
        # sparkline glyphs
        self.assertTrue(any(ch in text for ch in "▁▂▃▄▅▆▇█"))

    def test_frames_are_live(self):
        a = "\n".join(self.snapshot(frame=0, w=90, h=26))
        b = "\n".join(self.snapshot(frame=5, w=90, h=26))
        c = "\n".join(self.snapshot(frame=50, w=90, h=26))
        self.assertNotEqual(a, b, "frame counter / metrics should change between frames")
        self.assertNotEqual(b, c)
        self.assertIn("frame 0005", b)
        self.assertIn("frame 0050", c)

    def test_snapshot_is_deterministic(self):
        a = self.run_bin("snapshot", "--frame", "7", "--width", "88", "--height", "24").stdout
        b = self.run_bin("snapshot", "--frame", "7", "--width", "88", "--height", "24").stdout
        self.assertEqual(a, b)

    def test_gallery_screen_shows_every_widget(self):
        text = "\n".join(self.snapshot(frame=2, w=96, h=30, screen="gallery"))
        for needle in ["widget gallery", "Paragraph", "List", "Gauge", "Sparkline",
                       "Table", "FORMAT", "DIRECTION", "STATUS", "json", "xml",
                       "flat cell arena", "▸"]:
            self.assertIn(needle, text, f"missing {needle!r}")
        self.assertIn("█", text)

    def test_ansi_mode_has_escapes_and_colors(self):
        p = self.run_bin("ansi", "--frame", "4", "--width", "80", "--height", "24")
        out = p.stdout
        self.assertIn("\x1b[", out)
        self.assertIn("\x1b[2J", out)
        # SGR color codes emitted for styled cells
        self.assertRegex(out, r"\x1b\[0;[0-9;]*m")
        self.assertIn("\x1b[0m", out)

    def test_ansi_diff_is_smaller_than_full(self):
        # The bench mode reports diff bytes vs full bytes for the same frames.
        p = self.run_bin("bench", "--frames", "50", "--width", "100", "--height", "30")
        data = json.loads(p.stdout)
        self.assertLess(data["diff_bytes"], data["full_bytes"] * 0.5)
        self.assertGreater(data["diff_fps"], 100)
        self.assertGreater(data["full_fps"], 100)

    def test_invalid_arguments(self):
        p = self.run_bin("snapshot", "--width", "5", "--height", "2", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("width must be", p.stderr)
        p = self.run_bin("snapshot", "--width", "abc", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("invalid --width", p.stderr)
        p = self.run_bin("snapshot", "--screen", "nope", check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("unknown screen", p.stderr)
        p = self.run_bin("frobnicate", check=False)
        self.assertNotEqual(p.returncode, 0)
        p = self.run_bin(check=False)
        self.assertNotEqual(p.returncode, 0)

    def test_demo_requires_tty(self):
        p = self.run_bin("demo", check=False)
        self.assertEqual(p.returncode, 2)
        self.assertIn("needs a terminal", p.stderr)

    def test_interactive_demo_renders_and_restores_terminal(self):
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["TERM"] = "xterm-256color"
            os.execv(BIN, [BIN, "demo", "--fps", "20"])
        try:
            fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
            os.kill(pid, signal.SIGWINCH)
            buf = b""
            sent = [False, False, False]
            t0 = time.time()
            while time.time() - t0 < 5.0:
                r, _, _ = select.select([fd], [], [], 0.1)
                if r:
                    try:
                        d = os.read(fd, 65536)
                    except OSError:
                        break
                    if not d:
                        break
                    buf += d
                el = time.time() - t0
                if not sent[0] and el > 0.6:
                    os.write(fd, b"\x1b[B")  # arrow down
                    sent[0] = True
                if not sent[1] and el > 1.0:
                    os.write(fd, b"g")  # gallery
                    sent[1] = True
                if not sent[2] and el > 1.4:
                    os.write(fd, b"q")
                    sent[2] = True
                if sent[2] and el > 1.7:
                    try:
                        p, _ = os.waitpid(pid, os.WNOHANG)
                        if p == pid:
                            break
                    except ChildProcessError:
                        break
            # drain any trailing bytes
            for _ in range(10):
                r, _, _ = select.select([fd], [], [], 0.05)
                if not r:
                    break
                try:
                    d = os.read(fd, 65536)
                except OSError:
                    break
                if not d:
                    break
                buf += d
        finally:
            try:
                os.close(fd)
            except OSError:
                pass
        self.assertIn(b"\x1b[?1049h", buf, "alternate screen not entered")
        self.assertIn(b"live dashboard", buf)
        self.assertIn(b"widget gallery", buf)
        self.assertIn(b"\x1b[?25h", buf, "cursor not restored on exit")
        self.assertIn(b"\x1b[?1049l", buf, "alternate screen not left on exit")
        self.assertGreater(buf.count(b"H"), 50, "expected diff-positioned frames")


if __name__ == "__main__":
    unittest.main()
