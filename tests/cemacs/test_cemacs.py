#!/usr/bin/env python3
"""End-to-end tests for cemacs — an extensible terminal editor written in C+.

Run from the repository root:

    python3 -m unittest tests/cemacs/test_cemacs.py -v
    python3 -m pytest tests/cemacs -q

Every test drives the real binary in ``apps/cemacs/bin/cemacs`` (built by
``apps/cemacs/build.sh`` when missing).  Sessions use the non-interactive
``--script`` / ``--keys`` driver, and the interactive TUI is exercised through
a real pseudo-terminal.  Zero network access.
"""
import fcntl
import os
import pty
import select
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJ = ROOT / "apps" / "cemacs"
BIN = PROJ / "bin" / "cemacs"
GOLDEN = HERE / "golden"

FIXTURES = {
    "input.txt": "alpha beta gamma\ndelta epsilon\nzeta eta theta\n",
    "sample.cp": (
        "#include <stdio.h>\n"
        "\n"
        "int main(void) {\n"
        "    // entry point\n"
        "    int count = 3;\n"
        '    print("cemacs", count);\n'
        "    return 0;\n"
        "}\n"
    ),
    "hello.py": (
        "def greet(name):\n"
        '    """Say hello."""\n'
        '    return "hello " + name\n'
    ),
    "data.json": '{"name": "cemacs", "version": 1, "modes": ["text", "cplus"], "fast": true}\n',
    "doc.md": (
        "# cemacs notes\n"
        "\n"
        "A *small* editor with `inline code` and a [link](https://example.com).\n"
        "\n"
        "- one\n"
        "- two\n"
    ),
}


def ensure_built():
    if BIN.exists():
        return
    env = dict(os.environ)
    if "CPLUS" not in env and not shutil.which("c+") and (Path.home() / ".capy/work/cplus-sdk-0.4.0/bin/c+").exists():
        env["CPLUS"] = str(Path.home() / ".capy/work/cplus-sdk-0.4.0/bin/c+")
    subprocess.run(["bash", str(PROJ / "build.sh")], cwd=str(PROJ), env=env, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def run(args, cwd=None, env=None, input_text=None, timeout=60):
    kwargs = dict(
        cwd=str(cwd) if cwd else None,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=timeout,
    )
    if input_text is None:
        kwargs["stdin"] = subprocess.DEVNULL
    else:
        kwargs["input"] = input_text
    return subprocess.run([str(BIN)] + list(args), **kwargs)


def make_fixtures(base: Path):
    for name, content in FIXTURES.items():
        (base / name).write_text(content, encoding="utf-8")
    adir = base / "adir"
    adir.mkdir()
    (adir / "a.txt").write_text("aaa\n")
    (adir / "b.txt").write_text("bb\n")
    (adir / "sub").mkdir()
    (adir / "sub" / "c.txt").write_text("ccc\n")


def run_script(script_text, cwd, extra=()):
    script_path = Path(cwd) / "session.script"
    script_path.write_text(script_text, encoding="utf-8")
    return run(["--no-init", "--script", str(script_path)] + list(extra), cwd=cwd)


class CemacsTestCase(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="cemacs-test-"))
        make_fixtures(self.tmp)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def script(self, text, extra=()):
        res = run_script(text, self.tmp, extra)
        return res


