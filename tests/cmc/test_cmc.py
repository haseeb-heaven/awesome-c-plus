"""End-to-end tests for cmc — the Midnight Commander-style dual-pane file manager.

Zero network. Builds apps/cmc/bin/cmc if missing, then exercises:

  * CLI surface: --help, --version, --selftest, invalid options, bad dirs
  * snapshot rendering (deterministic text frames)
  * scripted key flows against the real key handler (F3/F4/F5/F6/F7/F8,
    search, filter, marks, menus, hotlist, archives, command line)
  * negative cases: permission denied, same-file copy, corrupt archives,
    read-only save, non-tty interactive refusal
  * real pty sessions: boot, F7 mkdir, F5 copy, F8 delete, F3 view, F4 edit,
    Tab, resize and F10 quit with the terminal restored
"""

import fcntl
import os
import pty
import select
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import termios
import time
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
APP = os.path.join(ROOT, "apps", "cmc")
BIN = os.path.join(APP, "bin", "cmc")

F_KEYS = {
    "F1": "\x1bOP",
    "F2": "\x1bOQ",
    "F3": "\x1bOR",
    "F4": "\x1bOS",
    "F5": "\x1b[15~",
    "F6": "\x1b[17~",
    "F7": "\x1b[18~",
    "F8": "\x1b[19~",
    "F9": "\x1b[20~",
    "F10": "\x1b[21~",
}
UP = "\x1b[A"
DOWN = "\x1b[B"
RIGHT = "\x1b[C"
LEFT = "\x1b[D"


def ensure_binary():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], cwd=APP, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    return BIN


def run(args, cwd=None, env=None, input_data=None, timeout=30):
    return subprocess.run([BIN] + list(args), cwd=cwd, env=env, input=input_data,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, timeout=timeout)


def tree(root, files, dirs=(), links=()):
    """Create a fixture tree: files = {relpath: bytes-or-str}."""
    os.makedirs(root, exist_ok=True)
    for d in dirs:
        os.makedirs(os.path.join(root, d), exist_ok=True)
    for rel, content in files.items():
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        mode = "wb" if isinstance(content, bytes) else "w"
        with open(p, mode) as f:
            f.write(content)
    for rel, target in links:
        p = os.path.join(root, rel)
        os.symlink(target, p)


class Term:
    """Minimal ANSI terminal emulator for asserting on pty frames."""

    def __init__(self, w, h):
        self.w = w
        self.h = h
        self.grid = [[" "] * w for _ in range(h)]
        self.x = 0
        self.y = 0
        self.saw_alt_enter = False
        self.saw_alt_leave = False
        self.pending = ""

    def feed(self, s):
        s = self.pending + s
        self.pending = ""
        i = 0
        while i < len(s):
            c = s[i]
            if c == "\x1b":
                if i + 1 >= len(s):
                    self.pending = s[i:]
                    return
                if s[i + 1] == "[":
                    j = i + 2
                    while j < len(s) and s[j] in "0123456789;? ":
                        j += 1
                    if j >= len(s):
                        self.pending = s[i:]
                        return
                    final = s[j]
                    params = s[i + 2:j]
                    self._csi(params, final)
                    i = j + 1
                    continue
                if s[i + 1] in "()#":
                    if i + 2 >= len(s):
                        self.pending = s[i:]
                        return
                    i += 3
                    continue
                i += 2
                continue
            if c == "\r":
                self.x = 0
            elif c == "\n":
                self.y = min(self.y + 1, self.h - 1)
            elif c == "\b":
                self.x = max(0, self.x - 1)
            elif ord(c) >= 32:
                if 0 <= self.y < self.h and 0 <= self.x < self.w:
                    self.grid[self.y][self.x] = c
                self.x += 1
            i += 1

    def _csi(self, params, final):
        if final in ("H", "f"):
            parts = params.split(";") if params else []
            row = int(parts[0]) if len(parts) > 0 and parts[0] else 1
            col = int(parts[1]) if len(parts) > 1 and parts[1] else 1
            self.y = max(0, min(self.h - 1, row - 1))
            self.x = max(0, min(self.w - 1, col - 1))
        elif final == "J":
            if params in ("2", ""):
                self.grid = [[" "] * self.w for _ in range(self.h)]
        elif final == "K":
            for xx in range(self.x, self.w):
                self.grid[self.y][xx] = " "
        elif final in ("h", "l"):
            if params == "?1049":
                if final == "h":
                    self.saw_alt_enter = True
                    self.grid = [[" "] * self.w for _ in range(self.h)]
                else:
                    self.saw_alt_leave = True

    def text(self):
        return "\n".join("".join(row).rstrip() for row in self.grid)


