#!/usr/bin/env python3
"""End-to-end tests for cwasm — the WebAssembly binary reader, validator and
dissector written in Modern C+.

Run with:  python3 -m pytest tests/cwasm -q
       or  python3 -m unittest discover -s tests/cwasm -v

The tests drive the release binary (apps/cwasm/bin/cwasm) the way a user
would: validating every .wasm produced by the C+ WASM builds in web/wasm,
disassembling, inspecting, re-encoding canonical binaries, and rejecting a
large set of malformed and invalid binaries with precise diagnostics.  When
Node.js is available its `WebAssembly.validate` is used as an independent
oracle for every synthetic fixture.  Zero network access.
"""
import base64
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cwasm"
BIN = Path(os.environ.get("CWASM_BIN") or (PROJECT / "bin" / "cwasm"))
CORPUS = ROOT / "web" / "wasm"
MAGIC = b"\x00asm\x01\x00\x00\x00"

I32, I64, F32, F64, V128, FUNCREF, EXTERNREF = 0x7F, 0x7E, 0x7D, 0x7C, 0x7B, 0x70, 0x6F
KIND_FUNC, KIND_TABLE, KIND_MEMORY, KIND_GLOBAL = 0, 1, 2, 3


# --------------------------------------------------------------------------
# Tiny WebAssembly binary builder used to synthesise test modules
# --------------------------------------------------------------------------
def uleb(n, width=None):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    if width and len(out) < width:
        out[-1] |= 0x80
        out.extend([0x80] * (width - len(out) - 1))
        out.append(0x00)
    return bytes(out)


def sleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if (n == 0 and not (b & 0x40)) or (n == -1 and (b & 0x40)):
            out.append(b)
            return bytes(out)
        out.append(b | 0x80)


def vec(items):
    return uleb(len(items)) + b"".join(items)


def name(text):
    raw = text.encode("utf-8") if isinstance(text, str) else text
    return uleb(len(raw)) + raw


def sec(sid, payload):
    return bytes([sid]) + uleb(len(payload)) + payload


def functype(params=(), results=()):
    return b"\x60" + vec([bytes([p]) for p in params]) + vec([bytes([r]) for r in results])


def type_sec(types):
    return sec(1, vec([functype(p, r) for p, r in types]))


def func_sec(idxs):
    return sec(3, vec([uleb(i) for i in idxs]))


def table_sec(tables):
    out = []
    for rt, lo, hi in tables:
        lim = b"\x01" + uleb(lo) + uleb(hi) if hi is not None else b"\x00" + uleb(lo)
        out.append(bytes([rt]) + lim)
    return sec(4, vec(out))


def memory_sec(mems):
    out = []
    for lo, hi in mems:
        lim = b"\x01" + uleb(lo) + uleb(hi) if hi is not None else b"\x00" + uleb(lo)
        out.append(lim)
    return sec(5, vec(out))


def global_sec(globals_):
    out = []
    for vt, mut, init in globals_:
        out.append(bytes([vt, 1 if mut else 0]) + init)
    return sec(6, vec(out))


def export_sec(exports):
    return sec(7, vec([name(nm) + bytes([kind]) + uleb(idx) for nm, kind, idx in exports]))


def import_func(mod, nm, typeidx):
    return name(mod) + name(nm) + b"\x00" + uleb(typeidx)


def import_table(mod, nm, rt, lo, hi=None):
    lim = b"\x01" + uleb(lo) + uleb(hi) if hi is not None else b"\x00" + uleb(lo)
    return name(mod) + name(nm) + b"\x01" + bytes([rt]) + lim


def import_memory(mod, nm, lo, hi=None):
    lim = b"\x01" + uleb(lo) + uleb(hi) if hi is not None else b"\x00" + uleb(lo)
    return name(mod) + name(nm) + b"\x02" + lim


def import_global(mod, nm, vt, mut):
    return name(mod) + name(nm) + b"\x03" + bytes([vt, 1 if mut else 0])


def import_sec(imports):
    return sec(2, vec(imports))


def body(local_groups, code):
    return uleb(len(local_groups)) + b"".join(uleb(c) + bytes([t]) for c, t in local_groups) + code


def code_sec(bodies):
    return sec(10, vec([uleb(len(b)) + b for b in bodies]))


def data_sec(segments):
    # segment: ("active", offset_instr, bytes) | ("passive", bytes) | ("active_mem", memidx, offset, bytes)
    out = []
    for s in segments:
        if s[0] == "active":
            out.append(b"\x00" + s[1] + uleb(len(s[2])) + s[2])
        elif s[0] == "passive":
            out.append(b"\x01" + uleb(len(s[1])) + s[1])
        else:
            out.append(b"\x02" + uleb(s[1]) + s[2] + uleb(len(s[3])) + s[3])
    return sec(11, vec(out))


def elem_sec(segments):
    out = []
    for s in segments:
        if s[0] == "active":
            out.append(b"\x00" + s[1] + vec([uleb(i) for i in s[2]]))
        elif s[0] == "passive":
            out.append(b"\x01\x00" + vec([uleb(i) for i in s[1]]))
        else:  # table index
            _, tidx, offset, funcs = s
            out.append(b"\x02" + uleb(tidx) + offset + b"\x00" + vec([uleb(i) for i in funcs]))
    return sec(9, vec(out))


def custom_sec(nm, payload=b""):
    return sec(0, name(nm) + payload)


def module(*sections):
    return MAGIC + b"".join(sections)


def name_section(module_name=None, func_names=(), local_names=()):
    parts = []
    if module_name is not None:
        c = name(module_name)
        parts.append(b"\x00" + uleb(len(c)) + c)
    if func_names:
        c = vec([uleb(i) + name(n) for i, n in func_names])
        parts.append(b"\x01" + uleb(len(c)) + c)
    if local_names:
        # local_names: list of (funcidx, localidx, name)
        by_func = {}
        for fi, li, nm in local_names:
            by_func.setdefault(fi, []).append((li, nm))
        entries = []
        for fi, items in by_func.items():
            entries.append(uleb(fi) + vec([uleb(li) + name(nm) for li, nm in items]))
        c = vec(entries)
        parts.append(b"\x02" + uleb(len(c)) + c)
    return custom_sec("name", b"".join(parts))


# instruction helpers ------------------------------------------------------
def i32(v):
    return b"\x41" + sleb(v)


def i64(v):
    return b"\x42" + sleb(v)


def f32(v):
    return b"\x43" + struct.pack("<f", v)


def f64(v):
    return b"\x44" + struct.pack("<d", v)


def lget(i):
    return b"\x20" + uleb(i)


def lset(i):
    return b"\x21" + uleb(i)


def ltee(i):
    return b"\x22" + uleb(i)


def gget(i):
    return b"\x23" + uleb(i)


def gset(i):
    return b"\x24" + uleb(i)


def call(i):
    return b"\x10" + uleb(i)


def call_indirect(t, tbl=0):
    return b"\x11" + uleb(t) + uleb(tbl)


def block(bt=b"\x40"):
    return b"\x02" + bt


def loop(bt=b"\x40"):
    return b"\x03" + bt


def if_(bt=b"\x40"):
    return b"\x04" + bt


ELSE = b"\x05"
END = b"\x0b"
DROP = b"\x1a"


