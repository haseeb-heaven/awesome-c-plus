# cmemprof end-to-end tests

```sh
# from the repository root
python3 -m unittest tests/cmemprof/test_cmemprof.py -v
```

Requirements:

- `apps/cmemprof/bin/cmemprof` and `apps/cmemprof/bin/libcmemprof.{dylib,so}`
  — built automatically by `build.sh` if missing (needs `c+ 0.4.0-alpha` at
  `~/.capy/work/cplus-sdk-0.4.0/bin/c+` or `CPLUS`/`PATH`).
- A C compiler (`clang` or `gcc`, override with `CC`) to build
  `fixtures/fixture.c` into a temporary directory.
- macOS has `atos` and Linux has `addr2line` for stack symbolization; the
  symbol-name assertions use them.

The fixture takes a mode argument: `clean`, `leaks` (three leaked blocks:
100 B + 64 B + 1,024 B), `double_free`, `uaf` (write after free), `realloc`
and `exit3`.

What is covered (24 tests):

- `--selftest` (32 built-in checks) and `--help` / `--version`
- clean program: no leaks, no violations, external stdio buffer classified
- leaking program: text and JSON reports, byte totals, stacks with function names
- double free: violation kind, allocation stack and detection stack
- use-after-free write: violation kind, overwritten byte count, allocation stack
- realloc: tracked as free + alloc, clean exit
- filters: `--filter-fn`, `--min-size`, `--max-size`, `--leaks-only`, `--top`
- `--backtrace-depth 0` (no stacks) and `--backtrace-depth 2` (depth limit)
- `--include-external` shows libc-internal (stdio buffer) allocations
- `--quarantine 8` still catches double frees; `--quarantine 0` disables it
- SVG timeline (valid XML, polyline, peak marker, violation ticks)
- `--output` file, saved trace + `report`, `--fail-on-leak` gate (exit 1/0)
- child exit code passthrough, missing/corrupt/truncated traces (exit 2),
  usage errors (exit 2) and a non-executable target (exit 127)

No network access is used. Runtime is ~8 seconds on this Mac (first `atos`
invocation may add a few seconds on a cold symbol cache).
