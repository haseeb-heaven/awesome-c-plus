#!/usr/bin/env python3
"""End-to-end tests for cgdb — a terminal debugger frontend for LLDB in C+.

Run:  python3 -m unittest tests/cgdb/test_cgdb.py -v
      (or python3 -m pytest tests/cgdb)

The suite builds the C+ binary when needed, compiles a small C fixture with
the host compiler and drives the real debugger through batch, JSON, UI
snapshot and pseudo-terminal (TUI) sessions.  No network is used.
"""
import fcntl
import json
import os
import platform
import pty
import re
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

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "cgdb")
BIN = os.path.join(PROJ, "bin", "cgdb")
CC = shutil.which("cc") or shutil.which("clang") or "/usr/bin/cc"

LLDB_USABLE = None
IS_ARM = platform.machine() in ("arm64", "aarch64")
REG_A = "x0" if IS_ARM else "rax"
REG_PC = "pc" if IS_ARM else "rip"


def lldb_usable():
    """True when lldb is installed and its embedded Python bridge works."""
    global LLDB_USABLE
    if LLDB_USABLE is not None:
        return LLDB_USABLE
    lldb = shutil.which("lldb")
    if not lldb:
        LLDB_USABLE = False
        return False
    try:
        p = subprocess.run([lldb, "-b", "-o", "script print('CGDB_PY_OK')"],
                           capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        LLDB_USABLE = False
        return False
    LLDB_USABLE = p.returncode == 0 and "CGDB_PY_OK" in p.stdout
    return LLDB_USABLE


def require_lldb():
    return unittest.skipUnless(
        lldb_usable(), "requires lldb with the embedded Python bridge (lldb -b script)")


ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")

FIXTURE_SRC = """#include <stdio.h>

int cgdb_add(int a, int b) {
    int s = a + b;
    return s;
}

int main(int argc, char **argv) {
    int x = 7;
    int y = cgdb_add(x, 5);
    if (argc > 1) printf("arg:%s\\n", argv[1]);
    printf("%d\\n", y);
    return 0;
}
"""

FIXTURE_ARGS_SRC = """#include <stdio.h>

int mul(int a, int b) {
    int p = a * b;
    return p;
}

int main(void) {
    int v = mul(6, 7);
    printf("mul=%d\\n", v);
    return 0;
}
"""

_FIXTURES = {}


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def fixture_dir():
    if "dir" in _FIXTURES:
        return _FIXTURES["dir"]
    d = tempfile.mkdtemp(prefix="cgdb-test-")
    for name, src in (("fixture", FIXTURE_SRC), ("fixture_args", FIXTURE_ARGS_SRC)):
        cpath = os.path.join(d, name + ".c")
        with open(cpath, "w") as fh:
            fh.write(src)
        subprocess.run([CC, "-g", "-O0", "-o", os.path.join(d, name), cpath],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    _FIXTURES["dir"] = d
    return d


def fixture():
    return os.path.join(fixture_dir(), "fixture")


def fixture_args():
    return os.path.join(fixture_dir(), "fixture_args")


def run_cgdb(args, timeout=300, env=None):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run([BIN, *args], capture_output=True, text=True,
                          timeout=timeout, env=e)


def run_batch_json(exs, program=None, program_args=None, timeout=300):
    args = ["--batch", "--json"]
    for cmd in exs:
        args += ["-ex", cmd]
    args.append(program or fixture())
    if program_args:
        args += program_args
    p = run_cgdb(args, timeout=timeout)
    records = []
    for line in p.stdout.splitlines():
        line = line.strip()
        if line.startswith("{"):
            records.append(json.loads(line))
    return p, records


def run_batch_text(exs, program=None, program_args=None, timeout=300):
    args = ["--batch"]
    for cmd in exs:
        args += ["-ex", cmd]
    args.append(program or fixture())
    if program_args:
        args += program_args
    return run_cgdb(args, timeout=timeout)


def run_dump(exs, pane="locals", size="100x28", program=None, timeout=300):
    args = ["--dump-ui", "--size", size, "--ui-pane", pane]
    for cmd in exs:
        args += ["-ex", cmd]
    args.append(program or fixture())
    p = run_cgdb(args, timeout=timeout)
    return p, ANSI_RE.sub("", p.stdout)


def strip_ansi(text):
    return ANSI_RE.sub("", text)


def by_cmd(records):
    return {rec["cmd"]: rec for rec in records}


class CgdbCliTests(unittest.TestCase):
    """Fast, debugger-free CLI contract checks."""

    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_version(self):
        p = run_cgdb(["--version"], timeout=30)
        self.assertEqual(p.returncode, 0)
        self.assertIn("cgdb 1.0.0", p.stdout)
        self.assertIn("LLDB", p.stdout)

    def test_help(self):
        p = run_cgdb(["--help"], timeout=30)
        self.assertEqual(p.returncode, 0)
        for needle in ("USAGE", "--batch", "--dump-ui", "--selftest", "--ui-pane", "EXAMPLES"):
            self.assertIn(needle, p.stdout)

    def test_unknown_option(self):
        p = run_cgdb(["--bogus-flag", fixture()], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown option", p.stderr)

    def test_no_program(self):
        p = run_cgdb(["--batch"], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("no program specified", p.stderr)

    def test_missing_program(self):
        p = run_cgdb(["--batch", "/nonexistent/cgdb-nope"], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("program not found", p.stderr)

    def test_bad_size(self):
        p = run_cgdb(["--dump-ui", "--size", "10x2", fixture()], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("--size", p.stderr)

    def test_bad_ui_pane(self):
        p = run_cgdb(["--dump-ui", "--ui-pane", "nonsense", fixture()], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("--ui-pane", p.stderr)

    def test_bad_timeout(self):
        p = run_cgdb(["--timeout", "abc", fixture()], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("--timeout", p.stderr)

    def test_missing_command_file(self):
        p = run_cgdb(["--batch", "--command-file", "/nonexistent/cmds.txt", fixture()], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("command file", p.stderr)

    def test_missing_ex_argument(self):
        p = run_cgdb(["--batch", "-ex"], timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("-ex", p.stderr)


class CgdbSelftestTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest_passes(self):
        p = run_cgdb(["--selftest"], timeout=300)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("cgdb selftest: unit", p.stdout)
        self.assertIn("checks passed total", p.stdout)
        self.assertNotIn("FAIL:", p.stdout)


@require_lldb()
class CgdbBatchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        fixture_dir()

    def test_full_debug_workflow(self):
        p, recs = run_batch_json([
            "break cgdb_add", "run", "locals", "print a + b", "set s = 100",
            "memory &a 4", "backtrace", "next", "registers", "register " + REG_PC,
            "disassemble cgdb_add", "threads", "continue", "status",
        ])
        self.assertEqual(p.returncode, 0, p.stderr)
        r = by_cmd(recs)
        self.assertEqual(len(recs), 14)

        self.assertTrue(r["break cgdb_add"]["ok"])
        self.assertIn("Breakpoint 1 at fixture.c:4 in cgdb_add", r["break cgdb_add"]["text"])

        self.assertTrue(r["run"]["ok"])
        self.assertEqual(r["run"]["stop"]["state"], "stopped")
        self.assertEqual(r["run"]["stop"]["func"], "cgdb_add")
        self.assertEqual(r["run"]["stop"]["line"], 4)
        self.assertEqual(r["run"]["stop"]["reason"], "breakpoint")
        self.assertIn("Stopped at fixture.c:4 in cgdb_add (breakpoint 1)", r["run"]["text"])

        locals_text = r["locals"]["text"]
        self.assertIn("a = 7 (int)", locals_text)
        self.assertIn("b = 5 (int)", locals_text)

        self.assertIn("$0 = 12 (int)", r["print a + b"]["text"])

        set_rec = r["set s = 100"]
        self.assertTrue(set_rec["ok"])
        self.assertIn("s = 100 (int)", set_rec["text"])

        mem = r["memory &a 4"]["text"]
        self.assertRegex(mem, r"0x[0-9a-f]+: 07 00 00 00")
        self.assertIn("|....|", mem)

        bt = r["backtrace"]["text"]
        self.assertIn("> #0  cgdb_add at fixture.c:4", bt)
        self.assertIn("#1  main at fixture.c:10", bt)

        self.assertTrue(r["next"]["ok"])
        self.assertEqual(r["next"]["stop"]["func"], "cgdb_add")
        self.assertEqual(r["next"]["stop"]["line"], 5)
        self.assertIn("(step)", r["next"]["text"])

        regs = r["registers"]["text"]
        self.assertIn(REG_A, regs)
        self.assertIn(REG_PC, regs)
        self.assertRegex(regs, REG_A + r"\s+= 0x[0-9a-f]{16}")

        self.assertRegex(r["register " + REG_PC]["text"], REG_PC + r" = 0x[0-9a-f]+")

        disas = r["disassemble cgdb_add"]["text"]
        self.assertRegex(disas, r"0x[0-9a-f]+  [a-z]+\s+")

        self.assertIn("thread #1", r["threads"]["text"])

        cont = r["continue"]
        self.assertTrue(cont["ok"])
        self.assertEqual(cont["stop"]["state"], "exited")
        self.assertEqual(cont["stop"]["exit_code"], 0)
        self.assertIn("Program exited with code 0", cont["text"])
        self.assertIn("12", cont["output"])

        status = r["status"]["text"]
        self.assertIn("state: exited with code 0", status)
        self.assertIn("program:", status)

    def test_step_into_finish_and_frame_selection(self):
        p, recs = run_batch_json(["break fixture.c:10", "run", "step", "step", "finish", "backtrace"])
        self.assertEqual(p.returncode, 0, p.stderr)
        r = recs
        self.assertEqual(r[1]["stop"]["func"], "main")
        self.assertEqual(r[1]["stop"]["line"], 10)
        self.assertEqual(r[2]["stop"]["func"], "cgdb_add", r[2])
        self.assertEqual(r[3]["stop"]["line"], 5, r[3])
        fin = r[4]
        self.assertTrue(fin["ok"])
        self.assertEqual(fin["stop"]["func"], "main")
        self.assertGreaterEqual(fin["stop"]["line"], 10)
        bt = r[5]["text"]
        self.assertIn("#0  main", bt)
        if sys.platform == "darwin":
            self.assertIn("#1  start", bt)
        else:
            self.assertIn("#1", bt)

    def test_breakpoints_management(self):
        p, recs = run_batch_json([
            "break cgdb_add",             # 0
            "break fixture.c:12",    # 1
            "breakpoints",           # 2
            "disable 1",             # 3
            "breakpoints",           # 4
            "enable 1",              # 5
            "tbreak fixture.c:9",    # 6
            "breakpoints",           # 7
            "delete 2",              # 8
            "breakpoints",           # 9
            "delete all",            # 10
            "breakpoints",           # 11
        ])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(len(recs), 12)
        self.assertIn("Breakpoint 1 at fixture.c:4 in cgdb_add", recs[0]["text"])
        self.assertIn("Breakpoint 2 at fixture.c:12 in main", recs[1]["text"])
        bp_all = recs[2]["text"].splitlines()
        self.assertTrue(any("1" in l and "fixture.c:4" in l and "yes" in l for l in bp_all), bp_all)
        self.assertTrue(any("2" in l and "fixture.c:12" in l for l in bp_all), bp_all)
        self.assertIn("Breakpoint 1 disabled.", recs[3]["text"])
        disabled = recs[4]["text"].splitlines()
        self.assertTrue(any(l.startswith("1 ") and " no " in l for l in disabled), disabled)
        self.assertIn("Breakpoint 1 enabled.", recs[5]["text"])
        self.assertIn("Breakpoint 3 at fixture.c:9 in main [one-shot]", recs[6]["text"])
        self.assertIn("Deleted breakpoint 2.", recs[8]["text"])
        self.assertNotIn("fixture.c:12", recs[9]["text"])
        self.assertIn("Deleted all breakpoints.", recs[10]["text"])
        self.assertEqual(recs[11]["text"].strip(), "No breakpoints.")

    def test_breakpoint_by_source_line_and_hits(self):
        p, recs = run_batch_json([
            "break fixture.c:9",
            "run",
            "continue",
            "breakpoints",
        ])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Breakpoint 1 at fixture.c:9 in main", recs[0]["text"])
        self.assertEqual(recs[1]["stop"]["line"], 9)
        self.assertEqual(recs[1]["stop"]["bp_id"], 1)
        self.assertEqual(recs[2]["stop"]["state"], "exited")
        # hit count is tracked for the breakpoint
        self.assertRegex(recs[3]["text"], r"1\s+breakpoint\s+keep\s+yes\s+1")

    def test_program_arguments_and_captured_output(self):
        p, recs = run_batch_json(["run"], program_args=["hello"])
        self.assertEqual(p.returncode, 0, p.stderr)
        run = recs[0]
        self.assertTrue(run["ok"])
        self.assertEqual(run["stop"]["state"], "exited")
        self.assertEqual(run["stop"]["exit_code"], 0)
        self.assertIn("arg:hello", run["output"])
        self.assertIn("12", run["output"])
        self.assertIn("Program exited with code 0", run["text"])

    def test_second_fixture(self):
        p, recs = run_batch_json(["break mul", "run", "locals", "continue"],
                                 program=fixture_args())
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Breakpoint 1 at fixture_args.c:4 in mul", recs[0]["text"])
        self.assertEqual(recs[1]["stop"]["func"], "mul")
        self.assertIn("a = 6 (int)", recs[2]["text"])
        self.assertIn("b = 7 (int)", recs[2]["text"])
        self.assertIn("mul=42", recs[3]["output"])

    def test_command_file_and_text_output(self):
        d = tempfile.mkdtemp(prefix="cgdb-cmds-")
        try:
            cmdfile = os.path.join(d, "cmds.txt")
            with open(cmdfile, "w") as fh:
                fh.write("# comment line\nbreak cgdb_add\nrun\nlocals\n")
            p = run_cgdb(["--batch", "--command-file", cmdfile, fixture()])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("(cgdb) break cgdb_add", p.stdout)
            self.assertIn("Breakpoint 1 at fixture.c:4 in cgdb_add", p.stdout)
            self.assertIn("(cgdb) locals", p.stdout)
            self.assertIn("a = 7 (int)", p.stdout)
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_list_command_reads_source(self):
        p, recs = run_batch_json(["break cgdb_add", "run", "list", "list 10 4"])
        self.assertEqual(p.returncode, 0, p.stderr)
        listing = recs[2]["text"]
        self.assertIn("int cgdb_add(int a, int b) {", listing)
        self.assertRegex(listing, r">\s+4\s+int s = a \+ b;")
        window = recs[3]["text"]
        self.assertIn("int x = 7;", window)
        self.assertIn("int y = cgdb_add(x, 5);", window)

    def test_help_command(self):
        p, recs = run_batch_json(["help"])
        self.assertEqual(p.returncode, 0, p.stderr)
        for needle in ("break", "continue", "registers", "memory", "disassemble", "quit"):
            self.assertIn(needle, recs[0]["text"])

    def test_negative_commands_before_run(self):
        p, recs = run_batch_json([
            "step",
            "continue",
            "locals",
            "print 1 + 2",
            "bogus_command",
            "break",
            "delete 99",
            "enable 99",
            "memory 0x1000 4",
            "frame 1",
            "disassemble no_such_function_zz",
            "kill",
        ])
        self.assertNotEqual(p.returncode, 0)
        r = by_cmd(recs)
        self.assertFalse(r["step"]["ok"])
        self.assertIn("no process", r["step"]["error"])
        self.assertFalse(r["continue"]["ok"])
        self.assertIn("no process", r["continue"]["error"])
        self.assertFalse(r["locals"]["ok"])
        self.assertIn("no frame", r["locals"]["error"])
        self.assertFalse(r["print 1 + 2"]["ok"])
        self.assertFalse(r["bogus_command"]["ok"])
        self.assertIn("unknown command", r["bogus_command"]["error"])
        self.assertIn("usage: break", r["break"]["error"])
        self.assertIn("no breakpoint 99", r["delete 99"]["error"])
        self.assertIn("no breakpoint 99", r["enable 99"]["error"])
        self.assertIn("no process", r["memory 0x1000 4"]["error"])
        self.assertIn("no process", r["frame 1"]["error"])
        self.assertIn("no function no_such_function_zz", r["disassemble no_such_function_zz"]["error"])
        self.assertTrue(r["kill"]["ok"])

    def test_negative_commands_while_stopped(self):
        p, recs = run_batch_json([
            "break cgdb_add", "run",
            "frame 99",
            "memory 0x0 4",
            "memory &a 4 blobs",
            "memory &a 0",
            "register zz99",
            "print nosuchvariable_zz",
            "break fixture.c:0",
            "break fixture.c:99999",
            "continue",
            "step",
        ])
        self.assertNotEqual(p.returncode, 0)
        r = by_cmd(recs)
        self.assertIn("no frame 99", r["frame 99"]["error"])
        self.assertIn("cannot read memory", r["memory 0x0 4"]["error"])
        self.assertIn("bad unit", r["memory &a 4 blobs"]["error"])
        self.assertIn("bad count", r["memory &a 0"]["error"])
        self.assertIn("no register zz99", r["register zz99"]["error"])
        self.assertFalse(r["print nosuchvariable_zz"]["ok"])
        self.assertIn("line number must be positive", r["break fixture.c:0"]["error"])
        self.assertTrue(r["break fixture.c:99999"]["ok"])
        self.assertIn("pending", r["break fixture.c:99999"]["text"])
        self.assertEqual(r["continue"]["stop"]["state"], "exited")
        self.assertFalse(r["step"]["ok"])
        self.assertIn("exited", r["step"]["error"])

    def test_step_without_stopped_process_after_exit(self):
        p, recs = run_batch_json(["run", "continue", "next", "continue"])
        self.assertNotEqual(p.returncode, 0)
        self.assertFalse(recs[2]["ok"])
        self.assertIn("exited", recs[2]["error"])


@require_lldb()
class CgdbUiSnapshotTests(unittest.TestCase):
    """Non-interactive TUI frames rendered at a fixed size."""

    @classmethod
    def setUpClass(cls):
        ensure_built()
        fixture_dir()

    def test_frame_geometry_and_help_pane(self):
        p, text = run_dump(["break cgdb_add", "run"], pane="help", size="100x28")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(p.stdout.startswith("\x1b[?25l\x1b[H"))
        self.assertIn("cgdb 1.0.0", text)
        self.assertIn("fixture", text)
        self.assertIn("stopped at fixture.c:4 in cgdb_add [breakpoint 1]", text)
        self.assertIn("┌─ fixture.c", text)
        self.assertIn("4/15", text)
        self.assertIn("┌─ help ─", text)
        self.assertIn("s step into", text)
        self.assertIn("(cgdb)", text)
        # the frame has exactly 28 terminal rows
        self.assertEqual(text.count("\n"), 27, text)
        self.assertIn("int cgdb_add(int a, int b)", text)
        self.assertIn("●", text)

    def test_locals_pane(self):
        p, text = run_dump(["break cgdb_add", "run", "locals"], pane="locals")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("locals", text)
        self.assertRegex(text, r"a\s+int\s+7")
        self.assertRegex(text, r"b\s+int\s+5")

    def test_registers_pane(self):
        p, text = run_dump(["break cgdb_add", "run"], pane="registers")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("registers", text)
        self.assertIn(REG_A, text)
        self.assertIn("0x0000000000000007", text)
        self.assertIn(REG_PC, text)
        self.assertNotIn("(no registers)", text)

    def test_stack_pane(self):
        p, text = run_dump(["break cgdb_add", "run"], pane="stack")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("stack", text)
        self.assertRegex(text, r"> #0\s+cgdb_add\s+fixture\.c:4")
        self.assertIn("main", text)
        self.assertIn("#1", text)

    def test_breakpoints_pane(self):
        p, text = run_dump(["break cgdb_add", "break fixture.c:12", "run"], pane="breakpoints")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("breakpoints", text)
        self.assertIn("#1", text)
        self.assertIn("#2", text)
        self.assertIn("fixture.c:4", text)
        self.assertIn("fixture.c:12", text)

    def test_memory_pane(self):
        p, text = run_dump(["break cgdb_add", "run", "memory &a 32"], pane="memory")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("memory", text)
        self.assertIn("07 00 00 00", text)
        self.assertNotIn("(no memory data)", text)

    def test_disassembly_pane(self):
        p, text = run_dump(["break cgdb_add", "run"], pane="disassembly")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("disassembly", text)
        self.assertRegex(text, r"0x[0-9a-f]+\s+(sub|str|ldr|add|mov|ret|stp|ldp)")

    def test_narrow_terminal_still_renders(self):
        p, text = run_dump(["break cgdb_add", "run"], pane="locals", size="64x18")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(text.count("\n"), 17, text)
        self.assertIn("cgdb 1.0.0", text)
        self.assertIn("fixture.c", text)

    def test_pre_run_frame_shows_source_hint(self):
        p, text = run_dump([], pane="locals")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("not started", text)
        self.assertIn("cgdb 1.0.0", text)
        self.assertEqual(text.count("\n"), 27, text)


def run_tui_session(steps, timeout=90, rows=30, cols=100, args=None):
    """Drives the TUI on a pseudo-terminal with a hard total deadline.

    steps: list of (marker_bytes_or_None, payload_bytes).  Each step waits
    until `marker` appears in the stream (or 1.0s when marker is None) and
    then writes `payload` to the terminal.  Every read and write is bounded
    by the deadline so a misbehaving child can never hang the test run.
    """
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    cmd = [BIN] + (args or [fixture()])
    proc = subprocess.Popen(cmd, stdin=slave, stdout=slave, stderr=slave,
                            close_fds=True, start_new_session=True)
    os.close(slave)
    buf = b""
    deadline = time.time() + timeout

    def pump_once(wait_s):
        nonlocal buf
        left = deadline - time.time()
        if left <= 0:
            return False
        r, _, _ = select.select([master], [], [], min(wait_s, left, 0.2))
        if r:
            try:
                chunk = os.read(master, 65536)
            except OSError:
                return False
            if not chunk:
                return False
            buf += chunk
        return True

    def wait_for(marker):
        while time.time() < deadline:
            if marker in buf:
                return True
            if not pump_once(0.2):
                if proc.poll() is not None:
                    break
        return marker in buf

    def write_payload(payload):
        view = memoryview(payload)
        while view and time.time() < deadline:
            _, w, _ = select.select([], [master], [], 0.2)
            if not w:
                if proc.poll() is not None:
                    return False
                continue
            try:
                n = os.write(master, view)
            except OSError:
                return False
            view = view[n:]
        return not view

    ok = True
    try:
        for marker, payload in steps:
            if marker is None:
                end_sleep = min(deadline, time.time() + 1.0)
                while time.time() < end_sleep:
                    pump_once(0.1)
            elif not wait_for(marker):
                ok = False
                break
            if not write_payload(payload):
                ok = False
                break
        # keep draining the pty briefly so the TUI can process the last key
        end = min(deadline, time.time() + 10.0)
        while time.time() < end and proc.poll() is None:
            pump_once(0.2)
        if proc.poll() is None:
            try:
                proc.wait(timeout=max(1.0, min(5.0, deadline - time.time())))
            except subprocess.TimeoutExpired:
                pass
    finally:
        if proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except OSError:
                proc.kill()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        os.close(master)
    return proc.returncode, buf, ok


class CgdbTuiTests(unittest.TestCase):
    """Interactive full-screen TUI driven through a pseudo-terminal."""

    @classmethod
    def setUpClass(cls):
        ensure_built()
        fixture_dir()

    def test_tui_debug_session(self):
        steps = [
            (b"cgdb 1.0.0", b"b"),                 # breakpoint at main (cursor starts on main)
            (b"Breakpoint 1 at fixture.c:9", b"r"),
            (b"Stopped at fixture.c:9", b"n"),
            (b"Stopped at fixture.c:10", b"n"),
            (b"Stopped at fixture.c:11", b"3"),    # registers pane
            (b"registers", b":"),
            (None, b"print x\r"),
            (b"= 7 (int)", b"c"),
            (b"Program exited with code 0", b"q"),
        ]
        rc, buf, ok = run_tui_session(steps, timeout=90)
        text = strip_ansi(buf.decode("utf-8", "replace"))
        self.assertTrue(ok, f"timed out waiting for a screen marker; tail:\n{text[-1500:]}")
        self.assertEqual(rc, 0)
        self.assertIn("\x1b[?1049h", buf.decode("utf-8", "replace"))
        self.assertIn("\x1b[?1049l", buf.decode("utf-8", "replace"))
        self.assertIn("Breakpoint 1 at fixture.c:9 in main", text)
        self.assertIn("registers", text)
        self.assertIn(REG_A, text)
        self.assertIn("$0 = 7 (int)", text)
        self.assertIn("12", text)

    def test_tui_help_and_quit_with_ctrl_c(self):
        steps = [
            (b"cgdb 1.0.0", b"?"),
            (b"s step into", b"\x03"),
        ]
        rc, buf, ok = run_tui_session(steps, timeout=60)
        text = strip_ansi(buf.decode("utf-8", "replace"))
        self.assertTrue(ok, text[-1000:])
        self.assertEqual(rc, 0)
        self.assertIn("s step into", text)
        self.assertIn("Tab next pane", text)

    def test_tui_prompt_error_is_reported(self):
        steps = [
            (b"cgdb 1.0.0", b":"),
            (None, b"step\r"),
            (b"no process", b"q"),
        ]
        rc, buf, ok = run_tui_session(steps, timeout=60)
        text = strip_ansi(buf.decode("utf-8", "replace"))
        self.assertTrue(ok, text[-1000:])
        self.assertEqual(rc, 0)
        self.assertIn("error: no process", text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
