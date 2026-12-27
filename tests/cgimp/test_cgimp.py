"""End-to-end tests for cgimp (C+ raster image editor).

Covers the headless CLI (golden filter maths, geometry, PNG/JPEG/BMP
round-trips, negative cases), the demo image, and the SDL3 GUI driven through
its scripted session language (real SDL mouse/keyboard events on the dummy
video driver).  A macOS-only test opens a real window and checks its title.

Zero network.  Run with:  python3 -m pytest tests/cgimp -q
Set CGIMP_SKIP_BUILD=1 to reuse an existing binary.
"""
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cgimp"
BIN = PROJECT / "bin" / "cgimp"
DIST = PROJECT / "dist" / "cgimp-macos-arm64"
SAMPLE = PROJECT / "samples" / "landscape.png"

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pnglib  # noqa: E402


def setUpModule():
    if os.environ.get("CGIMP_SKIP_BUILD") == "1" and BIN.exists():
        return
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def run_cli(*args, cwd=None, timeout=60):
    return subprocess.run([str(BIN), *map(str, args)], capture_output=True, text=True, cwd=cwd or PROJECT, timeout=timeout)


def run_gui_script(script_text, tmpdir, timeout=90, extra_env=None):
    script = Path(tmpdir) / f"script_{abs(hash(script_text)) % 100000}.cgscript"
    script.write_text(script_text)
    env = dict(os.environ)
    env["SDL_VIDEO_DRIVER"] = "dummy"
    env["SDL_AUDIODRIVER"] = "dummy"
    if extra_env:
        env.update(extra_env)
    return subprocess.run([str(BIN), "gui", "--script", str(script)], capture_output=True, text=True,
                          cwd=PROJECT, timeout=timeout, env=env)


def parse_state(stdout):
    state = {}
    for line in stdout.splitlines():
        if line.startswith("state "):
            for tok in line.split():
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    state[k] = v
    return state


def clamp_u8(v):
    if v <= 0:
        return 0
    if v >= 255:
        return 255
    return int(v + 0.5)


def ref_blur_rgba(rgba, w, h, sigma):
    radius = max(1, min(150, int(math.ceil(sigma * 3.0))))
    kernel = [math.exp(-(i * i) / (2.0 * sigma * sigma)) for i in range(-radius, radius + 1)]
    total = sum(kernel)
    kernel = [k / total for k in kernel]
    tmp = [0.0] * (w * h * 4)
    for y in range(h):
        for x in range(w):
            acc = [0.0, 0.0, 0.0, 0.0]
            for i in range(-radius, radius + 1):
                sx = min(max(x + i, 0), w - 1)
                base = (y * w + sx) * 4
                kv = kernel[i + radius]
                for c in range(4):
                    acc[c] += kv * rgba[base + c]
            base = (y * w + x) * 4
            for c in range(4):
                tmp[base + c] = acc[c]
    out = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            acc = [0.0, 0.0, 0.0, 0.0]
            for i in range(-radius, radius + 1):
                sy = min(max(y + i, 0), h - 1)
                base = (sy * w + x) * 4
                kv = kernel[i + radius]
                for c in range(4):
                    acc[c] += kv * tmp[base + c]
            base = (y * w + x) * 4
            for c in range(4):
                out[base + c] = clamp_u8(acc[c])
    return out


class CliTestCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cgimp_test_")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def path(self, name):
        return str(Path(self.tmp) / name)

    def write(self, name, w, h, rgba):
        p = self.path(name)
        pnglib.write_png(p, w, h, rgba)
        return p


class TestCliBasics(CliTestCase):
    def test_binary_and_release_binary(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 100_000)
        if sys.platform != "darwin":
            self.skipTest("dist/cgimp-macos-arm64 is the committed macOS release binary")
        self.assertTrue(DIST.exists(), f"missing release binary {DIST}")
        res = subprocess.run([str(DIST), "--version"], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0)
        self.assertIn("cgimp 1.0.0", res.stdout)

    def test_help_and_version(self):
        res = run_cli("--help")
        self.assertEqual(res.returncode, 0)
        for word in ["filter", "resize", "crop", "rotate", "flip", "convert", "new", "gui", "--selftest", "--version"]:
            self.assertIn(word, res.stdout)
        res = run_cli("--version")
        self.assertEqual(res.returncode, 0)
        self.assertIn("cgimp 1.0.0", res.stdout)
        self.assertIn("stb_image", res.stdout)
        self.assertEqual(run_cli("-h").returncode, 0)

    def test_selftest(self):
        res = run_cli("--selftest")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertNotIn("[FAIL]", res.stdout)
        last = [l for l in res.stdout.splitlines() if l.startswith("SELFTEST PASS")]
        self.assertEqual(len(last), 1, res.stdout)
        passed, total = last[0].split()[-1].split("/")
        self.assertEqual(passed, total)
        self.assertGreaterEqual(int(total), 70)
        self.assertIn("io: PNG round trip is pixel-exact", res.stdout)
        self.assertIn("history: undo restores the prior pixels", res.stdout)

    def test_new_and_info_json(self):
        out = self.path("red.png")
        res = run_cli("new", "64x48", out, "--color", "ff0000")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (64, 48))
        self.assertEqual(pnglib.pixel(rgba, w, 0, 0), (255, 0, 0, 255))
        self.assertEqual(pnglib.pixel(rgba, w, 63, 47), (255, 0, 0, 255))
        info = run_cli("info", out, "--json")
        self.assertEqual(info.returncode, 0, info.stderr)
        data = json.loads(info.stdout)
        self.assertEqual((data["width"], data["height"]), (64, 48))
        self.assertEqual(data["format"], "PNG")
        self.assertEqual(data["mean"]["r"], 255.0)
        self.assertEqual(data["mean"]["a"], 255.0)
        self.assertEqual(data["opaque"], 64 * 48)
        self.assertGreater(data["bytes"], 0)
        text = run_cli("info", out)
        self.assertIn("dimensions:  64 x 48", text.stdout)
        self.assertIn("format:      PNG", text.stdout)

    def test_new_gradient(self):
        out = self.path("grad.png")
        res = run_cli("new", "32x4", out, "--gradient", "000000:ffffff")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        row = [pnglib.pixel(rgba, w, x, 0)[0] for x in range(w)]
        self.assertLessEqual(row[0], 8)
        self.assertGreaterEqual(row[-1], 247)
        self.assertEqual(row, sorted(row))
        self.assertTrue(all(pnglib.pixel(rgba, w, x, 0) == pnglib.pixel(rgba, w, x, 3) for x in range(w)))
        outv = self.path("gradv.png")
        res = run_cli("new", "4x32", outv, "--gradient", "000000:ffffff", "--vertical")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(outv)
        col = [pnglib.pixel(rgba, w, 0, y)[0] for y in range(h)]
        self.assertLessEqual(col[0], 8)
        self.assertGreaterEqual(col[-1], 247)
        self.assertTrue(all(pnglib.pixel(rgba, w, 3, y) == pnglib.pixel(rgba, w, 0, y) for y in range(h)))

    def test_new_default_is_white_with_alpha(self):
        out = self.path("white.png")
        res = run_cli("new", "8x8", out)
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual(pnglib.pixel(rgba, w, 4, 4), (255, 255, 255, 255))
        out2 = self.path("clear.png")
        res = run_cli("new", "8x8", out2, "--color", "transparent")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out2)
        self.assertEqual(pnglib.pixel(rgba, w, 4, 4), (0, 0, 0, 0))


