"""End-to-end tests for cvi — the Vim-inspired modal editor.

Every test drives the real binary. Scripted tests use the headless
``--keys`` / ``--dump-*`` modes; interactive tests attach the editor to a
pseudo-terminal (pty) and type into it like a person would.
"""

from __future__ import annotations

import fcntl
import os
import pty
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cvi"
BIN = PROJECT / "bin" / "cvi"
ESC = "\\e"
CR = "\\n"


def _toolchain_env() -> dict:
    env = os.environ.copy()
    sdk_bin = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"
    if sdk_bin.is_dir() and not env.get("CPLUS"):
        env["CPLUS"] = str(sdk_bin / "c+")
    parts = env.get("PATH", "").split(os.pathsep)
    if str(sdk_bin) not in parts:
        env["PATH"] = str(sdk_bin) + os.pathsep + env.get("PATH", "")
    return env


def ensure_built() -> None:
    if BIN.exists():
        return
    subprocess.run(
        [str(PROJECT / "build.sh"), "--release"],
        cwd=str(PROJECT),
        env=_toolchain_env(),
        check=True,
        timeout=600,
    )


def run_cvi(args, timeout=60, env=None, cwd=None):
    """Run the binary and return (returncode, stdout, stderr) with text output."""
    ensure_built()
    proc = subprocess.run(
        [str(BIN)] + [str(a) for a in args],
        capture_output=True,
        timeout=timeout,
        env=env if env is not None else _toolchain_env(),
        cwd=str(cwd) if cwd is not None else None,
    )
    return proc.returncode, proc.stdout.decode("utf-8", "replace"), proc.stderr.decode("utf-8", "replace")


def scripted(tmpdir: Path, text, keys, *, name="buffer.txt", args=(), dump="buffer"):
    """Create ``name`` with ``text``, run scripted keys, return (dumped, path).

    Runs with ``cwd=tmpdir`` and a relative file name so status/message text
    stays short and deterministic.
    """
    path = tmpdir / name
    if text is not None:
        path.write_text(text, encoding="utf-8")
    rc, out, err = run_cvi(
        ["--keys", keys, f"--dump-{dump}"] + list(args) + [name], cwd=tmpdir
    )
    return rc, out, err, path


