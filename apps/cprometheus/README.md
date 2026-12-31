# cprometheus — a Prometheus-compatible metrics collector in Modern C+

`cprometheus` is a single-binary, Prometheus-compatible metrics collector and
query engine written in Modern C+ (default safe mode, no `--legacy-c`). It
scrapes HTTP endpoints that expose the Prometheus text exposition format,
stores the samples in an in-memory time-series database (TSDB) with per-series
ring buffers, answers a useful PromQL subset over the Prometheus HTTP API,
exposes its own instrumentation on `/metrics`, and ships a small web UI plus a
CLI for scraping, parsing, querying and benchmarking.

No third-party libraries: the scrape client (HTTP/1.1 over TCP), exposition
parser, TSDB, PromQL parser/evaluator, HTTP server and UI are all in
[src/cprometheus.cp](src/cprometheus.cp).

![cprometheus web UI](../../docs/screenshots/cprometheus/webui.png)

![cprometheus terminal session](../../docs/screenshots/cprometheus/terminal.png)

## Why C+

The hot paths are byte-in/byte-out loops (exposition parsing, label hashing,
range scans) over compact structs, and the tool is meant to be one portable
executable that starts instantly and holds a flat, predictable memory budget.
C+ keeps direct control over those loops, while the default safe mode
(UBSan bounds/null/alignment checks, warnings-as-errors, nullable annotations)
stops the usual C failure modes — the whole source compiles without a single
warning under `c+ 0.4.0-alpha`'s default policy. Growable text buffers and the
parser's family list use C+ standard library containers (`string<arena>` and
`vector<T, arena>`), the main subsystems are C+ classes with constructors and
`drop()` cleanup, and the query parser allocates its AST from a fixed 256 KiB
bump arena per query so a malformed query cannot leak memory.

## Features

- **Scraping** — periodic HTTP scrapes with configurable interval/timeout,
  `up`, `scrape_duration_seconds` and `scrape_samples_scraped` series per
  target, target health and last error in `/api/v1/targets`.
- **Exposition parser** — full Prometheus text format 0.0.4 grammar subset:
  `# HELP`, `# TYPE` (counter, gauge, histogram, summary, untyped), labels with
  escapes (`\\`, `\"`, `\n`), `NaN`, `+Inf`, `-Inf`, scientific notation,
  optional millisecond timestamps, exact line-numbered error messages.
- **In-memory TSDB** — canonical label sets (sorted labels including
  `__name__`), FNV-1a open-addressing index, per-series ring buffers with
  retention, out-of-order rejection, statistics.
- **PromQL subset** — instant selectors with `=`, `!=`, `=~`, `!~` (POSIX ERE,
  fully anchored like Prometheus), `{__name__="..."}`, range selectors
  `metric[5m]`, `offset`, `rate`, `irate`, `increase`, `delta`, aggregations
  `sum`, `avg`, `min`, `max`, `count` with `by (...)` / `without (...)`,
  scalar arithmetic (`+ - * / % ^`, unary minus, parentheses), 5-minute
  lookback delta.
- **Prometheus HTTP API** — `/api/v1/query`, `/api/v1/query_range`,
  `/api/v1/series`, `/api/v1/labels`, `/api/v1/label/<name>/values`,
  `/api/v1/targets`, `/api/v1/status/tsdb`, `/api/v1/status/buildinfo`, both
  `GET` and form-encoded `POST`, with Prometheus-shaped JSON and error bodies
  (`errorType: bad_data / execution / not_found`).
- **`/metrics`** — self-instrumentation in exposition format (build info,
  uptime, TSDB stats, scrape/query/HTTP counters, target `up`, plus the latest
  value of every stored series).
- **Web UI** (`/`) — query box with instant execution, result table, target
  health table, clickable metric-name chips, live stats; supports
  `/?q=<expr>` deep links.
- **CLI** — `serve`, `scrape`, `parse`, `query`, `targets`, `bench`,
  `selftest`, `--help`, `--version`.

## Compatibility matrix

