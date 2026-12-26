# Benchmark Integrity Audit — C+ Apps & Games Showcase (Phase 1, Workstream A2)

Audit date: 2026-12-26 · Repository: `haseeb-heaven/awesome-c-plus` · Branch: `feature/audit-a2` based on `develop` (331799eb86ae)

**Verdict:** every project ships a benchmark script and results file (except cedit and the three incomplete games), and the Blood CLI-ports harness is genuinely digest-checked and reproducible. However the benchmark record has **one reproduced measurement bug (mu RSS = 2,080,768 KB because macOS byte counts are mislabeled as KB), one reproduced stale-results mismatch (sewing-pattern), one invalid headline ratio (cshell-parser mixes in-process C+ time with a cold dash process), contradictory verdicts across results.md vs compare/cli.md, and a long list of ratios that compare non-equivalent work/algorithm/platform/measurement boundaries.** All findings below have file:line, command and observed output evidence.

## Scope and method

Every `benchmarks/<project>/results.md` and its `bench.py` were read (72 results.md files including the shared `benchmarks/cli-ports` and `benchmarks/blood-benchmarks` harnesses). For each benchmark the audit checked: units, RSS calculation, timing methodology, iteration count, warm-up, median/percentile reporting, compiler/build flags (`--release --sanitize=none`), dataset equivalence, baseline identity/version, machine specification, and reproducibility. Benchmarks were not re-run wholesale on the shared laptop (load average 6.5 during the audit); we did reproduce the suspicious mu measurement and verified tool availability, machine spec and dependency links. Rows we could not verify are marked in the Unverifiable rows section and in `quality_report.json`.

Environment: Apple M2 / 8 GB RAM / macOS 27.2.1 (26B131) / arm64, C+ 0.3.3-alpha, Python 3.15.3, Node 26.15.1. Available baselines: ImageMagick 7.1.2-34, ImageMagick `convert`, redis 8.12.2 + redis-benchmark, ffmpeg 9.1, GNU Bison 2.3, clang-format 17.0.4, rsvg-convert 2.63.4, pandoc 3.1.12.3, sqlite3 3.54.0 (Python module 3.55.0), git 2.39.1, OpenSSH, tmux, curl 8.7.1 (x86_64), openrsync 29, LLDB, Vim 9.2, Blood release binaries under `~/.capy/work/blood-bin/`. **Absent:** nginx, memcached, LevelDB, DuckDB, Apache Kafka, Prometheus/promtool, tshark.

Build flags: `c+ build --help` documents that `--release` keeps safety checks on and Safe mode defaults to `--sanitize=undefined`. Therefore a benchmark binary is only sanitizer-free if its build.sh passes `--sanitize=none` (or `--no-sanitize`). 70/75 build.sh do; the 5 that do not are listed in A2-PQ-003 and actually link `@rpath/libclang_rt.ubsan_osx_dynamic.dylib` (`otool -L`), so their timings include UBSan runtime instrumentation.

## The mu RSS = 2,080,768 KB investigation (reproduced)

The suspicious number is real and reproducible on current `develop`:

```sh
/usr/bin/time -l apps/mu/bin/mu --mock -p hi --quiet --no-history 2>&1 | grep 'maximum resident'
  2080768  maximum resident set size
python3 benchmarks/mu/bench.py
| Peak RSS (one-shot mock) | 2080768 KB | 12736 KB |
```

Root cause: on macOS `/usr/bin/time -l` reports `maximum resident set size` in **bytes** (on Linux it is KiB). `benchmarks/mu/bench.py:52-60` tries to auto-detect bytes with a magic threshold:

```python
def rss_kb(cmd):
    ...
    m = re.search(r"(\d+)\s+maximum resident set size", r.stderr)
    if m:
        v = int(m.group(1))
        # macOS /usr/bin/time -l reports bytes; Linux reports KiB. Normalise to KiB.
        return v // 1024 if v > 10_000_000 else v
```

- `2,080,768` bytes is 2,032 KiB = 2.0 MiB. Because `2,080,768 < 10,000,000`, the code returns it unscaled and the table prints it as **2,080,768 KB** (~2.0 GB, 1000x too large).
- The Python baseline (`python3 -c pass`) reports `13,025,280` bytes, which is > 10,000,000, so it is correctly divided to ~12,720-12,736 KB. That is why only one side of the table was absurd.
- The committed `benchmarks/mu/results.md` says `12304 KB`, which matches neither the fresh raw bytes (2,032 KiB) nor the current script output. The file is stale; it was likely produced by an older binary/measurement.
- Fix: platform-based conversion (on Darwin always divide by 1024; on Linux use the value as KiB), remove the 10,000,000 heuristic, print raw bytes next to KiB, and regenerate results.md (A2-BM-001).

## Methodology audit matrix

Legend: `min/best` means the headline statistic is the minimum/best of repeated runs; `single` means one measurement is reported. `partial` dataset equivalence means the baseline does different work or uses a different boundary (documented in the project row below).