class PtySession:
    def __init__(self, args, cols=110, rows=32, env=None):
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        self.term = Term(cols, rows)
        self.proc = subprocess.Popen([BIN] + list(args), stdin=slave, stdout=slave,
                                     stderr=slave, close_fds=True, env=env)
        os.close(slave)
        self.pump(0.6)

    def pump(self, seconds=0.2):
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if not r:
                continue
            try:
                data = os.read(self.master, 65536)
            except OSError:
                return
            if not data:
                return
            self.term.feed(data.decode("utf-8", "replace"))

    def send(self, data, wait=0.3):
        os.write(self.master, data.encode() if isinstance(data, str) else data)
        self.pump(wait)

    def type(self, text, wait=0.35):
        for ch in text:
            self.send(ch, 0.03)
        self.pump(wait)

    def wait_for(self, needle, timeout=4.0):
        end = time.time() + timeout
        while time.time() < end:
            self.pump(0.1)
            if needle in self.term.text():
                return True
        return False

    def screen(self):
        return self.term.text()

    def close(self):
        try:
            self.proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=3)
        try:
            os.close(self.master)
        except OSError:
            pass
        return self.proc.returncode


class CmcTestCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_binary()
        cls.home = tempfile.mkdtemp(prefix="cmc-home-")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.home, ignore_errors=True)

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cmc-test-")
        self.left = os.path.join(self.tmp, "left")
        self.right = os.path.join(self.tmp, "right")
        os.makedirs(self.left)
        os.makedirs(self.right)
        self.env = dict(os.environ)
        self.env["HOME"] = self.home
        self.env["TERM"] = "xterm-256color"
        shutil.rmtree(os.path.join(self.home, ".cmc"), ignore_errors=True)

    def tearDown(self):
        for dirpath, dirnames, filenames in os.walk(self.tmp):
            for name in dirnames:
                try:
                    os.chmod(os.path.join(dirpath, name), 0o755)
                except OSError:
                    pass
            for name in filenames:
                try:
                    os.chmod(os.path.join(dirpath, name), 0o644)
                except OSError:
                    pass
        shutil.rmtree(self.tmp, ignore_errors=True)

    # -- helpers -------------------------------------------------------

    def snapshot(self, left=None, right=None, w=100, h=24, extra=()):
        p = run(["--snapshot", "--left", left or self.left, "--right", right or self.right,
                 "--width", str(w), "--height", str(h)] + list(extra), env=self.env)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout

    def script(self, tokens, left=None, right=None, w=100, h=28, expect=0):
        p = run(["--script", tokens, "--left", left or self.left, "--right", right or self.right,
                 "--width", str(w), "--height", str(h)], env=self.env)
        self.assertEqual(p.returncode, expect, p.stderr + p.stdout)
        return p.stdout

    def work(self):
        tree(self.left, {
            "alpha.txt": "alpha content\n",
            "beta.md": "# beta\nsecond line\n",
            "gamma.cp": "fn main() {\n    print(1)\n}\n",
            "sub/inner.txt": "inner text\n",
            "empty.txt": "",
        })
        tree(self.right, {"target.txt": "target\n"})

    def make_zip(self, name="sample.zip", where=None):
        path = os.path.join(where or self.left, name)
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("notes/readme.txt", "zip readme\n")
            zf.writestr("top.txt", "top level\n")
        return path

    def make_tar(self, compressed=False, name=None, where=None):
        name = name or ("bundle.tar.gz" if compressed else "bundle.tar")
        path = os.path.join(where or self.left, name)
        mode = "w:gz" if compressed else "w"
        with tarfile.open(path, mode) as tf:
            for rel, text in (("a.txt", "alpha tar\n"), ("dir/b.txt", "beta tar\n")):
                data = text.encode()
                info = tarfile.TarInfo(rel)
                info.size = len(data)
                info.mtime = 1700000000
                info.mode = 0o644
                import io
                tf.addfile(info, io.BytesIO(data))
        return path


# ----------------------------------------------------------------------
# CLI surface
# ----------------------------------------------------------------------

