> **Historical document — Phase 0 snapshot (2026-12-25).** This roadmap records
> the planning audit taken before the HAS-7…HAS-50 expansion; counts, project
> names and statuses below are out of date (the showcase now has 75 projects
> and the expansion is complete except for in-flight items listed in
> `docs/audit/MASTER_AUDIT.md`). For current state read `README.md` and the
> audit under `docs/audit/`. Do not use this file as a status source.

# C+ Expansion Roadmap (Phase 0 audit)

Measured on macOS arm64 (Apple Silicon MacBook Pro), C+ **0.3.3-alpha**, default
safe mode, release builds `c+ build --release --sanitize=none`. Inventory is
from `develop`; the proposed list is issues **HAS-7 … HAS-50** (44 projects)
assigned to crew threads CSH-43 … CSH-85. All capability claims below come from
probes that were actually compiled and run on this machine — the probe sources
and recorded results are kept in
`handoffs/CSH-42/probes/` under the Captain's artifacts
(`~/.capy/artifacts/captain-c-plus-apps/`).

## 1. Existing project inventory

29 shipped projects under `apps/` (22) and `games/` (7), plus two support
folders. `LOC` counts `.cp`/`.hp` lines; `Tests` counts `def test_*` functions
under `tests/<project>/`; `Gate` = has bench + dist binary + screenshot.

| Project | Group | What it does | LOC | Tests | Gate | Gaps | Overlap with proposed |
| --- | --- | --- | ---: | ---: | --- | --- | --- |
| `catatui` | apps | Double-buffered TUI toolkit (layout, widgets, events, term guard, snapshot mode) | 3546 | 32 | ✅ | — | **Shared base** for cvi, chtop, cmc, cgdb, cemacs, cwireshark, cdbstudio, cstudio |
| `cawk` | apps | AWK interpreter (port of Blood bawk) | 3872 | 2 | ✅ | — | Scripting language overlap with csh/cbash; ccoreutils |
| `cdu` | apps | Disk-usage analyzer (port of Blood bdu) | 2059 | 2 | ✅ | — | ccoreutils (du) |
| `cfd` | apps | File finder (port of Blood bfd) | 1633 | 2 | ✅ | — | ccoreutils (find) |
| `cgrep` | apps | Recursive search (port of Blood bgrep) | 2722 | 2 | ✅ | — | ccoreutils (grep) |
| `cjq` | apps | JSON query/filter engine (port of Blood bjq) | 2841 | 2 | ✅ | — | uq (JSON query) |
| `cpip` | apps | Offline pip-compatible wheel installer | 4648 | 29 | ✅ | — | none |
| `cplus-anything` | apps | LLM porting skill + checker + differential harness | 1160 | 23 | ✅ | — | none |
| `cplusdb` | apps | Single-file branching record database (`branch/diff/merge/restore`) | 3841 | 23 | ✅ | — | cleveldb, cgit (storage/diff patterns) |
| `ctools` | apps | PATH shims/aliases for the Blood CLI suite | 945 | 2 | ✅ | — | none |
| `demos` | apps | C+ language demos (C + `.cp` samples) | 0 | 21 | ✅ | mostly `.c`, not an app | language reference |
| `macos-computer-use` | apps | macOS Accessibility/CoreGraphics automation CLI | 1511 | 20 | ✅ | macOS only | none |
| `macos-launcher` | apps | Fuzzy hotkey app launcher | 776 | 9 | ✅ | macOS only | none |
| `mu` | apps | LLM HTTP/SSE chat CLI (raw sockets + curl fallback) | 1780 | 28 | ✅ | — | ccurl, cpostman (HTTP/SSE client) |
| `python-parser` | apps | Zero-copy Python 3 parser and AST | 2807 | 33 | ✅ | Captain notes a `cpython` rename in flight | parser pattern for ccplus, csql-parser, cshell-parser, ctreesitter, cformat |
| `red-browser` | apps | Native AppKit + WKWebView browser | 262 (+ `.m` bridge) | 8 | ✅ | ObjC bridge (`bridge.m`, documented shim) | desktop UI reference for cdbstudio/cpostman/cwriter |
| `rivet-actors` | apps | Durable realtime actor runtime | 2694 | 30 | ✅ | — | ckafka (durable log/actors), cprometheus |
| `sewing-pattern` | apps | Cloth constraint solver + pattern layout | 953 | 12 | ✅ | — | none |
| `cody` | apps | Code editor (formerly smoo) with piece-table buffer, indent detection, bracket matching, SDL3 UI + browser WASM | 985 | 9 | ✅ | — | cvi, cemacs, cwriter, cstudio (editor buffer core) |
| `stillroom-backend` | apps | Minimal HTTP server | 3708 | 38 | ✅ | — | cnginx, chaproxy, cprometheus |
| `theos-reader` | apps | mmap reader app for Theos Study Bible | 828 | 9 | ✅ | — | none |
| `tic-tac-toe` | apps | Terminal tic-tac-toe vs deterministic opponent | 165 | 3 | ❌ | no dist binary, no bench, no screenshot; GUI remake in CSH-47 | none |
| `tools` | apps | Shell screenshot helpers (not a project) | 0 | 0 | — | placeholder; fold into `demos` or remove | — |
| `uq` | apps | YAML/JSON/XML/TOML parser, converter, query CLI | 7005 | 38 | ✅ | — | **Shared JSON/format lib** for clsp, cpostman, cprometheus, cdbstudio, ckafka, cwireshark |
| `doom-cplus` | games | DOOM E1M1 port (SDL3 + WASM) | 2853 | 7 | ✅ | — | SDL3/WASM reference |
| `formula-cplus` | games | 3D Formula racing port (software 3D) | 4914 | 9 | ✅ | — | software renderer pattern for cblender |
| `last-drop` | games | Slingshot/flood game port | 3223 | 9 | ✅ | — | SDL3 reference |
| `pacman` | games | Pac-Man port (SDL3 + WASM) | 2434 | 12 | ✅ | — | SDL3/WASM reference |
| `maze-3d` | games | First-person raycast maze | 390 | 0 | ❌ | covered only by `tests/wasm` smoke; no bench, no dist, no screenshot | none |
| `retro-maze-3d` | games | GameBoy-green raycast maze | 525 | 0 | ❌ | same as maze-3d | none |
| `snake` | games | Grid snake (SDL3 + WASM) | 355 | 0 | ❌ | same as maze-3d | none |
| `common` | games | shared game helpers | — | — | — | support folder | — |

