# Blood CLI baseline and cross-tool comparison harness

Like-for-like wall-clock harness for the Blood CLI suite (`bgrep`, `bfd`, `bdu`, `bjq`,
`bawk`, `blood-tools`, `casket`) and the C+ ports of the same tools (cawk, cjq, ctools, cgrep, cfd, cdu). One checked-in
corpus, one measurement script that takes the binary path as an argument, and an output
digest check so a binary that skips work fails instead of timing fast.

## Files

- `gen_corpus.py` — deterministic corpus generator (fixed seed `0xC0FFEE`, Python 3 stdlib).
- `measure.py` — runs one tool's workload `--repeats` times, prints per-run median/min/max/spread in seconds, and verifies the output SHA-256 against `expected.json`. Each timed sample lasts at least `--min-seconds` (default 10 s) by calibrating and topping up an iteration count, and every iteration's output is digest-checked.
- `run_suite.sh` — driver that generates the corpus if missing and runs `measure.py` for
  `TOOL=BINARY` pairs.
- `expected.json` — SHA-256 of each tool's correct output on the corpus (recorded from the
  Blood 0.1.x baseline binaries).
- `help/` — captured `--help` text for each upstream tool.
- `baseline/` — recorded Blood results (`blood-macos-arm64.tsv`) and the versions/sizes
  observed when they were taken (`versions.txt`).

Generated corpus and run outputs go under `benchmarks/cli/out/` (gitignored).

## Corpus

`python3 benchmarks/cli/gen_corpus.py [OUTDIR]` (default `benchmarks/cli/out/corpus`):

| Part | Size | Shape |
|---|---|---|
| `tree/dNN/file_NNN.{txt,log,md}` | 576 files, ~10 MiB | 24 dirs × 24 files × 420 lines; every 37th line contains `needle_7f3a`; deterministic `random.Random(0xC0FFEE)` |
| `records.tsv` | 400,000 rows, ~7.6 MiB | `id<TAB>group<TAB>value(0-999)<TAB>tag` |
| `data.json` | 60,000 objects, ~4.8 MiB | array of `{id, name, score(0-99), active, tags[2]}` |

Generation takes ~1.3 s and produces byte-identical files on every run.

## Workloads

Each repeat runs the tool as a real process over the whole input as many times as needed to reach `--min-seconds` (default 10 s) of timed execution; stdout is captured to a file and digest-checked on every run.
`bgrep` and `bfd` walk in parallel, so their stdout line order changes run to run; their
digest is taken over sorted lines (same result set, same processed work).

| Tool | Command (cwd = corpus dir) | Verified output |
|---|---|---|
| `bgrep` | `bgrep --no-heading -n -F needle_7f3a tree` | sorted stdout SHA-256 |
| `bfd` | `bfd --type f --no-ignore 'file_.*\.log$' tree` | sorted stdout SHA-256 |
| `bdu` | `bdu --apparent -s tree` | stdout SHA-256 |
| `bjq` | `bjq -c '.[] | select(.score >= 90) | {id, name}' data.json` | stdout SHA-256 |
| `bawk` | `bawk -F '\t' '$3 >= 900 { sum += $3; n++ } END { printf "%d %.2f\n", n, sum / n }' records.tsv` | stdout SHA-256 |
| `blood-tools` | `blood-tools shim --all --dir <fresh dir>` | the 5 shim files `awk du fd jq rg` exist |
| `casket` | `casket run <action.json> <dest>` copying `tree/` and running `/bin/sh -c 'cat d00/file_00_000.txt > "$out/o.txt"'` | `out/o.txt` SHA-256 |

## Run

```sh
# Blood prebuilt binaries (macOS arm64 archives from the Anomaly release channel)
benchmarks/cli/run_suite.sh --repeats 11 \
    bgrep=~/blood-bin/bgrep-0.1.9/bgrep \
    bfd=~/blood-bin/bfd-0.1.5/bfd \
    bdu=~/blood-bin/bdu-0.1.3/bdu \
    bjq=~/blood-bin/bjq-0.1.2/bjq \
    bawk=~/blood-bin/bawk-0.1.3/bawk \
    blood-tools=~/blood-bin/blood-tools-0.2.1/blood-tools \
    casket=~/blood-bin/casket-0.1.0/casket

# C+ ports: same script, C+ binary paths and port names (expected.json is the target output)
benchmarks/cli/run_suite.sh --repeats 11 \
    cgrep=build/app/cgrep cfd=build/app/cfd cdu=build/app/cdu \
    cjq=build/app/cjq-rel cawk=build/app/cawk-rel ctools=build/app/ctools-rel
```

