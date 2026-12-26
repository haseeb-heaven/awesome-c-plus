# cmemcached tests

```sh
python3 -m pytest tests/cmemcached -q
# or, from the repository root:
scripts/test-all.sh cmemcached
```

`test_cmemcached.py` builds `apps/cmemcached/bin/cmemcached` through
`build.sh` when it is missing, then starts the real release binary on an
ephemeral localhost port (`-p 0`, port read from the banner) for every test
group and drives it with a raw-socket memcached text-protocol client. Zero
network access beyond localhost; scratch state lives only in the server
process memory.

77 tests cover:

- **CLI / lifecycle**: `--help`, `--version`, `--selftest` (107 checks),
  unknown option and every invalid option value exiting 2, invalid listen
  address, port-in-use exit 1, banner + graceful SIGTERM, connection limit
  `-c 2` rejecting the third client, memcached compatibility flags `-t`/`-U`.
- **Storage**: `set` with flags, binary-safe values (all 256 byte values,
  embedded `\r\n` and NUL), empty values, `add`/`replace`, `append`/`prepend`,
  `cas` (hit / `EXISTS` / `NOT_FOUND`), `gets` CAS ids advancing.
- **Retrieval**: multi-key `get` with misses and repeated keys, `gat`/`gats`
  touching and returning values.
- **Mutation**: `delete` (+ missing, + legacy hold-time form), `incr`/`decr`
  including uint64 wrap, floor at zero, value growth, memcached's space padding
  and non-numeric / bad-delta errors.
- **`noreply`**: set, delete, incr, touch and flush_all send no response.
- **Framing**: pipelined batches (50 sets + 50 gets in one write), commands
  split across TCP packets, bare `\n` line endings, 500 KiB value round-trip,
  250-byte key accepted / 251-byte key rejected, `quit` closing the socket.
- **Expiry**: relative TTL, absolute future and past timestamps, negative
  exptime, `touch`/`gat` extending TTL, `get_expired` and `expired_unfetched`
  counters, `flush_all` immediate and delayed (new items survive a delayed
  flush), expired items replaced by `add`.
- **Eviction / memory**: `-m 2` LRU eviction (oldest keys gone, newest kept,
  `evictions > 0`, `total_malloced <= budget`), `-M` returning
  `SERVER_ERROR out of memory storing object` with zero evictions, `-I 4k`
  item limit (store, append and oversize refusal), replacing an item reuses
  its memory, hash-table growth with 20,000 keys and deletes.
- **Stats**: general counters checked against the operations performed, `stats
  items` / `slabs` / `sizes` / `settings`, `stats reset` keeping gauges,
  `curr_connections` tracking accepted clients.
- **Negative protocol**: unknown / empty / mis-cased commands, malformed
  storage lines (missing fields, non-numeric flags/exptime/bytes, extra
  argument, bad CAS id), bad data chunk terminator (server stays healthy),
  oversized line closing the connection, an oversized declared value being
  swallowed before the next command, invalid keys (control characters),
  bad `touch`/`incr`/`flush_all`/`verbosity` arguments, unknown `stats` section.
- **Concurrency**: 8 clients × 150 set+get round trips with no misses.
- **End to end**: a realistic session (session records with flags and TTL,
  a rate counter with `incr`, CAS update, flush, stats) and 300 pipelined
  commands on one connection.

Time-sensitive tests use 2-second TTLs and sleep past them; the whole suite
runs in about 25 seconds.