Root infrastructure already in place: `scripts/bootstrap-toolchain.sh`,
`scripts/build-all.sh`, `scripts/test-all.sh`, `scripts/bench-all.sh`,
`web/build-wasm.sh` + `web/wasm_shim/` (C+ → `--emit-c` → clang wasm32, 13
targets), CI in `.github/workflows/{ci,pages,release}.yml`, and
`benchmarks/{compare,cli-ports,blood-benchmarks}`.

## 2. Compiler / stdlib feasibility (C+ 0.3.3-alpha, safe mode)

Compiled with `c+ build <probe>.cp --release --sanitize=none`; every ✅ below
built and ran successfully on this machine.

| Capability | Probe | Result | Notes for the new projects |
| --- | --- | --- | --- |
| POSIX threads | `pthread_create/join` + mutex, 20 000 increments | ✅ built + ran (`acc=20000`) | usable for servers/workers; see borrow rule below |
| CTL threads | `stdlib/thread.hp` `mutex` + `guard` in a worker | ✅ (`counter=5000`) | prefer over raw pthread mutex |
| TCP sockets | loopback `socket/bind/listen/accept/connect` | ✅ | stdlib `net.hp` has RAII `listener(port)`/`connection(fd)` (server side, no client connect ctor); existing servers use POSIX directly |
| `mmap` | map temp file RW, verify bytes | ✅ | for readers/DBs (theos-reader, csqlite, cleveldb) |
| `fork` / `exec` / `posix_spawn` | `fork+waitpid`, `posix_spawn("/bin/echo")` | ✅ | process supervision, shells, cstudio build runner |
| PTY | `posix_openpt/grantpt/unlockpt/ptsname` + fork + `setsid` + slave + `execl /bin/sh` | ✅ (`pty-ok`) | ctmux, csh, cstudio terminal |
| `kqueue` | `EVFILT_READ` on pipe; `EVFILT_VNODE` on file | ✅ both | macOS event loop + file watch; Linux will need an `epoll`/`inotify` branch |
| `dlopen`/`dlsym` | load `libSystem.B.dylib`, call `puts` | ✅ | plugin systems |
| OpenSSL 3 (C ABI) | EVP SHA-256 via `-lcrypto` | ✅ | Homebrew headers/libs (`/opt/homebrew`), not in SDK |
| libsodium (C ABI) | `sodium_init` + `crypto_secretbox_easy/open` | ✅ | Homebrew; static `libsodium.a` and `libcrypto.a` exist |
| SDL3 | hidden window + renderer + clear/present, `SDL_VIDEODRIVER=dummy`, SDL **3.4.22** | ✅ | Homebrew `-lSDL3`; SDK wrapper `stdlib/gfx_sdl3.hp` also ✅ |
| Nuklear | upstream `nuklear.h` with `NK_IMPLEMENTATION` | ❌ safe mode (`CPLUS-LIFETIME` in upstream header); ✅ only with `--legacy-c` | use `stdlib/gfx_nuklear.hp` (✅ safe mode with `-I …/stdlib/nuklear -I …/third_party/nuklear`) or microui |
| WebAssembly | `c+ --emit-c` → `clang --target=wasm32 -ffreestanding -nostdinc` | ✅ (432 B `.o`) | `web/build-wasm.sh` already ships 13 WASM targets; no threads/sockets in wasm |
| DNS | `getaddrinfo("localhost","80")` | ✅ | clients/servers |
| termios / ioctl / poll / fcntl | `tcgetattr`, `TIOCGWINSZ`, `poll`, `F_GETFL` inside a tty | ✅ | outside a tty these correctly return -1 |
| `sysctl` / `ptrace` / `/dev/bpf` / ScreenCaptureKit | not probed | ⚠️ unknown | required by chtop, cgdb, cwireshark, cobs — verify per project |

