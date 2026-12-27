# cwasm — WebAssembly binary reader, validator and dissector in Modern C+

`cwasm` is a production-grade WebAssembly (`.wasm`) binary toolkit written in
Modern C+ (default safe mode, no `--legacy-c`). It decodes the complete core
binary format, validates modules with the spec's stack-typing algorithm,
disassembles them to WAT-like text, decodes the `name` section, reports
statistics, and re-encodes any module to a canonical binary.

|  |  |
| --- | --- |
| **Language** | Modern C+ (C+ v0.4.0-alpha, safe mode) |
| **Binary** | `apps/cwasm/dist/cwasm-macos-arm64` (release, ~202 KB) |
| **Tests** | `tests/cwasm/` — 37 tests, 123 subtests (pytest / unittest) |
| **Benchmarks** | `benchmarks/cwasm/` — measured against Node.js `WebAssembly.validate` |
| **Screenshots** | `docs/screenshots/cwasm/` |

![cwasm validating the web/wasm corpus](docs/screenshots/cwasm/validate-corpus.png)

## What it does

- **Decode** the WebAssembly binary format: magic header and version, every
  section (type, import, function, table, memory, global, export, start,
  element, code, data, data count, custom), LEB128 (unsigned/signed, 32/64-bit
  and the signed 33-bit block type), UTF-8 names, and instruction decoding for
  the full MVP plus post-MVP opcodes: sign-extension, saturating truncation,
  bulk memory, reference types, multi-value and SIMD 128-bit.
- **Validate** structurally and by type checking per the spec algorithm:
  operand stack and control frames, block/loop/if types (empty, value type or
  type index), branch and `br_table` label types, function bodies, unreachable
  polymorphism, constant expressions (including extended-const add/sub/mul),
  limits, import/export/start/element/data consistency, alignment and lane
  bounds, declared function references, and the data-count requirement.
- **Diagnose** with precise `file:section:offset: message` errors (or JSON with
  `--json`), classified as `malformed` (binary decode error) or `invalid`
  (type/validation error) and naming the function when inside a body.
- **Disassemble** any module to WAT-like text (`(module ...)`, types, imports,
  tables, memories, globals, exports, elements, data, functions with
  indentation for blocks/loops/ifs), optionally a single function.
- **Inspect** sections with offsets/sizes, imports, exports, functions,
  statistics (instruction count, opcode histogram), the decoded `name` section
  (module/function/local/label and other name maps), and custom sections
  (`name`, `producers`, `target_features`) with raw payload extraction.
- **Recode** a module to a canonical binary: sections in canonical order,
  minimal LEB128s, custom sections kept in place, and function bodies
  re-encoded instruction by instruction. For canonical input the output is
  byte-identical; for the C+ WASM builds in `web/wasm/` (which pad LEB128
  immediates) it shrinks the file to canonical form with identical disassembly.

## Compatibility matrix

| Feature | Status |
| --- | --- |
| Header (magic, version) and section order/duplicate/size checks | ✅ |
| All core sections: type, import, function, table, memory, global, export, start, element, code, data, data count, custom | ✅ |
| LEB128 u32/u64/s32/s64/s33 with overlong / too-large diagnostics | ✅ |
| UTF-8 validation of all names (imports, exports, name section) | ✅ |
| Core MVP opcodes (control, param, variable, memory, numeric, conversions) | ✅ |
| Sign-extension ops (`i32.extend8_s` … `i64.extend32_s`) | ✅ |
| Saturating truncation (`i32/i64.trunc_sat_*`) | ✅ |
| Bulk memory (`memory.init/copy/fill`, `data.drop`, `table.init/copy/grow/size/fill`, `elem.drop`) | ✅ |
| Reference types (`ref.null`, `ref.is_null`, `ref.func`, `table.get/set`, typed `select`, multiple tables) | ✅ |
| Multi-value (type-index block types, multi-result functions) | ✅ |
| SIMD 128-bit — all `0xfd` opcodes: loads/stores, splats, lanes, shuffle, comparisons, arithmetic, conversions | ✅ decode + validate |
| Extended constant expressions (`i32/i64.add/sub/mul` in init exprs) | ✅ |
| Name section: module, function, local, label, type, table, memory, global, element, data, field names | ✅ |
| `producers` and `target_features` custom sections | ✅ (`notes`) |
| Spec stack-typing validator with unreachable polymorphism and block parameters | ✅ |
| Canonical re-encoding (`recode`, `--check`) | ✅ |
| Threads / atomics (`0xfe` prefix) | ❌ rejected cleanly as unsupported |
| Multi-memory proposal | ❌ core limit: at most one memory |
| Exception handling, GC types, tail calls, memory64, component model | ❌ not decoded |
| Windows native binary | ⚠️ build.ps1 uses the C+ Windows SDK when `c+.exe` is on PATH; WSL2 remains the verified path |

