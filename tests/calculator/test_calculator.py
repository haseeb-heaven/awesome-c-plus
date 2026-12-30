"""End-to-end tests for calculator — Modern C+ port of the Goose calculator.

Runs the release binary headlessly (SDL_VIDEO_DRIVER=dummy):
  * --selftest covers arithmetic, decimals, %, sign, chained ops, div-by-zero
  * --script drives real mouse clicks / keyboard events through the UI loop
  * --shot writes a real PNG frame verified for size and colour layout
  * --bench times rendered frames
"""
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "apps", "calculator")
BIN = os.path.join(PROJ, "bin", "calculator")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "binary must exist after build.sh"


def run(args, timeout=120):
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
    """Decode an 8-bit RGB/RGBA non-interlaced PNG (single IDAT, zlib)."""
    import zlib
    with open(path, "rb") as fh:
        data = fh.read()
    pos = 8
    w = h = 0
    ctype = 2
    idat = b""
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        if typ == b"IHDR":
            w, h, bitd, ctype = struct.unpack(">IIBB", body[:10])
            assert bitd == 8 and ctype in (2, 6)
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


# Layout of the 360x480 window, mirrored from main.cp:
PAD, GAP = 14.0, 8.0
INNER_W, INNER_H = 360 - 28.0, 480 - 28.0
CARD_H = max(92.0, INNER_H * 0.24)
GRID_Y = PAD + CARD_H + GAP
GRID_H = INNER_H - CARD_H - GAP
BW = (INNER_W - GAP * 3) / 4.0
BH = (GRID_H - GAP * 4) / 5.0
BUTTONS = {
    "C": (0, 0), "+/-": (1, 0), "%": (2, 0), "/": (3, 0),
    "7": (0, 1), "8": (1, 1), "9": (2, 1), "*": (3, 1),
    "4": (0, 2), "5": (1, 2), "6": (2, 2), "-": (3, 2),
    "1": (0, 3), "2": (1, 3), "3": (2, 3), "+": (3, 3),
    "0": (0, 4), ".": (1, 4), "CE": (2, 4), "=": (3, 4),
}


def button_center(label):
    col, row = BUTTONS[label]
    return (PAD + col * (BW + GAP) + BW / 2.0, GRID_Y + row * (BH + GAP) + BH / 2.0)


def button_bg_sample(label):
    col, row = BUTTONS[label]
    return (int(PAD + col * (BW + GAP) + 12), int(GRID_Y + row * (BH + GAP) + 12))


def state_from_output(out):
    for line in out.splitlines():
        if line.startswith("STATE "):
            return json.loads(line[6:])
    raise AssertionError("no STATE line in:\n" + out)


