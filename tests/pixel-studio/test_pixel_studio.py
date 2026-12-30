"""End-to-end tests for pixel-studio — Modern C+ port of the Goose Pixel Studio app.

Headless (SDL_VIDEO_DRIVER=dummy):
  * --selftest validates sprite/brush/mirror/flood-fill/undo-redo/export logic
  * --script drives real clicks, drags, keys and typing through the UI loop
  * --shot writes a real PNG frame (mascot, palette, preview)
The suite has zero external dependencies; PNGs are decoded with zlib.
"""
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "apps", "pixel-studio")
BIN = os.path.join(PROJ, "bin", "pixel-studio")

# Layout coordinates (980x640 window, logical pixels) mirrored from src/main.cp
TOP = {
    "16x16": (267.5, 27.0),
    "24x24": (374.5, 27.0),
    "Grid": (481.5, 27.0),
    "Undo": (584.0, 27.0),
    "Redo": (682.0, 27.0),
    "Clear": (780.0, 27.0),
    "Export...": (900.5, 27.0),
}
LEFT = {
    "Brush": (96.6, 110.0),
    "Eraser": (96.6, 154.0),
    "Fill Bucket": (96.6, 198.0),
    "Eyedropper": (96.6, 242.0),
    "1px": (57.3, 315.0),
    "2px": (135.9, 315.0),
    "Mirror": (96.6, 357.0),
    "Goose Sprite": (96.6, 430.0),
}
PALETTE = {
    "deep_ink": (742.2, 339.0),
    "white": (805.0, 339.0),
    "crimson": (742.2, 373.0),
    "tangerine": (805.0, 373.0),
    "gold": (867.8, 373.0),
    "azure": (867.8, 407.0),
    "sky_glow": (930.6, 441.0),
}
SLIDER_Y = {"red": 474.0, "green": 506.0, "blue": 538.0}
SLIDER_X0 = 766.8
SLIDER_W = 155.2
DIALOG = {
    "name": (550.0, 228.0),
    "png16": (330.0, 288.0),
    "png1": (490.0, 288.0),
    "ppm": (650.0, 288.0),
    "desktop": (370.0, 350.0),
    "folder": (610.0, 350.0),
    "save": (370.0, 421.0),
    "close": (610.0, 421.0),
}


def cell(i, j, grid=16):
    side = min(471.6, 512.0)
    c = side / grid
    gx0 = 207.2 + (471.6 - side) * 0.5
    gy0 = 90.2 + (528.0 - side) * 0.5
    return (gx0 + (i + 0.5) * c, gy0 + (j + 0.5) * c)


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "binary must exist after build.sh"


def run(args, timeout=180, cwd=ROOT):
    ensure_built()
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy")
    return subprocess.run([BIN] + args, capture_output=True, text=True,
                          timeout=timeout, cwd=cwd, env=env)