Safe-mode rules the probes exposed (these are build *errors*, not hints):

- Returning `NULL` from a non-nullable pointer function is `CPLUS-NONNULL`.
- Passing a stack variable's address to `pthread_create` is `CPLUS-BORROW`
  (warning-as-error): pass static or heap data.
- `(void *)1` integer→pointer is `CPLUS-FFI` warning-as-error: pass real objects.
- Runtime bounds checks are enforced in release builds: an out-of-bounds
  `ct[32]` in a probe aborted with `index 32 is outside the bounds of 'ct'`.
- Release binaries need `--sanitize=none`, otherwise they depend on the LLVM
  UBSan dylib (existing convention).

## 2b. The 44 proposed projects (HAS-7 … HAS-50) and feasibility today

Feasible = the core runtime primitives the project needs were probed ✅ above
(or are pure CLI/parsing). Risk is driven by scope and unprobed OS APIs.

| Issue | Project | Scope | Feasible with C+ 0.3.3-alpha today | Shared deps | Risk |
| --- | --- | --- | --- | --- | --- |
| HAS-7 | `cvi` | Vim-style modal terminal editor | Yes — catatui + termios/ioctl/poll ✅; pure CLI | catatui, cody buffer ideas | low |
| HAS-8 | `csh` | POSIX shell | Yes — fork/exec/posix_spawn + pty + poll ✅; job control (setpgid/tcsetpgrp) unprobed | cshell-parser, cawk patterns | medium |
| HAS-9 | `cbash` | Bash-inspired shell | Yes — same primitives; scope larger than csh | cshell-parser, cawk | medium |
| HAS-10 | `ctmux` | Terminal multiplexer | Yes — posix_openpt/fork/exec/pty ✅, kqueue ✅ (Linux epoll branch to add) | catatui, pty helper | low-medium |
| HAS-11 | `chtop` | Interactive process monitor | Mostly — reads via sysctl/libproc on macOS, /proc on Linux (unprobed); TUI ✅ | catatui, termios | low |
| HAS-12 | `cemacs` | Extensible terminal editor | Editor yes; Lisp-subset interpreter is the bulk | catatui, cvi/cody buffer | high |
| HAS-13 | `ccoreutils` | Core Unix file/text utilities | Yes — file/fs/process syscalls; CLI only | — | low (define vs cgrep/cfd/cdu) |
| HAS-14 | `cgit` | Git-compatible VCS | Mostly — zlib in system SDK, SHA-1/256 via OpenSSL ✅; pack/idx protocol in-tree | cplusdb patterns, cssh (transport), ccurl (HTTP) | high |
| HAS-15 | `cmc` | Midnight-Commander-style file manager | Yes — catatui ✅ + pty preview ✅ — shipped: `apps/cmc` (7,552 LOC, 84 tests, own cell-grid renderer) | catatui, pty helper | low |
| HAS-16 | `cssh` | SSH client and transport | Primitives ✅ (OpenSSL/libsodium), but SSH KEX/ciphers/channel protocol must be written in-tree | catatui (session UI) | high |
| HAS-17 | `csqlite` | Embedded relational SQL DB | Yes — file I/O/locks/mmap ✅; parser/VM/B-tree in-tree | csql-parser (optional), csqlite | medium |
| HAS-18 | `credis` | Redis-compatible in-memory server | Yes — sockets + kqueue/poll ✅; event loop in-tree | — | medium |
| HAS-19 | `cleveldb` | Ordered embedded KV store | Yes — mmap/write/fsync ✅ | cplusdb page ideas | medium |
| HAS-20 | `cduck` | Analytical SQL engine | Yes — columnar executor + CSV/JSON I/O (uq) | csql-parser, uq | medium |
| HAS-21 | `cpg` | PostgreSQL-inspired client-server DB | Server + threads ✅; wire protocol, WAL, MVCC in-tree | csqlite/csql-parser | high |
| HAS-22 | `cdbstudio` | Database management desktop app | Yes — SDL3 ✅ or catatui TUI; live DB connections needed | csqlite, csql-parser, catatui | medium |
| HAS-23 | `ccplus` | C compiler frontend | Parser/sema/CLI yes; codegen to a backend is a large scope | python-parser pattern, cformat | high |
| HAS-24 | `cshell-parser` | POSIX shell lexer/parser/AST | Yes — pure parsing | — | low |
| HAS-25 | `csql-parser` | SQL lexer/grammar/parser/AST | Yes — pure parsing | — | low |
| HAS-26 | `cbison` | Parser generator | Yes — table generation + C output | cflex (optional) | medium |
| HAS-27 | `cflex` | Lexer generator | Yes — DFA + C output | — | low |
| HAS-28 | `ctreesitter` | Incremental syntax framework | Yes — pure algorithms | python-parser patterns | medium |
| HAS-29 | `clsp` | Language Server Protocol framework | Yes — JSON-RPC over stdio/sockets ✅ | uq (JSON) | medium |
| HAS-30 | `cformat` | C+ formatter | Yes — tokenizer/AST + rewrite | ccplus tokenizer | medium |
| HAS-31 | `cwasm` | WebAssembly reader/validator | Yes — binary format | — | medium |
| HAS-32 | `celf` | ELF reader/writer/inspector | Yes — binary format (host-independent) | — | low-medium |
| HAS-33 | `cgdb` | Debugger frontend | TUI yes; backend via `lldb` child over pty ✅ (ptrace/Mach unprobed) | catatui, pty helper | high |
| HAS-34 | `cstudio` | Full development studio (IDE) | Shell yes — SDL3 ✅, pty ✅, posix_spawn ✅, c+ JSON diagnostics ✅; LSP/debugger integration pending | cody, catatui, clsp, cgdb, cformat, cvi | high (largest scope) |
| HAS-35 | `cnginx` | HTTP server + reverse proxy | Yes — sockets + kqueue ✅ (epoll on Linux); TLS needs OpenSSL | stillroom-backend, ccurl | medium |
| HAS-36 | `chaproxy` | Load balancer | Yes — same event loop + threads ✅ | cnginx HTTP core | medium |
| HAS-37 | `ccurl` | HTTP client/transfer library | Yes — sockets ✅, OpenSSL TLS available via Homebrew | uq, OpenSSL | medium |
| HAS-38 | `cwget` | Download manager | Yes — on top of ccurl | ccurl | low-medium |
| HAS-39 | `crsync` | Incremental file synchronization | Yes — hashing ✅, mmap ✅, transport via ccurl/cssh | ccurl, cssh | medium |
| HAS-40 | `cprometheus` | Metrics collector + exporter | Yes — HTTP server + JSON (uq) + threads ✅ | ccurl, uq, sockets | low-medium |
| HAS-41 | `cmemcached` | Memory cache server | Yes — sockets + threads ✅ | — | low |
| HAS-42 | `ckafka` | Event-streaming subset | Log storage/network yes; protocol + consumer groups large | rivet-actors patterns, sockets | high |
| HAS-43 | `cobs` | Screen recording + broadcasting | Unknown — ScreenCaptureKit/VideoToolbox/AVFoundation via ObjC shim (allowed) + SDL3 preview ✅ | SDL3 | high (OS permissions) |
| HAS-44 | `caudacity` | Audio editor | Yes — SDL3 audio / miniaudio (bundled) + SDL3 UI ✅ | SDL3 | medium-high |
| HAS-45 | `cgimp` | Raster image editor | Yes — stb_image/stb_image_write (bundled) + SDL3 canvas ✅ | SDL3 | high (scope) |
| HAS-46 | `cinkscape` | Vector editor | Yes — SDL3 UI + own path rasterizer | SDL3 | high |
| HAS-47 | `cwriter` | Document editor | Yes — SDL3 UI + text layout | cody buffer, SDL3 | medium-high |
| HAS-48 | `cblender` | 3D modelling + rendering | Rendering via formula-cplus software pipeline / mesh3d.hp; modelling UI is very large | formula-cplus patterns, SDL3 | very high |
| HAS-49 | `cpostman` | API development studio | Yes — SDL3 or catatui UI, HTTP via ccurl, JSON via uq | ccurl, uq, catatui | medium |
| HAS-50 | `cwireshark` | Network packet analysis | Capture needs `/dev/bpf` (root) or pcap lib; dissection UI via catatui/SDL3 ✅ | catatui / SDL3 | high (privileged capture) |

