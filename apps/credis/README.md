# credis

A Redis-compatible in-memory data server written in **Modern C+** (`c+`
0.4.0-alpha, safe mode). One binary, one thread, one `poll()` loop: RESP2/RESP3
wire protocol, strings, lists, hashes, sets and sorted sets, key expiry,
pub/sub, `MULTI`/`EXEC`/`WATCH` transactions, RDB-style snapshots and an
append-only file.

The official `redis-cli`, `redis-benchmark`, and any RESP2/RESP3 client library
(redis-py, node-redis, go-redis, …) talk to it unchanged.

```
$ ./bin/credis --port 6379
credis 1.0.0 listening on 127.0.0.1:6379 (pid 4711)

$ redis-cli SET greeting "hello C+"
OK
$ redis-cli GET greeting
hello C+
$ redis-cli ZADD board 1 ada 2 linus
(integer) 2
$ redis-cli ZRANGE board 0 -1 WITHSCORES
1) "ada"
2) "1"
3) "linus"
4) "2"
```

![credis session in redis-cli](../../docs/screenshots/credis/session.png)

## Why C+

- **Memory safety without giving up the bare-metal server loop.** The server is
  written in C+ safe mode — no `--legacy-c` — and still runs a non-blocking
  socket loop with hand-rolled RESP parsing and no dependency beyond libc.
- **Small and fast.** A single 290 KB binary. `redis-benchmark` numbers are in
  the table below; credis is slower than redis-server on most workloads, and
  that gap is reported honestly.
- **Deterministic ownership.** Every value has one owner; deleting a key frees
  its whole value tree (dict chains, deque storage, sorted-set index) in one
  place, which keeps memory from drifting during long runs.

## Build

```bash
# macOS / Linux (needs c+ 0.4.0-alpha on PATH or at ~/.capy/work/cplus-sdk/bin/c+)
./build.sh                 # -> bin/credis, dist/credis-macos-arm64 (release)
./build.sh --debug         # -> bin/credis (debug, no dist copy)
```

Windows: `build.ps1` runs when a Windows `c+.exe` (C+ 0.4.0-alpha ships Windows
x64/arm64 archives) is on PATH, but the server uses POSIX sockets/pthreads and
is not verified natively on Windows — build under WSL2 with the Linux SDK.

The repo-wide `scripts/build-all.sh credis` does the same thing.

## Run

```bash
./bin/credis                          # 127.0.0.1:6379, data dir = cwd
./bin/credis --port 6380 --dir /var/tmp/credis --appendonly yes
./run.sh                              # wrapper: builds if needed, keeps data next to the binary
```

| Flag | Default | Meaning |
| --- | --- | --- |
| `--port N`, `-p N` | `6379` | TCP port (`0` picks a free port and prints it) |
| `--bind ADDR` | `127.0.0.1` | IPv4 address to bind |
| `--dir PATH` | `.` | Where `dump.rdb` / `appendonly.aof` live |
| `--dbfilename NAME` | `dump.rdb` | Snapshot file name |
| `--appendonly yes\|no` | `no` | Enable the append-only file |
| `--appendfsync always\|everysec\|no` | `everysec` | AOF fsync policy |
| `--requirepass PW` | – | Require `AUTH` before any command |
| `--databases N` | `16` | Number of logical databases (1–64) |
| `--verbose` | off | Accepted (logging hook) |
| `--selftest` | – | Run the built-in test suite, print TAP, exit 0/1 |
| `--version`, `--help` | – | Print version / usage |

## Feature and compatibility matrix

Legend: ✅ implemented and covered by tests · ⚠️ partial (see note) · ❌ not implemented.

### Protocol

| Feature | Status | Notes |
| --- | --- | --- |
| RESP2 (simple string, error, integer, bulk, array, nil) | ✅ | multibulk requests, inline commands, pipelining, binary-safe values |
| RESP3 (`HELLO 3`, map `%`, set `~`, double `,`, push `>`, null `_`) | ✅ | `HGETALL`/`CONFIG GET` become maps, `ZSCORE`/`ZMSCORE` become doubles |
| RESP3 big number / verbatim / boolean / attributes | ❌ | no command in credis returns them |
| `HELLO` with `AUTH` / `SETNAME`, `NOPROTO` on unknown version | ✅ | |
| Protocol errors close the connection with `-ERR Protocol error: …` | ✅ | invalid multibulk/bulk length, expected `$`, unbalanced quotes |
| Inline (telnet-style) commands | ✅ | quoted arguments with `\n \r \t \xHH` escapes |