| Project | Runs / statistic | Warm-up | RSS method | Baseline | Dataset equivalent | Issues |
| --- | --- | --- | --- | --- | --- | --- |
| catatui | 2000 frames per size / computed fps (one run) | not stated | n/a | internal naive full redraw | internal only | internal baseline, not an external toolkit; no repetition/median |
| caudacity | one 30 s benchmark; baseline same run / per-op ms, xRT | not stated | n/a | Python wave/loop; ffmpeg process | partial (Python loop vs C+ gain; ffmpeg full encode) | headline 2,288x compares against a pure-Python loop; ffmpeg comparison is 107x-1,124x |
| cawk | 11 process runs, digest-checked / median | not stated | /usr/bin/time -l ru_maxrss | Blood bawk 0.1.3 release binary | yes (identical SHA-256 output) | none |
| cbash | median of 7 process runs / median | not stated | /usr/bin/time -l | /bin/bash 3.2.57 | yes (identical stdout SHA-256) | none |
| cbison | 5 runs / median + min | not stated | n/a | GNU Bison 2.3 (system, 2006) and CPython 3.15 json | partial (old Bison; generated parser vs JSON loads) | Bison 2.3 is a legacy baseline; modern 3.x not measured |
| cblender | best of repeated runs / min/best | not stated | n/a | pure-Python brute-force no-BVH no-shading reference | no (algorithm and shading differ) | 2,310x conflates language and algorithm; best-of not median |
| cbrowser | selftest 1 run; GUI single measure / single run | no | ps -o rss | Red published figures (external) | no (different product/machine) | external published numbers not locally measured |
| ccoreutils | median of 5 / median | not stated | n/a | macOS /bin tools | yes (digest/field-normalised) | none |
| ccplus | 5 per measurement, 1 warm-up / median | yes | n/a | Homebrew clang 23.1.8 -fsyntax-only | partial (built-in libc headers vs host SDK headers) | different header/parse scope |
| ccurl | 11 runs after 3 warm-ups / median | yes | n/a | /usr/bin/curl 8.7.1 x86_64 (Rosetta) | yes (same local test server) | baseline runs under Rosetta (x86_64 vs native arm64) |
| cdbstudio | median of 5 / median | not stated | n/a | macOS sqlite3 CLI / CPython sqlite3 | yes (asserts equivalent data) | none |
| cdu | 11 process runs, digest-checked / median | not stated | /usr/bin/time -l ru_maxrss | Blood bdu 0.1.3 | yes | none |
| cduck | median of 3 / median | not stated | n/a | SQLite 3.54 in-memory; DuckDB module | partial (cduck parses CSV per query; baselines preloaded) | DuckDB not installed in this environment (pip optional); workload includes CSV parse every query |
| cedit | none / n/a | n/a | n/a | none | n/a | no benchmark |
| celf | 21 (11 writer/selftest) / median + min-max | not stated | wait4 rusage KiB | Apple LLVM objdump 21.0.0 and file(1) | yes (same ELF fixture) | none |
| cemacs | 1 run (shared host, +-30%) / single run / mean for startup | not stated | n/a | small Python reference | partial | single run; metric boundaries differ per row |
| cfd | 11 process runs, digest-checked / median | not stated | /usr/bin/time -l ru_maxrss | Blood bfd 0.1.5 | yes | none |
| cflex | 7 runs / median + min | not stated | n/a | system flex 2.6.4 + clang -O2 | yes (identical token counts) | none |
| cformat | 15 end-to-end runs / median | not stated | /usr/bin/time -l | clang-format 17.0.4 (arm64) | partial (different layouts, output digest not compared) | different formatting algorithms/output not equivalent |
| cgdb | start-up median of 3; per-op derived / median (startup) | not stated | n/a | LLDB batch mode | partial (frontend+protocol vs batch) | per-operation figures derived by subtracting startup |
| cgimp | 5 runs / median | not stated | /usr/bin/time -l | ImageMagick 7.1.2-34 | yes (same input/output format) | none |
| cgit | 3-5 for init/status/log/rev-parse; single run for add/commit/diff/merge/clone / median (partial) | not stated | n/a | git 2.39.1 | yes (fresh temp repos) | 5 of 11 rows are single timed runs |
| cgrep | 11 process runs, digest-checked / median | not stated | /usr/bin/time -l ru_maxrss | Blood bgrep 0.1.9 | yes | none |
| chaproxy | 3 repeats / median | not stated | ps after run | direct upstream (no proxy) | partial (direct vs proxied adds hop) | none |
| chtop | single measurement / single run | not stated | n/a | ps -axo and top -l 1 | partial (snapshot vs ps/top) | single-run measurements |
| cinkscape | 5 runs x 12 iterations / minimum | not stated | n/a | rsvg-convert 2.63.4 process wall time | partial (C+ in-process vs process wall; 2x2 SS) | measurement boundary mismatch; min-of not median |
| cjq | 11 process runs, digest-checked / median | not stated | /usr/bin/time -l ru_maxrss | Blood bjq 0.1.2 | yes | RSS 87,792 KiB vs 9,216 KiB (9.5x) |
| ckafka | 4 runs; 100k x 256B / throughput per run | n/a | n/a | raw local file append (no Kafka installed) | partial (raw write only) | host load 117-152 during run; no Kafka comparison |
| cleveldb | one run per section / per-section throughput | n/a | n/a | SQLite 3 (journal_mode=OFF for bulk) | partial (SQLite not LevelDB; durability settings differ) | LevelDB absent; SQLite durability differs |
| clsp | medians of 7 for CPython baseline; recorded run for protocol / median/CPU median | warmup for baseline | peak RSS 84.3 MiB | CPython 3.15 json.loads (reference parser) | partial (reference parser only) | none |
| cmc | median 9 (ls) / 3 (cp); 1000 frame bench / median | not stated | n/a | system ls/cp references; internal full redraw | yes for ls/cp | none |
| cmemcached | median of 3 trials / median (throughput) | not stated | server RSS reported | minimal Python socketserver | partial (memcached server absent) | memcached baseline absent; release links UBSan dylib |
| cnginx | one 2 s run per workload / req/s single run | not stated | master+workers RSS | Python 3.15 ThreadingHTTPServer | partial (not nginx) | nginx baseline absent; single 2 s run |
| cobs | single 4 s capture each; selftest median / single run + median for inspect | n/a | n/a | ffmpeg 9.1 capture + encode | no (resolution differs: 1920x1200 vs 3360x2100; encode 640x360 vs 1920x1200) | resolution/workload mismatch in baseline rows |
| cpg | median of 3 / median | not stated | n/a | SQLite 3 in-process via Python sqlite3 | no (client/server TCP vs in-process library) | workload asymmetry dominates 19x-45x gaps |
| cpip | 7 runs after warm-up / min/best presented as median | yes | n/a | Python zipfile+zlib+hashlib | partial (cache path differs; Python has no unpacked cache) | method text says median, code reports min |
| cplus-anything | median of 10 / 5 / 3 / median | not stated | n/a | Python regex scanner | partial (different implementation shape) | none |
| cplusdb | 15 runs for most ops; batch single run / median + mean + min | not stated | n/a | git 2.39.1 | partial (database semantics vs git add) | compare/cli.md reports 1.20x vs 4.5x here on the same nominal workload; high variance (median 87 ms, min 6.5 ms) |
| cpostman | 11 runs x 3 attempts, quietest attempt / median of 11 (best attempt) | not stated | n/a | curl 8.13.0 | yes (same local server) | best-of-3-attempts selection |
| cprometheus | median of 3 / median | not stated | server RSS 6.0 MB | Python reference parser | partial (not Prometheus parser) | root README label says 10,000 samples but 10.97x ratio comes from the 200,000-sample parser row; no Prometheus server baseline |
| cpython | 15 runs each / median + min/mean/stdev | not stated | n/a | CPython 3.15 ast.parse (in-process and subprocess) | yes (same file) | none |
| credis | median of 3 full redis-benchmark runs / median | not stated | n/a | redis-server 8.12.2 + redis-benchmark | yes (compare.py differential suite) | measured under load 40-60 (disclosed) |
| crsync | 3 runs / median | files prepared outside timer | n/a | system openrsync protocol 29 | partial (openrsync sent full file, no delta) | prose says 4.1x slower vs table 5.08x |
| csh | median of 3 (startup 30) / median | not stated | n/a | /bin/sh (bash 3.2 POSIX) and Homebrew bash | yes (same scripts) | none |
| cshell-parser | 11 cold runs; in-process best of 3 / median (cold), best (in-process) | not stated | n/a | dash -n / bash -n | partial (syntax check only vs AST build) | root README mixes in-process C+ 133 ms against cold dash 62 ms; cold variance huge (281 ms median, 92.66 ms min) |
| csql-parser | 9 cold runs; in-process best of 3 / median (cold), best (in-process) | not stated | n/a | SQLite 3.55 prepare/EXPLAIN | partial (AST build vs statement prepare) | non-equivalent comparison; 320 MiB VM arena reservation noted |
| csqlite | median of 3 / median | not stated | n/a | CPython sqlite3 module (sqlite3 3.55.0) | yes (same SQL, 5000 rows) | root README reports only fastest test; geometric mean 1.25x slower |
| cssh | 15 session iterations, 5 transfer iterations / median + mean/p95/min | not stated | n/a | system OpenSSH ssh/scp | yes (same sshd) | none |
| cstudio | medians of 3-10 / median | not stated | n/a | rg for search; c+ check for diagnostics | partial (small tree; search baseline) | none |
| ctmux | not stated / not stated (single values) | not stated | n/a | tmux capture-pane/new-session | yes (same CLI op) | run count/statistic not documented |
| ctools | 11 process runs, digest-checked / median | not stated | /usr/bin/time -l ru_maxrss | Blood blood-tools 0.2.1 | yes | none |
| ctreesitter | 40 parses, 400 edits, CPython 20 loads + warmup / mean over parses | yes for CPython; not stated for C+ | n/a | CPython json.loads | no (CPython builds Python objects, no CST) | not apples-to-apples (disclosed) |
| cvi | 3 runs per micro-bench, fastest kept; 15 for process timing / fastest of 3; median for process | not stated | n/a | Vim 9.2 -u NONE -es | yes (same file/operations) | fastest-of-3 micro-bench statistics |
| cwget | median of 5 (21 for startup) / median | not stated | peak RSS reported | curl 8.13.0 (same libcurl) | partial (queue row spawns 32 curl processes vs one cwget) | queue row confounds process startup |
| cwireshark | median of 3 / median + best | not stated | n/a | tcpdump raw read (no dissection) | no (tcpdump lower bound) | baseline performs no dissection (disclosed) |
| cwriter | median of 5 (3 for pandoc) / median | not stated | n/a | pandoc 3.1.12.3 md->html | partial (different output/layout; loaded host) | pandoc 7.2-11 s timing implausible under load; different parser/output |
| demos | median of 5 (15 process runs) / median | not stated | n/a | plain C cc -O2 generated equivalents | yes (same output values) | none |
| doom-cplus | 300/1000 tics per row / direct measurement | n/a | /usr/bin/time -l | none (engine throughput) | n/a | none |
| fleam-ide | median of 5 for CLI/selftest; single runs for others / mixed | not stated | GUI idle RSS | none (original Blood IDE cannot build) | n/a | no external baseline (disclosed) |
| formula-cplus | 300 frames per circuit / wall average per frame | not stated | /usr/bin/time -l | none (previous top-down version referenced) | n/a | no external original baseline |
| last-drop | 300/600/1200 frames / ms/frame | not stated | n/a | none (original WebGL2 page) | n/a | original is a different interactive web build, no headless baseline |
| macos-computer-use | median of 5-30 / median | not stated | n/a | pbpaste / screencapture -x | yes (same OS operation) | none |
| macos-launcher | median of 5 CLI queries; GUI single / median | not stated | idle RSS 78,624 KB | none | n/a | table idle CPU 1.5% vs JSON 0.1% |
| mu | median of 40 / median + p95 | warm caches (stated) | broken rss_kb (bytes read as KB) | Python 3.15 subprocess / equivalent script | partial (baseline streams 4-byte writes, no SSE parsing) | RSS units bug 2,080,768 KB; stale results.md 12,304 KB; 24 KB mock stream 6-8x slower than Python |
| pacman | 300-3600 frames / ms/frame | not stated | n/a | none (headless cost) | n/a | no external baseline |
| rivet-actors | 2000 messages etc. / single run; median latency | not stated | n/a | minimal Python JSON-lines server | partial (bare loop vs actor runtime) | contradicts compare/cli.md verdict (1.5x slower vs 1.93x faster) |
| sewing-pattern | 20,000 steps / single run | not stated | ps idle RSS | none | n/a | table and raw JSON disagree |
| smoo | 3 runs, best kept / best of 3 | not stated | RSS reported | none (previous smoo referenced) | n/a | best-of not median; load average ~60 disclosed |
| stillroom-backend | 5000 GETs sequential; 5000 across 8 conns / throughput per run | not stated | idle/after-run RSS | Python ThreadingHTTPServer | partial (same handler) | compare/cli.md ratio 1.23x vs 1.7x here |
| theos-reader | 20000 frames; 5 CLI runs / avg/p50/p95 + median | not stated | idle RSS | none | n/a | no baseline |
| tic-tac-toe | 10/50/200 games; 300 frames / CPU clock() inside binary | n/a | n/a | none | n/a | also links UBSan dylib in release |
| uq | 5 runs after warm-up / best + median in parentheses | yes | n/a | python3 json stdlib | yes (asserts equal JSON) | none |