Known gaps: the validator enforces the core 1.0 rule of a single memory, while
modern V8 accepts the multi-memory proposal; atomics/threads modules are
rejected with a clear diagnostic rather than decoded. Externally-verified
differential testing against Node's `WebAssembly.validate` covers the whole
`web/wasm/` corpus, ~39 synthetic valid/invalid modules and a single-byte
mutation sweep of a valid module.

## What each command does

```
cwasm <command> [options] <file>

inspect:
  inspect FILE                        module summary (sections, counts, memory limits)
  sections FILE                       list sections with offsets and sizes
  types FILE                          print the type section
  imports FILE                        list imports
  exports FILE                        list exports
  functions FILE                      list functions with signatures and body sizes
  disassemble FILE [--func N]         WAT-like disassembly (alias: print)
  names FILE [--func N]               decoded name section (module/func/local names)
  notes FILE [--extract NAME -o OUT]  custom sections (producers, target_features, name)
  stats FILE                          instruction counts and opcode histogram
  lookup FILE NAME                    find an export, function name or import
validate:
  validate FILE [--json] [--repeat N] decode + validate; exit 1 on malformed/invalid input
  check FILE                          alias of validate
recode:
  recode FILE -o OUT                  write a canonical binary
  recode FILE --check                 check whether FILE is already canonical
other:
  --selftest                          run the built-in self tests
  --version                           print version
  --help                              show help
```

Exit status: `0` ok, `1` malformed/invalid input or failure, `2` usage error.
Use `-` as `FILE` to read a module from stdin.

## Build

macOS (arm64) and Linux (x86_64 / aarch64):

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
bash apps/cwasm/build.sh            # release build -> bin/cwasm + dist/cwasm-<os>-<arch>
bash apps/cwasm/build.sh --debug    # debug build
```

Windows: the C+ 0.4.0-alpha release includes Windows x64/arm64 compiler
archives. `apps/cwasm/build.ps1` builds when `c+.exe` is on PATH; otherwise it
exits with a clear message, and WSL2 remains a verified fallback (`wsl bash apps/cwasm/build.sh`).

Builds through the repo integration scripts:

```sh
scripts/build-all.sh cwasm
scripts/test-all.sh cwasm
```

## Usage examples

```sh
# validate the .wasm produced by our own C+ builds
$ cwasm validate web/wasm/snake.wasm
web/wasm/snake.wasm: valid WebAssembly module (15 type(s), 48 function(s), 25 export(s), 24720 bytes)

# machine-readable diagnostics
$ cwasm validate broken.wasm --json
{"file":"broken.wasm","valid":false,"kind":"invalid","section":"code","offset":221,"function":0,"message":"function 0: type mismatch: i32.add expected i32, got f64"}

# inspect module structure
$ cwasm inspect web/wasm/snake.wasm
$ cwasm sections web/wasm/snake.wasm
$ cwasm imports web/wasm/snake.wasm
$ cwasm exports web/wasm/snake.wasm

# disassemble to WAT-like text (whole module or one function)
$ cwasm disassemble web/wasm/snake.wasm --func 11
$ cwasm disassemble web/wasm/snake.wasm > snake.wat

# name section lookup
$ cwasm names web/wasm/snake.wasm
$ cwasm lookup web/wasm/snake.wasm snake_core_init
function name "snake_core_init": func 9 (type 6) (result i32)

# custom sections and extraction
$ cwasm notes web/wasm/snake.wasm
$ cwasm notes web/wasm/snake.wasm --extract producers -o producers.bin

# stats / opcode histogram
$ cwasm stats web/wasm/snake.wasm

# canonical re-encoding
$ cwasm recode web/wasm/snake.wasm -o snake-canon.wasm
wrote snake-canon.wasm (23252 bytes)
$ cwasm recode --check snake-canon.wasm
snake-canon.wasm: canonical (identical recode, 23252 bytes)
```

## Screenshots

![cwasm inspect and stats](docs/screenshots/cwasm/inspect-stats.png)

![cwasm disassembly](docs/screenshots/cwasm/disassemble.png)

![cwasm notes, diagnostics and recode](docs/screenshots/cwasm/notes-recode.png)

## Library / embed example

The reader, validator, encoder and printer are header-only in `src/` — include
the umbrella header and link nothing else:

```c
#include "cwasm_lib.hp"

WasmModule m;
WasmError err;
wasm_error_clear(&err);
if (wasm_decode_module(&m, bytes, len, &err) != 0) { /* malformed: err.section, err.offset, err.detail */ }
if (wasm_validate_module(&m, &err) != 0) { /* invalid */ }
wasm_cmd_inspect(&m, stdout);
wasm_module_free(&m);
```

`examples/embed.cp` is a complete embedder that validates a file and prints
counts, exports and the first function name:

```sh
c+ apps/cwasm/examples/embed.cp --release --default --no-werror --sanitize=none \
   -I apps/cwasm/src -o apps/cwasm/bin/cwasm-embed
