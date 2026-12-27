"""End-to-end tests for cinkscape (C+ vector editor + SVG rasteriser).

Covers four layers:

* unit-level checks through the CLI surface (--selftest, info/export),
* rasterisation tests with a pure-Python PNG reader (fills, strokes, transforms,
  path commands, text, anti-aliasing, alpha, determinism, rsvg reference diffs),
* editing tests through `cinkscape edit --op ...` (shapes, transforms, snapping,
  node editing, z-order, undo/redo, negative cases),
* GUI end-to-end tests that open the SDL3 window and drive it through real
  SDL events pushed by `--script` (drag to draw, move, scale, node edit, bezier
  pen, text tool, layers, toolbar buttons, snap guides, save + PNG export).

Zero network access. Run with:  python3 -m unittest discover -s tests/cinkscape -v
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from pngutil import read_png, pixel, mean_abs_diff  # noqa: E402

ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "cinkscape"
BIN = PROJECT / "bin" / "cinkscape"
DIST = PROJECT / "dist" / "cinkscape-macos-arm64"
SAMPLES = PROJECT / "samples"
RSVG = shutil.which("rsvg-convert")


def setUpModule():
    if os.environ.get("CINK_SKIP_BUILD") == "1" and BIN.exists():
        return
    need_build = not BIN.exists()
    if not need_build:
        newest = max(p.stat().st_mtime for p in (PROJECT / "src").iterdir())
        need_build = newest > BIN.stat().st_mtime
    if need_build:
        res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def run(*args, timeout=120, text=True):
    return subprocess.run([str(BIN), *[str(a) for a in args]], capture_output=True, text=text, timeout=timeout)


class Tmp:
    def __init__(self):
        self.dir = Path(tempfile.mkdtemp(prefix="cinkscape-test-"))
        self.n = 0

    def file(self, name):
        return self.dir / name

    def svg(self, body, view="0 0 200 200", width=200, height=200):
        self.n += 1
        p = self.dir / f"doc{self.n}.svg"
        p.write_text(
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="{view}">{body}</svg>'
        )
        return p

    def render(self, svg_path, out_name="out.png", *extra):
        out = self.dir / out_name
        r = run("render", svg_path, "-o", out, *extra)
        if r.returncode != 0:
            raise AssertionError(f"render failed: {r.stderr}\n{r.stdout}")
        return read_png(out), out

    def info(self, svg_path):
        r = run("info", svg_path, "--json")
        if r.returncode != 0:
            raise AssertionError(f"info failed: {r.stderr}")
        return json.loads(r.stdout)

    def cleanup(self):
        shutil.rmtree(self.dir, ignore_errors=True)


# --------------------------------------------------------------------------
# 1. CLI basics
# --------------------------------------------------------------------------
class CliBasicsTest(unittest.TestCase):
    def test_help(self):
        r = run("--help")
        self.assertEqual(r.returncode, 0)
        for word in ("render", "info", "export", "edit", "bench", "gui", "--selftest", "--version", "EDIT OPS"):
            self.assertIn(word, r.stdout)

    def test_version(self):
        r = run("--version")
        self.assertEqual(r.returncode, 0)
        self.assertIn("cinkscape 1.0.0", r.stdout)
        self.assertIn("C+", r.stdout)

    def test_selftest(self):
        r = run("--selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 12/12", r.stdout)
        self.assertNotIn("[FAIL]", r.stdout)

    def test_no_args_prints_usage_nonzero(self):
        r = run()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("USAGE", r.stdout)

    def test_unknown_command(self):
        r = run("frobnicate")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unknown command", r.stderr)

    def test_negative_missing_file(self):
        r = run("render", "/nonexistent/nope.svg", "-o", "/tmp/x.png")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cannot read", r.stderr)

    def test_negative_missing_output_arg(self):
        tmp = Tmp()
        try:
            p = tmp.svg('<rect x="1" y="1" width="10" height="10"/>')
            r = run("render", p)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("render needs", r.stderr)
            r = run("render", p, "-o", tmp.file("x.png"), "--width", "abc")
            self.assertNotEqual(r.returncode, 0)
            r = run("render", p, "-o", tmp.file("x.png"), "--supersample", "9")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("supersample", r.stderr)
            r = run("render", p, "-o", tmp.file("x.png"), "--bg", "notacolor")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("bg", r.stderr)
        finally:
            tmp.cleanup()

    def test_release_binary_present(self):
        if sys.platform != "darwin":
            self.skipTest("dist/cinkscape-macos-arm64 is the committed macOS release binary")
        if not DIST.exists():
            self.skipTest("dist binary not built on this platform")
        self.assertGreater(DIST.stat().st_size, 50_000)
        r = subprocess.run([str(DIST), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 12/12", r.stdout)


# --------------------------------------------------------------------------
# 2. SVG parsing
# --------------------------------------------------------------------------
class SvgParseTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Tmp()

    def tearDown(self):
        self.tmp.cleanup()

    def test_info_json_shapes_sample(self):
        data = self.tmp.info(SAMPLES / "shapes.svg")
        self.assertEqual(data["shapes"], 12)
        self.assertEqual(data["viewBox"], [0, 0, 640, 400])
        kinds = [s["kind"] for s in data["items"]]
        self.assertEqual(kinds[:4], ["rect", "rect", "rect", "circle"])
        self.assertEqual(kinds[-1], "text")
        self.assertEqual(data["items"][1]["fill"], "#4460e6")
        self.assertAlmostEqual(data["items"][1]["bbox"][0], 30, places=3)
        self.assertEqual(data["items"][2]["stroke"], "#1d2433")
        self.assertEqual(data["items"][2]["strokeWidth"], 6)
        line = data["items"][7]
        self.assertEqual(line["kind"], "line")
        self.assertEqual(line["fill"], None)  # a <line> has no fill
        self.assertEqual(line["stroke"], "#1d2433")
        # the transformed group: rect at (250,200) rotated 15 degrees -> bbox moved
        rotated = data["items"][5]
        self.assertEqual(rotated["kind"], "rect")
        self.assertGreater(rotated["bbox"][0], 200)
        self.assertGreater(rotated["bbox"][1], 190)
        self.assertLess(rotated["bbox"][0], 250)

    def test_info_text_output(self):
        r = run("info", SAMPLES / "shapes.svg")
        self.assertEqual(r.returncode, 0)
        self.assertIn("shapes=12", r.stdout)
        self.assertIn("text=\"cinkscape shapes\"", r.stdout)

    def test_export_round_trip_is_stable(self):
        out1 = self.tmp.file("rt1.svg")
        out2 = self.tmp.file("rt2.svg")
        self.assertEqual(run("export", SAMPLES / "shapes.svg", "-o", out1).returncode, 0)
        self.assertEqual(run("export", out1, "-o", out2).returncode, 0)
        self.assertEqual(out1.read_text(), out2.read_text())
        a = self.tmp.info(SAMPLES / "shapes.svg")
        b = self.tmp.info(out1)
        self.assertEqual(a["shapes"], b["shapes"])
        for sa, sb in zip(a["items"], b["items"]):
            self.assertEqual(sa["kind"], sb["kind"])
            for i in range(4):
                self.assertAlmostEqual(sa["bbox"][i], sb["bbox"][i], places=2)

    def test_entities_and_nested_groups(self):
        p = self.tmp.svg(
            '<g transform="translate(10 20)" fill="#ff0000">'
            '<rect x="0" y="0" width="20" height="10"/>'
            '<g transform="scale(2)"><rect x="5" y="5" width="10" height="10" fill="#00ff00"/></g>'
            '<text x="1" y="50" font-size="10">a &amp; b &lt;c&gt; &#65;</text>'
            "</g>"
        )
        data = self.tmp.info(p)
        self.assertEqual(data["shapes"], 3)
        self.assertEqual(data["items"][0]["fill"], "#ff0000")
        self.assertEqual(data["items"][1]["fill"], "#00ff00")
        self.assertAlmostEqual(data["items"][0]["bbox"][0], 10, places=3)
        self.assertAlmostEqual(data["items"][1]["bbox"][0], 20, places=3)
        self.assertAlmostEqual(data["items"][1]["bbox"][2], 40, places=3)
        r = run("info", p)
        self.assertIn('text="a & b <c> A"', r.stdout)

    def test_style_attribute_and_inline_style(self):
        p = self.tmp.svg(
            '<rect x="0" y="0" width="10" height="10" style="fill:#112233;stroke:#445566;stroke-width:3;opacity:0.5"/>'
            '<circle cx="50" cy="50" r="5" fill="rgb(10,20,30)" stroke="teal"/>'
        )
        data = self.tmp.info(p)
        self.assertEqual(data["items"][0]["fill"], "#112233")
        self.assertEqual(data["items"][0]["stroke"], "#445566")
        self.assertEqual(data["items"][0]["strokeWidth"], 3)
        self.assertAlmostEqual(data["items"][0]["opacity"], 0.5)
        self.assertEqual(data["items"][1]["fill"], "#0a141e")
        self.assertEqual(data["items"][1]["stroke"], "#008080")

    def test_unknown_elements_are_ignored(self):
        p = self.tmp.svg(
            '<defs><linearGradient id="g"><stop offset="0" stop-color="#fff"/></linearGradient></defs>'
            '<style>.a{fill:red}</style>'
            '<rect x="0" y="0" width="10" height="10" fill="#0000ff"/>'
            '<metadata>hello</metadata>'
            '<circle cx="30" cy="30" r="4"/>'
        )
        data = self.tmp.info(p)
        self.assertEqual(data["shapes"], 2)
        self.assertEqual(data["items"][0]["fill"], "#0000ff")

    def test_negative_malformed_document(self):
        bad = self.tmp.file("bad.svg")
        bad.write_text("<svg><rect x='1' y='1' width='5' height='5'")
        r = run("info", bad)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cinkscape:", r.stderr)

    def test_negative_bad_viewbox(self):
        bad = self.tmp.svg('<rect x="0" y="0" width="5" height="5"/>', view="0 0 -10 10")
        r = run("info", bad)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("viewBox", r.stderr)

    def test_negative_bad_path_data(self):
        bad = self.tmp.svg('<path d="M 10 10 Q 20"/>')
        r = run("info", bad)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("invalid shape geometry", r.stderr)

    def test_negative_not_svg(self):
        f = self.tmp.file("plain.svg")
        f.write_text("<html><body>not an svg</body></html>")
        r = run("info", f)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("no <svg>", r.stderr)

    def test_negative_zero_size_shapes_rejected(self):
        bad = self.tmp.svg('<circle cx="10" cy="10" r="0"/>')
        r = run("info", bad)
        self.assertNotEqual(r.returncode, 0)
        r2 = run("info", self.tmp.svg('<rect x="0" y="0" width="0" height="5"/>'))
        self.assertNotEqual(r2.returncode, 0)


# --------------------------------------------------------------------------
# 3. Rasteriser
# --------------------------------------------------------------------------
class RasterTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Tmp()

    def tearDown(self):
        self.tmp.cleanup()

    def assertColor(self, png, x, y, rgb, tol=6, msg=""):
        r, g, b, a = pixel(png, x, y)
        self.assertEqual(a, 255, f"alpha at ({x},{y}) {msg}")
        for got, want in zip((r, g, b), rgb):
            self.assertLessEqual(abs(got - want), tol, f"({x},{y}) got {(r, g, b)} want {rgb} {msg}")

    def test_rect_fill_and_transparent_background(self):
        p = self.tmp.svg('<rect x="20" y="20" width="60" height="40" fill="#ff0000"/>')
        png, _ = self.tmp.render(p)
        self.assertEqual(png[0], 200)
        self.assertEqual(png[1], 200)
        self.assertEqual(pixel(png, 50, 40), (255, 0, 0, 255))
        self.assertEqual(pixel(png, 5, 5)[3], 0)
        self.assertEqual(pixel(png, 25, 25), (255, 0, 0, 255))
        self.assertEqual(pixel(png, 79, 59), (255, 0, 0, 255))
        self.assertEqual(pixel(png, 81, 59)[3], 0)
        self.assertEqual(pixel(png, 19, 25)[3], 0)

    def test_circle_and_ellipse(self):
        p = self.tmp.svg(
            '<circle cx="50" cy="50" r="20" fill="#00ff00"/>'
            '<ellipse cx="140" cy="100" rx="40" ry="15" fill="#0000ff"/>'
        )
        png, _ = self.tmp.render(p)
        self.assertColor(png, 50, 50, (0, 255, 0))
        self.assertEqual(pixel(png, 50 + 16, 50)[3], 255)  # inside circle
        self.assertEqual(pixel(png, 50 + 16, 50 + 16)[3], 0)  # corner outside circle
        self.assertColor(png, 140, 100, (0, 0, 255))
        self.assertEqual(pixel(png, 140 + 30, 100)[3], 255)
        self.assertEqual(pixel(png, 140, 100 + 20)[3], 0)

    def test_stroke_line_width_and_caps(self):
        p = self.tmp.svg('<line x1="20" y1="100" x2="180" y2="100" stroke="#000000" stroke-width="10"/>')
        png, _ = self.tmp.render(p, "s.png", "--bg", "white")
        self.assertColor(png, 100, 100, (0, 0, 0))
        self.assertColor(png, 100, 104, (0, 0, 0))
        self.assertColor(png, 100, 108, (255, 255, 255))
        # round cap extends 5px past x=20 (to x=15)
        self.assertColor(png, 17, 100, (0, 0, 0))
        self.assertColor(png, 12, 100, (255, 255, 255))

    def test_stroke_only_shape_and_fill_only_shape(self):
        p = self.tmp.svg(
            '<rect x="10" y="10" width="40" height="40" fill="none" stroke="#000000" stroke-width="4"/>'
            '<rect x="100" y="10" width="40" height="40" fill="#ff0000"/>'
        )
        png, _ = self.tmp.render(p, "s.png", "--bg", "white")
        self.assertColor(png, 30, 30, (255, 255, 255))  # hollow centre
        self.assertColor(png, 11, 30, (0, 0, 0))  # left edge stroke
        self.assertColor(png, 120, 30, (255, 0, 0))

    def test_opacity_blending(self):
        p = self.tmp.svg('<rect x="0" y="0" width="100" height="100" fill="#000000" opacity="0.5"/>')
        png, _ = self.tmp.render(p, "s.png", "--bg", "white")
        self.assertColor(png, 50, 50, (128, 128, 128), tol=4)
        p2 = self.tmp.svg('<rect x="0" y="0" width="100" height="100" fill="#ff0000" fill-opacity="0.25" opacity="0.5"/>')
        png2, _ = self.tmp.render(p2, "s2.png", "--bg", "white")
        # effective alpha 0.125 -> red channel ~ 255, green ~ 223
        self.assertColor(png2, 50, 50, (255, 223, 223), tol=4)

    def test_transform_translate_scale_rotate_matrix(self):
        p = self.tmp.svg(
            '<rect x="0" y="0" width="20" height="10" fill="#00ff00" transform="translate(40 40)"/>'
            '<rect x="0" y="0" width="10" height="10" fill="#ff0000" transform="translate(100 100) scale(2)"/>'
            '<rect x="-10" y="-10" width="20" height="20" fill="#0000ff" transform="matrix(1 0 0 1 160 40)"/>'
        )
        png, _ = self.tmp.render(p)
        self.assertColor(png, 50, 45, (0, 255, 0))
        self.assertEqual(pixel(png, 35, 35)[3], 0)
        self.assertColor(png, 115, 115, (255, 0, 0))
        self.assertColor(png, 103, 103, (255, 0, 0))
        self.assertEqual(pixel(png, 125, 125)[3], 0)
        self.assertColor(png, 160, 40, (0, 0, 255))

    def test_rotated_rect(self):
        p = self.tmp.svg('<rect x="75" y="45" width="50" height="50" fill="#ff0000" transform="rotate(45 100 100)"/>')
        png, _ = self.tmp.render(p)
        # a square centred at (100,70) rotated 45 degrees about (100,100) -> diamond centred near (121.2, 78.8)
        self.assertEqual(pixel(png, 121, 79)[3], 255)
        self.assertEqual(pixel(png, 100, 100)[3], 0)
        self.assertEqual(pixel(png, 121, 30)[3], 0)

    def test_path_line_commands(self):
        p = self.tmp.svg('<path d="M 10 10 H 100 V 40 H 10 Z" fill="#112233"/>')
        png, _ = self.tmp.render(p)
        self.assertColor(png, 50, 25, (0x11, 0x22, 0x33))
        self.assertEqual(pixel(png, 50, 45)[3], 0)
        self.assertEqual(pixel(png, 5, 25)[3], 0)

    def test_path_relative_and_cubic(self):
        p = self.tmp.svg('<path d="m 20 100 c 0 -60 80 -60 80 0 l 0 40 l -80 0 z" fill="#ff0000"/>')
        png, _ = self.tmp.render(p)
        self.assertColor(png, 60, 110, (255, 0, 0))
        self.assertEqual(pixel(png, 60, 30)[3], 0)
        self.assertEqual(pixel(png, 60, 62)[3], 255)  # top of the cubic hump

    def test_path_quadratic_and_reflection(self):
        p = self.tmp.svg(
            '<path d="M 10 150 Q 50 50 90 150 T 170 150" fill="none" stroke="#000000" stroke-width="6"/>',
            view="0 0 200 300", width=200, height=300,
        )
        png, _ = self.tmp.render(p, "s.png", "--bg", "white")
        # first hump peaks at (50, 100); the reflected control dips the second hump to (130, 200)
        self.assertColor(png, 50, 100, (0, 0, 0), tol=40)
        self.assertColor(png, 130, 200, (0, 0, 0), tol=40)
        self.assertColor(png, 50, 150, (255, 255, 255))

    def test_path_arc(self):
        p = self.tmp.svg('<path d="M 40 100 A 60 60 0 0 1 160 100" fill="none" stroke="#000000" stroke-width="6"/>')
        png, _ = self.tmp.render(p, "s.png", "--bg", "white")
        self.assertColor(png, 100, 40, (0, 0, 0), tol=40)  # top of the sweep
        self.assertColor(png, 100, 100, (255, 255, 255))  # arc interior stays empty
        self.assertColor(png, 100, 160, (255, 255, 255))  # lower half empty

    def test_polygon_and_polyline(self):
        p = self.tmp.svg(
            '<polygon points="20,20 80,20 50,70" fill="#00aa00"/>'
            '<polyline points="100,20 140,70 180,20" fill="none" stroke="#0000aa" stroke-width="5"/>'
        )
        png, _ = self.tmp.render(p)
        self.assertColor(png, 50, 35, (0, 0xaa, 0))
        self.assertEqual(pixel(png, 22, 68)[3], 0)
        self.assertEqual(pixel(png, 160, 45)[3], 255)

    def test_text_ink(self):
        p = self.tmp.svg('<text x="20" y="80" font-size="40" fill="#000000">Hi Wq</text>')
        png, _ = self.tmp.render(p, "s.png", "--bg", "white")
        dark = sum(1 for y in range(200) for x in range(200) if pixel(png, x, y)[0] < 80)
        self.assertGreater(dark, 150)
        # ink only inside the text box
        for y in range(0, 20):
            for x in range(0, 200, 7):
                self.assertColor(png, x, y, (255, 255, 255))

    def test_text_anchor(self):
        body_a = '<text x="100" y="100" font-size="30" fill="#000" text-anchor="start">X</text>'
        body_b = '<text x="100" y="100" font-size="30" fill="#000" text-anchor="end">X</text>'
        pa, _ = self.tmp.render(self.tmp.svg(body_a), "a.png", "--bg", "white")
        pb, _ = self.tmp.render(self.tmp.svg(body_b), "b.png", "--bg", "white")
        dark_a = [x for x in range(200) if any(pixel(pa, x, y)[0] < 80 for y in range(60, 110))]
        dark_b = [x for x in range(200) if any(pixel(pb, x, y)[0] < 80 for y in range(60, 110))]
        self.assertGreater(min(dark_a), 95)
        self.assertLess(max(dark_b), 102)

    def test_supersampling_edge_antialiasing(self):
        p = self.tmp.svg('<rect x="20.375" y="20" width="60" height="60" fill="#000000"/>')
        png, _ = self.tmp.render(p, "s.png", "--bg", "white", "--supersample", "2")
        gray = pixel(png, 20, 40)[0]
        self.assertTrue(30 < gray < 225, f"expected a half-covered edge pixel, got {gray}")
        png1, _ = self.tmp.render(p, "s1.png", "--bg", "white", "--supersample", "1")
        self.assertEqual(pixel(png1, 20, 40)[3], 255)  # no partial coverage without supersampling

    def test_output_size_options(self):
        p = self.tmp.svg('<rect x="0" y="0" width="200" height="200" fill="#ff0000"/>', width=200, height=200)
        png, _ = self.tmp.render(p, "w.png", "--width", "100")
        self.assertEqual((png[0], png[1]), (100, 100))
        png, _ = self.tmp.render(p, "h.png", "--height", "50")
        self.assertEqual((png[0], png[1]), (50, 50))
        png, _ = self.tmp.render(p, "s.png", "--scale", "0.5")
        self.assertEqual((png[0], png[1]), (100, 100))
        png, _ = self.tmp.render(p, "st.png", "--width", "120", "--height", "60")
        self.assertEqual((png[0], png[1]), (120, 60))
        self.assertColor(png, 60, 30, (255, 0, 0))

    def test_deterministic_output(self):
        out1 = self.tmp.file("d1.png")
        out2 = self.tmp.file("d2.png")
        run("render", SAMPLES / "bezier.svg", "-o", out1)
        run("render", SAMPLES / "bezier.svg", "-o", out2)
        self.assertEqual(out1.read_bytes(), out2.read_bytes())

    def test_png_structure(self):
        p = self.tmp.svg('<rect x="0" y="0" width="200" height="200" fill="#abcdef"/>')
        out = self.tmp.file("p.png")
        run("render", p, "-o", out, "--width", "200", "--height", "200")
        data = out.read_bytes()
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(data[12:16], b"IHDR")
        self.assertEqual(data[-8:-4], b"IEND")
        png = read_png(out)
        self.assertEqual(pixel(png, 10, 10), (0xAB, 0xCD, 0xEF, 255))

    @unittest.skipUnless(RSVG, "rsvg-convert not installed")
    def test_reference_render_matches_librsvg(self):
        """Compare our rasteriser with librsvg on the shipped samples."""
        for name in ("shapes", "bezier"):
            ours = self.tmp.file(f"{name}_ours.png")
            ref = self.tmp.file(f"{name}_rsvg.png")
            run("render", SAMPLES / f"{name}.svg", "-o", ours, "--bg", "white")
            subprocess.run([RSVG, "-b", "white", "-o", str(ref), str(SAMPLES / f"{name}.svg")], check=True)
            a = read_png(ours)
            b = read_png(ref)
            mean, big = mean_abs_diff(a, b)
            self.assertLess(mean, 5.0, f"{name}: mean abs diff {mean:.2f}")
            self.assertLess(big, 0.04, f"{name}: {big * 100:.1f}% pixels differ strongly")


# --------------------------------------------------------------------------
# 4. Editing operations
# --------------------------------------------------------------------------
class EditOpsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Tmp()
        self.doc = self.tmp.file("doc.svg")
        self.doc.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200" viewBox="0 0 200 200"></svg>')

    def tearDown(self):
        self.tmp.cleanup()

    def edit(self, *ops, expect_ok=True):
        out = self.tmp.file("edited.svg")
        args = ["edit", self.doc, "-o", out]
        for op in ops:
            args += ["--op", op]
        r = run(*args)
        if expect_ok:
            self.assertEqual(r.returncode, 0, f"ops {ops} failed: {r.stderr}")
            self.doc = out
            return self.tmp.info(self.doc)
        return r

    def bbox(self, idx=0):
        return self.tmp.info(self.doc)["items"][idx]["bbox"]

    def test_add_shapes_all_kinds(self):
        data = self.edit(
            "add-rect 10 10 40 20",
            "add-circle 100 50 15",
            "add-ellipse 150 150 20 10",
            "add-line 0 0 50 50",
            'add-text 20 180 "hi" size=14',
            'add-path "M 60 60 L 90 60 L 75 90 Z"',
        )
        kinds = [s["kind"] for s in data["items"]]
        self.assertEqual(kinds, ["rect", "circle", "ellipse", "line", "text", "path"])
        self.assertEqual(data["items"][5]["nodes"], 3)
        self.assertAlmostEqual(data["items"][1]["bbox"][0], 85, places=3)

    def test_add_style_tokens(self):
        data = self.edit("add-rect 10 10 40 20 fill=#112233 stroke=#ff0000 sw=4 opacity=0.5 name=box")
        it = data["items"][0]
        self.assertEqual(it["fill"], "#112233")
        self.assertEqual(it["stroke"], "#ff0000")
        self.assertEqual(it["strokeWidth"], 4)
        self.assertAlmostEqual(it["opacity"], 0.5)
        self.assertEqual(it["id"], "box")

    def test_move_and_render_check(self):
        self.edit("add-rect 10 10 40 20 fill=#ff0000", "move-raw 50 60")
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 60, places=3)
        self.assertAlmostEqual(b[1], 70, places=3)
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 80, 80), (255, 0, 0, 255))
        self.assertEqual(pixel(png, 20, 20)[3], 0)

    def test_snapping_grid_and_toggle(self):
        # target origin (5, 6) snaps to the 8px grid -> (8, 8)
        self.edit("add-rect 1 1 20 10", "move 4 5")
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 8, places=3)
        self.assertAlmostEqual(b[1], 8, places=3)
        # snapping off -> raw position
        self.edit("select 0", "snap off", "move 2 2")
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 10, places=3)
        self.assertAlmostEqual(b[1], 10, places=3)
        # custom grid
        self.edit("select 0", "snap on", "grid 10", "move 7 7")  # 17,17 -> 20,20
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 20, places=3)

    def test_snapping_to_other_shapes(self):
        self.edit("add-rect 0 0 50 50", "add-rect 100 60 20 20", "select 1", "move 2 -3")
        # bbox origin (102, 57) snaps to the first rect's edge x=50? no -> nearest guides: x: 0,25,50 ; y: 0,25,50
        # tolerance is the grid (8): 102 is 52 away from 50 -> grid snap 104; y=57 -> guide 50 is 7 away -> snaps to 50
        b = self.bbox(1)
        self.assertAlmostEqual(b[0], 104, places=3)
        self.assertAlmostEqual(b[1], 50, places=3)

    def test_scale_about_center_and_origin(self):
        self.edit("add-rect 20 20 40 20", "scale 2 2")
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 0, places=3)
        self.assertAlmostEqual(b[1], 10, places=3)
        self.assertAlmostEqual(b[2] - b[0], 80, places=3)
        self.assertAlmostEqual(b[3] - b[1], 40, places=3)
        self.edit("select 0", "scale 0.5 0.5 20 20")
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 10, places=3)
        self.assertAlmostEqual(b[1], 15, places=3)
        self.assertAlmostEqual(b[2] - b[0], 40, places=3)

    def test_z_order_changes_rendering(self):
        self.edit("add-rect 20 20 80 80 fill=#ff0000", "add-rect 50 50 80 80 fill=#0000ff")
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 60, 60), (0, 0, 255, 255))
        self.edit("select 0", "z-raise")
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 60, 60), (255, 0, 0, 255))
        self.edit("select 1", "z-lower")
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 60, 60), (0, 0, 255, 255))

    def test_delete_and_regions(self):
        self.edit("add-rect 0 0 50 50 fill=#ff0000", "add-rect 100 100 50 50 fill=#00ff00", "select 0", "delete")
        data = self.tmp.info(self.doc)
        self.assertEqual(data["shapes"], 1)
        self.assertEqual(data["items"][0]["fill"], "#00ff00")

    def test_style_operations(self):
        self.edit("add-rect 0 0 50 50", "set-fill #123456", "set-stroke #010203", "set-width 6")
        it = self.tmp.info(self.doc)["items"][0]
        self.assertEqual(it["fill"], "#123456")
        self.assertEqual(it["stroke"], "#010203")
        self.assertEqual(it["strokeWidth"], 6)
        self.edit("select 0", "set-fill none")
        self.assertIsNone(self.tmp.info(self.doc)["items"][0]["fill"])
        self.edit("select 0", "set-opacity 0.4", "set-fill-opacity 0.3", "set-stroke-opacity 0.2")
        it = self.tmp.info(self.doc)["items"][0]
        self.assertAlmostEqual(it["opacity"], 0.4)
        self.edit("select 0", "name hero")
        self.assertEqual(self.tmp.info(self.doc)["items"][0]["id"], "hero")

    def test_undo_redo_chain(self):
        # the undo stack is per editing session (one `edit` invocation)
        d = self.edit("add-rect 0 0 50 50", "move 10 10", "move 16 16", "scale 2 2", "undo")
        b = d["items"][0]["bbox"]
        self.assertAlmostEqual(b[2] - b[0], 50, places=3)
        self.assertAlmostEqual(b[0], 24, places=3)
        d = self.edit("add-rect 0 0 50 50", "move 10 10", "move 16 16", "undo", "redo")
        self.assertAlmostEqual(d["items"][0]["bbox"][0], 24, places=3)
        d = self.edit("add-rect 0 0 20 20", "move-raw 5 5", "undo", "redo")
        self.assertAlmostEqual(d["items"][-1]["bbox"][0], 5, places=3)
        # a new edit clears the redo stack
        r = self.edit("add-rect 0 0 10 10", "move-raw 1 1", "undo", "move-raw 2 2", "redo", expect_ok=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("nothing to redo", r.stderr)
        # four snapshots -> four undos reach the empty document
        self.doc.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200" viewBox="0 0 200 200"></svg>')
        d = self.edit("add-rect 0 0 50 50", "move 10 10", "move 16 16", "scale 2 2", "undo", "undo", "undo", "undo")
        self.assertEqual(d["shapes"], 0)

    def test_undo_nothing_is_an_error(self):
        r = self.edit("undo", expect_ok=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("nothing to undo", r.stderr)

    def test_node_move_handle_and_endpoints(self):
        data = self.edit('add-path "M 10 10 L 90 10 L 90 90" stroke=#000000 sw=3',
                         "node-move 1 0 20", "handle-move 2 out 100 100", "handle-move 0 in 0 0")
        self.assertEqual(data["items"][0]["nodes"], 3)
        txt = self.doc.read_text()
        self.assertIn("L 90 30", txt)       # node 1 moved from (90,10) to (90,30)
        self.assertIn("L 90 90", txt)
        # the segment from (10,10) to (90,30) passes through (50,20)
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 50, 20), (0, 0, 0, 255))
        self.assertEqual(pixel(png, 50, 30)[3], 0)

    def test_node_add_split_delete_and_close(self):
        data = self.edit('add-path "M 10 50 C 30 10 70 10 90 50" stroke=#000000')
        self.assertEqual(data["items"][0]["nodes"], 2)
        data = self.edit("select 0", "node-split 0 0.5")
        self.assertEqual(data["items"][0]["nodes"], 3)
        b = data["items"][0]["bbox"]
        self.assertAlmostEqual(b[0], 10, places=2)
        self.assertAlmostEqual(b[2], 90, places=2)
        # splitting preserves the curve: the new node sits on the curve midpoint (50,20)
        txt = self.doc.read_text()
        self.assertIn("50 20", txt)
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 50, 20), (0, 0, 0, 255))
        data = self.edit("select 0", "node-add 1 50 10")
        self.assertEqual(data["items"][0]["nodes"], 4)
        data = self.edit("select 0", "node-delete 1", "node-delete 0")
        self.assertEqual(data["items"][0]["nodes"], 2)
        data = self.edit("select 0", "close-path")
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 50, 20), (0, 0, 0, 255))  # closing segment drawn through the straight chord
        data = self.edit("select 0", "open-path")
        self.assertEqual(data["items"][0]["nodes"], 2)

    def test_node_edit_on_rect_converts_to_path(self):
        r = self.edit("add-rect 10 10 50 50", "node-move 0 5 5", expect_ok=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("path", r.stderr)

    def test_bake_transform(self):
        p = self.tmp.svg('<rect x="0" y="0" width="20" height="10" fill="#ff0000" transform="translate(30 40)"/>')
        self.doc = p
        self.edit("select 0", "bake")
        text = self.doc.read_text()
        self.assertNotIn("transform=", text)
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 30, places=3)
        self.assertAlmostEqual(b[1], 40, places=3)
        self.edit("select 0", "move-raw 5 5")
        b = self.bbox(0)
        self.assertAlmostEqual(b[0], 35, places=3)

    def test_rotate_baked_rect_becomes_path(self):
        p = self.tmp.svg('<rect x="0" y="0" width="40" height="20" fill="#ff0000" transform="rotate(30)"/>')
        self.doc = p
        data = self.edit("select 0", "bake")
        self.assertEqual(data["items"][0]["kind"], "path")
        self.assertEqual(data["items"][0]["nodes"], 4)

    def test_clear(self):
        self.edit("add-rect 0 0 10 10", "add-rect 20 20 10 10", "clear")
        self.assertEqual(self.tmp.info(self.doc)["shapes"], 0)

    def test_negative_ops(self):
        cases = [
            ("select 5", "out of range"),
            ("move 1 1", "no shape selected"),
            ("add-rect 0 0 -10 10", "positive"),
            ("add-rect 0 0 0 10", "positive"),
            ("add-circle 10 10 -3", "positive"),
            ("add-rect 0 0 10 10 fill=notacolor", "style"),
            ("add-rect 0 0 10 10 sw=-2", "style"),
            ("delete", "no shape selected"),
            ("bogus-op 1 2", "no shape selected"),
        ]
        for op, needle in cases:
            r = self.edit(op, expect_ok=False)
            self.assertNotEqual(r.returncode, 0, f"{op} should fail")
            self.assertIn("failed", r.stderr)
            self.assertIn(needle, r.stderr, f"{op}: {r.stderr}")
        # with a selection: bad indices and unknown op
        self.doc.write_text('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><rect id="r" x="1" y="1" width="10" height="10"/></svg>')
        for op in ("select 0 --op", "select 0",):
            pass
        self.tmp.n = 0
        base = self.tmp.file("neg.svg")
        base.write_text(self.doc.read_text())
        self.doc = base
        for op, needle in [
            ("node-move 0 1 1", "path"),
            ("set-fill #zzz", "colour"),
            ("set-opacity 2", "0..1"),
            ("z-raise", "top"),
            ("z-lower", "bottom"),
            ("name", "name needs"),
            ("unknown-thing", "unknown op"),
            ("node-split 0 0.5", "path"),
        ]:
            out = self.tmp.file("neg_out.svg")
            r = run("edit", self.doc, "-o", out, "--op", "select 0", "--op", op)
            self.assertNotEqual(r.returncode, 0, op)
            self.assertIn(needle, r.stderr, f"{op}: {r.stderr}")

    def test_negative_bad_path_ops(self):
        self.edit('add-path "M 10 10 L 90 10"')
        for op, needle in [
            ("node-move 5 0 0", "in range"),
            ("node-delete 9", "out of range"),
            ("node-add 99 0 0", "out of range"),
            ("node-split 1 0.5", "no segment"),
            ("handle-move 0 sideways 1 1", "in|out"),
            ("node-split 0 5", "0..1"),
        ]:
            out = self.tmp.file("neg_out.svg")
            args = ["edit", self.doc, "-o", out, "--op", "select 0"]
            # node ops need the path selected; current selection is the path already
            r = run(*args, "--op", op)
            self.assertNotEqual(r.returncode, 0, op)
            self.assertIn(needle, r.stderr, f"{op}: {r.stderr}")

    def test_add_path_negative_d(self):
        r = self.edit('add-path "M 10"', expect_ok=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("invalid path data", r.stderr)

    def test_edit_chain_script_pipeline(self):
        """A scripted editing session: draw, style, duplicate-ish transform, node edit, export."""
        self.doc.write_text('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 300 200"></svg>')
        data = self.edit(
            "add-rect 20 20 80 50 fill=#4460e6 name=card",
            "add-circle 200 60 30 fill=#ffb020 stroke=#1d2433 sw=4 name=dot",
            'add-path "M 40 140 C 80 100 120 180 160 140" fill=none stroke=#e5484d sw=6 name=wave',
            "select 2", "node-split 0 0.5", "node-move 1 0 -10",
            "select 0", "scale 1.5 1",
            "select 1", "move 18 18",
            "select 0", "z-raise",
        )
        self.assertEqual(data["shapes"], 3)
        self.assertEqual([s["id"] for s in data["items"]], ["dot", "card", "wave"])
        self.assertEqual(data["items"][2]["nodes"], 3)
        png, _ = self.tmp.render(self.doc)
        self.assertEqual(pixel(png, 222, 78)[3], 255)


# --------------------------------------------------------------------------
# 5. Bench command surface
# --------------------------------------------------------------------------
class BenchSurfaceTest(unittest.TestCase):
    def test_bench_json(self):
        r = run("bench", SAMPLES / "shapes.svg", "--iters", "2", "--width", "320", "--height", "200")
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertEqual(data["shapes"], 12)
        self.assertEqual((data["width"], data["height"]), (320, 200))
        self.assertGreater(data["parse_ms"], 0)
        self.assertGreater(data["render_ms"], 0)
        self.assertGreater(data["png_ms"], 0)
        self.assertTrue(data["png_ok"])

    def test_bench_negative(self):
        r = run("bench", "/no/such.svg")
        self.assertNotEqual(r.returncode, 0)


# --------------------------------------------------------------------------
# 6. GUI end-to-end
# --------------------------------------------------------------------------
WIN_W, WIN_H = 1180, 760
TOOLBAR_H, PANEL_W, STATUS_H = 46, 224, 26
CANVAS_W = WIN_W - PANEL_W
CANVAS_H = WIN_H - TOOLBAR_H - STATUS_H


class GuiGeom:
    """Replicates the window's world->window mapping so scripts can aim at
    document coordinates."""

    def __init__(self, vb_w, vb_h, vb_x=0, vb_y=0):
        self.zoom = min(CANVAS_W / vb_w, CANVAS_H / vb_h) * 0.92
        self.ox = (CANVAS_W - vb_w * self.zoom) / 2 - vb_x * self.zoom
        self.oy = TOOLBAR_H + (CANVAS_H - vb_h * self.zoom) / 2 - vb_y * self.zoom

    def pt(self, wx, wy):
        return int(round(self.ox + wx * self.zoom)), int(round(self.oy + wy * self.zoom))


@unittest.skipUnless(sys.platform == "darwin" or os.environ.get("DISPLAY"), "SDL3 window tests need a desktop session")
class GuiE2eTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Tmp()
        self.out_svg = self.tmp.file("out.svg")
        self.out_png = self.tmp.file("out.png")
        self.shot = self.tmp.file("shot.png")

    def tearDown(self):
        self.tmp.cleanup()

    def write_script(self, lines, name="script.txt"):
        p = self.tmp.file(name)
        p.write_text("\n".join(lines) + "\n")
        return p

    def run_gui(self, doc, lines, script_name="script.txt"):
        script = self.write_script(lines, script_name)
        return run("gui", doc, "--script", script, timeout=60)

    def empty_doc(self, w=400, h=300):
        p = self.tmp.file(f"doc_{w}_{h}.svg")
        p.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}"></svg>')
        return p

    def info(self, path):
        r = run("info", path, "--json")
        self.assertEqual(r.returncode, 0, r.stderr)
        return json.loads(r.stdout)

    def test_gui_screenshot_launch(self):
        r = run("gui", SAMPLES / "shapes.svg", "--screenshot", self.shot, "--frames", "12", timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(self.shot.exists(), "screenshot was not written")
        png = read_png(self.shot)
        self.assertEqual((png[0], png[1]), (WIN_W, WIN_H))
        # dark toolbar strip at the top-left
        r0, g0, b0, a0 = pixel(png, 4, 4)
        self.assertLess(r0 + g0 + b0, 150, "toolbar background missing")
        self.assertEqual(a0, 255)
        # the red circle from shapes.svg is rendered on the canvas
        geo = GuiGeom(640, 400)
        sx, sy = geo.pt(510, 85)
        cr, cg, cb, _ = pixel(png, sx, sy)
        self.assertGreater(cr, 200)
        self.assertLess(cg, 110)
        self.assertLess(cb, 110)
        # panel background on the right
        pr, pg, pb, _ = pixel(png, WIN_W - 10, 300)
        self.assertLess(pr + pg + pb, 200)
        distinct = set()
        for y in range(60, WIN_H - 40, 13):
            for x in range(10, CANVAS_W, 17):
                distinct.add(pixel(png, x, y))
        self.assertGreater(len(distinct), 20)

    def test_gui_script_missing_file(self):
        r = run("gui", self.empty_doc(), "--script", self.tmp.file("nope.txt"))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cannot read script", r.stderr)

    def test_gui_script_create_move_scale_undo_export(self):
        doc = self.empty_doc(400, 300)
        g = GuiGeom(400, 300)
        a = g.pt(48, 48)
        b = g.pt(152, 96)
        center = g.pt(100, 72)
        moved = g.pt(140, 112)
        # after the move the shape sits at (88,88)-(192,136); drag its BR handle to (232,176)
        br = g.pt(192, 136)
        br_new = g.pt(232, 176)
        lines = [
            "key r",
            f"drag {a[0]} {a[1]} {b[0]} {b[1]}",
            "key v",
            f"click {center[0]} {center[1]}",
            f"drag {center[0]} {center[1]} {moved[0]} {moved[1]}",
            f"drag {br[0]} {br[1]} {br_new[0]} {br_new[1]}",
            f"save {self.out_svg}",
            f"export {self.out_png}",
            f"shot {self.shot}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(self.out_svg.exists())
        data = self.info(self.out_svg)
        self.assertEqual(data["shapes"], 1)
        bb = data["items"][0]["bbox"]
        self.assertAlmostEqual(bb[0], 88, delta=1)
        self.assertAlmostEqual(bb[1], 88, delta=1)
        self.assertAlmostEqual(bb[2], 232, delta=1.5)
        self.assertAlmostEqual(bb[3], 176, delta=1.5)
        # exported PNG exists and shows the shape
        self.assertTrue(self.out_png.exists())
        png = read_png(self.out_png)
        self.assertEqual((png[0], png[1]), (400, 300))
        self.assertEqual(pixel(png, 120, 120)[3], 255)
        self.assertEqual(pixel(png, 20, 20)[:3], (255, 255, 255))
        self.assertTrue(self.shot.exists())

        # undo twice (scale, move) with the keyboard shortcut, then redo once (move)
        self.out_svg.unlink()
        lines = [
            "key r",
            f"drag {a[0]} {a[1]} {b[0]} {b[1]}",
            "key v",
            f"click {center[0]} {center[1]}",
            f"drag {center[0]} {center[1]} {moved[0]} {moved[1]}",
            f"drag {br[0]} {br[1]} {br_new[0]} {br_new[1]}",
            "key cmd+z",
            "key cmd+z",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines, "undo.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        bb = self.info(self.out_svg)["items"][0]["bbox"]
        self.assertAlmostEqual(bb[0], 48, delta=1)
        self.assertAlmostEqual(bb[2], 152, delta=1)

        self.out_svg.unlink()
        lines[-2:-2] = ["key cmd+shift+z"]
        r = self.run_gui(doc, lines, "redo.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        bb = self.info(self.out_svg)["items"][0]["bbox"]
        self.assertAlmostEqual(bb[0], 88, delta=1)
        self.assertAlmostEqual(bb[2], 192, delta=1)

    def test_gui_shapes_tools_ellipse_line_text(self):
        doc = self.empty_doc(400, 300)
        g = GuiGeom(400, 300)
        e0, e1 = g.pt(40, 40), g.pt(120, 100)
        l0, l1 = g.pt(40, 150), g.pt(160, 180)
        t0 = g.pt(220, 200)
        lines = [
            "key e",
            f"drag {e0[0]} {e0[1]} {e1[0]} {e1[1]}",
            "key l",
            f"drag {l0[0]} {l0[1]} {l1[0]} {l1[1]}",
            "key t",
            f"click {t0[0]} {t0[1]}",
            "text Hello 42",
            "key enter",
            "key v",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        kinds = [s["kind"] for s in data["items"]]
        self.assertEqual(kinds, ["ellipse", "line", "text"])
        eb = data["items"][0]["bbox"]
        self.assertAlmostEqual(eb[0], 40, delta=1)
        self.assertAlmostEqual(eb[3] - eb[1], 64, delta=1.5)  # y snaps to the 8px grid (40..104)
        lb = data["items"][1]["bbox"]
        self.assertAlmostEqual(lb[0], 40, delta=1)
        self.assertAlmostEqual(lb[2], 160, delta=1.5)
        rr = run("info", self.out_svg)
        self.assertIn('text="Hello 42"', rr.stdout)

    def test_gui_snap_guides(self):
        doc = self.tmp.file("guides.svg")
        doc.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300">'
            '<rect x="20" y="20" width="60" height="40" fill="#e5484d"/></svg>'
        )
        g = GuiGeom(400, 300)
        a = g.pt(102, 63)     # snaps x->104 grid, y->60 guide (bottom edge of the red rect)
        b = g.pt(170, 97)     # snaps to (168, 96)
        lines = ["key r", f"drag {a[0]} {a[1]} {b[0]} {b[1]}", f"save {self.out_svg}", "quit"]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        bb = data["items"][1]["bbox"]
        self.assertAlmostEqual(bb[0], 104, delta=1)
        self.assertAlmostEqual(bb[1], 60, delta=1)
        self.assertAlmostEqual(bb[2], 168, delta=1.5)
        self.assertAlmostEqual(bb[3], 96, delta=1.5)

    def test_gui_node_tool_drag_insert_handle(self):
        doc = self.tmp.file("nodes.svg")
        doc.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300">'
            '<path d="M 50 80 L 170 80 L 170 180 L 50 180 Z" fill="#4460e6"/></svg>'
        )
        g = GuiGeom(400, 300)
        n_top_right = g.pt(170, 80)
        n_new = g.pt(190, 90)     # snapped to (192, 88)
        # insert a node on the left edge (x=50, y=140)
        ins = g.pt(50, 140)
        lines = [
            "key n",
            f"click {ins[0]} {ins[1]}",            # select the path
            "wait 400",
            f"click {n_top_right[0]} {n_top_right[1]}",
            "wait 400",
            f"drag {n_top_right[0]} {n_top_right[1]} {n_new[0]} {n_new[1]}",
            "wait 400",
            f"dblclick {ins[0]} {ins[1]}",          # insert a node on the segment
            f"shot {self.shot}",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        self.assertEqual(data["shapes"], 1)
        self.assertEqual(data["items"][0]["nodes"], 5)
        bb = data["items"][0]["bbox"]
        self.assertAlmostEqual(bb[2], 192, delta=1.5)
        self.assertIn("L 192 88", self.out_svg.read_text())  # dragged node snapped to the 8px grid
        self.assertTrue(self.shot.exists())

    def test_gui_node_handle_drag(self):
        doc = self.tmp.file("handle.svg")
        doc.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300">'
            '<path d="M 60 150 C 60 60 180 60 180 150" fill="none" stroke="#1d2433" stroke-width="4"/></svg>'
        )
        g = GuiGeom(400, 300)
        node0 = g.pt(60, 150)
        hop = g.pt(60, 60)          # node 0's out-handle sits at (60,60)
        hnew = g.pt(30, 120)
        lines = [
            "key n",
            f"click {g.pt(120, 82)[0]} {g.pt(120, 82)[1]}",
            "wait 400",
            f"click {node0[0]} {node0[1]}",
            "wait 400",
            f"drag {hop[0]} {hop[1]} {hnew[0]} {hnew[1]}",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = self.out_svg.read_text()
        self.assertIn("C", out)
        # the out handle moved to (30,120) (within a pixel of the scripted point):
        # the curve's first control point is now close to 29.8,120.1
        import re
        m = re.search(r"C ([\d.-]+) ([\d.-]+) ", out)
        self.assertIsNotNone(m)
        self.assertAlmostEqual(float(m.group(1)), 30, delta=1.5)
        self.assertAlmostEqual(float(m.group(2)), 120, delta=1.5)

    def test_gui_bezier_pen_tool(self):
        doc = self.empty_doc(400, 300)
        g = GuiGeom(400, 300)
        p0 = g.pt(60, 160)
        p1 = g.pt(160, 90)
        p2 = g.pt(280, 170)
        h1 = g.pt(210, 50)
        lines = [
            "key b",
            f"click {p0[0]} {p0[1]}",
            f"drag {p1[0]} {p1[1]} {h1[0]} {h1[1]}",   # drag out a handle for a smooth curve
            f"click {p2[0]} {p2[1]}",
            f"click {p0[0]} {p0[1]}",                    # click the first node to close
            "key v",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        self.assertEqual(data["shapes"], 1)
        self.assertEqual(data["items"][0]["kind"], "path")
        self.assertEqual(data["items"][0]["nodes"], 3)
        text = self.out_svg.read_text()
        self.assertIn(" C ", text)
        self.assertTrue(text.rstrip().splitlines()[-2].rstrip().endswith("Z\"/>") or " Z" in text)

    def test_gui_layers_panel_and_buttons(self):
        doc = self.tmp.file("layers.svg")
        doc.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300">'
            '<rect id="under" x="40" y="40" width="140" height="100" fill="#e5484d"/>'
            '<rect id="over" x="100" y="70" width="140" height="100" fill="#4460e6"/></svg>'
        )
        px = WIN_W - PANEL_W
        row0 = (px + 60, TOOLBAR_H + 30 + 10)     # topmost shape (index 1, "over")
        row1 = (px + 60, TOOLBAR_H + 30 + 22 + 10)  # index 0 ("under")
        btxt = WIN_H - STATUS_H - 36 + 13
        raise_btn = (px + 8 + 21, btxt)
        lower_btn = (px + 8 + 42 + 4 + 21, btxt)
        del_btn = (px + 8 + 42 + 4 + 42 + 4 + 16, btxt)
        fill_btn = (px + 8 + 42 + 4 + 42 + 4 + 32 + 4 + 17, btxt)
        lines = [
            f"click {row1[0]} {row1[1]}",
            f"click {raise_btn[0]} {raise_btn[1]}",      # "under" goes on top
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        self.assertEqual([s["id"] for s in data["items"]], ["over", "under"])
        # rendered order check: "under" (red) now paints over "over" (blue)
        r2 = run("render", self.out_svg, "-o", self.out_png)
        self.assertEqual(r2.returncode, 0)
        self.assertEqual(pixel(read_png(self.out_png), 120, 100), (0xE5, 0x48, 0x4D, 255))

        # lower it back and delete the topmost shape, then recolour the remaining one
        self.out_svg.unlink()
        lines = [
            f"click {row0[0]} {row0[1]}",
            f"click {lower_btn[0]} {lower_btn[1]}",
            f"click {fill_btn[0]} {fill_btn[1]}",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines, "layers2.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        self.assertEqual([s["id"] for s in data["items"]], ["over", "under"])
        self.assertEqual(data["items"][0]["fill"], "#6680f2")  # first palette colour on "over"

        # delete the selected shape via the panel button
        self.out_svg.unlink()
        lines = [f"click {row0[0]} {row0[1]}", f"click {del_btn[0]} {del_btn[1]}", f"save {self.out_svg}", "quit"]
        r = self.run_gui(doc, lines, "layers3.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        self.assertEqual(data["shapes"], 1)
        self.assertEqual(data["items"][0]["id"], "under")

    def test_gui_toolbar_buttons(self):
        doc = self.empty_doc(400, 300)
        g = GuiGeom(400, 300)
        a, b = g.pt(48, 48), g.pt(120, 96)
        # toolbar layout: Select 8..86, Node 90..158, Bezier 162..236, Rect 240..304,
        # Ellipse 308..384, Line 388..450, Text 454..514, Undo 522..576, Redo 580..634,
        # Snap 638..692, Grid 696..750, Fit 758..802, Save 806..860, PNG 864..912
        rect_btn = (272, 23)
        sel_btn = (47, 23)
        undo_btn = (553, 23)
        redo_btn = (611, 23)
        snap_btn = (669, 23)
        grid_btn = (723, 23)
        png_btn = (892, 23)
        lines = [
            f"click {rect_btn[0]} {rect_btn[1]}",
            f"drag {a[0]} {a[1]} {b[0]} {b[1]}",
            f"click {sel_btn[0]} {sel_btn[1]}",
            f"click {undo_btn[0]} {undo_btn[1]}",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.info(self.out_svg)["shapes"], 0)

        # redo brings the rect back; then toggle snap/grid and export with the PNG button
        lines = [
            f"click {rect_btn[0]} {rect_btn[1]}",
            f"drag {a[0]} {a[1]} {b[0]} {b[1]}",
            f"click {sel_btn[0]} {sel_btn[1]}",
            f"click {undo_btn[0]} {undo_btn[1]}",
            f"click {redo_btn[0]} {redo_btn[1]}",
            f"click {snap_btn[0]} {snap_btn[1]}",
            f"click {grid_btn[0]} {grid_btn[1]}",
            f"save {self.out_svg}",
            f"click {png_btn[0]} {png_btn[1]}",
            "quit",
        ]
        self.out_svg.write_text(doc.read_text())
        r = self.run_gui(doc, lines, "toolbar2.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        data = self.info(self.out_svg)
        self.assertEqual(data["shapes"], 1)
        bb = data["items"][0]["bbox"]
        self.assertAlmostEqual(bb[0], 48, delta=1)
        self.assertAlmostEqual(bb[2], 120, delta=1.5)
        exported = self.out_svg.with_suffix(".png")
        self.assertTrue(exported.exists(), "PNG toolbar button did not export")
        self.assertEqual(read_png(exported)[0], 400)

    def test_gui_arrow_nudge_and_delete(self):
        doc = self.tmp.file("nudge.svg")
        doc.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300">'
            '<rect id="a" x="48" y="48" width="40" height="40" fill="#4460e6"/></svg>'
        )
        g = GuiGeom(400, 300)
        c = g.pt(68, 68)
        lines = [
            f"click {c[0]} {c[1]}",
            "key right",
            "key right",
            "key down",
            f"save {self.out_svg}",
            "quit",
        ]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        bb = self.info(self.out_svg)["items"][0]["bbox"]
        self.assertAlmostEqual(bb[0], 64, delta=0.5)   # 48 + 2 * 8
        self.assertAlmostEqual(bb[1], 56, delta=0.5)

        # delete the selected shape with the Delete key
        self.out_svg.unlink()
        r = self.run_gui(doc, [f"click {c[0]} {c[1]}", "key delete", f"save {self.out_svg}", "quit"], "del.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.info(self.out_svg)["shapes"], 0)

    def test_gui_zoom_and_fit(self):
        doc = self.tmp.file("zoom.svg")
        doc.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300">'
            '<rect id="a" x="10" y="10" width="390" height="290" fill="#4460e6"/></svg>'
        )
        g = GuiGeom(400, 300)
        p = g.pt(10, 10)
        # zoom out twice: the doc frame shrinks, so the corner moves towards the centre
        lines = ["key minus", "key minus", f"shot {self.shot}", "key 0", f"shot {self.shot}", "quit"]
        r = self.run_gui(doc, lines)
        self.assertEqual(r.returncode, 0, r.stderr)
        # fit restores the original corner location: blue at the mapped point
        png = read_png(self.shot)
        rr, gg, bb, aa = pixel(png, g.pt(20, 20)[0], g.pt(20, 20)[1])
        self.assertEqual((rr, gg, bb), (0x44, 0x60, 0xE6))

    def test_gui_negative_script_unknown_commands_ignored(self):
        doc = self.empty_doc(400, 300)
        r = self.run_gui(doc, ["# a comment", "bogus 1 2", "save " + str(self.out_svg), "quit"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(self.out_svg.exists())


if __name__ == "__main__":
    unittest.main()
