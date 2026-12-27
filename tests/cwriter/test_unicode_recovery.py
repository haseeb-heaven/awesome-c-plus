"""Unicode, large-document and error-recovery tests for cwriter."""
import json
import os
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cwriter" / "bin" / "cwriter"


def run(*args, timeout=60):
    return subprocess.run([str(BIN), *map(str, args)], capture_output=True, text=True,
                          timeout=timeout)


class CwriterUnicodeRecoveryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_unicode_roundtrip_markdown_cwd_html(self):
        src = self.dir / "u.md"
        src.write_text("# Café λ ✓\n\nHello **wörld** — 🚀\n\n- ünïcode\n", encoding="utf-8")
        cwd = self.dir / "u.cwd"
        md = self.dir / "back.md"
        html = self.dir / "u.html"
        self.assertEqual(run("--convert", src, "--to", "cwd", "-o", cwd).returncode, 0)
        doc = json.loads(cwd.read_text(encoding="utf-8"))
        texts = json.dumps(doc, ensure_ascii=False)
        self.assertIn("Café λ ✓", texts)
        self.assertIn("🚀", texts)
        self.assertEqual(run("--convert", cwd, "--to", "md", "-o", md).returncode, 0)
        back = md.read_text(encoding="utf-8")
        for token in ["Café λ ✓", "wörld", "🚀", "ünïcode"]:
            self.assertIn(token, back)
        self.assertEqual(run("--convert", src, "--to", "html", "-o", html).returncode, 0)
        page = html.read_text(encoding="utf-8")
        for token in ["Café λ ✓", "wörld", "🚀", "ünïcode"]:
            self.assertIn(token, page)

    def test_find_and_replace_with_unicode(self):
        src = self.dir / "u.md"
        src.write_text("λ and λ and ✓\n", encoding="utf-8")
        found = run("--find", src, "λ")
        self.assertEqual(found.returncode, 0, found.stderr)
        self.assertIn("matches=2", found.stdout)
        out = self.dir / "r.md"
        rep = run("--replace", src, "λ", "Ω✓", "-o", out)
        self.assertEqual(rep.returncode, 0, rep.stderr)
        self.assertIn("replaced=2", rep.stdout)
        doc = json.loads(out.read_text(encoding="utf-8"))
        texts = [sp["text"] for blk in doc["blocks"] for sp in blk.get("spans", [])]
        self.assertEqual("".join(texts), "Ω✓ and Ω✓ and ✓")

    def test_large_document_stats_and_html_export(self):
        src = self.dir / "big.md"
        n = 50000
        with open(src, "w", encoding="utf-8") as f:
            f.write("# Big\n\n")
            for i in range(n):
                f.write("line %d with ünïcode ✓ and *emphasis*\n" % i)
        start = time.time()
        stats = run("--stats", src)
        self.assertEqual(stats.returncode, 0, stats.stderr)
        info = json.loads(stats.stdout)
        self.assertGreaterEqual(info["paragraphs"], 1)
        self.assertGreaterEqual(info["words"], n)
        html = self.dir / "big.html"
        exp = run("--convert", src, "--to", "html", "-o", html)
        elapsed = time.time() - start
        self.assertEqual(exp.returncode, 0, exp.stderr)
        self.assertLess(elapsed, 15.0)
        page = html.read_text(encoding="utf-8")
        self.assertIn("line 49999 with ünïcode ✓", page)

    def test_corrupt_input_leaves_existing_output_untouched(self):
        bad = self.dir / "bad.cwd"
        bad.write_text("this is not a document", encoding="utf-8")
        out = self.dir / "keep.md"
        out.write_text("PREEXISTING CONTENT", encoding="utf-8")
        p = run("--convert", bad, "--to", "md", "-o", out)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("parse error", p.stderr)
        self.assertEqual(out.read_text(encoding="utf-8"), "PREEXISTING CONTENT")

    def test_missing_input_and_unwritable_output_fail_cleanly(self):
        p = run("--convert", self.dir / "nope.md", "--to", "html", "-o", self.dir / "x.html")
        self.assertNotEqual(p.returncode, 0)
        self.assertFalse((self.dir / "x.html").exists())
        src = self.dir / "ok.md"
        src.write_text("# ok\n\nbody\n", encoding="utf-8")
        ro = self.dir / "ro"
        ro.mkdir()
        ro.chmod(0o555)
        try:
            p2 = run("--convert", src, "--to", "html", "-o", ro / "x.html")
            self.assertNotEqual(p2.returncode, 0)
            self.assertIn("cannot write", p2.stderr)
            self.assertFalse((ro / "x.html").exists())
        finally:
            ro.chmod(0o755)

    def test_empty_markdown_converts_and_roundtrips(self):
        src = self.dir / "empty.md"
        src.write_text("", encoding="utf-8")
        cwd = self.dir / "empty.cwd"
        html = self.dir / "empty.html"
        self.assertEqual(run("--convert", src, "--to", "cwd", "-o", cwd).returncode, 0)
        doc = json.loads(cwd.read_text(encoding="utf-8"))
        self.assertTrue(all(len(blk.get("spans", [])) == 0 for blk in doc["blocks"]))
        self.assertEqual(run("--convert", src, "--to", "html", "-o", html).returncode, 0)
        self.assertIn("<!doctype html>", html.read_text(encoding="utf-8").lower())


if __name__ == "__main__":
    unittest.main(verbosity=2)
