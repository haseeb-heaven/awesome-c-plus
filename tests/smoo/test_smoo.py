import os
import shutil
import subprocess
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "smoo"
BIN = PROJECT / "bin" / "smoo"
SAMPLE = PROJECT / "samples" / "welcome.txt"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def setUpModule():
    if os.environ.get("SMOO_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


class SmooHeadlessTest(unittest.TestCase):
    def test_binary_exists(self):
        self.assertTrue(BIN.exists(), "smoo binary missing")
        self.assertGreater(BIN.stat().st_size, 10_000)

    def test_selftest_passes(self):
        res = subprocess.run([str(BIN), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("SELFTEST PASS 11/11", res.stdout)
        self.assertIn("arena_pages=", res.stdout)

    def test_version_and_help(self):
        ver = subprocess.run([str(BIN), "--version"], capture_output=True, text=True)
        self.assertEqual(ver.returncode, 0)
        self.assertIn("smoo", ver.stdout)
        help_ = subprocess.run([str(BIN), "--help"], capture_output=True, text=True)
        self.assertIn("--selftest", help_.stdout)

    def test_release_binary_present(self):
        dist = ROOT / "dist" / "smoo" / "smoo-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")
        res = subprocess.run([str(dist), "--selftest"], capture_output=True, text=True)
        self.assertIn("SELFTEST PASS 11/11", res.stdout)


@unittest.skipUnless(sys.platform == "darwin", "AppKit GUI test runs on macOS only")
class SmooGuiTest(unittest.TestCase):
    def test_launch_window_with_sample(self):
        sample_copy = Path("/tmp") / f"smoo_test_{os.getpid()}.txt"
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
