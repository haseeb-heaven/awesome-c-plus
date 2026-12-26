"""End-to-end tests for smoo (headless core + CLI + GUI launch).

Run with:  python3 -m pytest tests/smoo/test_smoo.py -q
or:        python3 tests/smoo/test_smoo.py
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

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "smoo"
BIN = PROJECT / "bin" / "smoo"
SAMPLE = PROJECT / "samples" / "welcome.txt"
SAMPLES = PROJECT / "samples"


def setUpModule():
    if os.environ.get("SMOO_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def run(*args, timeout=60):
    return subprocess.run([str(BIN), *[str(a) for a in args]], capture_output=True, text=True, timeout=timeout)


class SmooSelftest(unittest.TestCase):
    """The ``--selftest`` mode exercises the headless core: piece-table
    editing, grouped multi-level undo/redo, line index, find/replace, EOL
    handling, syntax classification, workspace tree and recent files."""

    def test_selftest_passes(self):
        r = run("--selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertRegex(r.stdout, r"SELFTEST PASS (\d+)/\1")
        self.assertIn("arena_pages=", r.stdout)

    def test_release_binary_selftest(self):
        dist = PROJECT / "dist" / "smoo-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")
        r = subprocess.run([str(dist), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertIn("SELFTEST PASS", r.stdout)

    def test_binary_is_real_cplus_build(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 20_000)


class SmooCli(unittest.TestCase):
    def test_version_and_help(self):
        self.assertIn("smoo", run("--version").stdout)
        h = run("--help").stdout
        for flag in ("--selftest", "--tree", "--bench", "--classify", "--lang"):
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
class SmooGui(unittest.TestCase):
    def test_launch_window_with_sample(self):
        sample_copy = Path(tempfile.gettempdir()) / f"smoo_test_{os.getpid()}.txt"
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
            self.assertIsNone(proc.poll(), "smoo exited early")
            self.assertGreater(sample_copy.stat().st_size, 500)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            sample_copy.unlink(missing_ok=True)


if __name__ == "__main__":
    unittest.main()
