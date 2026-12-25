# rivet-actors — a durable realtime actor runtime in C+

`rivet-actors` runs actors declared in a small script file: each actor has named
state fields, message handlers and optional timers. Every applied message is
appended to an on-disk log, so restarting the runtime replays the logs and the
actors come back exactly where they left off. A single-threaded `poll()` loop
serves a TCP **JSON-lines RPC** interface (`send`, `get`, `list`, `stats`,
`spawn`, `stop`) and fires timers on time.

```
$ rivet-actors run examples/counter.rvt --port 7800 --data ./data
rivet-actors listening on 127.0.0.1:7800  data=./data  actors=2
$ rivet-actors send 7800 counter inc
{"ok":true,"actor":"counter","msg":"inc","state":{"count":1,"label":"counter"}}
$ rivet-actors send 7800 counter add 10
{"ok":true,"actor":"counter","msg":"add","state":{"count":11,"label":"counter"}}
$ rivet-actors stop 7800
```

![rivet-actors session](../../docs/screenshots/rivet-actors/session.png)

## Actor scripts (`.rvt`)

```
# examples/counter.rvt
actor counter
    field count = 0
    field label = "counter"
    on "inc": add count 1
    on "add": add count $arg
    on "reset": set count 0
    on "rename": set label $arg
    on "tick": add count 1 ; append label ticked
    timer "tick" every 500

actor gauge
    field value = 0
    field history = ""
    on "set": set value $arg ; append history set
    on "clear": set value 0 ; set history ""
```

| Directive | Meaning |
| --- | --- |
| `actor <name>` | starts an actor definition |
| `field <name> = <value>` | declares state (number or string) with its initial value |
| `on "<msg>": <actions>` | handler; `;`-separated actions |
| `timer "<msg>" every <ms>` | enqueues `<msg>` to the actor every `<ms>` milliseconds |

**Actions** (evaluated in order; `$arg` is the RPC `arg` field):

| Action | Effect |
| --- | --- |
| `set <field> <value>` | assign a literal or `$arg` |
| `add <field> <n>` | numeric add (`$arg` allowed) |
| `append <field> <value>` | append to a string field with a space separator |
| `emit "<msg>"` | enqueue `<msg>` to the actor's own mailbox |
| `send <actor> "<msg>"` | enqueue `<msg>` to another actor instance |
| `reply` | no-op marker (every `send` reply already carries the actor state) |

`rivet-actors check <script.rvt>` validates the script and prints the parsed
actors, handlers and timers; errors name the line and the problem (unknown
action, undeclared field, …).

## Runtime model

* **Mailboxes** — each actor instance owns a ring of queued messages. RPC
  `send` delivers one message synchronously (handler + any mailboxes it
  produced are drained before the reply); timers and `emit`/`send` enqueue and
  the loop drains all mailboxes after each tick.
* **Durability** — after every message the actor's full state is appended as one
  JSON line to `<data>/<actor>.jsonl` with `write()` *before* the RPC reply is
  sent. At startup each log is replayed; the last recorded state wins.
  `spawn` also records the instance in `<data>/instances.txt` so spawned actors
  come back after a restart.
* **Timers** — per-instance `next_timer` deadlines drive the `poll()` timeout, so
  the loop sleeps until the nearest timer is due.
* **Data directory** — `--data <dir>` (default `./rivet-data`, created if
  missing). One log file per actor instance.

## RPC protocol

TCP, one JSON object per line, one reply object per request. Requests:

| Request | Reply |
| --- | --- |
| `{"op":"send","actor":"counter","msg":"inc","arg":""}` | `{"ok":true,"actor":"counter","msg":"inc","state":{...}}` |
| `{"op":"get","actor":"counter"}` | `{"ok":true,"actor":"counter","state":{...},"processed":N}` |
| `{"op":"list"}` | `{"ok":true,"actors":[{"name","type","processed","state"}]}` |
| `{"op":"stats"}` | `{"ok":true,"actors":N,"messages":N,"uptime_ms":N}` |
| `{"op":"spawn","actor":"gauge","name":"gauge-2"}` | `{"ok":true,"actor":"gauge-2","state":{...}}` |
| `{"op":"stop"}` | `{"ok":true,"stopping":true}` then the runtime exits 0 |

Errors are `{"ok":false,"error":"..."}` (`unknown actor`, `no handler for
message`, `unknown op`, `missing 'op'`, ...). Numeric field values are emitted
as JSON numbers, everything else as strings.