| Area | Prometheus | cprometheus | Notes / gap |
| --- | --- | --- | --- |
| Text exposition parsing | full 0.0.4 | ✅ supported | HELP/TYPE, escapes, NaN/Inf, timestamps, line-numbered errors |
| OpenMetrics 1.0 (`# UNIT`, `# EOF`, exemplars) | yes | ❌ not implemented | rejects unknown `# TYPE`; ignores other comments |
| Scrape HTTP client | HTTP/1.1, HTTPS, auth, gzip | HTTP/1.1 only | no TLS, basic auth, bearer tokens, proxy or gzip (request advertises identity) |
| Target discovery | static + DNS/SD/Kubernetes | static only | `static_configs` with `targets`, `labels`, `job_name`, `scrape_interval`, `scrape_timeout`, `metrics_path` |
| Config file | full YAML | subset | the scrape_configs subset above; other YAML keys are ignored |
| Target labels on samples | `job`, `instance`, static labels | ✅ | conflicts follow `honor_labels: false` (target label wins, scraped label renamed `exported_<name>`) |
| Sample timestamps | scrape time by default, `honor_timestamps` | scrape time | exposed timestamps are accepted by the parser but not stored |
| Storage | local TSDB blocks/WAL, remote read/write | in-memory ring buffers | no persistence/WAL, no remote storage |
| Retention | time-based | samples-per-series | `--retention-points` (default 720), max 2048 |
| Limits | configurable | fixed caps | 1024 series, 12 labels/series, 64 targets, 8 MiB scrape body, 256 KiB query AST |
| Selectors & matchers | full | ✅ `= != =~ !~`, `__name__` | POSIX ERE anchored (`^(pat)$`) |
| Range functions | rate, irate, increase, delta, many others | ✅ `rate`, `irate`, `increase`, `delta` | simple counter-reset handling; no extrapolation window like Prometheus `rate` |
| Aggregations | all operators + `topk/quantile/...` | ✅ `sum avg min max count` + `by`/`without` | no `topk`, `bottomk`, `quantile`, `group`, `count_values` |
| Binary operators | full vector matching | scalar arithmetic only | `vector op scalar` / `scalar op vector` / `scalar op scalar`; vector-vector matching (`on`, `ignoring`, `group_left`) rejected with a clear error |
| Comparisons / set ops | `== != > < >= <=`, `and/or/unless` | ❌ not implemented | parse error |
| `bool`, `@` modifier, subqueries | yes | ❌ not implemented | `offset` is supported |
| Query lookback | 5m | 5m | fixed |
| API query/series/labels/targets | full | ✅ Prometheus JSON shapes | `query_range` capped at 500 points and 256 series per response |
| Rule evaluation / alerting | yes | ❌ out of scope | — |
| Service discovery, federation, remote write | yes | ❌ out of scope | — |
| Self-instrumentation `/metrics` | yes | ✅ | plus every stored series' latest value |
| Web UI | built-in React UI | basic single-page UI | query box, result table, targets, metric list |
| Config hot reload (`SIGHUP`) | yes | ❌ | restart to reload config |
| Platforms | Linux/macOS/Windows | macOS arm64 tested, Linux documented | C+ 0.4.0-alpha ships Windows x64/arm64 archives; `build.ps1` runs when `c+` is on PATH (Windows not exercised here) |

## Build

```sh
# macOS / Linux (needs c+ 0.4.0-alpha on PATH or at ~/.capy/work/cplus-sdk/bin/c+)
./build.sh            # → bin/cprometheus and dist/cprometheus-macos-arm64

# Windows (PowerShell; use the c+.exe from the C+ 0.4.0-alpha Windows archive)
powershell -File build.ps1
```

The release binary is built with `c+ src/cprometheus.cp --release
--sanitize=none` — the compiler's default safe mode stays enabled, only the
Homebrew UBSan dylib is dropped so the binary is self-contained.

## Run

```sh
# 1. collect itself (default target is its own /metrics)
./bin/cprometheus serve --listen 127.0.0.1:9090

# 2. scrape another target every second
./bin/cprometheus serve --listen 127.0.0.1:9090 --target 127.0.0.1:9100 --scrape-interval 1s

# 3. use a config file (see examples/scrape-config.yaml)
./bin/cprometheus serve --config examples/scrape-config.yaml --listen 127.0.0.1:9090
```

Then open `http://127.0.0.1:9090/` for the UI, or query the API:

```sh
curl -s 'http://127.0.0.1:9090/api/v1/query?query=up'
curl -s -G 'http://127.0.0.1:9090/api/v1/query' \
  --data-urlencode 'query=sum by (job) (rate(http_requests_total[1m]))'
curl -s -G 'http://127.0.0.1:9090/api/v1/query_range' \
  --data-urlencode 'query=http_requests_total' \
  --data-urlencode "start=$(date -v-5M +%s)" --data-urlencode "end=$(date +%s)" \
  --data-urlencode 'step=15s'
```

### CLI

```sh
cprometheus --help | --version | --selftest
cprometheus serve   [--config FILE] [--listen HOST:PORT] [--target URL]...
                    [--scrape-interval 15s] [--scrape-timeout 10s]
                    [--retention-points 720] [--verbose]
cprometheus scrape  URL [--format text|json] [--timeout 5s]
cprometheus parse   [FILE|-] [--format text|json]
cprometheus query   [--url http://127.0.0.1:9090] [--time 1700000000] EXPR
cprometheus query   [--url URL] --start T --end T --step 15s EXPR
cprometheus targets [--url URL]
cprometheus bench   [--samples N] [--series N] [--queries N]
```

Examples:

```sh
$ cprometheus parse examples/metrics.txt
parsed: examples/metrics.txt
samples: 3  families: 2  lines: 5
types: counter=1 gauge=0 histogram=0 summary=0 untyped=1
req_total{job="api",method="GET"} 42
req_total{job="api",method="POST"} 3.5 1700000000000
temp_c{room="lab"} 21.5

$ cprometheus query --url http://127.0.0.1:9090 'sum by (job) (http_requests_total)'
{"status":"success","data":{"resultType":"vector","result":[{"metric":{"job":"target"},"value":[1798244140.091,"243"]}]}}
```

