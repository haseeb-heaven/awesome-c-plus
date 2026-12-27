"""End-to-end tests for cody (headless core + CLI + GUI launch).

Run with:  python3 -m pytest tests/cody/test_cody.py -q
or:        python3 tests/cody/test_cody.py
"""
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cody"
BIN = PROJECT / "bin" / "cody"
SAMPLE = PROJECT / "samples" / "welcome.txt"
SAMPLES = PROJECT / "samples"


def setUpModule():
    if os.environ.get("CODY_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def run(*args, timeout=60, env=None, input_text=None):
    merged = os.environ.copy()
    if env:
        merged.update(env)
    return subprocess.run([str(BIN), *[str(a) for a in args]], capture_output=True, text=True,
                          timeout=timeout, env=merged, input=input_text)


def make_doc(path: Path, approx_bytes: int) -> int:
    import random
    random.seed(7)
    words = ["alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu"]
    lines = []
    total = 0
    i = 0
    while total < approx_bytes:
        n = random.randint(6, 14)
        line = " ".join(random.choice(words) for _ in range(n)) + ("" if i % 7 else " the piece")
        lines.append(line)
        total += len(line) + 1
        i += 1
    path.write_text("\n".join(lines) + "\n")
    return i


def png_size(path: Path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    w, h = struct.unpack(">II", data[16:24])
    return w, h


def screen_locked() -> bool:
    if sys.platform != "darwin":
        return False
    try:
        r = subprocess.run(["ioreg", "-n", "Root", "-d1", "-a"], capture_output=True, text=True, timeout=5)
        return "CGSSessionScreenIsLocked" in r.stdout and "<true/>" in r.stdout
    except Exception:
        return False


class CodySelftest(unittest.TestCase):
    """The ``--selftest`` mode exercises the headless core: piece-table
    editing, grouped multi-level undo/redo, line index, find/replace, EOL
    handling, syntax classification, workspace tree and recent files."""

    def test_selftest_passes(self):
        r = run("--selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        m = re.search(r"SELFTEST PASS (\d+)/\1", r.stdout)
        self.assertIsNotNone(m, r.stdout + r.stderr)
        self.assertGreaterEqual(int(m.group(1)), 146)
        self.assertIn("arena_pages=", r.stdout)

    def test_release_binary_selftest(self):
        if sys.platform != "darwin":
            self.skipTest("dist/cody-macos-arm64 is the committed macOS release binary")
        dist = PROJECT / "dist" / "cody-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")
        r = subprocess.run([str(dist), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertIn("SELFTEST PASS", r.stdout)

    def test_binary_is_real_cplus_build(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 20_000)


class CodyCli(unittest.TestCase):
    def test_version_and_help(self):
        self.assertIn("cody", run("--version").stdout)
        h = run("--help").stdout
        for flag in ("--selftest", "--tree", "--bench", "--bench-ui", "--classify", "--lang",
                     "--save", "--regex", "--regex-replace", "--lineop", "--settings", "--set",
                     "--screenshot"):
            self.assertIn(flag, h)

    def test_tree_lists_nested_workspace(self):
        r = run("--tree", SAMPLES)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout.splitlines()
        self.assertIn("hello.cp", out)
        self.assertIn("docs/", out)
        self.assertIn("  notes.md", out)

    def test_stats(self):
        r = run("--stats", SAMPLES / "welcome.txt")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"lines=\d+ words=\d+ chars=\d+")

    def test_lang_detection(self):
        expect = {"hello.cp": "C/C++", "util.py": "Python", "app.js": "JavaScript",
                  "data.json": "JSON", "welcome.md": "Markdown", "deploy.sh": "Shell",
                  "welcome.txt": "Plain Text"}
        for name, lang in expect.items():
            self.assertEqual(run("--lang", SAMPLES / name).stdout.strip(), lang, name)

    def test_indent_detection(self):
        expect = {"hello.cp": "indent=spaces width=4 lang=C/C++",
                  "util.py": "indent=spaces width=4 lang=Python",
                  "welcome.md": "indent=spaces width=4 lang=Markdown"}
        for name, line in expect.items():
            r = run("--indent", SAMPLES / name)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), line, name)
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
            fh.write("int main(void) {\n\tif (x) {\n\t\treturn 1;\n\t}\n}\n")
            tabs_path = fh.name
        try:
            r = run("--indent", tabs_path)
            self.assertEqual(r.stdout.strip(), "indent=tabs width=4 lang=C/C++", r.stdout)
        finally:
            os.unlink(tabs_path)

    def test_bracket_matching(self):
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
            fh.write("int f(void) { return g(1 + 2); }\n")
            path = fh.name
        try:
            body = Path(path).read_bytes()
            open_at = body.index(b"{")
            close_at = body.index(b"}")
            r = run("--match", path, str(open_at))
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), f"match open={open_at} close={close_at}")
            # cursor right after the closing brace matches the same pair
            r = run("--match", path, str(close_at + 1))
            self.assertEqual(r.stdout.strip(), f"match open={open_at} close={close_at}")
            # a position with no bracket next to it reports none
            r = run("--match", path, "2")
            self.assertEqual(r.returncode, 1)
            self.assertIn("match none", r.stdout)
        finally:
            os.unlink(path)

    def test_classify_c(self):
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
            fh.write("int main(void) {\n    // hi\n    return 42;\n}\n")
            path = fh.name
        try:
            r = run("--classify", path)
            self.assertEqual(r.returncode, 0, r.stderr)
            lines = r.stdout.splitlines()
            styles = [ln.split("\t")[2] for ln in lines]
            # line 1: "int" (5) and "void" (5) are types, "main" is an identifier
            self.assertEqual(styles[0], "5550000005555000")
            # line 2: only the comment is styled (3)
            self.assertEqual(styles[1], "000033333")
            # line 3: "return" is a keyword (1), 42 is a number (4)
            self.assertEqual(styles[2], "00001111110440")
        finally:
            os.unlink(path)

    def test_classify_state_carries_block_comment(self):
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
            fh.write("/* open\nstill inside\nend */ int x;\n")
            path = fh.name
        try:
            lines = run("--classify", path).stdout.splitlines()
            self.assertEqual(lines[0].split("\t")[1], "1")
            self.assertEqual(lines[1].split("\t")[1], "1")
            self.assertEqual(lines[2].split("\t")[1], "0")
        finally:
            os.unlink(path)

    def test_classify_python(self):
        with tempfile.NamedTemporaryFile("w", suffix=".py", delete=False) as fh:
            fh.write("def f(x):\n    return x + 1  # sum\n")
            path = fh.name
        try:
            lines = run("--classify", path).stdout.splitlines()
            self.assertEqual(lines[0].split("\t")[2], "111000000")
            self.assertEqual(lines[1].split("\t")[2], "00001111110000040033333")
        finally:
            os.unlink(path)

    def test_grep_workspace(self):
        r = run("--grep", SAMPLES, "piece")
        self.assertEqual(r.returncode, 0)
        self.assertIn("welcome.md:", r.stdout)

    def test_bench_reports_json(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as fh:
            fh.write(("hello piece world\n" * 2000))
            path = fh.name
        try:
            r = run("--bench", path, 50)
            data = json.loads(r.stdout)
            for key in ("open_ms", "insert_us_avg", "delete_us_avg", "find_us_avg", "rss_end_kb"):
                self.assertIn(key, data)
            self.assertGreater(data["bytes"], 30000)
            self.assertLess(data["open_ms"], 5000)
            self.assertLess(data["insert_us_avg"], 1000)
        finally:
            os.unlink(path)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI test runs on macOS only")
class CodyGui(unittest.TestCase):
    @unittest.skipIf(screen_locked(), "screen is locked; System Events cannot read window titles")
    def test_launch_window_with_sample(self):
        sample_copy = Path(tempfile.gettempdir()) / f"cody_test_{os.getpid()}.txt"
        shutil.copyfile(SAMPLE, sample_copy)
        proc = subprocess.Popen([str(BIN), str(sample_copy)],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
            self.assertIn(sample_copy.stem, title, f"window title was {title!r}")
            self.assertIsNone(proc.poll(), "cody exited early")
            self.assertGreater(sample_copy.stat().st_size, 500)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            sample_copy.unlink(missing_ok=True)


class CodyRegexCli(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="cody_regex_"))
        self.file = self.dir / "sample.txt"
        self.file.write_text("alpha 123 beta 456\nfoo:bar\n")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_regex_matches_with_positions(self):
        r = run("--regex", self.file, "[0-9]+")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.splitlines()
        self.assertEqual(len(lines), 2)
        self.assertEqual(lines[0], "6 3 1 123")
        self.assertIn("matches=2", r.stderr)

    def test_regex_case_flag(self):
        self.assertEqual(run("--regex", self.file, "ALPHA").returncode, 1)
        r = run("--regex", self.file, "ALPHA", "--icase")
        self.assertEqual(r.returncode, 0)
        self.assertIn("0 5 1 alpha", r.stdout)

    def test_regex_invalid_returns_2(self):
        r = run("--regex", self.file, "[abc")
        self.assertEqual(r.returncode, 2)
        self.assertIn("invalid regex", r.stderr)

    def test_regex_replace_groups(self):
        r = run("--regex-replace", self.file, r"(\w+):(\w+)", "$2-$1")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout, "alpha 123 beta 456\nbar-foo\n")

    def test_regex_replace_icase(self):
        r = run("--regex-replace", self.file, "alpha", "A", "--icase")
        self.assertEqual(r.stdout, "A 123 beta 456\nfoo:bar\n")


