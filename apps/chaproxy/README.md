# chaproxy — HTTP + TCP load balancer in Modern C+

`chaproxy` is a single-binary layer-7 / layer-4 load balancer written in Modern C+ (`c+ 0.3.3-alpha`,
default safe mode). It fronts one or more upstream pools, balances traffic with **smooth weighted
round-robin** or **least-connections**, runs **active health checks** on the same `poll()` loop as
traffic, **retries** failed attempts on another upstream, enforces connect / response / idle
**timeouts**, routes HTTP requests by longest path prefix, and serves a **stats endpoint** in human
text, JSON and Prometheus formats.

It is one statically-linked native binary (≈219 KB) with no runtime dependencies beyond libc — no
nginx, no Python, no config generators.

![chaproxy terminal session: config check, round-robin requests, stats, and health-check ejection](../../docs/screenshots/chaproxy/session.png)

## Why C+

- **One event loop, no thread-per-connection.** Every client, upstream socket and health probe is a
  non-blocking descriptor driven by a single `poll()` loop, so idle connections and slow upstreams
  never block other requests.
- **Small and inspectable.** The whole proxy — parser, balancer, health checker, stats — is ~3,300
  lines of Modern C+ in five headers plus one `.cp` entry point, compiled through the C+ safety
  analyser (nullability, bounds checks, owned buffers) to a 219 KB release binary that idles at a
  few MB of RSS.
- **Deterministic failover.** Requests are buffered before an upstream is chosen, so a failed
  attempt can be retried safely on the next server; responses are parsed for their framing and
  streamed back with hop-by-hop headers rewritten.

## Feature matrix

| Capability | Status | Notes |
| --- | --- | --- |
| HTTP reverse proxy (HTTP/1.0 + HTTP/1.1) | ✅ | request buffering, response streaming, `Content-Length` / chunked / until-close framing |
| TCP / L4 byte relay | ✅ | `mode tcp`, bidirectional relay with half-close propagation |
| Round-robin balancing | ✅ | smooth weighted round-robin (`weight=N` per server, 1–100) |
| Least-connections balancing | ✅ | rotating tie-break so equal-load servers share traffic evenly |
| Per-pool algorithm override | ✅ | `upstream app algorithm=least_connections` |
| Path routing (longest prefix) | ✅ | `route /api/ api_pool`, HTTP mode only |
| Active health checks | ✅ | HTTP status probe or TCP connect probe, separate thresholds, non-blocking |
| Passive ejection / recovery | ✅ | health state machine: `unhealthy_threshold` failures eject, `healthy_threshold` successes restore |
| `fail_open` | ✅ | default on: when no server is healthy, all servers are still used; off → `503` |
| Retries / failover | ✅ | connect errors retried for any method; errors after send retried for idempotent methods (or `retry_all_methods true`); stale pooled connections retried without spending the budget |
| Timeouts | ✅ | `connect_timeout_ms`, `response_timeout_ms`, `idle_timeout_ms` |
| Client keep-alive | ✅ | persistent connections with `Keep-Alive: timeout=…`, pipelined requests answered in order |
| Upstream keep-alive pool | ✅ | idle upstream connections are reused per server, up to 16 each (`upstream_keepalive`) |
| Chunked request bodies | ✅ | de-chunked, trailers consumed, forwarded with a `Content-Length` |
| `Expect: 100-continue` | ✅ | proxy sends `100 Continue` before reading the body |
| Forwarding headers | ✅ | `X-Forwarded-For` (merged), `X-Forwarded-Host`, `X-Forwarded-Proto`, `Via` |
| Request / response observability headers | ✅ | `X-Chaproxy-Upstream`, `X-Chaproxy-Attempts`, `X-Chaproxy-Version` |
| `preserve_host` | ✅ | default on; `false` rewrites `Host` to the upstream address |
| Stats endpoint | ✅ | dedicated `stats_listen` and/or in-band `stats_path`; `/stats`, `/stats.json`, `/metrics`, `/health` |
| Stats auth token | ✅ | optional bearer token (`Authorization: Bearer …` or `?token=…`) |
| Request-smuggling guards | ✅ | duplicate/conflicting `Content-Length`, `CL`+`TE`, obsolete line folding, non-chunked `TE` rejected |
| `--selftest` | ✅ | 118 in-process checks (config, parsers, chunk decoding, balancing, health, rewrites, stats) |
| TLS termination | ❌ | not implemented — terminate TLS in front (stunnel/nginx) or use `mode tcp` pass-through |
| HTTP/2, HTTP/3, WebSocket upgrade | ❌ | HTTP/1.x only; `Upgrade` is stripped. WebSockets can be proxied with `mode tcp` |
| Upstream health-check TLS / custom methods | ❌ | probes are plain `GET` (HTTP) or TCP connect |
| Dynamic config reload (SIGHUP) | ❌ | restart to apply a new config |
| Sticky sessions / session affinity | ❌ | not implemented |
| DNS re-resolution of upstreams | ❌ | upstream names are resolved once at startup |
| Windows native build | ❌ | POSIX sockets + `poll()`; use WSL2 (see below) |

