# stillroom — a minimal HTTP/1.1 JSON backend in C+

`stillroom <port>` starts a single-threaded, allocation-free HTTP/1.1 JSON
server with a small route table. Every request is served out of one preallocated
**request arena** that is reset (not freed) after the response, so steady-state
request handling does no heap allocation and the resident set stays flat.

```
$ stillroom 8080
stillroom listening on http://127.0.0.1:8080  arena=65536 bytes
$ curl -s localhost:8080/health
{"status":"ok","uptime_ms":12}
$ curl -s -X POST -d '{"name":"widget","value":42}' localhost:8080/api/items
{"created":{"id":1,"name":"widget","value":42,"created_ms":1798193672357}}
```

![stillroom routes](../../docs/screenshots/stillroom-backend/routes.png)

## Routes

| Method | Path | Response |
| --- | --- | --- |
| `GET` | `/` | service + route index |
| `GET` | `/health` | `{"status":"ok","uptime_ms":N}` |
| `GET` | `/api/items` | `{"items":[...],"count":N}` |
| `POST` | `/api/items` | body `{"name":"x","value":42}` → `201 {"created":{...}}` |
| `GET` | `/api/items/<id>` | `{"item":{...}}` or `404` |
| `DELETE` | `/api/items/<id>` | `{"deleted":true}` or `404` |
| `GET` | `/api/bench?n=100000` | integer benchmark: `n`, `elapsed_us`, `ops_per_sec`, `checksum` |
| `GET` | `/api/stats` | request counters + **request-arena** usage |

Errors are JSON: `{"error":"not found","status":404}` (400 malformed request,
404 unknown path or item, 405 wrong method, 413 body too large).

## Design

* **Request arenas** — one bump allocator (`--arena=<bytes>`, default 64 KB)
  for the whole process: it is reset at the start of every request, so all
  per-request strings (path, query, JSON body fragments) are reclaimed in O(1)
  with no `free()`. `/api/stats` reports `capacity`, `high_water`, `used_now`,
  `resets` (== requests) and `overflows` (0 in normal operation). If a request
  would overflow the arena the handler answers `500 {"error":"request too large for the arena"}` and the arena is still reset.
* **No heap in the hot path** — the server touches no `malloc` at all: the
  request arena comes from the stdlib arena reservation, responses from
  arena-backed CTL strings, and the connection table is static storage.
* **Event loop** — one `poll()` over the listener and up to 128 connections,
  non-blocking sockets, per-connection input/output buffers, keep-alive by
  default for HTTP/1.1 (`Connection: close` and HTTP/1.0 close instead), plus
  pipelined requests.
* **Items** — a fixed in-memory table (`MAX_ITEMS = 256`), not persisted:
  stillroom is a backend skeleton, not a database (see `cplusdb` for that).
* **Items' POST** reads `name` (bounded to 63 bytes) and an optional integer
  `value` (default 0) from a flat JSON object.

## Modern C+

The implementation is Modern C+ in the default compiler mode (no `--legacy-c`):
`src/stillroom.cp` builds against the C+ SDK stdlib rather than plain-C
patterns.

* **Arena** — `RequestArena` wraps a `stdlib_arena` (`stdlib/arena.hp`):
  `stdlib_arena_init` sizes the block, `stdlib_arena_alloc` carves zeroed bytes
  (refusal is a counted overflow) and `stdlib_arena_do_reset` rewinds it once
  per request.
* **Containers** — the item table is a `vector<Item, arena>` from
  `stdlib/ctl/vector.hp` inside the `ItemStore` class, and every JSON response
  (body and header) is built in an arena-backed `string<arena>` from
  `stdlib/ctl/string.hp` inside the `Json` class. Routes are matched with a
  `string_view` (`stdlib/string.hp`).
* **Lifetimes** — `RequestArena`, `ItemStore`, `Json` and `Stillroom` are
  classes with constructors and `drop()`; the per-request `Json` builders are
  dropped after each response and the arena is released when `Stillroom` leaves
  `main`.
* The connection table is a static `Conn[MAX_CONNS]` array, so the server
  performs no heap allocation at all (the arena is a stdlib VM reservation).

## Build

```sh
./build.sh          # macOS / Linux: c+ build src/stillroom.cp --release -o bin/stillroom
./build.ps1         # Windows: NOT SUPPORTED — see build.ps1 (POSIX poll/sockets)
```

Only libc and POSIX sockets are used; there is no dependency on any HTTP library.
`build.ps1` documents that the POSIX `poll()` loop would need a Winsock port and
points to WSL.

## Run

```
stillroom <port> [--host=127.0.0.1] [--arena=65536] [--verbose]
```

```sh
./bin/stillroom 8080
curl -s localhost:8080/health
curl -s -X POST -d '{"name":"widget","value":42}' localhost:8080/api/items
curl -s localhost:8080/api/items/1
curl -s -X DELETE localhost:8080/api/items/1
curl -s 'localhost:8080/api/bench?n=1000000'
curl -s localhost:8080/api/stats
```

## Tests

```sh
python3 -m pytest tests/stillroom-backend -q      # 24 tests
```

The suite starts the real binary on a free port and speaks HTTP: routing,
method checks, JSON errors, items CRUD and validation, the bench endpoint,
arena counters (`resets == requests`, `high_water` bounded, zero overflows),
keep-alive, `Connection: close`, HTTP/1.0, pipelined requests, a body split
across packets, 24 concurrent connections, malformed requests, oversized
bodies, and process lifecycle (port in use, SIGTERM, `--arena`, usage errors).
See `tests/stillroom-backend/README.md`.

## Benchmark

`python3 benchmarks/stillroom-backend/bench.py --write` on an Apple M2
(macOS 27.2.1, Python 3.15.3). The baseline is a tiny Python
`ThreadingHTTPServer` serving the same `/health` JSON:

| Measurement | stillroom (C+) | Python ThreadingHTTPServer |
| --- | ---: | ---: |
| Spawn → first HTTP 200 (`/health`) | 14.1 ms | 87.6 ms |
| Resident set when idle | 11.75 MB | 21.0 MB |
| Resident set after the run | 11.6 MB | 17.7 MB |
| Sequential throughput (1 connection) | 8,205 req/s | 5,046 req/s |
| Sequential median latency | 64 µs | 106 µs |
| Sequential p99 latency | 1,198 µs | 1,619 µs |
| 8 concurrent connections | 20,703 req/s | 13,141 req/s |

RSS is measured with `ps -o rss=`; most of stillroom's 11.75 MB is the shared
system libraries the dynamic loader maps for any process — its own heap is the
64 KB arena plus a ~3 MB connection table. The `--arena` size and request
counters come from `/api/stats`. Full output: `benchmarks/stillroom-backend/results.md`.

## Screenshots

| | |
| --- | --- |
| ![routes](../../docs/screenshots/stillroom-backend/routes.png) | ![benchmark](../../docs/screenshots/stillroom-backend/benchmark.png) |
| every route via curl, including arena stats | startup/RSS/throughput vs the Python baseline |

## Notes from development

Two real bugs were found by the test suite and fixed: poll revents were being
applied to a connection slot that accept/removal had already reused (stale
`revents` → intermittent resets), and responses to `Connection: close` were
never flushed because the send loop skipped closing connections. The keep-alive
decision is now taken from the unmodified request head, and revents are attached
to the connection that was actually polled.