# --------------------------------------------------------------------------
# Binary under test
# --------------------------------------------------------------------------
def build_binary():
    if BIN.exists():
        return
    env = os.environ.copy()
    env.setdefault("CPLUS", str(Path.home() / ".capy/work/cplus-sdk-0.4.0/bin/c+"))
    subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=str(PROJECT), check=True, env=env)


def setUpModule():
    build_binary()


def run(*args, input_bytes=None, timeout=60):
    return subprocess.run(
        [str(BIN), *[str(a) for a in args]],
        input=input_bytes,
        capture_output=True,
        timeout=timeout,
    )


def run_text(*args, input_bytes=None, timeout=60):
    r = run(*args, input_bytes=input_bytes, timeout=timeout)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def validate_bytes(data, tmp, name="mod.wasm", extra=()):
    path = Path(tmp) / name
    path.write_bytes(data)
    r = run("validate", path, *extra)
    return r, path


def node_validate_many(items):
    """Ask Node.js WebAssembly.validate about {name: bytes}; None if node is missing."""
    if not shutil.which("node"):
        return None
    payload = {k: base64.b64encode(v).decode("ascii") for k, v in items.items()}
    script = (
        "const m=JSON.parse(require('fs').readFileSync(0,'utf8'));"
        "const r={}; for (const [k,v] of Object.entries(m)) {"
        " r[k] = WebAssembly.validate(Buffer.from(v,'base64')); }"
        "console.log(JSON.stringify(r));"
    )
    out = subprocess.run(["node", "-e", script], input=json.dumps(payload), capture_output=True, text=True)
    if out.returncode != 0:
        return None
    return json.loads(out.stdout)


# --------------------------------------------------------------------------
# Fixtures shared by several test classes
# --------------------------------------------------------------------------
def make_add_module():
    return module(
        type_sec([([I32, I32], [I32])]),
        func_sec([0]),
        export_sec([("add", KIND_FUNC, 0)]),
        code_sec([body([], lget(0) + lget(1) + b"\x6a" + END)]),
    )


def make_kitchen_sink():
    """A module exercising imports, tables, memories, globals, multi-value
    blocks, branches, bulk memory, reference types, SIMD and name lookups."""
    types = [
        ([I32, I32], [I32]),            # 0 add
        ([], []),                        # 1 void
        ([I32], [I32, I32]),             # 2 multi-value
        ([], [I32]),                     # 3 () -> i32
        ([I32, I64, F32, F64], [I32]),   # 4 mixed
        ([V128, V128], [V128]),          # 5 simd binop
        ([I32], [I32]),                  # 6 unary i32
    ]
    imports = [
        import_func("env", "log", 1),
        import_global("env", "g", I32, False),
        import_table("env", "tbl", FUNCREF, 1, 1),
    ]
    defined_funcs = [0, 4, 2, 3, 1, 5, 6, 1]
    bodies = []

    # func 1 (type 0): add
    bodies.append(body([], lget(0) + lget(1) + b"\x6a" + END))

    # func 2 (type 4): mixed params, locals, loop, br_if, select, sign-extension,
    # saturating truncation, memory ops
    f2 = (
        lget(0) + b"\xc0"                      # i32.extend8_s
        + b"\xc1"                              # i32.extend16_s
        + b"\x45"                              # i32.eqz
        + lget(0) + b"\x6a"                    # i32.add
        + lget(1) + b"\xa7"                    # i32.wrap_i64
        + b"\x6a"
        + lget(2) + b"\xfc\x00"                # i32.trunc_sat_f32_s
        + b"\x6a"
        + lget(3) + b"\xfc\x02"                # i32.trunc_sat_f64_s
        + b"\x6a"
        + lset(0)
        + i32(0) + lget(0) + b"\x36\x02\x00"   # i32.store align=4 offset=0
        + i32(4) + b"\x28\x02\x00"             # i32.load
        + gget(0) + b"\x6a"
        + lget(0) + lget(0) + i32(1) + b"\x1b"  # select
        + b"\x6a"
        + i32(0) + i32(1) + i32(2) + b"\x0e\x01\x00\x00"  # br_table 0 0
        + END
    )
    bodies.append(body([(1, I32)], f2))

    # func 3 (type 2): multi-value function returning two i32s
    bodies.append(body([], lget(0) + lget(0) + i32(1) + b"\x6a" + END))

    # func 4 (type 3): () -> i32: multi-value block via type index + loop/br_if
    f4 = (
        i32(7)
        + block(uleb(2))                      # block (param i32) (result i32 i32)
        + i32(1)
        + END
        + DROP + DROP
        + loop()
        + i32(1)
        + b"\x0d\x00"                          # br_if 0
        + END
        + i32(42)
        + END
    )
    bodies.append(body([], f4))

    # func 5 (type 1): void: if/else, table get/set, ref.null, ref.func, call_indirect
    f5 = (
        i32(1) + if_(b"\x7f") + i32(10) + ELSE + i32(20) + END + DROP
        + i32(0) + b"\x25" + uleb(0) + DROP    # table.get 0
        + b"\xd0" + bytes([FUNCREF]) + DROP    # ref.null func
        + b"\xd2" + uleb(1) + DROP             # ref.func 1 (declared via elem)
        + i32(3) + i32(4) + i32(0) + call_indirect(0, 0) + DROP
        + b"\xd0" + bytes([FUNCREF]) + i32(2) + b"\xfc\x0f" + uleb(0) + DROP  # table.grow 0
        + b"\xfc\x10" + uleb(0) + DROP          # table.size 0
        + i32(0) + b"\xd0" + bytes([FUNCREF]) + i32(0) + b"\xfc\x11" + uleb(0)  # table.fill
        + i32(0) + b"\xd0" + bytes([FUNCREF]) + b"\x26" + uleb(0)  # table.set 0
        + END
    )
    bodies.append(body([], f5))

    # func 6 (type 5): SIMD bitwise ops
    f6 = (
        lget(0) + lget(1)
        + b"\xfd" + uleb(78)                   # v128.and
        + b"\xfd" + uleb(77)                   # v128.not
        + END
    )
    bodies.append(body([], f6))

    # func 7 (type 6): () -> i32: v128.const + i8x16.shuffle + extract_lane
    f7 = (
        b"\xfd" + uleb(12) + bytes(range(16))  # v128.const
        + b"\xfd" + uleb(12) + bytes(reversed(range(16)))
        + b"\xfd" + uleb(13) + bytes([0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15])
        + b"\xfd" + uleb(21) + bytes([3])      # i8x16.extract_lane_s 3
        + END
    )
    bodies.append(body([], f7))

    # func 8 (type 1): void: passive data + memory.init/data.drop/table.init/elem.drop
    f8 = (
        i32(0) + i32(0) + i32(3) + b"\xfc\x08\x00\x00"   # memory.init 0
        + b"\xfc\x09\x00"                                 # data.drop 0
        + i32(0) + i32(0) + i32(1) + b"\xfc\x0c\x00\x00"  # table.init elem 0 table 0
        + b"\xfc\x0d\x00"                                 # elem.drop 0
        + i32(0) + i32(0) + i32(4) + b"\xfc\x0a\x00\x00"  # memory.copy
        + i32(0) + i32(0) + i32(4) + b"\xfc\x0b\x00"      # memory.fill
        + END
    )
    bodies.append(body([], f8))

    return module(
        type_sec(types),
        import_sec(imports),
        func_sec(defined_funcs),
        table_sec([(FUNCREF, 2, 8)]),
        memory_sec([(1, 4)]),
        global_sec([
            (I32, True, i32(0) + END),
            (I32, False, gget(0) + END),  # imported immutable global init
        ]),
        export_sec([
            ("add", KIND_FUNC, 1),
            ("memory", KIND_MEMORY, 0),
            ("g0", KIND_GLOBAL, 1),
            ("tbl", KIND_TABLE, 0),
        ]),
        elem_sec([
            ("active", i32(0) + END, [1, 2, 4]),
            ("passive", [1, 2, 4]),
        ]),
        sec(12, uleb(2)),  # data count
        code_sec(bodies),
        data_sec([
            ("active", i32(0) + END, b"hello"),
            ("passive", b"abc"),
        ]),
        name_section("kitchen", [(0, "log"), (1, "add"), (3, "multi")], [(1, 0, "x"), (1, 1, "acc")]),
    )


