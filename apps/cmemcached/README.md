# cmemcached — memcached-compatible cache server in Modern C+

`cmemcached` is an in-memory key/value cache server that speaks the **memcached
text protocol** over TCP. It is a real server: a single-threaded, non-blocking
`poll()` event loop, a chained hash table of items, per-slab-class LRU lists,
1 MiB slab pages drawn from a configurable memory budget, lazy expiry,
`flush_all`, CAS, atomic counters, `incr`/`decr` and the `stats` family — with
no third-party libraries, only POSIX sockets.

```
$ cmemcached -p 11211 -m 64
cmemcached 0.1.0 listening on 127.0.0.1:11211 (64 MB memory, max item 1048576 bytes, max 1024 connections, eviction on)

$ printf 'set greeting 0 0 5\r\nhello\r\nget greeting\r\n' | nc 127.0.0.1 11211
STORED
VALUE greeting 0 5
hello
END
```

## Why C+

- **Memory-safe by default.** The whole server is `.cp` compiled in the C+
  default safe mode (no `--legacy-c`). Every pointer that can be `NULL` is
  declared `CPLUS_NULLABLE` and checked, so the linked structures (hash chain,
  LRU lists, connection table) pass the compiler's nullability, lifetime and
  bounds analyses without escaping the checked subset.
- **No dependencies.** The binary links only libc: sockets, `poll()`, a hash
  table and the slab accounting are implemented in ~1,900 lines of C+.
- **A real, measured server.** The benchmark below compares it against a Python
  socket baseline on the same machine; 77 end-to-end tests and a 107-check
  `--selftest` drive the protocol, expiry, eviction and error paths.

## Features

