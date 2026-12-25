import os
import re
import shutil
import subprocess
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "theos-reader"
BIN = PROJECT / "bin" / "theos-reader"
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


class TheosHeadlessTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 10_000)
        dist = ROOT / "dist" / "theos-reader" / "theos-reader-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")

    def test_selftest(self):
        r = subprocess.run([str(BIN), str(SAMPLE), "--selftest"], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 7/7", r.stdout)

    def test_stats(self):
        r = subprocess.run([str(BIN), str(SAMPLE), "--stats"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        stats = dict(line.split("=", 1) for line in r.stdout.strip().splitlines())
        self.assertEqual(int(stats["bytes"]), SAMPLE.stat().st_size)
        self.assertEqual(int(stats["lines"]), SAMPLE.read_text().count("\n"))
        self.assertGreaterEqual(int(stats["chapters"]), 25)

    def test_chapters(self):
        r = subprocess.run([str(BIN), str(SAMPLE), "--chapters"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        lines = [l for l in r.stdout.strip().splitlines() if l]
        self.assertEqual(len(lines), 25)
        self.assertIn("Chapter 1:", lines[1])
        self.assertIn("Chapter 24:", lines[-1])
        # chapter line numbers strictly increase
        nums = [int(l.split("\t")[0]) for l in lines]
        self.assertEqual(nums, sorted(nums))
        self.assertEqual(len(set(nums)), len(nums))

    def test_search(self):
        r = subprocess.run([str(BIN), str(SAMPLE), "--search", "fuzzy"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        out_lines = r.stdout.strip().splitlines()
        self.assertTrue(out_lines[-1].startswith("matches="))
        n = int(out_lines[-1].split("=")[1])
        self.assertEqual(n, 10)
        self.assertEqual(len(out_lines) - 1, 10)
        for l in out_lines[:-1]:
            num, text = l.split("\t", 1)
            self.assertIn("fuzzy", text.lower())
            self.assertGreater(int(num), 0)
        # case-insensitive
        r2 = subprocess.run([str(BIN), str(SAMPLE), "--search", "FUZZY"], capture_output=True, text=True)
        self.assertIn("matches=10", r2.stdout)

    def test_bench_scroll(self):
        r = subprocess.run([str(BIN), str(SAMPLE), "--bench-scroll", "5000"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        m = re.search(r"frames=5000 rows_per_frame=(\d+) avg_us=([\d.]+) p50_us=([\d.]+) p95_us=([\d.]+) max_us=([\d.]+)", r.stdout)
        self.assertIsNotNone(m, r.stdout)
        self.assertGreater(int(m.group(1)), 10)
        self.assertLess(float(m.group(2)), 100.0, "frame layout unexpectedly slow")
        self.assertGreater(float(m.group(4)), 0.0)
        self.assertGreaterEqual(float(m.group(5)), float(m.group(4)))

    def test_missing_file(self):
        r = subprocess.run([str(BIN), "/nonexistent/nope.txt", "--stats"], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)

    def test_version(self):
        r = subprocess.run([str(BIN), "--version"], capture_output=True, text=True)
        self.assertIn("theos-reader", r.stdout)


@unittest.skipUnless(sys.platform == "darwin", "AppKit GUI test runs on macOS only")
class TheosGuiTest(unittest.TestCase):
    def test_window_opens_and_scrolls(self):
        proc = subprocess.Popen([str(BIN), str(SAMPLE)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            wid = None
            for _ in range(60):
                time.sleep(0.2)
                wid = winid_for("theos-reader")
                if wid:
                    break
            self.assertIsNotNone(wid, "theos-reader window never appeared")
            time.sleep(0.5)
            # send Page Down twice and ensure the app stays alive
            script = (
                'tell application "System Events" to tell (first process whose unix id is '
                f'{proc.pid}) to set frontmost to true'
            )
            subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
            time.sleep(0.3)
            subprocess.run(["osascript", "-e", "tell application \"System Events\" to key code 121"],
                           capture_output=True, text=True)
            time.sleep(0.5)
            self.assertIsNone(proc.poll(), "theos-reader exited while scrolling")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            time.sleep(0.3)


if __name__ == "__main__":
    unittest.main()