def make_reference_types_module():
    """Expression-based element segment + externref table."""
    return module(
        type_sec([([], [EXTERNREF]), ([EXTERNREF], [])]),
        func_sec([0, 1]),
        table_sec([(EXTERNREF, 1, 1)]),
        export_sec([("get", KIND_FUNC, 0)]),
        sec(9, vec([b"\x07" + bytes([EXTERNREF]) + vec([b"\xd0" + bytes([EXTERNREF]) + END])])),
        code_sec([
            body([], b"\xd0" + bytes([EXTERNREF]) + END),
            body([], lget(0) + DROP + END),
        ]),
    )


def make_memory_bulk_module():
    return module(
        type_sec([([], [])]),
        func_sec([0]),
        memory_sec([(1, None)]),
        export_sec([("f", KIND_FUNC, 0)]),
        sec(12, uleb(1)),
        code_sec([body([], i32(0) + i32(0) + i32(1) + b"\xfc\x08\x00\x00" + END)]),
        data_sec([("passive", b"xyz")]),
    )


KITCHEN = make_kitchen_sink()
REF_MODULE = make_reference_types_module()
MEM_MODULE = make_memory_bulk_module()
ADD_MODULE = make_add_module()


# --------------------------------------------------------------------------
# Tests
# --------------------------------------------------------------------------
class TestCli(unittest.TestCase):
    def test_help(self):
        rc, out, err = run_text("--help")
        self.assertEqual(rc, 0)
        for word in ("validate", "disassemble", "inspect", "stats", "recode", "lookup", "--selftest", "--version",
                     "exit status"):
            self.assertIn(word, out)

    def test_version(self):
        rc, out, _ = run_text("--version")
        self.assertEqual(rc, 0)
        self.assertRegex(out.strip(), r"^cwasm \d+\.\d+\.\d+$")

    def test_selftest(self):
        rc, out, err = run_text("--selftest")
        self.assertEqual(rc, 0, out + err)
        self.assertIn("cwasm selftest:", out)
        self.assertRegex(out, r"(\d+) checks, 0 failed")
        checks = int(out.strip().split(":")[1].split("checks")[0].strip())
        self.assertGreaterEqual(checks, 50)

    def test_unknown_command(self):
        rc, out, err = run_text("frobnicate", "x.wasm")
        self.assertEqual(rc, 2)
        self.assertIn("unknown command", err)

    def test_missing_file(self):
        rc, out, err = run_text("validate", "/nonexistent/definitely-missing.wasm")
        self.assertEqual(rc, 1)
        self.assertIn("cannot read file", err)

    def test_unknown_option(self):
        rc, out, err = run_text("validate", "--bogus", "x.wasm")
        self.assertEqual(rc, 2)
        self.assertIn("unknown option", err)

    def test_missing_argument(self):
        rc, out, err = run_text("validate")
        self.assertEqual(rc, 2)

    def test_stdin_validate(self):
        rc, out, err = run_text("validate", "-", input_bytes=ADD_MODULE)
        self.assertEqual(rc, 0, out + err)
        self.assertIn("valid WebAssembly module", out)


