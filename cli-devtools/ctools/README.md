# ctools — drop-in PATH shims and aliases in C+

`ctools` is a C+ reimplementation of Blood `blood-tools 0.2.1`. It
generates shell shim scripts and interactive-shell aliases for the Blood
CLI suite and keeps the same fallback contract as the original.

![ctools session](../../docs/screenshots/ctools/session.png)

## Build

```sh
./build.sh                # -> bin/ctools
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+` (or set `CPLUS`).

## Test and measure

```sh
python3 -m unittest tests/ctools/test_ctools.py -v   # end-to-end suite
CTOOLS_BLOOD=~/.capy/work/blood-bin/blood-tools-0.2.1/blood-tools python3 tests/ctools/differential.py
python3 benchmarks/ctools/bench.py                   # measured numbers
```

Benchmark against the CLI baseline harness in this repository
(`benchmarks/cli-ports/measure.py`):

```sh
cd benchmarks/cli-ports
python3 measure.py --binary /abs/path/to/cli-devtools/ctools/bin/ctools \
    --tool ctools --repeats 11 --corpus out/corpus \
    --expect expected.json --label "c+ ctools"
```

## Commands

- `init <zsh|bash|fish> [--only list] [--all]` — prints an interactive-shell
  snippet aliasing drop-ins. Default set: `rg fd du`; `--all` adds `jq awk`.
  Tool aliases accept both standard and Blood names (`rg`/`bgrep`,
  `fd`/`bfd`, `du`/`bdu`, `jq`/`bjq`, `awk`/`bawk`).
- `shim [tool...] [--all] [--no-fallback] [--dir DIR]` — installs executable
  shim scripts in `DIR` (default `~/.blood/shims`). With no tool arguments
  and no `--all`, installs the default set. `--no-fallback` writes shims
  that exec the Blood binary directly.
- `unshim [tool...] [--all] [--dir DIR]` — removes selected shims.
- `status [--json] [--dir DIR] [--log FILE]` — prints tools, tiers,
  installation detection (Blood binary on `PATH`), shim presence, and
  fallback counts read from the shim log (default
  `~/.local/state/blood/shim-fallback.log`).
- `-h/--help`, `-V/--version`.

## Shim behavior

Generated shims match Blood 0.2.1:

- Search `PATH` for the Blood binary and the real system tool, skipping the
  shim directory and other shim scripts.
- Run the Blood tool; fall back to the system tool when the Blood binary is
  missing or exits 2 (`jq` also falls back on 3).
- Suppress Blood stderr when a fallback answers; otherwise replay it.
- Append `timestamp tool=... blood=... reason=missing|exit2|exit3` to
  `BLOOD_SHIM_LOG` (or the default log path) on fallback.
- `BLOOD_SHIM_OFF=1` bypasses the Blood binary and runs the real tool.
- Exit 127 with a clear message when neither binary can be found.

## Limits and hardening

- `status --json` escapes `"` and `\` (and control characters) in the `dir`
  and `log` paths so unusual directory names still produce valid JSON.
- Missing/empty shim directories (`--dir=` or no `HOME`) report
  `no shim dir; set HOME or pass --dir` and exit 2, matching Blood; `unshim`
  on a non-directory reports `Not a directory`.
- `shim` replaces an existing symlink at the target name instead of writing
  through it, and rejects paths that would overflow `PATH_MAX`.
- A stdout write failure (`blood-tools --help 1>&-`) exits 1 like Blood.

## C+ features exercised

- Multi-file layout: `ctools.cp` plus an embedded template header
  (`shim_template.hp`) generated from the upstream shell scripts.
- Managed `string` used to assemble generated scripts with placeholder
  substitution.
- C interop for `FILE*`, `fwrite`, `stat`, `chmod`, `realpath`, `mkdir`,
  `access`, and `unlink`.
- Explicit nullable pointers (`nullptr`) and checked I/O return values under
  C+ diagnostics.

Measured results: 81 end-to-end tests pass (including generated-shim
fallback paths), 26/26 differential cases match Blood 0.2.1, line coverage
is 508/508 (100.00%), and `leaks --atExit` reports 0 leaked bytes.
