"""Unit tests: runs the built-in --selftest (crypto vectors, parser, MVCC, B-tree, WAL)."""
import unittest

from harness import run_cli


class UnitTests(unittest.TestCase):
    def test_selftest_passes(self):
        r = run_cli(["--selftest"], timeout=120)
        lines = r.stdout.splitlines()
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-2000:])
        self.assertIn("TAP version 13", lines[0])
        self.assertFalse(any(l.startswith("not ok") for l in lines), "\n".join(l for l in lines if l.startswith("not ok") or l.startswith("#")))
        ok_lines = [l for l in lines if l.startswith("ok ")]
        self.assertGreaterEqual(len(ok_lines), 40)
        self.assertIn("failed 0", r.stdout)
        for expected in ("md5 RFC 1321 vector", "sha256 FIPS 180-4 vector", "hmac-sha256 RFC 4231 case 1",
                         "ROLLBACK undoes insert", "concurrent update raises serialization failure 40001",
                         "planner picks Index Scan for key equality", "B-tree invariants and index/heap consistency verify",
                         "WAL replay restores 1000 rows", "snapshot + WAL replay after checkpoint"):
            self.assertIn(expected, r.stdout)

    def test_selftest_cleans_up_its_temp_directory(self):
        import glob
        before = set(glob.glob("/tmp/cpg_selftest_*"))
        r = run_cli(["--selftest"], timeout=120)
        self.assertEqual(r.returncode, 0)
        after = set(glob.glob("/tmp/cpg_selftest_*"))
        self.assertEqual(after - before, set())


if __name__ == "__main__":
    unittest.main()