## 3. Dependency graph

```mermaid
graph LR
  subgraph existing[Existing shared apps]
    catatui; uq; cody; stillroom[stillroom-backend]; rivet[rivet-actors]
    cplusdb; pythonparser[python-parser]; cgrep; cfd; cdu; cawk; mu
    formula[formula-cplus]; webwasm[web/build-wasm.sh]
  end
  subgraph parsers[Parsers & generators]
    cshellp[cshell-parser]; csqlp[csql-parser]; cflex; cbison; ctreesitter
  end
  catatui --> cvi; catatui --> chtop; catatui --> cmc; catatui --> cgdb
  catatui --> cemacs; catatui --> cdbstudio; catatui --> cwireshark; catatui --> cstudio; catatui --> cpostman
  uq --> clsp; uq --> cpostman; uq --> cprometheus; uq --> cdbstudio; uq --> ckafka; uq --> cduck
  cody --> cvi; cody --> cemacs; cody --> cwriter; cody --> cstudio
  stillroom --> cnginx; stillroom --> chaproxy; stillroom --> cprometheus
  rivet --> ckafka; cplusdb --> cleveldb; cplusdb --> cgit
  pythonparser --> ccplus; pythonparser --> ctreesitter; cgrep --> ccoreutils; cfd --> ccoreutils; cdu --> ccoreutils
  cawk --> csh; cawk --> cbash; mu --> ccurl
  formula --> cblender; webwasm --> cwasm
  cshellp --> csh; cshellp --> cbash; csqlp --> csqlite; csqlp --> cduck; csqlp --> cpg; csqlp --> cdbstudio
  csqlite --> cpg; csqlite --> cdbstudio; csqlite --> cstudio
  cflex --> cbison; cbison --> ccplus; cflex --> ccplus
  clsp --> cstudio; cgdb --> cstudio; cformat --> cstudio; cvi --> cstudio
  ccurl --> cwget; ccurl --> crsync; ccurl --> cpostman; ccurl --> cprometheus; ccurl --> cgit; ccurl --> cstudio
  cssh --> cgit; cssh --> crsync; cssh --> cstudio
  cnginx --> chaproxy
  ctmux --> cstudio; ctmux --> csh
```

