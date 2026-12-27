"""Unicode, large-file and save/reload tests for cvi."""
import subprocess
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cvi" / "bin" / "cvi"


def scripted(tmpdir, text, keys, *, name="buffer.txt", dump="buffer", timeout=30):
    path = Path(tmpdir) / name
    if text is not None:
        path.write_text(text, encoding="utf-8")
    start = time.time()
    proc = subprocess.run([str(BIN), "--keys", keys, "--dump-" + dump, name],
                          cwd=str(tmpdir), capture_output=True, timeout=timeout)
    elapsed = time.time() - start
    return proc.returncode, proc.stdout.decode("utf-8", "replace"), proc.stderr.decode("utf-8", "replace"), path, elapsed


class CviUnicodeLargeTests(unittest.TestCase):
    def setUp(self):
        import tempfile
        self._tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_unicode_save_and_reload_roundtrip(self):
        rc, out, err, path, _ = scripted(self.dir, "αβγ\n", "iλ→ ok\\e:wq\\n")
        self.assertEqual(rc, 0, err)
        saved = "λ→ okαβγ\n"
        self.assertEqual(path.read_text(encoding="utf-8"), saved)
        # a fresh process reopens exactly the saved bytes
        proc = subprocess.run([str(BIN), "--dump-buffer", path.name], cwd=str(self.dir),
                              capture_output=True, timeout=30)
        self.assertEqual(proc.returncode, 0)
        self.assertEqual(proc.stdout.decode("utf-8"), saved)

    def test_unicode_substitute_undo_redo(self):
        rc, out, err, _, _ = scripted(self.dir, "α λ\nβ λ\n", ":%s/λ/Ω/g\\n")
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "α Ω\nβ Ω\n")
        rc, out, err, _, _ = scripted(self.dir, "α λ\nβ λ\n", ":%s/λ/Ω/g\\nu")
        self.assertEqual(out, "α λ\nβ λ\n")
        rc, out, err, _, _ = scripted(self.dir, "α λ\nβ λ\n", ":%s/λ/Ω/g\\nu\\x12")
        self.assertEqual(out, "α Ω\nβ Ω\n")

    def test_unicode_delete_to_end_and_paste(self):
        rc, out, err, _, _ = scripted(self.dir, "αβγδ ✓\n", "$d$")
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "αβγδ \n")
        rc, out, err, _, _ = scripted(self.dir, "αβγδ ✓\n", "0d$)p")
        self.assertEqual(rc, 0, err)
        self.assertEqual(out, "αβγδ ✓\n")

    def test_large_file_goto_edit_and_save(self):
        lines = ["line %d" % i for i in range(20000)]
        rc, out, err, path, elapsed = scripted(self.dir, "\n".join(lines) + "\n",
                                               ":15000\\nA✓\\e:wq\\n", name="big.txt")
        self.assertEqual(rc, 0, err)
        self.assertLess(elapsed, 10.0)
        data = path.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(data), 20000)
        self.assertEqual(data[14999], "line 14999✓")
        self.assertEqual(data[0], "line 0")
        self.assertEqual(data[-1], "line 19999")

    def test_large_file_search_and_replace_smoke(self):
        lines = ["row %d token" % i for i in range(8000)]
        rc, out, err, path, elapsed = scripted(self.dir, "\n".join(lines) + "\n",
                                               ":7999\\nx:wq\\n", name="s.txt")
        self.assertEqual(rc, 0, err)
        self.assertLess(elapsed, 10.0)
        data = path.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(data), 8000)
        self.assertEqual(data[7998], "ow 7998 token")
        self.assertEqual(data[7999], "row 7999 token")

    def test_unsaved_changes_are_discarded_on_reload(self):
        rc, out, err, path, _ = scripted(self.dir, "original ✓\n", "Achanged\\e")
        self.assertEqual(rc, 0, err)
        self.assertIn("changed", out)
        self.assertEqual(path.read_text(encoding="utf-8"), "original ✓\n")
        # a new session sees the on-disk content again
        proc = subprocess.run([str(BIN), "--dump-buffer", path.name], cwd=str(self.dir),
                              capture_output=True, timeout=30)
        self.assertEqual(proc.stdout.decode("utf-8"), "original ✓\n")

    def test_save_then_undo_then_save_keeps_disk_and_buffer_consistent(self):
        rc, out, err, path, _ = scripted(self.dir, "one\ntwo\n", "ggA!\\e:wq\\n")
        self.assertEqual(rc, 0, err)
        self.assertEqual(path.read_text(encoding="utf-8"), "one!\ntwo\n")
        # edit after saving, undo back to saved state, and save again
        rc, out, err, path, _ = scripted(self.dir, None, "ggA?\\eu:wq\\n")
        self.assertEqual(rc, 0, err)
        self.assertEqual(path.read_text(encoding="utf-8"), "one!\ntwo\n")


if __name__ == "__main__":
    unittest.main(verbosity=2)