## Benchmark integrity findings

### A2-BM-001 [P1] mu peak RSS shows 2,080,768 KB because rss_kb() misreads macOS byte counts below 10 MB

**Affected files:** `benchmarks/mu/bench.py`, `benchmarks/mu/results.md`

**Evidence:**
- benchmarks/mu/bench.py:59 returns v // 1024 if v > 10_000_000 else v
- /usr/bin/time -l apps/mu/bin/mu --mock -p hi --quiet --no-history prints '2080768  maximum resident set size' (macOS prints bytes)
- 2080768 bytes = 2032 KiB = 2.0 MiB; because 2,080,768 < 10,000,000 the script reports it unscaled as '2080768 KB' (~2 GB)
- python3 benchmarks/mu/bench.py reproduced: '| Peak RSS (one-shot mock) | 2080768 KB | 12736 KB |'
- committed results.md still says 12304 KB, which does not match either the raw bytes (2.0 MiB) or any fresh measurement; the table is stale

**Reproduction:**
```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"; apps/mu/build.sh --release; /usr/bin/time -l apps/mu/bin/mu --mock -p hi --quiet --no-history 2>&1 | grep 'maximum resident'; python3 benchmarks/mu/bench.py
```

**Recommended fix:** Convert /usr/bin/time -l output according to the OS: on Darwin always divide by 1024 (value is bytes); on Linux the value is already KiB. Drop the 10,000,000 heuristic, regenerate benchmarks/mu/results.md (and benchmarks/compare rows), and report both units explicitly. Re-measure the Python baseline the same way.