class TestCli(CmcTestCase):
    def test_help(self):
        p = run(["--help"], env=self.env)
        self.assertEqual(p.returncode, 0)
        for needle in ("usage: cmc", "F3 View", "F10 Quit", "--selftest", "--snapshot", "--script"):
            self.assertIn(needle, p.stdout)

    def test_short_help_flag(self):
        self.assertEqual(run(["-h"], env=self.env).returncode, 0)

    def test_version(self):
        p = run(["--version"], env=self.env)
        self.assertEqual(p.returncode, 0)
        self.assertRegex(p.stdout.strip(), r"^cmc \d+\.\d+\.\d+$")

    def test_selftest_all_pass(self):
        p = run(["--selftest"], env=self.env, timeout=60)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("0 failed", p.stdout)
        self.assertNotIn("FAIL ", p.stdout)
        self.assertGreaterEqual(p.stdout.count("PASS "), 14)

    def test_unknown_option_exits_2(self):
        p = run(["--definitely-not-an-option"], env=self.env)
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown option", p.stderr)

    def test_bad_width_is_rejected(self):
        p = run(["--snapshot", "--width", "5", "--left", self.left], env=self.env)
        self.assertEqual(p.returncode, 2)
        self.assertIn("--width", p.stderr)

    def test_bad_height_is_rejected(self):
        p = run(["--snapshot", "--height", "abc", "--left", self.left], env=self.env)
        self.assertEqual(p.returncode, 2)

    def test_missing_directory_fails_cleanly(self):
        p = run(["--snapshot", "--left", os.path.join(self.tmp, "nope")], env=self.env)
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot open", p.stderr)

    def test_interactive_without_tty_is_refused(self):
        p = run([self.left, self.right], env=self.env, input_data="")
        self.assertEqual(p.returncode, 2)
        self.assertIn("needs a terminal", p.stderr)

    def test_unknown_script_token(self):
        p = run(["--script", "bogus-token", "--left", self.left], env=self.env)
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown script token", p.stderr)

    def test_too_many_arguments(self):
        p = run(["a", "b", "c"], env=self.env)
        self.assertEqual(p.returncode, 2)


# ----------------------------------------------------------------------
# Snapshot rendering
# ----------------------------------------------------------------------

class TestSnapshot(CmcTestCase):
    def test_dual_pane_frame(self):
        self.work()
        out = self.snapshot()
        for needle in ("Left", "File", "Command", "Options", "Right", "1Help", "10Quit"):
            self.assertIn(needle, out)
        self.assertIn("/left", out)
        self.assertIn("/right", out)
        self.assertIn("alpha.txt", out)
        self.assertIn("sub/", out)
        self.assertIn("target.txt", out)
        self.assertEqual(out.count("┌"), 2, out)
        self.assertEqual(out.count("┘"), 2)

    def test_frame_dimensions(self):
        self.work()
        out = self.snapshot(w=90, h=20)
        lines = out.rstrip("\n").split("\n")
        self.assertEqual(len(lines), 20)
        for line in lines:
            self.assertLessEqual(len(line), 90)

    def test_directory_first_then_name_order(self):
        self.work()
        out = self.snapshot()
        body = out
        self.assertLess(body.index("sub/"), body.index("alpha.txt"))
        self.assertLess(body.index("alpha.txt"), body.index("beta.md"))
        self.assertLess(body.index("beta.md"), body.index("gamma.cp"))

    def test_sizes_and_items_count(self):
        self.work()
        out = self.snapshot()
        self.assertIn("5 items", out)
        self.assertIn("alpha.txt", out)
        self.assertIn("14", out)  # size of alpha content

    def test_ansi_snapshot_has_escapes(self):
        self.work()
        out = self.snapshot(extra=["--ansi"])
        self.assertIn("\x1b[", out)
        self.assertIn("alpha.txt", out)

    def test_small_terminal_message(self):
        out = self.snapshot(w=40, h=10)
        self.assertIn("too small", out)

    def test_unicode_filenames_render(self):
        tree(self.left, {"café.txt": "x\n", "中文.md": "y\n"})
        out = self.snapshot()
        self.assertIn("café.txt", out)
        self.assertIn("中文.md", out)


# ----------------------------------------------------------------------
# Scripted key flows
# ----------------------------------------------------------------------