class PtySession:
    """A child cvi running on its own pseudo-terminal."""

    def __init__(self, args, rows=24, cols=100):
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        env = _toolchain_env()
        env["TERM"] = "xterm-256color"
        self.proc = subprocess.Popen(
            [str(BIN)] + [str(a) for a in args],
            stdin=slave,
            stdout=slave,
            stderr=slave,
            close_fds=True,
            env=env,
        )
        os.close(slave)
        self.buf = b""

    def read_for(self, seconds: float) -> bytes:
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(self.master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                self.buf += chunk
        return self.buf

    def read_until(self, needle: bytes, timeout: float = 6.0) -> bool:
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.buf:
                return True
            r, _, _ = select.select([self.master], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(self.master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                self.buf += chunk
        return needle in self.buf

    def send(self, data: bytes) -> None:
        os.write(self.master, data)

    def resize(self, rows: int, cols: int) -> None:
        fcntl.ioctl(self.master, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))

    def wait(self, timeout: float = 8.0) -> int:
        return self.proc.wait(timeout=timeout)

    def wait_drain(self, timeout: float = 8.0) -> int:
        """Keep reading the pty until the child exits (prevents output blocking)."""
        end = time.time() + timeout
        while time.time() < end:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(self.master, 65536)
                except OSError:
                    chunk = b""
                if chunk:
                    self.buf += chunk
            if self.proc.poll() is not None:
                for _ in range(10):
                    r2, _, _ = select.select([self.master], [], [], 0.02)
                    if not r2:
                        break
                    try:
                        chunk = os.read(self.master, 65536)
                    except OSError:
                        break
                    if not chunk:
                        break
                    self.buf += chunk
                return self.proc.returncode
        raise TimeoutError("cvi did not exit within %.1fs" % timeout)

    def close(self) -> None:
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait(timeout=5)
        try:
            os.close(self.master)
        except OSError:
            pass


# --------------------------------------------------------------------------
# 1. CLI surface
# --------------------------------------------------------------------------


class TestCli(unittest.TestCase):
    def test_version(self):
        rc, out, err = run_cvi(["--version"])
        self.assertEqual(rc, 0)
        self.assertRegex(out.strip(), r"^cvi \d+\.\d+\.\d+$")

    def test_help_lists_modes_and_commands(self):
        rc, out, _ = run_cvi(["--help"])
        self.assertEqual(rc, 0)
        for needle in ("USAGE", "MODES", "MOTIONS", "OPERATORS", "TEXT OBJECTS", "EX COMMANDS", "--keys"):
            self.assertIn(needle, out)

    def test_selftest(self):
        rc, out, err = run_cvi(["--selftest"], timeout=120)
        self.assertEqual(rc, 0, out + err)
        self.assertIn("checks passed", out)
        self.assertNotIn("FAIL", out)
        self.assertIn("OK", out)

    def test_unknown_option_is_an_error(self):
        rc, out, err = run_cvi(["--definitely-not-an-option"])
        self.assertEqual(rc, 2)
        self.assertIn("unknown option", err)

    def test_invalid_size_is_an_error(self):
        rc, out, err = run_cvi(["--size", "12", "--keys", "", "--dump-buffer"])
        self.assertEqual(rc, 2)
        self.assertIn("invalid --size", err)

    def test_missing_keys_file_is_an_error(self):
        rc, out, err = run_cvi(["--keys-file", "/nonexistent/cvi-keys.txt"])
        self.assertEqual(rc, 2)
        self.assertIn("cannot read keys file", err)

    def test_non_tty_without_scripted_flag_fails_cleanly(self):
        ensure_built()
        proc = subprocess.run(
            [str(BIN)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=30,
        )
        self.assertEqual(proc.returncode, 2)
        self.assertIn(b"not a terminal", proc.stderr)


# --------------------------------------------------------------------------
# 2. Motions / operators / text objects (golden key transcripts)
# --------------------------------------------------------------------------


class TestMotions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def cursor(self, text, keys):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), text, keys, dump="status")
            self.assertEqual(rc, 0, err)
            # cursor=LINE:COL
            for tok in out.split():
                if tok.startswith("cursor="):
                    line, col = tok.split("=")[1].split(":")
                    return int(line), int(col)
        raise AssertionError("no cursor in status")

    def test_hjkl_and_counts(self):
        text = "abcdef\n123456\nxyz\n"
        self.assertEqual(self.cursor(text, "l"), (1, 2))
        self.assertEqual(self.cursor(text, "3l"), (1, 4))
        self.assertEqual(self.cursor(text, "j2l"), (2, 3))
        self.assertEqual(self.cursor(text, "2j"), (3, 1))
        self.assertEqual(self.cursor(text, "Gk"), (2, 1))
        self.assertEqual(self.cursor(text, "jjh"), (3, 1))

    def test_word_motions(self):
        text = "one two three\nfour five\n"
        self.assertEqual(self.cursor(text, "w"), (1, 5))
        self.assertEqual(self.cursor(text, "2w"), (1, 9))
        self.assertEqual(self.cursor(text, "wwb"), (1, 5))
        self.assertEqual(self.cursor(text, "e"), (1, 3))
        self.assertEqual(self.cursor(text, "we"), (1, 7))
        self.assertEqual(self.cursor(text, "W"), (1, 5))
        self.assertEqual(self.cursor(text, "E"), (1, 3))

    def test_line_and_file_motions(self):
        text = "alpha\n  beta\ngamma\n"
        self.assertEqual(self.cursor(text, "$"), (1, 5))
        self.assertEqual(self.cursor(text, "j^"), (2, 3))
        self.assertEqual(self.cursor(text, "j0"), (2, 1))
        self.assertEqual(self.cursor(text, "G"), (3, 1))
        self.assertEqual(self.cursor(text, "2G"), (2, 3))
        self.assertEqual(self.cursor(text, "Ggg"), (1, 1))

    def test_find_till_and_repeat(self):
        text = "a b a b a\n"
        self.assertEqual(self.cursor(text, "fb"), (1, 3))
        self.assertEqual(self.cursor(text, "fb;"), (1, 7))
        self.assertEqual(self.cursor(text, "fbFb"), (1, 3))
        self.assertEqual(self.cursor(text, "tb"), (1, 2))
        self.assertEqual(self.cursor(text, "$Tb"), (1, 8))

    def test_percent_matching_bracket(self):
        text = "a(b[c]d)e\n"
        self.assertEqual(self.cursor(text, "%"), (1, 8))
        self.assertEqual(self.cursor(text, "%%"), (1, 2))

    def test_paragraph_motion(self):
        text = "one\ntwo\n\nthree\nfour\n"
        self.assertEqual(self.cursor(text, "}"), (3, 1))
        self.assertEqual(self.cursor(text, "G{"), (3, 1))


class TestOperators(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def buf(self, text, keys):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), text, keys)
            self.assertEqual(rc, 0, err)
            return out

    def test_dw_and_counts(self):
        self.assertEqual(self.buf("one two three\n", "dw"), "two three\n")
        self.assertEqual(self.buf("one two three\n", "2dw"), "three\n")
        self.assertEqual(self.buf("one two three\n", "d2w"), "three\n")

    def test_dd_cc_yy(self):
        self.assertEqual(self.buf("a\nb\nc\n", "jdd"), "a\nc\n")
        self.assertEqual(self.buf("a\nb\nc\n", "2dd"), "c\n")
        self.assertEqual(self.buf("hello\nworld\n", "ccbye\\e"), "bye\nworld\n")
        self.assertEqual(self.buf("x\ny\n", "yyP"), "x\nx\ny\n")

    def test_dollar_and_line_end_operators(self):
        self.assertEqual(self.buf("hello world\n", "wd$"), "hello \n")
        self.assertEqual(self.buf("hello world\n", "llD"), "he\n")
        self.assertEqual(self.buf("hello world\n", "Cbye\\e"), "bye\n")

    def test_x_X_r_tilde(self):
        self.assertEqual(self.buf("hello\n", "x"), "ello\n")
        self.assertEqual(self.buf("hello\n", "3x"), "lo\n")
        self.assertEqual(self.buf("hello\n", "4lX"), "helo\n")
        self.assertEqual(self.buf("hello\n", "rX"), "Xello\n")
        self.assertEqual(self.buf("hello\n", "3rx"), "xxxlo\n")
        self.assertEqual(self.buf("hello\n", "~"), "Hello\n")

    def test_paste_charwise_and_linewise(self):
        self.assertEqual(self.buf("ab\n", "ylp"), "aab\n")
        self.assertEqual(self.buf("ab\n", "ylP"), "aab\n")
        self.assertEqual(self.buf("one\ntwo\n", "yyp"), "one\none\ntwo\n")

    def test_join_and_indent(self):
        self.assertEqual(self.buf("hello\nworld\n", "J"), "hello world\n")
        self.assertEqual(self.buf("a\nb\nc\n", "3J"), "a b c\n")
        self.assertEqual(self.buf("a\nb\n", ">>"), "    a\nb\n")
        self.assertEqual(self.buf("a\nb\n", ":2>>\\n"), "a\n    b\n")
        self.assertEqual(self.buf("    a\nb\n", "<<"), "a\nb\n")

    def test_text_objects(self):
        self.assertEqual(self.buf("hello world\n", "wciwbye\\e"), "hello bye\n")
        self.assertEqual(self.buf("hello world\n", "wdaw"), "hello\n")
        self.assertEqual(self.buf("foo bar baz\n", "wdiw"), "foo  baz\n")
        self.assertEqual(self.buf('say "hello there" now\n', 'ci"bye\\e'), 'say "bye" now\n')
        self.assertEqual(self.buf("x = (1 + (2 * 3))\n", "f2di("), "x = (1 + ())\n")
        self.assertEqual(self.buf("x = (1 + (2 * 3))\n", "f2da("), "x = (1 + )\n")
        self.assertEqual(self.buf("arr[0] = 1\n", "f0di["), "arr[] = 1\n")
        self.assertEqual(self.buf("one\ntwo\n\nthree\nfour\n", "Gdip"), "one\ntwo\n\n")
        self.assertEqual(self.buf("a { b }\n", "fbdi{"), "a {}\n")

    def test_visual_mode(self):
        self.assertEqual(self.buf("hello world\n", "viwd"), " world\n")
        self.assertEqual(self.buf("hello world\nx\n", "Vd"), "x\n")
        self.assertEqual(self.buf("hello world\n", "veU"), "HELLO world\n")
        self.assertEqual(self.buf("abcdef\n", "lvlly"), "abcdef\n")
        self.assertEqual(self.buf("abcdef\n", "lv3llyP"), "abcdefbcdef\n")

    def test_visual_indent_and_join(self):
        self.assertEqual(self.buf("a\nb\nc\n", "Vj>"), "    a\n    b\nc\n")
        self.assertEqual(self.buf("a\nb\nc\n", "VjJ"), "a b\nc\n")


