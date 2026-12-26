#!/usr/bin/env python3
"""End-to-end tests for celf — ELF64 reader, writer and inspection utilities.

Covers unit-level checks (header fields decoded independently in Python),
integration (writer -> reader round-trips, patching), end-to-end CLI runs on a
real Linux CI-built ELF binary shipped in fixtures/, and negative/malformed
inputs.  Zero network access.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "celf"
BIN = PROJECT / "bin" / "celf"
FIXTURE = Path(__file__).resolve().parent / "fixtures" / "uq-linux-x86_64"
LAUNCHER = ""


def setUpModule():
    global LAUNCHER
    env = os.environ.copy()
    if not BIN.exists():
        subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=PROJECT, check=True, env=env)
    LAUNCHER = str(BIN)


def run(*args, timeout=30):
    return subprocess.run([LAUNCHER, *[str(a) for a in args]], capture_output=True, text=True, timeout=timeout)


def make_exec(tmp, arch="x86_64", message=None, name="prog"):
    out = Path(tmp) / f"{name}-{arch}"
    args = ["write", "exec", "--arch", arch, "-o", str(out)]
    if message is not None:
        args += ["--message", message]
    r = run(*args)
    assert r.returncode == 0, r.stderr
    return out


def make_obj(tmp, arch="x86_64", name="obj"):
    out = Path(tmp) / f"{name}-{arch}.o"
    r = run("write", "obj", "--arch", arch, "-o", str(out))
    assert r.returncode == 0, r.stderr
    return out


def elf_header_fields(path):
    """Independent little-endian ELF64 header reader used to cross-check celf."""
    data = Path(path).read_bytes()
    fields = struct.unpack_from("<16sHHIQQQIHHHHHH", data, 0)
    return {
        "ident": fields[0],
        "e_type": fields[1],
        "e_machine": fields[2],
        "e_version": fields[3],
        "e_entry": fields[4],
        "e_phoff": fields[5],
        "e_shoff": fields[6],
        "e_flags": fields[7],
        "e_ehsize": fields[8],
        "e_phentsize": fields[9],
        "e_phnum": fields[10],
        "e_shentsize": fields[11],
        "e_shnum": fields[12],
        "e_shstrndx": fields[13],
    }


def elf_sections(path):
    """Independent section header reader returning dicts keyed by name."""
    data = Path(path).read_bytes()
    h = elf_header_fields(path)
    shdrs = []
    for i in range(h["e_shnum"]):
        off = h["e_shoff"] + i * 64
        f = struct.unpack_from("<IIQQQQIIQQ", data, off)
        shdrs.append(
            {
                "name_off": f[0],
                "type": f[1],
                "flags": f[2],
                "addr": f[3],
                "offset": f[4],
                "size": f[5],
                "link": f[6],
                "info": f[7],
                "align": f[8],
                "entsize": f[9],
            }
        )
    strtab = shdrs[h["e_shstrndx"]]
    sdata = data[strtab["offset"] : strtab["offset"] + strtab["size"]]
    out = {}
    for s in shdrs:
        end = sdata.find(b"\0", s["name_off"])
        name = sdata[s["name_off"] : end].decode() if s["name_off"] < len(sdata) else ""
        s["name"] = name
        out[name] = s
    return out


class CelfCliTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="celf-test-")
        self.addCleanup(shutil.rmtree, self.tmp, True)

    # ---- basic CLI surface ------------------------------------------------

    def test_help_lists_commands_and_exits_zero(self):
        r = run("--help")
        self.assertEqual(r.returncode, 0)
        for word in ["header", "sections", "segments", "symbols", "relocs", "dynamic",
                     "notes", "strings", "dump", "check", "lookup", "write", "patch", "--selftest"]:
            self.assertIn(word, r.stdout)

    def test_version(self):
        r = run("--version")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "celf 1.0.0")

    def test_selftest_passes_all_checks(self):
        r = run("--selftest")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"celf selftest: (\d+)/\1 checks passed")
        passed, total = map(int, __import__("re").search(r"(\d+)/(\d+) checks", r.stdout).groups())
        self.assertGreaterEqual(total, 15)
        self.assertEqual(passed, total)

    def test_unknown_command_is_usage_error(self):
        r = run("frobnicate", str(FIXTURE))
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown command", r.stderr)

    def test_missing_file_argument_is_usage_error(self):
        r = run("header")
        self.assertEqual(r.returncode, 2)

    def test_no_arguments_prints_usage_to_stderr(self):
        r = run()
        self.assertEqual(r.returncode, 2)
        self.assertIn("usage: celf", r.stderr)

    # ---- writer: x86-64 executable ---------------------------------------

    def test_write_exec_x86_64_header_and_sections(self):
        prog = make_exec(self.tmp, "x86_64")
        h = elf_header_fields(prog)
        self.assertEqual(h["ident"][:4], b"\x7fELF")
        self.assertEqual(h["ident"][4], 2)  # ELFCLASS64
        self.assertEqual(h["ident"][5], 1)  # little endian
        self.assertEqual(h["e_type"], 2)  # ET_EXEC
        self.assertEqual(h["e_machine"], 62)  # EM_X86_64
        self.assertEqual(h["e_entry"], 0x401000)
        self.assertEqual(h["e_phnum"], 3)
        self.assertEqual(h["e_shnum"], 6)

        r = run("header", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("ELF64", r.stdout)
        self.assertIn("2's complement, little endian", r.stdout)
        self.assertIn("EXEC (Executable file)", r.stdout)
        self.assertIn("Advanced Micro Devices X86-64", r.stdout)
        self.assertIn("Entry point address:               0x401000", r.stdout)
        self.assertIn("Number of program headers:         3", r.stdout)
        self.assertIn("Number of section headers:         6", r.stdout)

        r = run("sections", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        for sec in [".text", ".rodata", ".symtab", ".strtab", ".shstrtab"]:
            self.assertIn(sec, r.stdout)
        self.assertIn("0000000000401000", r.stdout)  # .text address

        secs = elf_sections(prog)
        self.assertEqual(secs[".text"]["addr"], 0x401000)
        self.assertEqual(secs[".text"]["flags"], 0x6)  # ALLOC|EXEC
        self.assertEqual(secs[".rodata"]["flags"], 0x2)

    def test_write_exec_x86_64_segments_and_symbols(self):
        prog = make_exec(self.tmp, "x86_64")
        r = run("segments", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("LOAD", r.stdout)
        self.assertIn("GNU_STACK", r.stdout)
        self.assertIn("0x0000000000401000", r.stdout)
        self.assertEqual(r.stdout.count("LOAD"), 2)

        r = run("symbols", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("_start", r.stdout)
        self.assertIn("message", r.stdout)
        self.assertIn("contains 3 entries", r.stdout)
        self.assertIn("FUNC", r.stdout)
        self.assertIn("OBJECT", r.stdout)

    def test_x86_exec_machine_code_targets_the_message(self):
        msg = "celf machine-code check\n"
        prog = make_exec(self.tmp, "x86_64", message=msg)
        secs = elf_sections(prog)
        data = Path(prog).read_bytes()
        t = secs[".text"]
        text = data[t["offset"] : t["offset"] + t["size"]]
        # mov eax, 1 ; mov edi, 1 ; lea rsi, [rip+disp32] ; mov edx, len ;
        # syscall ; mov eax, 60 ; xor edi, edi ; syscall
        self.assertEqual(text[:11], bytes.fromhex("b801000000bf0100000048"))
        self.assertEqual(text[11:13], b"\x8d\x35")  # lea rsi, [rip+disp32]
        disp = struct.unpack_from("<i", text, 13)[0]
        next_ip = t["addr"] + 17
        target_vaddr = next_ip + disp
        ro = secs[".rodata"]
        self.assertEqual(target_vaddr, ro["addr"])  # displacement resolves to the message
        self.assertEqual(text[17], 0xBA)  # mov edx, len
        self.assertEqual(struct.unpack_from("<I", text, 18)[0], len(msg))
        self.assertEqual(text[22:24], bytes.fromhex("0f05"))
        self.assertEqual(data[ro["offset"] : ro["offset"] + ro["size"]], msg.encode())
        self.assertEqual(text[24:33], bytes.fromhex("b83c00000031ff0f05"))  # exit(0) syscall

    def test_strings_and_dump_on_generated_exec(self):
        msg = "hello from celf"
        prog = make_exec(self.tmp, "x86_64", message=msg + "\n")
        r = run("strings", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("hello from celf", r.stdout)
        self.assertIn("_start", r.stdout)

        r = run("dump", prog, "--section", ".rodata")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Contents of section .rodata:", r.stdout)
        self.assertIn("hello from celf.", r.stdout)  # non-printable newline shown as '.'

        r = run("dump", prog, "--section", ".text", "--offset", "0", "--length", "16", "--raw")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "b8 01 00 00 00 bf 01 00 00 00 48 8d 35 df f0 ff")

        secs = elf_sections(prog)
        raw = run("dump", prog, "--section", ".text", "--offset", "16", "--length", "8", "--raw").stdout.split()
        self.assertEqual(bytes(int(x, 16) for x in raw),
                         Path(prog).read_bytes()[secs[".text"]["offset"] + 16 : secs[".text"]["offset"] + 24])

    def test_check_reports_valid_on_generated_exec(self):
        prog = make_exec(self.tmp, "x86_64")
        r = run("check", prog)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("ok (ELF64, 6 sections, 3 segments", r.stdout)

    def test_info_summary_on_generated_exec(self):
        prog = make_exec(self.tmp, "x86_64")
        r = run("info", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("ELF64 little-endian", r.stdout)
        self.assertIn("EXEC", r.stdout)
        self.assertIn("entry:       0x401000", r.stdout)
        self.assertIn("sections:    6", r.stdout)

    def test_exec_has_no_relocs_dynamic_or_notes(self):
        prog = make_exec(self.tmp, "x86_64")
        self.assertEqual(run("relocs", prog).returncode, 1)
        self.assertEqual(run("dynamic", prog).returncode, 1)
        self.assertEqual(run("notes", prog).returncode, 1)

    # ---- writer: AArch64 executable --------------------------------------

    def test_write_exec_aarch64(self):
        prog = make_exec(self.tmp, "aarch64", message="hello arm\n")
        h = elf_header_fields(prog)
        self.assertEqual(h["e_machine"], 183)  # EM_AARCH64
        self.assertEqual(h["e_type"], 2)
        self.assertEqual(h["e_entry"], 0x401000)
        r = run("header", prog)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("AArch64", r.stdout)
        secs = elf_sections(prog)
        t = secs[".text"]
        data = Path(prog).read_bytes()
        text = data[t["offset"] : t["offset"] + t["size"]]
        # movz x0,#1 ; adr x1,msg ; movz x2,lo ; movk x2,hi ; movz x8,#64 ; svc ; movz x0,#0 ; movz x8,#93 ; svc
        self.assertEqual(struct.unpack_from("<I", text, 0)[0], 0xD2800020)
        adr = struct.unpack_from("<I", text, 4)[0]
        self.assertEqual(adr & 0xFF00001F, 0x10000001)  # ADR encoding, Rd = x1
        immlo = (adr >> 29) & 3
        immhi = (adr >> 5) & 0x7FFFF
        imm = (immhi << 2) | immlo
        if imm & (1 << 20):
            imm -= 1 << 21
        self.assertEqual(t["addr"] + 4 + imm, secs[".rodata"]["addr"])
        self.assertEqual(struct.unpack_from("<I", text, 20)[0], 0xD4000001)  # svc #0
        self.assertEqual(struct.unpack_from("<I", text, 32)[0], 0xD4000001)
        r = run("check", prog)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        r = run("strings", prog)
        self.assertIn("hello arm", r.stdout)

    # ---- writer: relocatable objects -------------------------------------

    def test_write_obj_x86_64_structure(self):
        obj = make_obj(self.tmp, "x86_64")
        h = elf_header_fields(obj)
        self.assertEqual(h["e_type"], 1)  # ET_REL
        self.assertEqual(h["e_machine"], 62)
        self.assertEqual(h["e_phnum"], 0)
        self.assertEqual(h["e_shnum"], 7)
        r = run("header", obj)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("REL (Relocatable file)", r.stdout)
        self.assertIn("Advanced Micro Devices X86-64", r.stdout)

        r = run("sections", obj)
        for sec in [".text", ".rodata", ".rela.text", ".symtab", ".strtab", ".shstrtab"]:
            self.assertIn(sec, r.stdout)
        r = run("symbols", obj)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("celf_hello", r.stdout)
        self.assertIn("greeting", r.stdout)
        self.assertIn("puts", r.stdout)
        self.assertIn("UND", r.stdout)  # puts is undefined
        self.assertIn("contains 6 entries", r.stdout)
        r = run("relocs", obj)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("R_X86_64_PC32", r.stdout)
        self.assertIn("R_X86_64_PLT32", r.stdout)
        self.assertIn("greeting", r.stdout)
        self.assertIn("puts", r.stdout)
        self.assertIn("contains 2 entries", r.stdout)
        self.assertIn("-4", r.stdout)
        r = run("check", obj)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("ok (ELF64, 7 sections, 0 segments", r.stdout)

    def test_write_obj_aarch64_relocations(self):
        obj = make_obj(self.tmp, "aarch64")
        r = run("relocs", obj)
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in ["R_AARCH64_ADR_PREL_PG_HI21", "R_AARCH64_ADD_ABS_LO12_NC", "R_AARCH64_CALL26"]:
            self.assertIn(name, r.stdout)
        self.assertIn("contains 3 entries", r.stdout)
        r = run("header", obj)
        self.assertIn("AArch64", r.stdout)
        r = run("check", obj)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_lookup_reads_symbol_fields(self):
        obj = make_obj(self.tmp, "x86_64")
        r = run("lookup", obj, "greeting")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("symbol:     greeting", r.stdout)
        self.assertIn("type:       OBJECT", r.stdout)
        self.assertIn("bind:       GLOBAL", r.stdout)
        self.assertIn("section:    2 (.rodata)", r.stdout)
        r = run("lookup", obj, "celf_hello")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("type:       FUNC", r.stdout)
        self.assertIn("size:       18", r.stdout)
        r = run("lookup", obj, "no_such_symbol")
        self.assertEqual(r.returncode, 1)
        self.assertIn("not found", r.stderr)

    def test_symbols_dyn_and_symtab_filters(self):
        obj = make_obj(self.tmp, "x86_64")
        r = run("symbols", obj, "--symtab")
        self.assertEqual(r.returncode, 0)
        self.assertIn("celf_hello", r.stdout)
        r = run("symbols", obj, "--dyn")
        self.assertEqual(r.returncode, 1)  # object has no .dynsym
        r = run("symbols", obj, "--bogus")
        self.assertEqual(r.returncode, 2)

    def test_obj_disassembles_with_system_objdump(self):
        if shutil.which("objdump") is None:
            self.skipTest("objdump not available")
        obj = make_obj(self.tmp, "x86_64")
        r = subprocess.run(["objdump", "-d", str(obj)], capture_output=True, text=True)
        # Apple's LLVM objdump does not always accept ELF on every host; only
        # assert when it produced disassembly for our file.
        if r.returncode == 0 and "celf_hello" in r.stdout:
            self.assertIn("mov", r.stdout)
            self.assertIn("ret", r.stdout)

    def test_generated_exec_is_recognised_by_file(self):
        if shutil.which("file") is None:
            self.skipTest("file not available")
        prog = make_exec(self.tmp, "x86_64")
        r = subprocess.run(["file", str(prog)], capture_output=True, text=True)
        self.assertIn("ELF 64-bit LSB executable", r.stdout)
        self.assertIn("x86-64", r.stdout)
        obj = make_obj(self.tmp, "x86_64")
        r = subprocess.run(["file", str(obj)], capture_output=True, text=True)
        self.assertIn("ELF 64-bit LSB relocatable", r.stdout)

    # ---- patch -----------------------------------------------------------

    def test_patch_bytes_into_new_file(self):
        obj = make_obj(self.tmp, "x86_64")
        out = Path(self.tmp) / "patched.o"
        before = run("dump", obj, "--section", ".text", "--offset", "12", "--length", "5", "--raw").stdout.strip()
        self.assertEqual(before, "b8 2a 00 00 00")
        r = run("patch", obj, "--section", ".text", "--offset", "12", "--hex", "b8 2a", "-o", str(out))
        self.assertEqual(r.returncode, 0, r.stderr)
        after = run("dump", out, "--section", ".text", "--offset", "12", "--length", "5", "--raw").stdout.strip()
        self.assertEqual(after, "b8 2a 00 00 00")  # same bytes patched onto themselves
        r = run("patch", obj, "--section", ".text", "--offset", "12", "--hex", "90 90", "-o", str(out))
        self.assertEqual(r.returncode, 0, r.stderr)
        after = run("dump", out, "--section", ".text", "--offset", "12", "--length", "5", "--raw").stdout.strip()
        self.assertEqual(after, "90 90 00 00 00")
        unchanged = run("dump", obj, "--section", ".text", "--offset", "12", "--length", "5", "--raw").stdout.strip()
        self.assertEqual(unchanged, "b8 2a 00 00 00")
        self.assertEqual(run("check", out).returncode, 0)

    def test_patch_in_place(self):
        obj = make_obj(self.tmp, "x86_64")
        r = run("patch", obj, "--section", ".rodata", "--offset", "0", "--hex", "48 49", "--in-place")
        self.assertEqual(r.returncode, 0, r.stderr)
        after = run("dump", obj, "--section", ".rodata", "--offset", "0", "--length", "4", "--raw").stdout.strip()
        self.assertEqual(after, "48 49 6c 6c")

    def test_patch_entry_point(self):
        prog = make_exec(self.tmp, "x86_64")
        out = Path(self.tmp) / "entry"
        r = run("patch", prog, "--entry", "0x401234", "-o", str(out))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(elf_header_fields(out)["e_entry"], 0x401234)
        self.assertIn("Entry point address:               0x401234", run("header", out).stdout)
        self.assertEqual(elf_header_fields(prog)["e_entry"], 0x401000)

    def test_patch_rejects_bad_requests(self):
        obj = make_obj(self.tmp, "x86_64")
        out = Path(self.tmp) / "bad.o"
        r = run("patch", obj, "--section", ".text", "--offset", "9999", "--hex", "90", "-o", str(out))
        self.assertEqual(r.returncode, 1)
        self.assertIn("outside section", r.stderr)
        r = run("patch", obj, "--section", ".nope", "--offset", "0", "--hex", "90", "-o", str(out))
        self.assertEqual(r.returncode, 1)
        self.assertIn("no section named", r.stderr)
        r = run("patch", obj, "--section", ".text", "--offset", "0", "--hex", "zz", "-o", str(out))
        self.assertEqual(r.returncode, 2)
        self.assertIn("invalid --hex", r.stderr)
        r = run("patch", obj, "--section", ".text", "--offset", "0", "--hex", "90")
        self.assertEqual(r.returncode, 2)
        r = run("patch", obj, "--section", ".text", "--offset", "0", "--hex", "90", "--in-place", "-o", str(out))
        self.assertEqual(r.returncode, 2)
        r = run("patch", obj, "--hex", "90", "-o", str(out))
        self.assertEqual(r.returncode, 2)
        r = run("patch", obj, "-o", str(out))
        self.assertEqual(r.returncode, 2)
        r = run("patch", obj, "--entry", "0x401000", "-o", str(out))
        self.assertEqual(r.returncode, 0, r.stderr)
        r = run("patch", obj, "--section", ".rodata", "--offset", "0", "--hex", "90", "-o", str(out))
        self.assertEqual(r.returncode, 0, r.stderr)
        # SHT_NOBITS section on the real fixture cannot be patched
        if FIXTURE.exists():
            r = run("patch", FIXTURE, "--section", ".bss", "--offset", "0", "--hex", "90", "-o", str(out))
            self.assertEqual(r.returncode, 1)
            self.assertIn("no file data", r.stderr)

    def test_write_rejects_bad_arguments(self):
        r = run("write", "exec", "--arch", "sparc", "-o", str(Path(self.tmp) / "x"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("unsupported architecture", r.stderr)
        r = run("write", "exec", "--arch", "x86_64")
        self.assertEqual(r.returncode, 2)
        r = run("write", "weird", "-o", str(Path(self.tmp) / "x"))
        self.assertEqual(r.returncode, 2)
        r = run("write", "obj", "--message", "nope", "-o", str(Path(self.tmp) / "x"))
        self.assertEqual(r.returncode, 2)

    # ---- real Linux CI-built ELF fixture ---------------------------------

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_header_matches_independent_parser(self):
        h = elf_header_fields(FIXTURE)
        self.assertEqual(h["ident"][:4], b"\x7fELF")
        self.assertEqual(h["e_machine"], 62)
        self.assertEqual(h["e_type"], 3)  # ET_DYN PIE
        r = run("header", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("DYN (Position-Independent Executable file)", r.stdout)
        self.assertIn(f"Entry point address:               0x{h['e_entry']:x}", r.stdout)
        self.assertIn(f"Number of section headers:         {h['e_shnum']}", r.stdout)
        self.assertIn(f"Number of program headers:         {h['e_phnum']}", r.stdout)
        self.assertIn(f"Start of section headers:          {h['e_shoff']} (bytes into file)", r.stdout)

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_sections_match_independent_parser(self):
        secs = elf_sections(FIXTURE)
        r = run("sections", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in [".interp", ".dynsym", ".dynstr", ".rela.dyn", ".rela.plt", ".text", ".dynamic", ".bss"]:
            self.assertIn(name, r.stdout)
        t = secs[".text"]
        row = [line for line in r.stdout.splitlines() if "] .text " in line]
        self.assertEqual(len(row), 1, r.stdout)
        self.assertIn(f"{t['addr']:016x}", row[0])
        self.assertIn(f"{t['offset']:06x}", row[0])
        self.assertIn(f"{t['size']:06x}", row[0])

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_segments(self):
        r = run("segments", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        for kind in ["PHDR", "INTERP", "LOAD", "DYNAMIC", "GNU_EH_FRAME", "GNU_STACK", "GNU_RELRO"]:
            self.assertIn(kind, r.stdout)
        self.assertIn("Entry point 0x", r.stdout)
        self.assertIn("0x1000", r.stdout)  # LOAD page alignment

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_dynamic_and_info(self):
        r = run("dynamic", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("(NEEDED)", r.stdout)
        self.assertIn("libc.so.6", r.stdout)
        self.assertIn("(SONAME)" if "SONAME" in r.stdout else "(STRTAB)", r.stdout)
        info = run("info", FIXTURE)
        self.assertEqual(info.returncode, 0, info.stderr)
        self.assertIn("interpreter: /lib64/ld-linux-x86-64.so.2", info.stdout)
        self.assertIn("needed:      ", info.stdout)
        self.assertIn("libc.so.6", info.stdout)
        self.assertIn("symbols:     .symtab", info.stdout)
        self.assertIn("relocations:", info.stdout)

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_symbols_and_lookup(self):
        r = run("symbols", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Symbol table '.symtab' contains", r.stdout)
        self.assertIn("Symbol table '.dynsym' contains", r.stdout)
        self.assertIn(" main", r.stdout)
        r = run("symbols", FIXTURE, "--dyn")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(".dynsym", r.stdout)
        self.assertNotIn(".symtab", r.stdout)
        r = run("relocs", FIXTURE, "--dyn")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("R_X86_64_JUMP_SLOT", r.stdout)
        self.assertIn("R_X86_64_RELATIVE", r.stdout)
        r = run("relocs", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(".rela.plt", r.stdout)
        self.assertIn(".rela.dyn", r.stdout)

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_notes_build_id_and_abi(self):
        r = run("notes", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Displaying notes found in: .note.gnu.build-id", r.stdout)
        self.assertIn("Build ID: ", r.stdout)
        data = FIXTURE.read_bytes()
        secs = elf_sections(FIXTURE)
        note = secs[".note.gnu.build-id"]
        desc = data[note["offset"] + 16 : note["offset"] + 16 + 20]
        self.assertIn(desc.hex(), r.stdout)
        self.assertIn("NT_GNU_ABI_TAG", r.stdout)
        self.assertIn("OS: Linux", r.stdout)

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_strings_and_dump(self):
        r = run("strings", FIXTURE, "--section", ".rodata", "--min", "8")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(".rodata", r.stdout)
        secs = elf_sections(FIXTURE)
        ro = secs[".rodata"]
        data = FIXTURE.read_bytes()
        raw = run("dump", FIXTURE, "--section", ".rodata", "--offset", "0", "--length", "16", "--raw").stdout.split()
        self.assertEqual(bytes(int(x, 16) for x in raw), data[ro["offset"] : ro["offset"] + 16])
        r = run("dump", FIXTURE, "--section", ".text", "--offset", "0", "--length", "32")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Contents of section .text:", r.stdout)
        self.assertIn(f" {secs['.text']['addr']:08x} ", r.stdout)

    @unittest.skipUnless(FIXTURE.exists(), "real ELF fixture missing")
    def test_fixture_check_passes_and_objdump_agrees(self):
        r = run("check", FIXTURE)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("ok (ELF64", r.stdout)
        self.assertIn("0 warning(s)" if "0 warning(s)" in r.stdout else "warning(s)", r.stdout)
        if shutil.which("objdump"):
            o = subprocess.run(["objdump", "-h", str(FIXTURE)], capture_output=True, text=True)
            if o.returncode == 0 and ".text" in o.stdout:
                secs = elf_sections(FIXTURE)
                line = [l for l in o.stdout.splitlines() if " .text " in l]
                self.assertTrue(line)
                self.assertIn(f"{secs['.text']['size']:08x}", line[0].replace(" ", ""))
                self.assertTrue(any("Sections:" in l for l in o.stdout.splitlines()))

    # ---- negative / malformed inputs -------------------------------------

    def test_missing_file_is_reported(self):
        r = run("header", str(Path(self.tmp) / "does-not-exist"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot open", r.stderr)
        r = run("check", str(Path(self.tmp) / "does-not-exist"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("error:", r.stderr)

    def test_non_elf_file_is_rejected(self):
        junk = Path(self.tmp) / "junk.bin"
        junk.write_text("this is definitely not an ELF file\n" * 10)
        for cmd in ["header", "sections", "segments", "symbols", "check"]:
            r = run(cmd, junk)
            self.assertEqual(r.returncode, 1, cmd)
            self.assertIn("not an ELF file", r.stdout + r.stderr, cmd)

    def test_truncated_file_is_rejected(self):
        trunc = Path(self.tmp) / "trunc.bin"
        trunc.write_bytes(b"\x7fELF\x02\x01\x01" + b"\0" * 10)
        r = run("header", trunc)
        self.assertEqual(r.returncode, 1)
        self.assertIn("too small", r.stderr)
        trunc2 = Path(self.tmp) / "trunc2.bin"
        data = Path(make_obj(self.tmp)).read_bytes()
        trunc2.write_bytes(data[:200])
        r = run("sections", trunc2)
        self.assertEqual(r.returncode, 1)
        self.assertIn("outside the file", r.stdout + r.stderr)

    def test_elf32_is_rejected_clearly(self):
        obj = make_obj(self.tmp, "x86_64")
        bad = Path(self.tmp) / "elf32.o"
        data = bytearray(obj.read_bytes())
        data[4] = 1  # ELFCLASS32
        bad.write_bytes(bytes(data))
        r = run("header", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("ELF32", r.stderr)
        r = run("check", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("ELFCLASS64", r.stdout)

    def test_big_endian_header_is_decoded(self):
        ident = b"\x7fELF" + bytes([2, 2, 1, 0, 0]) + b"\0" * 7
        hdr = ident + struct.pack(">HHIQQQIHHHHHH", 1, 21, 1, 0, 0, 0, 0, 64, 56, 0, 64, 0, 0)
        self.assertEqual(len(hdr), 64)
        path = Path(self.tmp) / "be64.o"
        path.write_bytes(hdr)
        r = run("header", path)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("2's complement, big endian", r.stdout)
        self.assertIn("PowerPC64", r.stdout)
        self.assertIn("REL (Relocatable file)", r.stdout)
        r = run("check", path)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("ok (ELF64, 0 sections, 0 segments", r.stdout)

    def test_corrupt_magic_is_rejected(self):
        obj = make_obj(self.tmp, "x86_64")
        bad = Path(self.tmp) / "magic.o"
        data = bytearray(obj.read_bytes())
        data[0] = 0x00
        bad.write_bytes(bytes(data))
        r = run("check", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("bad magic", r.stdout)

    def test_corrupt_section_offset_fails_check(self):
        obj = make_obj(self.tmp, "x86_64")
        bad = Path(self.tmp) / "badoff.o"
        data = bytearray(obj.read_bytes())
        h = elf_header_fields(obj)
        struct.pack_into("<Q", data, h["e_shoff"] + 64 + 24, 0x7FFFFFFF)  # section 1 .text sh_offset
        bad.write_bytes(bytes(data))
        r = run("check", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("lies outside the file", r.stdout)
        r = run("sections", bad)
        self.assertEqual(r.returncode, 0)  # header table itself is intact
        r = run("dump", bad, "--section", ".text")
        self.assertEqual(r.returncode, 1)

    def test_corrupt_string_table_index_fails_check(self):
        obj = make_obj(self.tmp, "x86_64")
        bad = Path(self.tmp) / "badstr.o"
        data = bytearray(obj.read_bytes())
        struct.pack_into("<H", data, 62, 40)  # e_shstrndx -> out of range
        bad.write_bytes(bytes(data))
        r = run("check", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("e_shstrndx", r.stdout)

    def test_bad_section_link_fails_check(self):
        obj = make_obj(self.tmp, "x86_64")
        bad = Path(self.tmp) / "badlink.o"
        data = bytearray(obj.read_bytes())
        h = elf_header_fields(obj)
        # section 4 (.symtab) sh_link at +40
        struct.pack_into("<I", data, h["e_shoff"] + 4 * 64 + 40, 99)
        bad.write_bytes(bytes(data))
        r = run("check", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("links to missing section", r.stdout)

    def test_bad_symtab_entsize_fails_check(self):
        obj = make_obj(self.tmp, "x86_64")
        bad = Path(self.tmp) / "badentsize.o"
        data = bytearray(obj.read_bytes())
        h = elf_header_fields(obj)
        struct.pack_into("<Q", data, h["e_shoff"] + 4 * 64 + 56, 16)  # .symtab sh_entsize
        bad.write_bytes(bytes(data))
        r = run("check", bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("entry size", r.stdout)

    def test_dump_argument_errors(self):
        prog = make_exec(self.tmp, "x86_64")
        self.assertEqual(run("dump", prog).returncode, 2)
        r = run("dump", prog, "--section", ".nope")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no section named", r.stderr)
        r = run("dump", prog, "--section", ".text", "--offset", "999999")
        self.assertEqual(r.returncode, 1)
        self.assertIn("past the end", r.stderr)
        r = run("dump", prog, "--section", ".text", "--length", "999999")
        self.assertEqual(r.returncode, 1)
        self.assertIn("runs past the end", r.stderr)
        r = run("dump", prog, "--section", ".text", "--offset", "abc")
        self.assertEqual(r.returncode, 2)
        r = run("dump", prog, "--section", ".text", "--bogus")
        self.assertEqual(r.returncode, 2)

    def test_strings_argument_errors(self):
        prog = make_exec(self.tmp, "x86_64")
        r = run("strings", prog, "--section", ".nope")
        self.assertEqual(r.returncode, 1)
        r = run("strings", prog, "--min", "0")
        self.assertEqual(r.returncode, 2)
        r = run("strings", prog, "--what")
        self.assertEqual(r.returncode, 2)

    def test_unknown_options_are_usage_errors(self):
        prog = make_exec(self.tmp, "x86_64")
        self.assertEqual(run("symbols", prog, "--nope").returncode, 2)
        self.assertEqual(run("relocs", prog, "--nope").returncode, 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