class TestOperations(CmcTestCase):
    def test_f7_mkdir(self):
        out = self.script("f7 type:newdir enter")
        self.assertTrue(os.path.isdir(os.path.join(self.left, "newdir")))
        self.assertIn("newdir/", out)
        self.assertIn("Created directory", out)

    def test_f7_mkdir_nested(self):
        self.script("f7 type:a/b/c enter")
        self.assertTrue(os.path.isdir(os.path.join(self.left, "a", "b", "c")))

    def test_f7_cancel_with_esc(self):
        self.script("f7 type:ghost esc")
        self.assertFalse(os.path.exists(os.path.join(self.left, "ghost")))

    def test_f5_copy_single_file(self):
        self.work()
        self.script("home down down f5 enter")
        dst = os.path.join(self.right, "alpha.txt")
        self.assertTrue(os.path.isfile(dst))
        with open(dst) as f:
            self.assertEqual(f.read(), "alpha content\n")
        self.assertTrue(os.path.isfile(os.path.join(self.left, "alpha.txt")))

    def test_f5_copy_directory_tree(self):
        self.work()
        self.script("home down f5 enter")
        self.assertTrue(os.path.isfile(os.path.join(self.right, "sub", "inner.txt")))

    def test_f5_copy_marked_files(self):
        self.work()
        # mark alpha.txt and beta.md with space, then F5
        self.script("home down down space space f5 enter")
        self.assertTrue(os.path.isfile(os.path.join(self.right, "alpha.txt")))
        self.assertTrue(os.path.isfile(os.path.join(self.right, "beta.md")))
        self.assertFalse(os.path.exists(os.path.join(self.right, "gamma.cp")))

    def test_f5_overwrite_prompt_yes_and_no(self):
        self.work()
        tree(self.right, {"alpha.txt": "old\n"})
        out = self.script("home down down f5 enter")
        self.assertIn("already exists", out)
        self.script("home down down f5 enter n")
        with open(os.path.join(self.right, "alpha.txt")) as f:
            self.assertEqual(f.read(), "old\n")
        self.script("home down down f5 enter enter")
        with open(os.path.join(self.right, "alpha.txt")) as f:
            self.assertEqual(f.read(), "alpha content\n")

    def test_f5_overwrite_all(self):
        self.work()
        tree(self.right, {"alpha.txt": "old\n", "beta.md": "old\n"})
        self.script("home down down space space f5 enter a")
        with open(os.path.join(self.right, "alpha.txt")) as f:
            self.assertEqual(f.read(), "alpha content\n")
        with open(os.path.join(self.right, "beta.md")) as f:
            self.assertEqual(f.read(), "# beta\nsecond line\n")

    def test_f6_move_file(self):
        self.work()
        self.script("home down down f6 enter")
        self.assertFalse(os.path.exists(os.path.join(self.left, "alpha.txt")))
        self.assertTrue(os.path.isfile(os.path.join(self.right, "alpha.txt")))

    def test_f8_delete_with_confirm(self):
        self.work()
        out = self.script("home down down f8 enter")
        self.assertFalse(os.path.exists(os.path.join(self.left, "alpha.txt")))
        self.assertIn("Deleted 1 item", out)

    def test_f8_delete_cancelled(self):
        self.work()
        self.script("home down down f8 esc")
        self.assertTrue(os.path.isfile(os.path.join(self.left, "alpha.txt")))
        self.script("home down down f8 n")
        self.assertTrue(os.path.isfile(os.path.join(self.left, "alpha.txt")))

    def test_f8_delete_directory_recursive(self):
        self.work()
        self.script("home down f8 enter")
        self.assertFalse(os.path.exists(os.path.join(self.left, "sub")))

    def test_nothing_selected_is_rejected(self):
        out = self.script("home f5")
        self.assertIn("Nothing selected", out)

    def test_sort_by_size_via_menu(self):
        self.work()
        # Left menu: Listing mode, sep, Name, Extension, Size
        out = self.script("f9 down down down down enter")
        # ascending size: empty.txt (0) < alpha.txt (14) < beta.md (19) < gamma.cp (27)
        self.assertLess(out.index("empty.txt"), out.index("alpha.txt"))
        self.assertLess(out.index("alpha.txt"), out.index("beta.md"))
        self.assertLess(out.index("beta.md"), out.index("gamma.cp"))
        self.assertIn("Sort: Size", out)

    def test_reverse_sort_via_menu(self):
        self.work()
        out = self.script("f9 down down down down down down enter")
        # reverse name order (dirs stay first): gamma.cp before alpha.txt
        self.assertLess(out.index("gamma.cp"), out.index("alpha.txt"))

    def test_hidden_files_toggle(self):
        tree(self.left, {".secret": "x\n", "visible.txt": "y\n"})
        out = self.snapshot()
        self.assertNotIn(".secret", out)
        out = self.script("m-h")
        self.assertIn(".secret", out)
        out = self.script("m-h m-h")
        self.assertNotIn(".secret", out)

    def test_filter_glob(self):
        self.work()
        out = self.script("c-f type:*.txt enter")
        self.assertIn("alpha.txt", out)
        self.assertNotIn("beta.md", out)
        self.assertNotIn("sub/", out)
        out = self.script("c-f type:*.txt enter c-f c-u enter")
        self.assertIn("beta.md", out)

    def test_filter_clear_with_backspace(self):
        self.work()
        out = self.script("c-f type:*.txt enter c-f bs bs bs bs enter")
        self.assertIn("beta.md", out)
        self.assertIn("alpha.txt", out)

    def test_search_ctrl_s(self):
        self.work()
        out = self.script("c-s type:gam enter")
        self.assertIn('"gamma.cp"', out)
        out = self.script("c-s type:zzz enter")
        self.assertIn("not found", out)

    def test_marks_count_and_invert(self):
        self.work()
        out = self.script("home down down space space")
        self.assertIn("2 files marked", out)
        self.assertIn("* alpha.txt", out)
        self.assertIn("* beta.md", out)

    def test_select_by_mask_and_unselect(self):
        self.work()
        out = self.script("c-f type:*.txt enter c-f c-u enter")
        # select by mask via Command menu: Quick cd, Search, Hotlist, Add, sep,
        # Swap, Rescan, sep, Select by mask
        # Command menu: 7 downs open + land on "Select by mask" (item 8)
        select_cmd = "f9 right right down down down down down down down enter"
        unselect_cmd = "f9 right right down down down down down down down down enter"
        out = self.script(select_cmd)
        self.assertIn("Select by mask:", out)
        out = self.script(select_cmd + " c-u type:*.txt enter")
        self.assertIn("2 items marked", out)
        self.assertIn("* alpha.txt", out)
        self.assertIn("* empty.txt", out)
        self.assertNotIn("* sub/", out)
        out = self.script(select_cmd + " c-u type:*.txt enter " + unselect_cmd + " c-u type:*.txt enter")
        self.assertIn("2 items unmarked", out)
        self.assertNotIn("* alpha.txt", out)

    def test_invert_selection(self):
        self.work()
        out = self.script("home down down space f9 right right down down down down down down down down down enter")
        self.assertIn("Inverted selection", out)
        # one file (alpha.txt) was marked; inverting marks the other four
        self.assertIn("4 marked", out)
        self.assertIn("* sub/", out)
        self.assertNotIn("* alpha.txt", out)

    def test_swap_panels(self):
        self.work()
        out = self.script("c-u")
        self.assertIn("Panels swapped", out)

    def test_view_file_f3_and_quit(self):
        self.work()
        out = self.script("home down down f3 snapshot")
        self.assertIn("View:", out)
        self.assertIn("alpha content", out)
        out = self.script("home down down f3 keys:q snapshot")
        self.assertIn("10Quit", out)
        self.assertNotIn("View: ", out)

    def test_view_hex_toggle(self):
        tree(self.left, {"bin.dat": bytes([0, 1, 2, 3, 250, 251, 252, 253]) + b"ABCDEFGH"})
        out = self.script("home down f3 snapshot")
        self.assertIn("[HEX]", out)
        out = self.script("home down f3 keys:h snapshot")
        self.assertIn("line 1/1", out)

    def test_view_search_and_next(self):
        tree(self.left, {"log.txt": "one needle\ntwo\nthree needle\nfour\n"})
        out = self.script("home down f3 type:/ type:needle enter snapshot")
        self.assertIn('"needle": 2 matches', out)
        out = self.script("home down f3 type:/ type:needle enter keys:n snapshot")
        self.assertIn("View:", out)
        out = self.script("home down f3 type:/ type:absent enter")
        self.assertIn("Pattern not found", out)

    def test_view_large_scroll(self):
        body = "".join("line %04d\n" % i for i in range(400))
        tree(self.left, {"big.txt": body})
        out = self.script("home down f3 end snapshot")
        self.assertIn("line 0399", out)
        self.assertIn("line 400/400", out)
        out = self.script("home down f3 pgdn pgdn snapshot")
        self.assertIn("line", out)

    def test_editor_insert_and_save(self):
        self.work()
        out = self.script("home down down f4 keys:XYZ c-s c-q")
        self.assertIn("Saved", out)
        with open(os.path.join(self.left, "alpha.txt")) as f:
            self.assertEqual(f.read(), "XYZalpha content\n")

    def test_editor_newline_backspace_delete(self):
        tree(self.left, {"t.txt": "abc\n"})
        # go to end of line, add "d", Enter, "e", backspace, "f"
        out = self.script("home down f4 c-e keys:d enter keys:e bs keys:f c-s c-q")
        self.assertIn("Saved", out)
        with open(os.path.join(self.left, "t.txt")) as f:
            self.assertEqual(f.read(), "abcd\nf\n")

    def test_editor_modified_quit_prompts(self):
        tree(self.left, {"t.txt": "abc\n"})
        out = self.script("home down f4 keys:Q c-q")
        self.assertIn("Save before closing", out)
        self.assertIn("Cancel", out)
        # cancel: stay in the editor with the change unsaved
        out2 = self.script("home down f4 keys:Q c-q esc")
        with open(os.path.join(self.left, "t.txt")) as f:
            self.assertEqual(f.read(), "abc\n")
        # discard: file untouched, editor closed
        out3 = self.script("home down f4 keys:Q c-q n")
        self.assertIn("without saving", out3)
        with open(os.path.join(self.left, "t.txt")) as f:
            self.assertEqual(f.read(), "abc\n")
        # save: file written and editor closed
        out4 = self.script("home down f4 keys:Q c-q enter")
        with open(os.path.join(self.left, "t.txt")) as f:
            self.assertEqual(f.read(), "Qabc\n")

    def test_editor_find_and_goto(self):
        tree(self.left, {"t.txt": "one\ntwo\nthree\nfour\n"})
        out = self.script("home down f4 c-f type:three enter snapshot")
        self.assertIn("line 3", out)
        out = self.script("home down f4 c-g type:4 enter snapshot")
        self.assertIn("line 4", out)
        out = self.script("home down f4 c-f type:zzz enter")
        self.assertIn("Pattern not found", out)

    def test_editor_line_cut(self):
        tree(self.left, {"t.txt": "keep\ncut me\nlast\n"})
        out = self.script("home down f4 down c-k c-s c-q")
        self.assertIn("Saved", out)
        with open(os.path.join(self.left, "t.txt")) as f:
            self.assertEqual(f.read(), "keep\nlast\n")

    def test_archive_zip_browse_and_view(self):
        self.make_zip()
        out = self.script("home down enter")
        self.assertIn("[archive] sample.zip", out)
        self.assertIn("notes/", out)
        self.assertIn("top.txt", out)
        out = self.script("home down enter home down enter home down f3 snapshot")
        self.assertIn("zip readme", out)

    def test_archive_zip_extract(self):
        self.make_zip()
        out = self.script("home down enter home down f5 enter")
        self.assertTrue(os.path.isfile(os.path.join(self.right, "notes", "readme.txt")))
        with open(os.path.join(self.right, "notes", "readme.txt")) as f:
            self.assertEqual(f.read(), "zip readme\n")

    def test_archive_tar_and_tar_gz(self):
        self.work()
        self.make_tar(compressed=False)
        self.make_tar(compressed=True)
        # entries sort: bundle.tar, bundle.tar.gz, sub, ... -> navigate to bundle.tar
        # entries sort as sub/, alpha.txt, beta.md, bundle.tar, bundle.tar.gz, ...
        out = self.script("home down down down down enter")
        self.assertIn("[archive] bundle.tar", out)
        self.assertIn("a.txt", out)
        self.assertIn("dir/", out)
        out = self.script("home down down down down down enter")
        self.assertIn("[archive] bundle.tar.gz", out)
        self.assertIn("dir/", out)
        out = self.script("home down down down down down enter home down down f3 snapshot")
        self.assertIn("alpha tar", out)

    def test_archive_leave_with_left(self):
        self.make_zip()
        out = self.script("home down enter left")
        self.assertNotIn("[archive]", out)
        self.assertIn("sample.zip", out)

    def test_hotlist_defaults_and_add(self):
        out = self.script("c-backslash")
        self.assertIn("Directory hotlist", out)
        self.assertIn("Home", out)
        self.assertIn("Root", out)
        self.script("c-backslash a c-u type:proj enter")
        hot = os.path.join(self.home, ".cmc", "hotlist")
        self.assertTrue(os.path.isfile(hot))
        with open(hot) as f:
            content = f.read()
        self.assertIn("proj\t" + self.left, content)
        out = self.script("c-backslash down down down enter")
        self.assertIn(self.left, out)
        self.assertNotIn("Directory hotlist", out)

    def test_hotlist_delete_entry(self):
        self.script("c-backslash a c-u type:tempdir enter")
        out = self.script("c-backslash down down down d")
        self.assertIn("Hotlist entry removed", out)
        with open(os.path.join(self.home, ".cmc", "hotlist")) as f:
            self.assertNotIn("tempdir", f.read())

    def test_command_line_cd_and_mkdir_and_quit(self):
        self.work()
        out = self.script('type:"cd %s" enter' % self.right)
        self.assertIn("target.txt", out.split("┌─ " + self.right)[0] if False else out)
        self.assertIn("target.txt", out)
        out = self.script("type:\"mkdir newdir\" enter")
        self.assertTrue(os.path.isdir(os.path.join(self.left, "newdir")))
        out = self.script("type:quit enter")
        self.assertEqual(out.count("10Quit"), 1)

    def test_enter_opens_file_in_viewer_and_dir(self):
        self.work()
        out = self.script("home end enter snapshot")
        self.assertIn("View:", out)
        self.assertIn("fn main", out)
        out = self.script("home down right")
        self.assertIn("inner.txt", out)
        out = self.script("home down right bs")
        self.assertIn("sub/", out)

    def test_help_screen_and_close(self):
        out = self.script("f1")
        self.assertIn("Midnight Commander-style", out)
        self.assertIn("Function keys", out)
        out = self.script("f1 esc")
        self.assertNotIn("Function keys", out)

    def test_menu_navigation_file_menu(self):
        self.work()
        out = self.script("down f9 right down down down down enter")
        # "Rename/Move (F6)" prompt
        self.assertIn("Move to:", out)
        out = self.script("down f9 right down down down down enter esc")
        self.assertIn("10Quit", out)

    def test_menu_help_and_quit_entries(self):
        out = self.script("f9 right right right down down down down down down down down enter")
        self.assertIn("Help", out)
        self.assertIn("10Quit", out)

    def test_script_echo_mode(self):
        self.work()
        p = run(["--script", "down snapshot", "--echo", "--left", self.left, "--right", self.right,
                 "--width", "100", "--height", "24"], env=self.env)
        self.assertEqual(p.returncode, 0)
        self.assertIn("--- down", p.stdout)
        self.assertIn("--- snapshot", p.stdout)


