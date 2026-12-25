# CLI port verification evidence

Raw results behind the numbers in [a../../cli-devtools/cawk/README.md](../README.md). All rows below
were produced by commands run in this repository at commit `600db1fb` on
2026-12-24 (UTC) on the machine described in each section.

## Differential results against the Blood reference binaries

Reference binaries: `~/.capy/work/blood-bin/<tool>-<version>/<tool>` (Blood
`macos-arm64` release archives, versions listed in
`benchmarks/cli-ports/baseline/versions.txt`). The C+ binaries were built by
`cli-devtools/*/build.sh` with `--release --default --no-werror --sanitize=none`.

```sh
sh tests/run_all.sh   # builds all six ports, then runs the four suites

CAWK_BIN="$PWD/cli-devtools/cawk/bin/cawk" \
CAWK_BLOOD="$HOME/.capy/work/blood-bin/bawk-0.1.3/bawk" \
    python3 tests/cawk_differential.py

CJQ_BIN="$PWD/cli-devtools/cjq/bin/cjq" \
CJQ_BLOOD="$HOME/.capy/work/blood-bin/bjq-0.1.2/bjq" \
    python3 tests/cjq_differential.py

CTOOLS_BIN="$PWD/cli-devtools/ctools/bin/ctools" \
CTOOLS_BLOOD="$HOME/.capy/work/blood-bin/blood-tools-0.2.1/blood-tools" \
    python3 tests/ctools_differential.py
```

| Tool | Differential cases | Stdout bytes + exit code matched | Output |
|---|---:|---:|---|
| bawk | 48 | 48 | `bawk differential: 48 matched, 0 differed` (exit 0) |
| bjq | 94 | 94 | `bjq differential: 94 matched, 0 differed` (exit 0) |
| blood-tools | 26 | 26 | `blood-tools differential: 26 matched, 0 differed` (exit 0) |
| bgrep | 1 (benchmark workload) | 1 | digest `f50f56b5...` matched Blood, exit 0 |
| bfd | 1 (benchmark workload) | 1 | digest `0a5670dd...` matched Blood, exit 0 |
| bdu | 1 (benchmark workload) | 1 | digest `79dbf964...` matched Blood, exit 0 |

Notes:

- `cawk_differential.py` also compares stderr on the error cases whose wording
  intentionally matches Blood; regex/grammar diagnostics are allowed to differ
  (their `stderr_must_match` flag is false).
- `bgrep`, `bfd` and `bdu` have no case-by-case differential script. Their
  Blood comparison is the benchmark workload below: both binaries produce the
  same stdout SHA-256 and exit 0. Probing additional flags showed two genuine
  behavioral differences not covered by the checked-in suite: Blood `bgrep`
  honors parent-repository ignore files outside the walked tree (the C+ port
  only reads ignore rules inside the walked tree), and path rendering differs
  in some modes (`bgrep --files` prints `alpha.txt` in Blood vs `./alpha.txt`
  in C+; `bfd --type f alpha .` prints `./alpha.txt` in Blood vs `alpha.txt`
  in C+).
- The Blood reference binaries are present on this machine for all six tools.

## Benchmark: C+ vs Blood (same corpus, same workload)

Machine: MacBook Pro, Apple M2 (8 cores), 8 GiB RAM, macOS 27.2.1 (Darwin arm64),
shared with other workloads (load average 12-30 during these runs). Commands:
`benchmarks/cli-ports/measure.py --repeats 5 --min-seconds 10` for the C+ and Blood
binaries on the fixed corpus; each timed sample lasts at least 10 s and every
run's stdout is SHA-256 checked against `benchmarks/cli-ports/expected.json` (PASS for
all rows, identical digest on both sides).

| Port | Blood ref | C+ median s | C+ min s | C+ max s | Blood median s | Blood min s | Blood max s |
|---|---|---:|---:|---:|---:|---:|---:|
| cawk | bawk 0.1.3 | 0.0356 | 0.0282 | 0.0503 | 0.0212 | 0.0166 | 0.0215 |
| cjq | bjq 0.1.2 | 0.0520 | 0.0474 | 0.0530 | 0.0350 | 0.0332 | 0.0362 |
| ctools | blood-tools 0.2.1 | 0.0068 | 0.0038 | 0.0077 | 0.0380 | 0.0342 | 0.0524 |
| cgrep | bgrep 0.1.9 | 0.0329 | 0.0303 | 0.0330 | 0.0190 | 0.0174 | 0.0222 |
| cfd | bfd 0.1.5 | 0.0126 | 0.0106 | 0.0138 | 0.0089 | 0.0087 | 0.0116 |
| cdu | bdu 0.1.3 | 0.0087 | 0.0080 | 0.0087 | 0.0086 | 0.0079 | 0.0094 |

Pre-optimisation binaries (commit `f1ac44f6`, same harness, 3 repeats of >=10 s) 
measured 0.0722 s for cgrep, 0.0741 s for cawk, 0.0607 s for cjq, 0.0106 s for
cfd and 0.0080 s for cdu. The last two are unchanged code and land within host
noise. See [a../../cli-devtools/cawk/README.md](../README.md) for the profile notes and reproduction
commands.
