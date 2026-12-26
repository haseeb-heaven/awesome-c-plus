# celf — ELF64 reader, writer and inspection utilities in Modern C+

`celf` is a self-contained ELF64 toolkit: it parses and reports ELF headers, section and
program headers, symbols, relocations, dynamic entries and notes; it hex-dumps sections
the way `objdump -s` does; it validates a file's structure; it **writes** minimal but real
Linux ELF64 executables and relocatable objects for x86-64 and AArch64; and it patches
bytes or the entry point of an existing file. One static binary, no dependencies.

![celf inspecting a real Linux CI-built ELF64](../../docs/screenshots/celf/session.png)

![celf writing and patching ELF64 files](../../docs/screenshots/celf/write.png)

## Why C+

The whole tool — byte readers, section / segment / symbol / relocation / dynamic table
decoders, the validator, the ELF writer and the CLI — lives in three C+ headers and one
`.cp` entry point (~2,700 lines). `ElfImage`, `ByteBuf`, `ElfSection`, `ElfSegment`,
`ElfSymbol`, `ElfReloc` and `ElfDynEntry` are C+ classes with deterministic `drop()`
destructors, so the file buffer and every table are released on every exit path without
manual cleanup. It is built with the C+ driver in default safe mode (`.cp` + `.hp`
headers, no `--legacy-c`).

Another ELF-parsing C project needs care with bounds and alignment on untrusted input.
Here the C+ compiler's checked lowering rejects a large class of mistakes at compile
time; the reader additionally bounds-checks every field access against the file size and
the validator reports malformed tables instead of reading past them.

## Build and run

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
bash apps/celf/build.sh            # macOS / Linux -> bin/celf and dist/celf-macos-arm64
apps/celf/bin/celf --help
```

The build uses `c+ build src/celf.cp --release --default --no-werror --sanitize=none -I src`,
the same safe-mode release configuration as the other CLI apps here. A
UBSan-instrumented build (`c+ build src/celf.cp --release --default --no-werror -I src`)
also passes the full test suite and `--selftest` on this machine.

Linux: `build.sh` is POSIX shell and picks up `Linux-x86_64` for the `dist/` copy.
Windows: `build.ps1` invokes the C+ compiler with the same flags; it was not executed on
Windows here.

## Usage

```sh
celf header FILE                      # ELF header (readelf -h style)
celf info FILE                        # one-screen summary: type, entry, interpreter, NEEDED, counts
celf sections FILE                    # section header table (readelf -S style)
celf segments FILE                    # program header table (readelf -l style)
celf symbols FILE [--dyn|--symtab]    # .symtab and/or .dynsym
celf relocs FILE [--dyn]              # .rela.* / .rel.* with symbol names and addends
celf dynamic FILE                     # .dynamic with NEEDED / SONAME / RPATH resolved
celf notes FILE                       # SHT_NOTE sections: build-id, ABI tag, GNU properties
celf strings FILE [--section S] [--min N]   # printable strings with file offsets
celf dump FILE --section S [--offset N] [--length N] [--raw]   # objdump -s style hex dump
celf lookup FILE SYMBOL               # resolve one symbol by name
celf check FILE                       # structural validation (exit 1 on errors)

celf write exec --arch x86_64|aarch64 -o OUT [--message TEXT]   # static Linux executable
celf write obj  --arch x86_64|aarch64 -o OUT                    # relocatable object
celf patch FILE [--section S --offset N --hex BYTES] [--entry ADDR]
           (-o OUT | --in-place)                                    # byte / e_entry patch

celf --selftest                       # 33 built-in checks
celf --version                        # celf 1.0.0
celf --help
```

Exit status: `0` ok, `1` inspection or validation failure (missing file, malformed ELF,
bad section / symbol / range), `2` usage error (unknown command, unknown option, bad
argument syntax).

### Examples

```sh
# Inspect a real Linux build shipped in this repo
$ celf info tests/celf/fixtures/uq-linux-x86_64
type:        DYN (Position-Independent Executable file)
machine:     Advanced Micro Devices X86-64
interpreter: /lib64/ld-linux-x86-64.so.2
needed:      libm.so.6, libresolv.so.2, libgcc_s.so.1, libc.so.6, ld-linux-x86-64.so.2
symbols:     .symtab 1922, .dynsym 221
relocations: 1283

$ celf lookup tests/celf/fixtures/uq-linux-x86_64 main
symbol:     main
table:      .symtab
value:      0x3a5e8
size:       7745
type:       FUNC
bind:       GLOBAL
visibility: DEFAULT
section:    13 (.text)

$ celf notes tests/celf/fixtures/uq-linux-x86_64
Displaying notes found in: .note.gnu.build-id
  Owner                 Data size  Description
  GNU                   0x00000014 NT_GNU_BUILD_ID (unique build ID bitstring)
    Build ID: 5ab3adeb10106ffc542ea94ab122ebe4098a6cea