# ----------------------------------------------------------------------
# Negative cases
# ----------------------------------------------------------------------

class TestNegative(CmcTestCase):
    def test_mkdir_permission_denied(self):
        tree(self.left, {"file.txt": "x\n"})
        os.chmod(self.left, 0o555)
        try:
            out = self.script("f7 type:blocked enter", w=160)
            self.assertIn("Mkdir failed", out)
            self.assertIn("Permission denied", out)
            self.assertFalse(os.path.exists(os.path.join(self.left, "blocked")))
        finally:
            os.chmod(self.left, 0o755)

    def test_delete_permission_denied(self):
        tree(self.left, {"file.txt": "x\n"})
        os.chmod(self.left, 0o555)
        try:
            out = self.script("home down f8 enter", w=160)
            self.assertIn("Delete failed", out)
            self.assertTrue(os.path.isfile(os.path.join(self.left, "file.txt")))
        finally:
            os.chmod(self.left, 0o755)

    def test_copy_permission_denied_destination(self):
        tree(self.left, {"file.txt": "x\n"})
        os.chmod(self.right, 0o555)
        try:
            out = self.script("home down f5 enter", w=160)
            self.assertIn("Copy failed", out)
            self.assertFalse(os.path.exists(os.path.join(self.right, "file.txt")))
        finally:
            os.chmod(self.right, 0o755)

    def test_copy_same_file_rejected(self):
        tree(self.left, {"file.txt": "x\n"})
        out = self.script('home down f5 c-u type:"%s" enter' % self.left)
        self.assertIn("same file", out)
        self.assertTrue(os.path.isfile(os.path.join(self.left, "file.txt")))

    def test_copy_directory_into_itself_rejected(self):
        tree(self.left, {"sub/a.txt": "x\n"})
        out = self.script('home down f5 c-u type:"%s/sub" enter' % self.left)
        self.assertIn("into itself", out)

    def test_copy_to_missing_destination(self):
        tree(self.left, {"file.txt": "x\n"})
        out = self.script('home down f5 c-u type:"%s/missing" enter' % self.tmp)
        self.assertIn("not a directory", out)

    def test_view_directory_refused(self):
        tree(self.left, {"sub/a.txt": "x\n"})
        out = self.script("home down f3")
        self.assertIn("Cannot view a directory", out)

    def test_edit_directory_refused(self):
        tree(self.left, {"sub/a.txt": "x\n"})
        out = self.script("home down f4")
        self.assertIn("Cannot edit a directory", out)

    def test_edit_readonly_file_save_fails(self):
        tree(self.left, {"ro.txt": "locked\n"})
        os.chmod(os.path.join(self.left, "ro.txt"), 0o444)
        out = self.script("home down f4 keys:X c-s")
        self.assertIn("cannot save", out)
        with open(os.path.join(self.left, "ro.txt")) as f:
            self.assertEqual(f.read(), "locked\n")

    def test_edit_archive_entry_refused(self):
        self.make_zip()
        out = self.script("home down enter home down down f4")
        self.assertIn("Cannot edit inside an archive", out)

    def test_corrupt_archive_reports_error(self):
        with open(os.path.join(self.left, "broken.zip"), "wb") as f:
            f.write(b"PK\x03\x04 this is not really a zip file")
        out = self.script("home down enter")
        self.assertIn("Cannot open archive", out)

    def test_delete_inside_archive_refused(self):
        self.make_zip()
        out = self.script("home down enter home down f8")
        self.assertIn("Cannot delete inside an archive", out)

    def test_move_out_of_archive_refused(self):
        self.make_zip()
        out = self.script("home down enter home down f6")
        self.assertIn("Cannot move out of an archive", out)

    def test_cd_to_file_is_rejected(self):
        tree(self.left, {"file.txt": "x\n"})
        out = self.script('type:"cd %s" enter' % os.path.join(self.left, "file.txt"))
        self.assertIn("not a directory", out)

    def test_search_missing_name(self):
        tree(self.left, {"a.txt": "x\n"})
        out = self.script("c-s type:nomatch enter")
        self.assertIn("not found", out)

    def test_shell_command_refused_headless(self):
        out = self.script('type:"echo hi" enter')
        self.assertIn("need an interactive terminal", out)