**Acceptance criteria:** benchmarks/mu/results.md reports peak RSS in KiB consistent with /usr/bin/time -l raw bytes (about 2,000 KiB for mu and ~12,700 KiB for Python), no 7-digit KB value remains, and rerunning bench.py reproduces the table.

### A2-BM-002 [P1] Root README cshell-parser headline compares in-process C+ time with a cold dash process, producing an invalid 2.1x verdict

**Affected files:** `README.md`, `benchmarks/cshell-parser/results.md`

**Evidence:**
- README table: cshell-parser | Parse 320 KiB shell corpus | Original 0.062 s | C+ 0.133 s | C+ slower 2.1x
- 0.133237 s is the in-process '--bench 25' lex+parse measurement; 0.06207 s is cold-process 'dash -n' wall time from benchmarks/cshell-parser/results.md
- the like-for-like cold-process table in results.md gives cshell-parser --check 281.19 ms vs dash 62.07 ms (4.53x slower) and vs bash -n 34.55 ms (8.14x slower)

**Reproduction:**
```sh
rg -n '0.133|0.062|2.1x|281.19|4.53' README.md benchmarks/cshell-parser/results.md
```

**Recommended fix:** Use the cold-process --check median (0.281 s) as the headline or label an in-process comparison against an in-process baseline; state C+ slower 4.5x vs dash (or 8.1x vs bash) with the matching measurement boundary.

**Acceptance criteria:** README headline row for cshell-parser uses consistent measurement boundaries and matches a value present in benchmarks/cshell-parser/results.md; benchmark table states the boundary.

### A2-BM-003 [P1] sewing-pattern results.md table disagrees with its own raw JSON block (stale table)

**Affected files:** `benchmarks/sewing-pattern/results.md`, `benchmarks/sewing-pattern/bench.py`

**Evidence:**
- table: 20,000-step wall time 7,213.80 ms, per-step 360.69 us, throughput 2,772 steps/s, binary 103,608 bytes, GUI cold start 316.7 ms, RSS 90,896 KB, CPU 5.6%
- same file raw JSON: total_ms 4406.957, us_per_step 220.35, steps_per_sec 4538.0, binary_bytes 96896, gui_startup_ms 370.8, idle_rss_kb 124352, idle_cpu_percent 21.9
- the note below the table still says '22 % CPU figure', matching the JSON but not the 5.6% table cell

**Reproduction:**
```sh
cat benchmarks/sewing-pattern/results.md
```

**Recommended fix:** Regenerate the Markdown from a single fresh run of benchmarks/sewing-pattern/bench.py (do not hand-edit) and verify every JSON value is reflected in the table; document the machine load at the time of the run.

**Acceptance criteria:** Table numbers and embedded raw JSON are identical for one run; rerunning bench.py --write reproduces the file within stated run-to-run variation.

### A2-BM-004 [P2] cblender 2,310x headline compares a BVH+shadow+Phong C+ renderer against a brute-force Python reference with no shading, using minimum-of runs

**Affected files:** `benchmarks/cblender/bench.py`, `benchmarks/cblender/results.md`, `README.md`

**Evidence:**
- results.md baseline table: C+ BVH 96x72 7.4 ms (934,054 rays/s) vs Python reference first-hit only 17,095.3 ms (404 rays/s); README headline 'C+ faster 2310x'
- text admits the Python reference has 'no BVH, no shading, no shadows' while the C+ measurement includes shadows and Phong shading
- method: timings are the best (minimum) observation over repeated runs, not a median; no warm-up documented

**Reproduction:**
```sh
cat benchmarks/cblender/results.md; sed -n '85,170p' benchmarks/cblender/bench.py
```

**Recommended fix:** Report the algorithm-only speedup separately from the language speedup (e.g., compare C+ brute-force vs Python brute-force, or BVH vs BVH) and use median-of-N with a warm-up; label the ratio as language+algorithm if kept.

**Acceptance criteria:** Headline ratio compares equivalent algorithms or is explicitly labelled as combined language+algorithm, uses median of N>=5 after warm-up, and is reproducible via bench.py.

### A2-BM-005 [P2] Two benchmark reports give contradictory verdicts for the same projects

**Affected files:** `benchmarks/rivet-actors/results.md`, `benchmarks/compare/cli.md`, `benchmarks/cplusdb/results.md`, `benchmarks/stillroom-backend/results.md`, `benchmarks/compare/rows-cli.json`

**Evidence:**
- rivet-actors: results.md says 14,100 msg/s C+ vs 21,271 msg/s Python baseline = C+ slower 1.5x (root README uses this), while compare/cli.md says C+ 1.93x faster vs an asyncio Python server (151.449 ms vs 292.259 ms)
- cplusdb: results.md/root README show 23.00 s vs git 5.06 s = slower 4.5x, while compare/cli.md shows 2,712.39 ms vs 2,257.95 ms = slower 1.20x for the same 'stage 200 records' workload
- stillroom-backend: results.md sequential 7,002 vs 4,171 req/s (1.7x) matches root README, compare/cli.md says 1.23x faster against a different Python handler