Options: `--repeats N` (default 11), `--min-seconds S` (default 10), `--corpus DIR`, `--tsv FILE` (append rows), `--only TOOL`. A C+ port name (`cawk`, `cjq`, `ctools`, `cgrep`, `cfd`, `cdu`) selects the shared Blood workload and the same `expected.json` digest. `measure.py` can also be called directly for a single tool.

To record digests for a new workload or new corpus, pass `--record FILE` to `measure.py`
instead of using `--expect`; re-check the recorded output by eye before committing it.

## Baseline (Blood, macOS arm64)

Machine: MacBook Pro, Apple M2 (8 cores), 8 GiB RAM, macOS 27.2.1 (Darwin 27.2.0 arm64),
shared with two other agents (load average 7–10 during the run). 11 repeats each,
`--repeats 11`, 2026-12-24.

| Tool | Version | Binary bytes | Median ms | Min ms | Max ms | Spread ms |
|---|---|---:|---:|---:|---:|---:|
| bgrep | 0.1.9 | 4,004,480 | 8.26 | 7.77 | 8.75 | 0.98 |
| bfd | 0.1.5 | 1,599,088 | 4.04 | 3.74 | 4.67 | 0.93 |
| bdu | 0.1.3 | 1,351,088 | 3.73 | 3.55 | 4.57 | 1.01 |
| bjq | 0.1.2 | 3,020,928 | 24.43 | 24.25 | 25.05 | 0.80 |
| bawk | 0.1.3 | 1,332,672 | 15.03 | 14.97 | 15.50 | 0.53 |
| blood-tools | 0.2.1 | 369,648 | 35.57 | 31.31 | 41.70 | 10.39 |
| casket | 0.1.0 | 813,184 | 246.66 | 238.70 | 269.80 | 31.09 |

A second identical run gave medians within ~1 ms for the six data tools (bgrep 8.40, bfd
3.97, bdu 3.76, bjq 24.52, bawk 15.12, casket 253.23 ms); `blood-tools` is dominated by
shim file writes and is the noisiest (39.89 ms median, max 95.37 ms).

Caveats: the data workloads run in 4–25 ms, so a share of each time is process start and
dynamic loading rather than scanning. Both sides of a comparison pay that same cost, so
the numbers remain like-for-like. Values are wall-clock inclusive of writing captured
stdout to a file; nothing in the tool's work is mocked or skipped.

## Where the binaries come from

The Blood compiler install (`~/.blood/bin/blood`, 0.0.20) ships only the compiler, and the
`install.sh` URL from the brief (`github.com/anomalyco/blood/raw/HEAD/install.sh`) returns
404 on both `HEAD` and `dev`. The CLI apps are published separately on the Anomaly release
channel (`https://anoma.ly/release/<tool>/cli/stable.json`), with `macos-arm64` archives
whose SHA-256 matched the published `sha256`:

| Tool | Release archive | SHA-256 verified |
|---|---|---|
| bgrep | bgrep-0.1.9-macos-arm64.tar.gz | yes |
| bfd | bfd-0.1.5-macos-arm64.tar.gz | yes |
| bdu | bdu-0.1.3-macos-arm64.tar.gz | yes |
| bjq | bjq-0.1.2-macos-arm64.tar.gz | yes |
| bawk | bawk-0.1.3-macos-arm64.tar.gz | yes |
| blood-tools | blood-tools-0.2.1-macos-arm64.tar.gz | yes |
| casket | casket-0.1.0-macos-arm64.tar.gz | yes |