`parse` and `scrape` also emit machine-readable JSON (`--format json`), and
report line-numbered errors with exit code 1 on invalid input.

### Configuration subset

```yaml
global:
  scrape_interval: 15s
  scrape_timeout: 10s
scrape_configs:
  - job_name: 'node'
    scrape_interval: 5s
    metrics_path: /metrics
    static_configs:
      - targets: ['127.0.0.1:9100']   # host:port, or http://host:port/path
        labels:
          env: dev
```

Durations accept `ms`, `s`, `m`, `h`, `d`, `w`, `y` and compounds (`1m30s`).
`scheme: https` is rejected with a config error rather than silently ignored.

## Served routes

| Route | Description |
| --- | --- |
| `GET /` | Web UI (`/?q=<expr>` runs a query on load) |
| `GET /metrics` | Self-instrumentation exposition |
| `GET /-/healthy`, `GET /-/ready` | Liveness and readiness probes |
| `GET/POST /api/v1/query` | Instant PromQL query (`query`, `time`) |
| `GET/POST /api/v1/query_range` | Range query (`query`, `start`, `end`, `step`) |
| `GET /api/v1/series?match[]=...` | Series label sets matching selectors |
| `GET /api/v1/labels` | Label names |
| `GET /api/v1/label/<name>/values` | Label values |
| `GET /api/v1/targets` | Scrape targets with health, last error, scrape URL |
| `GET /api/v1/status/tsdb` | TSDB and scrape statistics |
| `GET /api/v1/status/buildinfo` | Version information |

## Design limits and decisions

- **In-memory only** — matches the scope; a restart starts empty. The TSDB is
  capped at 1024 series and `--retention-points` (default 720, max 2048) samples
  per series; eviction drops the oldest sample.
- **Scrape worker** — one background thread with a mutex around the TSDB;
  targets are scraped sequentially, each with its own timeout.
- **HTTP server** — one request per connection with `Connection: close`
  (keeps the implementation small; see benchmark notes).
- **Out-of-order samples** — rejected and counted in
  `cprometheus_samples_rejected_total` (Prometheus also rejects them).
- **`rate()` semantics** — `(last - first + resets) / (last_ts - first_ts)`
  over the selected range, with counter resets added back; Prometheus's
  extrapolation to the range boundary is not reproduced. `increase()` returns
  the counter increase without extrapolation. Tests pin these semantics.
- **Series identity** — canonical sorted `name="value"` string, hashed and
  looked up in an open-addressing table.

## Tests

```sh
python3 -m unittest tests/cprometheus/test_cprometheus.py -v
# or through the repo runner
scripts/test-all.sh cprometheus
```

39 end-to-end tests cover unit-level parsing, integration of scrape → TSDB →
PromQL, the HTTP API and UI, the config file, and negative paths (invalid
exposition, HTTP errors, timeouts, unreachable targets, malformed queries,
invalid flags). `cprometheus --selftest` runs an additional 87 in-binary checks
(parser, TSDB, PromQL, URL/query-string helpers) with no I/O.

## Benchmarks

Measured on the M2 MacBook Pro (arm64), no network (all servers on 127.0.0.1);
full table and notes in [benchmarks/cprometheus/results.md](../../benchmarks/cprometheus/results.md).
Reproduce with `python3 benchmarks/cprometheus/bench.py --write`.

| Measurement | Result |
| --- | ---: |
| Exposition parse throughput | 915,755 samples/s (57.4 MB/s) — 11.0× the Python reference parser (83,462 samples/s) |
| TSDB append rate | 290,741 samples/s (500 series, 200k samples) |
| `rate(...[1m])` + `sum` query (in-process) | 2.1 ms best, 11.1 ms avg over 500 series |
| Instant selector (HTTP round trip) | 0.30 ms p50 |
| First scrape after launch | 42.6 ms |
| Server RSS after workload | 6.0 MB |

## Screenshots

- [docs/screenshots/cprometheus/webui.png](../../docs/screenshots/cprometheus/webui.png) — web UI showing
  `sum by (job) (http_requests_total)` and the target table.
- [docs/screenshots/cprometheus/terminal.png](../../docs/screenshots/cprometheus/terminal.png) — CLI session
  (`--version`, `--selftest`, `parse`, `scrape`, `query`, `targets`).

## Layout

```
apps/cprometheus/
  src/cprometheus.cp      full implementation (parser, TSDB, PromQL, HTTP, UI, CLI)
  examples/               sample exposition file and scrape config
  build.sh, build.ps1, run.sh
  dist/cprometheus-macos-arm64
tests/cprometheus/        Python end-to-end tests + README
benchmarks/cprometheus/   bench.py + measured results.md
docs/screenshots/cprometheus/  terminal.png, webui.png
```