## CLI

```
rivet-actors run <script.rvt> [--port 7800] [--host 127.0.0.1] [--data DIR] [--verbose]
rivet-actors send <port> <actor> <msg> [arg]
rivet-actors get <port> <actor>
rivet-actors list <port>
rivet-actors stats <port>
rivet-actors spawn <port> <type> <name>
rivet-actors stop <port>
rivet-actors check <script.rvt>
```

The client subcommands connect to `127.0.0.1:<port>`, print the raw JSON reply
and exit 0 on `"ok":true`, 1 otherwise.

## State log format

```json
{"seq":1,"msg":"inc","arg":"","ts":1798192873,"state":{"count":1,"label":"counter"}}
{"seq":2,"msg":"add","arg":"10","ts":1798192873,"state":{"count":11,"label":"counter"}}
{"seq":3,"msg":"rename","arg":"main counter","ts":1798192873,"state":{"count":11,"label":"main counter"}}
```

One line per applied message: sequence number, message, argument, wall-clock
timestamp and the resulting full state. Files are opened `O_APPEND` and never
rewritten.

## Modern C+

The runtime is Modern C+ in the default compiler mode (no `--legacy-c`);
`src/rivet_actors.cp` is built on the C+ SDK stdlib.

* **Mailboxes** — `Mailbox` is a class backed by a `vector<MailEntry, arena>`
  from `stdlib/ctl/vector.hp` (arena policy). Queued messages are structs in
  the vector, so the old per-message `malloc`/`free` ring buffer is gone.
* **Text** — every JSON log line and RPC reply is built in an arena-backed
  `string<arena>` from `stdlib/ctl/string.hp` and dropped right after it is
  written (`actor_log_line`, `handle_rpc`, the client commands).
* **Runtime** — `Runtime` is a class owning the definitions, instances and the
  `Mailbox`, with an explicit `init()`/`drop()`; the client buffers are static
  storage, so the process performs no heap allocation.
* **Arena** — reclaimed text comes from `stdlib/arena.hp` / `stdlib/error.hp`
  rather than `realloc` helpers.

## Build

```sh
./build.sh          # macOS / Linux: c+ build src/rivet_actors.cp --release -o bin/rivet-actors
./build.ps1         # Windows: NOT SUPPORTED — see build.ps1 (POSIX poll/sockets)
```

The runtime is POSIX-only by design (single-threaded `poll()` loop, BSD sockets,
`clock_gettime`). On Windows, run it under WSL or a Linux container; `build.ps1`
explains this and exits 1.

## Tests

```sh
python3 -m pytest tests/rivet-actors -q      # 23 tests
```

Tests spawn the real runtime on a free localhost port and exercise the RPC
surface, script validation, timers, `emit`/`send`, the append-only log and
persistence across restart (including spawned instances). See
`tests/rivet-actors/README.md`.

## Benchmark

`python3 benchmarks/rivet-actors/bench.py --write` on an Apple M2 (macOS 27.2.1):

| Measurement | value |
| --- | ---: |
| Throughput (one persistent connection, `send`+reply) | 24,729 msg/s |
| Per-message median latency | 29 µs |
| Per-message p99 latency | 157 µs |
| GET with a fresh TCP connection (median) | 93 µs |
| CLI `rivet-actors send` incl. process startup (median) | 11.9 ms |
| Cold start: spawn → first RPC reply | 9.3 ms |
| Restart with 2,025-entry log: spawn → first RPC reply | 13.3 ms |
| 20 ms timer: ticks in ~1.0 s | 48 |
| Baseline: Python JSON-lines server with the same per-message file append | 19,580 msg/s |

Each message is persisted to the actor's `.jsonl` log before its reply, so the
number includes the durability cost (a Python server doing the same work reaches
~0.8x the throughput). Re-run with `python3 benchmarks/rivet-actors/bench.py
--write`; the full output is in `benchmarks/rivet-actors/results.md`.

## Screenshots

| | |
| --- | --- |
| ![session](../../docs/screenshots/rivet-actors/session.png) | ![restart and benchmark](../../docs/screenshots/rivet-actors/restart-and-bench.png) |
| script check, RPC session, data directory | state replayed after a restart, benchmark |

## Files

```
src/rivet_actors.cp        script parser, runtime, RPC server + client (~1100 lines)
examples/counter.rvt       demo script (counter with a 500 ms tick timer + gauge)
build.sh / build.ps1       build scripts (Windows documented as unsupported)
```
