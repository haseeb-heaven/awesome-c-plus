# Blood CLI ports — digest-checked benchmark harness

Like-for-like comparison of six Modern C+ ports (cgrep, cfd, cdu, cjq, cawk, ctools) against
their Blood originals (bgrep 0.1.9, bfd 0.1.5, bdu 0.1.3, bjq 0.1.2, bawk 0.1.3, blood-tools
0.2.1). One generated corpus, one measurement script per binary, and an output-digest check so a
binary that skips work fails instead of timing fast.

The rule: **the Blood and C+ binaries must produce byte-identical output before either is
timed.** Every case runs both, hashes stdout (or the files a command writes) with SHA-256, and
also requires the digest to match `expected.json` recorded from the Blood release.

## Files

| Path | Role |
| --- | --- |
| `gen_corpus.py` | Deterministic corpus generator (seed `0xC0FFEE`, Python 3 stdlib). |
| `measure.py` | Measures one binary for one tool: repeated runs, median/min/max/spread, output digest checked against `expected.json`. |
| `bench.py` | The comparison runner: for each port it runs Blood and C+, asserts the digests match, then records median wall time, peak RSS, binary size and ratios and writes the markdown/JSON results. |
| `run_suite.sh` | Driver for `measure.py` with `TOOL=BINARY` pairs. |
| `expected.json` | SHA-256 of each tool's correct output on the corpus, recorded from the Blood releases. |
| `help/` | Captured `--help` text for each upstream tool. |
| `baseline/` | The earlier recorded Blood timings (`blood-macos-arm64.tsv`) and versions/sizes. |
| `cases.corpus` / `out/` | Generated corpus and scratch output (git-ignored). |

Per-port results are written to `benchmarks/<port>/results.md` (with a thin
`benchmarks/<port>/bench.py` so `scripts/bench-all.sh` discovers them); the combined
table is [`results.md`](results.md) and the raw rows are [`results.json`](results.json).

## Corpus

`python3 benchmarks/cli-ports/gen_corpus.py` (default `benchmarks/cli-ports/out/corpus`, ~24 MiB, ~3 s):

| Part | Size | Shape |
| --- | --- | --- |
| `tree/dNN/file_NNN.{txt,log,md}` | 576 files, ~10 MiB | 24 dirs x 24 files x 420 lines; every 37th line contains `needle_7f3a` |
| `records.tsv` | 400,000 rows, ~7.6 MiB | `id<TAB>group<TAB>value(0-999)<TAB>tag` |
| `data.json` | 60,000 objects, ~4.8 MiB | array of `{id, name, score(0-99), active, tags[2]}` |

Generation is deterministic and byte-identical on every run. The corpus is generated on first
use if missing.

## Workloads

| Port | Blood original | Command (cwd = corpus dir) | Verified output |
| --- | --- | --- | --- |
| cgrep | bgrep 0.1.9 | `bgrep --no-heading -n -F needle_7f3a tree` | sorted stdout SHA-256 |
| cfd | bfd 0.1.5 | `bfd --type f --no-ignore 'file_.*\.log$' tree` | sorted stdout SHA-256 |
| cdu | bdu 0.1.3 | `bdu --apparent -s tree` | stdout SHA-256 |
| cjq | bjq 0.1.2 | `bjq -c '.[] \| select(.score >= 90) \| {id, name}' data.json` | stdout SHA-256 |
| cawk | bawk 0.1.3 | `bawk -F '\t' '$3 >= 900 { sum += $3; n++ } END { printf "%d %.2f\n", n, sum / n }' records.tsv` | stdout SHA-256 |
| ctools | blood-tools 0.2.1 | `blood-tools shim --all --dir <fresh dir>` | the 5 shim files `awk du fd jq rg` written, contents compared |

`bgrep` and `bfd` walk in parallel, so their stdout line order can change run to run; their
digest is taken over sorted lines (same result set, same processed work).

## Running

```sh
# all six ports: digest check, then 11 timed repeats + RSS per binary
python3 benchmarks/cli-ports/bench.py --repeats 11

# one port
python3 benchmarks/cli-ports/bench.py --tool cgrep --repeats 7

# digest verification only (no timing)
python3 benchmarks/cli-ports/bench.py --no-timing

# the original single-binary measurer (min 10 s samples by default)
sh benchmarks/cli-ports/run_suite.sh --repeats 5 --min-seconds 10 \
    bgrep=~/.capy/work/blood-bin/bgrep-0.1.9/bgrep \
    cgrep=apps/cgrep/bin/cgrep
```

Binaries default to `apps/<port>/bin/<port>` (build them first with `bash apps/<port>/build.sh`)
and Blood originals to `~/.capy/work/blood-bin/<release>/<tool>` (override the root with
`BLOOD_BIN_DIR`).

## Method

- **Digest first:** both binaries run once on the whole input; stdout (or written shim files) is
  hashed and compared with the other binary and with `expected.json` (recorded from the Blood
  release). Any difference fails the port before timing.
- **Timing:** `--repeats` alternating end-to-end process runs of each binary
  (`subprocess.run`), median wall time reported here; the measurement includes process start-up
  for both sides. `measure.py --min-seconds` can top samples up to a fixed duration.
- **Peak RSS:** `ru_maxrss` read from `/usr/bin/time -l` (macOS) or `-v` (Linux) per run,
  median reported.
- **Binary size:** file size of the two binaries.
- The machine is a shared Apple Silicon MacBook Pro (macOS arm64); the workloads run in
  4–50 ms, so timings carry host noise — read ratios and digest matches, and treat
  sub-millisecond differences as noise.

## Blood originals

The Blood sources live in [anomalyco/blood](https://github.com/anomalyco/blood) under `apps/`
(`bgrep`, `bfd`, `bdu`, `bjq`, `bawk2` -> released binary `bawk`, `blood-tools`). The Blood
compiler install in this environment could not build them (it reports
`compiler: is not a directory inside the checkout`), so the harness uses the **published
Anomaly macOS-arm64 release archives** unpacked under `~/.capy/work/blood-bin/`, whose SHA-256
matched the published release metadata:

| Port | Blood original | Release |
| --- | --- | --- |
| cgrep | bgrep | 0.1.9 |
| cfd | bfd | 0.1.5 |
| cdu | bdu | 0.1.3 |
| cjq | bjq | 0.1.2 |
| cawk | bawk | 0.1.3 |
| ctools | blood-tools | 0.2.1 |

## Results

See [`results.md`](results.md) for the combined table of digest, median wall time, peak RSS,
binary size and ratios, and `benchmarks/<port>/results.md` for the per-port details.