**Reproduction:**
```sh
rg -n 'rivet-actors|cplusdb|stillroom' benchmarks/compare/cli.md; head -30 benchmarks/rivet-actors/results.md; head -30 benchmarks/stillroom-backend/results.md
```

**Recommended fix:** Make compare/ reuse the per-project bench.py workload and baseline definitions, or remove the duplicated cross-project numbers; update the root README from one canonical results source per project and regenerate both docs from measured runs.

**Acceptance criteria:** For every project, README, benchmarks/<project>/results.md and benchmarks/compare/cli.md agree on workload, baseline, time and verdict (within stated noise), verified by a consistency script.

### A2-BM-006 [P2] cpip results are best-of-N but described as medians

**Affected files:** `benchmarks/cpip/bench.py`, `benchmarks/cpip/results.md`

**Evidence:**
- bench.py median_time() returns min(samples), samples; results.md section 'Setup' says 'Each cell is the median of 7 runs after one warm-up'
- the same results.md table header says 'cpip (C+) best of N' and the raw numbers (e.g. benchpkg fresh 183.8 ms) are best/min values; median is not shown

**Reproduction:**
```sh
sed -n '95,110p' benchmarks/cpip/bench.py; rg -n 'median|best of' benchmarks/cpip/results.md
```

**Recommended fix:** Either report the median from the seven-run samples (and optionally min/max) or rename the method text to best-of-7 consistently; include both numbers to make the spread visible.

**Acceptance criteria:** Method text, table header and code agree; results.md displays the chosen statistic and N for every cell.

### A2-BM-007 [P2] crsync results text understates the measured slowdown (4.1x in prose vs 5.1x in the table)

**Affected files:** `benchmarks/crsync/results.md`, `README.md`

**Evidence:**
- table: 64 MiB 64-byte mutation crsync 4501.7 ms vs rsync 885.5 ms = 5.08x slower; root README says 5.1x
- prose line 38 says '4.1x slower for the mutation'

**Reproduction:**
```sh
python3 -c 'print(4501.7/885.5)'; rg -n '4.1x|5.1x' benchmarks/crsync/results.md README.md
```

**Recommended fix:** Correct the prose to 5.1x (or regenerate the paragraph from the table).

**Acceptance criteria:** Prose and table ratio match for every row.

### A2-BM-008 [P2] macos-launcher results table reports 1.5% idle CPU while its raw JSON says 0.1%

**Affected files:** `benchmarks/macos-launcher/results.md`

**Evidence:**
- table row: '| Idle CPU | 1.5 % (sampled 1.5 s after launch) |'
- raw output JSON in the same file: "idle_cpu_percent": 0.1

**Reproduction:**
```sh
rg -n 'Idle CPU|idle_cpu_percent' benchmarks/macos-launcher/results.md
```

**Recommended fix:** Regenerate the table from the JSON or state the run/sampling difference if the two were different runs; keep one run's raw output alongside its table.

**Acceptance criteria:** Table and raw output agree, or both runs are clearly labelled with their differing values.

### A2-BM-009 [P2] mu README headline hides a 6-8x streaming slowdown and the mock streaming number is unexplained

**Affected files:** `README.md`, `benchmarks/mu/results.md`, `benchmarks/mu/bench.py`, `apps/mu/src/mu.hp`

**Evidence:**
- results.md: 'Mock stream 24 KB reply: 110.4 ms (0.2 MiB/s) C+ vs 17.2 ms Python' (re-run gave 148.7 ms vs 17.6 ms)
- README picks only 'Cold start --version ... C+ faster 6.0x'
- the mock path exercises the SSE parser and token writer, so 0.2 MiB/s on 24 KB suggests per-chunk quadratic string growth (sb_addc/sb_addn push_back); worth profiling before any performance claim

**Reproduction:**
```sh
python3 benchmarks/mu/bench.py; rg -n 'sb_addc|push_back' apps/mu/src/mu.hp | head
```

**Recommended fix:** Report both the cold-start and streaming rows in the README (or link the full table), investigate and fix the streaming slowness (reserve or bulk-append), and re-measure.

**Acceptance criteria:** mu results.md and README quote both speed and throughput honestly; if streaming is fixed, the 24 KB mock time is comparable to the Python baseline.

### A2-BM-010 [P2] Several headline speedups compare non-equivalent work, platforms or measurement boundaries

**Affected files:** `README.md`, `benchmarks/ccurl/results.md`, `benchmarks/cnginx/results.md`, `benchmarks/cpg/results.md`, `benchmarks/cduck/results.md`, `benchmarks/cleveldb/results.md`, `benchmarks/cinkscape/results.md`, `benchmarks/cobs/results.md`, `benchmarks/ccplus/results.md`, `benchmarks/csql-parser/results.md`, `benchmarks/cwriter/results.md`, `benchmarks/caudacity/results.md`

**Evidence:**
- ccurl: /usr/bin/curl is x86_64 under Rosetta vs native arm64 ccurl (results.md discloses; root README verdict does not)
- cnginx: baseline is Python stdlib http.server (nginx not installed), yet root table column is named 'Original'
- cpg: TCP client/server database vs in-process SQLite (network round trip dominates 19-45x gaps); cduck: per-query CSV parse vs preloaded in-memory SQLite/DuckDB; cleveldb: SQLite used with journal_mode=OFF/synchronous=OFF for bulk load and LevelDB not installed
- cinkscape: C+ in-process parse+raster+encode time vs rsvg-convert wall time including its process start
- cobs: cobs captures 1920x1200 while ffmpeg captures native 3360x2100; encode rows use 640x360 vs 1920x1200
- ccplus: built-in libc headers vs clang parsing host SDK headers; csql-parser: AST-building parse vs SQLite prepare (no AST)
- cwriter: pandoc 7.2-11 s for 189 KB on a loaded machine, output layout differs; caudacity: 2,288x is against a pure-Python sample loop (ffmpeg path is 107x)

**Reproduction:**
```sh
read the listed benchmarks/<project>/results.md and compare README table rows; tool availability: ls /usr/bin/curl; command -v nginx memcached leveldb duckdb
```

**Recommended fix:** Keep the ratios, but label each headline as 'language', 'algorithm', 'process startup', or 'platform'; in the root table name the actual baseline (e.g. Python stdlib http.server, SQLite in-process) rather than 'Original'; add an 'apples-to-apples?' column or footnote; re-run ccurl against a native arm64 curl if possible.

