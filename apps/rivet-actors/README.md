# rivet-actors — a durable realtime actor runtime in C+

`rivet-actors` runs actors declared in a small script file (`.rvt`) with a
RivetKit-style API: actors are addressed by **type + key** (`getOrCreate`
semantics), **actions** are named RPC methods that return values, durable
**state** is persisted per actor, **events** broadcast in real time to every
connected client, connections carry **params** and per-connection **vars**
driven by `onConnect`/`onDisconnect`, and actors get durable one-shot
**schedules**, timers, a per-actor **KV store** and **sleep**. Every applied
message is appended to an on-disk log, so restarting the runtime replays the
logs and the actors come back where they left off. A single-threaded `poll()`
loop serves a TCP **JSON-lines RPC** interface (`call`, `connect`/`subscribe`,
`send`, `get`, `getOrCreate`, `connections`, `kv.*`, `schedule`, `list`,
`stats`, `spawn`, `stop`) and an in-process **mock** client that runs the same
actor code with no network.

```
$ rivet-actors run examples/counter.rvt --port 7800 --data ./data
rivet-actors listening on 127.0.0.1:7800  data=./data  actors=2
$ rivet-actors call 7800 counter:user-1 inc
{"ok":true,"actor":"counter:user-1","type":"counter","key":"user-1","action":"inc","result":"","state":{"count":1,"label":"counter"}}
$ rivet-actors call 7800 counter:user-2 inc
{"ok":true,"actor":"counter:user-2","type":"counter","key":"user-2","action":"inc","result":"","state":{"count":1,"label":"counter"}}
$ rivet-actors send 7800 counter add 10
{"ok":true,"actor":"counter","msg":"add","state":{"count":10,"label":"counter"}}
$ rivet-actors mock examples/counter.rvt counter:user-1.inc
{"ok":true,"actor":"counter:user-1","type":"counter","key":"user-1","action":"inc","result":"","state":{"count":1,"label":"counter"},"events":[]}
$ rivet-actors stop 7800
```

![rivet-actors session](../../docs/screenshots/rivet-actors/session.png)

## Actor scripts (`.rvt`)

```
# examples/counter.rvt — the original message-style script still works
actor counter
    field count = 0
    field label = "counter"
    on "inc": add count 1
    on "add": add count $arg
    on "reset": set count 0
    on "rename": set label $arg
    on "tick": add count 1 ; append label ticked
    timer "tick" every 500

# examples/room.rvt — the RivetKit-style surface
actor room
    state messages = 0
    state last = ""
    event "message"
    event "online"
    event "offline"

    action say text
        add messages 1
        set last $text
        kvset "last" $text
        broadcast "message" $text
        return messages

    action recall
        kvget "last" last
        return last

    action remind delay who
        schedule $delay "expire" $who
        return "scheduled"

    action expire who
        append last $who
        broadcast "message" last
        return last

    onConnect
        set conn.user $param.user
        broadcast "online" $conn.user

    onDisconnect
        broadcast "offline" $conn.user
```

| Directive | Meaning |
| --- | --- |
| `actor <name>` | starts an actor definition |
| `field <name> = <value>` / `state <name> = <value>` | declares durable state (number or string) with its initial value (`state` is the RivetKit name, `field` kept for compatibility) |
| `event "<name>"` | declares an event; when any event is declared, `broadcast`/`sendto` must use a declared name |
| `on "<msg>": <statements>` | legacy message handler; still callable through `call` too |
| `action <name> [param ...]` | action block: named RPC method with named parameters; body lines follow until the next directive |
| `onConnect` / `onDisconnect` | block run when a client connects / disconnects; sees `$param.<key>`, `$conn`, `$conn.<var>` |
| `timer "<msg>" every <ms>` | enqueues `<msg>` to the actor every `<ms>` milliseconds |
| `<statements>` | `;`-separated statements, either inline after `on "...":` or one per line in a block |

