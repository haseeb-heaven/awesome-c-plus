# cgrep — Modern C+ port of Blood `bgrep` 0.1.9

`cgrep` is a recursive file searcher written in Modern C+ that follows Blood's `bgrep 0.1.9`
command line (ripgrep's flag vocabulary and output format). It walks directories, honours
`.gitignore` rules, skips hidden and binary files, and prints matching lines as `path:line:text`
when piped — the same bytes the Blood binary produces.

![cgrep terminal session](../../docs/screenshots/cgrep/session.png)

## Why C+

The port is 137 KB against the Blood original's 4.0 MB, and it hits the same output digest on
the benchmark corpus while using less resident memory. The matcher, directory walk and output
buffer are written as C+ classes (`GrepMatcher`, `GrepRunner`, `GrepOutput`, `GrepOptions`,
`GrepSlot`) rather than wrapping C code.

## Build and run

```sh
bash apps/cgrep/build.sh          # macOS / Linux -> bin/cgrep, dist/cgrep-macos-arm64
apps/cgrep/bin/cgrep TODO src/     # search
```

Windows: `build.ps1` builds `bin/cgrep.exe` with the C+ Windows SDK (not run on Windows here).

## Usage

```sh
cgrep 'fn [a-z_]+\(' src         # patterns are regular expressions by default
cgrep -F 'main()' src            # literal string
cgrep -i -w error logs/          # ignore case, whole words only
cgrep -n -C 2 needle tree        # line numbers and context
cgrep -l TODO .                  # files with matches
cgrep -c TODO .                  # match counts per file
cgrep --files -t md .            # list the files that would be searched
echo text | cgrep -n text        # standard input
```

**Patterns:** positional pattern, `-e/--regexp` (repeatable), `-f/--file` (repeatable),
`-F/--fixed-strings`, `-i/--ignore-case`, `-S/--smart-case`, `-s/--case-sensitive`,
`-w/--word-regexp`, `-x/--line-regexp`, `-v/--invert-match`.

**Output:** `-n/--line-number`, `-N/--no-line-number`, `-H/--with-filename`,
`-I/--no-filename`, `-c/--count`, `-l/--files-with-matches`, `--files-without-match`,
`-o/--only-matching`, `--column`, `--vimgrep`, `-A/-B/-C` context, `-m/--max-count`,
`-q/--quiet`, `--no-heading`.

**Files:** `--files`, `--hidden`, `-u/--unrestricted`, `--no-ignore`, `-t/--type`,
`-T/--type-not`, `-g/--glob`, `--type-list`, `-a/--text` (binary files), stdin when no
path is given.

Exit codes: 0 match found, 1 no match, 2 error or unsupported flag. Flags outside the
supported surface (for example `--json`, `--replace`, `-U`, `-P`, heading/colour controls)
are rejected with exit 2 rather than silently ignored.

## Tests

```sh
python3 -m pytest tests/cgrep -q
```

Runs the shared `tests/cli-ports/run_cli_tests.sh` suite with `ONLY=cgrep` (101 end-to-end
checks over a fixture tree: hidden files, ignore rules, symlinks, FIFOs, sockets, long options,
permission errors) and checks the version line.

## The original it ports

[anomalyco/blood — apps/bgrep](https://github.com/anomalyco/blood/tree/dev/apps/bgrep), release
`bgrep 0.1.9` (published macOS-arm64 binary used as the comparison baseline).

## Fidelity

Ported: recursive walk, `.gitignore` handling, hidden/binary skipping, literal fast path
(mmap + anchored scan over worker threads with ordered output), POSIX ERE regex search, the
flag surface listed above, and `path:line:text` piped output.

Gaps: no interactive TUI, colours, headings, JSON streaming, replace, compressed search, PCRE,
or multiline mode — those flags exit 2. Traversal and matching follow the Blood behaviour on
the corpus and the fixture suite; stderr wording may differ.

## Benchmark

Digest-checked against Blood `bgrep 0.1.9` on the same generated corpus by
`benchmarks/cli-ports/bench.py`: both binaries produce the same SHA-256 output before timing
(see [`benchmarks/cgrep/results.md`](../../benchmarks/cgrep/results.md) and the combined
[`benchmarks/cli-ports/results.md`](../../benchmarks/cli-ports/results.md)).

| Binary | Bytes |
| --- | ---: |
| Blood bgrep 0.1.9 (`bgrep`) | 4,004,480 |
| C+ `cgrep` | 155,944 (0.04x) |

Workload: `bgrep --no-heading -n -F needle_7f3a tree` — output SHA-256
`f50f56b55cc2d65b9c63497da0fec247fbcdeaf4f05693ab77e6ccb944a4e1b6` (identical for Blood and C+).

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 21.65 ms | 22.15 ms | 1.02x slower |
| Peak RSS | 5,584 KiB | 3,072 KiB | 0.55x |
| Binary size | 4,004,480 bytes | 155,944 bytes | 0.04x |

Measured on this Apple Silicon MacBook Pro (macOS arm64), median of 41 end-to-end process runs (host was sharing CPU with other builds, so sub-millisecond work differences are noise-dominated).