**Acceptance criteria:** Every root README row names the actual baseline and whether measurement boundaries/workloads match; no row implies a like-for-like claim when the benchmarks file says otherwise.

### A2-BM-011 [P2] Statistic selection varies across benchmarks: min/best-of or single runs used where others use medians

**Affected files:** `benchmarks/cblender/bench.py`, `benchmarks/cpip/bench.py`, `benchmarks/cinkscape/bench.py`, `benchmarks/cvi/bench.py`, `benchmarks/smoo/bench.py`, `benchmarks/cgit/bench.py`, `benchmarks/cplusdb/bench.py`, `benchmarks/cpostman/bench.py`

**Evidence:**
- cblender: 'best (minimum) observation over repeated runs'; cpip: min in median_time(); cinkscape: minimum of 5 runs of 12 iterations; cvi: runs each case 3 times and keeps the fastest; smoo: best of three runs; cpostman: quietest of 3 attempts
- cgit: init/status/log/rev-parse medians of 3-5, but add/commit/diff/merge/clone are single timed runs; cplusdb results show median 87.28 ms vs min 6.49 ms for put (high variance), batch is a single run
- bench-all runs all benches on a shared laptop (load average observed 6-150); best-of-N systematically selects the least-contended sample and biases speedups upward

**Reproduction:**
```sh
rg -n 'best|minimum|min\(|single timed' benchmarks/cblender/results.md benchmarks/cpip/results.md benchmarks/cgit/results.md benchmarks/cinkscape/results.md benchmarks/cvi/results.md benchmarks/smoo/results.md
```

**Recommended fix:** Adopt one shared statistics contract for the showcase: N>=5 timed runs after >=1 warm-up, report median plus min/max or p95, keep best-of only as an extra column; require N>=3 for cgit add/commit/diff/merge/clone and cplusdb.

**Acceptance criteria:** Each results.md states N, warm-up count and the reported statistic; no headline verdict is derived from a single run or min-only sample.

### A2-BM-012 [P2] Compiler/build flags and baseline tool provenance are not recorded consistently in benchmark docs

**Affected files:** `README.md`, `benchmarks/*/results.md`, `benchmarks/cli-ports/README.md`

**Evidence:**
- 70/75 builds use --sanitize=none; benchmark docs usually say 'C+ release build' without the sanitizer flag (e.g. mu says only 'built with c+ build src/main.cp --release'; tic-tac-toe notes --release --no-werror and actually links UBSan)
- cli-ports uses published prebuilt Blood macOS-arm64 binaries under ~/.capy/work/blood-bin (not fetched by scripts), and tests skip differential suites when those binaries are absent
- several baselines are installed via Homebrew and version-specific (ffmpeg 9.1, pandoc 3.1.12.3, ImageMagick 7.1.2-34, clang-format 17.0.4, bison 2.3, rsync openrsync 29, SQLite CLI 3.54.0 vs Python sqlite3 3.55.0)

**Reproduction:**
```sh
rg -n 'release' benchmarks/mu/results.md benchmarks/tic-tac-toe/results.md; ls ~/.capy/work/blood-bin; command -v nginx memcached duckdb leveldb
```

**Recommended fix:** Add a standard Method header template to every results.md: exact build command/flags (version, --release, --sanitize=none), N, warm-up, statistic, machine/OS/Python/compiler, baseline binary path+version, and how to obtain it. Record the Blood binary provenance/sha in the README or fetch script.

**Acceptance criteria:** A script can parse every results.md for build flags, N, statistic, machine and baseline provenance; missing entries fail the audit check.

### A2-BM-013 [P3] Some comparisons use absent or toy baselines and are easily confused with original-product performance

**Affected files:** `benchmarks/cmemcached/results.md`, `benchmarks/cnginx/results.md`, `benchmarks/cprometheus/results.md`, `benchmarks/ckafka/results.md`, `benchmarks/cleveldb/results.md`, `benchmarks/cduck/results.md`

**Evidence:**
- memcached, nginx, LevelDB, DuckDB, Apache Kafka and Prometheus server are not installed on this machine; results use minimal Python servers/reference parsers or SQLite instead
- each results.md discloses this in notes, but root README verdicts still name the product category (e.g. cnginx '1,000 requests, 8 connections · C+ faster 2.3x' against Python http.server)

**Reproduction:**
```sh
command -v memcached nginx leveldb duckdb; python3 -c 'import duckdb' 2>&1 | tail -1
```

**Recommended fix:** Either install the real originals in the benchmark environment or rename verdicts to name the substitute baseline explicitly; mark these rows 'no original baseline measured'.

**Acceptance criteria:** No row claims comparison with an absent tool; substitute baselines are named in the root table.

### A2-BM-014 [P3] Machine spec and host-load disclosure is uneven

**Affected files:** `benchmarks/ckafka/results.md`, `benchmarks/credis/results.md`, `benchmarks/chaproxy/results.md`, `benchmarks/csh/results.md`, `benchmarks/mu/results.md`, `benchmarks/blood-benchmarks/README.md`

**Evidence:**
- ckafka ran at load average 117-152 on 8 cores; credis 40-60 on 10 cores; chaproxy notes 1.7-2.4k req/s range; csh varies 524-1021 ms for pipelines; mu fresh run drift 2.95->3.31 ms and 12304->12736 KB baseline
- many results state only 'Apple Silicon MacBook Pro arm64' without RAM/core count; some (catatui, cbison, ccmc) omit CPU model; blood-benchmarks/results.json needs review

**Reproduction:**
```sh
head -15 benchmarks/ckafka/results.md benchmarks/credis/results.md benchmarks/mu/results.md
```

**Recommended fix:** Record machine (Apple M2, 8 cores, 8 GB), macOS build, load average at start, and the exact command line in every results.md; re-run high-load benchmarks on a quiet machine for final numbers.

**Acceptance criteria:** All results.md include machine+OS+load; ratios remain in the same band across a re-run.

### A2-BM-015 [P3] Root README picks the most favourable sub-metric for csqlite and cduck while their own tables show mixed/slower results

**Affected files:** `README.md`, `benchmarks/csqlite/results.md`, `benchmarks/cduck/results.md`