class CalculatorTests(unittest.TestCase):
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
        self.assertIn("SELFTEST PASSED (12 checks, 12 passed, 0 failed)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)

    def test_help_lists_flags(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ("--selftest", "--demo", "--frames", "--shot", "--script", "--bench"):
            self.assertIn(flag, r.stdout)

    def test_mouse_click_arithmetic(self):
        x7, y7 = button_center("7")
        xp, yp = button_center("+")
        x8, y8 = button_center("8")
        xe, ye = button_center("=")
        r = self.script([
            f"click {x7} {y7}", f"click {xp} {yp}", f"click {x8} {y8}",
            f"click {xe} {ye}", "wait 2", "run state",
        ])
        st = state_from_output(r.stdout)
        self.assertEqual(st["display"], "15")
        self.assertEqual(st["expr"], "7 + 8 =")
        self.assertEqual(st["current"], 15)
        self.assertFalse(st["error"])

    def test_divide_by_zero_and_ce_recovery(self):
        clicks = []
        for lbl in ["9", "/", "0", "="]:
            x, y = button_center(lbl)
            clicks.append(f"click {x} {y}")
        r = self.script(clicks + ["wait 2", "run state"])
        st = state_from_output(r.stdout)
        self.assertTrue(st["error"])
        self.assertEqual(st["display"], "Error")
        self.assertEqual(st["expr"], "9 / 0 =")
        xce, yce = button_center("CE")
        r = self.script(clicks + ["wait 1", f"click {xce} {yce}", "wait 2", "run state"])
        st = state_from_output(r.stdout)
        self.assertFalse(st["error"])
        self.assertEqual(st["display"], "0")

    def test_keyboard_typing_and_enter(self):
        r = self.script(["type 12*4", "wait 1", "key enter", "wait 2", "run state"])
        st = state_from_output(r.stdout)
        self.assertEqual(st["display"], "48")
        self.assertEqual(st["expr"], "12 * 4 =")

    def test_keyboard_percent_and_backspace(self):
        r = self.script(["type 25.5", "key backspace", "type 5", "type %", "wait 2", "run state"])
        st = state_from_output(r.stdout)
        self.assertAlmostEqual(st["current"], 0.255, places=9)
        r = self.script(["type 123", "key backspace", "wait 1", "run state"])
        st = state_from_output(r.stdout)
        self.assertEqual(st["display"], "12")

    def test_sign_and_decimal_clicks(self):
        seq = ["5", ".", "5", "+/-", "*", "2", "="]
        clicks = []
        for lbl in seq:
            x, y = button_center(lbl)
            clicks.append(f"click {x} {y}")
        r = self.script(clicks + ["wait 2", "run state"])
        st = state_from_output(r.stdout)
        self.assertEqual(st["display"], "-11")

    def test_clear_and_error_state(self):
        clicks = []
        for lbl in ["4", "2", "/", "0", "="]:
            x, y = button_center(lbl)
            clicks.append(f"click {x} {y}")
        xc, yc = button_center("C")
        r = self.script(clicks + ["wait 1", f"click {xc} {yc}", "wait 2", "run state"])
        st = state_from_output(r.stdout)
        self.assertFalse(st["error"])
        self.assertEqual(st["display"], "0")
        self.assertEqual(st["expr"], "")

    def test_demo_screenshot_png(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "calc.png")
            r = run(["--demo", "--frames", "3", "--shot", out])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("360x480", r.stdout)
            data, w, h = read_png(out)
            self.assertEqual((w, h), (360, 480))
            w2, h2, rgb = png_rgb(out)
            self.assertEqual((w2, h2), (360, 480))
            colours = set(rgb[i:i + 3] for i in range(0, len(rgb), 3 * 97))
            self.assertGreater(len(colours), 12, "frame should contain real drawing")
            px = lambda x, y: rgb[(y * w + x) * 3:(y * w + x) * 3 + 3]
            # crimson clear button (top-left), amber operator (top-right),
            # emerald equals (bottom-right), dark window background
            r_, g_, b_ = px(*button_bg_sample("C"))
            self.assertTrue(r_ > 120 and g_ < 90 and b_ < 100, (r_, g_, b_))
            r_, g_, b_ = px(*button_bg_sample("/"))
            self.assertTrue(r_ > 180 and g_ > 90 and b_ < 60, (r_, g_, b_))
            r_, g_, b_ = px(*button_bg_sample("="))
            self.assertTrue(g_ > 110 and r_ < 80, (r_, g_, b_))
            r_, g_, b_ = px(3, 3)
            self.assertTrue(r_ < 60 and g_ < 60 and b_ < 70, (r_, g_, b_))

    def test_scripted_click_screenshot(self):
        clicks = []
        for lbl in ["1", "2", "*", "3", "="]:
            x, y = button_center(lbl)
            clicks.append(f"click {x} {y}")
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "ui.png")
            r = self.script(clicks + ["wait 2", f"shot {out}"])
            self.assertEqual(r.returncode, 0, r.stderr)
            data, w, h = read_png(out)
            self.assertEqual((w, h), (360, 480))
            w2, h2, rgb = png_rgb(out)
            # bright white text pixels in the display panel
            bright = 0
            for y in range(20, 110, 2):
                for x in range(20, 340, 2):
                    i = (y * w2 + x) * 3
                    if rgb[i] > 200 and rgb[i + 1] > 200 and rgb[i + 2] > 200:
                        bright += 1
            self.assertGreater(bright, 40)

    def test_bench_json(self):
        r = run(["--bench", "40"])
        self.assertEqual(r.returncode, 0, r.stderr)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(row["frames"], 40)
        self.assertGreater(row["ms_per_frame"], 0.0)
        self.assertGreater(row["fps"], 1.0)

    def test_dist_binary_exists(self):
        if sys.platform == "darwin" and os.uname().machine == "arm64":
            self.assertTrue(os.path.exists(os.path.join(PROJ, "dist", "calculator-macos-arm64")))


if __name__ == "__main__":
    unittest.main()
