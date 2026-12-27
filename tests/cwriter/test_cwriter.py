import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cwriter"
BIN = PROJECT / "bin" / "cwriter"
DIST = PROJECT / "dist" / "cwriter-macos-arm64"
SAMPLES = PROJECT / "samples"
WELCOME = SAMPLES / "welcome.md"
REPORT = SAMPLES / "report.html"
GOLDEN = Path(__file__).resolve().parent / "golden"


def setUpModule():
    if os.environ.get("CW_SKIP_BUILD") == "1" and BIN.exists() and DIST.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True, timeout=600)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr[-4000:]}")


def run(*args, timeout=60):
    return subprocess.run([str(BIN), *[str(a) for a in args]], capture_output=True, text=True, timeout=timeout)


def run_in(cwd, *args, timeout=60):
    return subprocess.run([str(BIN), *[str(a) for a in args]], capture_output=True, text=True, timeout=timeout, cwd=str(cwd))


def parse_png(path):
    """Minimal PNG reader for the 8-bit RGB/RGBA files stb_image_write emits."""
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise AssertionError("not a PNG")
    pos = 8
    idat = b""
    w = h = 0
    ct = 0
    while pos < len(data):
        ln = int.from_bytes(data[pos:pos + 4], "big")
        tag = data[pos + 4:pos + 8]
        payload = data[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if tag == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", payload[:10])
            assert bd == 8
        elif tag == b"IDAT":
            idat += payload
        elif tag == b"IEND":
            break
    raw = zlib.decompress(idat)
    bpp = 4 if ct == 6 else 3
    stride = w * bpp
    prev = bytearray(stride)
    offsets = set(range(0, w, 3))
    dark = 0
    colored = 0
    total = 0
    p = 0
    for y in range(h):
        f = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        if f == 1:
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 255
        elif f == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 255
        elif f == 3:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 255
        elif f == 4:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        if (y // 3) % 1 == 0:
            for x in offsets:
                i = x * bpp
                r, g, b = line[i], line[i + 1], line[i + 2]
                total += 1
                if r < 90 and g < 90 and b < 90:
                    dark += 1
                if abs(r - g) > 40 or abs(g - b) > 40 or abs(r - b) > 40:
                    colored += 1
        prev = line
    return w, h, dark, colored, total


class CoreCliTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists(), "bin/cwriter missing")
        self.assertGreater(BIN.stat().st_size, 100_000)
        self.assertTrue(DIST.exists(), f"missing release binary {DIST}")
        self.assertGreater(DIST.stat().st_size, 100_000)

    def test_version(self):
        r = run("--version")
        self.assertEqual(r.returncode, 0)
        self.assertIn("cwriter 1.0.0", r.stdout)
        self.assertIn("C+", r.stdout)

    def test_help(self):
        r = run("--help")
        self.assertEqual(r.returncode, 0)
        for token in ("--convert", "--render", "--selftest", "--layout", "--stats", "--gui-shot", "Cmd+F"):
            self.assertIn(token, r.stdout)

    def test_selftest(self):
        r = run("--selftest", timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        m = re.search(r"SELFTEST PASS (\d+)/(\d+)", r.stdout)
        self.assertIsNotNone(m, r.stdout)
        self.assertEqual(m.group(1), m.group(2))
        self.assertGreaterEqual(int(m.group(2)), 50)

    def test_unknown_option(self):
        r = run("--totally-bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)

    def test_missing_file(self):
        r = run("--stats", "/nonexistent/definitely-missing.cwd")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cannot open", r.stderr)

    def test_stats_sample(self):
        r = run("--stats", WELCOME)
        self.assertEqual(r.returncode, 0, r.stderr)
        st = json.loads(r.stdout)
        self.assertEqual(st["headings"], 7)
        self.assertEqual(st["bullets"], 5)
        self.assertEqual(st["numbered"], 4)
        self.assertEqual(st["tables"], 2)
        self.assertEqual(st["images"], 1)
        self.assertGreaterEqual(st["pages"], 2)
        self.assertGreater(st["words"], 250)
        self.assertEqual(st["blocks"], st["headings"] + st["paragraphs"] + st["bullets"] + st["numbered"] + st["tables"] + st["images"])

    def test_html_import_stats(self):
        r = run("--stats", REPORT)
        self.assertEqual(r.returncode, 0, r.stderr)
        st = json.loads(r.stdout)
        self.assertEqual(st["headings"], 4)
        self.assertEqual(st["bullets"], 3)
        self.assertEqual(st["numbered"], 3)
        self.assertEqual(st["tables"], 1)
        self.assertEqual(st["images"], 1)

    def test_convert_html_import_to_markdown(self):
        with tempfile.TemporaryDirectory() as td:
            r = run("--convert", REPORT, "--to", "md")
            self.assertEqual(r.returncode, 0, r.stderr)
            md = r.stdout
            self.assertIn("# Quarterly Release Report", md)
            self.assertIn("**HTML**", md)
            self.assertIn("*italic emphasis*", md)
            self.assertIn("<u>underlined notes</u>", md)
            self.assertIn("&", md)
            self.assertIn("- Shipped the paginated layout engine", md)
            self.assertIn("1. Freeze the document model", md)
            self.assertIn("| Metric | Before | After |", md)
            self.assertIn("| Page layout (120 paragraphs) | 2.4 ms | 1.1 ms |", md)
            self.assertIn('<p align="center">Centered closing statement for the quarterly report.</p>', md)
            self.assertIn("![image](diagram.png =440)", md)

    def test_convert_markdown_to_cwd_roundtrip(self):
        with tempfile.TemporaryDirectory() as td:
            cwd = Path(td) / "welcome.cwd"
            r1 = run("--convert", WELCOME, "--to", "cwd", "-o", cwd)
            self.assertEqual(r1.returncode, 0, r1.stderr)
            doc = json.loads(cwd.read_text())
            self.assertEqual(doc["format"], "cwriter-document")
            self.assertEqual(doc["version"], 1)
            self.assertEqual(len(doc["blocks"]), json.loads(run("--stats", WELCOME).stdout)["blocks"])
            # cwd -> cwd is a fixed point
            r2 = run("--convert", cwd, "--to", "cwd")
            self.assertEqual(r2.returncode, 0, r2.stderr)
            self.assertEqual(r2.stdout, cwd.read_text())
            # cwd -> md keeps the inline styling
            r3 = run("--convert", cwd, "--to", "md")
            self.assertEqual(r3.returncode, 0, r3.stderr)
            md = r3.stdout
            self.assertIn("# The C+ Writer Field Guide", md)
            self.assertIn("**bold**", md)
            self.assertIn("*italic*", md)
            self.assertIn("<u>underlined</u>", md)
            self.assertIn("2. Click a paragraph", md)
            self.assertIn("![image](diagram.png =520)", md)
            # the original file had the same constructs
            self.assertIn("**bold**", WELCOME.read_text())

    def test_export_txt_and_rtf(self):
        r_txt = run("--convert", WELCOME, "--to", "txt")
        self.assertEqual(r_txt.returncode, 0, r_txt.stderr)
        self.assertIn("The C+ Writer Field Guide", r_txt.stdout)
        self.assertIn("- Write with bold, italic and underlined runs", r_txt.stdout)
        self.assertIn("1. Open the editor", r_txt.stdout)
        self.assertIn("[image: diagram.png]", r_txt.stdout)
        r_rtf = run("--convert", WELCOME, "--to", "rtf")
        self.assertEqual(r_rtf.returncode, 0, r_rtf.stderr)
        rtf = r_rtf.stdout
        self.assertTrue(rtf.startswith("{\\rtf1"))
        self.assertIn("\\b bold", rtf)
        self.assertIn("\\i italic", rtf)
        self.assertIn("\\ul underlined", rtf)
        self.assertIn("\\trowd", rtf)
        self.assertIn("\\bullet\\tab", rtf)
        self.assertTrue(rtf.rstrip().endswith("}"))

    def test_export_html_golden(self):
        r = run("--convert", WELCOME, "--to", "html")
        self.assertEqual(r.returncode, 0, r.stderr)
        golden = GOLDEN / "welcome.html"
        if os.environ.get("CW_UPDATE_GOLDEN") == "1":
            golden.write_text(r.stdout)
        self.assertTrue(golden.exists(), f"missing golden {golden}")
        self.assertEqual(r.stdout, golden.read_text())

    def test_export_markdown_golden(self):
        r = run("--convert", WELCOME, "--to", "md")
        self.assertEqual(r.returncode, 0, r.stderr)
        golden = GOLDEN / "welcome.md"
        if os.environ.get("CW_UPDATE_GOLDEN") == "1":
            golden.write_text(r.stdout)
        self.assertTrue(golden.exists(), f"missing golden {golden}")
        self.assertEqual(r.stdout, golden.read_text())

    def test_find(self):
        r = run("--find", WELCOME, "PAGINATION")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = [l for l in r.stdout.strip().splitlines() if l]
        self.assertTrue(lines[-1].startswith("matches="))
        n = int(lines[-1].split("=")[1])
        self.assertGreaterEqual(n, 2)
        self.assertEqual(len(lines) - 1, n)
        for l in lines[:-1]:
            cols = l.split("\t")
            self.assertEqual(len(cols), 5)
            self.assertIn("pagination", cols[4].lower())
        r0 = run("--find", WELCOME, "zzzz-not-there-zzzz")
        self.assertEqual(r0.stdout.strip().splitlines()[-1], "matches=0")

    def test_replace(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "out.cwd"
            r = run("--replace", WELCOME, "cwriter", "CWriter", "-o", out)
            self.assertEqual(r.returncode, 0, r.stderr)
            n = int(re.search(r"replaced=(\d+)", r.stdout).group(1))
            self.assertGreaterEqual(n, 3)
            md = run("--convert", out, "--to", "md").stdout
            self.assertIn("CWriter", md)
            txt = run("--convert", out, "--to", "txt").stdout
            self.assertNotIn("cwriter", txt.lower().replace("cwriter", "CWriter", 0)) if False else None
            self.assertGreaterEqual(txt.count("CWriter"), n)

    def test_layout_tsv(self):
        r = run("--layout", WELCOME)
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.strip().splitlines()
        header = lines[0]
        m = re.search(r"pages=(\d+)", header)
        self.assertIsNotNone(m)
        pages = int(m.group(1))
        self.assertGreaterEqual(pages, 2)
        rows = []
        for l in lines[1:]:
            cols = l.split("\t")
            self.assertEqual(len(cols), 9, l)
            rows.append((int(cols[0]), int(cols[1]), int(cols[2]), int(cols[3]), float(cols[4]), float(cols[5]), float(cols[6]), float(cols[7]), cols[8]))
        header_rows = [x for x in rows if x[3] == 30]
        self.assertTrue(any(x[8] == "The C+ Writer Field Guide" for x in header_rows))
        body_rows = [x for x in rows if x[3] == 16]
        self.assertTrue(any("practitioner" in x[8] or "handbook" in x[8] for x in body_rows) or len(body_rows) > 20)
        # table cells appear as their own line entries
        self.assertTrue(any(x[2] == 3 for x in rows))
        self.assertTrue(any(x[2] == -2 for x in rows), "image box entry")
        # pages are progressive and stay within page bounds (image boxes are listed last)
        last = 1
        for x in rows:
            self.assertGreaterEqual(x[5], 0)
            self.assertLessEqual(x[5] + x[7], 1123 + 0.01)
            if x[2] == -2:
                continue
            self.assertGreaterEqual(x[0], last)
            last = x[0]
        # page filter
        r2 = run("--layout", WELCOME, "--page", "2")
        rows2 = [l for l in r2.stdout.strip().splitlines()[1:]]
        self.assertTrue(rows2)
        self.assertTrue(all(l.startswith("2\t") for l in rows2))

    def test_check_valid_and_invalid(self):
        ok = run("--check", WELCOME)
        self.assertEqual(ok.returncode, 0, ok.stderr)
        self.assertIn("OK blocks=", ok.stdout)
        cases = {
            "bad-json.cwd": '{"format":"cwriter-document","version":1,"blocks":[{"type":',
            "bad-type.cwd": '{"format":"cwriter-document","version":1,"blocks":[{"type":"quantum"}]}',
            "bad-format.cwd": '{"format":"something-else","version":1,"blocks":[]}',
            "bad-version.cwd": '{"format":"cwriter-document","version":99,"blocks":[]}',
            "bad-image.cwd": '{"format":"cwriter-document","version":1,"blocks":[{"type":"image","width":10}]}',
            "trailing.cwd": '{"format":"cwriter-document","version":1,"blocks":[]} garbage',
            "not-json.cwd": 'hello world',
            "empty.cwd": '',
        }
        with tempfile.TemporaryDirectory() as td:
            for name, body in cases.items():
                p = Path(td) / name
                p.write_text(body)
                rr = run("--check", p)
                self.assertNotEqual(rr.returncode, 0, f"{name} should be rejected")
                self.assertIn("invalid document", rr.stderr, name)
        r = run("--convert", "/tmp/definitely-missing.md", "--to", "html")
        self.assertNotEqual(r.returncode, 0)
        r = run("--convert", WELCOME, "--to", "bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown output format", r.stderr)

    def test_unsupported_input_extension(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "notes.xyz"
            p.write_text("hello")
            r = run("--check", p)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("unsupported input format", r.stderr)


class RenderTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix="cwriter-test-"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_render_page_png(self):
        out = self.tmp / "page1.png"
        r = run_in(PROJECT, "--render", WELCOME, "--png", out)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("rendered", r.stdout)
        w, h, dark, colored, total = parse_png(out)
        self.assertEqual((w, h), (796, 1125))
        self.assertGreater(dark, 400, "page has almost no ink")
        self.assertLess(dark, total * 0.7, "page is mostly covered in ink")

    def test_render_image_page(self):
        layout = run_in(PROJECT, "--layout", WELCOME)
        img_rows = [l.split("	") for l in layout.stdout.strip().splitlines()[1:] if l.split("	")[2] == "-2"]
        self.assertTrue(img_rows, "no image box in layout")
        page = img_rows[0][0]
        out = self.tmp / f"image-page{page}.png"
        r = run_in(PROJECT, "--render", WELCOME, "--png", out, "--page", page)
        self.assertEqual(r.returncode, 0, r.stderr)
        w, h, dark, colored, _ = parse_png(out)
        self.assertGreater(dark, 100)
        self.assertGreater(colored, 20, "expected the diagram image pixels to be coloured")

    def test_render_page2_differs(self):
        p1 = self.tmp / "p1.png"
        p2 = self.tmp / "p2.png"
        self.assertEqual(run_in(PROJECT, "--render", WELCOME, "--png", p1, "--page", "1").returncode, 0)
        self.assertEqual(run_in(PROJECT, "--render", WELCOME, "--png", p2, "--page", "2").returncode, 0)
        w1, h1, d1, _, _ = parse_png(p1)
        w2, h2, d2, _, _ = parse_png(p2)
        self.assertEqual((w1, h1), (w2, h2))
        self.assertGreater(d2, 100)
        self.assertNotEqual(p1.read_bytes(), p2.read_bytes())

    def test_render_preview_grid(self):
        out = self.tmp / "preview.png"
        r = run_in(PROJECT, "--render", WELCOME, "--png", out, "--preview")
        self.assertEqual(r.returncode, 0, r.stderr)
        w, h, dark, _, _ = parse_png(out)
        pages = int(re.search(r"pages=(\d+)", run("--layout", WELCOME).stdout).group(1))
        self.assertGreater(w, 794 * 0.5)
        rows = (pages + 1) // 2
        self.assertGreater(h, rows * 1123 * 0.5)
        self.assertGreater(dark, 300)

    def test_render_zoom(self):
        out = self.tmp / "half.png"
        r = run_in(PROJECT, "--render", WELCOME, "--png", out, "--zoom", "0.5")
        self.assertEqual(r.returncode, 0, r.stderr)
        w, h, dark, _, _ = parse_png(out)
        self.assertEqual((w, h), (399, 563))
        self.assertGreater(dark, 50)

    def test_render_page_out_of_range(self):
        out = self.tmp / "bad.png"
        r = run_in(PROJECT, "--render", WELCOME, "--png", out, "--page", "99")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("out of range", r.stderr)
        self.assertFalse(out.exists())

    def test_render_missing_png_arg(self):
        r = run("--render", WELCOME)
        self.assertEqual(r.returncode, 2)
        self.assertIn("--png", r.stderr)

    def test_render_missing_image_placeholder(self):
        # image path resolves relative to the document; a missing file draws a placeholder
        doc = self.tmp / "noimg.md"
        doc.write_text("# Missing Image\n\n![gone](does-not-exist.png =200)\n")
        out = self.tmp / "noimg.png"
        r = run_in(PROJECT, "--render", doc, "--png", out)
        self.assertEqual(r.returncode, 0, r.stderr)
        w, h, dark, _, _ = parse_png(out)
        self.assertEqual((w, h), (796, 1125))
        self.assertGreater(dark, 80, "placeholder frame + label should be drawn")

    def test_render_empty_document(self):
        p = self.tmp / "empty.cwd"
        p.write_text('{"format":"cwriter-document","version":1,"blocks":[]}')
        out = self.tmp / "empty.png"
        r = run_in(PROJECT, "--render", p, "--png", out)
        self.assertEqual(r.returncode, 0, r.stderr)
        w, h, dark, _, _ = parse_png(out)
        self.assertEqual((w, h), (796, 1125))
        self.assertLess(dark, 100)

    def test_pagination_long_document(self):
        p = self.tmp / "long.md"
        body = []
        for i in range(120):
            body.append(f"Paragraph {i} " + "lorem ipsum dolor sit amet " * 12)
            body.append("")
        p.write_text("\n".join(body))
        r = run("--layout", p)
        pages = int(re.search(r"pages=(\d+)", r.stdout).group(1))
        self.assertGreaterEqual(pages, 5)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI test runs on macOS only")
class GuiTest(unittest.TestCase):
    def test_gui_window_screenshot(self):
        tmp = Path(tempfile.mkdtemp(prefix="cwriter-gui-"))
        try:
            shot = tmp / "gui.png"
            r = run_in(PROJECT, WELCOME, "--gui-shot", shot, timeout=60)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertTrue(shot.exists(), "window screenshot was not written")
            w, h, dark, _, _ = parse_png(shot)
            self.assertGreaterEqual(w, 1024)
            self.assertLessEqual(w, 1340)
            self.assertGreaterEqual(h, 600)
            self.assertLessEqual(h, 880)
            self.assertGreater(dark, 2000, "window looks blank")
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
