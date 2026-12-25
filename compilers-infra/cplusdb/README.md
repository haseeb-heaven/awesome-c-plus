# cplusdb — a single-file Git-style database in C+

`cplusdb` stores named records in **one `.cdb` file** and gives them Git-style
history: content-addressed blobs, snapshot commits, branches, three-way merges
with a conflict report, diffs, restore, log and an interactive shell.

```
$ cplusdb notes.cdb init
$ cplusdb notes.cdb set greeting "hello world"
$ cplusdb notes.cdb set config --from-file config.txt
$ cplusdb notes.cdb commit -m "initial commit"
[main 59ae455] initial commit
 2 file(s), 2026-12-25 09:54:45 UTC
$ cplusdb notes.cdb log --oneline
59ae455 (HEAD -> main) initial commit
```

![cplusdb session](../../docs/screenshots/cplusdb/session.png)

## How it works

The `.cdb` file is an **append-only text log**: every state change appends one
record, and opening the database replays the log. Records are whitespace-free
because values are percent-escaped; binary values (NUL bytes included) round-trip.

| Record | Meaning |
| --- | --- |
| `blob <sha> <data>` | content-addressed blob (FNV-1a 64 → 16 hex chars) |
| `commit <sha> <p1> <p2> <ts> <branch> <msg>` | snapshot header; `p2` is set for merges |
| `entry <commit> <key> <blob>` | one member of a snapshot tree |
| `ref <branch> <commit>` / `unref <branch>` | branch pointer |
| `head <branch>` | the checked-out branch |
| `stage <key> <blob\|->` / `unstage <key>` / `clear` | the staging area |

The working tree is *HEAD's tree with the staged entries applied* — staging is
itself persisted, so a half-finished change survives between CLI invocations.
`compact` rewrites the log down to the live state (all commits, referenced blobs,
refs, HEAD, current stage).

### Merging

* **Fast-forward** — when the current branch is an ancestor of the other branch,
  its ref simply moves.
* **3-way merge** — otherwise the nearest common ancestor is found by BFS over
  both parent chains and each key is merged from `(base, ours, theirs)`:
  unchanged-both-ways, or changed on only one side, is resolved automatically.
* **Conflict** — if both sides changed the same key differently (including
  modify/delete), the merge writes nothing, prints a conflict report
  (`base` / `ours` / `theirs`) and exits 1. Resolve with `set`/`rm`, then commit.

## Commands

```
cplusdb <file.cdb> <command> [args]

  init                          create a new database
  set <key> <value...>          stage a record (or --from-file <path>)
  rm <key>                      stage a deletion
  unstage <key>                 drop a staged change
  status                        show staged changes
  commit -m <msg>               snapshot the working tree
  log [--oneline] [--all]       commit history (all parents reachable from HEAD)
  show <commit> [key]           commit header + tree, or one record's content
  diff [<a> [<b>]]              working tree vs HEAD, or commit vs commit
  branch [name | -d name]       list / create / delete branches
  checkout <branch> [--force]   switch branches (refuses with staged changes)
  merge <branch>                fast-forward or 3-way merge with conflict report
  restore <commit> [key]        stage a record (or the whole tree) from a commit
  compact                       rewrite the log down to live state
  verify                        check blob/parent/ref integrity
  stats                         database counters
  shell                         interactive shell (help, exit)
```

`<commit>` accepts `HEAD`, a branch name, a full sha or a ≥4-char unique sha prefix.

### Interactive shell

```
$ cplusdb notes.cdb shell
cplusdb shell on notes.cdb (branch main). Type 'help' or 'exit'.
cplusdb> set title "hello"
staged title (5 bytes, ...)
cplusdb> commit -m "from the shell"
[main 73b09ab] from the shell
cplusdb> log --oneline
```

Values with spaces can be double-quoted in the shell (`set msg "a b c"`).

### Diff output

Unified diff per changed key, computed with an LCS over lines (falls back to a
whole-block replace above ~4M DP cells):

```
$ cplusdb notes.cdb diff
diff --cplusdb a/config b/config
--- a/config
+++ b/config
@@ -1,2 +1,2 @@
 line1
-line2
+line2 changed
```

## Modern C+

The database is Modern C+ in the default compiler mode (no `--legacy-c`);
`src/cplusdb.cp` is built on the C+ SDK stdlib.