**Statements** (evaluated in order). Literals are plain text; `$arg`,
`$arg1`…`$arg4`, `$<param>` read action arguments; `$param.<k>`,
`$conn.<var>` and `$conn` read the calling connection. `broadcast`, `sendto`,
`return`, `schedule` and `kvset` also resolve a bare name that matches a state
field (so `return messages` returns the field, as in RivetKit's `c.state`).

| Statement | Effect |
| --- | --- |
| `set <field> <value>` | assign a literal or placeholder |
| `add <field> <n>` | numeric add (`$arg` / `$param` allowed) |
| `append <field> <value>` | append to a string field with a space separator |
| `set conn.<var> <value>` | set a per-connection variable (inside `onConnect` / actions on that connection) |
| `return <value>` | finish the action and return the value to the caller (`return` alone returns `""`) |
| `broadcast "<event>" <value>` | push `<event>` with `<value>` to every connection of this actor |
| `sendto <conn> "<event>" <value>` | push an event to one connection (`$conn` targets the caller) |
| `kvset <key> <value>` | durable per-actor key-value write |
| `kvget <key> <field>` | read a key into a state field |
| `kvdel <key>` | delete a key |
| `schedule <ms> "<action>" [arg]` | queue a durable one-shot run of `<action>` after `<ms>` ms (survives restarts) |
| `sleep [ms]` | mark the actor sleeping (woken by the next request, or after `ms`) |
| `emit "<msg>"` | enqueue `<msg>` to the actor's own mailbox |
| `send <actor> "<msg>"` | enqueue `<msg>` to another actor instance |
| `reply` | no-op marker (every `send` reply already carries the actor state) |

`rivet-actors check <script.rvt>` validates the script and prints the parsed
actors, events, handlers, actions, hooks and timers; errors name the line and
the problem (unknown action, undeclared field, undeclared event, schedule to
an unknown action, …).

## Runtime model

* **Addressing (getOrCreate)** — a RivetKit actor is addressed by `type` and
  `key`: `{"op":"call","type":"counter","key":"user-1","action":"inc"}` resolves
  `counter:user-1`, creating a fresh actor on first use. The same type+key
  always reaches the same actor and state; a new key gets a new actor. Keyed
  actors are stored as `<type>__<encoded-key>.jsonl` (the `:` is hex-encoded as
  `_3a`). The legacy instance name (an actor with no key is just `<type>`, and
  `spawn <type> <name>` creates a named instance) still works everywhere.
* **Actions** — `action name param ...` (or a legacy `on "name"` handler)
  is invoked through `call` and returns its `return` value in `result`. All
  statements run before the reply; mailbox work produced by the action is
  drained first, so `emit`/`send` effects are visible in the same reply.
* **State + durability** — after every message/action/hook the actor's full
  state is appended as one JSON line to `<data>/<actor>.jsonl` with `write()`
  *before* the RPC reply is sent. At startup each log is replayed; the last
  recorded state wins. Keyed and spawned instances are remembered in
  `<data>/instances.txt`.
* **Events & connections** — a client opens a logical connection with
  `{"op":"connect","type":..,"key":..,"params":{...}}` (alias `subscribe`).
  `onConnect` runs with the params and the new connection's vars; every
  `broadcast` in any action or hook is written to all connections of that
  actor as an extra JSON line `{"event":"message","data":"hi","actor":"room:general"}`.
  `connections` lists live connections with their params and vars;
  `disconnect` (or closing the socket) runs `onDisconnect` and broadcasts.
* **Schedules** — `schedule` (statement or RPC op) stores
  `{id, due (wall-clock ms), action, arg}` in `<actor>.sched.jsonl`. Due
  entries are enqueued like messages; pending schedules survive restarts and
  fire after the restart.
* **KV** — `kvset`/`kvget`/`kvdel` (and RPC `kv.set`/`kv.get`/`kv.del`/
  `kv.list`) maintain a per-actor key-value map, append-only persisted in
  `<actor>.kv.jsonl` and replayed on startup.
* **Sleep** — `sleep` marks the actor sleeping (reported in `list`/`get`);
  any request wakes it, and `sleep <ms>` also auto-wakes after `ms`.
* **Timers** — per-instance `next_timer` deadlines drive the `poll()` timeout,
  so the loop sleeps until the nearest timer/schedule/sleep is due.
* **Mock client** — `rivet-actors mock <script> <type>[:<key>].<action> [args]`
  runs the same parser, executor and durable logs in-process with no sockets.
  Broadcasts made by the action are captured in the reply's `"events"` array;
  with `--data DIR` state persists across mock invocations, without it every
  invocation starts from the script defaults.
* **Data directory** — `--data <dir>` (default `./rivet-data`, created if
  missing). One log file per actor instance plus its `.kv.jsonl` and
  `.sched.jsonl` companions.

## RPC protocol

TCP, one JSON object per line, one reply object per request; broadcast events
arrive as extra `{"event":...}` lines on subscribed sockets. Requests:

| Request | Reply |
| --- | --- |
| `{"op":"call","type":"counter","key":"a","action":"inc","args":["3"]}` | `{"ok":true,"actor":"counter:a","type":"counter","key":"a","action":"inc","result":3,"state":{...}}` |
| `{"op":"getOrCreate","type":"counter","key":"a"}` | `{"ok":true,"actor":"counter:a","type":"counter","key":"a","state":{...},"processed":N,"sleeping":false}` |
| `{"op":"connect","type":"room","key":"g","params":{"user":"ada"}}` | `{"ok":true,"conn_id":"c1","actor":"room:g","params":{..},"vars":{..},"state":{..}}` then events |
| `{"op":"subscribe",...}` | alias of `connect` |
| `{"op":"connections","type":"room"}` | `{"ok":true,"connections":[{"conn_id","actor","type","key","params","vars"}]}` |
| `{"op":"disconnect"}` / `{"op":"disconnect","conn":"c1"}` | `{"ok":true,"conn_id":"c1","disconnected":true}` |
| `{"op":"kv.set","type":"room","key":"g","k":"last","v":"hi"}` | `{"ok":true,"actor":"room:g","k":"last","value":"hi"}` |
| `{"op":"kv.get","type":"room","key":"g","k":"last"}` | `{"ok":true,"k":"last","value":"hi","found":true}` |
| `{"op":"kv.list","type":"room","key":"g"}` | `{"ok":true,"actor":"room:g","kv":{...}}` |
| `{"op":"kv.del","type":"room","key":"g","k":"last"}` | `{"ok":true,"k":"last","deleted":true}` |
| `{"op":"schedule","type":"room","key":"g","delay_ms":300,"action":"expire","arg":"x"}` | `{"ok":true,"actor":"room:g","id":1,"pending":1}` |
| `{"op":"send","actor":"counter","msg":"inc","arg":""}` | `{"ok":true,"actor":"counter","msg":"inc","state":{...}}` |
| `{"op":"get","actor":"counter"}` (or `"type"`+`"key"`) | `{"ok":true,"actor":"counter","state":{...},"processed":N,"sleeping":false}` |
| `{"op":"list"}` | `{"ok":true,"actors":[{"name","type","key","processed","connections","sleeping","state"}]}` |
| `{"op":"stats"}` | `{"ok":true,"actors":N,"messages":N,"connections":N,"uptime_ms":N}` |
| `{"op":"spawn","actor":"gauge","name":"gauge-2"}` | `{"ok":true,"actor":"gauge-2","state":{...}}` |
| `{"op":"stop"}` | `{"ok":true,"stopping":true}` then the runtime exits 0 |

Errors are `{"ok":false,"error":"..."}` (`unknown actor`, `unknown actor type`,
`no action 'x' on actor 'y'`, `no handler for message`, `unknown op`,
`missing 'op'`, ...). Numeric field values and results are emitted as JSON
numbers, everything else as strings. Event lines are
`{"event":"<name>","data":<number|string>,"actor":"<instance>"}`.

## CLI

```
rivet-actors run <script.rvt> [--port 7800] [--host 127.0.0.1] [--data DIR] [--verbose]
rivet-actors call <port> <type>[:<key>] <action> [args...]
rivet-actors send <port> <actor> <msg> [arg]
rivet-actors get <port> <actor>
rivet-actors list <port>
rivet-actors stats <port>
rivet-actors spawn <port> <type> <name>
rivet-actors stop <port>
rivet-actors mock <script.rvt> <type>[:<key>].<action> [args...] [--data DIR]
rivet-actors check <script.rvt>
```

The network client subcommands connect to `127.0.0.1:<port>`, print the raw
JSON reply and exit 0 on `"ok":true`, 1 otherwise. `mock` needs no server and
prints the reply plus the captured `events` array.

## State log format

```json
{"seq":1,"msg":"inc","arg":"","ts":1798192873,"state":{"count":1,"label":"counter"}}
{"seq":2,"msg":"add","arg":"10","ts":1798192873,"state":{"count":11,"label":"counter"}}
{"seq":3,"msg":"rename","arg":"main counter","ts":1798192873,"state":{"count":11,"label":"main counter"}}
```

One line per applied message/action/hook: sequence number, message, argument,
wall-clock timestamp and the resulting full state. Files are opened `O_APPEND`
and never rewritten. KV writes go to `<actor>.kv.jsonl`
(`{"key":"k","value":"v"}` / `{"key":"k","del":true}`) and schedules to
`<actor>.sched.jsonl` (`{"id","due","action","arg"}`).

## Fidelity mapping (RivetKit → rivet-actors)

Source read: [rivet.dev/docs](https://rivet.dev/docs/) (quickstart, realtime,
connections, lifecycle), the TypeScript SDK / actors docs, the schedule and
KV references, and the `rivet-dev/rivet` README. RivetKit's TypeScript API is
mapped onto the `.rvt` DSL + JSON-lines RPC:

| RivetKit feature | Our implementation |
| --- | --- |
| `actor({ state, actions, events, onConnect, onDisconnect })` | `.rvt` actor definition with `state`, `action` blocks, `event`, `onConnect`/`onDisconnect` blocks |
| `client.counter.getOrCreate(["key"])` — same key same actor, new key fresh actor | `call`/`getOrCreate`/`connect` with `type` + `key`; instance id `<type>:<key>`; keyed logs `<type>__<encoded-key>.jsonl`; registry in `instances.txt` |
| `client.counter.get(["key"])`, `create(["key"], input)` | `getOrCreate` creates on first use (no separate create/input seeding); `get` is read-only for legacy names |
| `handle.increment(3)` — actions return values | `action name param` + `call` with `args`; `result` in reply; multi-arg named params (`$text`, `$a`) and `$arg`/`$argN` |
| `createClient()` stateless vs `counter.connect()` stateful | JSON-lines `call` (one-shot) vs `connect`/`subscribe` (persistent socket with streaming event lines) |
| `connection.on("newCount", ...)` | Broadcast events streamed as `{"event":...,"data":...,"actor":...}` lines |
| `c.broadcast("newCount", count)` | `broadcast "<event>" <value>` (validated against declared `event`s) |
| `conn.send(...)` to one connection | `sendto <conn> "<event>" <value>`; `$conn` is the calling connection |
| `params` on connect (`getParams`) | `params` object on `connect`/`subscribe`, read as `$param.<key>` |
| `conn.state` per-connection vars; `c.conns` | `set conn.<var>` (read as `$conn.<var>`), `connections` op lists `{conn_id, params, vars}` |
| `onConnect(c, conn)` / `onDisconnect(c, conn)` | `onConnect` / `onDisconnect` blocks, with params, vars, broadcast, state and KV |
| Durable state | Append-only `<actor>.jsonl`, full state per message, replayed at startup |
| Durable schedules: `c.schedule.after(ms, "action", args)` | `schedule <ms> "<action>" [arg]` statement and `schedule` RPC op; persisted in `<actor>.sched.jsonl` and fired after restart |
| `c.kv` (get/set/delete/list) | `kvset`/`kvget`/`kvdel` statements and `kv.get`/`kv.set`/`kv.del`/`kv.list` ops; durable `<actor>.kv.jsonl` |
| `c.sleep()` and sleep/wake on request | `sleep`/`sleep <ms>`; `sleeping` in `list`/`get`; any request wakes the actor |
| Cron / periodic background tasks | `timer "<msg>" every <ms>` (existing periodic timer); no cron expressions |
| Mockable client / in-process tests | `rivet-actors mock <script> <type>[:<key>].<action> [args]` — no sockets, events captured in `"events"`, optional durable `--data` |
| SQLite `db()` (`c.db.execute`, `onMigrate`, raw SQL) | Not covered — KV plus typed state fields stand in; no SQL engine |
| Queues (`c.queue`), workflows (`run`), `onRequest`/`onWebSocket`, HTTP/WS transport, `destroy`, sleeping/hibernation timers, `keepAwake`/`waitUntil`, multi-node scaling and persistence replication | Not covered — this runtime is a single-process JSON-lines server |

## Modern C+

The runtime is Modern C+ in the default compiler mode (no `--legacy-c`);
`src/rivet_actors.cp` is built on the C+ SDK stdlib.

* **Mailboxes** — `Mailbox` is a class backed by a `vector<MailEntry, arena>`
  from `stdlib/ctl/vector.hp` (arena policy). Queued messages are structs in
  the vector, so the old per-message `malloc`/`free` ring buffer is gone.
* **Connections** — `ConnTable` is a class holding the client sockets, their
  input buffers, per-connection params and vars.
* **Text** — every JSON log line, event and RPC reply is built in an
  arena-backed `string<arena>` from `stdlib/ctl/string.hp` and dropped right
  after it is written; the process performs no heap allocation.
* **Runtime** — `Runtime` is a class owning the definitions, instances, the
  `Mailbox`, pending outbound events and a `ConnTable` pointer, with an
  explicit `init()`/`drop()`.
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
python3 -m pytest tests/rivet-actors -q      # 34 tests
```

Tests spawn the real runtime on a free localhost port and exercise the RPC
surface, script validation, timers, `emit`/`send`, the append-only log and
persistence across restart (including spawned instances), plus type+key
`getOrCreate`, actions with params/results, connect/subscribe broadcast
delivery, `onConnect`/`onDisconnect` params/vars, KV, durable schedules across
restart, sleep, the mock client and the `call` CLI. See
`tests/rivet-actors/README.md`.

## Benchmark

`python3 benchmarks/rivet-actors/bench.py --write` on an Apple M2 (macOS 27.2.1):

| Measurement | value |
| --- | ---: |
| Throughput (one persistent connection, `send`+reply) | 14,100 msg/s |
| Per-message median latency | 48 µs |
| Per-message p99 latency | 255 µs |
| GET with a fresh TCP connection (median) | 73 µs |
| CLI `rivet-actors send` incl. process startup (median) | 6.1 ms |
| Cold start: spawn → first RPC reply | 10.9 ms |
| Restart with 2,025-entry log: spawn → first RPC reply | 7.8 ms |
| 20 ms timer: ticks in ~1.0 s | 46 |
| Baseline: Python JSON-lines server with the same per-message file append | 21,271 msg/s |

Each message is persisted to the actor's `.jsonl` log before its reply, so the
number includes the durability cost (a Python server doing the same work
reaches ~1.5x the throughput on this shared machine; run-to-run noise is
large when other work runs alongside). Re-run with `python3 benchmarks/rivet-actors/bench.py
--write`; the full output is in `benchmarks/rivet-actors/results.md`.

## Screenshots

| | |
| --- | --- |
| ![session](../../docs/screenshots/rivet-actors/session.png) | ![restart and benchmark](../../docs/screenshots/rivet-actors/restart-and-bench.png) |
| script check, RPC session, data directory | state replayed after a restart, benchmark |

## Files

```
src/rivet_actors.cp        script parser, runtime, RPC server + client (~2600 lines)
examples/counter.rvt       legacy message-style demo (counter with a 500 ms tick timer + gauge)
examples/room.rvt          RivetKit-style demo: actions, events, connections, kv, schedules
build.sh / build.ps1       build scripts (Windows documented as unsupported)
```