Dependency tiers (a project can start once everything in earlier tiers is
available; "patterns" means copy ideas/code, not link):

| Tier | Projects | Blocked by existing apps |
| --- | --- | --- |
| 0 — no deps | ccoreutils, cflex, cbison (after cflex), cwasm, celf, cshell-parser, csql-parser, ctreesitter, cmemcached, cleveldb, ctmux, chtop, cmc, cvi, csh, cbash, credis, csqlite, cnginx, cssh, ccplus, cformat, ccurl, cwget, chaproxy, cprometheus, ckafka, cobs, caudacity, cgimp, cinkscape, cwriter, cblender, cwireshark | catatui (via copy), cody, stillroom-backend, rivet-actors, formula-cplus |
| 1 — one shared lib | cduck (csql-parser, uq), cpg (csqlite, csql-parser), cdbstudio (csqlite, csql-parser, catatui), clsp (uq), cgdb (catatui, pty), cgit (cssh, ccurl, cplusdb patterns) | — |
| 2 — two+ shared libs | crsync (ccurl + cssh), cpostman (ccurl + uq + catatui), cstudio (cody + catatui + clsp + cgdb + cformat + cvi) | — |

## 4. Reusable shared infrastructure

Repository rule (`docs/CONVENTIONS.md`): shared code is **copied into the
project**, never imported across project folders. Each component below has one
owner; consumers vendor a pinned copy read-only. Only the owner edits the
canonical file.

