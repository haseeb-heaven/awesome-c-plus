# cgrep — C+ port of Blood `bgrep 0.1.9`

`cgrep` is a C+ implementation of Blood's `bgrep` code searcher. It covers the
non-interactive feature set, matches the Blood binary on overlapping
workloads, and fails with exit code 2 on flags that are not implemented
instead of silently ignoring them.

![cgrep session](../../docs/screenshots/cgrep/session.png)

## Build

```sh
./build.sh                # -> bin/cgrep
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+` (or set `CPLUS`).

## Supported flags

- Patterns: positional pattern, `-e/--regexp` (repeatable), `-f/--file`
  (repeatable), `-F/--fixed-strings`, `-i/--ignore-case`,
  `-S/--smart-case`, `-s/--case-sensitive`, `-w/--word-regexp`,
  `-x/--line-regexp`, `-v/--invert-match`.
- Output: `-n/--line-number`, `-N/--no-line-number`, `-H/--with-filename`,
  `-I/--no-filename`, `-c/--count`, `-l/--files-with-matches`,
  `--files-without-match`, `-o/--only-matching`, `--column`, `--vimgrep`,
  `-A/--after-context`, `-B/--before-context`, `-C/--context`,
  `-m/--max-count`, `-q/--quiet`, `--no-heading`.
- Files: `--files`, `--hidden`, `-u/--unrestricted`, `--no-ignore`, `-t/--type`,
  `-T/--type-not`, `-g/--glob`, `--type-list`, `-a/--text` (binary files),
  stdin when no path is supplied.
- Unsupported and rejected with exit 2: `--json`, `--replace`, `--zip`, `-U`,
  `-P`, heading/color/TUI controls, and any other flag not listed above.

## C+ features exercised

- All three tools are written as C+ classes with constructors and member
  methods, built with the C+ compiler: `GrepMatcher`, `GrepRunner`,
  `GrepOutput`, `GrepOptions`, `GrepSlot` (cgrep); `BfdOptions`,
  `BfdMatcher`, `BfdFinder` (cfd); `BduOptions`, `BduScanner`,
  `EntryTable`, `InodeSet` (cdu).
- Shared helpers live in `src/cli_common.hp`: `StrVec`, `SizeVec`,
  `ByteBuf`, and `IgnoreRules` are C+ classes with constructors that
  initialize their fields explicitly; `cli_parse_size`, `cli_parse_ulong`,
  `cli_glob_match`, `cli_human_iec`, `cli_join_path`, and path/error helpers
  are shared functions.
- Resource ownership is explicit and freed on every path: POSIX regex objects
  are released with `regfree`, directory handles with `closedir`, files with
  `fclose`, and heap buffers are released before early returns.
- Note: C+ does not implicitly run member-field constructors for class fields
  in this compiler version, so containing constructors call `init()` /
  `reset()` explicitly.

## Tests and benchmarks

```sh
python3 -m unittest tests/cgrep/test_cgrep.py -v   # shared cgrep/cfd/cdu suite
python3 benchmarks/cgrep/bench.py                  # or cfd / cdu
```

`tests/cgrep/cli_suite.sh` is an end-to-end suite of 323 checks (321 on
filesystems that cannot hold 2 PiB sparse files) over a fixture tree with
hidden files, ignore rules, symlinks, hardlinks, FIFOs, Unix sockets, empty
files, binary data, symlink loops, long lines and sparse-size units. It checks
exact stdout bytes, exit codes and error messages.

The `benchmarks/cli-ports/` harness holds the fixed corpus generator,
measured results (`benchmarks/cli-ports/README.md`, `bench_results.md`-derived
tables) and the Blood baseline comparisons for all six ports.