### Strings and keyspace

| Commands | Status |
| --- | --- |
| `SET` (`NX` `XX` `GET` `EX` `PX` `EXAT` `PXAT` `KEEPTTL`), `GET`, `SETNX`, `SETEX`, `PSETEX`, `GETSET`, `GETDEL`, `GETEX` | ✅ |
| `MGET`, `MSET`, `MSETNX` | ✅ |
| `INCR`, `DECR`, `INCRBY`, `DECRBY`, `INCRBYFLOAT` (overflow + non-integer errors) | ✅ |
| `APPEND`, `STRLEN`, `GETRANGE`/`SUBSTR`, `SETRANGE` | ✅ |
| `GETBIT`, `SETBIT`, `BITCOUNT`, `BITOP` (`AND`/`OR`/`XOR`/`NOT`) | ✅ |
| `DEL`, `UNLINK`, `EXISTS`, `TYPE`, `TOUCH`, `RANDOMKEY`, `OBJECT ENCODING|HELP` | ✅ |
| `KEYS` (glob: `*`, `?`, `[abc]`, `[^a]`, `[a-z]`, `\x`), `SCAN` (`MATCH` `COUNT` `TYPE`) | ✅ |
| `RENAME`, `RENAMENX`, `COPY` (`DB` `REPLACE`) | ✅ |
| `EXPIRE`/`PEXPIRE`/`EXPIREAT`/`PEXPIREAT` with `NX` `XX` `GT` `LT` | ✅ |
| `TTL`, `PTTL`, `EXPIRETIME`, `PEXPIRETIME`, `PERSIST` | ✅ |
| `SETRANGE`/`APPEND`/`SETBIT` are binary-safe | ✅ |
| Lua scripting (`EVAL`), `EVAL_RO` | ❌ not implemented |
| Streams (`XADD` …), HyperLogLog, GEO, bitfield, `SORT`, `DUMP`/`RESTORE`, `MIGRATE` | ❌ not implemented |

### Lists

| Commands | Status |
| --- | --- |
| `LPUSH`, `RPUSH`, `LPUSHX`, `RPUSHX`, `LPOP [count]`, `RPOP [count]` | ✅ |
| `LLEN`, `LRANGE` (negative indexes), `LINDEX`, `LSET`, `LREM`, `LTRIM`, `LINSERT` | ✅ |
| `LPOS` (`RANK` `COUNT` `MAXLEN`), `LMOVE`, `RPOPLPUSH` | ✅ |
| Empty lists delete their key (Redis semantics) | ✅ |
| Blocking ops `BLPOP`/`BRPOP`/`BLMOVE`/`BLMPOP`, `LMPOP` | ❌ not implemented (commands run non-blocking; connect with a retry loop) |

### Hashes

| Commands | Status |
| --- | --- |
| `HSET`, `HMSET`, `HSETNX`, `HGET`, `HMGET`, `HDEL`, `HEXISTS`, `HLEN`, `HSTRLEN` | ✅ |
| `HKEYS`, `HVALS`, `HGETALL` (RESP3 map), `HINCRBY`, `HINCRBYFLOAT` | ✅ |
| `HRANDFIELD` (`count`, negative count, `WITHVALUES`), `HSCAN` (`MATCH` `COUNT`) | ✅ |

### Sets

| Commands | Status |
| --- | --- |
| `SADD`, `SREM`, `SMEMBERS`, `SISMEMBER`, `SMISMEMBER`, `SCARD`, `SMOVE` | ✅ |
| `SPOP [count]`, `SRANDMEMBER [count]`, `SSCAN` | ✅ |
| `SINTER`, `SUNION`, `SDIFF`, `SINTERSTORE`, `SUNIONSTORE`, `SDIFFSTORE`, `SINTERCARD [LIMIT]` | ✅ |

### Sorted sets

| Commands | Status |
| --- | --- |
| `ZADD` (`NX` `XX` `GT` `LT` `CH` `INCR`), `ZREM`, `ZSCORE`, `ZMSCORE`, `ZINCRBY`, `ZCARD` | ✅ |
| `ZCOUNT`, `ZRANK`, `ZREVRANK` | ✅ |
| `ZRANGE` (`BYSCORE` `BYLEX` `REV` `LIMIT` `WITHSCORES`), `ZREVRANGE` | ✅ |
| `ZRANGEBYSCORE`, `ZREVRANGEBYSCORE`, `ZRANGEBYLEX`, `ZLEXCOUNT` | ✅ |
| `ZPOPMIN`, `ZPOPMAX`, `ZREMRANGEBYRANK`, `ZREMRANGEBYSCORE`, `ZREMRANGEBYLEX`, `ZSCAN` | ✅ |
| `ZUNIONSTORE`/`ZINTERSTORE`/`ZDIFFSTORE`/`ZRANGESTORE`, `ZRANDMEMBER` | ❌ not implemented |