class TestRegistersMarksUndo(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def buf(self, text, keys):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), text, keys)
            self.assertEqual(rc, 0, err)
            return out

    def status(self, text, keys):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), text, keys, dump="status")
            self.assertEqual(rc, 0, err)
            return out

    def test_named_registers(self):
        text = "one\ntwo\nthree\n"
        self.assertEqual(self.buf(text, '"ayyj"ap'), "one\ntwo\none\nthree\n")
        self.assertEqual(self.buf(text, '"ayyj"byyj"ap"bp'), "one\ntwo\nthree\none\ntwo\n")

    def test_blackhole_register_keeps_unnamed(self):
        text = "abc\ndef\n"
        out = self.buf(text, 'x"_ddp')
        self.assertEqual(out, "daef\n")

    def test_uppercase_register_appends(self):
        text = "one\ntwo\nthree\n"
        out = self.buf(text, '"ayyj"AyyG"ap')
        self.assertTrue(out.startswith("one\ntwo\nthree\n"), out)
        self.assertIn("one\ntwo\n", out)

    def test_marks_line_and_exact(self):
        out = self.status("one\ntwo\nthree\n", "jma gg'a")
        self.assertIn("cursor=2:1", out)
        out = self.status("one\ntwo\nthree\n", "llma gg`a")
        self.assertIn("cursor=1:3", out)

    def test_last_jump_mark(self):
        out = self.status("abc\ndef\nghi\n", "ll G''")
        self.assertIn("cursor=1:1", out)

    def test_undo_redo(self):
        self.assertEqual(self.buf("abc\ndef\n", "ddu"), "abc\ndef\n")
        self.assertEqual(self.buf("abc\ndef\n", "ddu\\x12"), "def\n")
        self.assertEqual(self.buf("hello\n", "ihello world\\eu"), "hello\n")

    def test_undo_groups_insert_session(self):
        self.assertEqual(self.buf("a\n", "iaaa\\ea bb\\eu"), "aaaa\n")

    def test_dot_repeat(self):
        self.assertEqual(self.buf("a\nb\nc\n", "xj."), "\n\nc\n")
        self.assertEqual(self.buf("one\ntwo\n", "A!\\ej."), "one!\ntwo!\n")
        self.assertEqual(self.buf("foo bar baz\n", "dw."), "baz\n")

    def test_macros(self):
        self.assertEqual(self.buf("a\nb\nc\n", "qaA;\\ejq@a"), "a;\nb;\nc\n")
        self.assertEqual(self.buf("1\n2\n3\n", "qqA!\\ejq@q@@@@"), "1!\n2!\n3!\n")