# Write a Linux x86-64 executable that prints a message and exits
$ celf write exec --arch x86_64 --message "hello from celf" -o hello
$ celf dump hello --section .text --length 33
Contents of section .text:
 00401000 b8010000 00bf0100 0000488d 35dff0ff  ..........H.5...
 00401010 ffba0f00 00000f05 b83c0000 0031ff0f  .........<...1..
 00401020 05                                   .

# Write an AArch64 object with symbols and relocations, then patch it
$ celf write obj --arch aarch64 -o arm.o
$ celf relocs arm.o
Relocation section '.rela.text' at offset 0x70 contains 3 entries:
  Offset          Info              Type                       Sym.Idx     Sym.Name + Addend
0000000000000000  0000000400000113  R_AARCH64_ADR_PREL_PG_HI21 00000000004 greeting + 0
0000000000000004  0000000400000115  R_AARCH64_ADD_ABS_LO12_NC  00000000004 greeting + 0
0000000000000008  000000050000011b  R_AARCH64_CALL26           00000000005 puts + 0
$ celf patch arm.o --section .text --offset 12 --hex "52 80 05 52" -o arm2.o
```

### What the writer produces

* **`write exec`** — a static Linux ELF64 executable (two `PT_LOAD` segments — read-only
  headers + message, and RX text — plus `PT_GNU_STACK`), with `.text`, `.rodata`,
  `.symtab`, `.strtab` and `.shstrtab`.
  * x86-64: `mov eax,1; mov edi,1; lea rsi,[rip+msg]; mov edx,len; syscall; mov eax,60;
    xor edi,edi; syscall` (33 bytes, `write(1, msg, len); exit(0)`).
  * AArch64: `movz x0,#1; adr x1,msg; movz/movk x2,len; movz x8,#64; svc #0; movz x0,#0;
    movz x8,#93; svc #0` (36 bytes, `write`/`exit` via syscall 64/93).
  * The tests decode the `lea` displacement / `adr` immediate with an independent parser
    to prove it resolves to the `.rodata` message address, and `file(1)` recognises the
    result as `ELF 64-bit LSB executable, x86-64, statically linked`.
* **`write obj`** — an `ET_REL` object: `.text`, `.rodata`, `.rela.text`, `.symtab`
  (6 symbols: null, two section symbols, `celf_hello` FUNC, `greeting` OBJECT, `puts`
  UND), `.strtab`, `.shstrtab`. x86-64 relocations: `R_X86_64_PC32`, `R_X86_64_PLT32`;
  AArch64: `R_AARCH64_ADR_PREL_PG_HI21`, `R_AARCH64_ADD_ABS_LO12_NC`, `R_AARCH64_CALL26`.
  `celf check` validates them and `objdump -d` disassembles the x86-64 object.

## Feature and compatibility matrix

### ELF features

| Feature | Read / inspect | Write / patch | Notes |
| --- | --- | --- | --- |
| ELF64 little-endian | ✅ | ✅ (write) | primary format; x86-64 and AArch64 |
| ELF64 big-endian | ✅ field-swapped decoding | ❌ write | verified on a synthetic big-endian PPC64 header |
| ELF32 | ❌ rejected: `ELF32 files are not supported (ELF64 only)` | ❌ | out of scope |
| ELF header | ✅ | ✅ `--entry` patch | |
| Section headers | ✅ incl. extended numbering (`e_shnum==0`, `SHN_XINDEX`, `PN_XNUM`) | ✅ | |
| Program headers | ✅ | ✅ | generated exec has 2 `LOAD` + `GNU_STACK` |
| Symbol tables | ✅ `.symtab` + `.dynsym`, names, bind/type/vis, section index | ✅ write `.symtab` | |
| Relocations | ✅ `SHT_RELA` + `SHT_REL`, symbol names, addends | ✅ write `.rela.text` | type names for common x86-64 and AArch64 relocs; others `R_UNKNOWN(n)` |
| Dynamic section | ✅ with `NEEDED`/`SONAME`/`RPATH`/`RUNPATH` strings | ❌ | static generated files have none |
| Notes | ✅ GNU build-id, ABI tag, properties; other notes as hex | ❌ | |
| Section contents | ✅ hex dump (`objdump -s` style or `--raw`) | ✅ byte patch by section + offset | patching `SHT_NOBITS` is rejected |
| String table scan | ✅ whole file or one section | — | printable ASCII runs ≥ `--min` |
| Structural validation | ✅ `check`: bounds, names, links, entry sizes, overlaps, alignments | — | exit 1 on errors |
| Disassembly | ❌ not implemented (gap) | — | use `celf dump` for bytes; system `objdump -d` disassembles our objects |
| DWARF / debug info | ❌ listed as sections, not decoded (gap) | ❌ | |
| Compressed sections (`SHF_COMPRESSED`) | ❌ flag shown in section table, data not decompressed (gap) | ❌ | |
| Symbol versioning strings (`VERSYM`/`VERNEED`) | ❌ section listed; symbol names are raw `.dynstr` names | ❌ | |