class TestCLI(unittest.TestCase):
    def test_version(self):
        res = run(["--version"])
        self.assertEqual(res.returncode, 0)
        self.assertRegex(res.stdout, r"^cemacs 1\.0\.0")

    def test_help(self):
        res = run(["--help"])
        self.assertEqual(res.returncode, 0)
        for needle in ("USAGE", "--script", "--keys", "--selftest", "SCRIPT FILES", "C-x C-f", "C-h"):
            self.assertIn(needle, res.stdout)

    def test_unknown_option(self):
        res = run(["--not-an-option"])
        self.assertEqual(res.returncode, 2)
        self.assertIn("unknown option", res.stderr)

    def test_missing_option_argument(self):
        res = run(["--script"])
        self.assertEqual(res.returncode, 2)
        self.assertIn("requires an argument", res.stderr)

    def test_invalid_size(self):
        res = run(["--size", "nope"])
        self.assertEqual(res.returncode, 2)
        self.assertIn("invalid --size", res.stderr)

    def test_selftest_passes(self):
        res = run(["--selftest"], timeout=120)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("SELFTEST PASS", res.stdout)
        self.assertNotIn("FAIL ", res.stdout)

    def test_list_commands(self):
        res = run(["--no-init", "--list-commands"])
        self.assertEqual(res.returncode, 0)
        lines = [l for l in res.stdout.splitlines() if l.strip()]
        self.assertGreaterEqual(len(lines), 80)
        names = {}
        for line in lines:
            name, _, doc = line.partition("\t")
            names[name] = doc
        for required in ("find-file", "save-buffer", "dired", "isearch-forward", "query-replace",
                         "undo", "describe-command", "eval-expression", "split-window-below"):
            self.assertIn(required, names)
            self.assertTrue(names[required])

    def test_describe_command(self):
        res = run(["--no-init", "--describe-command", "find-file"])
        self.assertEqual(res.returncode, 0)
        self.assertIn("Visit a file", res.stdout)
        self.assertIn("C-x C-f", res.stdout)
        self.assertIn("built-in", res.stdout)

    def test_describe_command_unknown(self):
        res = run(["--no-init", "--describe-command", "no-such-command"])
        self.assertEqual(res.returncode, 1)
        self.assertIn("no such command", res.stderr)

    def test_eval_expression(self):
        self.assertEqual(run(["--no-init", "--eval", "(+ 1 2 (* 3 4))"]).stdout.strip(), "15")
        self.assertEqual(run(["--no-init", "--eval", '(concat "ce" "macs")']).stdout.strip(), '"cemacs"')
        self.assertEqual(run(["--no-init", "--eval", "(map (lambda (x) (* x x)) (list 1 2 3))"]).stdout.strip(),
                         "(1 4 9)")
        bad = run(["--no-init", "--eval", "(foo"])
        self.assertEqual(bad.returncode, 1)
        self.assertIn("unterminated list", bad.stderr)

    def test_interactive_requires_tty(self):
        res = run(["--no-init"], input_text="")
        self.assertEqual(res.returncode, 2)
        self.assertIn("needs a terminal", res.stderr)

    def test_new_file_opens_empty(self):
        tmp = Path(tempfile.mkdtemp(prefix="cemacs-test-"))
        try:
            res = run(["--no-init", "--keys", "", "--dump-buffer", str(tmp / "fresh.txt")])
            self.assertEqual(res.returncode, 0)
            self.assertEqual(res.stdout.strip(), "")
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_unreadable_file_is_rejected(self):
        tmp = Path(tempfile.mkdtemp(prefix="cemacs-test-"))
        try:
            p = tmp / "locked.txt"
            p.write_text("secret\n")
            os.chmod(p, 0)
            res = run(["--no-init", "--keys", "", "--dump-buffer", str(p)])
            self.assertEqual(res.returncode, 1)
            self.assertIn("not readable", res.stderr)
        finally:
            os.chmod(p, 0o644)
            shutil.rmtree(tmp, ignore_errors=True)

    def test_directory_argument_opens_dired(self):
        tmp = Path(tempfile.mkdtemp(prefix="cemacs-test-"))
        try:
            make_fixtures(tmp)
            res = run(["--no-init", "--keys", "", "--dump-screen", "--size", "80x20", str(tmp / "adir")])
            self.assertEqual(res.returncode, 0)
            self.assertIn("a.txt", res.stdout)
            self.assertIn("sub/", res.stdout)
            self.assertIn("Dired", res.stdout)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


