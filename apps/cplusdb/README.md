# cplusdb — a BloodDB-compatible revisioned record database in C+

`cplusdb` is a single-file, Git-style versioned record database whose command
vocabulary and workflow follow [BloodDB](https://github.com/0xkernveil/BloodDB)
(`init`, `put`, `get`, `delete`, `history`, `restore`, snapshots, branches,
`diff`, guarded three-way `merge`, `log`, `status`, `verify`, `scan`,
`get-many`, BM25 `search`, `batch`, `compact`, `import`, `export`).

```
$ cplusdb init notes.cdb
{"latest_rev":0}
$ cplusdb put notes.cdb task '{"state":"open","owner":"Sam"}'
{"id":"task","rev":1,"op":"put"}
$ cplusdb snapshot notes.cdb create original
{"name":"original","commit":1,"rev":1,"branch":"main"}
$ cplusdb branch notes.cdb create agent-1 --snapshot original
{"name":"agent-1","commit":1,"rev":1,"branch":"main"}
$ cplusdb put notes.cdb task '{"state":"open","owner":"Jo"}' --branch agent-1
{"id":"task","rev":2,"op":"put"}
$ cplusdb put notes.cdb task '{"state":"done","owner":"Sam"}'
{"id":"task","rev":3,"op":"put"}
$ cplusdb merge notes.cdb agent-1 --json-fields
{"commit":6,"up_to_date":false,"base":1,"ours":5,"theirs":4,"changes":1,"resolved":1,"conflicts":[]}
$ cplusdb get notes.cdb task
{"id":"task","rev":4,"doc":{"owner":"Jo","state":"done"}}
$ cplusdb get notes.cdb task --snapshot original
{"id":"task","rev":1,"doc":{"state":"open","owner":"Sam"}}
$ cplusdb verify notes.cdb
{"ok":true,"format":2,"latest_rev":4,"transactions":6,"pages":0,"bytes":730}
```

![cplusdb session](../../docs/screenshots/cplusdb/session.png)

## How it works

The `.cdb` file is an **append-only text log** (`CDB2` header) replayed on open.
Records are whitespace-free (fields are percent-escaped), so binary payloads and
arbitrary JSON text survive verbatim:

| Record | Meaning |
| --- | --- |
| `blob <sha> <kind> <data>` | content-addressed payload (`j` JSON, `t` UTF-8 text, `b` bytes) |
| `rev <n> <kind> <blob\|-> <id>` | one globally numbered revision (tombstone has kind `d`) |
| `commit <gen> <p1> <p2> <ts> <branch> <msg> <latest_rev> <changes>` | published view with parents and a full key→revision tree |
| `entry <gen> <key> <rev>` / `crev <gen> <rev>` | tree entry / revision created by the commit |
| `ref b\|s <name> <gen>` / `unref ...` | branch and snapshot pointers |
| `active <branch>`, `gen <N>`, `floor <N>` | active branch, metadata generation counter, retention floor |

Every mutation is a transaction: a *generation* numbers published commits
(metadata operations such as `branch create` and `snapshot create` consume a
generation too, like BloodDB) and a *revision* numbers every value edit and
tombstone across the file. A branch is a commit DAG head; a view is the full
tree stored on that commit; historical reads (`get --rev`, `history`) walk the
selected head's first-parent chain. `compact` writes a fresh canonical log to a
new file (optional `--keep-last N` window).

The working tree and staging area of the old Git-style CLI are gone: writes are
immediately versioned, exactly like BloodDB.

## Commands

```
cplusdb COMMAND DB [arguments]

  init [--format v2]
  put ID (VALUE | --stdin | --file PATH) [--type json|text|bytes]
  get ID [--rev N] [--raw] [--snapshot NAME | --branch NAME | --commit N]
  get-many (--branches NAME[,NAME...] | --branches-prefix PREFIX) --keys KEY[,KEY...] [--limit N]
  delete ID | history ID | restore ID --rev N
  import JSONL --id-field FIELD
  export --format jsonl [--all-revisions] [--prefix KEY]
  scan [--keys] [--prefix KEY] [--snapshot NAME | --branch NAME]
  batch [--atomic]             JSONL operations on stdin (put/get/history/delete/restore)
  snapshot create NAME | snapshot list | snapshot drop NAME
  branch create NAME [--from BRANCH | --snapshot NAME] | branch list | branch drop NAME
  use BRANCH | status | log [--branch NAME | --snapshot NAME] [--limit N]
  diff [FROM] TO [--values] [--prefix KEY]    BRANCH, snapshot:NAME, commit:N or @
  merge SOURCE [--dry-run] [--json-fields] [--ours | --theirs]
        [--resolve ID ours|theirs] [--base N] [--if-source N]
  compact --output NEW_DB [--keep-last N]
  search --text QUERY [--limit N] [--prefix KEY] [--branch NAME | --snapshot NAME | --at REV]
  verify
```

Writes (`put`, `delete`, `restore`, `batch`, `import`, `merge`) accept
`--branch NAME` to target a branch without switching the active branch, and
`--if-head N` to require the destination head commit before writing (exit 5
`ERR_HEAD_CHANGED` with `actual` on a stale guard). Reads accept one of
`--branch NAME`, `--snapshot NAME`, or `--commit N` (0 is the empty view).

### Exit codes (BloodDB contract)

| Exit | Error codes |
| ---: | --- |
| 0 | success |
| 1 | `ERR_IO`, `ERR_INTERNAL` |
| 2 | `ERR_INVALID_ARG`, `ERR_INVALID_ID`, `ERR_INVALID_JSON`, `ERR_DUPLICATE_KEY`, `ERR_LIMIT_EXCEEDED`, `ERR_ALREADY_EXISTS`, `ERR_INVALID_TEXT`, `ERR_MEMORY_DISABLED` |
| 3 | `ERR_NOT_FOUND`, `ERR_REV_OUT_OF_RANGE`, `ERR_HISTORY_PRUNED` |
| 4 | `ERR_CORRUPT`, `ERR_UNSUPPORTED_VERSION`, `ERR_TORN_TAIL` |
| 5 | `ERR_CONFLICT`, `ERR_AMBIGUOUS_BASE`, `ERR_HEAD_CHANGED`, `ERR_PINNED` |

Errors are structured JSON on stderr:
`{"error":{"code":"ERR_...","message":"...", ...details}}`. Successful commands
print JSON (or NDJSON for `get-many`, `search` hits in one object, `batch`,
`scan`, `export`, `log`).

### Validation

* IDs: 1–256 UTF-8 bytes, no NUL/CR/LF. Branch/snapshot names: 1–96 bytes, no
  NUL/CR/LF/`:`. Payload limit 16 MiB.
* JSON documents: strict RFC 8259, top-level object, UTF-8, depth ≤ 64, numbers
  ≤ 128 chars and finite (overflow/underflow rejected with `ERR_INVALID_JSON`),
  duplicate object keys (including `\u` escapes) rejected with
  `ERR_DUPLICATE_KEY`. Accepted JSON bytes are stored and returned **verbatim**
  (`1.2300`, `-0`, whitespace and key order untouched).
* `--type text` requires valid UTF-8; `--type bytes` accepts arbitrary bytes
  and is exposed as standard base64, with `--raw` returning original bytes and
  no trailing newline.

### Merging

`merge DB SOURCE [--branch TARGET]` finds the maximal common ancestor in the
commit DAG (`--base N` disambiguates, `ERR_AMBIGUOUS_BASE` otherwise).

1. Unchanged source keys and equal values need no edits; a source change with an
   unchanged target is adopted (including deletions).
2. Concurrent differing edits on one key conflict (including delete vs edit).
   `--json-fields` merges disjoint top-level properties when all three versions
   are JSON objects; raw field tokens are preserved, fields are sorted by decoded
   name and re-encoded. Nested values compare as whole units; an absent field
   differs from JSON `null`.
3. `--dry-run` prints proposed changes, heads, base and conflicts and writes
   nothing. `--resolve ID ours|theirs` resolves one key (repeated; unused or
   duplicate choices are `ERR_INVALID_ARG`); `--ours`/`--theirs` set the default
   for remaining conflicts.
4. Any unresolved conflict aborts the whole merge with `ERR_CONFLICT` (exit 5),
   reporting the same `conflicts` array as the dry run. A successful merge
   appends one two-parent commit (even when only ancestry changed); re-merging
   an ancestor is a no-op (`up_to_date:true`).

`--if-source N` guards the source head; `--if-head N` guards the destination.

### Search

`search DB --text QUERY` runs BM25 (k1 = 1.2, b = 0.75) over live `text` and JSON
string values (keys, numbers, booleans and null skipped; bytes excluded) in the
selected view, `--prefix`, or `--at REV` first-parent ceiling. Tokenizer keeps
runs of ASCII letters/digits/underscore and non-ASCII bytes, folding ASCII A–Z;
multiple query terms are OR-ed and query repeats count once. Results are sorted
by descending score with ascending UTF-8 ID tie-break and carry
`score`, `text_rank`, `text_score` (`vector_*` are `null`).

### `batch`

`batch DB [--atomic]` reads JSONL operations from stdin: `put` with exactly one
of `doc` (object, stored verbatim), `text`, or `base64`; `get` (optional `rev`);
`history`; `delete`; `restore` (with `rev`). Blank lines are ignored. Non-atomic
mode executes each op independently and reports validation/lookup errors inline.
`--atomic` publishes one transaction (one commit, sequential revisions); a
rejected line aborts the whole group with its physical `line` and leaves the
file unchanged.

## Fidelity mapping

| BloodDB feature | cplusdb implementation | Status |
| --- | --- | --- |
| `init` (new file, refuses overwrite, `--format v2`) | `CDB2` file, `ERR_ALREADY_EXISTS` | works |
| `put` JSON object / `--type text` / `--type bytes`, `--stdin`, `--file` | same CLI and validation; verbatim JSON bytes | works |
| `get` + `--raw`, `get --rev N` | same envelopes; raw returns stored bytes | works |
| `delete` tombstones, `history` including tombstones | global revision records, tombstone kind `d` | works |
| `restore --rev N` (byte-exact copy, `restored_from_rev`) | appends new revision with same kind/payload | works |
| Permanent revision history; monotonic revisions | global revision counter + change lists; tombstones never erased | works |
| Undo/redo of named snapshots: `snapshot create/list/drop` | refs type `s` | works |
| `branch create/list/drop`, `--from`, `--snapshot`, `use` | refs type `b`, active branch record; metadata gens | works |
| Read views `--branch`, `--snapshot`, `--commit N` (0 = empty) | view resolution over commit trees | works |
| `diff [FROM] TO [--values] [--prefix KEY]` on branches, `snapshot:NAME`, `commit:N`, `@` | content+kind comparison, JSON summary or values | works |
| 3-way `merge`: fast-forward/no-op, conflict abort exit 5 | two-parent commit DAG, maximal common ancestor(s) | works |
| `merge --dry-run`, `--json-fields`, `--resolve`, `--ours`, `--theirs`, `--base`, `--if-source` | implemented per BloodDB rules | works |
| `--if-head N` optimistic concurrency (exit 5, `actual`) | on all write verbs | works |
| `log [--branch|--snapshot] [--limit N]` (both parents, once) | commit DAG walk, newest first | works |
| `status` JSON fields | `format`, `branch`, `commit`, `head_rev`, `latest_rev`, `bytes`, `retained_from`, … | works |
| `verify` (`ok`, `latest_rev`, `transactions`, `bytes`) | re-hashes blobs, checks parents/refs/revisions; exit 4 on corruption | works |
| `scan [--keys] [--prefix]`, `export --format jsonl [--all-revisions]` | live rows in UTF-8 key order / first-parent history | works |
| `get-many --branches / --branches-prefix --keys [--limit]` | NDJSON rows, order, misses, bounds, unknown branch exit 3 | works |
| `search --text` BM25, `--prefix`, `--limit`, `--branch/--snapshot/--commit/--at` | BM25 over text/JSON strings; no persistent index | works |
| `batch` non-atomic + inline errors, `batch --atomic` all-or-nothing | per-op transactions / single transaction with line errors | works |
| `compact --output NEW [--keep-last N]` | fresh canonical log; retention floor, `ERR_PINNED`, `ERR_HISTORY_PRUNED` | works |
| `import --id-field`, `export --format jsonl` | raw JSONL import with committed prefix + line error | works |
| Exit code/error JSON table (`ERR_*`) | see table above | works |
| `--durability durable\|buffered` | flag accepted; writes are appended + closed synchronously | accepted (single mode) |
| `--vector`, `edge`, `vector`, `edge`, `get-many` on memory files, hybrid RRF | not implemented | **not covered** |
| Format 2 4 KiB CoW page engine, O(1) snapshots, `dump`/`load` archives | not implemented (append-only log with full per-commit trees) | **not covered** |
| `index create` / `find`, `recover`, `repair` | not implemented | **not covered** |
| file locking, torn-tail recovery, crash simulation | not implemented | **not covered** |
| `init --memory`, `compact --memory` | rejected with `ERR_MEMORY_DISABLED` (exit 2) | explicit gap |
| Old Git-style verbs (`set`, `rm`, `commit`, `checkout`, `show`, `stage`, `shell`) | removed; replaced by BloodDB vocabulary | dropped by design |

## Build

```sh
./build.sh        # macOS / Linux -> bin/cplusdb (c+ v0.3.3-alpha)
./build.ps1       # Windows       -> bin/cplusdb.exe (documented; see script)
```

Only the C standard library (`stdio`, `stdlib`, `string`, `math`, `errno`,
`time`, `stdarg`) is used. The release binary is also copied to
`dist/cplusdb-macos-arm64`.

## Tests

```sh
python3 -m pytest tests/cplusdb -q      # 23 end-to-end tests
```

The suite drives the real binary for every command: validation limits and
verbatim payloads, revisions/tombstones/restore, snapshots/branches/`use`,
views and diff, clean/conflicting/field-level/guarded merges including
ambiguous bases, `--if-head` guards, `get-many`, BM25 parity against an
independent oracle, batch (non-atomic + atomic rollback), compact (copy,
retention, `ERR_PINNED`), import/export/scan, and verify corruption detection.
See `tests/cplusdb/README.md`.

## Design notes

* **Append-only storage**: one `.cdb` file holds everything; opening replays the
  log. `compact` is the analogue of `git gc`.
* **Arena + CTL**: every string in the model is arena-allocated through `Db`
  (`stdlib_arena`); blobs, revisions, commits and refs are `vector<T, arena>`,
  and output uses `string<arena>`.
* **Hashing** is FNV-1a 64-bit rendered as 16 hex characters over kind+payload —
  content addressing in a single file, not a cryptographic hash.
* **JSON** is validated by a strict RFC 8259 scanner (duplicate keys, UTF-8,
  depth/number limits) rather than a serialising library, so stored payload bytes
  are returned verbatim.

## Benchmark

The earlier benchmark numbers in `benchmarks/cplusdb/` were measured for the
pre-BloodDB CLI (staging/commit workflow) and are kept as historical reference;
they are not comparable with the revision/branch CLI. Re-measuring the new
command set is left as follow-up.

## Screenshots

| | |
| --- | --- |
| ![session](../../docs/screenshots/cplusdb/session.png) | ![history, diff, benchmark](../../docs/screenshots/cplusdb/log-diff-bench.png) |
| init → commit → branch → 3-way merge conflict | log, diff, verify, compact, benchmark |