./apps/cwasm/bin/cwasm-embed web/wasm/snake.wasm
library check: web/wasm/snake.wasm is valid (48 functions, 25 exports)
imports: 0, tables: 1, memories: 1, globals: 1, data: 1
exports: memory cp_init cp_reset cp_frame cp_fb cp_w cp_h cp_hash ...
function 0: SnakeGame_body_at
```

## Tests

```sh
python3 -m pytest tests/cwasm -q
# or
python3 -m unittest discover -s tests/cwasm -v
```

The suite builds the binary if needed and covers:

- **Real corpus**: every `.wasm` in `web/wasm/` (13 files, 948 KB) validates, its
  counts match an independent Python section walker, and Node.js
  `WebAssembly.validate` agrees.
- **Golden / command output**: inspect, sections, types, imports, exports,
  functions, stats, names, notes, lookup, disassemble (whole module and
  `--func`), deterministic output.
- **Recode**: round-trip to canonical form, idempotence, byte-identical
  canonical output, disassembly equality before/after.
- **Feature coverage**: synthetic modules for multi-value blocks, loops with
  parameters, `br_table`, `if/else`, typed `select`, memory/table/global ops,
  passive data + bulk memory, reference types, externref tables with expression
  element segments, SIMD, extended-const initializers, entries/imports of every
  kind.
- **Negative tests**: 30+ malformed binaries (bad magic/version, truncation,
  overlong/oversized LEB, bad section order/duplicates/size, bad UTF-8, illegal
  opcodes, unsupported atomics, inconsistent function/code and data-count
  lengths, too many locals) and 35+ invalid modules (type mismatches, stack
  underflow, leftover values, unknown indices, immutable global writes,
  alignment, `br_table` arity, `if` without `else`, undeclared `ref.func`,
  missing data count, duplicate exports, bad start signature, limit violations,
  multiple memories, constant-expression violations, element/table type
  mismatches). Each asserts the `file:section:offset: message` format and the
  error classification.
- **Differential fuzzing**: every single-byte mutation of the `add` module is
  checked against Node.js `WebAssembly.validate`; every truncated prefix is
  rejected without crashing.
- **Clang cross-check**: compiles a C file with `clang --target=wasm32`, then
  validates and recodes it (skipped if clang has no wasm32 backend).
- **Embed example**: compiles `examples/embed.cp` and runs it on `snake.wasm`.

## Benchmarks

Measured with `python3 benchmarks/cwasm/bench.py --write` (macOS arm64, C+
v0.4.0-alpha release build). Full table in
[`benchmarks/cwasm/results.md`](../../benchmarks/cwasm/results.md).

Headline: decode + validate the 1 MB corpus (13 `web/wasm` modules + a 1,200-
function synthetic module), in-process:

| Metric | Node `WebAssembly.validate` | cwasm (C+) | Verdict |
| --- | ---: | ---: | --- |
| Aggregate time per pass (s) | 0.00320 | 0.00949 | Original faster 3.0x |
| Throughput | ~323 MB/s | ~109 MB/s | slower |

The C+ validator runs at ~70–115 MB/s and is slower than V8's hand-tuned C++
validator; it is a compact, self-contained ~2,300-line library with full
diagnostics rather than a JIT engine. End-to-end CLI process times on
`formula.wasm` (221 KB, shared machine, median of 7 runs): `validate` 8.6 ms,
`inspect` 6.6 ms, `sections` 7.1 ms, `disassemble` 37.3 ms, `stats` 11.2 ms;
`recode` rewrites 221,760 B → 213,790 B in ~6.9 ms.

## Layout

```
apps/cwasm/
  src/wasm_format.hp      constants, value types, error type, instruction struct
  src/wasm_ops.hp         generated opcode metadata tables (tools/gen_ops.py)
  src/wasm_module.hp      decoded module structures and name helpers
  src/wasm_decode.hp      reader, LEB128, UTF-8, sections, instructions, name section
  src/wasm_validate.hp    const-expr evaluation and spec stack-typing validator
  src/wasm_encode.hp      canonical binary encoder
  src/wasm_print.hp       WAT-like disassembly, inspect, sections, stats, notes, lookup
  src/cwasm_lib.hp        umbrella header for embedders
  src/cwasm.cp            CLI entry point and built-in self tests
  src/selftest_fixtures.hp  verified test modules for --selftest
  tools/gen_ops.py        generator for wasm_ops.hp
  examples/embed.cp       library embedding example
  build.sh / build.ps1 / run.sh
tests/cwasm/test_cwasm.py end-to-end + golden + negative tests
benchmarks/cwasm/bench.py benchmark vs Node WebAssembly.validate
benchmarks/cwasm/make_screenshots.py   screenshot generator
docs/screenshots/cwasm/   screenshots used in this README and the root README
```
