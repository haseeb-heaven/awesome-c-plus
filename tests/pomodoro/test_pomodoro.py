"""End-to-end tests for pomodoro — Modern C+ port of the Goose Pomodoro app.

Headless (SDL_VIDEO_DRIVER=dummy):
  * --selftest validates countdown/session/mode logic and the sine chime
  * --script drives real clicks and keys through the UI loop
  * --shot writes a real PNG frame (progress ring + accent colours)
"""
import json
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "apps", "pomodoro")
BIN = os.path.join(PROJ, "bin", "pomodoro")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "binary must exist after build.sh"


def run(args, timeout=180):
    ensure_built()
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy")
    return subprocess.run([BIN] + args, capture_output=True, text=True,
                          timeout=timeout, cwd=ROOT, env=env)


def read_png(path):
    with open(path, "rb") as fh:
        data = fh.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    w, h = struct.unpack(">II", data[16:24])
    return data, w, h


def png_rgb(path):
    import zlib
    with open(path, "rb") as fh:
        data = fh.read()
    pos = 8
    w = h = ctype = 0
    idat = b""
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        if typ == b"IHDR":
            w, h, bitd, ctype = struct.unpack(">IIBB", body[:10])
        elif typ == b"IDAT":
            idat += body
        elif typ == b"IEND":
            break
        pos += 12 + ln
    raw = zlib.decompress(idat)
    bpp = 3 if ctype == 2 else 4
    stride = w * bpp
    out = bytearray(w * h * 3)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        ft = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        if ft == 1:
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 255
        elif ft == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 255
        elif ft == 3:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 255
        elif ft == 4:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        for x in range(w):
            out[(y * w + x) * 3:(y * w + x) * 3 + 3] = line[x * bpp:x * bpp + 3]
        prev = line
    return w, h, bytes(out)


# 420x520 layout mirrored from main.cp
TAB = {"Focus": 61.5, "Short": 160.5, "Long": 259.5, "Watch": 358.5}
TAB_Y = 32.0
BTN = {
    "Start": (111.0, 436.0), "Pause": (111.0, 436.0), "Reset": (309.0, 436.0),
    "+1 Min": (111.0, 487.0), "Next Mode": (309.0, 487.0),
}


def state_from_output(out):
    for line in out.splitlines():
        if line.startswith("STATE "):
            return json.loads(line[6:])
    raise AssertionError("no STATE line in:\n" + out)


class PomodoroTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def script(self, lines):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "s.cui")
            with open(p, "w") as f:
                f.write("\n".join(lines) + "\n")
            r = run(["--script", p])
            self.assertEqual(r.returncode, 0, r.stderr)
            return r

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (10 checks, 10 passed, 0 failed)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)

    def test_help_lists_flags(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ("--selftest", "--demo", "--frames", "--shot", "--script", "--bench"):
            self.assertIn(flag, r.stdout)

    def test_mode_switch_tabs(self):
        r = self.script([
            f"click {TAB['Short']} {TAB_Y}", "wait 1", "run state",
            f"click {TAB['Long']} {TAB_Y}", "wait 1", "run state",
            f"click {TAB['Watch']} {TAB_Y}", "wait 1", "run state",
            f"click {TAB['Focus']} {TAB_Y}", "wait 1", "run state",
        ])
        states = [json.loads(l[6:]) for l in r.stdout.splitlines() if l.startswith("STATE ")]
        self.assertEqual([s["mode"] for s in states],
                         ["SHORT BREAK", "LONG BREAK", "STOPWATCH", "DEEP FOCUS"])
        self.assertEqual(states[0]["time"], "05:00")
        self.assertEqual(states[1]["time"], "15:00")
        self.assertEqual(states[3]["time"], "25:00")

    def test_start_pause_tick_and_reset(self):
        r = self.script([
            f"click {BTN['Start'][0]} {BTN['Start'][1]}", "wait 4", "run state",
            f"click {BTN['Pause'][0]} {BTN['Pause'][1]}", "wait 2", "run state",
            f"click {BTN['Reset'][0]} {BTN['Reset'][1]}", "wait 2", "run state",
        ])
        states = [json.loads(l[6:]) for l in r.stdout.splitlines() if l.startswith("STATE ")]
        self.assertTrue(states[0]["running"])
        self.assertLess(states[0]["remaining"], 1500.0)
        self.assertGreater(states[0]["remaining"], 1495.0)
        self.assertFalse(states[1]["running"])
        self.assertEqual(states[2]["remaining"], 1500.0)

    def test_add_minute_and_next_mode(self):
        r = self.script([
            f"click {BTN['+1 Min'][0]} {BTN['+1 Min'][1]}", "wait 1", "run state",
            f"click {BTN['Next Mode'][0]} {BTN['Next Mode'][1]}", "wait 1", "run state",
        ])
        states = [json.loads(l[6:]) for l in r.stdout.splitlines() if l.startswith("STATE ")]
        self.assertEqual(states[0]["remaining"], 1560.0)
        self.assertEqual(states[1]["mode"], "SHORT BREAK")

    def test_keyboard_space_and_r(self):
        r = self.script(["key space", "wait 3", "run state", "key space", "wait 1", "key r", "wait 1", "run state"])
        states = [json.loads(l[6:]) for l in r.stdout.splitlines() if l.startswith("STATE ")]
        self.assertTrue(states[0]["running"])
        self.assertFalse(states[1]["running"])
        self.assertEqual(states[1]["remaining"], 1500.0)

    def test_demo_screenshot_png(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "pomo.png")
            r = run(["--demo", "--frames", "3", "--shot", out])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("420x520", r.stdout)
            data, w, h = read_png(out)
            self.assertEqual((w, h), (420, 520))
            w2, h2, rgb = png_rgb(out)
            self.assertEqual((w2, h2), (420, 520))
            colours = set(rgb[i:i + 3] for i in range(0, len(rgb), 3 * 97))
            self.assertGreater(len(colours), 12)
            # red focus accent pixels exist somewhere on the progress ring
            red = 0
            for y in range(120, 400, 2):
                for x in range(140, 280, 2):
                    i = (y * w2 + x) * 3
                    if rgb[i] > 200 and 60 < rgb[i + 1] < 130 and 60 < rgb[i + 2] < 130:
                        red += 1
            self.assertGreater(red, 20, "progress ring accent should be visible")
            # dark background corner
            r_, g_, b_ = rgb[0:3]
            self.assertTrue(r_ < 40 and g_ < 40 and b_ < 50)

    def test_mode_switch_script_screenshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "watch.png")
            r = self.script([
                f"click {TAB['Watch']} {TAB_Y}", "wait 1",
                f"click {BTN['Start'][0]} {BTN['Start'][1]}", "wait 3",
                f"shot {out}",
            ])
            self.assertEqual(r.returncode, 0, r.stderr)
            data, w, h = read_png(out)
            self.assertEqual((w, h), (420, 520))
            w2, h2, rgb = png_rgb(out)
            yellow = 0
            for y in range(0, h2, 2):
                for x in range(0, w2, 2):
                    i = (y * w2 + x) * 3
                    if rgb[i] > 200 and rgb[i + 1] > 170 and rgb[i + 2] < 90:
                        yellow += 1
            self.assertGreater(yellow, 20, "stopwatch yellow accent should be present")

    def test_bench_json(self):
        r = run(["--bench", "40"])
        self.assertEqual(r.returncode, 0, r.stderr)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(row["frames"], 40)
        self.assertGreater(row["ms_per_frame"], 0.0)
        self.assertGreater(row["fps"], 1.0)

    def test_dist_binary_exists(self):
        if sys_platform_darwin():
            self.assertTrue(os.path.exists(os.path.join(PROJ, "dist", "pomodoro-macos-arm64")))


def sys_platform_darwin():
    return os.uname().sysname == "Darwin" and os.uname().machine == "arm64"


if __name__ == "__main__":
    unittest.main()