class CodyLineOpsCli(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="cody_lineop_"))

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def _file(self, name, text):
        p = self.dir / name
        p.write_text(text)
        return p

    def test_duplicate_and_move(self):
        f = self._file("a.txt", "one\ntwo\nthree\n")
        self.assertEqual(run("--lineop", f, "duplicate", 2).stdout, "one\ntwo\ntwo\nthree\n")
        self.assertEqual(run("--lineop", f, "up", 2).stdout, "two\none\nthree\n")
        self.assertEqual(run("--lineop", f, "down", 2).stdout, "one\nthree\ntwo\n")
        self.assertEqual(run("--lineop", f, "delete", 2).stdout, "one\nthree\n")

    def test_comment_prefix_by_language(self):
        c = self._file("a.c", "int a;\nint b;\n")
        self.assertEqual(run("--lineop", c, "comment", 1, 2).stdout, "// int a;\n// int b;\n")
        py = self._file("a.py", "x = 1\ny = 2\n")
        self.assertEqual(run("--lineop", py, "comment", 1, 2).stdout, "# x = 1\n# y = 2\n")

    def test_indent_outdent_trim(self):
        f = self._file("a.txt", "a\nb\nc  \n")
        self.assertEqual(run("--lineop", f, "indent", 1, 2).stdout, "    a\n    b\nc  \n")
        g = self._file("b.txt", "    a\n    b\n")
        self.assertEqual(run("--lineop", g, "outdent", 1, 2).stdout, "a\nb\n")
        t = self._file("c.txt", "a  \nb\t\nc ")
        self.assertEqual(run("--lineop", t, "trim", 1).stdout, "a\nb\nc")