## Compatibility matrix

| Area | Supported | Honest gaps |
| --- | --- | --- |
| Client protocol | HTTP/1.0, HTTP/1.1, origin-form and absolute-form request targets, keep-alive, pipelining, chunked bodies, `Expect: 100-continue` | HTTP/0.9, HTTP/2+, CONNECT tunnelling, `Upgrade` (is stripped) |
| Methods | any token method (GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS, TRACE, arbitrary) | `HEAD`/`204`/`304` responses correctly carry no body |
| Request framing | `Content-Length`, `Transfer-Encoding: chunked` (decoded to `Content-Length`) | other transfer codings → `501`; bodies are buffered up to `max_body_bytes` (default 8 MiB) → `413` beyond |
| Response framing | `Content-Length`, chunked (streamed and scanned for the terminal chunk), connection-close | responses without a length force `Connection: close` on the client |
| Header handling | hop-by-hop headers stripped and regenerated (`Connection`, `Keep-Alive`, `Proxy-Connection`, `TE`, `Trailer`, `Transfer-Encoding` on requests, `Upgrade`); case-insensitive lookups; up to 100 headers / 32 KiB head | header values are forwarded verbatim (no rewriting); obsolete folded headers are rejected with `400` |
| Balancing | smooth weighted round-robin; least-connections (`active` = in-flight requests in HTTP mode, open relayed connections in TCP mode) | no random / hash / consistent-hash / IP-hash algorithms |
| Retries | connect refused/reset → next server; response errors/timeouts before headers → next server only for idempotent methods (GET/HEAD/OPTIONS/PUT/DELETE/TRACE) unless `retry_all_methods true`; never retries after response bytes were sent | no retry on upstream 5xx status codes (statuses pass through unchanged) |
| Health checks | HTTP `GET <path>` expecting a status (default 200; `0` = any 2xx) or TCP connect; per-server thresholds; probes time out after `health_check_timeout_ms`; a server marked unhealthy closes its pooled connections | no passive health (live traffic failures do not eject a server — only active probes do); probes all start healthy and need `healthy_threshold` successes only after being marked unhealthy |
| TCP mode | raw byte relay, half-close propagation, retry on connect failure, idle timeout, same pools/health checks (TCP probes by default) | connect-then-close upstreams are not detected by TCP health probes (connect succeeds) |
| Stats | `/stats` text, `/stats.json`, `/metrics` (Prometheus text 0.0.4), `/health`; counters for requests, retries, failures, status classes, bytes, per-server latency sums, health checks; optional bearer token | no histograms (only sum/count/avg latency); no per-route breakdown |
| Config | line-oriented directives with `#` comments, quoted values, line-numbered errors, `--check` validation | no includes, no environment-variable expansion, no reload |
| Platforms | macOS arm64, Linux x86_64 / aarch64 (POSIX) | Windows: `build.ps1` explains it is unsupported natively (POSIX sockets / `poll()`); run under WSL2 |

## Build and run

```sh
bash apps/chaproxy/build.sh                  # macOS / Linux -> bin/chaproxy, dist/chaproxy-<os>-<arch>
apps/chaproxy/bin/chaproxy --selftest        # in-process unit suite
apps/chaproxy/bin/chaproxy --config chaproxy.conf --check
apps/chaproxy/bin/chaproxy --config chaproxy.conf
```

The release binary for macOS arm64 is committed at `apps/chaproxy/dist/chaproxy-macos-arm64`
(built with `--release --default --sanitize=none`).

**Windows:** `build.ps1` prints the reason native Windows is not supported (POSIX sockets, `poll()`,
non-blocking `connect` with `EINPROGRESS`, `shutdown()` half-close semantics) and exits non-zero.
Use WSL2 with the Linux build. The C+ SDK does not ship a native Windows compiler binary for
v0.3.3-alpha either (see `docs/BUILDING.md`).

## Configuration

A minimal config:

```conf
listen 127.0.0.1:8080
stats_listen 127.0.0.1:8090

upstream app
  server 127.0.0.1:9001
  server 127.0.0.1:9002 weight=2

route / app
```

### Directives

| Directive | Default | Meaning |
| --- | --- | --- |
| `listen <host:port>` | required (port 8080 if omitted) | client listener address (`host` may be a name, `0.0.0.0`, or empty for all interfaces) |
| `mode http\|tcp` | `http` | HTTP reverse proxy or raw TCP relay |
| `algorithm round_robin\|least_connections` | `round_robin` | balancing algorithm (can also be set per pool) |
| `retries <0..10>` | `1` | retries after the first attempt |
| `connect_timeout_ms` | `1000` | upstream TCP connect timeout |
| `response_timeout_ms` | `5000` | time allowed for the response head after a request is sent |
| `idle_timeout_ms` | `30000` | client keep-alive timeout, TCP relay inactivity timeout, streaming stall timeout |
| `max_connections <1..4096>` | `512` | client connection slots |
| `max_body_bytes` | `8388608` | request body buffer cap (chunked bodies are decoded against it) |
| `keepalive true\|false` | `true` | allow keep-alive towards clients |
| `upstream_keepalive true\|false` | `true` | pool idle upstream connections per server (16 each) |
| `preserve_host true\|false` | `true` | forward the client `Host`; `false` sends the upstream address |
| `retry_all_methods true\|false` | `false` | retry after send even for non-idempotent methods |
| `health_check_interval_ms` | `2000` | probe period, `0` disables active checks |
| `health_check_timeout_ms` | `500` | per-probe timeout (connect + send + read) |
| `health_check_protocol http\|tcp\|auto` | `auto` | `auto` = HTTP in http mode, TCP in tcp mode |
| `health_check_path /path` | `/health` | HTTP probe request path |
| `health_check_host <name>` | server address | `Host` header for HTTP probes |
| `health_check_expected_status` | `200` | expected status, `0` = any 2xx |
| `healthy_threshold` / `unhealthy_threshold` | `2` / `2` | consecutive probe results to flip a server's state |
| `fail_open true\|false` | `true` | use all servers when none is healthy |
| `stats_listen <host:port>\|off` | off | dedicated admin listener |
| `stats_path <path>\|""` | `/__chaproxy/stats` | in-band stats path on the main listener (`""` disables) |
| `stats_token <token>` | none | require `Authorization: Bearer <token>` (or `?token=`) on stats endpoints; `/health` stays open |
| `upstream <name> [algorithm=…]` | — | start an upstream pool |
| `server <host:port> [weight=N]` | weight 1 | add a server to the current pool; `weight` 1–100 |
| `route <prefix> <upstream>` | `/` → first pool | HTTP path prefix → pool (longest prefix wins) |

`--check` validates the file (including DNS resolution of every server address) and prints a
one-line summary; errors carry the line number and exit code 2.

## Usage examples

Round-robin HTTP with health checks and a stats listener:

```sh
apps/chaproxy/bin/chaproxy --config chaproxy.conf --verbose &
curl -si http://127.0.0.1:8080/hello
curl -s  http://127.0.0.1:8090/stats
curl -s  http://127.0.0.1:8090/metrics | grep chaproxy_server_healthy
```

Path routing to two pools, least-connections for the API pool:

```conf
listen 127.0.0.1:8080
algorithm round_robin
upstream web
  server 127.0.0.1:9001
  server 127.0.0.1:9002
upstream api algorithm=least_connections
  server 127.0.0.1:9101
  server 127.0.0.1:9102
route / api
route /static/ web
route / web
```

TCP relay (e.g. a database or WebSocket listener) with TCP health checks:

```conf
listen 0.0.0.0:6432
mode tcp
upstream postgres
  server 10.0.0.11:5432
  server 10.0.0.12:5432
```

Ready-to-run sample configs live in `apps/chaproxy/examples/` (`http.conf`, `routing.conf`,
`tcp.conf`).

## Stats endpoints

| Endpoint | Content |
| --- | --- |
| `GET /stats` | human-readable summary: requests, status classes, bytes, per-pool and per-server counters |
| `GET /stats.json` | machine-readable snapshot (see fields below) |
| `GET /metrics` | Prometheus text exposition 0.0.4 |
| `GET /health` (also `/healthz`) | `200 ok` liveness probe (no token required) |
| `GET /` | index of admin endpoints |

`stats.json` structure:

```json
{
  "version": "0.1.0", "mode": "http", "algorithm": "round_robin", "listen": "127.0.0.1:8080",
  "uptime_ms": 1200, "uptime_seconds": 1.2,
  "config": { "retries": 2, "connect_timeout_ms": 1000, "response_timeout_ms": 5000, "...": "..." },
  "requests": { "total": 4, "succeeded": 4, "failed": 0, "retries": 0, "client_errors": 0, "upstream_errors": 0, "in_flight": 0 },
  "connections": { "total": 4, "active": 0, "accepts": 4 },
  "bytes": { "client_in": 431, "client_out": 1260, "upstream_out": 872, "upstream_in": 744, "tcp_client_to_upstream": 0, "tcp_upstream_to_client": 0 },
  "status_classes": { "2xx": 4, "3xx": 0, "4xx": 0, "5xx": 0 },
  "tcp": { "connections": 0, "failures": 0 },
  "pools": [
    { "name": "backend", "algorithm": "round_robin", "requests": 4, "succeeded": 4, "failed": 0, "retries": 0, "in_flight": 0,
      "servers": [
        { "address": "127.0.0.1:19101", "weight": 1, "healthy": true, "state": "healthy", "active": 0,
          "requests": 2, "failures": 0, "retries": 0, "bytes_in": 436, "bytes_out": 372,
          "avg_latency_ms": 0.48, "health_checks": 2, "health_failures": 0, "consecutive_failures": 0,
          "state_changes": 0, "last_check_age_ms": 212,
          "status_2xx": 2, "status_3xx": 0, "status_4xx": 0, "status_5xx": 0 }
      ] }
  ]
}
```

Prometheus metric names: `chaproxy_build_info`, `chaproxy_uptime_seconds`,
`chaproxy_requests_total`, `chaproxy_requests_succeeded_total`, `chaproxy_requests_failed_total`,
`chaproxy_request_retries_total`, `chaproxy_client_errors_total`, `chaproxy_upstream_errors_total`,
`chaproxy_connections_total`, `chaproxy_connections_active`, `chaproxy_requests_in_flight`,
`chaproxy_response_status_total{class="2xx|3xx|4xx|5xx"}`, `chaproxy_bytes_total{direction=…}`,
`chaproxy_pool_requests_total{pool}`, `chaproxy_pool_requests_failed_total{pool}`,
`chaproxy_pool_retries_total{pool}`, `chaproxy_server_healthy{pool,server}`,
`chaproxy_server_active_connections{pool,server}`, `chaproxy_server_requests_total{pool,server}`,
`chaproxy_server_failures_total{pool,server}`, `chaproxy_server_retries_total{pool,server}`,
`chaproxy_server_health_checks_total{pool,server}`, `chaproxy_server_health_failures_total{pool,server}`,
`chaproxy_server_latency_seconds_sum{pool,server}`, `chaproxy_server_latency_seconds_count{pool,server}`.

## Error responses generated by the proxy

| Status | When |
| --- | --- |
| `400 Bad Request` | malformed request line/headers, missing `Host` on HTTP/1.1, bad or conflicting `Content-Length`, `Content-Length` + `Transfer-Encoding`, duplicate `Host`, malformed chunked body |
| `404 Not Found` | no `route` matches the request path (HTTP mode) |
| `401 Unauthorized` | stats endpoint called without the configured token |
| `413 Payload Too Large` | request body exceeds `max_body_bytes` |
| `431 Request Header Fields Too Large` | header block exceeds 32 KiB |
| `500 Internal Server Error` | allocation failure (never observed in tests) |
| `501 Not Implemented` | `Transfer-Encoding` other than `chunked` |
| `502 Bad Gateway` | upstream connect refused, reset before a response, malformed or oversized response head, or response aborted mid-body |
| `503 Service Unavailable` | no eligible upstream (`fail_open false` and all unhealthy) or connection table full |
| `504 Gateway Timeout` | connect timeout or response-head timeout |

Error bodies are `text/plain` lines of the form `<status> <reason>: <detail>\n`; responses are sent
with `Connection: close`.

## HTTP behavior in detail

- **Request path**: each request head and body are buffered (`max_body_bytes`) before routing, so a
  retry never has to replay a client socket. Requests are forwarded with `Connection: keep-alive`
  (or `close` with `upstream_keepalive false`) and one `Content-Length`.
- **Header rewrite**: hop-by-hop headers are dropped; `Host` is preserved unless `preserve_host
  false`; `X-Forwarded-For` merges the client IP; `X-Forwarded-Host`, `X-Forwarded-Proto: http` and
  `Via: 1.1 chaproxy` are added.
