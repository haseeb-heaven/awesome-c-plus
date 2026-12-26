# cwasm tests

End-to-end tests for `apps/cwasm` — the WebAssembly binary reader, validator
and dissector written in Modern C+.

## Run

```sh
# from the repository root
python3 -m pytest tests/cwasm -q
# or, without pytest
python3 -m unittest discover -s tests/cwasm -v

# through the repo integration script
scripts/test-all.sh cwasm
```

The tests build `apps/cwasm/bin/cwasm` with `apps/cwasm/build.sh` when the
binary is missing (the C+ compiler is resolved from `$CPLUS` or
`~/.capy/work/cplus-sdk/bin/c+`). Zero network access.

## What is covered

| Area | Details |
| --- | --- |
| Real corpus | Every `.wasm` in `web/wasm/` (13 files, 948 KB, produced by the C+ WASM builds) validates; counts are cross-checked with an independent Python section walker; Node `WebAssembly.validate` agrees |
| CLI / golden output | `--help`, `--version`, `--selftest` (63 checks), inspect, sections, types, imports, exports, functions, stats, names, notes, lookup, disassemble (whole module and `--func`), stdin (`-`), usage errors |
| Recode | Round-trip to canonical binary, idempotence, byte-identical output on canonical input, identical disassembly before/after, `recode --check` on padded-LEB input |
| Feature modules | Synthetic modules for multi-value, block types by index, loops with parameters, `br_table`, `if/else`, typed `select`, globals, tables, memories, element segments (func-index and expression forms), passive data + bulk memory, reference types, SIMD, extended-const initializers, imports/exports of every kind, name section |
| Malformed binaries | Bad magic/version, truncation sweep, overlong/oversized LEB, bad section id/order/duplicates/size, trailing garbage, mismatched function/code and data-count lengths, bad UTF-8, bad value/ref types, illegal opcodes, unsupported atomics, missing `end`, junk after `end`, too many locals |
| Invalid modules | Type mismatches, stack underflow, leftover values, unknown local/global/function/type/label, immutable global writes, alignment, `select`/`br_table`/`if` typing, undeclared `ref.func`, missing data count, duplicate exports, bad start signature, memory/table limit violations, multiple memories, constant-expression violations, element/table type mismatches |
| Diagnostics | `file:section:offset: message` format for every failure, JSON diagnostics with `kind` (`malformed`/`invalid`), `section`, `offset`, `function`, `message`, valid-module summary |
| Differential fuzzing | Single-byte mutations of a valid module are compared against Node `WebAssembly.validate` (verdict must match for every mutation) |
| Clang | Compiles a C file with `clang --target=wasm32` and validates + recodes it (skipped when clang has no wasm32 backend) |
| Embed example | Builds `apps/cwasm/examples/embed.cp` and runs it on `snake.wasm` (skipped without the C+ compiler) |

Node and clang cross-checks skip cleanly when those tools are absent; the rest
of the suite only needs Python 3 and the cwasm binary.