class TestFilters(CliTestCase):
    def gradient_row(self, n=256):
        rgba = pnglib.make_image(n, 2, lambda x, y: (x, x, x, 255))
        return self.write("grad.png", n, 2, rgba)

    def test_threshold_golden(self):
        src = self.gradient_row()
        out = self.path("th.png")
        res = run_cli("filter", "threshold", src, out, "--level", "128")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        for x in range(w):
            luma = 0.299 * x + 0.587 * x + 0.114 * x
            expected = 255 if luma >= 128 else 0
            self.assertEqual(pnglib.pixel(rgba, w, x, 0)[:3], (expected, expected, expected), f"x={x}")
            self.assertEqual(pnglib.pixel(rgba, w, x, 0)[3], 255)

    def test_threshold_keeps_alpha(self):
        rgba = pnglib.make_image(4, 1, lambda x, y: (255, 255, 255, 0 if x < 2 else 255) if x % 2 == 0 else (0, 0, 0, 128))
        src = self.write("alpha.png", 4, 1, rgba)
        out = self.path("th2.png")
        res = run_cli("filter", "threshold", src, out, "--level", "100")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba2 = pnglib.read_png(out)
        self.assertEqual([pnglib.pixel(rgba2, w, x, 0)[3] for x in range(4)], [0, 128, 255, 128])
        self.assertEqual(pnglib.pixel(rgba2, w, 0, 0)[:3], (255, 255, 255))
        self.assertEqual(pnglib.pixel(rgba2, w, 2, 0)[:3], (255, 255, 255))
        self.assertEqual(pnglib.pixel(rgba2, w, 3, 0)[:3], (0, 0, 0))

    def test_levels_golden(self):
        src = self.gradient_row()
        out = self.path("lv.png")
        black, white, gamma = 20.0, 220.0, 1.6
        res = run_cli("filter", "levels", src, out, "--black", "20", "--white", "220", "--gamma", "1.6")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        for x in range(w):
            t = min(max((x - black) / (white - black), 0.0), 1.0)
            expected = clamp_u8((t ** (1.0 / gamma)) * 255.0)
            self.assertEqual(pnglib.pixel(rgba, w, x, 0)[0], expected, f"x={x}")
        # defaults are the identity
        out2 = self.path("lv_id.png")
        res = run_cli("filter", "levels", src, out2)
        self.assertEqual(res.returncode, 0, res.stderr)
        w2, h2, rgba2 = pnglib.read_png(out2)
        self.assertEqual(bytes(rgba2), bytes(pnglib.read_png(src)[2]))

    def test_grayscale_golden(self):
        rgba = pnglib.make_image(6, 1, lambda x, y: ((x * 51) % 256, (255 - x * 37) % 256, (x * 91) % 256, 200))
        src = self.write("colours.png", 6, 1, rgba)
        out = self.path("gs.png")
        res = run_cli("filter", "grayscale", src, out)
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, out_rgba = pnglib.read_png(out)
        for x in range(w):
            r, g, b, a = pnglib.pixel(rgba, w, x, 0)
            expected = clamp_u8(0.299 * r + 0.587 * g + 0.114 * b)
            self.assertEqual(pnglib.pixel(out_rgba, w, x, 0), (expected, expected, expected, 200))

    def test_invert_golden(self):
        rgba = pnglib.make_image(4, 1, lambda x, y: (10 + x * 50, 20, 30, 128 + x))
        src = self.write("inv.png", 4, 1, rgba)
        out = self.path("inv_out.png")
        res = run_cli("filter", "invert", src, out)
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, out_rgba = pnglib.read_png(out)
        for x in range(w):
            r, g, b, a = pnglib.pixel(rgba, w, x, 0)
            self.assertEqual(pnglib.pixel(out_rgba, w, x, 0), (255 - r, 255 - g, 255 - b, a))

    def test_brightness_and_contrast_golden(self):
        rgba = pnglib.make_image(5, 1, lambda x, y: (x * 60, 100, 250 - x * 40, 255))
        src = self.write("bc.png", 5, 1, rgba)
        out = self.path("br.png")
        res = run_cli("filter", "brightness", src, out, "--delta", "0.25")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, out_rgba = pnglib.read_png(out)
        for x in range(w):
            r, g, b, a = pnglib.pixel(rgba, w, x, 0)
            self.assertEqual(pnglib.pixel(out_rgba, w, x, 0), (clamp_u8(r + 63.75), clamp_u8(g + 63.75), clamp_u8(b + 63.75), a))
        out2 = self.path("ct.png")
        res = run_cli("filter", "contrast", src, out2, "--amount", "0.5")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, out_rgba = pnglib.read_png(out2)
        for x in range(w):
            r, g, b, a = pnglib.pixel(rgba, w, x, 0)
            exp = tuple(clamp_u8((v - 128.0) * 1.5 + 128.0) for v in (r, g, b))
            self.assertEqual(pnglib.pixel(out_rgba, w, x, 0), exp + (a,))

    def test_blur_matches_reference_and_preserves_flat_areas(self):
        w, h = 17, 13
        rgba = pnglib.make_image(w, h, lambda x, y: (255, 255, 255, 255) if (x - 8) ** 2 + (y - 6) ** 2 <= 9 else (0, 0, 0, 255))
        src = self.write("disc.png", w, h, rgba)
        out = self.path("blur.png")
        res = run_cli("filter", "blur", src, out, "--sigma", "1.5")
        self.assertEqual(res.returncode, 0, res.stderr)
        bw, bh, blurred = pnglib.read_png(out)
        self.assertEqual((bw, bh), (w, h))
        expected = ref_blur_rgba(rgba, w, h, 1.5)
        max_diff = 0
        for i in range(w * h):
            for c in range(4):
                max_diff = max(max_diff, abs(blurred[i * 4 + c] - expected[i * 4 + c]))
        self.assertLessEqual(max_diff, 1, f"blur differs from reference by {max_diff}")
        # blur removes hard edges: the centre of the disc is no longer pure white
        centre = pnglib.pixel(blurred, bw, 8, 6)
        self.assertLess(centre[0], 255)
        self.assertGreater(centre[0], 120)
        # a flat image is unchanged by blur
        flat = pnglib.make_image(8, 8, lambda x, y: (90, 120, 200, 255))
        fsrc = self.write("flat.png", 8, 8, flat)
        fout = self.path("flat_blur.png")
        self.assertEqual(run_cli("filter", "blur", fsrc, fout, "--sigma", "3").returncode, 0)
        fw, fh, frgba = pnglib.read_png(fout)
        self.assertEqual(pnglib.pixel(frgba, fw, 0, 0), (90, 120, 200, 255))
        self.assertEqual(pnglib.pixel(frgba, fw, 7, 7), (90, 120, 200, 255))

    def test_blur_alpha_channel_and_symmetry(self):
        rgba = pnglib.make_image(9, 9, lambda x, y: (200, 100, 50, 255) if (x == 4 and y == 4) else (0, 0, 0, 0))
        src = self.write("dot.png", 9, 9, rgba)
        out = self.path("dot_blur.png")
        self.assertEqual(run_cli("filter", "blur", src, out, "--sigma", "1.0").returncode, 0)
        bw, bh, blurred = pnglib.read_png(out)
        self.assertGreater(pnglib.pixel(blurred, bw, 4, 4)[3], 30)
        self.assertEqual(pnglib.pixel(blurred, bw, 4, 2), pnglib.pixel(blurred, bw, 4, 6))
        self.assertEqual(pnglib.pixel(blurred, bw, 2, 4), pnglib.pixel(blurred, bw, 6, 4))
        self.assertEqual(pnglib.pixel(blurred, bw, 0, 0)[3], 0)

    def test_sharpen_matches_unsharp_reference(self):
        w, h = 12, 10
        rgba = pnglib.make_image(w, h, lambda x, y: (40, 40, 40, 255) if x < 6 else (210, 210, 210, 255))
        src = self.write("edge.png", w, h, rgba)
        out = self.path("sharp.png")
        res = run_cli("filter", "sharpen", src, out, "--amount", "1.0")
        self.assertEqual(res.returncode, 0, res.stderr)
        sw, sh, sharp = pnglib.read_png(out)
        blurred = ref_blur_rgba(rgba, w, h, 1.0)
        max_diff = 0
        for i in range(w * h):
            for c in range(3):
                s = rgba[i * 4 + c]
                b = blurred[i * 4 + c]
                exp = clamp_u8(s + 1.0 * (s - b))
                max_diff = max(max_diff, abs(sharp[i * 4 + c] - exp))
        self.assertLessEqual(max_diff, 2, f"sharpen differs from unsharp reference by {max_diff}")
        # overshoot appears on both sides of the edge
        p_left = pnglib.pixel(sharp, sw, 5, 5)[0]
        p_right = pnglib.pixel(sharp, sw, 6, 5)[0]
        self.assertLess(p_left, 40)
        self.assertGreater(p_right, 210)
        # flat image stays flat
        flat = pnglib.make_image(6, 6, lambda x, y: (77, 88, 99, 255))
        fsrc = self.write("flat2.png", 6, 6, flat)
        fout = self.path("flat_sharp.png")
        self.assertEqual(run_cli("filter", "sharpen", fsrc, fout).returncode, 0)
        fw, fh, frgba = pnglib.read_png(fout)
        self.assertEqual(pnglib.pixel(frgba, fw, 3, 3), (77, 88, 99, 255))