| Component | Canonical home | Consumed by | Action |
| --- | --- | --- | --- |
| TUI toolkit (buffer, layout, widgets, events) | `apps/catatui` (3546 LOC) | cvi, chtop, cmc, cgdb, cemacs, cdbstudio, cwireshark, cstudio, cpostman, cbash (optional) | copy module as-is; report improvements back to catatui in a separate PR |
| JSON / YAML / TOML / XML parse + emit | `apps/uq` (7005 LOC) | clsp, cpostman, cprometheus, cdbstudio, ckafka, cwireshark, cduck, cstudio | copy the JSON subset; keep `cjq`/`uq` CLIs untouched |
| Piece-table editor buffer | `apps/cody` | cvi, cemacs, cwriter, cstudio | copy buffer + undo core |
| HTTP/1.1 server + parser | `apps/stillroom-backend` | cnginx, chaproxy, cprometheus | copy request/response parser |
| Durable actor log + scheduler | `apps/rivet-actors` | ckafka, cprometheus | copy log/scheduler ideas |
| Page/versioning store | `apps/cplusdb` | cleveldb, cgit | copy page/diff logic |
| Language-frontend pattern (zero-copy lexer/AST) | `apps/python-parser` | ccplus, csql-parser, cshell-parser, ctreesitter, cformat | copy tokenizer/AST layout |
| WASM toolchain | `web/build-wasm.sh` + `web/wasm_shim/` | cwasm, browser builds for CLI tools | reuse pipeline for `--emit-c` + wasm32 |
| SDL3 / GUI wrapper | SDK `stdlib/gfx_sdl3.hp`; `third_party/{stb,miniaudio,raylib}`; `stdlib/microui` | cobs, caudacity, cgimp, cinkscape, cwriter, cblender, cdbstudio, cpostman, cstudio | never use `--legacy-c`; for Nuklear use `stdlib/gfx_nuklear.hp` |
| Existing `cgrep`/`cfd`/`cdu`/`cjq`/`cawk` | their own folders | ccoreutils should implement only the missing utilities and copy patterns where useful | no behavioural duplication |

New shared modules to agree on early (owner is the only writer):

| Module | Owner project | Consumers | Contract to freeze in M1 |
| --- | --- | --- | --- |
| PTY / terminal session helper (`openpty`, raw mode, resize, spawn) | `ctmux` | csh, cbash, cvi, chtop, cgdb, cstudio | header-only `.hp` + tiny `.cp` |
| HTTP + TLS client | `ccurl` | cwget, crsync, cpostman, cprometheus, cstudio (fetch), cgit (smart HTTP) | request/response structs + streaming callback |
| SSH transport | `cssh` | cgit, crsync, cstudio | exec channel + sftp-ish put/get |
| SQL AST | `csql-parser` | csqlite, cduck, cpg, cdbstudio, cpostman | AST node enum + parse API |
| Shell AST | `cshell-parser` | csh, cbash | AST node enum + parse API |
| Grammar generators | `cflex` / `cbison` | csql-parser, cshell-parser, ccplus | C output compatible with `c+` |
| LSP client | `clsp` | cstudio | JSON-RPC framing + capability handshake |
| Crypto hashing/signing helpers (hash, HMAC, base64, constant-time compare) | `cssh` (wraps OpenSSL/libsodium) | cgit, crsync, ccurl | one `.hp`; static link first |

## 5. Parallel execution plan

Conflict analysis (from the repo layout and `scripts/*-all.sh`, which discover
project folders dynamically):