Naming notes: the upstream `apps/` tree in `anomalyco/blood@dev` contains `bawk2` (no
release named `bawk2`; the released binary is `bawk` 0.1.3) and has no `casket` directory
— casket lives in its own repo, `anomalyco/casket` ("native build isolation for Linux and
macOS, written in Blood"; its stable release is 0.1.0).

## Upstream flag surface

Full captured help is in `help/<tool>.txt`; the C+ ports should match these surfaces.

- **bgrep** — ripgrep-compatible. Usage `bgrep [OPTIONS] PATTERN [PATH ...]` / `-e PATTERN`
  / `--files`. Search: `-e/--regexp -f/--file -F/--fixed-strings -U/--multiline
  --multiline-dotall -P/--pcre2 --auto-hybrid-regex --engine {default,pcre2,auto}
  --no-unicode -i/-s/-S` (case), `-v -w -x -a --binary -z/--search-zip -m/--max-count
  -j/--threads --sort/--sortr --no-config --cache/--no-cache`. Filtering:
  `-d/--max-depth -L/--follow --max-filesize -g/--glob --iglob -t/--type -T/--type-not
  --type-add --type-list -E/--encoding` and the ignore family (`--no-ignore`,
  `--no-ignore-vcs`, `--no-ignore-parent`, `--no-require-git`, `--one-file-system`, `-.`/`--hidden`,
  `-u`/`--unrestricted`). Output: `-c/--count --count-matches --include-zero -l/--files-with-matches
  --files-without-match --files --json -o/--only-matching -r/--replace -q/--quiet -p/--pretty
  --heading -H/-I -n/-N --column --vimgrep --stats --passthru --crlf -b/--byte-offset -0/--null
  --path-separator -M/--max-columns -A/-B/-C` context, `--color`, `--line-buffered`,
  `--block-buffered`, `--hyperlink-format`, `--no-messages`.
- **bfd** — fd-compatible. Usage `bfd [OPTIONS] [PATTERN] [PATH...]`. `-e/--extension
  -t/--type` (f,d,l,x,e,s,p,b,c), `-d/--max-depth --min-depth --exact-depth -H/--hidden
  -I/--no-ignore --no-ignore-vcs --no-ignore-parent --no-require-git --ignore-file
  --ignore-contain -u/--unrestricted -L/--follow -E/--exclude -C/--base-directory
  --search-path --tracked --and -S/--size --changed-within/--changed-before` (+aliases)
  `-o/--owner -x/--exec -X/--exec-batch --batch-size -j/--threads -1 -l/--list-details
  --max-results --prune --one-file-system -F/--fixed-strings -g/--glob --exact --regex
  -p/--full-path -i/-s` case, `-0/--print0 -a/--absolute-path --relative-path
  --path-separator --format --strip-cwd-prefix -c/--color --hyperlink -q/--quiet
  --has-results --show-errors`.
- **bdu** — `bdu [OPTIONS] [PATH...]`: `--top N --json --by-ext --flat --tree
  -d/--max-depth --min-bytes -a/--apparent --paths-only -0/--print0 -j/--threads -E/--exclude
  --exclude-caches --exclude-kernfs -x/--one-file-system -o/--export-json -f/--import-file
  -r/--read-only --no-tui --si -s/--summarize -c/--total -L/--dereference -l/--count-links
  -b -k -m -B/--block-size -h/--human-readable -t/--threshold --sort`.
- **bjq** — `bjq [options] [--] FILTER [FILE...]`: `-c/--compact-output -r/--raw-output
  --raw-output0 -j/--join-output -S/--sort-keys -s/--slurp -R/--raw-input -n/--null-input
  -e/--exit-status -M/--monochrome-output --unbuffered --tab --indent N -f/--from-file
  --arg --argjson --slurpfile --rawfile --args --jsonargs`.
- **bawk** — `bawk [-F fs] [-v var=value] [-f progfile | 'prog'] [file ...]`, plus
  `--posix` (strict POSIX mode), `-safe` (no file/process I/O beyond initial operands),
  `-h/--help`, `-V/--version`.
- **blood-tools** — `blood-tools <command> [options]`: `init <zsh|bash|fish> [--only ...]
  [--all]`, `shim [tool...] [--all] [--no-fallback] [--dir DIR]`, `unshim ...`,
  `status [--json] [--dir DIR] [--log FILE]`. Default drop-in set is `rg fd du`; `--all`
  adds `jq awk`. Shims fall back to the real tool on exit 2 (jq also 3) or missing binary;
  `BLOOD_SHIM_OFF=1` bypasses and `BLOOD_SHIM_LOG` moves the fallback log.
- **casket** — single verb, `casket run ACTION.json /absolute/output`. `ACTION.json`:
  `roots` (`read`/`copy`/`empty`/`output`), `cwd`, `argv` (literal `text` or `root` +
  `suffix`), `env`, `network` (`off`/`host`); destination must be absent with an existing
  parent; runner errors exit 125, cancellation 130, tool codes pass through.