**Evidence:**
- csqlite root row: '5,000 rowid point lookups · C+ faster 3.1x'; results.md geometric mean across 7 tests is 1.25x slower (4 slower, 3 faster; range 0.32x-8.67x)
- cduck root row: 'Hash-join aggregation, 200k rows · C+ faster 2.2x' vs SQLite; the same table shows 19.03x slower vs DuckDB and 21x/310x slower on filter_count

**Reproduction:**
```sh
sed -n '1,60p' benchmarks/csqlite/results.md; sed -n '1,60p' benchmarks/cduck/results.md
```

**Recommended fix:** Either show the overall geometric mean plus the best/worst range in the root row, or add a footnote that it is the best sub-test; keep the headline claim honest.

**Acceptance criteria:** Root README row reflects the documented overall result, not only the best sub-test.

### A2-BM-016 [P3] cbrowser benchmark compares against published figures from another machine/implementation rather than a local baseline

**Affected files:** `benchmarks/cbrowser/results.md`

**Evidence:**
- text: 'Compared with Red's published figures (2.97 MB download, ~30 MB idle memory, 0.0% idle CPU)' — those numbers are not measured on this machine, unlike the C+ figures

**Reproduction:**
```sh
cat benchmarks/cbrowser/results.md
```

**Recommended fix:** Mark the Red figures as published/unverified and measure a local baseline if the claim is needed; otherwise list cbrowser's own metrics only.

**Acceptance criteria:** Every comparison number in cbrowser results is either measured locally or labeled as external and unverified.

## Ratios that confuse application performance with compiler/runtime/algorithm overhead

These headline ratios in `README.md` are not like-for-like claims; each can be valid as a labelled comparison but must not be presented as pure application performance. The project's own results.md often discloses the caveat, but the root table does not.

| Project | Headline | What is actually compared | Recommended label |
| --- | --- | --- | --- |
| caudacity | C+ faster 2288x | C+ gain (+3 dB, 1.13 ms) vs pure-Python sample loop (2,585.9 ms); ffmpeg does the same job at 282 ms (C+ 1,124xRT vs ffmpeg 107xRT) | language-level; report the ffmpeg end-to-end row as the app baseline |
| cblender | C+ faster 2310x | C+ BVH + shadows + Phong vs Python brute force with no BVH/no shading (17,095 ms) | algorithm+language; also min-of runs, not median |
| ccplus | C+ faster 5.1x | ccplus parses with its built-in libc headers; clang parses host SDK headers with -fsyntax-only | scope mismatch (header set); parse-only vs full syntax check |
| csql-parser | C+ faster 16x | C+ full AST parse (9.24 ms in-process) vs SQLite prepare/EXPLAIN of the same statements (146.7 ms in Python) | different output (AST vs bytecode compilation); not compiler front-end equivalent |
| cshell-parser | C+ slower 2.1x | C+ in-process lex+parse 133.2 ms vs cold dash -n 62.1 ms | invalid; like-for-like cold --check is 281.2 ms = 4.5x slower vs dash, 8.1x vs bash |
| ccurl | C+ faster 2.3x | native arm64 ccurl + OpenSSL 4.1.1 vs /usr/bin/curl 8.7.1 x86_64 running under Rosetta with SecureTransport/LibreSSL | platform+backend; rerun with native arm64 curl |
| cnginx | C+ faster 2.3x | cginx vs Python 3.15 ThreadingHTTPServer (nginx not installed); root table column says 'Original' | name the baseline Python http.server, not 'Original' |
| cpg | C+ slower 5.9x-45x | TCP client/server database vs in-process SQLite library (network round trip + text protocol included) | boundary mismatch; show in-process engine row separately |
| cduck | C+ faster 2.2x | one CLI process parsing CSV per query vs in-memory preloaded SQLite/DuckDB (and 19x slower vs DuckDB) | workload asymmetry + cherry-picked best sub-test |
| cleveldb | C+ slower 2.0x | cleveldb vs SQLite with journal_mode=OFF/synchronous=OFF, not LevelDB (absent) | substitute baseline, durability mismatch |
| cinkscape | C+ faster 3.2x | C+ in-process parse+rasterise+PNG vs rsvg-convert wall time including process start | add ~10-15 ms cold process for C+ or use cold CLI for both |
| cobs | C+ faster 1.2x | cobs 4 s capture at 1920x1200 (downscaled from 3360x2100) vs ffmpeg capture at native 3360x2100; encode rows 640x360 vs 1920x1200 | different resolution; compare identical target size |
| cformat | C+ faster 22x | cformat preserves line structure; clang-format reflows (outputs not digest-compared) | different formatting semantics; compare same algorithm/style or call it throughput only |
| cwriter | C+ faster 46x | cwriter vs pandoc 3.1.12.3 taking 7.2-11.0 s for 189 KB on a heavily loaded shared laptop; different HTML output | implausible baseline under load; re-measure quiet host |
| ctreesitter | C+ slower 4.2x | C+ builds a 438k-node CST; CPython json.loads builds Python objects with no tree | different work (disclosed in results.md) |
| cwget | C+ faster 24.75x | queue row runs 32 separate curl processes vs one cwget process for 32 files | process-startup amortisation, not transfer speed |
| csqlite | C+ faster 3.1x | best single test (rowid point lookups 13.41 ms vs 41.47 ms); geometric mean over 7 tests is 1.25x slower | report the mixed overall result, not only the fastest test |
| mu | C+ faster 6.0x | cold --version 2.95 ms vs python3 -c pass 17.79 ms; the 24 KB mock stream is 110-149 ms vs Python 17.2 ms (6-8x slower) | report both; the table's own data contradicts a general speed claim |
| cpython | C+ faster 1.5x | in-process parse 2.264 ms vs CPython ast.parse 3.487 ms (in-process); subprocess comparison is 1.96x | valid, but state in-process boundary |

## Unverifiable rows

Rows that could not be verified from the repository/this machine are marked here (and as `unverifiable_rows` in `quality_report.json`). They must not be quoted as confirmed numbers until re-measured.