| Shared path | Conflict risk | Rule |
| --- | --- | --- |
| `apps/<p>/`, `tests/<p>/`, `benchmarks/<p>/`, `docs/screenshots/<p>/` | none between projects (disjoint folders) | project thread owns only its own folders |
| root `README.md` catalogue row | **high** — every project adds a row | each thread edits exactly one row in its own section; Captain merges PRs sequentially |
| `scripts/*-all.sh`, `.github/workflows/release.yml` | low | only the Captain changes these |
| `docs/ROADMAP.md` | none after this PR | read-only for project threads |
| another project's folder (e.g. `apps/catatui`) | medium | never edit; copy and open a separate follow-up PR to the owner |

Waves (projects in the same wave touch disjoint files and can run
concurrently; "as assigned" lists the crew threads that already exist):

| Wave | Workstreams | Notes |
| --- | --- | --- |
| 0 — done | Phase 0 audit (this document, CSH-42) | probes + roadmap |
| 1 — milestones | cvi (CSH-43), csh (CSH-44), csqlite (CSH-45), cstudio (CSH-46), tic-tac-toe GUI (CSH-47) | highest value; start immediately |
| 2 — foundations | cshell-parser + csql-parser (CSH-51), cbison + cflex (CSH-49), ctmux + chtop (CSH-50), ccoreutils (CSH-52), credis (CSH-54), cleveldb (CSH-55), ccurl (CSH-56), cnginx (CSH-57), cgimp (CSH-58), cbash (CSH-59), cemacs (CSH-60), cmc (CSH-61), cssh (CSH-62), cduck (CSH-63), cpg (CSH-64), cdbstudio (CSH-65), ccplus (CSH-66), ctreesitter (CSH-67), clsp (CSH-68), cformat (CSH-69), cwasm (CSH-70), celf (CSH-71), cgdb (CSH-72), chaproxy (CSH-73), cwget (CSH-74), crsync (CSH-75), cprometheus (CSH-76), cmemcached (CSH-77), ckafka (CSH-78), cobs (CSH-79), caudacity (CSH-80), cinkscape (CSH-81), cwriter (CSH-82), cblender (CSH-83), cpostman (CSH-84), cwireshark (CSH-85), cgit (CSH-53) | run in parallel, but cap simultaneous `c+` build+test runs at **6** (each compile is ~3–20 s per file and the MacBook has dropped offline 15× in 24 h) |
| 3 — integration consumers | re-verify/refresh crsync, cpostman, cstudio, cgdb, cdbstudio, cgit against the frozen shared headers after wave 2 owners publish | short follow-up PRs if contracts changed |

Because all 44 issues are already assigned, the practical cap is enforced by the
Captain: at most 6 test/build runs at once, and PRs merge one at a time in
issue order to keep the root README clean.

## 6. Risks and blockers

| # | Risk | Evidence | Mitigation |
| --- | --- | --- | --- |
| 1 | SDK gap: OpenSSL, libsodium and SDL3 are **not** in the C+ SDK | probes needed `-I/opt/homebrew/include -L/opt/homebrew/lib -lcrypto -lsodium -lSDL3` | document `brew install openssl libsodium sdl3`; static `.a` exists for crypto/sodium; SDL3 stays a Homebrew runtime dep like existing GUI apps |
| 2 | Nuklear upstream header not safe-mode clean | probe `p10`: `CPLUS-LIFETIME` errors; only `--legacy-c` works | use `stdlib/gfx_nuklear.hp` (probe `p10b` ✅) or microui; never `--legacy-c` |
| 3 | Safe-mode strictness (borrow/null/FFI) | probes `p01`, `p04`, `p05`, `p15` initially failed on these rules | publish a small "safe-mode C+ idioms" note in each project README; use static/heap thread args, nullable annotations, real objects |
| 4 | No Windows compiler asset for 0.3.3-alpha | SDK release has macOS arm64 + Linux only | `build.ps1` must exit non-zero with an explicit "unsupported" reason (CONVENTIONS contract); Linux tested via CI only |
| 5 | Release binaries rely on UBSan dylib unless disabled | existing repo convention `--release --sanitize=none` | keep that flag in every `build.sh` |
| 6 | WASM has no threads/sockets and needs clang wasm32 | probe `p11`; `web/build-wasm.sh` | WASM is optional per project; only CLI tools that don't need threads |
| 7 | Unprobed OS APIs: `sysctl` (chtop), `ptrace`/Mach exceptions (cgdb), `/dev/bpf` capture (cwireshark), ScreenCaptureKit/VideoToolbox (cobs) | not probed in Phase 0 | first task in each of those projects: compile + run a minimal probe; degrade gracefully (e.g. cgdb drives `lldb` over a pty, cwireshark reads pcap files without privileges) |
| 8 | Protocol-heavy projects (cssh, cgit, cpg, ckafka, cblender) have no third-party C library in the SDK | no package manager | milestone 1 is a documented subset; README compatibility matrix lists honest gaps |
| 9 | Safe mode performance | prior `benchmarks/blood-benchmarks`: 1.1×–23× slower than C; datastack bump ~22 ns vs checked heap ~75 ns | hot paths use arenas/CTL policies; benchmark before optimizing |
| 10 | Device reliability | this audit lost ~15 min when the MacBook went offline (15 drops/24 h) | small PRs per project, resumable work, avoid long foreground builds |
| 11 | Root README row conflicts across 44 PRs | 44 issues all assigned at once | Captain merges sequentially; one row per thread |
| 12 | Duplication with shipped apps | ccoreutils vs cgrep/cfd/cdu; cnginx vs stillroom-backend; cvi/cemacs/cwriter vs cody; cpostman vs mu; ckafka vs rivet-actors | new projects never replace shipped apps; ccoreutils implements the missing utilities and copies patterns |