### Transactions, pub/sub, server

| Feature | Status | Notes |
| --- | --- | --- |
| `MULTI`, `EXEC`, `DISCARD` | ✅ | queue-time errors give `EXECABORT`; runtime errors appear per element |
| `WATCH`, `UNWATCH` | ✅ | key-version map + per-db flush counter; conflict → null array |
| `SUBSCRIBE`, `UNSUBSCRIBE`, `PSUBSCRIBE`, `PUNSUBSCRIBE`, `PUBLISH`, `PUBSUB CHANNELS|NUMSUB|NUMPAT` | ✅ | glob patterns, RESP2 subscribed-mode command restriction, RESP3 push type |
| `SELECT`, `DBSIZE`, `FLUSHDB`, `FLUSHALL` | ✅ | up to 64 databases |
| `INFO [section]` | ✅ | server, clients, memory, persistence, stats, replication, cpu, commandstats, keyspace |
| `CONFIG GET`/`SET` (`dir`, `dbfilename`, `appendonly`, `appendfsync`, `requirepass`, `databases`, `port`, `bind`, `save`, `maxmemory`, `maxmemory-policy`, `timeout`, `proto-max-bulk-len`, `tcp-keepalive`) | ✅ | unknown parameter → error |
| `CLIENT ID|SETNAME|GETNAME|SETINFO|INFO|LIST` | ✅ | `CLIENT KILL`/`TRACKING`/`PAUSE` ❌ |
| `COMMAND [COUNT|INFO|DOCS]` | ✅ | `DOCS` returns an empty map |
| `PING`, `ECHO`, `QUIT`, `TIME`, `RESET`, `MONITOR`, `DEBUG SLEEP|JMAP`, `MEMORY USAGE|DOCTOR`, `LOLWUT` | ✅ | |
| `SAVE`, `BGSAVE`, `LASTSAVE`, `BGREWRITEAOF`, `SHUTDOWN [NOSAVE|SAVE]` | ✅ | `BGSAVE`/`BGREWRITEAOF` run synchronously inside the event loop (see gaps) |
| `AUTH` / `--requirepass` | ✅ | single `default` user only |
| Replication (`REPLICAOF`), cluster, ACLs, keyspace notifications, maxmemory eviction, `WAIT` | ❌ | single standalone master, `maxmemory` is reported but not enforced, `maxmemory-policy` is `noeviction` |
| `SLOWLOG`, `LATENCY`, `CLIENT KILL`, `SCRIPT`/`FUNCTION`, `ACL` | ❌ | |

### Persistence

| Feature | Status | Notes |
| --- | --- | --- |
| RDB-like snapshot (`dump.rdb`) | ✅ | staged write + atomic `rename` + CRC32 trailer; versioned format (`CRDB`, v1) |
| Snapshot load with integrity check | ✅ | corrupted CRC or truncated file is rejected with a warning and the server starts empty |
| Expiry survives a snapshot | ✅ | absolute unix-ms expires are stored per key |
| AOF (`appendonly.aof`) | ✅ | RESP commands, replayed on startup, `appendfsync always|everysec|no` |
| AOF canonical propagation | ✅ | `EXPIRE`→`PEXPIREAT`, `SET … EX`→`SET … PXAT`, `INCR`/`APPEND`/`INCRBYFLOAT`→`SET`, `SPOP`→`SREM`, `GETEX`→`PEXPIREAT`/`PERSIST` |
| AOF rewrite (`BGREWRITEAOF`, `CONFIG SET appendonly yes`) | ✅ | minimal `SET`/`RPUSH`/`HSET`/`SADD`/`ZADD`/`PEXPIREAT` command stream |
| `AOF` and snapshot are *not* interchangeable with real Redis files | ⚠️ | `dump.rdb` uses credis's own format, not Redis's RDB binary format; an AOF written by redis-server is replayed fine because it is plain RESP |

## Design notes

- **One thread.** `poll()` over the listener and every client socket; reads are
  appended to a per-client buffer, parsed greedily (multibulk or inline), and
  replies are queued into a per-client output buffer that is written until
  `EAGAIN`. Pipelined commands are answered in order.