### Commands

| Command | Status | Verified by |
| --- | --- | --- |
| `header`, `info`, `sections`, `segments` | ✅ | 10 tests + real fixture cross-checked with an independent Python ELF parser and `objdump -h` |
| `symbols`, `lookup` | ✅ | generated objects + 1,922-symbol real fixture |
| `relocs` | ✅ | generated x86-64/AArch64 objects + real fixture `.rela.dyn` / `.rela.plt` |
| `dynamic`, `notes` | ✅ | real fixture (NEEDED list, build-id, ABI tag, GNU property) |
| `strings`, `dump` | ✅ | byte-for-byte compared with direct file reads |
| `check` | ✅ | valid files pass; 6 corruption cases fail with diagnostics |
| `write exec`, `write obj` | ✅ | independent parser, machine-code decode, `file(1)`, `objdump -d` |
| `patch` | ✅ | byte + in-place + entry-point patches re-read and verified |
| `--help`, `--version`, `--selftest` | ✅ | CLI tests + 33 self-test checks |

### Honest gaps

* **No disassembler.** `objdump -d`-style instruction decoding is out of scope; `celf` prints
  bytes (`dump`) and tables. The x86-64 object it writes disassembles with the system
  `objdump -d` (the test asserts this when `objdump` accepts ELF on the host).
* **ELF32 is rejected**, with a clear message; the tool is ELF64-only.
* **Writing is little-endian only**; big-endian input is parsed but not emitted.
* **Generated executables are not executed in this test suite.** The build/test host is
  macOS arm64, which cannot run a Linux ELF. Correctness is established structurally:
  independent parsing of every header, `file(1)` recognition, a clean `celf check`, and
  decoding the emitted machine code to confirm the message pointer, length and syscall
  sequence. The x86-64 and AArch64 instruction encodings follow the architecture
  manuals, but they have not been run on a Linux kernel in this environment.
* **No DWARF, compression or symbol-version decoding.**
* **Relocation type names** are known for x86-64 and AArch64; other machines decode the
  raw type number.

## Tests

```sh
python3 -m pytest tests/celf -q          # 46 tests
```

The suite builds through `build.sh`, then exercises unit-level checks (independent ELF
header/section parser in Python), integration (write → read round-trips, patching),
end-to-end runs on a real Linux CI build shipped in `tests/celf/fixtures/`, and negative
cases (missing file, non-ELF, truncated header, ELF32, corrupt magic, section offset past
EOF, bad `e_shstrndx`, bad section link, bad symbol entry size, out-of-range patches and
dumps, malformed flags). All 46 pass with the release build and with a UBSan-instrumented
build. `celf --selftest` runs 33 additional in-process checks.

The real binary fixture is the official `uq` Linux x86-64 release build from this
repository (`uq-linux-x86_64.tar.gz` on the v1.0.0 release, 796,136 bytes). The same
`celf check` was also run during development on the Linux builds of `stillroom-backend`,
`python-parser`, `cplusdb` and `catatui`; all validated with 0 errors and 0 warnings.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (M2, macOS 27.2.1 arm64) with
`python3 benchmarks/celf/bench.py`; full table and methodology in
[benchmarks/celf/results.md](../../benchmarks/celf/results.md).

| Metric | celf | Baseline |
| --- | ---: | ---: |
| Section listing on a 796 KB Linux ELF (median of 21) | **9.43 ms** (84.4 MB/s) | `objdump -h` 87.14 ms |
| Symbol table dump (`symbols`, 1,922 + 221 symbols) | 9.19 ms | — |
| Relocation dump (`relocs`, 1,283 entries) | 9.21 ms | — |
| Structural validation (`check`) | 11.72 ms | — |
| Write x86-64 executable / object | 9.38 ms / 9.34 ms | — |
| `--selftest` | 17.87 ms | — |
| Peak RSS (`header`, `symbols`, `relocs`, `check`) | 2,576–2,944 KiB | `objdump -h` 3,408 KiB |
| Binary size | 167,528 bytes | `objdump` 200,560 bytes |

Process start-up dominates these end-to-end numbers, so treat them as an upper bound on
the parsing cost; medians on the shared machine varied between runs (min–max is recorded
in the results file).

## Layout

```
apps/celf/
  src/elf_format.hp    ELF64 constants and name tables (types, machines, relocations, tags)
  src/elf_image.hp     ElfImage: loader, endian readers, table decoders, validator
  src/elf_writer.hp    ByteBuf, executable / object writers, patching
  src/celf.cp          CLI commands, output formatting, --selftest, main
  build.sh, build.ps1, README.md
  dist/celf-macos-arm64  release binary
tests/celf/            46 end-to-end tests + fixtures/uq-linux-x86_64
benchmarks/celf/       bench.py + results.md
docs/screenshots/celf/ session.png, write.png (generated by apps/tools/shots-celf.sh)
```
