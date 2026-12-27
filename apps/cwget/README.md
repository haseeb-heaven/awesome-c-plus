# cwget — Modern C+ download manager

`cwget` is a wget-style download manager written in Modern C+. It downloads over
HTTP and HTTPS, splits large files across parallel ranged connections, resumes
interrupted transfers (within a run and across runs), retries transient failures
with exponential backoff, fails over between mirrors, shows a live progress bar,
reads URL queues from a file, and can verify a SHA-256 checksum before you trust
the result.

![cwget terminal session](../../docs/screenshots/cwget/session.png)

## Why C+

The whole download manager — CLI parser, queue-file reader, URL/filename rules,
segment planner, resume-state codec, progress renderer, mirror/retry scheduler,
SHA-256 verifier and self-test suite — is written in Modern C+ (`apps/cwget/src/*.hp`,
`src/cwget.cp`) with classes/RAII, nullable-annotated pointers and no legacy-C
mode. The only external piece is the transport: libcurl (the same library the C+
standard library's `stdlib/http.hp` wraps), which supplies TLS, HTTP/2 and
redirect handling. That keeps the C+ code focused on the download-manager logic
and the resulting binary is a small, self-contained 150 KB executable.

## Build and run

```sh
bash apps/cwget/build.sh            # macOS / Linux -> bin/cwget and dist/cwget-<os>-<arch>
apps/cwget/bin/cwget --help
apps/cwget/bin/cwget --selftest
```

`build.sh` honors `CPLUS` (the C+ compiler) and links the system libcurl. On
macOS it uses the libcurl that ships with the OS; on Debian/Ubuntu install the
headers once with `sudo apt-get install libcurl4-openssl-dev`.

Release binary: `apps/cwget/dist/cwget-macos-arm64` (built with `--release`).

Windows: `build.ps1` is provided but **not verified on Windows** — the C+
0.4.0-alpha release includes Windows compiler archives, but cwget uses POSIX
threads, `pwrite` and `ftruncate`. The script attempts a build when `c+.exe` and
a libcurl import library are present and otherwise exits with an explicit message.

## Usage

```sh
# single download, saved under the URL's file name
cwget https://example.com/releases/app-1.2.tar.gz

# explicit output file / directory
cwget -O app.tar.gz https://example.com/app.tar.gz
cwget -P downloads https://example.com/files/report.pdf

# 4 parallel ranged connections for a large file
cwget --segments 4 -O ubuntu.iso https://releases.example.org/ubuntu.iso

# resume a partial file (Range) — also resumes a segmented download from its state
cwget -c -O ubuntu.iso https://releases.example.org/ubuntu.iso

# retries + mirror failover
cwget --tries 5 --retry-delay 2 --retry-backoff 2 \
      --mirror https://mirror2.example.org/app.tar.gz \
      -O app.tar.gz https://mirror1.example.org/app.tar.gz

# queue file (one URL per line, optional out=/segments=/mirror=/checksum= tokens)
cwget -i urls.txt

# verify the download, machine-readable summary
cwget --checksum sha256:3b1f...  -O app.tar.gz https://example.com/app.tar.gz
cwget --json -O app.tar.gz https://example.com/app.tar.gz
```

### Options

| Area | Options |
| --- | --- |
| Output | `-O/--output-document=FILE`, `-P/--directory-prefix=DIR`, `--no-clobber` |
| Queue | `-i/--input-file=FILE` (`-` reads stdin) |
| Segments | `--segments=N` (1–32), `--min-segment-size=BYTES` (default 65536) |
| Resume | `-c/--continue` |
| Retry | `-t/--tries=N`, `--retry-delay=SEC`, `--retry-backoff=FACTOR`, `--retry-max-delay=SEC` |
| Network | `--timeout=SEC` (stall timeout), `--connect-timeout=SEC`, `--max-redirects=N`, `--limit-rate=BYTES/S`, `--header='K: V'` (repeatable), `--user-agent=STR`, `--user=USER:PASS` |
| Integrity | `--checksum=sha256:HEX` |
| Output control | `-q/--quiet`, `--progress=auto\|bar\|plain\|none`, `--json` |
| Info | `--version`, `--help`, `--selftest` |
| Mirrors | `--mirror=URL` (repeatable, applies to the next URL on the command line or the queue line) |

Exit codes: `0` success · `1` local I/O or checksum error · `2` usage error ·
`4` network error · `8` HTTP/protocol error. With several URLs the highest
seen error code wins.

### Queue file format

```text
# one URL per line; '#' starts a comment
https://example.com/a.tar.gz
https://example.com/b.zip out=b-release.zip segments=4
https://primary.example.com/c.bin mirror=https://mirror.example.com/c.bin checksum=sha256:9f2c...
```

`out=`, `segments=`, `mirror=` (repeatable) and `checksum=` are optional per
line. Blank lines and lines starting with `#` are ignored; malformed lines fail
before any download starts and report the line number.

### Resume model

* **Sequential** — `-c` sends `Range: bytes=<size>-` for the existing partial
  file and appends. If the server ignores Range and answers `200`, the file is
  truncated and rewritten from byte 0. A transfer that dies mid-way resumes from
  the bytes already written during the retry.
* **Segmented** — the segment plan (start, end, done) is persisted every ~200 ms
  to `<output>.cwget` (atomic rename). `-c` reloads it when the URL and size
  match, and each segment resumes at `start + done`. If a download is already
  complete the server answers `416` and cwget reports "already complete". The
  state file is removed as soon as every segment is complete.

## Feature and compatibility matrix

| Capability | Status | Notes |
| --- | --- | --- |
| HTTP/1.1 + HTTPS downloads | ✅ | libcurl transport; `http://` and `https://` only (other schemes are refused, including on redirects) |
| Redirects | ✅ | follows up to `--max-redirects` (default 5); redirect body never reaches the file |
| Sequential download | ✅ | streaming write, progress bar |
| Segmented parallel download | ✅ | 2–32 ranged connections, plan covers `[0, total)` exactly once; needs `Content-Length` + Range support |
| Automatic fallback to single stream | ✅ | when the server ignores Range or the file is smaller than `2 × min-segment-size` |
| In-run resume after a dropped connection | ✅ | retries continue from the bytes already saved (sequential and per segment) |
| Cross-run resume | ✅ | sequential via Range; segmented via `<file>.cwget` state file |
| Retry with exponential backoff | ✅ | retryable: connection/DNS/TLS/timeout/partial errors and HTTP 408, 429, 500, 502, 503, 504; 4xx like 404/403 fail immediately |
| Mirror failover | ✅ | round-robin over mirrors; next mirror is tried immediately, backoff applies between rounds |
| Stall timeout | ✅ | `--timeout` aborts a transfer that moves < 1 byte/s for that many seconds |
| Rate limiting | ✅ | `--limit-rate` caps receive speed per connection |
| Progress display | ✅ | bar on a TTY, one `PROGRESS ...` record per second otherwise (`--progress=plain`), `none`/`-q` silences |
| Queue file | ✅ | `-i FILE` or `-i -`; per-line `out=`, `segments=`, `mirror=`, `checksum=` |
| SHA-256 verification | ✅ | built-in FIPS 180-4 implementation (`--checksum`, `sha256:` prefix optional) |
| Basic auth | ✅ | `--user user:pass` |
| Custom headers / User-Agent | ✅ | `--header` repeatable, `--user-agent` |
| JSON result lines | ✅ | `--json`, one object per file (ok or error) |
| `--no-clobber` | ✅ | skips existing output files |
| Built-in unit tests | ✅ | `--selftest`, 57 checks (parsers, planner, state codec, SHA-256 vectors, option validation) |
| Content-Disposition file names | ❌ | output name comes from `-O`, queue `out=`, or the URL path; `index.html` for bare hosts |
| Recursive site mirroring (`-r`, `-m`, `-k`) | ❌ | out of scope for this download manager |
| HTTP proxy / cookies / Digest/NTLM auth | ❌ | not implemented; Basic auth only |
| `Retry-After` header honoring | ❌ | backoff is purely exponential |
| Config file / `~/.wgetrc` | ❌ | flags and queue files only |
| Windows build | ⚠️ unverified | `build.ps1` documented; Windows C+ SDK exists, POSIX API port not verified |
| HTTP/3 / FTP / gopher | ❌ | refused by the protocol policy |

## Architecture

| File | Responsibility |
| --- | --- |
| `src/cwget.cp` | entry point, exit-code roll-up, `saved …` / JSON result lines |
| `src/options.hp` | CLI parser, defaults, queue-file tokenizer and per-line parser |
| `src/url.hp` | scheme validation, filename derivation, percent decoding, `Content-Range` parsing |
| `src/plan.hp` | segment planner (`[0, total)` split into contiguous ranges) |
| `src/state.hp` | `.cwget` resume-state writer (atomic) and validating reader |
| `src/transfer.hp` | libcurl easy-handle wrapper: header capture, ranged/sequential sinks, status + error classification |
| `src/download.hp` | job orchestration: output path, probe, segmented worker pool, sequential loop, mirrors, checksum |
| `src/progress.hp` | progress bar / plain records on a timer thread, state persistence hook |
| `src/sha256.hp` | SHA-256 (streaming + file hash) |
| `src/util.hp` | growable strings, byte/speed/ETA formatting, path and numeric helpers |
| `src/selftest.hp` | `--selftest` unit suite |

## Tests

```sh
python3 -m pytest tests/cwget -q
```

49 tests in `tests/cwget/test_cwget.py` run the built binary end-to-end against
`tests/cwget/range_server.py`, a local HTTP fixture with range support, a
no-range server, chunked responses, throttled streams, truncated streams,
flaky 503s, named statuses, redirects, Basic auth and a header echo — plus
`--selftest` for the unit layer. Covered: sequential/segmented correctness
(byte-for-byte), segment layout and parallelism, no-range fallback, resume with
and without Range support, segmented kill-and-resume from the state file,
corrupt-state recovery, in-run resume after a cut, retries, 404 no-retry, mirror
failover (sequential and segmented), redirects, chunked bodies, auth, custom
headers, checksum pass/mismatch, queue files (file, stdin, bad lines), rate
limiting, progress modes, quiet mode, JSON output, no-clobber and 15 negative
CLI cases. See `tests/cwget/README.md`.

## Benchmark

`python3 benchmarks/cwget/bench.py --runs 5` against the fixture server, compared
with the system's Homebrew `curl 8.13.0` (which links the same libcurl). Full
method and caveats in [`benchmarks/cwget/results.md`](../../benchmarks/cwget/results.md).

| Workload | cwget | curl | cwget / curl |
| --- | ---: | ---: | ---: |
| 16 MiB sequential | 209.8 ms | 177.7 ms | 1.18x slower |
| 16 MiB, 4 segments | 191.1 ms | 343.4 ms | 1.80x faster |
| 8 MiB resume (half on disk) | 64.9 ms | 169.0 ms | 2.61x faster |
| Queue of 32 × 8 KiB files | 219.2 ms | 5426.5 ms | 24.75x faster |
| Cold start (`--version`) | 30.54 ms | 210.77 ms | — |
| Binary size | 151,800 B | 339,392 B | — |

When the server caps each connection at 2 MiB/s (4 MiB file), segmented
downloads scale with the connection count:

| Configuration | median wall time | speed-up |
| --- | ---: | ---: |
| single connection | 2.08 s | 1.00x |
| 2 segments | 1.31 s | 1.59x |
| 4 segments | 0.80 s | 2.59x |
| 8 segments | 0.39 s | 5.30x |

On unthrottled loopback the single-process Python fixture server is the
bottleneck, so extra connections do not lower wall time there; the segmented
speed-up shows up when connections are capped. Single-stream throughput is
within ~18% of curl because both use libcurl for the transfer.
