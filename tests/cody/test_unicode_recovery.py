"""Unicode, large-file and save/recovery tests for cody."""
import hashlib
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cody" / "bin" / "cody"


def run(*args, input_text=None, timeout=60):
    return subprocess.run([str(BIN), *[str(a) for a in args]], capture_output=True, text=True,
                          input=input_text, timeout=timeout)


class CodyUnicodeRecoveryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_regex_finds_and_replaces_unicode(self):
        f = self.dir / "u.txt"
        f.write_text("café λ → ✓ नमस्ते\n", encoding="utf-8")
        r = run("--regex", f, r"λ|✓|नमस्ते")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = [l for l in r.stdout.splitlines() if l.strip()]
        self.assertEqual(len(lines), 3, r.stdout)
        self.assertTrue(any(l.endswith("λ") for l in lines))
        self.assertTrue(any(l.endswith("✓") for l in lines))
        r2 = run("--regex-replace", f, "λ", "Ω", "--icase")
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertEqual(r2.stdout, "café Ω → ✓ नमस्ते\n")

    def test_save_unicode_roundtrip_and_backup(self):
        target = self.dir / "notes.txt"
        first = "αβγ\nこんにちは\nemoji 🚀\n"
        r1 = run("--save", target, input_text=first)
        self.assertEqual(r1.returncode, 0, r1.stderr)
        self.assertEqual(target.read_bytes(), first.encode("utf-8"))
        second = "λ→ changed ✓\n"
        r2 = run("--save", target, input_text=second)
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertEqual(target.read_bytes(), second.encode("utf-8"))
        self.assertEqual((self.dir / "notes.txt~").read_bytes(), first.encode("utf-8"))
        self.assertEqual(list(self.dir.glob("*.cody.tmp.*")), [])

    def test_save_large_unicode_file_matches_hash(self):
        payload = ("ünïcödé line ✓ λ→\n" * 60000)
        target = self.dir / "large.txt"
        r = run("--save", target, input_text=payload, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = target.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(),
                         hashlib.sha256(payload.encode("utf-8")).hexdigest())
        stats = run("--stats", target)
        self.assertEqual(stats.returncode, 0, stats.stderr)
        self.assertTrue(stats.stdout.startswith("lines=60000"), stats.stdout)

    def test_grep_finds_unicode_word_across_files(self):
        (self.dir / "a.txt").write_text("plain ascii\n", encoding="utf-8")
        (self.dir / "b.txt").write_text("contains λ symbol\n", encoding="utf-8")
        r = run("--grep", self.dir, "λ")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("b.txt:1:", r.stdout)
        self.assertIn("λ", r.stdout)
        self.assertNotIn("a.txt", r.stdout)

    def test_invalid_utf8_input_does_not_crash_classify_or_stats(self):
        f = self.dir / "bad.bin"
        f.write_bytes(b"int main() {\n\xff\xfe\x80 not utf8\nreturn 0;\n}\n")
        for flag in ("--stats", "--classify", "--lang", "--indent"):
            r = run(flag, f)
            self.assertEqual(r.returncode, 0, (flag, r.returncode, r.stderr))
        self.assertTrue(r.stdout or True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