class TestGeometry(CliTestCase):
    def make_orientation_image(self):
        # 4x2 with a unique colour per pixel so we can follow every pixel
        colours = [(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255),
                   (255, 0, 255, 255), (0, 255, 255, 255), (128, 128, 128, 255), (255, 255, 255, 255)]
        rgba = pnglib.make_image(4, 2, lambda x, y: colours[y * 4 + x])
        return self.write("orientation.png", 4, 2, rgba), colours

    def test_resize_nearest(self):
        src, colours = self.make_orientation_image()
        out = self.path("up.png")
        res = run_cli("resize", src, out, "--width", "8", "--filter", "nearest")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (8, 4))
        for y in range(4):
            for x in range(8):
                self.assertEqual(pnglib.pixel(rgba, w, x, y), colours[(y // 2) * 4 + (x // 2)])

    def test_resize_bilinear_average(self):
        src, colours = self.make_orientation_image()
        out = self.path("down.png")
        res = run_cli("resize", src, out, "--height", "1", "--filter", "bilinear")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (2, 1))
        left = pnglib.pixel(rgba, w, 0, 0)
        self.assertTrue(all(abs(left[i] - 128) <= 2 for i in range(3)), left)

    def test_scale_factor(self):
        src, colours = self.make_orientation_image()
        out = self.path("scaled.png")
        res = run_cli("resize", src, out, "--scale", "0.5", "--filter", "nearest")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (2, 1))
        res = run_cli("resize", src, out, "--scale", "2", "--filter", "nearest")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (8, 4))

    def test_resize_both_dimensions(self):
        src, colours = self.make_orientation_image()
        out = self.path("exact.png")
        res = run_cli("resize", src, out, "--width", "3", "--height", "5", "--filter", "bilinear")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (3, 5))

    def test_crop(self):
        src, colours = self.make_orientation_image()
        out = self.path("crop.png")
        res = run_cli("crop", src, out, "--x", "1", "--y", "0", "--width", "2", "--height", "2")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (2, 2))
        self.assertEqual(pnglib.pixel(rgba, w, 0, 0), colours[1])
        self.assertEqual(pnglib.pixel(rgba, w, 1, 0), colours[2])
        self.assertEqual(pnglib.pixel(rgba, w, 0, 1), colours[5])
        self.assertEqual(pnglib.pixel(rgba, w, 1, 1), colours[6])

    def test_rotate_quarter_turns_exact(self):
        src, colours = self.make_orientation_image()
        # expected[x'][y'] for clockwise 90 of a 4x2 grid -> 2x4 grid
        exp90 = {}
        for y in range(2):
            for x in range(4):
                exp90[(2 - 1 - y, x)] = colours[y * 4 + x]
        out = self.path("r90.png")
        res = run_cli("rotate", src, out, "--angle", "90")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (2, 4))
        for (x, y), col in exp90.items():
            self.assertEqual(pnglib.pixel(rgba, w, x, y), col, f"90 at {x},{y}")
        exp270 = {}
        for y in range(2):
            for x in range(4):
                exp270[(y, 4 - 1 - x)] = colours[y * 4 + x]
        res = run_cli("rotate", src, out, "--angle", "270")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (2, 4))
        for (x, y), col in exp270.items():
            self.assertEqual(pnglib.pixel(rgba, w, x, y), col, f"270 at {x},{y}")
        res = run_cli("rotate", src, out, "--angle", "180")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        self.assertEqual((w, h), (4, 2))
        for y in range(2):
            for x in range(4):
                self.assertEqual(pnglib.pixel(rgba, w, x, y), colours[(1 - y) * 4 + (3 - x)])
        # 360 degrees and -360 are the identity
        res = run_cli("rotate", src, out, "--angle", "360")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(bytes(pnglib.read_png(out)[2]), bytes(pnglib.read_png(src)[2]))
        res = run_cli("rotate", src, out, "--angle", "-90")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rgba = pnglib.read_png(out)
        for (x, y), col in exp270.items():
            self.assertEqual(pnglib.pixel(rgba, w, x, y), col, f"-90 at {x},{y}")

    def test_rotate_arbitrary_angle(self):
        rgba = pnglib.make_image(21, 11, lambda x, y: (10, 20, 30, 255))
        rgba[(5 * 21 + 10) * 4:(5 * 21 + 10) * 4 + 4] = bytes((255, 255, 255, 255))
        src = self.write("bar.png", 21, 11, rgba)
        out = self.path("r45.png")
        res = run_cli("rotate", src, out, "--angle", "45", "--bg", "000000")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, rot = pnglib.read_png(out)
        self.assertGreater(w, 21)
        self.assertGreater(h, 11)
        self.assertGreaterEqual(w, 22)
        self.assertGreaterEqual(h, 22)
        centre = pnglib.pixel(rot, w, w // 2, h // 2)
        self.assertGreater(centre[0], 220)
        corner = pnglib.pixel(rot, w, 0, 0)
        self.assertEqual(corner, (0, 0, 0, 255))
        # default background is transparent
        out2 = self.path("r45t.png")
        self.assertEqual(run_cli("rotate", src, out2, "--angle", "30").returncode, 0)
        w2, h2, rot2 = pnglib.read_png(out2)
        self.assertEqual(pnglib.pixel(rot2, w2, 0, 0)[3], 0)

    def test_flip(self):
        src, colours = self.make_orientation_image()
        out = self.path("f.png")
        self.assertEqual(run_cli("flip", src, out, "--horizontal").returncode, 0)
        w, h, rgba = pnglib.read_png(out)
        for y in range(2):
            for x in range(4):
                self.assertEqual(pnglib.pixel(rgba, w, x, y), colours[y * 4 + (3 - x)])
        self.assertEqual(run_cli("flip", src, out, "--vertical").returncode, 0)
        w, h, rgba = pnglib.read_png(out)
        for y in range(2):
            for x in range(4):
                self.assertEqual(pnglib.pixel(rgba, w, x, y), colours[(1 - y) * 4 + x])


class TestFormats(CliTestCase):
    def sample_image(self, w=37, h=23):
        rgba = pnglib.make_image(w, h, lambda x, y: ((x * 13 + y * 7) % 256, (x * 3) % 256, (y * 11) % 256, 255 if (x + y) % 5 else 128))
        return rgba

    def test_png_lossless_roundtrip(self):
        rgba = self.sample_image()
        src = self.write("art.png", 37, 23, rgba)
        out = self.path("art_copy.png")
        res = run_cli("convert", src, out)
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, back = pnglib.read_png(out)
        self.assertEqual((w, h), (37, 23))
        self.assertEqual(bytes(back), bytes(rgba), "PNG convert must be pixel-exact including alpha")

    def test_bmp_roundtrip(self):
        rgba = pnglib.make_image(20, 12, lambda x, y: ((x * 12) % 256, (y * 21) % 256, 200, 255))
        src = self.write("opaque.png", 20, 12, rgba)
        out = self.path("opaque.bmp")
        res = run_cli("convert", src, out)
        self.assertEqual(res.returncode, 0, res.stderr)
        with open(out, "rb") as fp:
            head = fp.read(2)
        self.assertEqual(head, b"BM")
        w, h, back = pnglib.read_png(self.path("opaque.png"))
        # read BMP back through cgimp itself
        back_png = self.path("bmp_back.png")
        self.assertEqual(run_cli("convert", out, back_png).returncode, 0)
        w2, h2, back2 = pnglib.read_png(back_png)
        self.assertEqual((w2, h2), (20, 12))
        self.assertEqual(bytes(back2), bytes(rgba))

    def test_bmp_flattens_transparency_over_white(self):
        rgba = pnglib.make_image(4, 1, lambda x, y: (255, 0, 0, 0) if x == 0 else (0, 0, 0, 255))
        src = self.write("alpha.png", 4, 1, rgba)
        out = self.path("alpha.bmp")
        self.assertEqual(run_cli("convert", src, out).returncode, 0)
        back_png = self.path("alpha_back.png")
        self.assertEqual(run_cli("convert", out, back_png).returncode, 0)
        w, h, back = pnglib.read_png(back_png)
        self.assertEqual(pnglib.pixel(back, w, 0, 0), (255, 255, 255, 255))
        self.assertEqual(pnglib.pixel(back, w, 1, 0), (0, 0, 0, 255))

    def test_jpeg_roundtrip_within_tolerance(self):
        rgba = pnglib.make_image(64, 48, lambda x, y: (30 + x * 3, 60 + y * 3, 120, 255))
        src = self.write("photo.png", 64, 48, rgba)
        out = self.path("photo.jpg")
        res = run_cli("convert", src, out, "--quality", "95")
        self.assertEqual(res.returncode, 0, res.stderr)
        with open(out, "rb") as fp:
            self.assertEqual(fp.read(3), b"\xff\xd8\xff")
        info = json.loads(run_cli("info", out, "--json").stdout)
        self.assertEqual(info["format"], "JPEG")
        self.assertEqual((info["width"], info["height"]), (64, 48))
        back_png = self.path("photo_back.png")
        self.assertEqual(run_cli("convert", out, back_png).returncode, 0)
        w, h, back = pnglib.read_png(back_png)
        total = 0
        count = 0
        for y in range(h):
            for x in range(w):
                a = pnglib.pixel(rgba, w, x, y)
                b = pnglib.pixel(back, w, x, y)
                for c in range(3):
                    total += abs(a[c] - b[c])
                    count += 1
                self.assertEqual(b[3], 255)
        mean_abs = total / count
        self.assertLess(mean_abs, 6.0, f"JPEG mean abs error too high: {mean_abs:.2f}")

    def test_jpeg_flattens_alpha_to_white(self):
        rgba = pnglib.make_image(16, 16, lambda x, y: (0, 0, 0, 0))
        src = self.write("transparent.png", 16, 16, rgba)
        out = self.path("transparent.jpg")
        self.assertEqual(run_cli("convert", src, out).returncode, 0)
        back_png = self.path("transparent_back.png")
        self.assertEqual(run_cli("convert", out, back_png).returncode, 0)
        w, h, back = pnglib.read_png(back_png)
        px = pnglib.pixel(back, w, 8, 8)
        self.assertTrue(all(v > 240 for v in px[:3]), px)

    def test_quality_option_changes_jpeg_size(self):
        rgba = pnglib.make_image(96, 96, lambda x, y: ((x * 37 + y * 17) % 256, (x ^ y) % 256, (x + y * 3) % 256, 255))
        src = self.write("noise.png", 96, 96, rgba)
        low = self.path("low.jpg")
        high = self.path("high.jpg")
        self.assertEqual(run_cli("convert", src, low, "--quality", "30").returncode, 0)
        self.assertEqual(run_cli("convert", src, high, "--quality", "95").returncode, 0)
        self.assertGreater(os.path.getsize(high), os.path.getsize(low))


class TestPipelineAndSample(CliTestCase):
    def test_multi_step_pipeline(self):
        base = self.path("base.png")
        self.assertEqual(run_cli("new", "96x64", base, "--gradient", "102030:f0e0d0").returncode, 0)
        step1 = self.path("s1.png")
        self.assertEqual(run_cli("filter", "blur", base, step1, "--sigma", "2").returncode, 0)
        step2 = self.path("s2.png")
        self.assertEqual(run_cli("resize", step1, step2, "--scale", "0.5", "--filter", "bilinear").returncode, 0)
        step3 = self.path("s3.png")
        self.assertEqual(run_cli("crop", step2, step3, "--x", "10", "--y", "5", "--width", "20", "--height", "20").returncode, 0)
        step4 = self.path("s4.png")
        self.assertEqual(run_cli("rotate", step3, step4, "--angle", "90").returncode, 0)
        step5 = self.path("s5.png")
        self.assertEqual(run_cli("flip", step4, step5, "--horizontal").returncode, 0)
        final = self.path("s6.png")
        res = run_cli("filter", "threshold", step5, final, "--level", "128")
        self.assertEqual(res.returncode, 0, res.stderr)
        w, h, px = pnglib.read_png(final)
        self.assertEqual((w, h), (20, 20))
        vals = set()
        for y in range(h):
            for x in range(w):
                r, g, b, a = pnglib.pixel(px, w, x, y)
                self.assertEqual(r, g)
                self.assertEqual(g, b)
                self.assertIn(r, (0, 255))
                vals.add(r)
        self.assertEqual(vals, {0, 255})

    def test_sample_landscape_ships_and_is_valid(self):
        self.assertTrue(SAMPLE.exists(), "apps/cgimp/samples/landscape.png missing")
        w, h, rgba = pnglib.read_png(SAMPLE)
        self.assertEqual((w, h), (960, 600))
        info = json.loads(run_cli("info", SAMPLE, "--json").stdout)
        self.assertEqual((info["width"], info["height"]), (960, 600))
        self.assertEqual(info["transparent"], 0)
        self.assertGreater(info["max"]["r"] - info["min"]["r"], 100)


class TestNegative(CliTestCase):
    def assertUsageError(self, res, needle=None):
        self.assertEqual(res.returncode, 2, f"expected exit 2, got {res.returncode}: {res.stdout} {res.stderr}")
        self.assertIn("cgimp:", res.stderr)
        if needle:
            self.assertIn(needle, res.stderr)

    def assertIoError(self, res):
        self.assertEqual(res.returncode, 1, f"expected exit 1, got {res.returncode}: {res.stdout} {res.stderr}")
        self.assertIn("cgimp:", res.stderr)

    def test_unknown_command_and_empty_usage(self):
        res = run_cli("frobnicate")
        self.assertEqual(res.returncode, 2)
        self.assertIn("unknown command", res.stderr)
        res = subprocess.run([str(BIN)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 2)
        self.assertIn("Usage:", res.stdout)

    def test_missing_input_file(self):
        out = self.path("o.png")
        self.assertIoError(run_cli("info", self.path("nope.png")))
        self.assertIoError(run_cli("filter", "blur", self.path("nope.png"), out))
        self.assertIoError(run_cli("resize", self.path("nope.png"), out, "--width", "4"))
        self.assertIoError(run_cli("crop", self.path("nope.png"), out, "--width", "2", "--height", "2"))
        self.assertIoError(run_cli("rotate", self.path("nope.png"), out, "--angle", "90"))
        self.assertIoError(run_cli("flip", self.path("nope.png"), out, "--horizontal"))
        self.assertIoError(run_cli("convert", self.path("nope.png"), out))

    def test_corrupt_input_file(self):
        bad = self.path("bad.png")
        Path(bad).write_bytes(b"\x89PNG\r\n\x1a\nthis is not really a png")
        out = self.path("o.png")
        res = run_cli("filter", "invert", bad, out)
        self.assertIoError(res)
        self.assertIn("cannot decode", res.stderr)
        self.assertFalse(Path(out).exists(), "must not write output on decode failure")

    def test_unknown_filter_and_bad_parameters(self):
        src = self.write("src.png", 4, 4, bytes(64))
        out = self.path("o.png")
        self.assertUsageError(run_cli("filter", "sharpenx", src, out), "unknown filter")
        self.assertUsageError(run_cli("filter", "blur", src, out, "--sigma", "-1"), "sigma")
        self.assertUsageError(run_cli("filter", "blur", src, out, "--sigma", "abc"), "number")
        self.assertUsageError(run_cli("filter", "blur", src, out, "--sigma", "0"))
        self.assertUsageError(run_cli("filter", "blur", src, out, "--bogus", "1"), "unknown option")
        self.assertUsageError(run_cli("filter", "levels", src, out, "--black", "200", "--white", "100"), "levels")
        self.assertUsageError(run_cli("filter", "levels", src, out, "--gamma", "0"), "levels")
        self.assertUsageError(run_cli("filter", "threshold", src, out, "--level", "300"), "threshold")
        self.assertUsageError(run_cli("filter", "brightness", src, out, "--delta", "2"), "brightness")
        self.assertUsageError(run_cli("filter", "contrast", src, out, "--amount", "-3"), "contrast")
        self.assertUsageError(run_cli("filter", "sharpen", src, out, "--amount", "0"))
        self.assertUsageError(run_cli("filter", "blur", src), "usage")

    def test_resize_negative(self):
        src = self.write("src.png", 4, 4, bytes(64))
        out = self.path("o.png")
        self.assertUsageError(run_cli("resize", src, out), "needs")
        self.assertUsageError(run_cli("resize", src, out, "--width", "0"))
        self.assertUsageError(run_cli("resize", src, out, "--scale", "-1"))
        self.assertUsageError(run_cli("resize", src, out, "--scale", "2", "--width", "8"), "cannot be combined")
        self.assertUsageError(run_cli("resize", src, out, "--width", "8", "--filter", "cubic"), "unknown resize filter")
        self.assertUsageError(run_cli("resize", src, out, "--width", "x"), "integer")

    def test_crop_and_rotate_and_flip_negative(self):
        src = self.write("src.png", 4, 4, bytes(64))
        out = self.path("o.png")
        self.assertUsageError(run_cli("crop", src, out, "--width", "2"), "height")
        self.assertUsageError(run_cli("crop", src, out, "--width", "0", "--height", "2"))
        res = run_cli("crop", src, out, "--x", "3", "--y", "3", "--width", "4", "--height", "4")
        self.assertUsageError(res, "outside")
        self.assertUsageError(run_cli("rotate", src, out), "angle")
        self.assertUsageError(run_cli("rotate", src, out, "--angle", "nan"), "number")
        self.assertUsageError(run_cli("rotate", src, out, "--angle", "90", "--bg", "zzz"), "colour")
        self.assertUsageError(run_cli("flip", src, out), "exactly one")
        self.assertUsageError(run_cli("flip", src, out, "--horizontal", "--vertical"), "exactly one")

    def test_new_convert_negative(self):
        out = self.path("o.png")
        self.assertUsageError(run_cli("new", "abc", out), "WxH")
        self.assertUsageError(run_cli("new", "0x10", out), "WxH")
        self.assertUsageError(run_cli("new", "16x16", out, "--color", "nope"), "colour")
        self.assertUsageError(run_cli("new", "16x16", out, "--gradient", "ff0000"), "FROM:TO")
        self.assertUsageError(run_cli("new", "16x16", self.path("o.gif")), "extension")
        src = self.write("src.png", 4, 4, bytes(64))
        self.assertUsageError(run_cli("convert", src, self.path("x.gif")), "extension")
        self.assertUsageError(run_cli("convert", src, out, "--quality", "101"), "quality")
        self.assertIoError(run_cli("convert", src, "/nonexistent_dir_cgimp/x.png"))


class TestGuiDummy(CliTestCase):
    """GUI end-to-end tests driving the real SDL event loop on the dummy video driver."""

    def copy_sample(self, name="sample.png"):
        dst = self.path(name)
        shutil.copyfile(SAMPLE, dst)
        return dst

    def test_gui_paint_save_and_state(self):
        src = self.copy_sample()
        out = self.path("painted.png")
        script = f"""
# brush stroke with the brush tool
open {src}
state
tool brush
color ff0000
size 10
drag 100 100 300 100
save {out}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertEqual(len(states), 2, res.stdout)
        self.assertEqual(states[0]["doc"], "960x600")
        self.assertEqual(states[0]["layers"], "1")
        self.assertEqual(states[1]["dirty"], "0")
        self.assertTrue(states[1]["path"].endswith("painted.png"))
        w, h, px = pnglib.read_png(out)
        ow, oh, orig = pnglib.read_png(src)
        self.assertEqual((w, h), (960, 600))
        for x in (110, 150, 200, 290):
            self.assertEqual(pnglib.pixel(px, w, x, 100), (255, 0, 0, 255), f"stroke centre at {x}")
        self.assertEqual(pnglib.pixel(px, w, 200, 105)[3], 255)
        self.assertNotEqual(pnglib.pixel(px, w, 200, 105)[:3], pnglib.pixel(orig, w, 200, 105)[:3], "soft edge should blend")
        self.assertLess(pnglib.pixel(px, w, 200, 105)[0], 255, "soft edge must not be fully covered")
        self.assertEqual(pnglib.pixel(px, w, 200, 85), pnglib.pixel(orig, w, 200, 85), "outside the stroke must be untouched")
        self.assertEqual(pnglib.pixel(px, w, 600, 300), pnglib.pixel(orig, w, 600, 300))

    def test_gui_pencil_eraser_and_undo_redo_keys(self):
        out = self.path("tools.png")
        after_undo = self.path("undo.png")
        after_redo = self.path("redo.png")
        after_erase = self.path("erase.png")
        script = f"""
new 64x64
color 0000ff
tool pencil
size 1
drag 10 10 30 10
save {out}
key ctrl+z
save {after_undo}
key ctrl+y
save {after_redo}
tool eraser
size 5
drag 10 10 30 10
save {after_erase}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        w, h, px = pnglib.read_png(out)
        self.assertEqual(pnglib.pixel(px, w, 20, 10), (0, 0, 255, 255))
        self.assertEqual(pnglib.pixel(px, w, 20, 11), (255, 255, 255, 255), "1px pencil must not spread")
        w, h, px = pnglib.read_png(after_undo)
        self.assertEqual(pnglib.pixel(px, w, 20, 10), (255, 255, 255, 255), "undo must restore the canvas")
        w, h, px = pnglib.read_png(after_redo)
        self.assertEqual(pnglib.pixel(px, w, 20, 10), (0, 0, 255, 255), "redo must reapply the stroke")
        w, h, px = pnglib.read_png(after_erase)
        self.assertEqual(pnglib.pixel(px, w, 20, 10)[3], 0, "eraser must clear to transparent")
        self.assertEqual(pnglib.pixel(px, w, 20, 15)[3], 255)

    def test_gui_fill_and_selection_and_clear(self):
        full = self.path("filled.png")
        sel = self.path("sel.png")
        cleared = self.path("cleared.png")
        script = f"""
new 48x48
color 00ff00
tool fill
click 10 10
save {full}
new 48x48
color ff0000
tool rect select
drag 8 8 24 24
action fill
save {sel}
action clear
save {cleared}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        w, h, px = pnglib.read_png(full)
        self.assertEqual(pnglib.pixel(px, w, 0, 0), (0, 255, 0, 255))
        self.assertEqual(pnglib.pixel(px, w, 47, 47), (0, 255, 0, 255))
        w, h, px = pnglib.read_png(sel)
        self.assertEqual(pnglib.pixel(px, w, 12, 12), (255, 0, 0, 255), "inside selection is filled")
        self.assertEqual(pnglib.pixel(px, w, 30, 30), (255, 255, 255, 255), "outside selection must stay white")
        self.assertEqual(pnglib.pixel(px, w, 5, 5), (255, 255, 255, 255))
        w, h, px = pnglib.read_png(cleared)
        self.assertEqual(pnglib.pixel(px, w, 12, 12)[3], 0, "clear inside selection makes pixels transparent")
        self.assertEqual(pnglib.pixel(px, w, 30, 30), (255, 255, 255, 255), "outside selection stays opaque")
        st = parse_state(res.stdout)
        self.assertEqual(st["sel"], "active")

    def test_gui_fill_respects_selection_and_lasso_selection(self):
        out = self.path("lasso.png")
        script = f"""
new 64x64
color 0000ff
tool lasso
mousedown 10 10
moveto 50 10
moveto 30 50
mouseup 30 50
tool fill
click 30 25
save {out}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        w, h, px = pnglib.read_png(out)
        self.assertEqual(pnglib.pixel(px, w, 30, 18), (0, 0, 255, 255), "inside lasso should fill")
        self.assertEqual(pnglib.pixel(px, w, 10, 45), (255, 255, 255, 255), "outside lasso stays white")
        self.assertEqual(pnglib.pixel(px, w, 5, 5), (255, 255, 255, 255), "top-left corner is outside the lasso")

    def test_gui_zoom_and_pan_do_not_change_pixels(self):
        src = self.copy_sample()
        out = self.path("zoom.png")
        script = f"""
open {src}
zoom 100
wheel 1
key b
zoomin
zoomout
fit
save {out}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual(bytes(pnglib.read_png(out)[2]), bytes(pnglib.read_png(src)[2]))
        st = parse_state(res.stdout)
        self.assertEqual(st["tool"], "Brush")

    def test_gui_empty_doc_tools_do_nothing(self):
        never = self.path("never.png")
        script = f"""
state
tool brush
drag 10 10 30 30
key ctrl+z
save {never}
tool fill
click 10 10
menu Edit Undo
menu Filters Invert
menu Image "Rotate 90 CW"
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertTrue(states)
        self.assertTrue(all(st["doc"] == "none" for st in states))
        self.assertFalse(Path(never).exists(), "saving with no document must not create a file")

    def test_gui_menus_and_filter_dialogs(self):
        src = self.copy_sample()
        blurred = self.path("blurred.png")
        restored = self.path("restored.png")
        thresh = self.path("thresh.png")
        rotated = self.path("rotated.png")
        script = f"""
open {src}
menu Filters "Gaussian Blur..."
type 1.5
key enter
dump {blurred}
state
menu Edit Undo
dump {restored}
menu Filters "Threshold..."
type 128
key enter
dump {thresh}
menu Edit Undo
menu Image "Rotate 90 CW"
dump {rotated}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertEqual(states[0]["doc"], "960x600")
        self.assertEqual(states[0]["dirty"], "1")
        self.assertEqual(states[1]["doc"], "600x960")
        ow, oh, orig = pnglib.read_png(src)
        bw, bh, bl = pnglib.read_png(blurred)
        self.assertEqual((bw, bh), (960, 600))
        diff = sum(abs(bl[i] - orig[i]) for i in range(0, len(orig), 397))
        self.assertGreater(diff, 1000, "blur dialog must change the image")
        rw, rh, re = pnglib.read_png(restored)
        self.assertEqual(bytes(re), bytes(orig), "Edit > Undo must restore the original pixels")
        tw, th, tp = pnglib.read_png(thresh)
        for i in range(0, tw * th, 997):
            r, g, b, a = tp[i * 4:i * 4 + 4]
            self.assertIn(r, (0, 255))
            self.assertEqual(r, g)
            self.assertEqual(g, b)
        rw, rh, rp = pnglib.read_png(rotated)
        self.assertEqual((rw, rh), (600, 960))
        # a 90 CW rotation maps source (x, y) to (h - 1 - y, x)
        for (x, y) in [(0, 0), (100, 50), (959, 599), (480, 300)]:
            self.assertEqual(pnglib.pixel(rp, rw, oh - 1 - y, x), pnglib.pixel(orig, ow, x, y))

    def test_gui_scale_crop_rotate_dialogs(self):
        src = self.copy_sample()
        out_crop = self.path("cropped.png")
        out_rot = self.path("rot.png")
        script = f"""
open {src}
menu Image "Scale Image..."
type "240 150"
key enter
state
select rect 10 20 50 40
menu Image "Crop to Selection"
state
dump {out_crop}
menu Image "Rotate..."
type 90
key enter
state
dump {out_rot}
menu Image "Flip Horizontal"
state
menu Edit Redo
menu Image "Flip Vertical"
menu Select All
menu Select Invert
menu Select None
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertEqual(states[0]["doc"], "240x150")
        self.assertEqual(states[1]["doc"], "50x40")
        self.assertEqual(states[2]["doc"], "40x50")
        self.assertEqual(states[3]["doc"], "40x50")
        w, h, px = pnglib.read_png(out_crop)
        self.assertEqual((w, h), (50, 40))
        w, h, px = pnglib.read_png(out_rot)
        self.assertEqual((w, h), (40, 50))

    def test_gui_layers_panel_buttons_and_palette(self):
        out1 = self.path("layers1.png")
        out2 = self.path("layers2.png")
        out3 = self.path("layers3.png")
        out4 = self.path("palette.png")
        # window is 1280x800; panel buttons are at fixed positions
        script = f"""
new 32x32
color ff0000
tool fill
click 4 4
uiclick 1058 755
state
color 0000ff
action fill
save {out1}
uiclick 1050 294
dump {out2}
uiclick 1050 294
dump {out3}
action layer-merge
state
uiclick 1112 88
tool fill
click 4 4
save {out4}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertEqual(states[0]["layers"], "2", res.stdout)
        self.assertEqual(states[1]["layers"], "1", res.stdout)
        w, h, px = pnglib.read_png(out1)
        self.assertEqual(pnglib.pixel(px, w, 4, 4), (0, 0, 255, 255), "top layer covers the red base")
        w, h, px = pnglib.read_png(out2)
        self.assertEqual(pnglib.pixel(px, w, 4, 4), (255, 0, 0, 255), "hiding the top layer reveals red")
        w, h, px = pnglib.read_png(out3)
        self.assertEqual(pnglib.pixel(px, w, 4, 4), (0, 0, 255, 255), "showing the top layer again reveals blue")
        w, h, px = pnglib.read_png(out4)
        self.assertEqual(pnglib.pixel(px, w, 4, 4), (0xe5, 0x39, 0x35, 255), "palette click selects #e53935")

    def test_gui_tool_strip_click_and_size_buttons(self):
        script = """
new 16x16
uiclick 26 64
state
uiclick 26 202
state
uiclick 1153 205
uiclick 1153 205
state
"""
        # tool buttons: i=0 Move -> centre (26, 64); i=3 Brush -> (26, 202)
        # size '+' button: x = px(1028)+168+12 = 1208, y = 36+158+11 = 205
        script = script.replace("uiclick 1153 205", "uiclick 1208 205")
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertEqual(states[0]["tool"], "Move")
        self.assertEqual(states[1]["tool"], "Brush")

    def test_gui_save_as_open_dialogs_and_errors(self):
        src = self.copy_sample()
        saved = self.path("dialog_saved.png")
        script = f"""
open {src}
menu File "Save As..."
type {saved}
key enter
state
menu File "New..."
type 40x30
key enter
state
menu File "Open..."
type {src}
key enter
state
menu File "Open..."
type /nonexistent/cgimp_missing.png
key enter
key n
state
key escape
key n
state
menu File "New..."
type nonsense
key enter
key r
state
key escape
key v
state
menu File "New..."
type 20x10
key enter
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertTrue(states[0]["path"].endswith("dialog_saved.png"), res.stdout)
        self.assertEqual(states[0]["dirty"], "0")
        self.assertTrue(os.path.exists(saved))
        self.assertEqual(states[1]["doc"], "40x30")
        self.assertEqual(states[2]["doc"], "960x600")
        # failed open keeps the current document and leaves the dialog open (key n is swallowed)
        self.assertEqual(states[3]["doc"], "960x600")
        self.assertEqual(states[3]["tool"], "Brush")
        # after Esc, the tool key works again
        self.assertEqual(states[4]["tool"], "Pencil")
        # invalid "new" input keeps the dialog open, so 'r' is swallowed again
        self.assertEqual(states[5]["tool"], "Pencil")
        self.assertEqual(states[6]["tool"], "Move")
        self.assertEqual(states[7]["doc"], "20x10")

    def test_gui_screenshot_has_editor_chrome(self):
        src = self.copy_sample()
        shot = self.path("shot.png")
        script = f"""
open {src}
wait 2
shot {shot}
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertTrue(os.path.exists(shot))
        w, h, px = pnglib.read_png(shot)
        self.assertEqual((w, h), (1280, 800))
        # top bar background at (600, 18)
        top = pnglib.pixel(px, w, 640, 18)
        self.assertEqual(top[:3], (24, 26, 33), "top bar colour")
        # right panel background at (1200, 700)
        panel = pnglib.pixel(px, w, 1240, 700)
        self.assertEqual(panel[:3], (26, 28, 36), "panel colour")
        # tool strip background at (4, 700)
        strip = pnglib.pixel(px, w, 4, 700)
        self.assertEqual(strip[:3], (28, 30, 38), "tool strip colour")
        # the canvas region must contain many distinct colours (the photo is drawn)
        colours = set()
        for y in range(150, 700, 7):
            for x in range(80, 1000, 7):
                colours.add(pnglib.pixel(px, w, x, y)[:3])
        self.assertGreater(len(colours), 200, "canvas should show the image")

    def test_gui_shot_flag_writes_frame_and_exits(self):
        src = self.copy_sample()
        shot = self.path("flag_shot.png")
        env = dict(os.environ)
        env["SDL_VIDEO_DRIVER"] = "dummy"
        res = subprocess.run([str(BIN), "gui", str(src), "--shot", str(shot)], capture_output=True, text=True,
                             cwd=PROJECT, timeout=60, env=env)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertTrue(os.path.exists(shot))
        w, h, _ = pnglib.read_png(shot)
        self.assertEqual((w, h), (1280, 800))

    def test_gui_layer_operations_and_history(self):
        out1 = self.path("h1.png")
        out2 = self.path("h2.png")
        out3 = self.path("h3.png")
        script = f"""
new 24x24
color 111111
tool fill
click 4 4
action layer-add
color 222222
action fill
action layer-dup
color 333333
action fill
state
dump {out1}
undo
undo
undo
dump {out2}
state
action layer-del
state
dump {out3}
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        states = [parse_state(line) for line in res.stdout.splitlines() if line.startswith("state ")]
        self.assertEqual(states[0]["layers"], "3")
        self.assertEqual(states[1]["layers"], "2")
        self.assertEqual(states[2]["layers"], "1")
        w, h, px = pnglib.read_png(out1)
        self.assertEqual(pnglib.pixel(px, w, 3, 3), (0x33, 0x33, 0x33, 255))
        w, h, px = pnglib.read_png(out2)
        self.assertEqual(pnglib.pixel(px, w, 3, 3), (0x11, 0x11, 0x11, 255), "three undos undo the fill, duplicate and top fill")
        w, h, px = pnglib.read_png(out3)
        self.assertEqual(pnglib.pixel(px, w, 3, 3), (0x11, 0x11, 0x11, 255))

    def test_gui_move_tool_moves_layer_and_selection(self):
        out1 = self.path("m1.png")
        out2 = self.path("m2.png")
        script = f"""
new 32x32
color ff0000
tool pencil
size 1
drag 5 5 5 5
tool move
drag 6 6 16 6
dump {out1}
state
new 32x32
color ff0000
tool pencil
size 1
drag 5 5 5 5
tool rect select
drag 0 0 12 12
tool move
drag 4 4 14 4
dump {out2}
state
"""
        res = run_gui_script(script, self.tmp)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        w, h, px = pnglib.read_png(out1)
        # single red pixel was at (5,5); moving the whole layer by (10,0) puts it at (15,5)
        self.assertEqual(pnglib.pixel(px, w, 15, 5), (255, 0, 0, 255), "move tool shifts layer pixels")
        self.assertEqual(pnglib.pixel(px, w, 5, 5)[3], 0, "the vacated area of the layer is transparent")
        self.assertEqual(pnglib.pixel(px, w, 25, 25), (255, 255, 255, 255))
        w, h, px = pnglib.read_png(out2)
        # the red pixel inside the lifted selection moved along with the selected white pixels
        self.assertEqual(pnglib.pixel(px, w, 15, 5), (255, 0, 0, 255), "selection move carries selected pixels")
        self.assertEqual(pnglib.pixel(px, w, 25, 25), (255, 255, 255, 255), "pixels outside the selection are untouched")
        self.assertEqual(pnglib.pixel(px, w, 15, 9), (255, 255, 255, 255))
        self.assertEqual(pnglib.pixel(px, w, 4, 20), (255, 255, 255, 255))


class TestGuiWindowMac(unittest.TestCase):
    """Real macOS SDL3 window (Cocoa video driver, no dummy driver)."""

    @unittest.skipUnless(sys.platform == "darwin", "real window test runs on macOS only")
    def test_real_window_renders_scripted_session(self):
        if os.environ.get("CGIMP_SKIP_GUI") == "1":
            self.skipTest("CGIMP_SKIP_GUI=1")
        tmp = tempfile.mkdtemp(prefix="cgimp_realwin_")
        try:
            shot = Path(tmp) / "realwin.png"
            script = Path(tmp) / "realwin.cgscript"
            script.write_text(f"open {SAMPLE}\nwait 4\nselect rect 20 20 40 40\nshot {shot}\nstate\n")
            env = dict(os.environ)
            env.pop("SDL_VIDEO_DRIVER", None)
            res = subprocess.run([str(BIN), "gui", "--script", str(script)], capture_output=True, text=True,
                                 cwd=PROJECT, timeout=90, env=env)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            st = parse_state(res.stdout)
            self.assertEqual(st["doc"], "960x600")
            self.assertEqual(st["sel"], "active")
            self.assertTrue(shot.exists(), "real-window framebuffer screenshot missing")
            w, h, px = pnglib.read_png(shot)
            self.assertGreaterEqual(w, 1024)
            self.assertLessEqual(w, 1280)
            self.assertGreaterEqual(h, 600)
            self.assertLessEqual(h, 800)
            self.assertEqual(pnglib.pixel(px, w, 640, 18)[:3], (24, 26, 33), "top bar of the real window")
            colours = set()
            for y in range(150, min(700, h - 30), 11):
                for x in range(80, min(1000, w - 40), 11):
                    colours.add(pnglib.pixel(px, w, x, y)[:3])
            self.assertGreater(len(colours), 150, "real window canvas should show the image")
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    @unittest.skipUnless(sys.platform == "darwin", "real window test runs on macOS only")
    def test_real_window_opens_with_title(self):
        if os.environ.get("CGIMP_SKIP_GUI") == "1":
            self.skipTest("CGIMP_SKIP_GUI=1")
        tmp = tempfile.mkdtemp(prefix="cgimp_win_")
        sample_copy = Path(tmp) / "landscape.png"
        shutil.copyfile(SAMPLE, sample_copy)
        env = dict(os.environ)
        env.pop("SDL_VIDEO_DRIVER", None)
        proc = subprocess.Popen([str(BIN), "gui", str(sample_copy)], stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, cwd=PROJECT, env=env)
        try:
            title = ""
            for _ in range(40):
                time.sleep(0.25)
                script = (
                    'tell application "System Events" to tell (first process whose unix id is '
                    f'{proc.pid}) to get name of window 1'
                )
                r = subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
                if r.returncode == 0 and r.stdout.strip():
                    title = r.stdout.strip()
                    break
            if not title:
                self.skipTest("could not query the window title (System Events access unavailable)")
            self.assertIn("cgimp", title)
            self.assertIn("landscape.png", title)
            self.assertIsNone(proc.poll(), "cgimp gui exited early")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
