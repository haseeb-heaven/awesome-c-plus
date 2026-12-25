# rivet-actors tests

```sh
python3 -m pytest tests/rivet-actors -q
```

Each network test spawns the real runtime (`rivet-actors run <script> --port
<free> --data <tmp>`) on a free localhost port, talks to it over the JSON-lines
TCP interface (raw sockets and the CLI client subcommands), then stops it. The
mock tests run the same actor script in-process with `rivet-actors mock`.

34 tests cover:

* script checking (`check`): actors, handlers, timers, events, action blocks
  and hooks; rejection of unknown actions, undeclared fields, undeclared
  events, schedules naming unknown actions, missing actor headers
* RPC: `send` / `get` / `call` / `getOrCreate` / `list` / `stats` / `spawn` /
  `stop`, error replies, several requests on one connection, the CLI client
  (`call`, `send`, `get`, `list`, ...)
* RivetKit surface: type+key `getOrCreate` addressing (same key same state,
  new key fresh actor, keyed actors survive restart), actions with named
  parameters and return values, `connect`/`subscribe` with params, per-connection
  vars, `onConnect`/`onDisconnect` hooks, broadcast delivery to every
  connection, `sendto`, the `connections`/`disconnect` ops, KV (statements and
  RPC, durable across restart), durable one-shot schedules firing after a
  restart, sleep/wake
* in-process mock client: action call with argument list, captured broadcast
  `events`, keyed addressing, durable `--data` store across invocations,
  unknown action exit code
* durability: append-only `.jsonl` log format, state and `processed` counters
  surviving a restart, spawned instances restored after restart, log continuing
  at the next `seq`
* timers firing periodically, self-`emit` mailboxes and cross-actor `send`
* clean shutdown (`stop`) and usage errors

No network access beyond localhost is required.