* **Arena-owned model** — `Db` is a class owning a `stdlib_arena`
  (`stdlib/arena.hp`): every blob payload, key, branch name, commit message and
  log field is arena-allocated through `Db::dup`/`Db::dupn`, so the original
  `malloc`/`realloc`/`free` bookkeeping and all its leak paths are gone.
* **CTL containers** — the blob, commit, ref and staging tables are
  `vector<Blob*, arena>`, `vector<Commit*, arena>`, `vector<Ref*, arena>` and
  `vector<Stage*, arena>` (`stdlib/ctl/vector.hp`); the change list, command
  tokens and diff scratch arrays (`Keys`, `Argv`, `vector<Line, arena>`,
  `vector<int, arena>`) are CTL vectors too. Records live in the arena, so
  pointers stay stable while the vectors grow.
* **Text** — every log record and diff hunk is assembled in an arena-backed
  `string<arena>` (`stdlib/ctl/string.hp`) and dropped when it has been written.
* **Lifetimes** — `Db` has a constructor and `drop()`; arena-backed `string`
  builders are dropped explicitly at the end of each command.

## Build

```sh
./build.sh        # macOS / Linux  -> bin/cplusdb   (c+ v0.3.3-alpha)
./build.ps1       # Windows        -> bin/cplusdb.exe
```

Only the C standard library is used (`stdio`, `stdlib`, `string`, `time`,
`stdarg`); the one POSIX call (`gmtime_r`) has a `_WIN32` `gmtime` fallback.

## Run in the browser (WebAssembly)

Built to `web/wasm/cplusdb.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`). The
shim's in-memory file system persists between commands in the browser
terminal, so the database file survives across runs.

Try it in `web/index.html`: `cplusdb /db.cdb init`, then
`cplusdb /db.cdb shell` (type `set hello world`, `commit first`, `log` in the
stdin box) or `cplusdb /db.cdb log`.

## Tests

```sh
python3 -m pytest tests/cplusdb -q      # 30 tests
```

The suite drives the real binary through `init`, `set`, `rm`, `unstage`,
`status`, `commit`, `log`, `show`, `diff`, `branch`, `checkout`, fast-forward and
3-way merges (clean, conflict, modify/delete conflict), `restore`, `compact`,
`verify` (including injected corruption), short-sha resolution and the shell.
See `tests/cplusdb/README.md`.

## Benchmark

Measured with `python3 benchmarks/cplusdb/bench.py --write` on an Apple M2
(macOS 27.2.1), 200 records, 30-commit history, 500-line diff. Every operation is
a *fresh process* (so numbers include load/replay and startup):

| Operation | median ms |
| --- | ---: |
| `set` one record | 7.74 |
| `commit` (replay log + snapshot) | 17.42 |
| `log --oneline` (open + replay 36 commits) | 19.74 |
| `show HEAD record/0000` (open + replay + blob read) | 21.84 |
| `diff` of a 500-line record (1 line changed) | 37.11 |
| baseline `git add` one file (new process) | 22.53 |

Staging 200 records took 1.66 s total with cplusdb (8.3 ms/record) versus 4.76 s
with `git add` (23.8 ms/file); the first commit took 17.4 ms versus 52.1 ms with
git. The `.cdb` file is 423 KB for this run (the log keeps every snapshot entry)
versus 53 KB for git's compressed `.git`. Full table in
`benchmarks/cplusdb/results.md`.

## Screenshots

| | |
| --- | --- |
| ![session](../../docs/screenshots/cplusdb/session.png) | ![history, diff, benchmark](../../docs/screenshots/cplusdb/log-diff-bench.png) |
| init → commit → branch → 3-way merge conflict | log, diff, verify, compact, benchmark |

## Design notes

* **Single file, no index**: there is no `.git` directory, no separate index and
  no compression — the record log is the database. `compact` is the analogue of
  `git gc`.
* **Staging is durable**: `stage`/`clear` records are part of the log, so
  `status` is identical across processes.
* **Hashing** is FNV-1a 64-bit rendered as 16 hex characters — enough for
  content addressing in a single file, not a cryptographic hash.
* C+ features used: the file is a C+ `.cp` translation unit built with `c+`;
  C+'s runtime bounds checks caught an out-of-range index in the log walk during
  development (`index 1 is outside the bounds of 'seen'`), which is why that
  walk now uses a fixed-size array.