| Area | What is implemented |
| --- | --- |
| Storage | `set`, `add`, `replace`, `append`, `prepend`, `cas` with flags, exptime and `noreply` |
| Retrieval | `get`, `gets` (CAS ids), `gat`, `gats` (get-and-touch), multi-key requests, pipelining |
| Mutation | `delete` (plus the legacy hold-time argument), `incr`, `decr` (uint64 wrap, floor at 0, memcached's space padding) |
| Lifetime | `touch`, relative TTL (≤ 30 days), absolute Unix timestamps, negative exptime, `flush_all [delay]` |
| Memory | slab classes (96 B · growth factor 1.25 up to the max item size), 1 MiB pages, per-class LRU eviction, `-M` no-eviction mode |
| Introspection | `stats`, `stats reset`, `stats items`, `stats slabs`, `stats sizes`, `stats settings`, `version`, `verbosity`, `quit` |
| Server | IPv4 + IPv6 listen, ephemeral ports (`-p 0`), connection limit (`-c`), `TCP_NODELAY`, graceful SIGINT/SIGTERM, `--help`, `--version`, `--selftest` |
| Limits | 250-byte keys, 1 MiB items (`-I`), keys with control characters or whitespace rejected like memcached |

## Build and run

Requires the C+ compiler `c+` v0.3.3-alpha on `PATH` (or `CPLUS=/path/to/c+`).

```sh
# macOS / Linux
cd apps/cmemcached
./build.sh                      # --release by default; also --debug
./bin/cmemcached                # 127.0.0.1:11211, 64 MB
./bin/cmemcached -p 11212 -m 256 -l 0.0.0.0
./bin/cmemcached --selftest
```

The release binary is copied to `apps/cmemcached/dist/cmemcached-macos-arm64`.
`build.sh` honours `CPLUS`, accepts `--release`/`--debug`, and prints the built
path as its last line.

The server also builds through the root script:

```sh
scripts/build-all.sh cmemcached
```

**Windows:** `build.ps1` is explicitly unsupported: the event loop and sockets
are POSIX (`poll`, `sys/socket.h`, `netinet/tcp.h`, `unistd.h`). Use WSL or a
Linux container with `./build.sh`.

## Command-line options

| Option | Meaning |
| --- | --- |
| `-p, --port <port>` | TCP port (default `11211`; `0` picks a free port and prints it) |
| `-l, --listen <addr>` | address to bind — IPv4 or IPv6 (default `127.0.0.1`, `0.0.0.0` for all) |
| `-m, --memory <MB>` | cache memory budget in MB (default `64`) |
| `-c, --conns <n>` | maximum simultaneous connections (default `1024`) |
| `-I, --max-item-size <sz>` | largest item, e.g. `512k`, `1m` (default `1m`, max `1m`) |
| `-f, --factor <factor>` | slab growth factor, 1.01–10 (default `1.25`) |
| `-n, --min-chunk <bytes>` | smallest slab chunk (default `96`) |
| `-M, --no-evict` | answer `SERVER_ERROR out of memory storing object` instead of evicting |
| `-t, --threads <n>` | accepted for memcached compatibility; the event loop is single-threaded |
| `-U <port>` | accepted for memcached compatibility; UDP is not implemented |
| `-v, --verbose` | log connections; `-vv` logs every command |
| `-V, --version` | print `cmemcached 0.1.0` |
| `-h, --help` | usage |
| `--selftest` | run the built-in self test suite and exit |

## Protocol compatibility matrix

The memcached text protocol as documented by
[docs.memcached.org/protocol.txt](https://github.com/memcached/memcached/blob/master/doc/protocol.txt).

| Command / feature | Status | Notes |
| --- | --- | --- |
| `set`, `add`, `replace`, `append`, `prepend`, `cas` | ✅ supported | `noreply` honoured; `append`/`prepend` keep the existing flags and expiry |
| `get`, `gets`, `gat`, `gats` | ✅ supported | multiple keys per request; `gets`/`gats` return the 64-bit CAS id |
| `delete [noreply]` (+ legacy `<hold>`) | ✅ supported | `DELETED` / `NOT_FOUND` |
| `incr`, `decr` | ✅ supported | uint64 wrap, floor at 0, shortened values padded with spaces like memcached |
| `touch` | ✅ supported | `TOUCHED` / `NOT_FOUND` |
| `flush_all [delay] [noreply]` | ✅ supported | delayed flush is lazy, flushed items are reclaimed on access |
| `stats`, `stats reset`, `stats items`, `stats slabs`, `stats sizes`, `stats settings` | ✅ supported | memcached field names; per-class slab counters |
| `version`, `verbosity`, `quit` | ✅ supported | `VERSION 0.1.0`, `OK`, connection close |
| Expiration (relative, absolute > 30 days, negative) | ✅ supported | same rule as memcached |
| LRU eviction + slab-class accounting | ✅ supported (simplified) | one LRU list per slab class; no hot/warm/cold segments, no segmented-LRU crawler |
| Max memory / `-M` | ✅ supported | pages are counted against the budget; `-M` fails writes with `SERVER_ERROR` |
| `stats conns`, `stats cachedump`, `stats detail` | ❌ not supported | answered with `ERROR` |
| Meta commands (`mg`, `ms`, `md`, `ma`, …) | ❌ not supported | `ERROR` |
| Binary protocol | ❌ not supported | text protocol only |
| UDP | ❌ not supported | `-U` accepted and ignored |
| SASL authentication | ❌ not supported | no `-S` option |
| `lru_crawler`, `watch`, `shutdown`, `slabs reassign/automove` | ❌ not supported | `ERROR` |
| Multi-threading (`-t`) | ❌ single-threaded | `-t` accepted for compatibility; one event loop |
| Daemonize (`-d`), pidfile, unix sockets, `-u` user drop | ❌ not supported | run under a supervisor or `nohup`/systemd |

Other honest notes:

- `curr_items` after `flush_all` only drops as flushed items are touched — this
  matches memcached's lazy flush semantics.
- `stats items` reports `number_hot 0` / `number_warm 0` and all items as
  `number_cold`, because there is a single LRU list per class.
- The `stats sizes` histogram is sorted by size and covers every stored item.
- `curr_connections` includes the listening socket, like memcached.

## Usage examples

```sh
# TTL: expires two seconds after the store
printf 'set session:42 0 2 5\r\nhello\r\nget session:42\r\n' | nc 127.0.0.1 11211

# atomic counter
printf 'set hits 0 0 1\r\n0\r\nincr hits 41\r\nget hits\r\n' | nc 127.0.0.1 11211
# -> 41, then "VALUE hits 0 2" / "41"

# compare-and-swap
printf 'gets user:1\r\n' | nc 127.0.0.1 11211      # read the CAS id
printf 'cas user:1 0 0 5 <cas-id>\r\nada v2\r\n'   # STORED, or EXISTS on a race

# flush everything, then check the stats
printf 'flush_all\r\nstats items\r\n' | nc 127.0.0.1 11211

# small cache with no eviction: writes fail loudly instead of dropping data
cmemcached -m 1 -M
```

Any ordinary memcached client (telnet-style `nc`, `pymemcache`, `libmemcached`,
language SDKs using the text protocol) connects to the configured port.

## Design

```
                 ┌──────────────────────── poll() event loop ────────────────────────┐
 TCP clients ──▶ │ per-connection input / output buffers, pipelined command parsing  │
                 └───────────────┬──────────────────────────────────────────────────┘
                                 ▼
                 command handlers (get / set / incr / touch / stats / …)
                                 ▼
   ┌──────────── Cache ──────────────────────────────────────────────────────────┐
   │ hash table (chained, grows at load factor 1)                                │
   │ slab classes  1..n  (chunk sizes 96 B × 1.25, 1 MiB pages)                  │
   │ per-class LRU list  (head = most recent, tail = eviction victim)            │
   │ counters, expiry + flush watermark, size histogram                          │
   └─────────────────────────────────────────────────────────────────────────────┘
```

- **Items** are one allocation: a fixed header (CAS, sequence, expiry, flags,
  key/value lengths, slab class), then the key and value bytes. The header size
  is `sizeof(Item)` so the slab charge matches the real allocation.
- **Slab accounting**: an item's `ntotal` is rounded up to the smallest slab
  class that fits. Classes get 1 MiB pages from the `-m` budget. When a class
  has no free chunk and no page is available, the class's LRU tail is evicted;
  if the class has no page at all, a page is rebalanced from the class with
  the most free chunks (the donor's tail is evicted as needed).
- **Expiry** is lazy: an item's absolute expiry (`now + exptime` for relative
  TTLs, the raw timestamp for values over 30 days, `now - 1` for negative
  values) is checked on every lookup; expired items are unlinked and counted
  (`get_expired`, `expired_unfetched`).
- **`flush_all`** records a sequence watermark (`flush_seq`) and a time
  (`flush_at = now + delay`); items created before the watermark and read at or
  after the time are treated as missing and reclaimed on access.
- **CAS** is a monotonically increasing 64-bit id assigned on every store and
  in-place `incr`/`decr`.
- **Parsing** is a per-connection state machine: lines are tokenised in place
  in the input buffer; a storage command switches to a "data block" state that
  waits for `nbytes + 2` bytes and verifies the CRLF terminator. Oversized
  values are answered immediately and the data is swallowed without buffering.
- **Backpressure**: when a connection's unsent output passes 256 KiB the parser
  pauses that connection, the loop flushes, and parsing resumes once the socket
  accepts more.

## Tests

```sh
python3 -m pytest tests/cmemcached -q       # 77 tests, one real server per test
python3 apps/cmemcached/bin/cmemcached --selftest   # 107 in-process checks
scripts/test-all.sh cmemcached
```

The pytest suite starts the release binary on an ephemeral port and speaks the
protocol over raw sockets: CLI and lifecycle (help, version, selftest, invalid
options, port-in-use, connection limit, graceful shutdown), storage and
retrieval, CAS, expiry (relative, absolute, negative, touch, gat), flush,
LRU eviction under `-m 2`, `-M` out-of-memory, hash-table growth with 20,000
keys, every `stats` section, concurrency (8 clients), pipelining, split
packets, large values, and the negative cases (malformed lines, bad data
chunks, oversized lines/values/keys, control characters). Details are in
[tests/cmemcached/README.md](../../tests/cmemcached/README.md).

## Benchmark

`python3 benchmarks/cmemcached/bench.py --write` measures a 20,000-key
workload (100-byte values, batches of 500 pipelined commands) against a
minimal threaded Python `socketserver` speaking the same protocol subset.
Numbers below are from one run on an Apple Silicon MacBook Pro (arm64, macOS);
the shared host was busy, so treat them as a ratio guide and re-run locally.

| Measurement | cmemcached (C+) | Python baseline |
| --- | ---: | ---: |
| Pipelined SET | 239,507 ops/s | 158,666 ops/s |
| Pipelined GET | 171,526 ops/s | 44,172 ops/s |
| Sequential SET+GET | 5,517 ops/s | 3,121 ops/s |
| Sequential round-trip median | 51.4 µs | 55.3 µs |
| 8 concurrent pipeline readers | 354,575 ops/s | not measured |
| Server CPU per pipelined op | 1.5 µs SET / 1.0 µs GET | — |
| Idle RSS | 11.73 MB | — |
| 200k items (64 MB budget) | 200,000 items, 0 evictions, RSS 45.4 MB | — |

Full method, ratios and the consistency check are in
[benchmarks/cmemcached/results.md](../../benchmarks/cmemcached/results.md).

## Screenshots

![cmemcached session: storage, retrieval, incr, cas, expiry and stats](../../docs/screenshots/cmemcached/cmemcached-session.png)

![cmemcached benchmark against the Python socket baseline](../../docs/screenshots/cmemcached/cmemcached-benchmark.png)

Regenerate them from a real run with `apps/tools/shots-cmemcached.sh`.

## Layout

```
apps/cmemcached/
  src/cmemcached.cp        the server (cache engine, protocol, event loop, selftest, CLI)
  build.sh                 macOS / Linux build (--release / --debug, honours $CPLUS)
  build.ps1                Windows: explicitly unsupported (POSIX sockets/poll)
  dist/cmemcached-macos-arm64   release binary
tests/cmemcached/          pytest end-to-end suite + README
benchmarks/cmemcached/     bench.py + measured results.md
docs/screenshots/cmemcached/  session.png, benchmark.png
```