class TestSearchSubstitute(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def run_buf(self, text, keys):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), text, keys)
            self.assertEqual(rc, 0, err)
            return out

    def status(self, text, keys):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), text, keys, dump="status")
            self.assertEqual(rc, 0, err)
            return out

    def test_search_forward_backward_wrap(self):
        text = "alpha\nbeta\ngamma alpha\ndelta\n"
        s = self.status(text, "/alpha\\n")
        self.assertIn("cursor=3:7", s)
        s = self.status(text, "/alpha\\nn")
        self.assertIn("cursor=1:1", s)
        s = self.status(text, "/alpha\\nN")
        self.assertIn("cursor=1:1", s)
        s = self.status(text, "/alpha\\n?beta\\n")
        self.assertIn("cursor=2:1", s)

    def test_search_regex_features(self):
        text = "abc 123\nfoo bar\nxyz 456\n"
        self.assertIn("cursor=2:1", self.status(text, "/^foo\\n"))
        self.assertIn("cursor=1:5", self.status(text, "/[0-9][0-9][0-9]\\n"))
        self.assertIn("cursor=3:1", self.status(text, "/^xyz\\n"))
        self.assertIn("cursor=1:5", self.status(text, "/\\\\d\\\\d\\\\d\\n"))

    def test_search_not_found_message(self):
        s = self.status("abc\n", "/zzz\\n")
        self.assertIn("E486", s)

    def test_word_under_cursor_star(self):
        text = "foo bar foo\nbaz\n"
        s = self.status(text, "*")
        self.assertIn("cursor=1:9", s)

    def test_substitute_global_and_first(self):
        self.assertEqual(self.run_buf("a b a\n", ":%s/a/X/g\\n"), "X b X\n")
        self.assertEqual(self.run_buf("a b a\n", ":%s/a/X/\\n"), "X b a\n")
        self.assertEqual(self.run_buf("a\nb\na\n", ":%s/^/x/g\\n"), "xa\nxb\nxa\n")
        self.assertEqual(self.run_buf("one\ntwo\nthree\n", ":2s/two/2/\\n"), "one\n2\nthree\n")
        self.assertEqual(self.run_buf("one\ntwo\nthree\n", ":1,2s/e/E/g\\n"), "onE\ntwo\nthree\n")

    def test_substitute_ampersand_and_icase(self):
        self.assertEqual(self.run_buf("foo bar\n", ":s/foo/[&]/\\n"), "[foo] bar\n")
        self.assertEqual(self.run_buf("Hello\n", ":%s/hello/bye/i\\n"), "bye\n")

    def test_substitute_alternate_delimiter(self):
        self.assertEqual(self.run_buf("a/b/c\n", ":%s#/#-#g\\n"), "a-b-c\n")

    def test_substitute_errors_leave_buffer_unchanged(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, path = scripted(Path(td), "abc\n", ":%s/zzz/yyy/g\\n", dump="status")
            self.assertEqual(rc, 0)
            self.assertIn("E486", out)
            rc, out2, _, _ = scripted(Path(td), None, "", dump="buffer")
            self.assertEqual(out2, "abc\n")

    def test_substitute_repeat(self):
        self.assertEqual(self.run_buf("ab\nab\n", ":%s/a/X/g\\nj&\\n"), "Xb\nXb\n")

    def test_normal_command(self):
        self.assertEqual(self.run_buf("a\nb\nc\n", ":%normal Ax\\n"), "ax\nbx\ncx\n")
        self.assertEqual(self.run_buf("a\nb\n", ":1,2normal I> \\n"), "> a\n> b\n")


class TestExAndFiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_write_quit_saves_file(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "out.txt"
            rc, out, err = run_cvi(["--keys", "ihello world\\e:wq\\n", p])
            self.assertEqual(rc, 0, err)
            self.assertEqual(p.read_text(), "hello world\n")

    def test_write_on_new_file_with_name_needs_a_name(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err = run_cvi(["--keys", ":w\\n", "--dump-status"])
            self.assertEqual(rc, 0, err)
            self.assertIn("E32", out)

    def test_q_refuses_modified_buffer_and_bang_discards(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("keep me\n")
            rc, out, err = run_cvi(["--keys", "dd:q\\n", "--dump-status", p])
            self.assertIn("E37", out)
            self.assertEqual(p.read_text(), "keep me\n")
            rc, out, err = run_cvi(["--keys", "dd:q!\\n", "--dump-status", p])
            self.assertEqual(rc, 0)
            self.assertEqual(p.read_text(), "keep me\n")

    def test_write_to_other_path(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            alt = Path(td) / "alt.txt"
            p.write_text("one\n")
            rc, out, err = run_cvi(["--keys", f":w {alt}\\n", "--dump-status", p])
            self.assertEqual(rc, 0, err)
            self.assertEqual(alt.read_text(), "one\n")

    def test_write_to_dangling_path_reports_error(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("one\n")
            rc, out, err = run_cvi(["--keys", ":w /nonexistent-dir-xyz/out.txt\\n", "--dump-status", p])
            self.assertIn("E212", out)

    def test_edit_file_and_buffers(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            b = Path(td) / "b.txt"
            a.write_text("alpha\n")
            b.write_text("beta\n")
            rc, out, err = run_cvi(["--keys", f":e {b}\\n", "--dump-buffer", a])
            self.assertEqual(out, "beta\n")
            rc, out, err = run_cvi(["--keys", ":bnext\\n", "--dump-buffer", a, b])
            self.assertEqual(out, "beta\n")
            rc, out, err = run_cvi(["--keys", ":bnext\\n:bnext\\n", "--dump-buffer", a, b])
            self.assertEqual(out, "alpha\n")
            rc, out, err = run_cvi(["--keys", ":b 2\\n", "--dump-buffer", a, b])
            self.assertEqual(out, "beta\n")
            rc, out, err = run_cvi(["--keys", ":ls\\n", "--dump-status", a, b])
            self.assertIn("a.txt", out)
            self.assertIn("b.txt", out)

    def test_buffer_delete(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            b = Path(td) / "b.txt"
            a.write_text("alpha\n")
            b.write_text("beta\n")
            rc, out, err = run_cvi(["--keys", ":bd\\n", "--dump-status", a, b])
            self.assertEqual(rc, 0)
            self.assertIn("buf=1/1", out)

    def test_read_file_into_buffer(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            b = Path(td) / "b.txt"
            a.write_text("top\n")
            b.write_text("inserted\n")
            rc, out, err = run_cvi(["--keys", f":r {b}\\n", "--dump-buffer", a])
            self.assertEqual(out, "top\ninserted\n")

    def test_edit_reload_and_force(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("old\n")
            rc, out, err = run_cvi(["--keys", "dd:e!\\n", "--dump-buffer", p])
            self.assertEqual(out, "old\n")
            rc, out, err = run_cvi(["--keys", "dd:e\\n", "--dump-status", p])
            self.assertIn("E37", out)

    def test_quit_all(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("x\n")
            rc, out, err = run_cvi(["--keys", ":qa\\n", "--dump-status", p])
            self.assertEqual(rc, 0)
            self.assertIn("mode=normal", out)

    def test_keys_file_and_write_to(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("hello\n")
            keys = Path(td) / "keys.txt"
            keys.write_text("A world\\e")
            out_path = Path(td) / "written.txt"
            rc, out, err = run_cvi(["--keys-file", keys, "--write-to", out_path, p])
            self.assertEqual(rc, 0, err)
            self.assertEqual(out_path.read_text(), "hello world\n")
            self.assertEqual(p.read_text(), "hello\n")

    def test_missing_argument_file_starts_empty_new_buffer(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "brand-new.txt"
            rc, out, err = run_cvi(["--keys", "iabc\\e", "--dump-status", p])
            self.assertEqual(rc, 0)
            self.assertIn("modified=1", out)
            rc, out, err = run_cvi(["--keys", "iabc\\e:wq\\n", p])
            self.assertEqual(p.read_text(), "abc\n")

    def test_crlf_file_is_normalised_to_lf(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "crlf.txt"
            p.write_bytes(b"one\r\ntwo\r\n")
            rc, out, err = run_cvi(["--dump-buffer", p])
            self.assertEqual(out, "one\ntwo\n")

    def test_modified_flag_and_saved_flag(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("abc\n")
            rc, out, err = run_cvi(["--keys", "x", "--dump-status", p])
            self.assertIn("modified=1", out)
            rc, out, err = run_cvi(["--keys", "x:w\\n", "--dump-status", p])
            self.assertIn("modified=0", out)
            self.assertEqual(p.read_text(), "bc\n")


class TestBuffersAndSplits(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_split_and_only(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            a.write_text("alpha\nbeta\n")
            rc, out, err = run_cvi(["--keys", ":vsp\\n", "--dump-status", a])
            self.assertIn("windows=2", out)
            rc, out, err = run_cvi(["--keys", ":vsp\\n:only\\n", "--dump-status", a])
            self.assertIn("windows=1", out)
            rc, out, err = run_cvi(["--keys", ":sp\\n\\x17c", "--dump-status", a])
            self.assertIn("windows=1", out)

    def test_split_new_file_and_navigate(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            b = Path(td) / "b.txt"
            a.write_text("alpha\n")
            b.write_text("beta\n")
            rc, out, err = run_cvi(["--keys", f":vsp {b}\\n", "--dump-status", a])
            self.assertIn("windows=2", out)
            self.assertIn("file=" + str(b), out)
            rc, out, err = run_cvi(["--keys", f":vsp {b}\\n\\x17h", "--dump-status", a])
            self.assertIn("file=" + str(a), out)
            rc, out, err = run_cvi(["--keys", f":vsp {b}\\n\\x17w", "--dump-status", a])
            self.assertIn("file=" + str(a), out)

    def test_split_screen_renders_both_panes(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            b = Path(td) / "b.txt"
            a.write_text("alpha pane\n")
            b.write_text("beta pane\n")
            rc, out, err = run_cvi(
                ["--size", "80x10", "--keys", f":vsp {b}\\n", "--dump-screen-plain", a]
            )
            lines = out.splitlines()
            row0 = lines[0]
            self.assertIn("alpha pane", row0)
            self.assertIn("beta pane", row0)
            self.assertLess(row0.index("alpha pane"), row0.index("beta pane"))

    def test_horizontal_split_renders_both_panes(self):
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.txt"
            b = Path(td) / "b.txt"
            a.write_text("alpha pane\n")
            b.write_text("beta pane\n")
            rc, out, err = run_cvi(
                ["--size", "60x12", "--keys", f":sp {b}\\n", "--dump-screen-plain", a]
            )
            self.assertIn("alpha pane", out)
            self.assertIn("beta pane", out)
            ia = out.index("alpha pane")
            ib = out.index("beta pane")
            self.assertLess(ia, ib)


class TestRenderingAndSyntax(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_screen_shows_line_numbers_tilde_and_status(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(
                Path(td), "first line\nsecond line\n", "", name="a.txt",
                args=("--size", "60x8"), dump="screen-plain",
            )
            self.assertEqual(rc, 0, err)
            lines = out.splitlines()
            self.assertEqual(len(lines), 8)
            self.assertTrue(lines[0].startswith("1 first line"))
            self.assertTrue(lines[1].startswith("2 second line"))
            self.assertIn("~", lines[2])
            self.assertIn("NORMAL", lines[6])
            self.assertIn("a.txt", lines[6])
            self.assertIn("1:1", lines[6])
            self.assertIn("2L", lines[7])

    def test_set_nonumber_and_relativenumber(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("aa\nbb\ncc\ndd\n")
            rc, out, err = run_cvi(["--size", "40x8", "--keys", ":set nonumber\\n", "--dump-screen-plain", p])
            self.assertTrue(out.splitlines()[0].startswith("aa"))
            rc, out, err = run_cvi(
                ["--size", "40x8", "--keys", ":set relativenumber\\nG", "--dump-screen-plain", p]
            )
            lines = out.splitlines()
            # cursor on line 4: other lines show relative distances 3,2,1
            self.assertTrue(lines[0].startswith("3 aa"), lines[0])
            self.assertTrue(lines[3].startswith("4 dd"), lines[3])

    def test_mode_label_reflects_mode(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("abc\n")
            rc, out, err = run_cvi(["--size", "40x6", "--keys", "i", "--dump-screen-plain", p])
            self.assertIn("INSERT", out.splitlines()[4])
            rc, out, err = run_cvi(["--size", "40x6", "--keys", "v", "--dump-screen-plain", p])
            self.assertIn("VISUAL", out)
            rc, out, err = run_cvi(["--size", "40x6", "--keys", ":", "--dump-screen-plain", p])
            self.assertIn("COMMAND", out)

    def test_ansi_output_has_syntax_colors(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.c"
            p.write_text('int main(void) { return 42; } /* hi */\n')
            rc, out, err = run_cvi(["--size", "70x6", "--dump-screen", p])
            self.assertIn("\x1b[", out)
            self.assertIn("38;5;75", out)   # keyword color
            self.assertIn("38;5;80", out)   # type color
            self.assertIn("38;5;215", out)  # number color
            self.assertIn("38;5;244", out)  # comment color

    def test_syntax_for_python_markdown_json_shell(self):
        with tempfile.TemporaryDirectory() as td:
            py = Path(td) / "a.py"
            py.write_text('# comment\ndef hello():\n    return "str"\n')
            rc, out, err = run_cvi(["--size", "70x6", "--dump-screen", py])
            self.assertIn("38;5;244", out)
            self.assertIn("38;5;114", out)
            md = Path(td) / "a.md"
            md.write_text("# Title\n\n- item with `code`\n")
            rc, out, err = run_cvi(["--size", "70x6", "--dump-screen", md])
            self.assertIn("38;5;81", out)
            js = Path(td) / "a.json"
            js.write_text('{"key": "value", "n": 12, "ok": true}\n')
            rc, out, err = run_cvi(["--size", "70x6", "--dump-screen", js])
            self.assertIn("38;5;114", out)
            self.assertIn("38;5;179", out)
            sh = Path(td) / "a.sh"
            sh.write_text('#!/bin/sh\nx=$HOME\nif [ -f "$HOME/x" ]; then echo "hi"; fi\n')
            rc, out, err = run_cvi(["--size", "70x6", "--dump-screen", sh])
            self.assertIn("38;5;244", out)
            self.assertIn("38;5;75", out)
            self.assertIn("38;5;114", out)
            self.assertIn("38;5;179", out)

    def test_search_highlight_is_rendered(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("alpha beta\n")
            rc, out, err = run_cvi(["--size", "60x6", "--keys", "/beta\\n", "--dump-screen", p])
            self.assertIn("48;5;220", out)

    def test_visual_selection_is_highlighted(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("alpha beta\n")
            rc, out, err = run_cvi(["--size", "60x6", "--keys", "vl", "--dump-screen", p])
            self.assertIn("48;5;60", out)
            self.assertIn("-- VISUAL --", out)

    def test_message_line_reports_errors(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("abc\n")
            rc, out, err = run_cvi(["--size", "60x6", "--keys", ":notacommand\\n", "--dump-screen-plain", p])
            self.assertIn("E492", out.splitlines()[-1])

    def test_render_survives_tiny_terminal(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("abc\ndef\n")
            rc, out, err = run_cvi(["--size", "10x4", "--dump-screen-plain", p])
            self.assertEqual(rc, 0)
            self.assertEqual(len(out.splitlines()), 4)

    def test_horizontal_scroll_keeps_cursor_visible(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("START" + "a" * 60 + "TAILMARK" + "B" * 10 + "\n")
            rc, out, err = run_cvi(["--size", "30x5", "--keys", "$", "--dump-screen-plain", p])
            self.assertEqual(rc, 0)
            top = out.splitlines()[0]
            self.assertIn("TAILMARK", top)
            self.assertNotIn("START", top)


class TestNegative(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_unknown_ex_command(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", ":frobnicate\\n", "--dump-status", p])
            self.assertEqual(rc, 0)
            self.assertIn("E492", out)

    def test_invalid_regex_in_search(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", "/[abc\\n", "--dump-status", p])
            self.assertIn("E486", out)

    def test_invalid_regex_in_substitute_leaves_buffer(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", ":%s/[abc/x/\\n", "--dump-buffer", p])
            self.assertEqual(out, "a\n")

    def test_paste_with_empty_register(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", "p", "--dump-status", p])
            self.assertIn("E353", out)

    def test_undo_at_oldest_change(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", "u", "--dump-status", p])
            self.assertIn("oldest", out)

    def test_delete_modified_buffer_refused(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", "dd:bd\\n", "--dump-status", p])
            self.assertIn("E89", out)

    def test_mark_not_set(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", "'z", "--dump-status", p])
            self.assertIn("E20", out)

    def test_unknown_option_set_message(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("a\n")
            rc, out, err = run_cvi(["--keys", ":set bogusopt\\n", "--dump-status", p])
            self.assertIn("E518", out)

    def test_random_keys_do_not_crash(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("alpha\nbeta\ngamma\ndelta\n")
            keys = "\\e\\\\\\e\\x01\\x02\\x03\\x04\\x06wnqWQzZ:x!!@#%^&*()"
            rc, out, err = run_cvi(["--keys", keys, "--dump-buffer", p])
            self.assertEqual(rc, 0)
            self.assertEqual(out, "alpha\nbeta\ngamma\ndelta\n")

    def test_regex_compile_never_matches_garbage(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.txt"
            p.write_text("abc\n")
            rc, out, err = run_cvi(["--keys", "/[\\n", "--dump-status", p])
            self.assertEqual(rc, 0)
            self.assertTrue("E486" in out or "E35" in out)


class TestLargeFile(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_fifty_thousand_lines_open_edit_save(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "big.txt"
            p.write_text("".join(f"line {i} some words here\n" for i in range(50000)))
            t0 = time.time()
            rc, out, err = run_cvi(
                ["--keys", "Gdd:1\\nix \\e:wq\\n", p],
                timeout=120,
            )
            elapsed = time.time() - t0
            self.assertEqual(rc, 0, err)
            self.assertLess(elapsed, 20.0, f"took {elapsed:.1f}s")
            lines = p.read_text().splitlines()
            self.assertEqual(len(lines), 49999)
            self.assertEqual(lines[0], "x line 0 some words here")
            self.assertEqual(lines[-1], "line 49998 some words here")

    def test_long_single_line_edit(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "long.txt"
            p.write_text("a" * 20000 + "\n")
            rc, out, err = run_cvi(["--keys", "$x:wq\\n", p])
            self.assertEqual(rc, 0, err)
            self.assertEqual(p.read_text(), "a" * 19999 + "\n")


class TestUtf8(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_insert_and_save_multibyte(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), "abc\n", "iλ→ ok\\e")
            self.assertEqual(rc, 0, err)
            self.assertEqual(out, "λ→ okabc\n")

    def test_delete_multibyte_character(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), "αβγ\n", "llx")
            self.assertEqual(out, "αβ\n")

    def test_change_multibyte_word(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), "héllo wörld\n", "ciwX\\e")
            self.assertEqual(out, "X wörld\n")

    def test_cursor_column_counts_characters(self):
        with tempfile.TemporaryDirectory() as td:
            rc, out, err, _ = scripted(Path(td), "αβγ\n", "ll", dump="status")
            self.assertIn("cursor=1:3", out)


# --------------------------------------------------------------------------
# 3. Interactive pseudo-terminal sessions
# --------------------------------------------------------------------------


class TestInteractivePty(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_insert_save_quit(self):
        p = self.dir / "hello.txt"
        p.write_text("line one\nline two\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"), "initial screen did not render")
            s.read_for(0.3)
            s.send(b"jA!\x1b:wq\r")
            self.assertEqual(s.wait_drain(), 0)
            self.assertIn(b"\x1b[?1049l", s.buf, "alternate screen not restored")
        finally:
            s.close()
        self.assertEqual(p.read_text(), "line one\nline two!\n")

    def test_esc_returns_to_normal_and_cursor_shapes(self):
        p = self.dir / "shapes.txt"
        p.write_text("x\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            self.assertIn(b"\x1b[2 q", s.buf)
            s.send(b"i")
            self.assertTrue(s.read_until(b"INSERT"))
            s.read_for(0.25)
            self.assertIn(b"\x1b[6 q", s.buf)
            s.send(b"abc\x1b")
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            s.send(b":q!\r")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()
        self.assertEqual(p.read_text(), "x\n")

    def test_arrow_keys_move_cursor(self):
        p = self.dir / "arrows.txt"
        p.write_text("abc\ndef\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            # Down arrow then Right arrow then insert X at line 2 col 1
            s.send(b"\x1b[B\x1b[C")
            time.sleep(0.2)
            s.send(b"iX\x1b:wq\r")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()
        self.assertEqual(p.read_text(), "abc\ndXef\n")

    def test_zz_saves_and_quits(self):
        p = self.dir / "zz.txt"
        p.write_text("hello\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            s.send(b"Go world\x1bZZ")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()
        self.assertEqual(p.read_text(), "hello\n world\n")

    def test_quit_without_changes_leaves_file(self):
        p = self.dir / "unchanged.txt"
        p.write_text("stay\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            s.send(b"dd:q!\r")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()
        self.assertEqual(p.read_text(), "stay\n")

    def test_resize_redraws_screen(self):
        p = self.dir / "resize.txt"
        p.write_text("resize me\n")
        s = PtySession([p], rows=24, cols=100)
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            before = len(s.buf)
            s.resize(40, 140)
            s.send(b":\x1b")  # deliver an event so the resize flag is consumed
            s.read_for(0.5)
            self.assertGreater(len(s.buf), before)
            self.assertIsNone(s.proc.poll(), "cvi exited after resize")
            s.send(b":q!\r")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()

    def test_search_and_edit_roundtrip(self):
        p = self.dir / "search.txt"
        p.write_text("alpha\nbeta\ngamma\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            s.send(b"/gamma\r")
            time.sleep(0.2)
            s.send(b"cwdelta\x1b:wq\r")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()
        self.assertEqual(p.read_text(), "alpha\nbeta\ndelta\n")

    def test_visual_mode_pty(self):
        p = self.dir / "vis.txt"
        p.write_text("hello world\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            s.send(b"viwd:wq\r")
            self.assertEqual(s.wait_drain(), 0)
        finally:
            s.close()
        self.assertEqual(p.read_text(), " world\n")

    def test_editor_restores_terminal_on_signal(self):
        p = self.dir / "sig.txt"
        p.write_text("abc\n")
        s = PtySession([p])
        try:
            self.assertTrue(s.read_until(b"NORMAL"))
            s.read_for(0.3)
            s.proc.terminate()
            try:
                s.wait_drain(timeout=5)
            except TimeoutError:
                s.proc.kill()
                self.fail("cvi did not exit after SIGTERM")
        finally:
            s.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