class CodyAtomicSave(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="cody_save_"))

    def tearDown(self):
        for p in self.dir.glob("*"):
            try:
                p.chmod(0o644)
            except Exception:
                pass
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_atomic_save_creates_backup_and_no_temp(self):
        target = self.dir / "note.txt"
        r1 = run("--save", target, input_text="first version")
        self.assertEqual(r1.returncode, 0, r1.stderr)
        self.assertEqual(target.read_text(), "first version")
        r2 = run("--save", target, input_text="second version")
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertEqual(target.read_text(), "second version")
        self.assertEqual((self.dir / "note.txt~").read_text(), "first version")
        self.assertEqual(list(self.dir.glob("*.cody.tmp.*")), [])

    def test_readonly_and_missing_directory_errors(self):
        target = self.dir / "ro.txt"
        target.write_text("locked")
        target.chmod(0o444)
        r = run("--save", target, input_text="nope")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("permission denied", r.stderr)
        self.assertEqual(target.read_text(), "locked")
        r2 = run("--save", self.dir / "missing" / "file.txt", input_text="x")
        self.assertNotEqual(r2.returncode, 0)
        self.assertIn("no such directory", r2.stderr)
        r3 = run("--save", self.dir, input_text="x")
        self.assertNotEqual(r3.returncode, 0)
        self.assertIn("directory", r3.stderr)

    def test_crlf_roundtrip_through_save(self):
        target = self.dir / "win.txt"
        r = run("--save", target, input_text="a\r\nb\r\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(target.read_bytes(), b"a\r\nb\r\n")


class CodySettingsCli(unittest.TestCase):
    def setUp(self):
        self.home = Path(tempfile.mkdtemp(prefix="cody_home_"))
        self.env = {"CODY_HOME": str(self.home)}

    def tearDown(self):
        shutil.rmtree(self.home, ignore_errors=True)

    def settings(self):
        r = run("--settings", env=self.env)
        data = {}
        for line in r.stdout.splitlines():
            k, _, v = line.partition("=")
            data.setdefault(k, []).append(v)
        return data

    def test_defaults_and_persistence(self):
        s = self.settings()
        self.assertEqual(s["theme"], ["dark"])
        self.assertEqual(s["font_pt"], ["15"])
        self.assertEqual(s["tab_width"], ["4"])
        r = run("--set", "theme", "light", env=self.env)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(run("--set", "font_pt", "18", env=self.env).returncode, 0)
        self.assertEqual(run("--set", "wrap", "0", env=self.env).returncode, 0)
        self.assertEqual(run("--set", "tab_width", "2", env=self.env).returncode, 0)
        self.assertEqual(run("--set", "workspace", "/tmp/ws", env=self.env).returncode, 0)
        s = self.settings()
        self.assertEqual(s["theme"], ["light"])
        self.assertEqual(s["font_pt"], ["18"])
        self.assertEqual(s["wrap"], ["0"])
        self.assertEqual(s["tab_width"], ["2"])
        self.assertEqual(s["workspace"], ["/tmp/ws"])

    def test_session_entries_and_validation(self):
        run("--set", "session", "/tmp/one.txt", env=self.env)
        run("--set", "session", "/tmp/two.txt", env=self.env)
        run("--set", "session", "/tmp/one.txt", env=self.env)
        s = self.settings()
        self.assertEqual(s["session"], ["/tmp/one.txt", "/tmp/two.txt"])
        run("--set", "session", "", env=self.env)
        self.assertNotIn("session", self.settings())
        bad = run("--set", "tab_width", "3", env=self.env)
        self.assertEqual(bad.returncode, 2)
        unknown = run("--set", "nope", "1", env=self.env)
        self.assertEqual(unknown.returncode, 2)


class CodyLargeFile(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = Path(tempfile.mkdtemp(prefix="cody_large_"))
        cls.file = cls.dir / "big.txt"
        cls.lines = make_doc(cls.file, 5_000_000)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def test_buffer_latency_budget(self):
        r = run("--bench", self.file, 200, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        self.assertGreater(d["bytes"], 4_500_000)
        self.assertGreater(d["lines"], 70_000)
        self.assertLess(d["open_ms"], 1000)
        self.assertLess(d["insert_us_avg"], 100)
        self.assertLess(d["delete_us_avg"], 100)
        self.assertLess(d["find_us_avg"], 100_000)
        self.assertLess(d["rss_end_kb"], 400_000)

    def test_ui_frame_latency_budget(self):
        r = run("--bench-ui", self.file, 30, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        self.assertLess(d["rows_per_frame_ms"], 25)
        self.assertLess(d["cursor_us"], 50)
        self.assertLess(d["stats_ms"], 1000)

    @unittest.skipUnless(sys.platform == "darwin" or os.environ.get("DISPLAY"),
                         "SDL3 screenshot rendering needs a display session")
    def test_large_file_gui_screenshot_is_quick(self):
        out = self.dir / "large.png"
        t0 = time.perf_counter()
        r = run("--screenshot", out, "large", self.file, timeout=60,
                env={"CODY_HOME": str(self.dir / "cfg")})
        elapsed = time.perf_counter() - t0
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("SCREENSHOT", r.stdout)
        self.assertLess(elapsed, 10.0)
        w, h = png_size(out)
        self.assertGreaterEqual(w, 1000)
        self.assertGreater(out.stat().st_size, 20_000)


@unittest.skipUnless(sys.platform == "darwin" or os.environ.get("DISPLAY"),
                     "SDL3 screenshot rendering needs a display session")
class CodyScreenshots(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = Path(tempfile.mkdtemp(prefix="cody_shot_"))
        cls.env = {"CODY_HOME": str(cls.dir / "cfg")}
        cls.sample = SAMPLES / "welcome.md"

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def shot(self, scene, *files):
        out = self.dir / f"{scene}.png"
        args = ["--screenshot", out, scene, *(files or (self.sample,))]
        r = run(*args, env=self.env, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("SCREENSHOT", r.stdout)
        self.assertTrue(out.exists())
        w, h = png_size(out)
        self.assertGreaterEqual(w, 1000)
        self.assertGreaterEqual(h, 600)
        self.assertGreater(out.stat().st_size, 15_000)
        return out

    def test_scenes_render_distinct_screens(self):
        editor = self.shot("editor", SAMPLES / "welcome.cp", SAMPLES / "util.py", SAMPLES / "welcome.md")
        find = self.shot("find")
        palette = self.shot("palette")
        prefs = self.shot("prefs")
        regex = self.shot("regex")
        light = self.shot("light")
        sizes = {p.name: p.stat().st_size for p in (editor, find, palette, prefs, regex, light)}
        self.assertEqual(len(set(sizes.values())), len(sizes), f"scenes rendered identically: {sizes}")
        self.assertGreater(editor.stat().st_size, find.stat().st_size)

    def test_replace_confirm_and_contrast_scenes(self):
        for scene in ("replace", "confirm", "palette-all", "contrast"):
            self.shot(scene)


if __name__ == "__main__":
    unittest.main()
