# cfd — C+ port of Blood `bfd 0.1.5`

`cfd` is a C+ implementation of Blood's `bfd` file finder. It covers the
non-interactive feature set, matches the Blood binary on overlapping
workloads, and fails with exit code 2 on flags that are not implemented
instead of silently ignoring them.

![cfd session](../../docs/screenshots/cfd/session.png)

## Build

```sh
./build.sh                # -> bin/cfd
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+` (or set `CPLUS`).

## Supported flags

- Matching: regex by default with a literal fast path, `--exact`,
  `--regex`, `--literal`, `-F/--fixed-strings`, `-i/--case-insensitive`,
  `-s/--case-sensitive`, `-g/--glob`, `-p/--full-path`.
- Filters: `-e/--extension` (repeatable, leading dot optional), `-t/--type`
  (`f/file`, `d/dir/directory`, `l/symlink`, `x/executable`, `e/empty`,
  `s/socket`, `p/pipe/fifo`, `b/block-device`, `c/char-device`),
  `-S/--size` (repeatable; `50b`, `+1k`, `-2m`, exact when unsigned),
  `--changed-within` / `--changed-before` (`Ns`, `Nmin`, `Nh`, `Nd`, `Nw`,
  `Nmo`, `Ny`), `-E/--exclude`, `--min-depth`, `--max-depth`,
  `--exact-depth`, `-H/--hidden`, `-u/--unrestricted`,
  `-I/--no-ignore`, `.gitignore` handling, `-L/--dereference`,
  `--no-follow`.
- Output: `-0/--print0`, `-a/--absolute-path`, `--relative-path`, `-1`,
  `--max-results`, `-q/--quiet`, `--has-results`, `--show-errors`,
  `-j/--threads` (accepted; traversal is single-threaded), `-h/--help`,
  `-V/--version`.
- Unsupported flags exit 2 with a message.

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