- **Response rewrite**: the status line is normalised to `HTTP/1.1`, hop-by-hop headers are dropped,
  and `Connection` / `Keep-Alive` are regenerated from the client's keep-alive wish and the
  response framing. `X-Chaproxy-Upstream` names the server that answered and `X-Chaproxy-Attempts`
  counts the attempts it took.
- **Streaming**: headers are parsed, then the body is streamed; chunked responses are scanned for the
  terminating chunk so the client connection stays reusable. Backpressure pauses upstream reads
  when 256 KiB is queued for the client.

## Tests

```sh
python3 -m unittest discover -s tests/chaproxy -p 'test_*.py'
# or through the repo runner:
scripts/test-all.sh chaproxy
```

121 end-to-end tests in four suites (all on loopback, no network):

- `tests/chaproxy/test_chaproxy_cli.py` — 39 tests: `--help`, `--version`, `--selftest`, `--check`,
  config validation (22 negative cases), bind failures, SIGTERM/SIGINT graceful shutdown.
- `tests/chaproxy/test_chaproxy_http.py` — 52 tests: round-robin, weights, least-connections,
  longest-prefix routing, POST bodies, chunked requests, `Expect: 100-continue`, HEAD, keep-alive,
  HTTP/1.0, absolute-form targets, pipelined requests, 1 MiB responses, 512 KiB uploads, status
  pass-through, upstream keep-alive reuse and disabling, stats endpoints (text/JSON/Prometheus),
  in-band stats path, token auth, and 16 negative request cases.
- `tests/chaproxy/test_chaproxy_failover.py` — 13 tests: retry on refused/dropped connections,
  retry budget exhaustion, POST retry policy, response-timeout retry, 504 without retry, connect
  timeout, truncated responses, idle client timeout.
- `tests/chaproxy/test_chaproxy_health.py` — 7 tests: ejection after failed probes, recovery,
  custom probe path / expected status / any-2xx, disabled probes, `fail_open` on/off, TCP probes.
- `tests/chaproxy/test_chaproxy_tcp.py` — 10 tests: TCP round-robin, 256 KiB payload integrity,
  streaming, half-close, idle timeout, least-connections, failover, all-down close, stats.

Plus `apps/chaproxy/bin/chaproxy --selftest` (118 in-process checks: config parser and 22 rejection
cases, address parsing, weighted round-robin sequence, least-connections selection and tie-break,
exclusion/fail-open, route prefix matching, HTTP request parsing (17 cases), chunked decoder (7
cases), request/response header rewriting, and stats renderers).

## Benchmarks

Full numbers and methodology: [benchmarks/chaproxy/results.md](../../benchmarks/chaproxy/results.md)
(reproduce with `python3 benchmarks/chaproxy/bench.py`).

| Scenario | Result |
| --- | --- |
| HTTP proxy vs direct upstream (2000 keep-alive requests, 8 clients, Python upstream) | chaproxy **1,769 req/s** vs direct **5,612 req/s** — 3.17× slower (your editable sub-experiment moved with machine load; observed 1.7–2.4k vs 3.8–6.4k) |
| Failover (dead upstream first, `retries 1`) | every request answered `200`; 762 req/s vs 3,612 req/s on a healthy single upstream; retry recorded per dead-server hit |
| TCP relay, 16 MiB echo round-trip | **276.3 MiB/s** vs **296.1 MiB/s** direct (~7 % overhead) |
| Reverse proxy latency (p50 / p95 / p99) | 1.33 ms / 7.29 ms / 79.4 ms vs 0.60 ms / 2.42 ms / 4.32 ms direct |
| Binary size / RSS | **218,568 bytes**; **5,808 KB** RSS after the HTTP run, **7,600 KB** while relaying 16 MiB |

The HTTP gap is the cost of a user-space HTTP/1.1 proxy hop on a loaded shared machine plus the
Python test upstream; IPC/sendfile-based proxies would be faster.

## Design notes and gaps

- The HTTP parser is implemented in `src/http.hp` (strict request/response head parsing, chunked
  decoder, header rewriting) because the planned shared `cnginx` parser was not on `develop` when
  this app was written. Swapping it for a shared parser later only touches `http.hp`.
- Requests are buffered whole before dispatch: this buys safe retries and chunked→length
  translation, at the cost of memory for large uploads (bounded by `max_body_bytes`) and no
  streaming request bodies.
- No TLS, no sticky sessions, no config reload yet (see the compatibility matrix).
- `mode tcp` does not detect "accept then immediately close" upstreams through TCP probes (a TCP
  connect succeeds); configure an HTTP probe against such a service instead.