class TestEditingSessions(CemacsTestCase):
    def test_create_edit_save(self):
        res = self.script(
            "keys C-x C-f out.txt RET\n"
            "type hello world\n"
            "keys RET\n"
            "type second line\n"
            "keys C-x C-s\n"
            "assert-echo: Wrote\n"
            "assert-modified: no\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual((self.tmp / "out.txt").read_text(), "hello world\nsecond line")

    def test_open_edit_save_reopen(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "assert-mode: text\n"
            "assert-contains: alpha beta gamma\n"
            "keys C-n C-e\n"
            "type !!\n"
            "keys C-x C-s\n"
            "assert-echo: Wrote\n"
            "keys C-x C-f input.txt RET\n"
            "assert-contains: delta epsilon!!\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual((self.tmp / "input.txt").read_text(),
                         "alpha beta gamma\ndelta epsilon!!\nzeta eta theta\n")

    def test_write_file_prompt(self):
        res = self.script(
            "type saved by prompt\n"
            "keys C-x C-w\n"
            "type written.txt\n"
            "keys RET\n"
            "assert-echo: Wrote\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual((self.tmp / "written.txt").read_text(), "saved by prompt")

    def test_switch_buffers_and_save_each(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-x C-f hello.py RET\n"
            "assert-buffer-name: hello.py\n"
            "keys C-x b input.txt RET\n"
            "assert-buffer-name: input.txt\n"
            "keys C-x C-f hello.py RET\n"
            "type # note\n"
            "keys C-x C-s\n"
            "keys C-x b input.txt RET\n"
            "assert-buffer-name: input.txt\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("# note", (self.tmp / "hello.py").read_text())

    def test_undo_redo_session(self):
        res = self.script(
            "type one two\n"
            "keys C-a C-k\n"
            "assert-buffer: \n"
            "keys C-/\n"
            "assert-contains: one two\n"
            "keys M-_\n"
            "assert-buffer: \n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_mark_kill_yank(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-a C-SPC M-f\n"
            "keys C-w\n"
            "assert-not-contains: alpha\n"
            "assert-contains: beta gamma\n"
            "keys C-y\n"
            "assert-contains: alpha beta gamma\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_isearch_and_failed_search(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-s g a m m a RET\n"
            "assert-point: 11\n"
            "keys C-r a l p h a RET\n"
            "assert-point: 0\n"
            "keys C-s n o p e\n"
            "assert-echo: Search failed: nope\n"
            "keys RET\n"
            "assert-echo: Match\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_query_replace(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-% a l p h a RET O M E G A RET !\n"
            "assert-echo: Replaced 1 occurrence\n"
            "assert-contains: OMEGA beta gamma\n"
            "keys C-x C-s\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertTrue((self.tmp / "input.txt").read_text().startswith("OMEGA beta gamma\n"))

    def test_query_replace_answers(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-% a RET A RET y n y q C-x C-s\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        text = (self.tmp / "input.txt").read_text()
        self.assertIn("Alpha betA gamma", text)

    def test_replace_string_non_interactive(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-x replace-string RET z e t a RET ZETA RET\n"
            "assert-echo: Replaced 1 occurrence\n"
            "assert-contains: ZETA eta theta\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_newline_and_indent(self):
        res = self.script(
            "keys C-x C-f sample.cp RET\n"
            "keys M-< C-n C-n C-e\n"
            "keys C-j\n"
            "type indented\n"
            "assert-contains: {\\n    indented\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_comment_dwim(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-;\n"
            "assert-contains: # alpha beta gamma\n"
            "keys M-;\n"
            "assert-buffer: alpha beta gamma\\ndelta epsilon\\nzeta eta theta\\n\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_fill_paragraph(self):
        res = self.script(
            "type word1 word2 word3 word4 word5 word6 word7 word8\n"
            "eval (setq fill-column 20)\n"
            "keys M-q\n"
            "assert-contains: \\n\n"
            "assert-not-contains: word1 word2 word3 word4 word5\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_overwrite_mode(self):
        res = self.script(
            "type abcdef\n"
            "keys C-a\n"
            "keys M-x overwrite-mode RET\n"
            "type XY\n"
            "keys M-x overwrite-mode RET\n"
            "assert-buffer: XYcdef\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_case_commands(self):
        res = self.script(
            "type hello world\n"
            "keys C-a\n"
            "keys M-u\n"
            "assert-contains: HELLO world\n"
            "keys M-b M-l\n"
            "assert-contains: hello world\n"
            "keys C-e M-b M-c\n"
            "assert-contains: hello World\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_goto_line(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-g g\n"
            "type 3\n"
            "keys RET\n"
            "assert-line: 3\n"
            "assert-point: 31\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_transpose_and_join(self):
        res = self.script(
            "type ab\n"
            "keys C-a C-f C-t\n"
            "assert-buffer: ba\n"
            "keys C-x C-f input.txt RET\n"
            "keys C-n\n"
            "keys M-^\n"
            "assert-contains: gamma delta epsilon\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_auto_fill(self):
        res = self.script(
            "eval (setq auto-fill t)\n"
            "eval (setq fill-column 10)\n"
            "type aaa bbb ccc ddd\n"
            "assert-contains: \\n\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_tab_indent_text(self):
        res = self.script(
            "eval (setq tab-width 4)\n"
            "type hello\n"
            "keys C-a\n"
            "keys TAB\n"
            "assert-buffer: \\s\\s\\s\\shello\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_mark_whole_buffer_and_copy(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-x h M-w\n"
            "keys C-x C-f hello.py RET\n"
            "keys M-> C-y\n"
            "assert-contains: alpha beta gamma\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_utf8_editing_and_save(self):
        (self.tmp / "utf8.txt").write_text("héllo wörld\n", encoding="utf-8")
        res = self.script(
            "keys C-x C-f utf8.txt RET\n"
            "keys RIGHT RIGHT BS\n"
            "assert-buffer: hllo wörld\\n\n"
            "keys C-x C-s\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual((self.tmp / "utf8.txt").read_text(encoding="utf-8"), "hllo wörld\n")

    def test_revert_buffer(self):
        (self.tmp / "rev.txt").write_text("old content\n")
        res = self.script(
            "keys C-x C-f rev.txt RET\n"
            "type NEW\n"
            "keys C-x C-r\n"
            "assert-buffer: old content\\n\n"
            "assert-echo: Reverted\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_insert_file(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M->\n"
            "keys C-x i hello.py RET\n"
            "assert-contains: def greet\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_describe_and_help_commands(self):
        res = self.script(
            "keys C-h ?\n"
            "assert-buffer-name: *Help*\n"
            "assert-contains: C-x C-f\n"
            "keys C-h f\n"
            "type find-file\n"
            "keys RET\n"
            "assert-contains: Visit a file\n"
            "keys C-h k\n"
            "type C-x C-s\n"
            "keys RET\n"
            "assert-contains: save-buffer\n"
            "keys C-h v\n"
            "type tab-width\n"
            "keys RET\n"
            "assert-contains: Value: 8\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_list_commands_command(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-x list-commands RET\n"
            "assert-buffer-name: *Commands*\n"
            "assert-contains: find-file\n"
            "assert-modified: no\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_eval_expression_via_keys(self):
        res = self.script(
            "keys M-:\n"
            "type (+ 2 3)\n"
            "keys RET\n"
            "assert-echo: => 5\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_shell_command(self):
        res = self.script(
            "keys M-!\n"
            "type echo hello-from-shell\n"
            "keys RET\n"
            "assert-buffer-name: *shell*\n"
            "assert-contains: hello-from-shell\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_list_buffers(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-x C-b\n"
            "assert-buffer-name: *Buffer List*\n"
            "assert-contains: input.txt\n"
            "assert-contains: text\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_mode_switching(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-x cplus-mode RET\n"
            "assert-mode: cplus\n"
            "keys M-x json-mode RET\n"
            "assert-mode: json\n"
            "keys M-x markdown-mode RET\n"
            "assert-mode: markdown\n"
            "keys M-x python-mode RET\n"
            "assert-mode: python\n"
            "keys M-x fundamental-mode RET\n"
            "assert-mode: fundamental\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_toggles(self):
        res = self.script(
            "keys M-x line-number-mode RET\n"
            "assert-echo: Line numbers off\n"
            "keys M-x auto-fill-mode RET\n"
            "assert-echo: Auto fill on\n"
            "keys M-x whitespace-mode RET\n"
            "assert-echo: Whitespace mode on\n"
            "keys M-x read-only-mode RET\n"
            "assert-echo: Read-only mode on\n"
            "keys M-x read-only-mode RET\n"
            "assert-echo: Read-only mode off\n"
            "keys M-x syntax-highlight-mode RET\n"
            "assert-echo: Syntax highlighting off\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_no_init_flag(self):
        home = self.tmp / "home"
        home.mkdir()
        (home / ".cemacsrc").write_text("(setq tab-width 2)\n")
        env = dict(os.environ, HOME=str(home))
        res = run(["--no-init", "--eval", "tab-width"], cwd=self.tmp, env=env)
        self.assertEqual(res.stdout.strip(), "8")

    def test_init_file_tab_width(self):
        init = self.tmp / "my.cemacsrc"
        init.write_text("(setq tab-width 4)\n(setq line-numbers nil)\n")
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(init), "--eval", "tab-width"], cwd=self.tmp, env=env)
        self.assertEqual(res.stdout.strip(), "4", res.stderr)
        res = run(["--init", str(init), "--eval", "line-numbers"], cwd=self.tmp, env=env)
        self.assertEqual(res.stdout.strip(), "nil")

    def test_default_init_in_home(self):
        home = self.tmp / "home"
        home.mkdir()
        (home / ".cemacsrc").write_text("(setq tab-width 3)\n")
        env = dict(os.environ, HOME=str(home))
        res = run(["--eval", "tab-width"], cwd=self.tmp, env=env)
        self.assertEqual(res.stdout.strip(), "3", res.stderr)

    def test_init_user_command_and_keybinding(self):
        init = self.tmp / "init.cemacsrc"
        init.write_text(
            '(command "insert-stamp" "Insert a stamp" (lambda () (insert "--stamp--")))\n'
            '(global-set-key "C-c s" "insert-stamp")\n'
            '(add-hook "before-save" (lambda () (setq saved-marker "hooked")))\n'
            '(setq tab-width 4)\n'
        )
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(init), "--keys", "C-c s", "--dump-buffer"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(res.stdout.strip(), "--stamp--")
        res = run(["--init", str(init), "--describe-command", "insert-stamp"], cwd=self.tmp, env=env)
        self.assertIn("init script", res.stdout)
        res = run(["--init", str(init), "--keys", "C-c s C-x C-s", "--dump-buffer"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 0, res.stderr)

    def test_init_mode_local_keybinding(self):
        init = self.tmp / "init.cemacsrc"
        init.write_text('(local-set-key "C-c c" "comment-dwim")\n')
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(init), "--keys", "C-c c", "--dump-buffer"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("#", res.stdout)

    def test_init_hook_runs_on_save(self):
        init = self.tmp / "init.cemacsrc"
        init.write_text('(add-hook "before-save" (lambda () (insert "/*stamp*/")))\n')
        script = self.tmp / "hook.script"
        script.write_text("keys C-x C-f hooked.txt RET\ntype body\nkeys C-x C-s\n")
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(init), "--script", str(script)], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual((self.tmp / "hooked.txt").read_text(), "body/*stamp*/")

    def test_init_file_example_runs(self):
        example = PROJ / "examples" / "init.cemacsrc"
        self.assertTrue(example.exists())
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(example), "--eval", "tab-width"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(res.stdout.strip(), "4")

    def test_init_error_explicit_file(self):
        init = self.tmp / "bad.cemacsrc"
        init.write_text("(setq tab-width\n", encoding="utf-8")
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(init), "--eval", "1"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 1)
        self.assertIn("init error", res.stderr)

    def test_init_error_default_file_continues(self):
        home = self.tmp / "home"
        home.mkdir()
        (home / ".cemacsrc").write_text("(setq tab-width 4\n")
        env = dict(os.environ, HOME=str(home))
        res = run(["--eval", "tab-width"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("init error", res.stderr)
        self.assertEqual(res.stdout.strip(), "8")

    def test_init_missing_explicit_file(self):
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(self.tmp / "nope.cemacsrc"), "--eval", "1"], cwd=self.tmp, env=env)
        self.assertEqual(res.returncode, 1)
        self.assertIn("init file not found", res.stderr)

    def test_init_load_file_builtin(self):
        sub = self.tmp / "extra.cemacsrc"
        sub.write_text("(setq fill-column 55)\n")
        init = self.tmp / "init.cemacsrc"
        init.write_text(f'(load-file "{sub}")\n')
        env = dict(os.environ, HOME=str(self.tmp))
        res = run(["--init", str(init), "--eval", "fill-column"], cwd=self.tmp, env=env)
        self.assertEqual(res.stdout.strip(), "55", res.stderr)


class TestDired(CemacsTestCase):
    def test_dired_listing_and_navigation(self):
        res = self.script(
            "keys C-x d adir RET\n"
            "assert-mode: dired\n"
            "assert-contains: a.txt\n"
            "assert-contains: sub/\n"
            "keys n n\n"
            "assert-line: 3\n"
            "keys n\n"
            "assert-line: 4\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_dired_find_file(self):
        res = self.script(
            "keys C-x d adir RET\n"
            "keys n n\n"
            "keys RET\n"
            "assert-buffer-name: a.txt\n"
            "assert-buffer: aaa\\n\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_dired_mark_and_delete_confirmed(self):
        res = self.script(
            "keys C-x d adir RET\n"
            "keys n n\n"
            "keys d\n"
            "keys d\n"
            "keys x\n"
            "type yes\n"
            "keys RET\n"
            "assert-echo: Deleted 2 entries\n"
            "assert-file-missing: adir/a.txt\n"
            "assert-file-missing: adir/b.txt\n"
            "assert-file-exists: adir/sub/c.txt\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_dired_delete_cancelled(self):
        res = self.script(
            "keys C-x d adir RET\n"
            "keys n n\n"
            "keys d\n"
            "keys x\n"
            "type no\n"
            "keys RET\n"
            "assert-echo: Delete cancelled\n"
            "assert-file-exists: adir/a.txt\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_dired_refuses_dot_entries(self):
        res = self.script(
            "keys C-x d adir RET\n"
            "keys d\n"
            "assert-echo: Refusing to mark . or ..\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_dired_rename_and_mkdir(self):
        res = self.script(
            "keys C-x d adir RET\n"
            "keys n n\n"
            "keys R\n"
            "keys C-a C-k\n"
            "type renamed.txt\n"
            "keys RET\n"
            "assert-file-exists: adir/renamed.txt\n"
            "assert-file-missing: adir/a.txt\n"
            "keys +\n"
            "type newdir\n"
            "keys RET\n"
            "assert-file-exists: adir/newdir\n"
            "assert-contains: newdir/\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_dired_up_directory(self):
        res = self.script(
            "keys C-x d adir/sub RET\n"
            "assert-contains: c.txt\n"
            "keys M-x dired-up-directory RET\n"
            "assert-contains: a.txt\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)


class TestWindows(CemacsTestCase):
    def test_split_and_other_window(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-x 3\n"
            "assert-windows: 2\n"
            "keys C-x o\n"
            "type NEW\n"
            "keys C-x 2\n"
            "assert-windows: 3\n"
            "keys C-x 1\n"
            "assert-windows: 1\n"
            "assert-contains: NEW\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_delete_window(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-x 2\n"
            "assert-windows: 2\n"
            "keys C-x 0\n"
            "assert-windows: 1\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_balance_windows(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-x 3 C-x 3\n"
            "assert-windows: 3\n"
            "keys C-x +\n"
            "assert-echo: Windows balanced\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_screen_dump_contains_mode_line_and_gutter(self):
        res = self.script(
            "keys C-x C-f sample.cp RET\n"
            "resize 64x12\n"
            "dump-screen\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("1  #include <stdio.h>", res.stdout)
        self.assertIn("L1:C1", res.stdout)
        self.assertIn("(C+ LN)", res.stdout)


class TestNegative(CemacsTestCase):
    def test_failing_assertion(self):
        res = self.script("type abc\nassert-buffer: xyz\n")
        self.assertEqual(res.returncode, 1)
        self.assertIn("FAIL", res.stderr)
        self.assertIn("buffer mismatch", res.stderr)

    def test_unknown_directive(self):
        res = self.script("frobnicate: yes\n")
        self.assertEqual(res.returncode, 1)
        self.assertIn("unknown directive", res.stderr)

    def test_script_missing_file(self):
        res = run(["--no-init", "--script", str(self.tmp / "missing.script")], cwd=self.tmp)
        self.assertEqual(res.returncode, 2)
        self.assertIn("cannot read script", res.stderr)

    def test_unknown_command(self):
        res = self.script("keys M-x no-such-command RET\nassert-echo: Undefined command\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_undefined_key_sequence(self):
        res = self.script("keys C-x C-z\nassert-echo: C-x C-z is undefined\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_kill_modified_buffer_refused(self):
        res = self.script("type unsaved\nkeys C-x k\nassert-echo: is modified\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_quit_with_modified_buffers_refused(self):
        res = self.script("type unsaved\nkeys C-x C-c\nassert-echo: Modified buffers exist\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_delete_only_window_refused(self):
        res = self.script("keys C-x 0\nassert-echo: Cannot delete the only window\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_kill_region_without_mark(self):
        res = self.script("type abc\nkeys C-a C-w\nassert-echo: The mark is not set now\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_switch_to_missing_buffer(self):
        res = self.script("keys C-x b\nkeys does-not-exist RET\nassert-echo: No such buffer\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_goto_line_out_of_range(self):
        res = self.script("keys C-x C-f input.txt RET\nkeys M-g g\nkeys 99 RET\n"
                          "assert-echo: out of range\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_read_only_buffer_rejects_edits(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys M-x read-only-mode RET\n"
            "type XYZ\n"
            "assert-echo: Buffer is read-only\n"
            "assert-not-contains: XYZ\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_open_missing_directory(self):
        res = self.script("keys C-x d\nkeys no-such-place RET\nassert-echo: Not a directory\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_eval_error_in_script(self):
        res = self.script("eval (unbound-thing)\n")
        self.assertEqual(res.returncode, 1)
        self.assertIn("eval error", res.stderr)

    def test_save_buffer_without_filename_prompts(self):
        res = self.script(
            "type abc\n"
            "keys C-x C-s\n"
            "assert-buffer-name: *scratch*\n"
            "type out2.txt\n"
            "keys RET\n"
            "assert-echo: Wrote\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual((self.tmp / "out2.txt").read_text(), "abc")

    def test_dired_delete_without_marks(self):
        res = self.script("keys C-x d adir RET\nkeys x\nassert-echo: No marked entries\n")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_empty_search_does_not_move_point(self):
        res = self.script(
            "keys C-x C-f input.txt RET\n"
            "keys C-n\n"
            "assert-line: 2\n"
            "keys C-s RET\n"
            "assert-line: 2\n"
        )
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)


class TestGolden(CemacsTestCase):
    def test_golden_sessions(self):
        scripts = sorted(GOLDEN.glob("*.script"))
        self.assertGreaterEqual(len(scripts), 6)
        for script in scripts:
            with self.subTest(script=script.name):
                expected = script.with_suffix(".expected").read_text(encoding="utf-8")
                res = run(["--no-init", "--script", str(script), "--size", "64x14"],
                          cwd=self.tmp)
                self.assertEqual(res.returncode, 0, f"{script.name}\n{res.stdout}\n{res.stderr}")
                self.assertEqual(res.stdout.strip("\n"), expected.strip("\n"),
                                 f"golden mismatch for {script.name}")


class PtySession:
    """Drive the interactive TUI through a real pseudo-terminal."""

    def __init__(self, args, cwd, size=(100, 30)):
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", size[1], size[0], 0, 0))
        self.proc = subprocess.Popen(
            [str(BIN)] + list(args),
            cwd=str(cwd),
            stdin=slave,
            stdout=slave,
            stderr=slave,
            close_fds=True,
        )
        os.close(slave)
        self.buf = b""

    def read_for(self, seconds=0.4, until=None):
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if r:
                try:
                    data = os.read(self.master, 65536)
                except OSError:
                    break
                if not data:
                    break
                self.buf += data
                if until and until in self.buf:
                    break
            elif self.proc.poll() is not None:
                break
        return self.buf

    def send(self, data: bytes):
        os.write(self.master, data)

    def wait_exit(self, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            self.read_for(0.1)
            if self.proc.poll() is not None:
                break
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.wait(timeout=3)
        return self.proc.returncode

    def close(self):
        try:
            os.close(self.master)
        except OSError:
            pass
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.wait(timeout=5)


class TestPtyInteractive(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="cemacs-pty-"))
        make_fixtures(self.tmp)
        self.sessions = []

    def tearDown(self):
        for s in self.sessions:
            s.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def spawn(self, args, size=(100, 30)):
        s = PtySession(["--no-init"] + args, self.tmp, size)
        self.sessions.append(s)
        return s

    def test_startup_shows_ui_and_quits(self):
        s = self.spawn(["input.txt"])
        s.read_for(1.0, until=b"input.txt")
        self.assertIn(b"input.txt", s.buf)
        self.assertIn(b"\x1b[?1049h", s.buf)      # alternate screen
        s.send(b"\x18\x03")                        # C-x C-c
        self.assertEqual(s.wait_exit(), 0)
        self.assertIn(b"\x1b[?1049l", s.read_for(0.5))

    def test_type_and_save_in_pty(self):
        s = self.spawn(["edit.txt"])
        s.read_for(0.8, until=b"edit.txt")
        s.send(b"typed in pty")
        s.read_for(0.3)
        s.send(b"\x18\x13")                        # C-x C-s
        s.read_for(0.6, until=b"Wrote")
        s.send(b"\x18\x03")                        # C-x C-c
        self.assertEqual(s.wait_exit(), 0)
        self.assertEqual((self.tmp / "edit.txt").read_text(), "typed in pty")

    def test_search_and_replace_in_pty(self):
        s = self.spawn(["input.txt"])
        s.read_for(0.8, until=b"alpha")
        s.send(b"\x13gamma\r")                     # C-s gamma RET
        s.read_for(0.4)
        s.send(b"\x18\x03")
        self.assertEqual(s.wait_exit(), 0)

    def test_resize_keeps_editor_alive(self):
        s = self.spawn(["sample.cp"])
        s.read_for(0.8, until=b"sample.cp")
        fcntl.ioctl(s.master, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 80, 0, 0))
        s.proc.send_signal(signal.SIGWINCH)
        s.read_for(0.5)
        s.send(b"\x13count\r")                     # C-s count RET
        s.read_for(0.4)
        self.assertIsNone(s.proc.poll())
        s.send(b"\x18\x03")
        self.assertEqual(s.wait_exit(), 0)

    def test_modified_buffer_quit_is_refused_then_forced(self):
        s = self.spawn(["input.txt"])
        s.read_for(0.8, until=b"alpha")
        s.send(b"X")
        s.read_for(0.2)
        s.send(b"\x18\x03")                        # C-x C-c -> refused
        s.read_for(0.5)
        self.assertIsNone(s.proc.poll())
        self.assertIn(b"Modified buffers exist", s.buf)
        s.send(b"\x18\x13")                        # C-x C-s
        s.read_for(0.5)
        s.send(b"\x18\x03")
        self.assertEqual(s.wait_exit(), 0)
        self.assertIn("Xalpha", (self.tmp / "input.txt").read_text())

    def test_ctrl_g_quits_prompt(self):
        s = self.spawn([])
        s.read_for(0.6)
        s.send(b"\x18\x06")                        # C-x C-f opens minibuffer
        s.read_for(0.4, until=b"Find file:")
        self.assertIn(b"Find file:", s.buf)
        s.send(b"\x07")                            # C-g cancels
        s.read_for(0.3)
        s.send(b"\x18\x03")
        self.assertEqual(s.wait_exit(), 0)


if __name__ == "__main__":
    ensure_built()
    unittest.main(verbosity=2)