def read_png(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    assert data[12:16] == b"IHDR", "missing IHDR"
    w, h = struct.unpack(">II", data[16:24])
    return data, w, h


def png_rgb(path):
    with open(path, "rb") as f:
        data = f.read()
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


def states_from_output(out):
    return [json.loads(l[6:]) for l in out.splitlines() if l.startswith("STATE ")]


class PixelStudioTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def script(self, lines, cwd=ROOT):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "s.cui")
            with open(p, "w") as f:
                f.write("\n".join(lines) + "\n")
            r = run(["--script", p], cwd=cwd)
            self.assertEqual(r.returncode, 0, r.stderr)
            return r

    def click(self, xy):
        return f"click {xy[0]} {xy[1]}"

    # ---- CLI ----

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (13 checks, 13 passed, 0 failed)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)
        self.assertIn("PASS mirror-X brush symmetry", r.stdout)
        self.assertIn("PASS PNG file export writes a valid PNG signature", r.stdout)

    def test_help_lists_flags(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ("--selftest", "--demo", "--frames", "--shot", "--script",
                     "--bench", "--export-test", "--help"):
            self.assertIn(flag, r.stdout)

    def test_startup_state(self):
        r = self.script(["run state"])
        st = states_from_output(r.stdout)[0]
        self.assertEqual(st["grid"], 16)
        self.assertEqual(st["tool"], "brush")
        self.assertEqual(st["brush_size"], 1)
        self.assertFalse(st["mirror_x"])
        self.assertTrue(st["show_grid"])
        self.assertEqual((st["r"], st["g"], st["b"]), (249, 115, 22))
        self.assertEqual(st["hex"], "#F97316")
        self.assertEqual(st["painted"], 256)
        self.assertGreaterEqual(st["hist_len"], 1)
        self.assertFalse(st["dialog"])

    # ---- Top bar / tool rail ----

    def test_tool_and_option_buttons(self):
        r = self.script([
            self.click(LEFT["Eraser"]), "wait 1", "run state",
            self.click(LEFT["Fill Bucket"]), "wait 1", "run state",
            self.click(LEFT["Eyedropper"]), "wait 1", "run state",
            self.click(LEFT["Brush"]), "wait 1", "run state",
            self.click(LEFT["2px"]), "wait 1", "run state",
            self.click(LEFT["1px"]), "wait 1", "run state",
            self.click(LEFT["Mirror"]), "wait 1", "run state",
            self.click(LEFT["Mirror"]), "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual([s["tool"] for s in st],
                         ["eraser", "fill", "picker", "brush", "brush", "brush", "brush", "brush"])
        self.assertEqual([s["brush_size"] for s in st], [1, 1, 1, 1, 2, 1, 1, 1])
        self.assertEqual([s["mirror_x"] for s in st],
                         [False, False, False, False, False, False, True, False])

    def test_grid_toggle_and_canvas_sizes(self):
        r = self.script([
            self.click(TOP["Grid"]), "wait 1", "run state",
            self.click(TOP["Grid"]), "wait 1", "run state",
            self.click(TOP["24x24"]), "wait 1", "run state",
            self.click(TOP["16x16"]), "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual([s["show_grid"] for s in st], [False, True, True, True])
        self.assertEqual([s["grid"] for s in st], [16, 16, 24, 16])
        self.assertGreater(st[2]["hist_pos"], st[1]["hist_pos"])

    # ---- Palette / sliders ----

    def test_palette_selection_and_eraser_reset(self):
        r = self.script([
            f"click {PALETTE['crimson'][0]} {PALETTE['crimson'][1]}", "wait 1", "run state",
            f"click {PALETTE['azure'][0]} {PALETTE['azure'][1]}", "wait 1", "run state",
            self.click(LEFT["Eraser"]), "wait 1",
            f"click {PALETTE['gold'][0]} {PALETTE['gold'][1]}", "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["hex"], "#EF4444")
        self.assertEqual(st[1]["hex"], "#3B82F6")
        self.assertEqual(st[2]["hex"], "#FACC15")
        self.assertEqual(st[2]["tool"], "brush", "picking a palette colour leaves Eraser")

    def test_rgb_slider_drag(self):
        x = SLIDER_X0 + SLIDER_W * 0.75
        r = self.script([
            f"down {x:.1f} {SLIDER_Y['red']}", "wait 1",
            f"up {x:.1f} {SLIDER_Y['red']}", "wait 1", "run state",
            f"down {SLIDER_X0 + SLIDER_W * 0.25:.1f} {SLIDER_Y['green']}", "wait 1",
            f"up {SLIDER_X0 + SLIDER_W * 0.25:.1f} {SLIDER_Y['green']}", "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertGreater(st[0]["r"], 180)
        self.assertLess(st[0]["r"], 205)
        self.assertEqual(st[0]["g"], 115)
        self.assertGreater(st[1]["g"], 50)
        self.assertLess(st[1]["g"], 80)

    # ---- Canvas painting ----

    def test_paint_drag_undo_redo(self):
        h = cell(2, 3)
        r = self.script([
            self.click(TOP["Clear"]), "wait 1", "run state",
            "run state",
            f"down {cell(0, 0)[0]:.1f} {cell(0, 0)[1]:.1f}", "wait 1",
            f"move {h[0]:.1f} {h[1]:.1f}", "wait 1",
            f"up {h[0]:.1f} {h[1]:.1f}", "wait 1", "run state",
            self.click(TOP["Undo"]), "wait 1", "run state",
            self.click(TOP["Redo"]), "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["painted"], 0)
        self.assertEqual(st[0]["status"], "Canvas cleared.")
        self.assertEqual(st[2]["painted"], 2)
        self.assertNotEqual(st[2]["hash"], st[0]["hash"])
        self.assertEqual(st[3]["painted"], 0)
        self.assertEqual(st[3]["hash"], st[0]["hash"])
        self.assertEqual(st[3]["status"], "Undo applied.")
        self.assertEqual(st[4]["painted"], 2)
        self.assertEqual(st[4]["hash"], st[2]["hash"])
        self.assertEqual(st[4]["status"], "Redo applied.")

    def test_mirror_x_brush_symmetry(self):
        r = self.script([
            self.click(TOP["Clear"]), "wait 1", "run state",
            self.click(LEFT["Mirror"]), "wait 1",
            f"click {cell(2, 3)[0]:.1f} {cell(2, 3)[1]:.1f}", "wait 1", "run state",
            self.click(LEFT["2px"]), "wait 1",
            f"click {cell(0, 0)[0]:.1f} {cell(0, 0)[1]:.1f}", "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[1]["painted"], 2, "Mirror X paints the mirrored cell too")
        self.assertEqual(st[2]["painted"], 2 + 8, "2px + mirror paints an 8-cell mirrored block")

    def test_flood_fill_and_picker(self):
        r = self.script([
            self.click(TOP["Clear"]), "wait 1",
            self.click(LEFT["Fill Bucket"]), "wait 1",
            f"click {cell(0, 0)[0]:.1f} {cell(0, 0)[1]:.1f}", "wait 1", "run state",
            self.click(TOP["Undo"]), "wait 1", "run state",
            self.click(TOP["24x24"]), "wait 1",
            self.click(TOP["Clear"]), "wait 1",
            f"click {cell(0, 0, 24)[0]:.1f} {cell(0, 0, 24)[1]:.1f}", "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["painted"], 256)
        self.assertEqual(st[0]["status"], "Flood filled 256 cells.")
        self.assertEqual(st[1]["painted"], 0)
        self.assertEqual(st[2]["grid"], 24)
        self.assertEqual(st[2]["painted"], 576)
        self.assertEqual(st[2]["status"], "Flood filled 576 cells.")

    def test_eyedropper_picks_pixel_colour(self):
        r = self.script([
            self.click(LEFT["Eyedropper"]), "wait 1",
            f"click {cell(0, 0)[0]:.1f} {cell(0, 0)[1]:.1f}", "wait 1", "run state",
            self.click(LEFT["Eyedropper"]), "wait 1",
            f"click {cell(5, 0)[0]:.1f} {cell(5, 0)[1]:.1f}", "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["hex"], "#1E293E", "sky pixel picked from the sprite corner")
        self.assertEqual(st[0]["tool"], "brush", "Eyedropper returns to Brush")
        self.assertTrue(st[0]["status"].startswith("Picked #"))
        self.assertEqual(st[1]["hex"], "#EF4444", "red cap pixel picked")

    def test_eraser_removes_painted_cells(self):
        r = self.script([
            self.click(TOP["Clear"]), "wait 1",
            f"click {cell(2, 3)[0]:.1f} {cell(2, 3)[1]:.1f}", "wait 1", "run state",
            self.click(LEFT["Eraser"]), "wait 1",
            f"click {cell(2, 3)[0]:.1f} {cell(2, 3)[1]:.1f}", "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["painted"], 1)
        self.assertEqual(st[1]["painted"], 0)

    def test_sprite_preset_restores_mascot(self):
        r = self.script([
            "run state",
            self.click(TOP["Clear"]), "wait 1", "run state",
            self.click(LEFT["Goose Sprite"]), "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["painted"], 256)
        self.assertEqual(st[1]["painted"], 0)
        self.assertEqual(st[2]["painted"], 256)
        self.assertEqual(st[2]["hash"], st[0]["hash"])
        self.assertEqual(st[2]["status"], "Loaded 16x16 Goose Mascot preset.")

    def test_undo_at_oldest_and_redo_at_newest_are_noops(self):
        r = self.script([
            self.click(TOP["Undo"]), "wait 1", "run state",
            self.click(TOP["Redo"]), "wait 1", "run state",
        ])
        st = states_from_output(r.stdout)
        self.assertEqual(st[0]["hist_pos"], st[1]["hist_pos"])
        self.assertEqual(st[1]["hist_pos"], 1)

    # ---- Export dialog ----

    def test_export_dialog_png_16x(self):
        with tempfile.TemporaryDirectory() as tmp:
            r = self.script([
                self.click(TOP["Export..."]), "wait 1", "run state",
                f"click {DIALOG['folder'][0]} {DIALOG['folder'][1]}", "wait 1",
                f"click {DIALOG['name'][0]} {DIALOG['name'][1]}", "wait 1",
                "type _hero", "wait 1", "run state",
                f"click {DIALOG['save'][0]} {DIALOG['save'][1]}", "wait 1",
                "run state",
            ], cwd=tmp)
            st = states_from_output(r.stdout)
            self.assertTrue(st[0]["dialog"])
            self.assertEqual(st[0]["fmt"], "png16")
            self.assertFalse(st[1]["to_desktop"])
            self.assertEqual(st[1]["name"], "goose_sprite_hero")
            self.assertTrue(st[2]["status"].startswith("Exported -> "))
            out = os.path.join(tmp, "goose_sprite_hero.png")
            self.assertTrue(os.path.exists(out), "PNG export file must exist")
            data, w, h = read_png(out)
            self.assertEqual((w, h), (256, 256))
            w2, h2, rgb = png_rgb(out)
            colours = set(rgb[i:i + 3] for i in range(0, len(rgb), 3 * 53))
            self.assertGreater(len(colours), 3, "exported PNG should have sprite colours")
            self.assertIn("Exported sprite:", r.stdout)

    def test_export_dialog_png_1x_and_ppm(self):
        with tempfile.TemporaryDirectory() as tmp:
            r = self.script([
                self.click(TOP["Export..."]), "wait 1",
                f"click {DIALOG['png1'][0]} {DIALOG['png1'][1]}", "wait 1",
                f"click {DIALOG['folder'][0]} {DIALOG['folder'][1]}", "wait 1",
                f"click {DIALOG['save'][0]} {DIALOG['save'][1]}", "wait 1", "run state",
                f"click {DIALOG['ppm'][0]} {DIALOG['ppm'][1]}", "wait 1",
                f"click {DIALOG['save'][0]} {DIALOG['save'][1]}", "wait 1", "run state",
                f"click {DIALOG['close'][0]} {DIALOG['close'][1]}", "wait 1", "run state",
            ], cwd=tmp)
            st = states_from_output(r.stdout)
            self.assertEqual(st[0]["fmt"], "png1")
            self.assertTrue(os.path.exists(os.path.join(tmp, "goose_sprite.png")))
            _, w, h = read_png(os.path.join(tmp, "goose_sprite.png"))
            self.assertEqual((w, h), (16, 16))
            self.assertEqual(st[1]["fmt"], "ppm")
            ppm_path = os.path.join(tmp, "goose_sprite.ppm")
            with open(ppm_path, "rb") as f:
                ppm = f.read()
            hdr = b"P6\n16 16\n255\n"
            self.assertTrue(ppm.startswith(hdr))
            self.assertEqual(len(ppm), len(hdr) + 16 * 16 * 3)
            self.assertFalse(st[2]["dialog"], "Close dismisses the dialog")

    def test_escape_closes_dialog_then_quits(self):
        r = self.script([
            self.click(TOP["Export..."]), "wait 1", "run state",
            "key escape", "wait 1",
            "run state",
            "key escape", "wait 1",
            "run state",
        ])
        out = r.stdout
        st = [json.loads(l[6:]) for l in out.splitlines() if l.startswith("STATE ")]
        # the last "run state" after the second escape may not print; check what did
        self.assertTrue(st[0]["dialog"])
        self.assertFalse(st[1]["dialog"], "first Escape closes the dialog")
        self.assertEqual(len(st), 2, "second Escape quits before the next state prints")
        self.assertEqual(r.returncode, 0)

    def test_scripted_shot_after_interaction(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "edited.png")
            r = self.script([
                self.click(TOP["Clear"]), "wait 1",
                self.click(LEFT["Mirror"]), "wait 1",
                self.click(LEFT["2px"]), "wait 1",
                f"click {cell(2, 3)[0]:.1f} {cell(2, 3)[1]:.1f}", "wait 1",
                f"shot {out}",
            ])
            data, w, h = read_png(out)
            self.assertEqual((w, h), (980, 640))
            w2, h2, rgb = png_rgb(out)
            self.assertIn("screenshot", r.stdout)
            colours = set(rgb[i:i + 3] for i in range(0, len(rgb), 3 * 101))
            self.assertGreater(len(colours), 12)

    # ---- Screenshots ----

    def test_demo_screenshot_png(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "px.png")
            r = run(["--demo", "--frames", "3", "--shot", out])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("980x640", r.stdout)
            data, w, h = read_png(out)
            self.assertEqual((w, h), (980, 640))
            self.assertEqual(data[24], 8, "8-bit PNG")
            w2, h2, rgb = png_rgb(out)
            colours = set(rgb[i:i + 3] for i in range(0, len(rgb), 3 * 97))
            self.assertGreater(len(colours), 12, "screenshot should not be blank")

            def count(pred):
                n = 0
                for y in range(0, h2, 2):
                    for x in range(0, w2, 2):
                        i = (y * w2 + x) * 3
                        if pred(rgb[i], rgb[i + 1], rgb[i + 2]):
                            n += 1
                return n

            red_cap = count(lambda r_, g_, b_: r_ > 220 and 45 < g_ < 100 and 45 < b_ < 100)
            self.assertGreater(red_cap, 100, "red cap pixels should be on the canvas")
            orange = count(lambda r_, g_, b_: r_ > 230 and 95 < g_ < 135 and b_ < 50)
            self.assertGreater(orange, 100, "orange beak/feet + active swatch")
            r_, g_, b_ = rgb[0:3]
            self.assertTrue(r_ < 40 and g_ < 40 and b_ < 50, "dark window background")

    def test_export_test_flag(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "mascot.png")
            r = run(["--export-test", out])
            self.assertEqual(r.returncode, 0, r.stderr)
            data, w, h = read_png(out)
            self.assertEqual((w, h), (256, 256))
            self.assertGreater(len(data), 500)

    # ---- Benchmark / dist ----

    def test_bench_json(self):
        r = run(["--bench", "40"])
        self.assertEqual(r.returncode, 0, r.stderr)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(row["frames"], 40)
        self.assertGreater(row["ms_per_frame"], 0.0)
        self.assertGreater(row["fps"], 1.0)

    def test_dist_binary_exists(self):
        if sys.platform == "darwin" and os.uname().machine == "arm64":
            self.assertTrue(os.path.exists(
                os.path.join(PROJ, "dist", "pixel-studio-macos-arm64")))


if __name__ == "__main__":
    unittest.main()
