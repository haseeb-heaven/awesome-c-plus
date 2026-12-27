import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "theos-reader"
BIN = PROJECT / "bin" / "theos-reader"
DIST = PROJECT / "dist" / "theos-reader-macos-arm64"
SAMPLE = PROJECT / "samples" / "sample.txt"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def winid_for(name):
    if not WINID.exists():
        return None
    r = subprocess.run([str(WINID), name], capture_output=True, text=True)
    if r.returncode != 0 or not r.stdout.strip():
        return None
    return r.stdout.splitlines()[0].split()[0]


def setUpModule():
    if os.environ.get("THEOS_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def make_epub(path, chapters, title="Epub Book", encrypted=False):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("mimetype", "application/epub+zip")
        z.writestr(
            "META-INF/container.xml",
            '<?xml version="1.0"?><container version="1.0" '
            'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
            '<rootfile full-path="OEBPS/content.opf" '
            'media-type="application/oebps-package+xml"/></rootfiles></container>',
        )
        if encrypted:
            z.writestr(
                "META-INF/encryption.xml",
                '<encryption><EncryptionMethod '
                'Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/></encryption>',
            )
        manifest = []
        spine = []
        for i, (head, body) in enumerate(chapters):
            manifest.append(
                f'<item id="c{i}" href="ch{i}.xhtml" media-type="application/xhtml+xml"/>'
            )
            spine.append(f'<itemref idref="c{i}"/>')
            z.writestr(
                f"OEBPS/ch{i}.xhtml",
                '<?xml version="1.0" encoding="utf-8"?>'
                '<html xmlns="http://www.w3.org/1999/xhtml"><head>'
                f"<title>{head}</title></head><body><h1>{head}</h1><p>{body}</p></body></html>",
            )
        z.writestr(
            "OEBPS/content.opf",
            '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="2.0">'
            f'<metadata><dc:title xmlns:dc="http://purl.org/dc/elements/1.1/">{title}</dc:title>'
            f'</metadata><manifest>{"".join(manifest)}</manifest><spine>{"".join(spine)}</spine></package>',
        )


class TheosBase(unittest.TestCase):
    def setUp(self):
        self.state = tempfile.mkdtemp(prefix="theos-state-")
        self.tmp = tempfile.mkdtemp(prefix="theos-docs-")
        self.env = {**os.environ, "THEOS_STATE_DIR": self.state}

    def tearDown(self):
        shutil.rmtree(self.state, ignore_errors=True)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_cli(self, *args, check=True, timeout=60):
        r = subprocess.run(
            [str(BIN), *map(str, args)], capture_output=True, text=True, env=self.env, timeout=timeout
        )
        if check:
            self.assertEqual(r.returncode, 0, f"args={args}\nstdout={r.stdout}\nstderr={r.stderr}")
        return r


class TheosHeadlessTest(TheosBase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 10_000)
        if sys.platform != "darwin":
            self.skipTest("dist/theos-reader-macos-arm64 is the committed macOS release binary")
        self.assertTrue(DIST.exists(), f"missing {DIST}")
        self.assertEqual(BIN.read_bytes(), DIST.read_bytes(), "dist binary is stale")

    def test_selftest(self):
        r = self.run_cli(SAMPLE, "--selftest", timeout=30)
        m = re.search(r"SELFTEST PASS (\d+)/(\d+)", r.stdout)
        self.assertIsNotNone(m, r.stdout)
        self.assertEqual(m.group(1), m.group(2))
        self.assertGreaterEqual(int(m.group(1)), 20)

    def test_stats(self):
        r = self.run_cli(SAMPLE, "--stats")
        stats = dict(line.split("=", 1) for line in r.stdout.strip().splitlines())
        self.assertEqual(int(stats["bytes"]), SAMPLE.stat().st_size)
        self.assertEqual(int(stats["lines"]), SAMPLE.read_text().count("\n"))
        self.assertGreaterEqual(int(stats["chapters"]), 25)
        self.assertEqual(stats["format"], "text")
        self.assertIn("Sample Book", stats["title"])

    def test_chapters(self):
        r = self.run_cli(SAMPLE, "--chapters")
        lines = [l for l in r.stdout.strip().splitlines() if l]
        self.assertEqual(len(lines), 25)
        self.assertIn("Chapter 1:", lines[1])
        self.assertIn("Chapter 24:", lines[-1])
        nums = [int(l.split("\t")[0]) for l in lines]
        self.assertEqual(nums, sorted(nums))
        self.assertEqual(len(set(nums)), len(nums))

    def test_toc(self):
        r = self.run_cli(SAMPLE, "--toc")
        rows = [l.split("\t") for l in r.stdout.strip().splitlines() if l]
        self.assertEqual(len(rows), 49, "1 title + 24 chapters + 24 notes headings")
        levels = {int(r[1]) for r in rows}
        self.assertEqual(levels, {1, 2, 3})
        nums = [int(r[0]) for r in rows]
        self.assertEqual(nums, sorted(nums))
        self.assertEqual(rows[0][2], "Theos Reader — Sample Book")
        self.assertTrue(any(r[1] == "2" and r[2].startswith("Chapter 1:") for r in rows))

    def test_search(self):
        r = self.run_cli(SAMPLE, "--search", "fuzzy")
        out_lines = r.stdout.strip().splitlines()
        self.assertTrue(out_lines[-1].startswith("matches="))
        n = int(out_lines[-1].split("=")[1])
        self.assertEqual(n, 10)
        self.assertEqual(len(out_lines) - 1, 10)
        for l in out_lines[:-1]:
            num, text = l.split("\t", 1)
            self.assertIn("fuzzy", text.lower())
            self.assertGreater(int(num), 0)
        r2 = self.run_cli(SAMPLE, "--search", "FUZZY")
        self.assertIn("matches=10", r2.stdout)
        r3 = self.run_cli(SAMPLE, "--search", "zzzznotfound")
        self.assertIn("matches=0", r3.stdout)

    def test_bench_scroll(self):
        r = self.run_cli(SAMPLE, "--bench-scroll", "5000", timeout=60)
        m = re.search(
            r"frames=5000 rows_per_frame=(\d+) avg_us=([\d.]+) p50_us=([\d.]+) p95_us=([\d.]+) max_us=([\d.]+)",
            r.stdout,
        )
        self.assertIsNotNone(m, r.stdout)
        self.assertGreater(int(m.group(1)), 10)
        self.assertLess(float(m.group(2)), 100.0, "frame layout unexpectedly slow")
        self.assertGreater(float(m.group(4)), 0.0)
        self.assertGreaterEqual(float(m.group(5)), float(m.group(4)))

    def test_missing_file(self):
        r = self.run_cli("/nonexistent/nope.txt", "--stats", check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("not found", r.stderr)

    def test_version(self):
        r = self.run_cli("--version")
        self.assertIn("theos-reader", r.stdout)
        h = self.run_cli("--help")
        self.assertIn("--gui-shot", h.stdout)
        self.assertIn("--bookmark-add", h.stdout)

    def test_error_handling(self):
        empty = Path(self.tmp) / "empty.txt"
        empty.write_text("")
        binary = Path(self.tmp) / "blob.bin"
        binary.write_bytes(bytes([0, 1, 2, 3, 4, 5, 6, 7] + [0] * 8))
        pdf = Path(self.tmp) / "doc.pdf"
        pdf.write_bytes(b"%PDF-1.7\n1 0 obj\n")
        for path, msg in [(empty, "empty"), (binary, "binary"), (pdf, "unsupported"), (self.tmp, "directory")]:
            r = self.run_cli(path, "--stats", check=False)
            self.assertEqual(r.returncode, 2, f"{path}: {r.stdout}{r.stderr}")
            self.assertIn(msg, r.stderr.lower())
        locked = Path(self.tmp) / "locked.txt"
        locked.write_text("some text\n")
        os.chmod(locked, 0)
        try:
            r = self.run_cli(locked, "--stats", check=False)
            if os.geteuid() != 0:
                self.assertEqual(r.returncode, 2)
                self.assertIn("permission denied", r.stderr)
        finally:
            os.chmod(locked, 0o600)

    def test_encodings(self):
        utf16 = Path(self.tmp) / "utf16.txt"
        utf16.write_bytes("Hello UTF16\nSecond line\nThird line\n".encode("utf-16"))
        r = self.run_cli(utf16, "--stats")
        self.assertIn("lines=3", r.stdout)
        page = self.run_cli(utf16, "--page", "1", "--page-size", "5").stdout
        self.assertIn("Hello UTF16", page)
        self.assertIn("Third line", page)
        bom = Path(self.tmp) / "bom.txt"
        bom.write_bytes(b"\xef\xbb\xbfOne\nTwo\n")
        r = self.run_cli(bom, "--page", "1", "--page-size", "5")
        self.assertTrue(r.stdout.splitlines()[1] == "One")
        crlf = Path(self.tmp) / "crlf.txt"
        crlf.write_bytes(b"Line one\r\nLine two\r\nLine three\r\n")
        r = self.run_cli(crlf, "--stats")
        self.assertIn("lines=3", r.stdout)
        # lone-CR (classic Mac) newlines normalize too
        cr = Path(self.tmp) / "cr.txt"
        cr.write_bytes(b"Alpha\rBeta\rGamma\r")
        self.assertIn("lines=3", self.run_cli(cr, "--stats").stdout)

    def test_html_import(self):
        html = Path(self.tmp) / "article.html"
        html.write_text(
            "<!DOCTYPE html><html><head><title>My HTML Doc</title>"
            "<style>body{color:red}</style><script>alert(1)</script></head><body>"
            "<h1>Chapter One</h1><p>Hello &amp; welcome to the <b>reader</b>.</p>"
            "<h2>Section A</h2><p>Fuzzy search works here.<br>Second line.</p>"
            "<ul><li>item one</li><li>item two</li></ul></body></html>"
        )
        stats = self.run_cli(html, "--stats").stdout
        self.assertIn("format=html", stats)
        self.assertIn("title=My HTML Doc", stats)
        self.assertIn("chapters=2", stats)
        page = self.run_cli(html, "--page", "1", "--page-size", "30").stdout
        self.assertIn("# Chapter One", page)
        self.assertIn("Hello & welcome to the reader.", page)
        self.assertIn("## Section A", page)
        self.assertIn("- item one", page)
        self.assertNotIn("alert", page)
        self.assertNotIn("color:red", page)
        chapters = self.run_cli(html, "--chapters").stdout.strip().splitlines()
        self.assertEqual(chapters[0].split("\t", 1)[1], "Chapter One")
        self.assertEqual(chapters[1].split("\t", 1)[1], "Section A")

    def test_epub_import(self):
        epub = Path(self.tmp) / "book.epub"
        make_epub(
            epub,
            [
                ("Chapter One", "The opening chapter with fuzzy words."),
                ("Chapter Two", "Another chapter here."),
            ],
            title="Epub Book",
        )
        stats = self.run_cli(epub, "--stats").stdout
        self.assertIn("format=epub", stats)
        self.assertIn("title=Epub Book", stats)
        self.assertIn("chapters=2", stats)
        chapters = self.run_cli(epub, "--toc").stdout.strip().splitlines()
        self.assertEqual(len(chapters), 2)
        self.assertIn("Chapter One", chapters[0])
        self.assertIn("Chapter Two", chapters[1])
        self.assertIn("matches=1", self.run_cli(epub, "--search", "fuzzy").stdout)
        page = self.run_cli(epub, "--page", "1", "--page-size", "30").stdout
        self.assertIn("The opening chapter with fuzzy words.", page)
        self.assertIn("Another chapter here.", page)

    def test_epub_errors(self):
        broken = Path(self.tmp) / "broken.epub"
        broken.write_bytes(b"PK\x03\x04 not a zip")
        r = self.run_cli(broken, "--stats", check=False)
        self.assertEqual(r.returncode, 2)
        self.assertIn("corrupt EPUB", r.stderr)
        locked = Path(self.tmp) / "locked.epub"
        make_epub(locked, [("Chapter One", "Text.")], encrypted=True)
        r = self.run_cli(locked, "--stats", check=False)
        self.assertEqual(r.returncode, 2)
        self.assertIn("DRM-protected", r.stderr)

    def test_markdown_heading_levels(self):
        md = Path(self.tmp) / "notes.md"
        md.write_text("# Book Title\n\nintro\n\n## Part One\n\n### Detail\n\ntext\n\n## Part Two\n\nmore\n")
        toc = [l.split("\t") for l in self.run_cli(md, "--toc").stdout.strip().splitlines()]
        self.assertEqual([r[1] for r in toc], ["1", "2", "3", "2"])
        chapters = self.run_cli(md, "--chapters").stdout.strip().splitlines()
        self.assertEqual(len(chapters), 3, "--chapters lists level 1-2 only")
        self.assertEqual(self.run_cli(md, "--stats").stdout.count("title=Book Title"), 1)

    def test_pagination(self):
        pages = self.run_cli(SAMPLE, "--pages", "--page-size", "100").stdout
        m = re.search(r"pages=(\d+) total_rows=(\d+) rows_per_page=100", pages)
        self.assertIsNotNone(m, pages)
        total_pages = int(m.group(1))
        total_rows = int(m.group(2))
        self.assertEqual(total_pages, (total_rows + 99) // 100)
        p1 = self.run_cli(SAMPLE, "--page", "1", "--page-size", "100").stdout.splitlines()
        p2 = self.run_cli(SAMPLE, "--page", "2", "--page-size", "100").stdout.splitlines()
        self.assertTrue(p1[0].startswith("page=1/"))
        self.assertTrue(p1[0].endswith("rows=1-100 total_rows=" + str(total_rows)))
        self.assertTrue(p2[0].startswith("page=2/"))
        self.assertEqual(len(p1) - 1, 100)
        # clamping beyond last page returns the last page
        last = self.run_cli(SAMPLE, "--page", "99999", "--page-size", "100").stdout.splitlines()
        self.assertTrue(last[0].startswith(f"page={total_pages}/{total_pages}"))
        # every non-empty page line joins back into the document text order
        joined = "\n".join(l for l in p1[1:] if l).strip()
        self.assertIn("Theos Reader", joined)

    def test_wrapped_pagination(self):
        p = self.run_cli(SAMPLE, "--page", "1", "--page-size", "30", "--page-cols", "50")
        header = p.stdout.splitlines()[0]
        m = re.search(r"page=1/(\d+) rows=1-30 total_rows=(\d+)", header)
        self.assertIsNotNone(m, header)
        self.assertGreater(int(m.group(2)), 1439, "wrapping must add rows")
        rows = p.stdout.splitlines()[1:]
        self.assertLessEqual(len(rows), 30)
        for row in rows:
            self.assertLessEqual(len(row), 50, f"row exceeds wrap column: {row!r}")
        # content is not lost: adjacent pages do not repeat rows
        p2 = self.run_cli(SAMPLE, "--page", "2", "--page-size", "30", "--page-cols", "50")
        r2 = p2.stdout.splitlines()[1:]
        self.assertNotEqual(rows, r2)

    def test_bookmarks_persist(self):
        self.run_cli(SAMPLE, "--bookmark-add", "12")
        self.run_cli(SAMPLE, "--bookmark-add", "60")
        bookmarks = self.run_cli(SAMPLE, "--bookmarks").stdout.strip().splitlines()
        self.assertEqual([b.split("\t")[0] for b in bookmarks], ["12", "60"])
        self.assertIn("Notes", bookmarks[1])
        # duplicate add is a no-op
        r = self.run_cli(SAMPLE, "--bookmark-add", "12")
        self.assertIn("exists", r.stdout)
        self.assertEqual(len(self.run_cli(SAMPLE, "--bookmarks").stdout.strip().splitlines()), 2)
        # toggling and removing persist between processes
        self.run_cli(SAMPLE, "--bookmark-toggle", "60")
        self.assertEqual([b.split("\t")[0] for b in self.run_cli(SAMPLE, "--bookmarks").stdout.strip().splitlines()], ["12"])
        self.run_cli(SAMPLE, "--bookmark-remove", "12")
        self.assertEqual(self.run_cli(SAMPLE, "--bookmarks").stdout.strip(), "")
        # marks are scoped per document
        other = Path(self.tmp) / "other.txt"
        other.write_text("One\nTwo\nThree\n")
        self.run_cli(other, "--bookmark-add", "2")
        self.assertEqual(len(self.run_cli(other, "--bookmarks").stdout.strip().splitlines()), 1)

    def test_highlights_persist(self):
        self.run_cli(SAMPLE, "--highlight-add", "20", "blue")
        self.run_cli(SAMPLE, "--highlight-add", "30", "green")
        hl = self.run_cli(SAMPLE, "--highlights").stdout.strip().splitlines()
        self.assertEqual(len(hl), 2)
        self.assertTrue(hl[0].startswith("20\tblue\t"))
        self.assertTrue(hl[1].startswith("30\tgreen\t"))
        r = self.run_cli(SAMPLE, "--highlight-add", "40", "magenta", check=False)
        self.assertEqual(r.returncode, 2)
        self.run_cli(SAMPLE, "--highlight-remove", "20")
        hl = self.run_cli(SAMPLE, "--highlights").stdout.strip().splitlines()
        self.assertEqual(len(hl), 1)
        self.assertTrue(hl[0].startswith("30\tgreen\t"))
        self.run_cli(SAMPLE, "--clear-marks")
        self.assertEqual(self.run_cli(SAMPLE, "--highlights").stdout.strip(), "")
        self.assertEqual(self.run_cli(SAMPLE, "--bookmarks").stdout.strip(), "")

    def test_reading_position_restore(self):
        r = self.run_cli(SAMPLE, "--goto", "300")
        self.assertIn("line=300", r.stdout)
        pos = self.run_cli(SAMPLE, "--position").stdout
        self.assertIn("line=300", pos)
        self.assertIn("row=0", pos)
        pct = float(re.search(r"percent=([\d.]+)", pos).group(1))
        self.assertGreater(pct, 15.0)
        self.assertLess(pct, 30.0)
        # a fresh open restores that position unless --no-restore is passed
        self.assertIn("line=300", self.run_cli(SAMPLE, "--position").stdout)
        self.assertIn("line=1", self.run_cli(SAMPLE, "--no-restore", "--position").stdout)
        self.run_cli(SAMPLE, "--goto", "50%")
        p2 = float(re.search(r"percent=([\d.]+)", self.run_cli(SAMPLE, "--position").stdout).group(1))
        self.assertAlmostEqual(p2, 50.0, delta=1.0)
        self.run_cli(SAMPLE, "--goto", "99999")
        self.assertIn("line=1439", self.run_cli(SAMPLE, "--position").stdout)

    def test_settings_persist(self):
        s = self.run_cli("--settings").stdout
        self.assertIn("theme=light", s)
        self.assertIn("font_scale=2", s)
        self.run_cli("--set", "theme=dark")
        self.run_cli("--set", "font_scale=3")
        self.run_cli("--set", "line_spacing=180")
        self.run_cli("--set", "page_mode=1")
        self.assertEqual(self.run_cli("--get", "theme").stdout.strip(), "dark")
        s2 = self.run_cli("--settings").stdout
        self.assertIn("font_scale=3", s2)
        self.assertIn("line_spacing=180", s2)
        self.assertIn("page_mode=1", s2)
        bad = self.run_cli("--set", "theme=neon", check=False)
        self.assertEqual(bad.returncode, 2)
        self.assertIn("theme must be", bad.stderr)
        bad2 = self.run_cli("--set", "font_scale=99", check=False)
        self.assertEqual(bad2.returncode, 2)
        self.assertEqual(self.run_cli("--get", "nope", check=False).returncode, 2)
        self.run_cli("--reset-settings")
        self.assertIn("theme=light", self.run_cli("--settings").stdout)

    def test_library_and_recent(self):
        a = Path(self.tmp) / "alpha.txt"
        a.write_text("# Alpha Book\n\nfirst line\nsecond line\n")
        b = Path(self.tmp) / "beta.md"
        b.write_text("# Beta Book\n\nbeta body\n")
        c = Path(self.tmp) / "gamma.epub"
        make_epub(c, [("Gamma One", "gamma body")], title="Gamma Book")
        self.run_cli("--import", a)
        self.run_cli("--import", b)
        self.run_cli("--import", c)
        lib = self.run_cli("--library").stdout.strip().splitlines()
        self.assertEqual(len(lib), 3)
        paths = [l.split("\t")[0] for l in lib]
        self.assertEqual(paths[0], str(c.resolve()))
        self.assertEqual(paths[1], str(b.resolve()))
        self.assertEqual(paths[2], str(a.resolve()))
        recent = self.run_cli("--recent", "2").stdout.strip().splitlines()
        self.assertEqual(recent, [str(c.resolve()), str(b.resolve())])
        # missing file is still listed and flagged
        a.unlink()
        lib2 = self.run_cli("--library").stdout
        self.assertIn("missing", lib2)
        # reading a document updates progress and moves it to the top
        self.run_cli(b, "--goto", "2", "--bookmark-add", "2")
        lib3 = self.run_cli("--library").stdout.strip().splitlines()
        self.assertEqual(lib3[0].split("\t")[0], str(b.resolve()))
        self.assertIn("\tmarkdown\t", lib3[0])
        self.run_cli("--library-remove", str(a.resolve()))
        self.assertNotIn(str(a.resolve()), self.run_cli("--library").stdout)
        # importing a directory picks up supported files and skips others
        d = Path(self.tmp) / "folder"
        d.mkdir()
        (d / "one.txt").write_text("first\n")
        (d / "two.html").write_text("<html><body><p>hello</p></body></html>")
        (d / "skip.bin").write_bytes(bytes([0, 1, 2]))
        r = self.run_cli("--import", d)
        self.assertEqual(r.stdout.count("imported\t"), 2)
        self.assertEqual(len(self.run_cli("--recent", "10").stdout.strip().splitlines()), 4)

    def test_large_document(self):
        big = Path(self.tmp) / "big-book.txt"
        with big.open("w") as f:
            f.write("# Big Book\n\n")
            for ch in range(1, 101):
                f.write(f"## Chapter {ch}: Section {ch}\n\n")
                for p in range(50):
                    f.write(("reader page text layout chapter stream index line " * 5).strip() + "\n\n")
        size_mb = big.stat().st_size / (1024 * 1024)
        self.assertGreater(size_mb, 1.0)
        t0 = time.perf_counter()
        stats = self.run_cli(big, "--stats").stdout
        open_s = time.perf_counter() - t0
        lines = int(re.search(r"lines=(\d+)", stats).group(1))
        self.assertGreater(lines, 9000)
        self.assertIn("chapters=101", stats)
        t0 = time.perf_counter()
        pages = self.run_cli(big, "--pages", "--page-size", "42", "--page-cols", "100").stdout
        self.assertIn("total_rows=", pages)
        page_s = time.perf_counter() - t0
        t0 = time.perf_counter()
        mid = self.run_cli(big, "--page", "50", "--page-size", "42", "--page-cols", "100").stdout
        jump_s = time.perf_counter() - t0
        self.assertIn("page=50/", mid)
        self.assertIn("reader page text layout", mid)
        t0 = time.perf_counter()
        found = self.run_cli(big, "--search", "reader page text layout").stdout
        search_s = time.perf_counter() - t0
        self.assertIn("matches=", found)
        # generous ceilings: any regression into quadratic behaviour trips these
        self.assertLess(open_s, 2.0, f"open+index too slow: {open_s:.2f}s")
        self.assertLess(page_s, 2.0, f"wrap index too slow: {page_s:.2f}s")
        self.assertLess(jump_s, 2.0, f"page jump too slow: {jump_s:.2f}s")
        self.assertLess(search_s, 2.0, f"search too slow: {search_s:.2f}s")


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI tests run on macOS only")
class TheosGuiTest(TheosBase):
    def shot(self, name, actions=None, extra=()):
        out = Path(self.tmp) / f"{name}.bmp"
        args = [SAMPLE, "--gui-shot", out, *extra]
        if actions:
            args += ["--actions", actions]
        self.run_cli(*args, timeout=45)
        data = out.read_bytes()
        self.assertEqual(data[:2], b"BM", "not a BMP capture")
        self.assertGreater(len(data), 20_000)
        # parse BMP header for width/height sanity
        import struct
        w, h = struct.unpack_from("<ii", data, 18)
        self.assertGreaterEqual(abs(w), 480)
        self.assertGreaterEqual(abs(h), 320)
        return data

    def test_gui_renders_states(self):
        skip_if_locked(self)
        main = self.shot("main", "goto:100")
        self.shot("search", "find:fuzzy;jumpmatch")
        self.shot("toc", "toc;select:2")
        dark = self.shot("dark", "theme:dark;goto:100;jumpmatch")
        self.shot("library", "library")
        self.shot("help", "help")
        paged = self.shot("paged", "paged")
        self.assertNotEqual(main, dark, "theme change must redraw with different colours")
        self.assertNotEqual(main, paged, "paged mode adds a progress strip")
        # theme action persists settings
        self.assertEqual(self.run_cli("--get", "theme").stdout.strip(), "dark")
        # window geometry is saved after a GUI run
        settings = self.run_cli("--settings").stdout
        m = re.search(r"window_w=(\d+)", settings)
        self.assertIsNotNone(m)
        self.assertGreaterEqual(int(m.group(1)), 480)
        self.assertIn("window_h=", settings)

    def test_gui_marks_and_library_actions(self):
        skip_if_locked(self)
        a = Path(self.tmp) / "alpha.txt"
        a.write_text("# Alpha\n\nbody\n")
        self.run_cli("--import", a)
        self.shot("marks", "bookmark;highlight;marks;select:0")
        marks = self.run_cli(SAMPLE, "--bookmarks").stdout
        self.assertTrue(marks.startswith("1\t"), marks)
        self.assertIn("bookmark=5", self.run_cli(SAMPLE, "--bookmark-add", "5").stdout)
        # library panel lists the imported document in the capture
        lib = self.shot("library2", "library")
        self.assertGreater(len(lib), 20_000)

    def test_window_opens_and_scrolls(self):
        skip_if_locked(self)
        proc = subprocess.Popen(
            [str(BIN), str(SAMPLE)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=self.env
        )
        try:
            wid = None
            for _ in range(30):
                time.sleep(0.2)
                wid = winid_for("theos-reader")
                if wid:
                    break
            self.assertIsNone(proc.poll(), "theos-reader exited right after launch")
            if wid is not None:
                script = (
                    'tell application "System Events" to tell (first process whose unix id is '
                    f"{proc.pid}) to set frontmost to true"
                )
                subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
                time.sleep(0.3)
                subprocess.run(
                    ["osascript", "-e", 'tell application "System Events" to key code 121'],
                    capture_output=True,
                    text=True,
                )
                time.sleep(0.5)
                self.assertIsNone(proc.poll(), "theos-reader exited while scrolling")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            time.sleep(0.3)
        self.assertEqual(self.run_cli(SAMPLE, "--position", check=False).returncode, 0)


if __name__ == "__main__":
    unittest.main()
