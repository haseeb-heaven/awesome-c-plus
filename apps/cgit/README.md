# cgit — Git-compatible version control in Modern C+

`cgit` is a real, self-contained implementation of the Git version-control
system written in **Modern C+** (default safe mode, `.cp` + `.hp` sources, no
`--legacy-c`). It reads and writes the on-disk Git formats directly — SHA-1
object ids, zlib-compressed loose objects, packfiles with OFS/REF deltas, the
v2 index, refs, reflogs, trees, commits, annotated tags — so repositories it
creates are accepted by the real `git` CLI (and vice versa).

```
$ cgit init demo && cd demo
$ echo "hello cgit" > hello.txt
$ cgit add .
$ cgit status --short
A  hello.txt
$ cgit commit -m "initial commit"
[main (root-commit) 08d8ed0] initial commit
$ git fsck --full && git log --oneline
08d8ed0 initial commit
```

![cgit terminal session](https://raw.githubusercontent.com/haseeb-heaven/awesome-c-plus/develop/docs/screenshots/cgit/session.png)

## Highlights

- **Git object model**: SHA-1 object ids, zlib loose objects, `.idx` v2 pack
  index reading, packfiles with OFS_DELTA / REF_DELTA chains, trees, commits,
  annotated and lightweight tags.
- **Index (`.git/index` v2/v3 read, v2 write)** with stage entries (1/2/3) for
  merge conflicts, sorted entries, 8-byte padding and SHA-1 trailer.
- **Full working-tree workflow**: `init`, `add` (with `.gitignore`),
  `status` (long + `--porcelain`), `commit` (`-a`, `--allow-empty`,
  `--author`), `diff` (Myers line diff, `--staged`, `--stat`, `--name-only`,
  `--name-status`, `--exit-code`), `log`, `show`, `branch`, `tag`,
  `checkout`, `switch`, `restore`, `reset` (`--soft`/`--mixed`/`--hard`, path
  unstaging), `rm`, `merge`, `remote`, `fetch`, `pull`, `push`, `clone`.
- **Three-way merges**: recursive tree merge plus a line-level diff3 merge
  that writes standard `<<<<<<< HEAD` / `=======` / `>>>>>>> <branch>` conflict
  markers and staged 1/2/3 index entries. Fast-forward, modify/delete,
  add/add and binary conflicts are all handled.
- **Transports**: local paths and `file://` clone/fetch/pull/push, plus a
  **smart HTTP v0 client** (discovery + `git-upload-pack` with `side-band-64k`
  and packfile unpacking) for `clone` over `http://` / `https://`.
- **`.gitignore`** matching with dir-only rules, `!` negation, anchored
  patterns, `*`/`?`/`[...]` globs and nested `.gitignore` files.
- **Plumbing**: `cat-file` (`-t/-s/-p/-e`, including `rev:path`), `rev-parse`
  (`HEAD~N`, `^N`, short ids), `ls-files [-s]`, `hash-object [-w]`, `fsck`.
- **Self checks**: `--selftest` runs 23 built-in unit checks (SHA-1 vectors,
  zlib round-trip, delta application, Myers diff, diff3 merge, ignore
  matching, index/tree/commit round-trips).

## Build and run

Toolchain: C+ compiler `c+` **v0.3.3-alpha** (`PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"`).
Dependencies: system **zlib** and **libcurl** (both link through the C ABI;
libcurl is used only for the smart-HTTP transport, zlib for every object).

```sh
# macOS / Linux
cd apps/cgit
./build.sh                 # release build -> bin/cgit (+ dist/cgit-<os>-<arch>)
./build.sh --debug         # debug build

# Windows (PowerShell) — requires the C+ SDK plus zlib and libcurl (e.g. vcpkg); not exercised in CI
./build.ps1
```

Release binary: `apps/cgit/dist/cgit-macos-arm64` (macOS arm64, built with
`--release --sanitize=none`). The project also builds through
`scripts/build-all.sh cgit`.

## Usage examples

```sh
cgit init -b main repo && cd repo
printf 'hello\n' > hello.txt && cgit add hello.txt
cgit commit -m "initial commit"
cgit log --oneline
cgit diff HEAD~1 HEAD --stat

cgit checkout -b feature
printf 'feature\n' > feature.txt && cgit add . && cgit commit -m "feature work"
cgit checkout main
cgit merge feature                    # fast-forward
cgit log --oneline

cgit branch -v
cgit tag -a v1.0 -m "release one"
cgit cat-file -t v1.0                 # tag
cgit cat-file -p HEAD:hello.txt       # blob contents

cgit remote add origin ../remote.git
cgit push origin main
cgit clone /path/to/repo copy         # local clone
cgit clone http://127.0.0.1:8000/project.git http-copy   # smart HTTP clone
cgit pull origin main

cgit restore --staged hello.txt       # unstage
cgit restore hello.txt                # discard worktree change
cgit reset --hard HEAD~1              # move branch + index + worktree
```

Run `cgit --help` for the complete command list.

## Feature and compatibility matrix

| Area | Status | Notes / honest gaps |
| --- | --- | --- |
| Loose objects (read/write) | ✅ | `zlib` streams, `"type size\0"` headers, SHA-1 ids |
| Packfiles (read) | ✅ | `.idx` v2 lookup, non-delta + `OFS_DELTA` / `REF_DELTA` chains (verified against `git gc --aggressive` packs) |
| Packfiles (write) | ⚠️ | smart-HTTP clone unpacks the received pack into loose objects; cgit never writes a `.pack` |
| `.idx` v1 | ⚠️ | parser present, untested |
| Index v2/v3 | ✅ | v2 written, v3 read; extensions (TREE/REUC) are ignored, not preserved |
| Refs / packed-refs | ✅ | read loose + packed refs, write loose refs with reflogs for `HEAD`/branches |
| Reflog | ⚠️ | written for commits/checkouts/merges/fetches; `reflog` / `@{n}` commands not implemented |
| Trees / commits / tags | ✅ | annotated tags (`-a -m`), lightweight tags, tag peeling |
| `status` | ✅ | long + `--short`/`--porcelain`, ahead/behind vs upstream, unmerged detection |
| `diff` | ✅ | Myers line diff; `--staged`, rev vs worktree, rev vs rev, `--stat`, `--name-only`, `--name-status`, `--exit-code`, binary notice; no rename detection, no `--word-diff`, no colour |
| `merge` | ✅ | fast-forward, recursive 3-way, diff3 conflict markers, conflict stages, binary/modify-delete add-add conflicts; no rename detection, no `--continue`/`--abort` (commit after resolving), no octopus |
| `rebase`, `cherry-pick`, `stash`, `revert`, `bisect` | ❌ | not implemented |
| Submodules | ❌ | gitlink tree entries are skipped |
| `.gitignore` | ✅ | `*`, `?`, `[...]`, `**` via fnmatch, `!` negation, dir-only, anchored, nested files, `.git/info/exclude`; no global `core.excludesFile` |
| `clone` local / `file://` | ✅ | copies reachable objects as loose objects; empty repositories supported |
| Smart HTTP clone | ✅ | protocol v0 `info/refs` + `git-upload-pack`, `side-band-64k`; no protocol v2, no dumb HTTP |
| `fetch` / `pull` / `push` | ✅ local + `file://` | push updates a local/bare remote directly; non-fast-forward rejected unless `--force`; push to a checked-out branch of a non-bare repo is refused |
| Push over HTTP(S) | ❌ | refused with a clear error |
| Shallow clones / partial clones | ❌ | full clone only |
| SHA-256 repositories | ❌ | SHA-1 only (`object-format=sha1`) |
| SHA-1 collision detection | ❌ | plain SHA-1 |
| Hooks, attributes, LFS, sparse checkout | ❌ | not implemented |
| Multiple worktrees, `gitdir:` file | ✅ | cgit follows `.git` files containing `gitdir:` |

## Design notes

- `src/sha1.hp` — RFC 3174 SHA-1 implementation (self-contained).
- `src/zlibio.hp` — streaming deflate/inflate on top of the `zlib` C ABI.
- `src/object.hp` — object hashing, loose store, pack index/packfile reader
  with delta resolution, delta application, pack unpacking, tree/commit/tag
  parsing and serialization.
- `src/index.hp` — `.git/index` v2/v3 reader and v2 writer, staging helpers.
- `src/refs.hp` — config parser (`user.name`, `remote.*`), refs/reflogs,
  revision expression resolution (`rev`, `rev^`, `rev^N`, `rev~N`, abbreviated
  SHA-1 prefixes).
- `src/ignore.hp` — `.gitignore` rule loading and matching.
- `src/diff.hp` — line splitting, Myers O(ND) match computation (prefix/suffix
  trimmed, bounded work for pathological inputs) and unified diff formatting.
- `src/merge.hp` — line-level three-way merge (diff3-style) and recursive
  tree merge with conflict staging.
- `src/worktree.hp` — index ↔ worktree materialization, tree flattening and
  recursive tree building from the index.
- `src/http.hp` — pkt-line framing and the smart-HTTP client (libcurl).
- `src/cmd_core.hp`, `src/cmd_sync.hp`, `src/cmd_transport.hp` — the command
  implementations.
- `src/selftest.hp` — the `--selftest` checks.

Everything is compiled as a single C+ translation unit (`src/cgit.cp` includes
the `.hp` modules in dependency order), mirroring the pattern used by the
other C+ ports in this repository.

## Tests

```sh
python3 -m pytest tests/cgit -q
# or, through the repository runner:
bash scripts/test-all.sh cgit
```

The suite contains **111 tests** across five files (see
[`tests/cgit/README.md`](../../tests/cgit/README.md)): unit checks via
`--selftest`, CLI contract and negative tests, core porcelain/plumbing,
merge/conflict scenarios, transports (local + smart HTTP against a local
`git http-backend`), and two-way interoperability with the real `git` CLI
(including `git gc` packfiles and merge-conflict fixtures).

## Benchmarks

Measured with `python3 benchmarks/cgit/bench.py` on this machine
(Apple silicon macOS arm64, `git 2.39.1`); see
[`benchmarks/cgit/results.md`](../../benchmarks/cgit/results.md) for the full
run and methodology.

| Workload | cgit (ms) | git (ms) | cgit / git |
| --- | ---: | ---: | ---: |
| `init -b main` | 18.3 | 69.3 | 0.26x |
| `add` 100 files (~30 lines each) | 47.1 | 432.6 | 0.11x |
| `commit` (initial, 100 files) | 12.4 | 99.8 | 0.12x |
| `status` clean (40 files) | 144.6 | 51.0 | 2.84x slower |
| `status` with 1 modified file | 329.5 | 54.4 | 6.06x slower |
| `log --oneline` (20 commits) | 36.0 | 52.6 | 0.68x |
| `log --oneline` (100 commits) | 29.3 | 57.3 | 0.51x |
| `rev-parse HEAD~10` | 25.8 | 44.3 | 0.58x |
| `diff` (1200-line file, 1 line changed) | 23.8 | 36.2 | 0.66x |
| `merge` 3-way (400-line file, 2 edits) | 14.4 | 199.6 | 0.07x |
| `clone` local (20 commits, 800 files) | 785.6 | 705.9 | 1.11x slower |

cgit is faster on object-writing and history-reading operations, and slower on
`status` (it re-hashes tracked files instead of trusting the index stat cache)
and local `clone` (objects are written loose instead of reusing a packfile).

## Screenshots

- [`docs/screenshots/cgit/session.png`](../../docs/screenshots/cgit/session.png) —
  a real terminal session: init, add, commit, status, log, branch, merge and
  diff.

## Differences from git to be aware of

- Default initial branch is `main` (configurable with `init -b`).
- `cgit commit` requires `-m`; there is no editor-driven message flow.
- `cgit log` walks reachable commits ordered by committer date (ties keep
  traversal order); git's date-order heuristics can differ on complex graphs.
- `merge-base` is the newest common ancestor by committer time (no
  generation-number heuristics).
- Object writes are not fsynced/atomic beyond write-then-rename for loose
  objects.
- `git push` to a `file://` remote in real git goes through `git-receive-pack`;
  cgit writes the remote repository directly (objects + ref) when it has
  filesystem access.
