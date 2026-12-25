# rivet-actors tests

```sh
python3 -m pytest tests/rivet-actors -q
```

Each test spawns the real runtime (`rivet-actors run <script> --port <free>
--data <tmp>`) on a free localhost port, talks to it over the JSON-lines TCP
interface (raw sockets and the CLI client subcommands), then stops it.

23 tests cover:

* script checking (`check`): actors, handlers, timers; rejection of unknown
  actions, undeclared fields, missing actor headers
* RPC: `send` / `get` / `list` / `stats` / `spawn` / `stop`, error replies,
  several requests on one connection, the CLI client (`send`, `get`, `list`, ...)
* durability: append-only `.jsonl` log format, state and `processed` counters
  surviving a restart, spawned instances restored after restart, log continuing
  at the next `seq`
* timers firing periodically, self-`emit` mailboxes and cross-actor `send`
* clean shutdown (`stop`) and usage errors

No network access beyond localhost is required.