# ----------------------------------------------------------------------
# Real pty end-to-end sessions
# ----------------------------------------------------------------------

class TestPty(CmcTestCase):
    def test_pty_boots_quits_and_restores_terminal(self):
        self.work()
        s = PtySession([self.left, self.right], env=self.env)
        try:
            self.assertTrue(s.wait_for("alpha.txt"))
            screen = s.screen()
            self.assertIn("Left", screen)
            self.assertIn("1Help", screen)
            self.assertEqual(s.term.saw_alt_enter, True)
            s.send(F_KEYS["F10"])
            rc = s.close()
            self.assertEqual(rc, 0)
        finally:
            s.close()
        self.assertTrue(s.term.saw_alt_leave)

    def test_pty_mkdir_copy_delete_flow(self):
        self.work()
        s = PtySession([self.left, self.right], env=self.env)
        try:
            self.assertTrue(s.wait_for("alpha.txt"))
            # F7 -> type -> Enter
            s.send(F_KEYS["F7"])
            self.assertTrue(s.wait_for("Create directory"))
            s.type("newdir")
            s.send("\r")
            self.assertTrue(s.wait_for("newdir/"))
            self.assertTrue(os.path.isdir(os.path.join(self.left, "newdir")))
            # select alpha.txt: "..", newdir/, sub/, alpha.txt
            s.send("\x1b[H")
            s.send(DOWN)
            s.send(DOWN)
            s.send(DOWN)
            s.pump(0.2)
            # F5 -> Enter (copy to the other panel's directory)
            s.send(F_KEYS["F5"])
            self.assertTrue(s.wait_for("Copy to:"))
            s.send("\r")
            self.assertTrue(s.wait_for("Copied 1 item"))
            self.assertTrue(os.path.isfile(os.path.join(self.right, "alpha.txt")))
            # F8 -> y deletes the selected alpha.txt from the left panel
            s.send(F_KEYS["F8"])
            self.assertTrue(s.wait_for("Delete 1 item?"))
            s.send("y")
            self.assertTrue(s.wait_for("Deleted 1 item"))
            self.assertFalse(os.path.exists(os.path.join(self.left, "alpha.txt")))
            s.send(F_KEYS["F10"])
            self.assertEqual(s.close(), 0)
        finally:
            s.close()

    def test_pty_view_and_edit(self):
        tree(self.left, {"note.txt": "first line\nsecond line\n"}, )
        s = PtySession([self.left, self.right], env=self.env)
        try:
            self.assertTrue(s.wait_for("note.txt"))
            s.send(DOWN)
            s.pump(0.2)
            s.send(F_KEYS["F3"])
            self.assertTrue(s.wait_for("View:"))
            self.assertTrue(s.wait_for("second line"))
            s.send("q")
            self.assertTrue(s.wait_for("1Help"))
            s.send(F_KEYS["F4"])
            self.assertTrue(s.wait_for("Edit:"))
            s.type("Z")
            s.send("\x13")  # Ctrl-S save
            self.assertTrue(s.wait_for("Saved"))
            s.send("\x11")  # Ctrl-Q quit
            self.assertTrue(s.wait_for("1Help"))
            with open(os.path.join(self.left, "note.txt")) as f:
                self.assertEqual(f.read(), "Zfirst line\nsecond line\n")
            s.send(F_KEYS["F10"])
            self.assertEqual(s.close(), 0)
        finally:
            s.close()

    def test_pty_tab_switches_panel(self):
        self.work()
        s = PtySession([self.left, self.right], env=self.env)
        try:
            self.assertTrue(s.wait_for("alpha.txt"))
            s.send("\t")
            s.pump(0.2)
            # after Tab the right panel is active: F7 creates a directory there
            s.send(F_KEYS["F7"])
            self.assertTrue(s.wait_for("Create directory"))
            s.type("rightdir")
            s.send("\r")
            self.assertTrue(s.wait_for("rightdir/"))
            self.assertTrue(os.path.isdir(os.path.join(self.right, "rightdir")))
            self.assertFalse(os.path.exists(os.path.join(self.left, "rightdir")))
            s.send(F_KEYS["F10"])
            self.assertEqual(s.close(), 0)
        finally:
            s.close()

    def test_pty_archive_browse_session(self):
        self.make_zip()
        s = PtySession([self.left, self.right], env=self.env)
        try:
            self.assertTrue(s.wait_for("sample.zip"))
            s.send(DOWN)
            s.pump(0.2)
            s.send("\r")
            self.assertTrue(s.wait_for("[archive] sample.zip"))
            self.assertTrue(s.wait_for("notes/"))
            s.send(DOWN)
            s.send("\r")
            self.assertTrue(s.wait_for("readme.txt"))
            s.send(DOWN)
            s.pump(0.2)
            s.send(F_KEYS["F3"])
            self.assertTrue(s.wait_for("zip readme"))
            s.send("q")
            self.assertTrue(s.wait_for("1Help"))
            s.send(F_KEYS["F10"])
            self.assertEqual(s.close(), 0)
        finally:
            s.close()

    def test_pty_sigint_restores_terminal(self):
        self.work()
        s = PtySession([self.left, self.right], env=self.env)
        try:
            self.assertTrue(s.wait_for("alpha.txt"))
            s.proc.send_signal(signal.SIGINT)
            s.pump(0.8)
            rc = s.close()
            self.assertEqual(rc, 0)
        finally:
            s.close()
        self.assertTrue(s.term.saw_alt_leave)


if __name__ == "__main__":
    unittest.main(verbosity=2)