| Project | Row | Reason |
| --- | --- | --- |
| cbrowser | Red published figures (2.97 MB download, ~30 MB idle memory, 0.0% idle CPU) | external published numbers, not measured on this machine |
| sewing-pattern | table rows 7,213.80 ms / 360.69 us / 2,772 steps/s / 103,608 B / 90,896 KB / 5.6% CPU | table disagrees with the raw JSON in the same file (4,406.957 ms / 220.35 us / 4,538 steps/s / 96,896 B / 124,352 KB / 21.9%) |
| macos-launcher | Idle CPU 1.5% | raw JSON says 0.1% |
| cplusdb | 4.5x slower for staging 200 records | compare/cli.md reports 1.20x slower for the same nominal workload |
| rivet-actors | C+ slower 1.5x (results.md/README) vs C+ faster 1.93x (compare/cli.md) | different Python baselines make both claims mutually unverifiable without a canonical run |
| cpip | cell values labelled median in prose, best-of-N in table/code | statistic definition mismatch |
| crsync | prose '4.1x slower' for the 64-byte mutation | table gives 4,501.7/885.5 = 5.08x; root README uses 5.1x |
| cshell-parser | root README 0.133 s vs 0.062 s -> 2.1x slower | 0.133 s is in-process lex+parse, 0.062 s is cold dash -n process wall time |
| mu | peak RSS 12,304 KB in committed results.md | fresh /usr/bin/time -l gives 2,080,768 bytes (~2,032 KiB); rss_kb() misreads units below 10 MB |
| ckafka | throughput under shared load | measured at load average 117-152 on 8 cores; quiet-machine rerun differs |
| cctx-absent-baselines | memcached, nginx, LevelDB, DuckDB, Kafka, Prometheus, tshark comparisons | tools are not installed on this machine; substitute baselines/reference parsers are used |
| ccurl | curl 8.7.1 HTTPS numbers | /usr/bin/curl is x86_64 under Rosetta vs native arm64 ccurl |
| cwriter | pandoc 7.2-11 s for 189 KB | implausibly slow under described host load; needs quiet-machine re-run |
| ccplus | 5.1x faster than clang | different header/parse scope (built-in libc headers vs host SDK headers) |
| csql-parser | 15.9x faster than SQLite | AST-building parse vs SQLite prepare (no reusable AST) |

Note on baseline availability: the following comparisons are against substitute baselines because the named original is not installed: cmemcached (memcached absent), cnginx (nginx absent), cleveldb (LevelDB absent), cduck (DuckDB absent unless pip-installed), ckafka (Apache Kafka absent), cprometheus (Prometheus absent), cwireshark (tshark absent). Each results.md discloses this; the root README should name the substitute.

## Recommended benchmark contract for Phase 2

1. **One methodology template** in every `benchmarks/<project>/results.md`: build command and flags (must include `--release --sanitize=none` unless a specific exception), C+ compiler version, N timed runs after >=1 warm-up, reported statistic (median with min/max or p95), machine/OS/load average, baseline binary path+version, dataset description and digest/output equivalence.
2. **Machine-readable results**: each results.md pairs with a JSON/CSV block generated by the same `bench.py --write`; the README benchmark table is generated from those blocks so counts/verdicts cannot drift.
3. **Consistency gate in CI**: fail if any result is derived from one run or min-only, if units mismatch (e.g. RSS), if a README row has no matching results row, or if a build script for a benchmarked project lacks `--sanitize=none`.
4. **Fix the specific defects**: A2-BM-001 (mu RSS), A2-BM-002 (cshell-parser boundary), A2-BM-003 (sewing-pattern stale table), A2-BM-004 (cblender ratio), A2-BM-005 (cross-doc contradictions), A2-BM-006..008 (statistic/label mismatches), A2-BM-009 (mu streaming disclosure), A2-BM-010..016 (ratio labels, provenance, baseline substitution).


## Phase 2 A2 fix status (2026-12-26)

| Finding | Status | Evidence |
| --- | --- | --- |
| A2-BM-001 mu RSS unit bug | Fixed | `benchmarks/mu/bench.py` converts `/usr/bin/time -l` bytes to KiB on Darwin (no magnitude heuristic); regenerated `benchmarks/mu/results.md`: mu 2032 KB vs Python 12928 KB. |
| A2-BM-002 cshell-parser headline | Partial (results side fixed; README is owned elsewhere) | `benchmarks/cshell-parser/results.md` already reports the like-for-like cold check (281 ms vs dash 62 ms = 4.5x slower); recommended root README rows: original 0.062, C+ 0.281, verdict "C+ slower 4.5x". |
| A2-BM-003 sewing-pattern stale table | Fixed | `benchmarks/sewing-pattern/bench.py --write` now emits the Markdown table and raw JSON from one run (verified: 8,309.12 ms table == JSON total_ms 8309.119; RSS/CPU/startup all match). |
| A2-BM-004 cblender conflated ratio | Fixed | `benchmarks/cblender/bench.py` uses median of 5 runs after one warm-up for the C+ BVH, C+ brute-force and Python reference; results.md labels the headline as combined language+algorithm+shading and also reports the no-BVH comparison; regenerated results: C+ BVH 3.7 ms, C+ brute force 58.9 ms, Python 3565.4 ms -> 964x (combined), 61x (no-BVH). Recommended README rows: 3.57 / 0.0037 / "C+ faster 964x (language + BVH combined)". |
| A2-BM-005 contradictory compare verdicts | Fixed | Removed the duplicated rivet-actors, cplusdb and stillroom-backend rows from `benchmarks/compare/cli.md`, `rows-cli.json` and `compare_cli.py` ORDER so each project's `benchmarks/<project>/results.md` is the single canonical source. |
| A2-BM-006 cpip median/best wording | Fixed | `benchmarks/cpip/results.md` and `bench.py` now state "best of 7 runs (minimum)" everywhere. |
| A2-BM-007 crsync prose ratio | Fixed | Prose corrected 4.1x -> 5.1x (matches 4501.7 / 885.5). |
| A2-BM-008 macos-launcher CPU mismatch | Fixed | Table now 0.1 %, matching raw JSON `idle_cpu_percent: 0.1`. |
| A2-BM-009 mu streaming note | Partial (results side fixed; README is owned elsewhere) | `benchmarks/mu/bench.py --write` adds a note that the 24 KB mock stream is ~6x slower than the Python baseline (113 ms vs 17 ms) and that peak RSS is normalised per OS. |
| A2-BM-010..016 broad methodology/labelling | Not fixed here | Cross-project provenance, stat selection across cybenchmarks and root README wording need a coordinated benchmark pass; left for a follow-up. |