class TestCorpus(unittest.TestCase):
    """Validate the real .wasm files emitted by the C+ WASM builds."""

    def corpus_files(self):
        if not CORPUS.is_dir():
            self.skipTest("web/wasm corpus missing")
        files = sorted(CORPUS.glob("*.wasm"))
        if not files:
            self.skipTest("no .wasm files in web/wasm")
        return files

    def test_validate_every_corpus_file(self):
        files = self.corpus_files()
        for path in files:
            with self.subTest(file=path.name):
                rc, out, err = run_text("validate", path)
                self.assertEqual(rc, 0, f"{path}: {out} {err}")
                self.assertIn(f"{path}: valid WebAssembly module", out)
                self.assertIn("function(s)", out)
                self.assertIn("export(s)", out)

    def test_json_validation(self):
        for path in self.corpus_files():
            with self.subTest(file=path.name):
                rc, out, _ = run_text("validate", "--json", path)
                self.assertEqual(rc, 0)
                doc = json.loads(out)
                self.assertTrue(doc["valid"])
                self.assertEqual(doc["file"], str(path))
                self.assertEqual(doc["summary"]["bytes"], path.stat().st_size)
                self.assertGreater(doc["summary"]["functions"], 0)

    def test_node_agrees_on_corpus(self):
        files = self.corpus_files()
        result = node_validate_many({p.name: p.read_bytes() for p in files})
        if result is None:
            self.skipTest("node unavailable")
        for p in files:
            self.assertTrue(result[p.name], f"node says {p.name} is invalid")

    def test_inspect_matches_independent_parser(self):
        for path in self.corpus_files()[:4]:
            data = path.read_bytes()
            rc, out, err = run_text("inspect", path)
            self.assertEqual(rc, 0, err)
            self.assertIn(f"size:          {len(data)} bytes", out)
            self.assertIn("version:       1", out)
            # count functions independently from the sections
            types, funcs = independent_counts(data)
            self.assertIn(f"functions:     {funcs} defined", out)
            self.assertIn(f"types:         {types}", out)

    def test_sections_listing(self):
        for path in self.corpus_files()[:4]:
            rc, out, err = run_text("sections", path)
            self.assertEqual(rc, 0, err)
            self.assertIn("type", out)
            self.assertIn("code", out)
            self.assertIn("total:", out)
            rc2, out2, _ = run_text("sections", path)
            self.assertEqual(out, out2)

    def test_types_imports_exports_functions(self):
        path = next(p for p in self.corpus_files() if p.name == "snake.wasm")
        rc, out, err = run_text("types", path)
        self.assertEqual(rc, 0)
        self.assertIn("type[0]", out)
        self.assertIn("(param i32 i32 i32) (result i32)", out)
        rc, out, err = run_text("exports", path)
        self.assertEqual(rc, 0)
        # Function indices shift when the snake game binary is rebuilt, so
        # check the export table structurally: every game entry point is
        # exported as a function with some index.
        for name in ("cp_init", "cp_reset", "cp_frame", "cp_fb", "cp_w", "cp_h", "cp_hash"):
            self.assertRegex(out, rf'func "{name}" -> func \d+', out)
        self.assertIn('memory "memory" -> memory 0', out)
        rc, out, err = run_text("imports", path)
        self.assertEqual(rc, 0)
        self.assertIn("no imports", out)
        rc, out, err = run_text("functions", path)
        self.assertEqual(rc, 0)
        self.assertIn("imported", out)
        self.assertIn("$SnakeGame_reset", out)

    def test_names_notes_lookup(self):
        path = next(p for p in self.corpus_files() if p.name == "snake.wasm")
        rc, out, _ = run_text("names", path)
        self.assertEqual(rc, 0)
        self.assertIn("module name: snake.wasm", out)
        self.assertIn("SnakeGame_reset", out)
        rc, out, _ = run_text("notes", path)
        self.assertEqual(rc, 0)
        self.assertIn('custom "producers"', out)
        self.assertIn("clang", out)
        self.assertIn("target_features:", out)
        self.assertIn("+bulk-memory", out)
        rc, out, _ = run_text("lookup", path, "snake_core_init")
        self.assertEqual(rc, 0)
        self.assertRegex(out, r'function name "snake_core_init": func \d+ \(type \d+\)')
        self.assertIn("(result i32)", out)
        rc, out, _ = run_text("lookup", path, "no_such_symbol")
        self.assertEqual(rc, 0)
        self.assertIn("not found", out)

    def test_stats(self):
        path = next(p for p in self.corpus_files() if p.name == "snake.wasm")
        rc, out, err = run_text("stats", path)
        self.assertEqual(rc, 0, err)
        self.assertIn("instructions:", out)
        self.assertIn("top opcodes:", out)
        self.assertIn("local.get", out)
        line = [l for l in out.splitlines() if l.startswith("instructions:")][0]
        self.assertGreater(int(line.split(":")[1].strip()), 5000)

    def test_disassemble_all_and_filter(self):
        path = next(p for p in self.corpus_files() if p.name == "snake.wasm")
        rc, out, err = run_text("disassemble", path)
        self.assertEqual(rc, 0, err)
        self.assertTrue(out.startswith("(module"))
        self.assertTrue(out.rstrip().endswith(")"))
        rc2, out2, _ = run_text("print", path)
        self.assertEqual(out, out2)
        rc, funcs, _ = run_text("functions", path)
        m = re.search(r"(\d+) function\(s\) \(\d+ imported, (\d+) defined\)", funcs)
        self.assertIsNotNone(m)
        ndef = int(m.group(2))
        self.assertEqual(out.count("\n  (func "), ndef)
        rc, exports_out, _ = run_text("exports", path)
        self.assertEqual(rc, 0)
        m = re.search(r'func "cp_init" -> func (\d+)', exports_out)
        self.assertIsNotNone(m, exports_out)
        cp_init_idx = int(m.group(1))
        rc, one, _ = run_text("disassemble", path, "--func", str(cp_init_idx))
        self.assertEqual(rc, 0)
        self.assertEqual(one.count("\n  (func "), 1)
        # The single filtered function carries the name from the name section
        # and tail-calls the game's core init.
        rc, names_out, _ = run_text("names", path)
        self.assertEqual(rc, 0)
        mname = re.search(rf"func {cp_init_idx}: (\S+)", names_out)
        self.assertIsNotNone(mname, names_out)
        self.assertIn("$" + mname.group(1), one)
        rc, lookup_out, _ = run_text("lookup", path, "snake_core_init")
        self.assertEqual(rc, 0)
        mcore = re.search(r"func (\d+)", lookup_out)
        self.assertIsNotNone(mcore, lookup_out)
        self.assertIn(f"call {mcore.group(1)}", one)
        rc, _, err = run_text("disassemble", path, "--func", "99999")
        self.assertEqual(rc, 1)

    def test_recode_roundtrip_and_canonical(self):
        with tempfile.TemporaryDirectory() as tmp:
            for path in self.corpus_files()[:5]:
                with self.subTest(file=path.name):
                    out_path = Path(tmp) / ("canon-" + path.name)
                    rc, out, err = run_text("recode", path, "-o", out_path)
                    self.assertEqual(rc, 0, out + err)
                    self.assertTrue(out_path.exists())
                    # canonical output validates and is smaller for padded-LEB inputs
                    rc, out, err = run_text("validate", out_path)
                    self.assertEqual(rc, 0, out + err)
                    self.assertLessEqual(out_path.stat().st_size, path.stat().st_size)
                    # idempotent: recode --check passes on the canonical output
                    rc, out, _ = run_text("recode", "--check", out_path)
                    self.assertEqual(rc, 0, out)
                    self.assertIn("canonical", out)
                    # same disassembly before and after recoding
                    _, wat_in, _ = run_text("disassemble", path)
                    _, wat_out, _ = run_text("disassemble", out_path)
                    self.assertEqual(wat_in, wat_out)
                    # recoding the canonical file again is byte-identical
                    again = Path(tmp) / ("again-" + path.name)
                    rc, out, _ = run_text("recode", out_path, "-o", again)
                    self.assertEqual(rc, 0)
                    self.assertEqual(again.read_bytes(), out_path.read_bytes())

    def test_recode_check_reports_padded_input(self):
        path = next(p for p in self.corpus_files() if p.name == "snake.wasm")
        rc, out, _ = run_text("recode", "--check", path)
        self.assertEqual(rc, 1)
        self.assertIn("not canonical", out)
        self.assertIn("first difference at offset", out)

    def test_extract_custom_section(self):
        path = next(p for p in self.corpus_files() if p.name == "snake.wasm")
        with tempfile.TemporaryDirectory() as tmp:
            out_path = Path(tmp) / "producers.bin"
            rc, out, err = run_text("notes", path, "--extract", "producers", "-o", out_path)
            self.assertEqual(rc, 0, out + err)
            payload = out_path.read_bytes()
            self.assertGreater(len(payload), 10)
            self.assertIn(b"clang", payload)
            rc, _, err = run_text("notes", path, "--extract", "nope")
            self.assertEqual(rc, 1)
            self.assertIn("no custom section", err)


def independent_counts(data):
    """Independent section walker returning (types, defined functions)."""
    pos = 8
    types = funcs = 0

    def rd_u32(p):
        r = 0
        s = 0
        while True:
            b = data[p]
            p += 1
            r |= (b & 0x7F) << s
            if not b & 0x80:
                return r, p
            s += 7

    while pos < len(data):
        sid = data[pos]
        pos += 1
        size, pos = rd_u32(pos)
        end = pos + size
        if sid == 1:
            types, _ = rd_u32(pos)
        elif sid == 3:
            funcs, _ = rd_u32(pos)
        pos = end
    return types, funcs