## 7. Recommended first milestones

Every milestone below must also satisfy the mission Definition of Done: Modern
C+ only, `build.sh` + `build.ps1`, release binary at
`apps/<project>/dist/<project>-macos-arm64`, `--help`/`--version`/`--selftest`,
unit + integration + end-to-end + negative tests in `tests/<project>/`, a
measured benchmark in `benchmarks/<project>/`, a screenshot, a README with
feature + compatibility matrix, and a root README catalogue row.

| Milestone | Project | M1 scope (shippable) | First benchmark | First tests |
| --- | --- | --- | --- | --- |
| HAS-7 | `cvi` | Normal/insert/command modes, motions (hjkl, w/b/e, 0/$/gg/G, f/t, %), d/c/y operators, undo/redo, `/` search, `:w :q :wq :e`, line numbers, status line, syntax highlight | open + edit a 1 MB file, replay 10 000 keystrokes | scripted key-sequence replay, save/reopen assertion, negative: open missing file, bad ex command |
| HAS-8 | `csh` | Lexer/parser/AST, pipelines, redirections, `&&` / `\|\|` / `;`, quoting, builtins (`cd`, `exit`, `export`, `echo`, `pwd`, `test`), script execution, job control | parse + execute 10 000-iteration shell loop | pty-driven interactive session, pipeline output, negative: syntax error exit code |
| HAS-17 | `csqlite` | 4 KB pager, B-tree, `CREATE TABLE`, `INSERT`, `SELECT` (WHERE/ORDER BY/LIMIT), `UPDATE`, `DELETE`, `BEGIN`/`COMMIT`/`ROLLBACK`, CLI + `--selftest` | 10 000 inserts/s and point-lookup latency | SQL round-trip on disk, rollback assertion, negative: malformed SQL, duplicate PK |
| HAS-34 | `cstudio` | Project open + file tree, tabbed editor with save, build runner via `posix_spawn` (`scripts/build-all.sh`), diagnostics panel parsing `c+ --diagnostics-format=json`, integrated pty terminal | time to open repo + run build + surface diagnostics | scripted headless `--selftest` session, build-error fixture, negative: missing project folder |

## Appendix — reproducing the probes

Probe sources and recorded results:
`~/.capy/artifacts/captain-c-plus-apps/handoffs/CSH-42/probes/`

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
cd ~/.capy/artifacts/captain-c-plus-apps/handoffs/CSH-42/probes
c+ build p01_threads.cp --release --sanitize=none -o /tmp/p01 && /tmp/p01
# p08: -- -I/opt/homebrew/include -L/opt/homebrew/lib -lcrypto -lsodium
# p09: -- -I/opt/homebrew/include -L/opt/homebrew/lib -lSDL3  (SDL_VIDEODRIVER=dummy)
# p10b: -- -I$HOME/.capy/work/cplus-sdk/stdlib/nuklear -I$HOME/.capy/work/cplus-sdk/third_party/nuklear
```