- **Data structures.** Keyspace: chained hash table per database with rehash at
  load factor 1, plus an intrusive insertion-order list used for `KEYS`, `SCAN`
  cursor progression and active expiry. Values: heap `Str` (binary-safe), list
  as a circular deque, hash/set as chained dicts, sorted set as a dict plus a
  lazily sorted index rebuilt on the first read after a write.
- **Expiry.** Lazy on every lookup plus an active cycle every 100 ms
  (200 keys per database per tick), exactly the model Redis uses.
- **WATCH.** A global `db:key → version` map is bumped by every mutation
  (`signal_modified`) and a per-database flush counter catches `FLUSHDB`/`FLUSHALL`.
  `EXEC` compares the recorded versions and returns a null array on conflict.
- **AOF propagation.** Each write command either logs its own arguments or a
  canonical form built with `prop_arg` (absolute expiry times, read-modify-write
  results) so replay is deterministic regardless of when it runs.
- **Source layout.** One file, `src/credis.cp` (~7.4k lines) in ten clearly
  delimited sections (utilities → containers → protocol → commands → zsets →
  scan/pubsub/transactions → server commands → persistence → command table and
  `main`).

## Tests

```bash
python3 -m pytest tests/credis -v          # 130 tests
scripts/test-all.sh credis                 # repo runner
./bin/credis --selftest                    # 33 in-binary checks (TAP output)
```

130 end-to-end tests over real sockets: protocol framing and negative cases,
every command family, expiry, pub/sub, transactions, snapshot/AOF restarts,
corrupted snapshots, CLI flags and exit codes. When `redis-cli`/`redis-server`
are installed, `tests/credis/test_redis_cli.py` additionally drives the official
client against credis and runs a **differential conformance suite** that sends
the same command stream to credis and to a real redis-server and compares every
reply. See [tests/credis/README.md](../../tests/credis/README.md).

## Benchmark

`benchmarks/credis/bench.py` runs the official `redis-benchmark` against credis
and a real `redis-server` with identical flags (100k requests per workload,
50 clients, 16-deep pipelining), plus a Python single-connection latency probe.
Recorded numbers: [benchmarks/credis/results.md](../../benchmarks/credis/results.md).

| Workload | credis (ops/s) | redis-server 8.12.2 (ops/s) | credis / redis |
| --- | ---: | ---: | ---: |
| SET | 116414 | 205761 | 0.57x |
| GET | 126743 | 152439 | 0.83x |
| INCR | 89286 | 146843 | 0.61x |
| LPUSH | 96432 | 180180 | 0.54x |
| LPOP | 110619 | 102459 | 1.08x |
| SADD | 78186 | 114943 | 0.68x |
| HSET | 82237 | 100100 | 0.82x |
| ZADD | 125471 | 138889 | 0.90x |

*medians of 3 runs, 100k requests per workload, 50 clients, 16-deep pipelining, shared-device load average 40–60 — see [results.md](../../benchmarks/credis/results.md) for the full table, the PING latency probe and the method.*

![credis under redis-benchmark](../../docs/screenshots/credis/benchmark.png)

credis is slower than redis-server on 7 of the 8 redis-benchmark workloads
(0.54x–0.90x), as expected from a `poll()` loop without epoll/kqueue batching.


## Honest gaps

- `BGSAVE` and `BGREWRITEAOF` run **synchronously** in the event loop; the
  replies match Redis (`+Background saving started`) but the server pauses
  while the file is written.
- No blocking list commands (`BLPOP`, `BRPOP`, `BLMOVE`), no `EVAL`, no
  streams, no `Z*STORE`, no replication/cluster/ACL.
- `CLIENT LIST` reports a synthetic peer address (`127.0.0.1:0`); commands are
  not yet tracked per client beyond the fields shown.
- `maxmemory` is reported in `INFO`/`CONFIG` but not enforced (no eviction).
- The `WATCH` version map grows with the number of distinct watched keys and is
  not garbage-collected.
- `SCAN`'s cursor is a bucket index: a concurrent rehash can move a key to an
  already-visited bucket, so a single scan does not guarantee to return every
  key that existed for the whole scan under heavy writes (same caveat class as
  Redis, but without the reverse-binary cursor).
- Sorted set range queries are `O(N)` scans of the sorted array plus range
  evaluation rather than a skiplist seek (`O(log N + M)`), so they are slower
  than Redis on large sorted sets.