class TestFeatureCoverage(unittest.TestCase):
    """Synthetic modules exercising the decoded instruction set and validator."""

    def test_synthetic_modules_validate(self):
        items = {
            "add": ADD_MODULE,
            "kitchen": KITCHEN,
            "reference": REF_MODULE,
            "memory_bulk": MEM_MODULE,
        }
        node = node_validate_many(items)
        with tempfile.TemporaryDirectory() as tmp:
            for nm, data in items.items():
                with self.subTest(module=nm):
                    r, path = validate_bytes(data, tmp, nm + ".wasm")
                    self.assertEqual(r.returncode, 0, f"{nm}: {r.stdout.decode()} {r.stderr.decode()}")
                    if node is not None:
                        self.assertEqual(node[nm], True, f"node disagrees on {nm}")

    def test_kitchen_sink_details(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "kitchen.wasm"
            path.write_bytes(KITCHEN)
            rc, out, err = run_text("inspect", path)
            self.assertEqual(rc, 0, err)
            self.assertIn("imports:       3", out)
            self.assertIn("functions:     8 defined (+1 imported, 9 total)", out)
            self.assertIn("tables:        2", out)
            self.assertIn("memories:      1", out)
            rc, out, _ = run_text("imports", path)
            self.assertIn('func "env"."log" (type 1)', out)
            self.assertIn('global "env"."g" i32', out)
            self.assertIn('table "env"."tbl" funcref min=1 max=1', out)
            rc, out, _ = run_text("exports", path)
            self.assertIn('func "add" -> func 1', out)
            rc, out, _ = run_text("names", path)
            self.assertIn("module name: kitchen", out)
            self.assertIn("func 1: add", out)
            self.assertIn("func 1 local 0: x", out)
            self.assertIn("func 1 local 1: acc", out)
            rc, out, _ = run_text("disassemble", path)
            for needle in ("i32.trunc_sat_f32_s", "i32.trunc_sat_f64_s", "i32.extend8_s", "br_table", "select",
                           "call_indirect", "table.grow", "table.size", "table.fill", "v128.and", "v128.not",
                           "v128.const i8x16", "i8x16.shuffle", "i8x16.extract_lane_s",
                           "memory.init", "data.drop", "table.init", "elem.drop", "memory.copy", "memory.fill",
                           "ref.null func", "ref.func 1", "if (result i32)", "block (type 2) (param i32) (result i32 i32)"):
                self.assertIn(needle, out, f"disassembly missing {needle}")
            rc, out, _ = run_text("lookup", path, "add")
            self.assertIn("func 1", out)
            self.assertIn("(param i32 i32) (result i32)", out)
            rc, out, _ = run_text("stats", path)
            self.assertIn("v128", out.lower())

    def test_kitchen_sink_recode_is_identical(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "kitchen.wasm"
            path.write_bytes(KITCHEN)
            rc, out, _ = run_text("recode", "--check", path)
            self.assertEqual(rc, 0, out)
            self.assertIn("canonical (identical recode", out)

    def test_reference_types_module(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "ref.wasm"
            path.write_bytes(REF_MODULE)
            rc, out, err = run_text("validate", path)
            self.assertEqual(rc, 0, err)
            rc, out, _ = run_text("disassemble", path)
            self.assertIn("externref", out)
            self.assertIn("ref.null extern", out)

    def test_bulk_memory_module(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bulk.wasm"
            path.write_bytes(MEM_MODULE)
            rc, out, err = run_text("validate", path)
            self.assertEqual(rc, 0, err)
            rc, out, _ = run_text("disassemble", path)
            self.assertIn("memory.init 0", out)

    def test_empty_module(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "empty.wasm"
            path.write_bytes(MAGIC)
            rc, out, err = run_text("validate", path)
            self.assertEqual(rc, 0, err)
            self.assertIn("valid WebAssembly module", out)
            rc, out, _ = run_text("inspect", path)
            self.assertIn("types:         0", out)
            rc, out, _ = run_text("recode", "--check", path)
            self.assertEqual(rc, 0)

    def test_various_valid_modules(self):
        cases = {
            "multi_value_function": module(
                type_sec([([I32], [I32, I64])]),
                func_sec([0]),
                code_sec([body([], lget(0) + i64(5) + END)]),
            ),
            "loop_with_params": module(
                type_sec([([], []), ([I32], [I32])]),
                func_sec([1]),
                code_sec([body([], i32(3) + loop(uleb(1)) + END + END)]),
            ),
            "global_init_extended_const": module(
                type_sec([([], [])]),
                func_sec([0]),
                global_sec([(I32, False, i32(1) + i32(2) + b"\x6a" + END)]),
                code_sec([body([], END)]),
            ),
            "global_init_earlier_global": module(
                type_sec([([], [])]),
                func_sec([0]),
                global_sec([(I32, False, i32(1) + END), (I32, False, gget(0) + END)]),
                code_sec([body([], END)]),
            ),
            "unreachable_polymorphism": module(
                type_sec([([], [I32])]),
                func_sec([0]),
                code_sec([body([], b"\x00" + END)]),
            ),
            "br_from_unreachable": module(
                type_sec([([], [I32])]),
                func_sec([0]),
                code_sec([body([], b"\x00" + b"\x0c\x00" + END)]),
            ),
            "select_typed": module(
                type_sec([([I64], [I64])]),
                func_sec([0]),
                code_sec([body([], lget(0) + i64(1) + i32(0) + b"\x1c\x01" + bytes([I64]) + END)]),
            ),
            "start_section": module(
                type_sec([([], [])]),
                func_sec([0]),
                sec(8, uleb(0)),
                code_sec([body([], END)]),
            ),
            "global_get_imported_init": module(
                type_sec([([], [])]),
                import_sec([import_global("env", "base", I32, False)]),
                func_sec([0]),
                global_sec([(I32, False, gget(0) + END)]),
                export_sec([("g", KIND_GLOBAL, 1)]),
                code_sec([body([], END)]),
            ),
            "ref_func_declared_by_export": module(
                type_sec([([], [FUNCREF])]),
                func_sec([0]),
                export_sec([("maker", KIND_FUNC, 0)]),
                code_sec([body([], b"\xd2\x00" + END)]),
            ),
            "br_to_loop_label": module(
                type_sec([([], [])]),
                func_sec([0]),
                code_sec([body([], loop() + i32(0) + b"\x0d\x00" + END + END)]),
            ),
            "memory_size_grow": module(
                type_sec([([], [I32])]),
                func_sec([0]),
                memory_sec([(1, None)]),
                code_sec([body([], b"\x3f\x00" + i32(1) + b"\x40\x00" + b"\x6a" + END)]),
            ),
            "local_tee_and_globals": module(
                type_sec([([], [I32])]),
                func_sec([0]),
                global_sec([(I32, True, i32(1) + END)]),
                code_sec([body([(1, I32)], i32(0) + ltee(0) + gset(0) + gget(0) + END)]),
            ),
            "multiple_results_block": module(
                type_sec([([], [I32, I64]), ([], [I32])]),
                func_sec([0, 1]),
                code_sec([
                    body([], i32(1) + i64(2) + END),
                    body([], block(b"\x40") + i32(3) + DROP + END + i32(4) + END),
                ]),
            ),
        }
        node = node_validate_many(cases)
        with tempfile.TemporaryDirectory() as tmp:
            for nm, data in cases.items():
                with self.subTest(case=nm):
                    r, path = validate_bytes(data, tmp, nm + ".wasm")
                    self.assertEqual(r.returncode, 0, f"{nm}: {r.stdout.decode()} {r.stderr.decode()}")
                    if node is not None:
                        self.assertEqual(node[nm], True, f"node says {nm} invalid")
                    # recode round-trip
                    out_path = Path(tmp) / (nm + "-canon.wasm")
                    rc, out, err = run_text("recode", path, "-o", out_path)
                    self.assertEqual(rc, 0, out + err)
                    rc, out, _ = run_text("recode", "--check", out_path)
                    self.assertEqual(rc, 0, out)


class TestMalformed(unittest.TestCase):
    """Binary-level malformed inputs: each must fail with file:section:offset."""

    def cases(self):
        good_type = type_sec([([], [])])
        good_func = func_sec([0])
        good_body = code_sec([body([], END)])
        cases = [
            ("bad_magic", b"\x00asx\x01\x00\x00\x00", "magic"),
            ("short_file", b"\x00asm", "unexpected end"),
            ("bad_version", b"\x00asm\x02\x00\x00\x00", "unknown binary version"),
            ("bad_section_id", MAGIC + b"\x0d\x00", "malformed section id"),
            ("duplicate_section", module(good_type, good_type), "duplicate type section"),
            ("out_of_order", module(good_func, good_type, good_body), "out of order"),
            ("leb_too_long", MAGIC + b"\x01\x80\x80\x80\x80\x80\x00", "integer representation too long"),
            ("leb_too_large", MAGIC + b"\x01\x80\x80\x80\x80\x10", "integer too large"),
            ("truncated_section", module(good_type, good_func)[:-1], "unexpected end"),
            ("section_size_mismatch", MAGIC + b"\x01" + uleb(5) + b"\x01\x60\x00\x00\x00", "section size mismatch"),
            ("trailing_garbage", module(good_type) + b"\x00", "unexpected end"),
            ("function_code_mismatch", module(good_type, func_sec([0, 0]), good_body),
             "inconsistent lengths"),
            ("datacount_mismatch", module(good_type, func_sec([0]), sec(12, uleb(2)), good_body, data_sec([])),
             "inconsistent lengths"),
            ("bad_value_type", module(sec(1, vec([b"\x60\x01\x55\x00"]))), "malformed value type"),
            ("bad_functype_form", MAGIC + sec(1, b"\x01\x61\x00\x00"), "malformed function type"),
            ("bad_utf8_export", module(type_sec([([], [])]), func_sec([0]), export_sec([("x", KIND_FUNC, 0)]),
                                       code_sec([body([], END)]))
             .replace(b"\x01\x01x", b"\x01\x02\xff\xfe"), "malformed UTF-8"),
            ("bad_export_kind", module(type_sec([([], [])]), func_sec([0]),
                                       sec(7, vec([name("a") + b"\x07\x00"])), code_sec([body([], END)])),
             "malformed export kind"),
            ("bad_import_kind", module(type_sec([([], [])]), sec(2, vec([name("m") + name("n") + b"\x09\x00"]))),
             "malformed import kind"),
            ("bad_limits_flags", module(sec(5, vec([b"\x07\x01"]))), "malformed limits flags"),
            ("bad_mutability", module(global_sec([]).replace(b"\x01", b"\x01")) if False else
             module(sec(6, vec([bytes([I32]) + b"\x02" + i32(0) + END]))), "malformed mutability"),
            ("bad_element_flags", module(sec(9, vec([uleb(9)]))), "element segment flags"),
            ("bad_data_flags", module(sec(11, vec([uleb(8)]))), "data segment flags"),
            ("element_kind_byte", module(sec(9, vec([b"\x01\x01\x00"]))), "malformed element kind"),
            ("illegal_opcode", module(type_sec([([], [])]), func_sec([0]), code_sec([body([], b"\xff\x0b")])),
             "illegal opcode"),
            ("illegal_fc_subop", module(type_sec([([], [])]), func_sec([0]),
                                        code_sec([body([], b"\xfc\x20\x0b")])), "illegal opcode 0xfc"),
            ("atomics_unsupported", module(type_sec([([], [])]), func_sec([0]),
                                           code_sec([body([], b"\xfe\x00\x0b")])), "not supported"),
            ("missing_end", module(type_sec([([], [])]), func_sec([0]),
                                   code_sec([body([], i32(1) + DROP)])), "unexpected end"),
            ("junk_after_end", module(type_sec([([], [])]), func_sec([0]),
                                      code_sec([body([], END + b"\x01")])), "unexpected content after function end"),
            ("too_many_locals", module(type_sec([([], [])]), func_sec([0]),
                                       sec(10, vec([uleb(len(body([(60000, I32)], END))) +
                                                    body([(60000, I32)], END)]))), "too many locals"),
            ("bad_block_type", module(type_sec([([], [])]), func_sec([0]),
                                      code_sec([body([], b"\x02\x55\x0b\x0b")])), "malformed block type"),
            ("truncated_body", module(type_sec([([], [])]), func_sec([0]),
                                      sec(10, b"\x01\x05\x00\x41")), "unexpected end"),
            ("bad_float_bytes", module(type_sec([([], [F32])]), func_sec([0]),
                                       code_sec([body([], b"\x43\x00\x00\x0b")])), "unexpected end"),
            ("typed_select_arity", module(type_sec([([], [])]), func_sec([0]),
                                          code_sec([body([], b"\x1c\x00\x0b")])), "invalid result arity"),
            ("name_section_is_tolerated_not_fatal", module(
                type_sec([([], [])]), func_sec([0]), code_sec([body([], END)]),
                custom_sec("name", b"\x01\x05\xff")), None),
        ]
        return cases

    def test_malformed_cases(self):
        cases = self.cases()
        node = node_validate_many({nm: data for nm, data, expect in cases if expect is not None})
        with tempfile.TemporaryDirectory() as tmp:
            for nm, data, expect in cases:
                if expect is None:
                    continue
                with self.subTest(case=nm):
                    r, path = validate_bytes(data, tmp, nm + ".wasm")
                    self.assertEqual(r.returncode, 1, f"{nm} unexpectedly passed: {r.stdout.decode()}")
                    err = r.stderr.decode()
                    self.assertIn(f"{path}:", err)
                    self.assertRegex(err, rf"{path}:[a-z]+:\d+: ")
                    self.assertIn(expect, err, f"{nm} diagnostic missing '{expect}': {err}")
                    if node is not None:
                        self.assertFalse(node[nm], f"node disagrees: {nm} should be invalid")

    def test_malformed_name_section_is_not_fatal(self):
        data = module(
            type_sec([([], [])]), func_sec([0]), code_sec([body([], END)]),
            custom_sec("name", b"\x01\x05\xff"),
        )
        with tempfile.TemporaryDirectory() as tmp:
            r, path = validate_bytes(data, tmp, "badname.wasm")
            self.assertEqual(r.returncode, 0, r.stderr.decode())
            rc, out, _ = run_text("names", path)
            self.assertEqual(rc, 0)
            self.assertIn("malformed", out)

    def test_truncation_sweep_never_accepts_invalid_prefix(self):
        """Cutting the kitchen-sink module at a non-section boundary must fail."""
        data = KITCHEN
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "cut.wasm"
            for cut in (0, 1, 3, 7, 4, 12, 20, len(data) - 1, len(data) - 7, len(data) // 2):
                if cut in (0, 1, 3, 7, 4):
                    expect_fail = True
                else:
                    expect_fail = True
                path.write_bytes(data[:cut])
                r = run("validate", path)
                if expect_fail:
                    self.assertEqual(r.returncode, 1, f"cut at {cut} unexpectedly valid")

    def test_mutated_bytes_agree_with_node(self):
        """Flip single bytes across a valid module; our verdict must match node."""
        base = ADD_MODULE
        variants = {}
        for pos in range(8, len(base)):
            for bit in (0x01, 0x80):
                data = bytearray(base)
                data[pos] ^= bit
                variants[f"m{pos}_{bit:x}"] = bytes(data)
        node = node_validate_many(variants)
        if node is None:
            self.skipTest("node unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "mut.wasm"
            for nm, data in variants.items():
                path.write_bytes(data)
                r = run("validate", path)
                ours = r.returncode == 0
                self.assertEqual(ours, node[nm], f"disagreement with node on {nm}: ours={ours} node={node[nm]}")


class TestInvalid(unittest.TestCase):
    """Validation (type-checking) failures on well-formed binaries."""

    def cases(self):
        def mod(types, bodies, funcs=None, exports=None, extra=()):
            sections = [type_sec(types)]
            sections.append(func_sec(funcs if funcs is not None else list(range(len(bodies)))))
            if exports:
                sections.append(export_sec(exports))
            sections.extend(extra)
            sections.append(code_sec(bodies))
            return module(*sections)

        void = ([], [])
        cases = [
            ("type_mismatch_add", mod([([I32, F32], [I32])], [body([], lget(0) + lget(1) + b"\x6a" + END)]),
             "type mismatch"),
            ("result_mismatch", mod([([], [I32])], [body([], f32(1.0) + END)]), "type mismatch"),
            ("missing_result", mod([([], [I32])], [body([], END)]), "type mismatch"),
            ("leftover_values", mod([void], [body([], i32(1) + END)]), "left on the stack"),
            ("stack_underflow", mod([([], [I32])], [body([], b"\x6a" + END)]), "type mismatch"),
            ("unknown_local", mod([void], [body([], lget(5) + DROP + END)]), "unknown local"),
            ("unknown_global", mod([void], [body([], gget(3) + DROP + END)]), "unknown global"),
            ("unknown_function", mod([void], [body([], call(9) + END)]), "unknown function"),
            ("unknown_label", mod([void], [body([], b"\x0c\x05" + END)]), "unknown label"),
            ("unknown_type_in_call_indirect", module(
                type_sec([void]), func_sec([0]), table_sec([(FUNCREF, 1, None)]),
                code_sec([body([], i32(0) + call_indirect(7, 0) + END)])), "unknown type"),
            ("call_indirect_without_table", mod([void], [body([], i32(0) + call_indirect(0, 0) + END)]),
             "unknown table"),
            ("call_indirect_non_funcref_table", module(
                type_sec([void]), func_sec([0]), table_sec([(EXTERNREF, 1, None)]),
                code_sec([body([], i32(0) + call_indirect(0, 0) + END)])), "not of type funcref"),
            ("load_without_memory", mod([([], [I32])], [body([], i32(0) + b"\x28\x02\x00" + END)]),
             "no memory declared"),
            ("store_without_memory", mod([void], [body([], i32(0) + i32(0) + b"\x36\x02\x00" + END)]),
             "no memory declared"),
            ("alignment_too_large", module(
                type_sec([([], [I32])]), func_sec([0]), memory_sec([(1, None)]),
                code_sec([body([], i32(0) + b"\x28\x03\x00" + END)])), "alignment must not be larger"),
            ("global_set_immutable", module(
                type_sec([void]), func_sec([0]),
                global_sec([(I32, False, i32(1) + END)]),
                code_sec([body([], i32(2) + gset(0) + END)])), "immutable"),
            ("select_mismatch", mod([([], [I32])], [body([], i32(0) + i32(1) + f32(2.0) + b"\x1b" + END)]),
             "select"),
            ("if_without_else", mod([([], [I32])], [body([], i32(1) + if_(b"\x7f") + i32(2) + END + END)]),
             "if without else"),
            ("branch_type_mismatch", mod([void], [body([], block(b"\x7f") + i64(1) + b"\x0c\x00" + END + DROP + END)]),
             "type mismatch"),
            ("br_if_type_mismatch", mod([void], [body([], block(b"\x7f") + i32(0) + i64(1) + b"\x0d\x00" + END + DROP + END)]),
             "type mismatch"),
            ("br_table_arity_mismatch", mod([void], [body([], block(b"\x7f") + i32(0) + block()
                                                               + i32(0) + i32(1) + b"\x0e\x01\x01\x00" + END + END
                                                               + DROP + END)]),
             "br_table"),
            ("typed_select_mismatch", mod([([], [I32])], [body([], i64(1) + i32(2) + i32(0) + b"\x1c\x01" + bytes([I32]) + END)]),
             "type mismatch"),
            ("ref_func_undeclared", module(
                type_sec([([], [FUNCREF])]), func_sec([0]),
                code_sec([body([], b"\xd2\x00" + END)])), "undeclared function reference"),
            ("data_count_required", module(
                type_sec([void]), func_sec([0]), memory_sec([(1, None)]),
                code_sec([body([], i32(0) + i32(0) + i32(1) + b"\xfc\x09\x00" + END)])), "data count section required"),
            ("unknown_data_index", module(
                type_sec([void]), func_sec([0]), memory_sec([(1, None)]), sec(12, uleb(0)),
                code_sec([body([], i32(0) + i32(0) + i32(1) + b"\xfc\x09\x00" + END)]), data_sec([])),
             "unknown data segment"),
            ("duplicate_export_name", module(
                type_sec([([], [])]), func_sec([0]), export_sec([("f", KIND_FUNC, 0), ("f", KIND_FUNC, 0)]),
                code_sec([body([], END)])), "duplicate export name"),
            ("export_unknown_func", module(
                type_sec([([], [])]), func_sec([0]), export_sec([("f", KIND_FUNC, 4)]),
                code_sec([body([], END)])), "unknown function"),
            ("bad_start_signature", module(
                type_sec([([I32], [])]), func_sec([0]), sec(8, uleb(0)), code_sec([body([], END)])),
             "start function must have type"),
            ("unknown_start_function", module(
                type_sec([([], [])]), func_sec([0]), sec(8, uleb(3)), code_sec([body([], END)])),
             "unknown start function"),
            ("memory_too_large", module(type_sec([void]), func_sec([0]), memory_sec([(70000, None)]),
                                        code_sec([body([], END)])), "at most 65536 pages"),
            ("memory_min_gt_max", module(type_sec([void]), func_sec([0]), memory_sec([(4, 2)]),
                                         code_sec([body([], END)])), "minimum must not be greater"),
            ("global_init_non_const", module(
                type_sec([void]), func_sec([0]),
                global_sec([(I32, False, i32(1) + i32(2) + b"\x6c" + i32(3) + b"\x6b" + i32(4) + b"\x6a" + i32(5)
                             + b"\x6b" + i32(6) + b"\x6a" + i32(7) + b"\x6d" + END)]),
                code_sec([body([], END)])), "constant expression required"),
            ("global_init_type_mismatch", module(
                type_sec([void]), func_sec([0]),
                global_sec([(I32, False, i64(1) + END)]),
                code_sec([body([], END)])), "type mismatch"),
            ("global_init_self_reference", module(
                type_sec([void]), func_sec([0]),
                global_sec([(I32, False, i32(1) + END), (I32, False, gget(1) + END)]),
                code_sec([body([], END)])), "unknown global"),
            ("global_init_mutable_global", module(
                type_sec([void]), func_sec([0]),
                global_sec([(I32, True, i32(1) + END), (I32, False, gget(0) + END)]),
                code_sec([body([], END)])), "mutable global"),
            ("element_unknown_function", module(
                type_sec([void]), func_sec([0]), table_sec([(FUNCREF, 1, None)]),
                elem_sec([("active", i32(0) + END, [5])]), code_sec([body([], END)])), "unknown function"),
            ("element_type_mismatch", module(
                type_sec([void]), func_sec([0]), table_sec([(EXTERNREF, 1, None)]),
                elem_sec([("active", i32(0) + END, [0])]), code_sec([body([], END)])), "type mismatch"),
            ("data_unknown_memory", module(
                type_sec([void]), func_sec([0]),
                code_sec([body([], END)]), data_sec([("active_mem", 2, i32(0) + END, b"x")])), "unknown memory"),
            ("unknown_block_type", mod([void], [body([], block(uleb(9)) + END + END)]), "unknown type"),
            ("unreachable_outside_block", module(type_sec([void]), func_sec([0]),
                                                 code_sec([body([], END + END)])), "unexpected content after function end"),
            ("table_init_type_mismatch", module(
                type_sec([void]), func_sec([0]), table_sec([(EXTERNREF, 1, None)]),
                sec(9, vec([b"\x01\x00" + vec([uleb(0)])])),
                code_sec([body([], i32(0) + i32(0) + i32(0) + b"\xfc\x0c\x00\x00" + END)])), "type mismatch"),
        ]
        return cases

    def test_invalid_cases(self):
        cases = self.cases()
        node = node_validate_many({nm: data for nm, data, _ in cases})
        with tempfile.TemporaryDirectory() as tmp:
            for nm, data, expect in cases:
                with self.subTest(case=nm):
                    r, path = validate_bytes(data, tmp, nm + ".wasm")
                    self.assertEqual(r.returncode, 1, f"{nm} unexpectedly passed: {r.stdout.decode()}")
                    err = r.stderr.decode()
                    self.assertRegex(err, rf"{path}:[a-z]+:\d+: ")
                    self.assertIn("invalid", err)
                    self.assertIn(expect, err, f"{nm} missing '{expect}': {err}")
                    if node is not None:
                        self.assertFalse(node[nm], f"node disagrees: {nm}")

    def test_json_diagnostics_shape(self):
        data = dict((nm, d) for nm, d, _ in self.cases())["type_mismatch_add"]
        with tempfile.TemporaryDirectory() as tmp:
            r, path = validate_bytes(data, tmp, "badjson.wasm", extra=("--json",))
            self.assertEqual(r.returncode, 1)
            doc = json.loads(r.stdout.decode())
            self.assertFalse(doc["valid"])
            self.assertEqual(doc["kind"], "invalid")
            self.assertEqual(doc["section"], "code")
            self.assertGreater(doc["offset"], 0)
            self.assertIn("type mismatch", doc["message"])
            self.assertEqual(doc["function"], 0)
            self.assertEqual(doc["file"], str(path))

    def test_json_diagnostics_for_malformed(self):
        with tempfile.TemporaryDirectory() as tmp:
            r, path = validate_bytes(b"\x00asx\x01\x00\x00\x00", tmp, "magic.wasm", extra=("--json",))
            self.assertEqual(r.returncode, 1)
            doc = json.loads(r.stdout.decode())
            self.assertFalse(doc["valid"])
            self.assertEqual(doc["kind"], "malformed")
            self.assertIn("magic", doc["message"])
            self.assertIsNone(doc["function"])

    def test_valid_json_has_summary(self):
        with tempfile.TemporaryDirectory() as tmp:
            r, path = validate_bytes(KITCHEN, tmp, "kitchen.wasm", extra=("--json",))
            self.assertEqual(r.returncode, 0)
            doc = json.loads(r.stdout.decode())
            self.assertTrue(doc["valid"])
            self.assertEqual(doc["errors"], [])
            self.assertEqual(doc["summary"]["functions"], 9)
            self.assertEqual(doc["summary"]["imports"], 3)
            self.assertEqual(doc["summary"]["memories"], 1)


class TestEmbedExample(unittest.TestCase):
    def test_embed_example_builds_and_runs(self):
        cplus = os.environ.get("CPLUS") or str(Path.home() / ".capy/work/cplus-sdk-0.4.0/bin/c+")
        if not Path(cplus).exists():
            self.skipTest("C+ compiler not available")
        if not (CORPUS / "snake.wasm").exists():
            self.skipTest("corpus missing")
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "cwasm-embed"
            r = subprocess.run(
                [cplus, str(PROJECT / "examples" / "embed.cp"), "--release", "--default", "--no-werror",
                 "--sanitize=none", "-I", str(PROJECT / "src"), "-o", str(out)],
                capture_output=True, text=True, cwd=str(PROJECT),
            )
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r2 = subprocess.run([str(out), str(CORPUS / "snake.wasm")], capture_output=True, text=True)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            # Counts track the snake binary as it is rebuilt; compare the
            # embedded library's report against the CLI's own summary.
            rc, out_json, _ = run_text("validate", "--json", CORPUS / "snake.wasm")
            self.assertEqual(rc, 0)
            summary = json.loads(out_json)["summary"]
            m = re.search(r"is valid \((\d+) functions, (\d+) exports\)", r2.stdout)
            self.assertIsNotNone(m, r2.stdout)
            self.assertEqual(int(m.group(1)), summary["functions"])
            self.assertEqual(int(m.group(2)), summary["exports"])
            self.assertRegex(r2.stdout, r"function 0: \S+")
            self.assertNotIn("function 0: <unnamed>", r2.stdout)


class TestClangCrossCheck(unittest.TestCase):
    """Compile a C file to wasm32 with clang and validate the real output."""

    def test_clang_wasm32(self):
        clang = shutil.which("clang")
        if not clang:
            self.skipTest("clang not available")
        probe = subprocess.run([clang, "--print-targets"], capture_output=True, text=True)
        if "wasm32" not in probe.stdout:
            self.skipTest("clang has no wasm32 backend")
        src = (
            "static int add(int a, int b) { return a + b; }\n"
            "int fib(int n) { int a = 0, b = 1; for (int i = 0; i < n; i++) { int t = a + b; a = b; b = t; } return a; }\n"
            "int sum(const int *arr, int n) { int s = 0; for (int i = 0; i < n; i++) s += arr[i] * add(i, 1); return s; }\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            cfile = Path(tmp) / "t.c"
            wfile = Path(tmp) / "t.wasm"
            cfile.write_text(src)
            r = subprocess.run(
                [clang, "--target=wasm32", "-O2", "-nostdlib", "-Wl,--no-entry", "-Wl,--export-all",
                 "-o", str(wfile), str(cfile)],
                capture_output=True, text=True,
            )
            if r.returncode != 0:
                self.skipTest("clang cannot link wasm32: " + r.stderr.strip()[:120])
            rc, out, err = run_text("validate", wfile)
            self.assertEqual(rc, 0, out + err)
            self.assertIn("valid WebAssembly module", out)
            rc, out, _ = run_text("exports", wfile)
            self.assertIn('func "fib"', out)
            rc, out, _ = run_text("recode", "--check", wfile)
            self.assertEqual(rc, 0, out)
            # node agrees
            node = node_validate_many({"t": wfile.read_bytes()})
            if node is not None:
                self.assertTrue(node["t"])


if __name__ == "__main__":
    unittest.main()
