# C+ Apps & Games Showcase

![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)
![C+](https://img.shields.io/badge/C%2B-v0.3.3--alpha-6e40c9.svg)
![Projects: 73](https://img.shields.io/badge/projects-73-brightgreen.svg)

![Release: v1.0.0](https://img.shields.io/badge/release-v1.0.0-blue.svg)
![Platform: macOS | Linux | Windows](https://img.shields.io/badge/platform-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey.svg)

Real-world CLI tools, desktop apps, AI utilities and games built in **C+** —
the memory-safe, C-compatible language from
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus).

Every project here is a real, working implementation with a release build, an
end-to-end test suite, measured benchmarks and screenshots. No stubs.

**⬇️ [Download v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0)**
— prebuilt release binaries for every app and game (18 macOS arm64 binaries,
12 Linux x86_64 binaries, each inside a `.tar.gz` that preserves the executable
bit, plus `SHA256SUMS.txt`).

**Jump to:** [Download](#download--releases) · [Screenshots](#screenshots) ·
[Benchmarks](#benchmarks) · [Projects](#projects) ·
[Build, test, benchmark](#build-test-benchmark)

## Download / Releases

**Prebuilt binaries are attached to [Release v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0)**
— all 18 apps and games, compiled in **release** mode with C+ v0.3.3-alpha for
**macOS arm64** (Apple Silicon). Each binary is standalone and needs no
toolchain.

Every binary ships inside a `.tar.gz` (for example `uq-macos-arm64.tar.gz`).
GitHub release assets are plain downloads that always arrive as mode `0644`,
so a raw binary fails with `permission denied` until it is made executable;
a `.tar.gz` stores the Unix mode, so extracting it gives a ready-to-run file.

| Attached to v1.0.0 | Assets |
| --- | --- |
| macOS arm64 binaries (18) | [cpython](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpython-macos-arm64.tar.gz) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplusdb-macos-arm64.tar.gz) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/rivet-actors-macos-arm64.tar.gz) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/stillroom-backend-macos-arm64.tar.gz) · [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/catatui-macos-arm64.tar.gz) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpip-macos-arm64.tar.gz) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/uq-macos-arm64.tar.gz) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/mu-macos-arm64.tar.gz) · [macos-computer-use](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/macos-computer-use-macos-arm64.tar.gz) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplus-anything-macos-arm64.tar.gz) · [smoo](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/smoo-macos-arm64.tar.gz) · [cbrowser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cbrowser-macos-arm64.tar.gz) · [macos-launcher](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/macos-launcher-macos-arm64.tar.gz) · [theos-reader](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/theos-reader-macos-arm64.tar.gz) · [sewing-pattern](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/sewing-pattern-macos-arm64.tar.gz) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/doom-cplus-macos-arm64.tar.gz) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/last-drop-macos-arm64.tar.gz) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/formula-cplus-macos-arm64.tar.gz) |
| Checksums | [SHA256SUMS.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/SHA256SUMS.txt) — SHA-256 for every asset |
| Linux x86_64 binaries (12) | [cpython](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpython-linux-x86_64.tar.gz) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplusdb-linux-x86_64.tar.gz) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/rivet-actors-linux-x86_64.tar.gz) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/stillroom-backend-linux-x86_64.tar.gz) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cpip-linux-x86_64.tar.gz) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/uq-linux-x86_64.tar.gz) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/mu-linux-x86_64.tar.gz) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/cplus-anything-linux-x86_64.tar.gz) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/formula-cplus-linux-x86_64.tar.gz) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/doom-cplus-linux-x86_64.tar.gz) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/last-drop-linux-x86_64.tar.gz) · [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/catatui-linux-x86_64.tar.gz) (the `catatui` asset is `batatui` renamed; its macOS arm64 binary is still attached as `batatui-macos-arm64`). Not yet on Linux: `macos-computer-use`, `macos-launcher`, `cbrowser`, `sewing-pattern`, `smoo`, `theos-reader` — the macOS-only ones; build their headless cores from source with `scripts/build-all.sh` |

### How to run a release binary

GitHub and browser downloads strip the executable bit, so a raw binary lands as
`-rw-r--r--`. Make it executable and run it in one line:

```sh
chmod +x ./name-macos-arm64 && ./name-macos-arm64
```

```sh
# 1. download the archive (or grab the binary from <group>/<project>/dist/ in a checkout)
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'uq-macos-arm64.tar.gz'

# 2. verify the checksum, then extract (the archive keeps the executable bit)
gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus -p 'SHA256SUMS.txt'
shasum -a 256 -c SHA256SUMS.txt --ignore-missing
tar -xzf uq-macos-arm64.tar.gz

# 3. chmod +x is a safe no-op after tar, and required if you grabbed a raw binary;
#    also clear Gatekeeper's quarantine flag if needed
chmod +x uq-macos-arm64
xattr -d com.apple.quarantine uq-macos-arm64 2>/dev/null || true

# 4. run it
./uq-macos-arm64 --help
```

The CLI tools and demos are self-contained and link only the system library
(`/usr/lib/libSystem.B.dylib`). The windowed desktop apps (`cwriter`, `cedit`, `smoo`, `cbrowser`,
`macos-launcher`, `theos-reader`, `sewing-pattern`, `tic-tac-toe`, `caudacity`, `cblender`) and games
(`last-drop`, `formula-cplus`, `snake`, `maze-3d`, `retro-maze-3d`, `pacman`,
`doom-cplus`) use the system SDL3 shared library, so install it once with
Homebrew before running them:

```sh
brew install sdl3
```

Release binaries are built with `--release --sanitize=none`: the C+ compiler's
own runtime safety checks stay enabled, while the dynamic UBSan dylib
(`libclang_rt.ubsan_osx_dynamic.dylib`) is dropped so they run on machines
without Homebrew LLVM. `macos-computer-use` links only macOS system frameworks.
Every binary in `<group>/<project>/dist/` is the same build that ships in the
release. The GUI apps and games open a native macOS window; the other projects
are CLI tools — `--help` lists their commands, and the windowed binaries also
accept `--selftest` to run headless.

## Why C+

- **C compatibility, zero friction.** `.cp` sources include standard C headers
  unmodified; `sizeof`, struct layouts, unions, raw pointers and the C ABI are
  strictly preserved, so any C library (raylib, libc, OS frameworks) is a direct
  call away.
- **Memory safety without a rewrite.** C+ adds deterministic RAII/`drop()`
  cleanup, nullability annotations and a static safety analyser on top of C, and
  still compiles through the host Clang/LLVM backend to native binaries.
- **Built for real apps, not just demos.** These 73 projects exercise the
  language across parsers, databases, servers, TUIs, native macOS apps, games
  and WebAssembly — with numbers to prove they hold up.
- **Optional zero-heap stdlib.** When you want C++-style containers
  (`std::vector`, `std::map`, `std::string`, spans) or arena/datastack memory
  policies, the C+ SDK ships them without requiring the C++ ABI.

## Projects

74 projects — 67 under `apps/` and 7 under `games/` — all ✅ shipped, each with a
release build, tests and screenshots (the four newest games ship tests through the
WASM smoke suite in `tests/wasm/`).

| Group | Project | What it is | Benchmark goal | Status |
| --- | --- | --- | --- | --- |
| apps | **[cpython](apps/cpython/README.md)** | Zero-copy C+ Python parser and AST | Parse throughput vs CPython `ast` | ✅ shipped |
| apps | **[ccplus](apps/ccplus/README.md)** | C11/C17 compiler frontend in Modern C+: preprocessor, lexer, parser, type checker, diagnostics, JSON/IR/C emitters | Frontend throughput vs `clang -fsyntax-only` | ✅ shipped |
| apps | **[cflex](apps/cflex/README.md)** | Lex/flex-style lexer generator: regex → NFA → DFA → minimized DFA → C+ lexer | DFA generation time and generated lexer throughput vs flex 2.6.4 | ✅ shipped |
| apps | **[cbison](apps/cbison/README.md)** | Yacc/bison-style LALR(1) parser generator: grammar → LALR tables → C+ parser | Table generation vs GNU Bison 2.3; JSON parse throughput vs CPython | ✅ shipped |
| apps | **[cshell-parser](apps/cshell-parser/README.md)** | POSIX shell lexer, parser, AST and pretty-printer | Parse throughput vs `dash -n` / `bash -n` | ✅ shipped |
| apps | **[csql-parser](apps/csql-parser/README.md)** | SQL lexer, parser, AST and pretty-printer (SQLite / DuckDB / PostgreSQL core) | Parse throughput vs SQLite prepare | ✅ shipped |
| apps | **[cplusdb](apps/cplusdb/README.md)** | Single-file Git-style branching database with branch / diff / merge / restore | Branch, diff, merge and restore latency (vs `git` CLI) | ✅ shipped |
| apps | **[csqlite](apps/csqlite/README.md)** | Embedded single-file relational SQL database: pager + rollback journal, B+tree, SQL DDL/DML, transactions, prepared-statement C API, CLI & REPL | Bulk insert, indexed lookup and update throughput vs Python `sqlite3` in-process | ✅ shipped |
| apps | **[cleveldb](apps/cleveldb/README.md)** | Embedded LSM-tree ordered key-value database (WAL, skip-list memtable, Bloom-filtered SSTables, leveled compaction, snapshots, iterators) | Read/write throughput and disk footprint vs SQLite 3 | ✅ shipped |
| apps | **[cduck](apps/cduck/README.md)** | Columnar analytical SQL engine over CSV and Parquet (subset): vectorized execution, joins, GROUP BY/HAVING, window functions, EXPLAIN, CLI + embeddable C library | Query time vs SQLite/DuckDB on the same CSV | ✅ shipped |
| apps | **[cpg](apps/cpg/README.md)** | PostgreSQL-inspired client-server database: v3 wire protocol, MVCC snapshot isolation, B-tree indexes, WAL, md5/SCRAM auth, psql-like CLI | Insert throughput and query latency vs SQLite 3 | ✅ shipped |
| apps | **[credis](apps/credis/README.md)** | Redis-compatible in-memory data server (RESP2/RESP3, strings, lists, hashes, sets, zsets, expiry, pub/sub, MULTI/EXEC, snapshot + AOF) | `redis-benchmark` throughput vs `redis-server` 8.12.2; differential conformance against real Redis | ✅ shipped |
| apps | **[cdbstudio](apps/cdbstudio/README.md)** | Desktop database studio for SQLite and CSV files: browse tables, run SQL, edit rows, schema/DDL, export CSV/JSON, query history (SDL3 GUI + CLI) | Query/export latency and CSV import vs `sqlite3` CLI and Python | ✅ shipped |
| apps | **[rivet-actors](apps/rivet-actors/README.md)** | Durable realtime actor runtime | Messages/sec and recovery time with durable actors | ✅ shipped |
| apps | **[stillroom-backend](apps/stillroom-backend/README.md)** | Minimal HTTP server | Tiny binary size and flat RSS after a post-benchmark load | ✅ shipped |
| apps | **[cprometheus](apps/cprometheus/README.md)** | Prometheus-compatible collector: scrapes endpoints, in-memory TSDB, PromQL subset, HTTP API, web UI | Exposition parse throughput and query latency vs a Python reference parser | ✅ shipped |
| apps | **[cformat](apps/cformat/README.md)** | Token-based C+ source formatter: K&R/Allman braces, spacing, width wrapping, alignment, `--check`/`--diff`/in-place, `// fmt off` | Format throughput vs clang-format 17 | ✅ shipped |
| apps | **[ccurl](apps/ccurl/README.md)** | HTTP/1.1 client library and curl-like CLI (TLS via OpenSSL, gzip/deflate, cookies, chunked, multipart, keep-alive) | Request latency and keep-alive throughput, 16 MiB download, gzip decode and HTTPS vs system curl | ✅ shipped |
| apps | **[cmemcached](apps/cmemcached/README.md)** | memcached-compatible in-memory cache server (text protocol, expiry, slab-class LRU eviction) | Pipelined SET/GET throughput and latency vs a Python socket baseline | ✅ shipped |
| apps | **[chaproxy](apps/chaproxy/README.md)** | HTTP + TCP load balancer: weighted round-robin / least-connections, active health checks, retries, timeouts, path routing, stats endpoint | Reverse-proxy throughput vs direct upstream, failover cost, TCP relay throughput | ✅ shipped |
| apps | **[cvi](apps/cvi/README.md)** | Vim-inspired modal terminal editor (modes, motions, operators, text objects, registers, marks, undo, search/substitute, ex commands, buffers, splits, syntax highlighting) | Frame render rate and open/edit latency vs Vim | ✅ shipped |
| apps | **[ctmux](apps/ctmux/README.md)** | Terminal multiplexer in Modern C+: sessions, windows, split panes, PTY per pane, scrollback + copy mode, detach/attach | VT emulator throughput, frame render rate, CLI round trip vs tmux | ✅ shipped |
| apps | **[chtop](apps/chtop/README.md)** | Interactive process monitor in Modern C+: live table, sort, tree, filter, threads, signal menu; libproc + /proc backends | Process scan latency and snapshot latency vs `ps`/`top` | ✅ shipped |
| apps | **[cnginx](apps/cnginx/README.md)** | HTTP/1.1 server and reverse proxy (static, gzip, ranges, TLS, upstream pools) | Requests/sec vs Python `http.server` (nginx not installed on the bench host) | ✅ shipped |
| apps | **[ckafka](apps/ckafka/README.md)** | Single-binary event-streaming system (Kafka subset): partitioned topics, append-only log segments with offset indexes, consumer groups with offset commits, retention, framed binary TCP protocol, CLI producer/consumer/admin | Produce and consume throughput, single-record latency | ✅ shipped |
| apps | **[catatui](apps/catatui/README.md)** | Terminal UI toolkit with a double-buffered cell grid | Full-screen frame render rate (200×60 cell grid) | ✅ shipped |
| apps | **[cgdb](apps/cgdb/README.md)** | Terminal debugger frontend for LLDB: source view, breakpoints, stepping, locals/stack/registers/memory panes | Per-command round-trip and stepping rate vs LLDB batch | ✅ shipped |
| apps | **[cpip](apps/cpip/README.md)** | Fast pip-like installer using a local wheel cache | Cached-package install time vs `pip` | ✅ shipped |
| apps | **[uq](apps/uq/README.md)** | Zero-dependency YAML / JSON / XML / TOML converter | Conversion throughput and startup time | ✅ shipped |
| apps | **[cgrep](apps/cgrep/README.md)** | rg-compatible recursive search in Modern C+ (port of Blood bgrep) | Digest-checked throughput vs Blood bgrep 0.1.9 | ✅ shipped |
| apps | **[cfd](apps/cfd/README.md)** | fd-compatible file finder in Modern C+ (port of Blood bfd) | Digest-checked throughput vs Blood bfd 0.1.5 | ✅ shipped |
| apps | **[cdu](apps/cdu/README.md)** | Disk-usage analyzer in Modern C+ (port of Blood bdu) | Digest-checked throughput vs Blood bdu 0.1.3 | ✅ shipped |
| apps | **[cjq](apps/cjq/README.md)** | JSON query/filter engine in Modern C+ (port of Blood bjq) | Digest-checked throughput vs Blood bjq 0.1.2 | ✅ shipped |
| apps | **[clsp](apps/clsp/README.md)** | Language Server Protocol framework in Modern C+: JSON-RPC 2.0 stdio transport, dispatcher, LSP server with JSON and C+ sample analyzers | LSP request round-trip throughput; JSON and C+ diagnostics throughput | ✅ shipped |
| apps | **[cmc](apps/cmc/README.md)** | Midnight Commander-style dual-pane terminal file manager: viewer, editor, archive browsing, copy / move / mkdir / delete | Full-screen diff render rate; listing, copy and startup vs `ls`/`cp` | ✅ shipped |
| apps | **[cawk](apps/cawk/README.md)** | AWK interpreter in Modern C+ (port of Blood bawk) | Digest-checked throughput vs Blood bawk 0.1.3 | ✅ shipped |
| apps | **[csh](apps/csh/README.md)** | POSIX-compatible shell in Modern C+ — lexer/parser/AST, word expansion, globbing, pipelines, redirections and heredocs, functions, job control, interactive line editing | Shell-language throughput + startup vs `/bin/sh` (bash) | ✅ shipped |
| apps | **[ctools](apps/ctools/README.md)** | PATH shim/alias switcher for the Blood CLI suite in Modern C+ (port of blood-tools) | Digest-checked shim install vs Blood blood-tools 0.2.1 | ✅ shipped |
| apps | **[cbash](apps/cbash/README.md)** | Bash-inspired shell in Modern C+ (parser, expansion, pipelines, traps, interactive line editor) | Output-checked script throughput vs `/bin/bash` | ✅ shipped |
| apps | **[ctreesitter](apps/ctreesitter/README.md)** | Incremental syntax parsing framework: grammar DSL → parser, CST with byte ranges, query API for highlights/symbols; JSON and C subset grammars | Parse throughput, incremental edit latency vs full reparse and CPython `json` | ✅ shipped |
| apps | **[crsync](apps/crsync/README.md)** | rsync-style incremental file synchronizer: rolling weak checksum + SHA-256 block signatures, sender/receiver protocol over local or ssh (push + pull), perms/times, `--dry-run`, `--delete`, excludes | Delta bytes vs openrsync on a 64 MiB file | ✅ shipped |
| apps | **[ccoreutils](apps/ccoreutils/README.md)** | 30 core Unix file, text and process utilities in one Modern C+ multicall binary | Digest-checked median throughput vs macOS system utilities | ✅ shipped |
| apps | **[mu](apps/mu/README.md)** | Thin LLM HTTP/SSE streaming CLI chat client | Time-to-first-token and RSS while streaming | ✅ shipped |
| apps | **[macos-computer-use](apps/macos-computer-use/README.md)** | macOS Accessibility / CoreGraphics automation CLI | Per-action latency for AX queries, clicks and screenshots | ✅ shipped |
| apps | **[cplus-anything](apps/cplus-anything/README.md)** | LLM porting skill: scripts + `SKILL.md` for translating code to idiomatic C+ | Port time and validation pass-rate on sample programs | ✅ shipped |
| apps | **[smoo](apps/smoo/README.md)** | Native text editor: tabs, workspace tree, find/replace, syntax highlighting, command palette, piece-table buffer | Keystroke latency and find time on a 5 MB file | ✅ shipped |
| apps | **[fleam-ide](apps/fleam-ide/README.md)** | Full SDL3 desktop IDE for C+ / Blood in Modern C+ (port of anartz/Blood-Ide): tabs, explorer, find/replace, completion, hover, go-to-definition, LSP, diagnostics, lldb-dap debugger, run/test, themes, i18n | Cold start, edit/find/index latency, GUI RSS | ✅ shipped |
| apps | **[cemacs](apps/cemacs/README.md)** | Emacs-style extensible terminal editor: buffers, windows, keymaps, major/minor modes, incremental search, dired, C+ mini-language init scripting | Startup, open + edit + save, search and render (vs a Python reference) | ✅ shipped |
| apps | **[cbrowser](apps/cbrowser/README.md)** | Native AppKit + WebKit browser (CBrowser): tabs, bookmarks bar, find-in-page, per-site zoom | Tiny idle RAM and CPU footprint | ✅ shipped |
| apps | **[cinkscape](apps/cinkscape/README.md)** | Vector editor and SVG rasteriser: SVG parse/render (paths, fills, strokes, transforms, text), node editing, Bezier pen, shapes, selection/move/scale, snapping, layers, undo/redo, SVG + PNG export, SDL3 GUI + CLI | Rasterise + PNG encode time vs librsvg `rsvg-convert` | ✅ shipped |
| apps | **[macos-launcher](apps/macos-launcher/README.md)** | Fuzzy hotkey app launcher | Fuzzy match latency and time-to-launch | ✅ shipped |
| apps | **[theos-reader](apps/theos-reader/README.md)** | Fast memory-mapped reading app for Theos Study Bible | Sustained 120 fps scroll, mmap startup time | ✅ shipped |
| apps | **[sewing-pattern](apps/sewing-pattern/README.md)** | Cloth simulation and pattern layout tool | Simulation step rate and frame time | ✅ shipped |
| apps | **[cobs](apps/cobs/README.md)** | Screen recorder and RTMP broadcaster (ScreenCaptureKit capture, VideoToolbox H.264, own MP4 muxer + inspector, SDL3 GUI) | 4 s capture rate and dropped frames vs ffmpeg avfoundation | ✅ shipped |
| apps | **[cwriter](apps/cwriter/README.md)** | Rich-text document editor: headings, bold/italic/underline, lists, tables, images, find/replace, undo/redo, pagination, print preview, Markdown/HTML/RTF/`.cwd` import-export (SDL3) | Import/export, pagination and page-render timings | ✅ shipped |
| apps | **[cedit](apps/cedit/README.md)** | FullBleed-style Markdown editor (SDL3): source/split/preview modes, live Markdown highlighting, find & replace with match case, heading outline, themes, slash commands, HTML export | Headless proof run: edit, find/replace, export and screenshot checks (83 core + 38 suite checks) | ✅ shipped |
| apps | **[celf](apps/celf/README.md)** | ELF64 reader, writer and inspection utilities: header / sections / segments / symbols / relocations / dynamic / notes / strings / hex dump / check, minimal Linux executable and relocatable-object writer, byte and entry-point patching | Inspection latency and RSS vs system `objdump -h` | ✅ shipped |
| apps | **[cssh](apps/cssh/README.md)** | SSH-2 client and transport in Modern C+ (curve25519, ed25519, AES-GCM, SFTP lite, ProxyJump) | Session setup + encrypted transfer vs OpenSSH `ssh`/`scp` | ✅ shipped |
| apps | **[cgit](apps/cgit/README.md)** | Git-compatible version control in Modern C+: SHA-1 objects, packfiles, v2 index, diff, 3-way merge, clone/push/pull | Repo operations vs the real `git` CLI | ✅ shipped |
| apps | **[cstudio](apps/cstudio/README.md)** | Native SDL3 development studio (IDE): explorer, tabbed highlighted editor, outline, find/replace, pty terminal, build/test runner, compiler diagnostics, LLDB debugger, LSP client/server, themes | Startup, outline, highlight and LSP round-trip latency; search vs ripgrep | ✅ shipped |
| apps | **[caudacity](apps/caudacity/README.md)** | Waveform audio editor + CLI converter (WAV/AIFF/MP3, DSP effects, SDL3 UI) | DSP throughput and codec speed vs Python/ffmpeg | ✅ shipped |
| apps | **[cgimp](apps/cgimp/README.md)** | Layered raster image editor: selection, brushes, transforms, filters, undo/redo, PNG/JPEG/BMP IO — SDL3 GUI + headless CLI | Filter/transform latency vs ImageMagick on 960×600 and 1920×1080 | ✅ shipped |
| apps | **[cblender](apps/cblender/README.md)** | 3D modelling and rendering studio: mesh primitives, extrude / bevel / chamfer editing, transforms, materials, lights, camera, OBJ import/export, undo/redo, software viewport (shaded / wireframe) and BVH ray tracer to PNG | Raster viewport frame rate, ray-trace time, mesh edit latency | ✅ shipped |
| apps | **[cpostman](apps/cpostman/README.md)** | API development studio: SDL3 HTTP client with collections, environments, auth helpers, history and curl export | End-to-end request latency vs `curl`; request-layer throughput | ✅ shipped |
| apps | **[cwireshark](apps/cwireshark/README.md)** | Network packet analyzer: pcap/pcapng, live BPF/AF_PACKET capture, Ethernet/IP/TCP/UDP/ICMP/ARP/DNS/HTTP/TLS dissection, Wireshark-style display filters, three-pane TUI, TCP stream follow, statistics | Dissection + filter throughput (vs tcpdump raw read) | ✅ shipped |
| games | **[doom-cplus](games/doom-cplus/README.md)** | Real DOOM Episode 1 shareware in Modern C+ (ported from R44VC0RP/bloom), SDL3 desktop + browser WASM (Play at `web/index.html?app=doom`) | Engine tics per second, binary size, RSS | ✅ shipped |
| games | **[last-drop](games/last-drop/README.md)** | Port of rohit's Last Drop: slingshot, heartbeat ring, blood flood, 3 bosses | Frame rate / frame time at target resolution | ✅ shipped |
| apps | **[tic-tac-toe](apps/tic-tac-toe/README.md)** | SDL3 + WASM tic-tac-toe: drawn board, animated X/O strokes, mouse + keyboard, Easy / Medium / Impossible (perfect minimax) AI and scoreboard | Render frame rate and perfect-play AI correctness | ✅ shipped |
| games | **[formula-cplus](games/formula-cplus/README.md)** | 3D Formula Blood in Modern C+ (port of robzilla1738/Formula-Blood): 5 B-L-O-O-D circuits, 20 cars, 10 teams, pit stops, championship | Frame rate on all 5 circuits, software 3D renderer | ✅ shipped |
| games | **[snake](games/snake/README.md)** | Classic grid snake (native SDL3 + WASM canvas) | 60 fps grid render | ✅ shipped |
| games | **[maze-3d](games/maze-3d/README.md)** | First-person 16×16 raycast maze (native SDL3 + WASM canvas) | 60 fps raycast render | ✅ shipped |
| games | **[retro-maze-3d](games/retro-maze-3d/README.md)** | GameBoy-green first-person maze with title, stamina and timer | 60 fps raycast render | ✅ shipped |
| games | **[pacman](games/pacman/README.md)** | Faithful port of floooh/pacman.c: 28×31 maze with wall collisions, ghost house, tunnel, Blinky/Pinky/Inky/Clyde AI, frightened mode, fruit, lives and levels (native SDL3 + WASM) | Frame time / frame rate at 672×864 | ✅ shipped |
| apps | **[cwget](apps/cwget/README.md)** | Download manager in Modern C+: segmented parallel downloads, Range resume, retries, mirrors, progress bar, queue files, SHA-256 check | Segmented scaling under a per-connection cap vs curl; queue throughput | ✅ shipped |

## Run in the browser (WASM)

`web/index.html` is a self-contained showcase page: **8 games** render to a
canvas (last-drop, formula-cplus, snake, maze-3d, retro-maze-3d, pacman,
**tic-tac-toe** — mouse hover/click plus keyboard and minimax AI — and
**doom-cplus**, the real DOOM Episode 1 with FM-synth audio) with keyboard,
swipe, on-screen D-pad and pointer input, and **5 CLI tools** run behind a
small terminal (uq, cpython, cplusdb, mu --mock, cpip). Every
`.wasm` under `web/wasm/` is compiled from the same Modern C+ sources as the
native binaries — `c+ --emit-c`, then `clang --target=wasm32 -nostdlib` with
the freestanding mini-libc in `web/wasm_shim/` (no emscripten, no wasi-sdk).
The gallery at `web/showcase/index.html` deep-links every browser build with
`web/index.html?app=<id>`; DOOM is at `web/index.html?app=doom`.

The formula-cplus canvas entry is the full **3D Formula Blood** port
(`games/formula-cplus`): the same `game.hp` / `ui.hp` / `render.hp` /
`physics.hp` sources as the SDL3 desktop binary, lowered without the SDL3
window/audio layer and driven by keyboard input in the browser (W/S
throttle/brake, A/D steer, Shift boost, C camera, P pit, R reset, Esc pause).

▶ **[Play doom-cplus in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=doom)** — or open the [showcase gallery](https://haseeb-heaven.github.io/awesome-c-plus/showcase/) and click **Run in browser**. DOOM's shareware `doom1.wad` is shipped as a static asset at
`web/wasm/doom1.wad` and fetched by the page (so the wasm stays 66 KB); the
player therefore needs an HTTP server rather than `file://` for DOOM.
Controls: `WASD` / arrows to move and turn, `Ctrl` / `Enter` to fire and
confirm, `Space` to use, `Tab` for the automap — press `Enter` on the title
screen, pick a skill and `Enter` again to start E1M1.

```sh
open web/index.html                    # other targets work from disk (file://)
python3 -m http.server 8000 -d web     # serve over http (required for DOOM's WAD fetch)
web/build-wasm.sh                      # rebuild web/wasm/*.wasm + bundle.js
web/build-wasm.sh snake pacman doom    # rebuild selected targets only
python3 -m unittest tests/wasm/test_wasm.py -v
node tests/wasm/smoke.mjs              # instantiate every module, render frames
node tests/showcase/test_showcase.mjs  # gallery manifest + links
```


## Screenshots

Every app and game was launched on macOS and captured while running. Each horizontal film strip below holds one category — every cell links to the project README, and projects with a second capture get a second cell for it.

### Film strip

One horizontal reel per group — each cell links to the project README. The row scrolls sideways when it is wider than the page, like a film strip.

**apps**

<table>
<tr>
<td align="center" valign="top"><a href="apps/cpython/README.md"><img src="docs/screenshots/cpython/ast-output.png" width="420" alt="cpython printing a JSON AST and a line:col error for a Python sample"></a><br><b>cpython</b><br><sub>zero-copy Python 3 parser and AST</sub></td>
<td align="center" valign="top"><a href="apps/cpython/README.md"><img src="docs/screenshots/cpython/tokens-and-bench.png" width="420" alt="token stream, --bench timings and the CPython ast comparison"></a><br><b>cpython</b><br><sub>token stream, --bench timings and the CPython ast comparison</sub></td>
<td align="center" valign="top"><a href="apps/cgdb/README.md"><img src="docs/screenshots/cgdb/tui-local.png" width="420" alt="cgdb debugging a C fixture: source window with breakpoint marker, locals pane and prompt"></a><br><b>cgdb</b><br><sub>terminal debugger frontend for LLDB</sub></td>
<td align="center" valign="top"><a href="apps/cplusdb/README.md"><img src="docs/screenshots/cplusdb/session.png" width="420" alt="cplusdb terminal session: init, commit, branch and a three-way merge conflict"></a><br><b>cplusdb</b><br><sub>single-file Git-style database</sub></td>
<td align="center" valign="top"><a href="apps/cplusdb/README.md"><img src="docs/screenshots/cplusdb/log-diff-bench.png" width="420" alt="log, diff, verify, compact and benchmark"></a><br><b>cplusdb</b><br><sub>log, diff, verify, compact and benchmark</sub></td>
<td align="center" valign="top"><a href="apps/csqlite/README.md"><img src="docs/screenshots/csqlite/session.png" width="420" alt="csqlite terminal session: fixture load, indexed join query, EXPLAIN QUERY PLAN, rollback and schema"></a><br><b>csqlite</b><br><sub>single-file relational SQL database</sub></td>
<td align="center" valign="top"><a href="apps/csqlite/README.md"><img src="docs/screenshots/csqlite/benchmark.png" width="420" alt="csqlite benchmark against Python sqlite3"></a><br><b>csqlite</b><br><sub>benchmark vs Python sqlite3</sub></td>
<td align="center" valign="top"><a href="apps/cleveldb/README.md"><img src="docs/screenshots/cleveldb/session.png" width="420" alt="cleveldb terminal session: put, batch, scan, compact and verify"></a><br><b>cleveldb</b><br><sub>LSM-tree key-value database</sub></td>
<td align="center" valign="top"><a href="apps/cleveldb/README.md"><img src="docs/screenshots/cleveldb/bench.png" width="420" alt="cleveldb in-process benchmark and snapshot isolation session"></a><br><b>cleveldb</b><br><sub>in-process bench and snapshot isolation</sub></td>
<td align="center" valign="top"><a href="apps/cduck/README.md"><img src="docs/screenshots/cduck/session.png" width="420" alt="cduck terminal session: self-test, join with GROUP BY/HAVING, window function over Parquet, EXPLAIN ANALYZE and JSON output"></a><br><b>cduck</b><br><sub>columnar analytical SQL engine</sub></td>
<td align="center" valign="top"><a href="apps/rivet-actors/README.md"><img src="docs/screenshots/rivet-actors/session.png" width="420" alt="rivet-actors script check, RPC session and data directory listing"></a><br><b>rivet-actors</b><br><sub>durable realtime actor runtime</sub></td>
<td align="center" valign="top"><a href="apps/rivet-actors/README.md"><img src="docs/screenshots/rivet-actors/restart-and-bench.png" width="420" alt="state replayed after a restart, plus the benchmark"></a><br><b>rivet-actors</b><br><sub>state replayed after a restart, plus the benchmark</sub></td>
<td align="center" valign="top"><a href="apps/stillroom-backend/README.md"><img src="docs/screenshots/stillroom-backend/routes.png" width="420" alt="stillroom-backend answering every HTTP route via curl, including arena stats"></a><br><b>stillroom-backend</b><br><sub>minimal HTTP/1.1 JSON server</sub></td>
<td align="center" valign="top"><a href="apps/stillroom-backend/README.md"><img src="docs/screenshots/stillroom-backend/benchmark.png" width="420" alt="startup, RSS and throughput vs the Python baseline"></a><br><b>stillroom-backend</b><br><sub>startup, RSS and throughput vs the Python baseline</sub></td>
<td align="center" valign="top"><a href="apps/cprometheus/README.md"><img src="docs/screenshots/cprometheus/webui.png" width="420" alt="cprometheus web UI running a PromQL aggregation query with the target table"></a><br><b>cprometheus</b><br><sub>Prometheus-compatible collector: web UI and query</sub></td>
<td align="center" valign="top"><a href="apps/cprometheus/README.md"><img src="docs/screenshots/cprometheus/terminal.png" width="420" alt="cprometheus CLI session: parse, scrape, query and targets"></a><br><b>cprometheus</b><br><sub>CLI: scrape, parse, PromQL query</sub></td>
<td align="center" valign="top"><a href="apps/cformat/README.md"><img src="docs/screenshots/cformat/session.png" width="420" alt="cformat terminal session: version, unified diff, in-place format, --check, selftest and benchmark"></a><br><b>cformat</b><br><sub>token-based C+ source formatter</sub></td>
<td align="center" valign="top"><a href="apps/cmemcached/README.md"><img src="docs/screenshots/cmemcached/cmemcached-session.png" width="420" alt="cmemcached answering a memcached text protocol session: set, add, append, incr, gets cas, TTL expiry and stats"></a><br><b>cmemcached</b><br><sub>memcached text protocol session</sub></td>
<td align="center" valign="top"><a href="apps/cmemcached/README.md"><img src="docs/screenshots/cmemcached/cmemcached-benchmark.png" width="420" alt="cmemcached pipelined throughput, latency and memory vs a Python socket baseline"></a><br><b>cmemcached</b><br><sub>throughput, latency and memory vs a Python baseline</sub></td>
<td align="center" valign="top"><a href="apps/cnginx/README.md"><img src="docs/screenshots/cnginx/terminal.png" width="420" alt="cnginx terminal session: static file, gzip, range, stub status and access log"></a><br><b>cnginx</b><br><sub>HTTP/1.1 server: static, gzip, ranges, status, logs</sub></td>
<td align="center" valign="top"><a href="apps/cnginx/README.md"><img src="docs/screenshots/cnginx/proxy-tls.png" width="420" alt="cnginx reverse proxy, autoindex and TLS 1.3 handshake"></a><br><b>cnginx</b><br><sub>reverse proxy, autoindex, TLS 1.3</sub></td>
<td align="center" valign="top"><a href="apps/ckafka/README.md"><img src="docs/screenshots/ckafka/session.png" width="420" alt="ckafka terminal session: broker, topics, produce, consumer group, offsets and selftest"></a><br><b>ckafka</b><br><sub>event-streaming broker, producer and consumer CLI</sub></td>
</tr>
<td align="center" valign="top"><a href="apps/cflex/README.md"><img src="docs/screenshots/cflex/session.png" width="420" alt="cflex selftest, stats and the minimized DFA for the tokens.l example"></a><br><b>cflex</b><br><sub>lex/flex-style lexer generator</sub></td>
<td align="center" valign="top"><a href="apps/cflex/README.md"><img src="docs/screenshots/cflex/generated-lexer.png" width="420" alt="a generated C+ lexer tokenizing input, plus the 160-rule benchmark spec stats"></a><br><b>cflex</b><br><sub>generated lexer and benchmark spec stats</sub></td>
<td align="center" valign="top"><a href="apps/cbison/README.md"><img src="docs/screenshots/cbison/session.png" width="420" alt="cbison selftest and the generated calculator parser evaluating expressions"></a><br><b>cbison</b><br><sub>yacc/bison-style LALR(1) parser generator</sub></td>
<td align="center" valign="top"><a href="apps/cbison/README.md"><img src="docs/screenshots/cbison/states-and-json.png" width="420" alt="cbison grammar stats, LALR(1) states with lookaheads and the JSON validator output"></a><br><b>cbison</b><br><sub>LALR(1) states and the cbison + cflex JSON validator</sub></td>
</table>

**apps (CLI & devtools)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/catatui/README.md"><img src="docs/screenshots/catatui/dashboard.png" width="420" alt="catatui live dashboard demo rendered as a 100x30 terminal frame"></a><br><b>catatui</b><br><sub>Ratatui-equivalent terminal UI toolkit in Modern C+</sub></td>
<td align="center" valign="top"><a href="apps/catatui/README.md"><img src="docs/screenshots/catatui/gallery.png" width="420" alt="the widget gallery screen"></a><br><b>catatui</b><br><sub>the widget gallery screen</sub></td>
<td align="center" valign="top"><a href="apps/cvi/README.md"><img src="docs/screenshots/cvi/main.png" width="420" alt="cvi modal editor editing a C+ source file with relative line numbers and syntax highlighting"></a><br><b>cvi</b><br><sub>Vim-inspired modal editor</sub></td>
<td align="center" valign="top"><a href="apps/cvi/README.md"><img src="docs/screenshots/cvi/split.png" width="420" alt="cvi vertical split: C+ source on the left, Markdown notes on the right"></a><br><b>cvi</b><br><sub>vertical split with two buffers</sub></td>
<td align="center" valign="top"><a href="apps/cpip/README.md"><img src="docs/screenshots/cpip/session.png" width="420" alt="cpip terminal session: install from a local wheelhouse, list, verify and uninstall"></a><br><b>cpip</b><br><sub>offline pip-like wheel installer</sub></td>
<td align="center" valign="top"><a href="apps/uq/README.md"><img src="docs/screenshots/uq/session.png" width="420" alt="uq terminal session converting JSON to YAML and TOML, running two get queries, TOML and XML to JSON, and showing a parse error"></a><br><b>uq</b><br><sub>zero-dependency multi-format converter and query tool</sub></td>
<td align="center" valign="top"><a href="apps/celf/README.md"><img src="docs/screenshots/celf/session.png" width="420" alt="celf inspecting a real Linux CI-built ELF64 binary: info, header, sections, symbols, notes, lookup and check"></a><br><b>celf</b><br><sub>ELF64 reader, writer and inspection utilities</sub></td>
<td align="center" valign="top"><a href="apps/chaproxy/README.md"><img src="docs/screenshots/chaproxy/session.png" width="420" alt="chaproxy terminal session: round-robin requests across two backends, stats output and health-check ejection of a failing backend"></a><br><b>chaproxy</b><br><sub>HTTP + TCP load balancer</sub></td>
<td align="center" valign="top"><a href="apps/cbash/README.md"><img src="docs/screenshots/cbash/session.png" width="420" alt="cbash running brace expansion, associative arrays, recursion, parameter expansion and process substitution"></a><br><b>cbash</b><br><sub>Bash-inspired shell written in C+</sub></td>
<td align="center" valign="top"><a href="apps/cmc/README.md"><img src="docs/screenshots/cmc/panels.png" width="420" alt="cmc dual-pane file manager: two directory panels, menu bar, command line and F-key bar"></a><br><b>cmc</b><br><sub>Midnight Commander-style dual-pane file manager</sub></td>
<td align="center" valign="top"><a href="apps/cmc/README.md"><img src="docs/screenshots/cmc/archive.png" width="420" alt="cmc browsing the contents of a zip archive inside the left panel"></a><br><b>cmc</b><br><sub>a zip archive opened inside a panel</sub></td>
</tr>
<tr>
<td align="center" valign="top"><a href="apps/crsync/README.md"><img src="docs/screenshots/crsync/session.png" width="420" alt="crsync session: first sync, delta after a 64-byte edit reusing 99.6% of blocks, dry-run deletion and selftest"></a><br><b>crsync</b><br><sub>incremental file synchronizer</sub></td>
</tr>
<tr>
<td align="center" valign="top"><a href="apps/catatui/README.md"><img src="docs/screenshots/catatui/colours.png" width="420" alt="catatui colours & styles: ANSI 16, 256-colour cube, 24-bit RGB, modifiers"></a><br><b>catatui</b><br><sub>colours & styles: ANSI 16, 256-colour cube, 24-bit RGB, modifiers</sub></td>
<td align="center" valign="top"><a href="apps/catatui/README.md"><img src="docs/screenshots/catatui/chart.png" width="420" alt="catatui braille chart: line + scatter with axes and legend"></a><br><b>catatui</b><br><sub>braille chart: line + scatter with axes and legend</sub></td>
<td align="center" valign="top"><a href="apps/catatui/README.md"><img src="docs/screenshots/catatui/calendar.png" width="420" alt="catatui calendar widget with selected day and events"></a><br><b>catatui</b><br><sub>calendar widget with selected day and events</sub></td>
<td align="center" valign="top"><a href="apps/catatui/README.md"><img src="docs/screenshots/catatui/layout.png" width="420" alt="catatui layout constraint solver: Length / Min / Max / Ratio / Fill and flex modes"></a><br><b>catatui</b><br><sub>layout constraint solver: Length / Min / Max / Ratio / Fill and flex modes</sub></td>
</tr>
</table>

**apps (shell and SQL parsers, terminal tools)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/cshell-parser/README.md"><img src="docs/screenshots/cshell-parser/session.png" width="420" alt="cshell-parser pretty-printing a loop, printing tokens, stats and a line:col syntax error"></a><br><b>cshell-parser</b><br><sub>POSIX shell lexer, parser, AST and pretty-printer</sub></td>
<td align="center" valign="top"><a href="apps/csql-parser/README.md"><img src="docs/screenshots/csql-parser/session.png" width="420" alt="csql-parser pretty-printing a joined grouped query, tokenizing SQL, printing stats and a syntax error"></a><br><b>csql-parser</b><br><sub>SQL lexer, parser, AST and pretty-printer</sub></td>
</tr>
<tr>
<td align="center" valign="top"><a href="apps/ctmux/README.md"><img src="docs/screenshots/ctmux/two-panes.png" width="420" alt="ctmux session with two panes split vertically, shell output in each pane and the status bar"></a><br><b>ctmux</b><br><sub>terminal multiplexer — two panes and the status bar</sub></td>
<td align="center" valign="top"><a href="apps/ctmux/README.md"><img src="docs/screenshots/ctmux/copy-mode.png" width="420" alt="ctmux copy mode searching the scrollback for a line"></a><br><b>ctmux</b><br><sub>copy mode: scrollback search and yank</sub></td>
<td align="center" valign="top"><a href="apps/chtop/README.md"><img src="docs/screenshots/chtop/chtop-main.png" width="420" alt="chtop live process table with header summary, sorted by CPU percent"></a><br><b>chtop</b><br><sub>process monitor — live table, header summary, sortable columns</sub></td>
<td align="center" valign="top"><a href="apps/chtop/README.md"><img src="docs/screenshots/chtop/chtop-tree.png" width="420" alt="chtop process tree view"></a><br><b>chtop</b><br><sub>process tree view (--tree)</sub></td>
</tr>
</table>

**apps (CLI ports — Modern C+ vs Blood)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/cgrep/README.md"><img src="docs/screenshots/cgrep/session.png" width="420" alt="cgrep searching a sample tree: line numbers, counts and --files"></a><br><b>cgrep</b><br><sub>rg-compatible recursive search</sub></td>
<td align="center" valign="top"><a href="apps/cfd/README.md"><img src="docs/screenshots/cfd/session.png" width="420" alt="cfd finding files by extension, type and depth"></a><br><b>cfd</b><br><sub>fd-compatible file finder</sub></td>
<td align="center" valign="top"><a href="apps/cdu/README.md"><img src="docs/screenshots/cdu/session.png" width="420" alt="cdu ranked disk usage, flat list and JSON summary"></a><br><b>cdu</b><br><sub>disk usage analyzer</sub></td>
<td align="center" valign="top"><a href="apps/cjq/README.md"><img src="docs/screenshots/cjq/session.png" width="420" alt="cjq running select, raw output and add filters over JSON"></a><br><b>cjq</b><br><sub>JSON query and filter engine</sub></td>
<td align="center" valign="top"><a href="apps/cawk/README.md"><img src="docs/screenshots/cawk/session.png" width="420" alt="cawk summing fields and printing with printf and BEGIN blocks"></a><br><b>cawk</b><br><sub>AWK interpreter</sub></td>
<td align="center" valign="top"><a href="apps/ctools/README.md"><img src="docs/screenshots/ctools/session.png" width="420" alt="ctools printing an init snippet, installing five shims and showing status"></a><br><b>ctools</b><br><sub>PATH shim switcher for the Blood CLI suite</sub></td>
<td align="center" valign="top"><a href="apps/ccoreutils/README.md"><img src="docs/screenshots/ccoreutils/session.png" width="420" alt="ccoreutils multicall session: version, ls, sort, sha256sum, find, du and selftest"></a><br><b>ccoreutils</b><br><sub>30 core Unix utilities in one multicall binary</sub></td>
<td align="center" valign="top"><a href="apps/clsp/README.md"><img src="docs/screenshots/clsp/session.png" width="420" alt="clsp selftest, check diagnostics and a real stdio LSP round-trip"></a><br><b>clsp</b><br><sub>Language Server Protocol framework</sub></td>
</tr>
</table>

**apps (networking)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/cwget/README.md"><img src="docs/screenshots/cwget/session.png" width="420" alt="cwget terminal session: progress bar, segmented download, resume, mirror failover, JSON result and selftest"></a><br><b>cwget</b><br><sub>download manager: segmented, resumable, mirrors</sub></td>
</tr>
</table>

**apps (version control)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/cgit/README.md"><img src="docs/screenshots/cgit/session.png" width="420" alt="cgit terminal session: init, add, commit, branch, merge, log, diff, tag and git fsck"></a><br><b>cgit</b><br><sub>Git-compatible version control</sub></td>
</tr>
</table>

**apps (parsing &amp; compilers)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/ctreesitter/README.md"><img src="docs/screenshots/ctreesitter/session.png" width="420" alt="ctreesitter parsing JSON, running queries, listing symbols and verifying an incremental reparse"></a><br><b>ctreesitter</b><br><sub>incremental syntax parsing framework</sub></td>
<td align="center" valign="top"><a href="apps/ctreesitter/README.md"><img src="docs/screenshots/ctreesitter/highlight-c.png" width="420" alt="ctreesitter highlighting a small C program through its C subset grammar"></a><br><b>ctreesitter</b><br><sub>C subset highlighting via queries</sub></td>
</tr>
</table>

**apps (shell)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/csh/README.md"><img src="docs/screenshots/csh/session.png" width="420" alt="csh interactive session: quoting, arithmetic, case, pipeline, function, heredoc and background jobs"></a><br><b>csh</b><br><sub>POSIX-compatible shell: parser, expansion, job control, line editing</sub></td>
</tr>
</table>

**apps (AI agents)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/mu/README.md"><img src="docs/screenshots/mu/mu-terminal.png" width="420" alt="mu terminal session: one-shot mock stream, interactive /ring and /clear"></a><br><b>mu</b><br><sub>thin LLM chat CLI over HTTP/SSE</sub></td>
<td align="center" valign="top"><a href="apps/macos-computer-use/README.md"><img src="docs/screenshots/macos-computer-use/cli-terminal.png" width="420" alt="macos-computer-use CLI exercising permissions, windows, clipboard and screenshots"></a><br><b>macos-computer-use</b><br><sub>Accessibility + CoreGraphics automation CLI</sub></td>
<td align="center" valign="top"><a href="apps/macos-computer-use/README.md"><img src="docs/screenshots/macos-computer-use/textedit-typed.png" width="420" alt="TextEdit scratch document typed, saved and captured by the CLI"></a><br><b>macos-computer-use</b><br><sub>TextEdit scratch document typed, saved and captured by the CLI</sub></td>
<td align="center" valign="top"><a href="apps/cplus-anything/README.md"><img src="docs/screenshots/cplus-anything/cplus-anything-terminal.png" width="420" alt="cplus-anything safety checker output and differential test run"></a><br><b>cplus-anything</b><br><sub>LLM porting skill + checker + differential harness</sub></td>
</tr>
</table>

**apps (desktop)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/smoo/README.md"><img src="docs/screenshots/smoo/smoo-editor.png" width="420" alt="smoo native macOS text editor with a workspace file tree, tabs and C+ syntax highlighting"></a><br><b>smoo</b><br><sub>native text editor: tabs, file tree, highlighting, find/replace</sub></td>
<td align="center" valign="top"><a href="apps/cemacs/README.md"><img src="docs/screenshots/cemacs/cemacs-editing.png" width="420" alt="cemacs Emacs-style terminal editor with split windows editing a C+ file and a Markdown note"></a><br><b>cemacs</b><br><sub>Emacs-style extensible terminal editor</sub></td>
<td align="center" valign="top"><a href="apps/cbrowser/README.md"><img src="docs/screenshots/cbrowser/cbrowser-start.png" width="420" alt="CBrowser native AppKit browser showing its start page"></a><br><b>cbrowser</b><br><sub>native browser (CBrowser) start page</sub></td>
<td align="center" valign="top"><a href="apps/cbrowser/README.md"><img src="docs/screenshots/cbrowser/cbrowser-local.png" width="420" alt="CBrowser toolbar, bookmarks bar, tabs and a local page rendered by WebKit"></a><br><b>cbrowser</b><br><sub>toolbar, bookmarks, tabs and a WebKit page</sub></td>
<td align="center" valign="top"><a href="apps/cdbstudio/README.md"><img src="docs/screenshots/cdbstudio/cdbstudio-live-window.png" width="420" alt="cdbstudio desktop database studio window browsing the customers table"></a><br><b>cdbstudio</b><br><sub>SQLite + CSV database studio</sub></td>
<td align="center" valign="top"><a href="apps/cdbstudio/README.md"><img src="docs/screenshots/cdbstudio/cdbstudio-sql.png" width="420" alt="cdbstudio SQL editor with a joined result grid"></a><br><b>cdbstudio</b><br><sub>SQL editor with result grid</sub></td>
<td align="center" valign="top"><a href="apps/cinkscape/README.md"><img src="docs/screenshots/cinkscape/cinkscape-editor.png" width="420" alt="cinkscape SDL3 vector editor window editing the logo sample with toolbar, canvas and layer list"></a><br><b>cinkscape</b><br><sub>vector editor &amp; SVG rasteriser (SDL3 GUI + CLI)</sub></td>
<td align="center" valign="top"><a href="apps/cinkscape/README.md"><img src="docs/screenshots/cinkscape/cinkscape-node-edit.png" width="420" alt="cinkscape node tool on a Bezier path with nodes and handles"></a><br><b>cinkscape</b><br><sub>node editing a Bezier path</sub></td>
<td align="center" valign="top"><a href="apps/macos-launcher/README.md"><img src="docs/screenshots/macos-launcher/macos-launcher-query.png" width="420" alt="macos-launcher AppKit panel with the fuzzy query chr showing matching applications"></a><br><b>macos-launcher</b><br><sub>Spotlight-style fuzzy hotkey launcher</sub></td>
<td align="center" valign="top"><a href="apps/theos-reader/README.md"><img src="docs/screenshots/theos-reader/theos-reader.png" width="420" alt="theos-reader reading the sample book"></a><br><b>theos-reader</b><br><sub>fast memory-mapped reader</sub></td>
<td align="center" valign="top"><a href="apps/theos-reader/README.md"><img src="docs/screenshots/theos-reader/theos-reader-search.png" width="420" alt="search highlight for “fuzzy”"></a><br><b>theos-reader</b><br><sub>search highlight for “fuzzy”</sub></td>
<td align="center" valign="top"><a href="apps/sewing-pattern/README.md"><img src="docs/screenshots/sewing-pattern/sewing-pattern.png" width="420" alt="sewing-pattern cloth simulation preview at rest"></a><br><b>sewing-pattern</b><br><sub>cloth constraint solver and pattern layout tool</sub></td>
<td align="center" valign="top"><a href="apps/sewing-pattern/README.md"><img src="docs/screenshots/sewing-pattern/sewing-pattern-gust.png" width="420" alt="the cloth after a gust (G)"></a><br><b>sewing-pattern</b><br><sub>the cloth after a gust (G)</sub></td>
<td align="center" valign="top"><a href="apps/cobs/README.md"><img src="docs/screenshots/cobs/gui-recording.png" width="420" alt="cobs SDL3 control panel previewing the desktop while recording"></a><br><b>cobs</b><br><sub>screen recorder and RTMP broadcaster</sub></td>
<td align="center" valign="top"><a href="apps/cssh/README.md"><img src="docs/screenshots/cssh/session.png" width="420" alt="cssh running selftest, verbose exec and sftp transfers"></a><br><b>cssh</b><br><sub>SSH-2 client and transport</sub></td>
<td align="center" valign="top"><a href="apps/caudacity/README.md"><img src="docs/screenshots/caudacity/gui-editor.png" width="420" alt="caudacity waveform editor: a stereo waveform with a normalized selection band, transport and effect buttons"></a><br><b>caudacity</b><br><sub>waveform audio editor with a normalized selection</sub></td>
<td align="center" valign="top"><a href="apps/caudacity/README.md"><img src="docs/screenshots/caudacity/cli-selftest.png" width="420" alt="caudacity CLI: info output, edit chain, 53/53 selftest and benchmark table"></a><br><b>caudacity</b><br><sub>CLI: info, edit chain, selftest, benchmark</sub></td>
<td align="center" valign="top"><a href="apps/cblender/README.md"><img src="docs/screenshots/cblender/cblender-editor.png" width="420" alt="cblender SDL3 editor: studio scene with the Cube selected in the sidebar and a shaded software viewport"></a><br><b>cblender</b><br><sub>3D modelling and rendering studio</sub></td>
<td align="center" valign="top"><a href="apps/cblender/README.md"><img src="docs/screenshots/cblender/cblender-edit-mode.png" width="420" alt="cblender edit mode: a picked face extruded and bevelled with vertex and edge overlay"></a><br><b>cblender</b><br><sub>edit mode: pick a face, extrude and bevel</sub></td>
<td align="center" valign="top"><a href="apps/cblender/README.md"><img src="docs/screenshots/cblender/cblender-render-preview.png" width="420" alt="cblender showing a 960x720 ray-traced render with shadows inside the editor"></a><br><b>cblender</b><br><sub>BVH ray-traced still with shadows</sub></td>
<td align="center" valign="top"><a href="apps/cpostman/README.md"><img src="docs/screenshots/cpostman/studio.png" width="420" alt="cpostman studio window: collections and history sidebar, GET {{baseUrl}}/users request with a 200 OK badge and a pretty-printed JSON response"></a><br><b>cpostman</b><br><sub>API development studio: SDL3 HTTP client with collections, environments and curl export</sub></td>
<td align="center" valign="top"><a href="apps/cwireshark/README.md"><img src="docs/screenshots/cwireshark/tui-main.png" width="420" alt="cwireshark TUI with packet list, protocol detail tree and hex bytes"></a><br><b>cwireshark</b><br><sub>three-pane packet analyzer TUI</sub></td>
<td align="center" valign="top"><a href="apps/cwireshark/README.md"><img src="docs/screenshots/cwireshark/tui-follow.png" width="420" alt="cwireshark following a reassembled HTTP TCP stream"></a><br><b>cwireshark</b><br><sub>follow TCP stream (reassembled HTTP)</sub></td>
</tr>
<tr>
<td align="center" valign="top"><a href="apps/cwriter/README.md"><img src="docs/screenshots/cwriter/cwriter-window.png" width="420" alt="cwriter editing the C+ Writer Field Guide in its SDL3 window"></a><br><b>cwriter</b><br><sub>rich-text document editor</sub></td>
<td align="center" valign="top"><a href="apps/cwriter/README.md"><img src="docs/screenshots/cwriter/cwriter-page2.png" width="420" alt="cwriter page 2: diagram image, wrapped tables and header shading"></a><br><b>cwriter</b><br><sub>page 2: image + wrapped tables</sub></td>
<td align="center" valign="top"><a href="apps/cwriter/README.md"><img src="docs/screenshots/cwriter/cwriter-preview.png" width="420" alt="cwriter print-preview grid of the three-page field guide"></a><br><b>cwriter</b><br><sub>print preview (3 pages)</sub></td>
<td align="center" valign="top"><a href="apps/cgimp/README.md"><img src="docs/screenshots/cgimp/cgimp-editor.png" width="420" alt="cgimp native macOS window editing the bundled landscape sample"></a><br><b>cgimp</b><br><sub>layered raster image editor with SDL3 GUI and CLI filters</sub></td>
<td align="center" valign="top"><a href="apps/cgimp/README.md"><img src="docs/screenshots/cgimp/cgimp-editing.png" width="420" alt="cgimp editing session: two layers, brush strokes and a rectangular selection"></a><br><b>cgimp</b><br><sub>layers, brush strokes and a live selection</sub></td>
</tr>
</table>

**apps (IDE)**

<table>
<tr>
<td align="center" valign="top"><a href="apps/cstudio/README.md"><img src="docs/screenshots/cstudio/editor.png" width="420" alt="cstudio native C+ IDE editing the hello-cplus sample project with syntax highlighting, outline and problems panels"></a><br><b>cstudio</b><br><sub>full development studio (IDE) in C+ on SDL3</sub></td>
<td align="center" valign="top"><a href="apps/cstudio/README.md"><img src="docs/screenshots/cstudio/debugger.png" width="420" alt="cstudio debug panel stopped at main.cp:13 in main with locals shown"></a><br><b>cstudio</b><br><sub>LLDB debugger + compiler diagnostics + build/test</sub></td>
<td align="center" valign="top"><a href="apps/fleam-ide/README.md"><img src="docs/screenshots/fleam-ide/01-editor.png" width="420" alt="fleam-ide SDL3 editor window with tabs, file explorer and status bar"></a><br><b>fleam-ide</b><br><sub>SDL3 desktop IDE for C+ and Blood projects</sub></td>
<td align="center" valign="top"><a href="apps/fleam-ide/README.md"><img src="docs/screenshots/fleam-ide/06-debugger.png" width="420" alt="fleam-ide stopped at a breakpoint in an lldb-dap debug session"></a><br><b>fleam-ide</b><br><sub>debugger stopped at a breakpoint (lldb-dap)</sub></td>
<td align="center" valign="top"><a href="apps/fleam-ide/README.md"><img src="docs/screenshots/fleam-ide/03-autocomplete.png" width="420" alt="fleam-ide completion popup listing project symbols"></a><br><b>fleam-ide</b><br><sub>completion popup from the project index</sub></td>
</tr>
</table>

**games**

<table>
<tr>
<td align="center" valign="top"><a href="games/doom-cplus/README.md"><img src="docs/screenshots/doom-cplus/doom-e1m1-gameplay.png" width="420" alt="doom-cplus: the real DOOM Episode 1 running in Modern C+, E1M1 gameplay"></a><br><b>doom-cplus</b><br><sub>the real DOOM Episode 1 in Modern C+ (SDL3 + browser WASM)</sub></td>
<td align="center" valign="top"><a href="games/last-drop/README.md"><img src="docs/screenshots/last-drop/last-drop-spine.png" width="420" alt="last-drop, a Modern C+ port of rohit's Last Drop, THE SPINE stage"></a><br><b>last-drop</b><br><sub>slingshot, heartbeat ring, blood flood, three bosses</sub></td>
<td align="center" valign="top"><a href="games/last-drop/README.md"><img src="docs/screenshots/last-drop/last-drop-flood.png" width="420" alt="the FLOOD stage: a full pull unleashes the tsunami"></a><br><b>last-drop</b><br><sub>the FLOOD stage: a full pull unleashes the tsunami</sub></td>
<td align="center" valign="top"><a href="games/formula-cplus/README.md"><img src="docs/screenshots/formula-cplus/formula-bastion.png" width="420" alt="formula-cplus: Formula Blood in Modern C+, a 20-car grid through Bastion"></a><br><b>formula-cplus</b><br><sub>Formula Blood in 3D: five circuits that spell B L O O D</sub></td>
<td align="center" valign="top"><a href="apps/tic-tac-toe/README.md"><img src="docs/screenshots/tic-tac-toe/tic-tac-toe-gui.png" width="420" alt="tic-tac-toe SDL3 window after a win: gold winning line through three X marks and the 1/0/0 scoreboard"></a><br><b>tic-tac-toe</b><br><sub>drawn board, animated X/O, minimax AI (SDL3 + WASM)</sub></td>
<td align="center" valign="top"><a href="games/snake/README.md"><img src="games/snake/snake-wasm.png" width="420" alt="snake game frame rendered by the C+ WASM build"></a><br><b>snake</b><br><sub>classic grid snake, native + WASM</sub></td>
<td align="center" valign="top"><a href="games/maze-3d/README.md"><img src="games/maze-3d/maze3d-wasm.png" width="420" alt="maze-3d first-person raycast frame rendered by the C+ WASM build"></a><br><b>maze-3d</b><br><sub>first-person 16×16 raycast maze</sub></td>
<td align="center" valign="top"><a href="games/retro-maze-3d/README.md"><img src="games/retro-maze-3d/retro-maze-wasm.png" width="420" alt="retro-maze-3d GameBoy-green maze frame rendered by the C+ WASM build"></a><br><b>retro-maze-3d</b><br><sub>GameBoy-green maze with stamina and timer</sub></td>
<td align="center" valign="top"><a href="games/pacman/README.md"><img src="games/pacman/pacman-wasm.png" width="420" alt="pacman arcade maze frame rendered by the C+ WASM build: blue double-line maze, four ghosts and Pac-Man"></a><br><b>pacman</b><br><sub>floooh/pacman.c in C+: real maze collisions, ghost AI, arcade sprites</sub></td>
</tr>
</table>

## Benchmarks

Every project ships a `benchmarks/<project>/bench.py` and a `benchmarks/<project>/results.md` with numbers **measured on this Apple
Silicon MacBook Pro (arm64, macOS 27.2.1)** using the C+ v0.3.3-alpha release
build. Headline numbers below; each link opens the full table, method and
baseline details.

| Project | Headline measured result | Baseline / comparison | Full results |
| --- | --- | --- | --- |
| **cpython** | In-process lex + parse + AST: **2.452 ms** on a 23 KB / 793-line file (**9.4 MB/s**); full JSON-AST subprocess 10.882 ms | CPython 3.15 `ast.parse` 3.532 ms in-process (**1.44x faster**; 2.54x faster than a CPython subprocess) | [results](benchmarks/cpython/results.md) |
| **ccplus** | C11/C17 frontend: **17,345 lines/s** and **132,061 tokens/s** over 9,341 lines; the generated 8,017-line file checks in 433.07 ms; 21-case `--selftest` passes | `clang -fsyntax-only` 390.4 ms on the 8,017-line file (**1.11x slower**); small-file total is dominated by clang's startup and SDK headers | [results](benchmarks/ccplus/results.md) |
| **cflex** | 160-rule spec → 3,066 NFA → 787 minimized DFA states (24 classes, 85,992 B tables) in **191.64 ms**; generated lexer tokenizes 6.4 MB at **26.6 MB/s** (1,138,412 tokens) | flex 2.6.4: 30.09 ms to generate (**6.4x slower**); flex+clang lexer 99.4 MB/s (**3.73x slower**); same token count; 116,088 B vs 52,744 B | [results](benchmarks/cflex/results.md) |
| **cbison** | 189-rule grammar → **318 LALR(1) states in 11.34 ms**; JSON validator **26.84 ms** for 2.10 MB (**78.2 MB/s**), 51,720 B binary | GNU Bison 2.3 24.96 ms (**2.2x faster**); CPython `json.loads` 87.39 ms (**3.3x faster**) | [results](benchmarks/cbison/results.md) |
| **cshell-parser** | In-process lex + parse + AST over a 320 KiB POSIX shell corpus (12,762 lines): **133.2 ms** (**2.3 MB/s**); cold `--check` 281.2 ms | `dash -n` 62.1 ms (**4.53x slower**); `bash -n` 34.6 ms (**8.14x slower**); both only syntax-check and build no AST | [results](benchmarks/cshell-parser/results.md) |
| **csql-parser** | In-process lex + parse + AST over a 263 KiB SQL corpus (1,120 statements): **9.24 ms** (**27.8 MB/s**); cold `--check` 40.6 ms | SQLite 3.55 prepare (`EXPLAIN`) 146.74 ms in-process (**15.9x faster**); pretty-printed corpus returns identical SQLite results | [results](benchmarks/csql-parser/results.md) |
| **cplusdb** | `set` **7.74 ms**, `commit` **17.42 ms**, 500-line `diff` **37.11 ms** (medians); 200 records staged in 1.66 s | `git add` one file 22.53 ms; 200 files with git 4.76 s (**2.9x slower** than cplusdb) | [results](benchmarks/cplusdb/results.md) |
| **csqlite** | 5,000 rows: bulk `INSERT` **11.27 ms**; 5,000 rowid lookups **13.41 ms**; 5,000 indexed updates **16.95 ms**; autocommit (fsync per row) **97.04 ms** | Python `sqlite3` in-process: 13.56 / 41.47 / 9.99 / 89.25 ms; csqlite 1.25x geometric mean (faster on lookups and bulk insert, 8.67x slower on index range count) | [results](benchmarks/csqlite/results.md) |
| **cleveldb** | In-process **305,174 writes/s** (29.1 MB/s), **81,881 random gets/s**, **1.9M entries/s** scan; 100k-key DB **116 B/key** on disk | SQLite 3: bulk load **1.99x slower**, random reads **2.05x slower**, scan **1.37x slower**; footprint **1.24x smaller** than SQLite | [results](benchmarks/cleveldb/results.md) |
| **cduck** | 200k-row CSV (8.6 MB): filter+count **279 ms**, GROUP BY **360 ms**, hash-join aggregation **390 ms**, window ranking **486 ms**; ingestion floor 252 ms | SQLite 3.54 in-memory: 13 / 156 / 853 / 78 ms (cduck **0.46x faster** on the join, **1.0x** on distinct+sort, 2–21x slower elsewhere); DuckDB 1.7–43 ms (**6.9–311x slower**) | [results](benchmarks/cduck/results.md) |
| **cpg** | Durable WAL (fsync per commit): autocommit insert **10,724 rows/s**, bulk transactional insert **53,323 rows/s**, PK point select **102.6 µs**, 5,000-row aggregate **1.26 ms** (medians of 3) | SQLite 3 in-process: 18,521 / 1,042,515 rows/s, 2.30 µs, 0.214 ms (**1.7x–67.5x slower** — TCP client/server vs embedded library) | [results](benchmarks/cpg/results.md) |
| **credis** | `redis-benchmark` 100k×8 workloads (50 clients, pipeline 16, medians): **116k ops/s SET**, **127k GET**, **125k ZADD**; PING median **22.3 µs** | `redis-server` 8.12.2: SET 206k, GET 152k, ZADD 139k (**0.54x–0.90x slower** on 7 of 8 workloads, LPOP 1.08x); all 9 differential conformance suites match Redis | [results](benchmarks/credis/results.md) |
| **rivet-actors** | **24,729 msg/s** on one persistent connection, p50 29 µs / p99 157 µs; restart with 2,025-entry log → first reply **13.3 ms** | Python JSON-lines server 19,580 msg/s (**1.3x**) | [results](benchmarks/rivet-actors/results.md) |
| **stillroom-backend** | **8,205 req/s** sequential and **20,703 req/s** on 8 connections; spawn → first 200 **14.1 ms**; idle RSS 11.75 MB | Python `ThreadingHTTPServer` 5,046 / 13,141 req/s, 87.6 ms, 21.0 MB (1.6x–6.2x) | [results](benchmarks/stillroom-backend/results.md) |
| **cprometheus** | Exposition parse **915,755 samples/s** (57.4 MB/s); TSDB append **290,741 samples/s**; selector HTTP p50 **0.30 ms**; RSS 6.0 MB | Python reference parser 83,462 samples/s (**11.0x faster**); no Prometheus binary installed | [results](benchmarks/cprometheus/results.md) |
| **cformat** | 4,083-line / 121 KB C+ corpus formatted in **38.11 ms** wall (13.52 ms CPU, **3.03 MB/s**); 1-line startup 18.87 ms | clang-format 17.0.4 856.09 ms wall (95.91 ms CPU) (**22.5x faster** wall, 7.1x CPU); 4.0 vs 32.1 MiB RSS; 150,328 vs 3,099,968 B | [results](benchmarks/cformat/results.md) |
| **ccurl** | Single request **15.5 ms**, keep-alive batch **0.37 ms/req** (100 requests in 36.8 ms), 16 MiB download **534 MB/s**, HTTPS **23.8 ms** | System curl 8.7.1 (x86_64 under Rosetta): 17.4 ms, 0.51 ms/req, 567 MB/s, 55.6 ms; gzip decode 44 vs 71 MB/s (**1.62x slower**) | [results](benchmarks/ccurl/results.md) |
| **cmemcached** | Pipelined SET **239,507 ops/s**, pipelined GET **171,526 ops/s** (1.5 µs / 1.0 µs server CPU per op); sequential round-trip median **51.4 µs**; idle RSS 11.73 MB; 200k items at 45.4 MB | Python socket baseline 158,666 / 44,172 ops/s, 55.3 µs median | [results](benchmarks/cmemcached/results.md) |
| **cvi** | Full 120×40 frame render **58.84 µs** (**16,995 fps**); load 10k lines **1.418 ms**; spawn → open 10k lines → quit **6.05 ms** median; insert 40 chars **17.45 µs**; `:%s/` on 2,000 lines **2.03 ms** | Vim 9.2 `-u NONE -es` open+quit 22.75 ms (cvi **0.27×**, faster); edit+save 9.87 ms vs Vim 32.44 ms (**0.30×**) | [results](benchmarks/cvi/results.md) |
| **ctmux** | VT emulator **3.3 MB/s** plain / **3.1 MB/s** ANSI; frame render **1,351 fps** at 80×24, **244 fps** at 160×48; `capture-screen` CLI **6.52 ms**; `new-session -d` **7.53 ms** | tmux `capture-pane` 9.85 ms and `new-session` 11.65 ms (ctmux faster on both); scrollback search 42 µs/query | [results](benchmarks/ctmux/results.md) |
| **chtop** | Full scan of 97 processes/190 threads **0.79 ms**; frame render **1,178 fps** at 120×40; `--snapshot` **11.96 ms** end to end | `ps -axo` 60.14 ms and `top -l 1` 568.49 ms (full CLI invocations, slower than chtop's snapshot) | [results](benchmarks/chtop/results.md) |
| **cnginx** | **2,293 req/s** on 1 keep-alive connection, **4,500** on 8, **7,514** on 64, **343.8 MB/s** streaming 100 KiB files; spawn → first 200 **68 ms**; idle RSS 23.2 MB; 188 KB binary | Python `ThreadingHTTPServer` 489 / 1,970 / 4,244 req/s, 257.5 MB/s (1.3x–4.7x); nginx was not installed on the bench host | [results](benchmarks/cnginx/results.md) |
| **ckafka** | 100k × 256 B: **45,086 msg/s** batched produce (11.0 MiB/s), **83,827 msg/s** consume (20.5 MiB/s), 25,508 msg/s through a consumer group; single-record latency p50 **40 µs** produce / **83 µs** fetch; log 57.7 MB + index 3.2 MB | Raw local file append 1,611,661 msg/s (produce is **2.8 %** — 36× slower); Apache Kafka not installed locally, so no Kafka baseline is claimed | [results](benchmarks/ckafka/results.md) |
| **catatui** | **1,263.8 fps** diff writer at 200×60 (621 B/frame); **6,137.2 fps** at 80×24 | Naive full redraw 982.2 fps at 200×60 (1.29x slower, 34x more bytes/frame) | [results](benchmarks/catatui/results.md) |
| **cgdb** | Start-up to breakpoint **446 ms**; stepping **282 steps/s**; locals **0.13 ms/op**, memory **1.35 ms/op**, registers **3.42 ms/op**; frontend `list` **191,342 ops/s** | LLDB `-b -s` batch script: start-up 434 ms (parity), stepping 263 steps/s, locals 0.02 ms/op (**6.5x slower**), registers 0.01 ms/op (**342x slower** — 17 KB JSON dump per call) | [results](benchmarks/cgdb/results.md) |
| **cpip** | 2,000 tiny files: **322.5 ms** fresh (**1.18x**) / 260.9 ms cached (1.05x) vs Python | 3.74 MB wheel: 171.0 ms vs 92.5 ms Python (**0.54x**, slower — own inflater + SHA-256) | [results](benchmarks/cpip/results.md) |
| **uq** | 13 MB JSON→JSON convert **727.7 ms**; field lookup 368.5 ms | `python3 json` 970.8 ms (**1.33x faster**); lookup 311.5 ms (0.85x) | [results](benchmarks/uq/results.md) |
| **cgrep** | Literal search of the 10 MiB tree **23.62 ms**, 4,576 KiB peak RSS | Blood bgrep 0.1.9 15.10 ms (**1.56x slower**); same SHA-256 digest; 137,960 B vs 4,004,480 B | [results](benchmarks/cgrep/results.md) · [combined](benchmarks/cli-ports/results.md) |
| **cfd** | File walk/filter on the tree **7.71 ms**, 1,872 KiB peak RSS | Blood bfd 0.1.5 5.69 ms (**1.36x slower**); same SHA-256 digest; 118,576 B vs 1,599,088 B | [results](benchmarks/cfd/results.md) · [combined](benchmarks/cli-ports/results.md) |
| **cdu** | `--apparent -s` on the tree **8.05 ms**, 2,240 KiB peak RSS | Blood bdu 0.1.3 6.46 ms (**1.25x slower**); same SHA-256 digest; 135,008 B vs 1,351,088 B | [results](benchmarks/cdu/results.md) · [combined](benchmarks/cli-ports/results.md) |
| **cjq** | `select(.score >= 90) \| {id, name}` over 60k objects **50.41 ms**, 87,792 KiB peak RSS | Blood bjq 0.1.2 31.30 ms (**1.61x slower**); same SHA-256 digest; 299,536 B vs 3,020,928 B | [results](benchmarks/cjq/results.md) · [combined](benchmarks/cli-ports/results.md) |
| **clsp** | LSP hover **6,318 req/s** over stdio (158 µs mean); `didChange`→diagnostics p50 **7.51 ms** on 61 KiB JSON; `check` 2.10 MB JSON **126.9 ms** CPU (84.3 MiB RSS); C+ 174 KiB **11.2 ms** (443k lines/s); binary 218,040 B | CPython `json.loads` 91.0 ms on the same file (**1.39x slower** for clsp check incl. diagnostics + outline) | [results](benchmarks/clsp/results.md) |
| **cawk** | Field-sum with `END { printf }` over 400k TSV rows **31.45 ms**, 1,872 KiB peak RSS | Blood bawk 0.1.3 18.42 ms (**1.71x slower**); same SHA-256 digest; 316,504 B vs 1,332,672 B | [results](benchmarks/cawk/results.md) · [combined](benchmarks/cli-ports/results.md) |
| **cmc** | Diff render **58,903 fps** at 80×24 / **25,046** at 120×40 / **8,512** at 200×60 (198–573 B/frame); 5,000 files listed in **33.8 ms** (147,998 entries/s); 32 MiB copy **186.1 MiB/s**; startup **7.45 ms**; binary 254,000 B | Full redraw 41,271 / 11,251 / 2,733 fps (3.0–5.2% of its bytes); `ls -la` 68.8 ms; `cp` 163.0 MiB/s on the same run (disk-cache bound, the order flips between runs); `ls -la` 41.46 ms | [results](benchmarks/cmc/results.md) |
| **csh** | 20k `while` loop **44.0 ms**, 20k arithmetic steps **49.7 ms**, startup **2.9 ms**, parse-only 5k lines **6.9 ms** | `/bin/sh` (bash 3.2): 85.7 ms, 125.0 ms, 5.0 ms, 107.7 ms — csh faster; 200 pipelines 524 ms vs 557 ms (varies: one session 1021 ms vs 502 ms, slower) | [results](benchmarks/csh/results.md) |
| **ctools** | `shim --all` into a fresh directory **5.13 ms**, 1,952 KiB peak RSS | Blood blood-tools 0.2.1 41.51 ms (**0.12x faster**); identical shim files; 281,912 B vs 369,648 B | [results](benchmarks/ctools/results.md) · [combined](benchmarks/cli-ports/results.md) |
| **cgit** | `init` **18.3 ms**, `add` 100 files **47.1 ms**, `commit` **12.4 ms**, `diff` 1200 lines **23.8 ms**, 3-way `merge` **14.4 ms**, `clone` 20 commits/800 files **785.6 ms** | real `git 2.39.1` on the same machine: init 69.3 ms, add 432.6 ms, commit 99.8 ms, diff 36.2 ms, merge 199.6 ms, clone 705.9 ms; cgit `status` is slower (2.84x–6.06x; no stat cache) | [results](benchmarks/cgit/results.md) |
| **cbash** | 20k `(( s += i * 2 ))` loop **88.83 ms**; 500 `$()` function calls + array appends **779.77 ms**; startup 9.77 ms; peak RSS 1.8–2.3 MiB; binary 305,368 B | macOS `/bin/bash` 3.2.57 134.98 ms (**0.66x**, 1.52x faster), 1,039.64 ms (**0.75x**), startup 9.57 ms (1.02x); output SHA-256 identical; pipeline startup 1.82x slower; bash binary 1,961,872 B | [results](benchmarks/cbash/results.md) |
| **ctreesitter** | JSON 872 KB / 438k nodes full parse **53.5 ms** (15.6 MB/s); C 205 KB / 404k nodes **77.8 ms**; local edit **1.40 ms** JSON / **0.59 ms** C (**38x** / **131x** faster than full parse, 100% node reuse) | CPython `json.loads` 12.8 ms (ctreesitter full parse + CST **4.18x slower**) | [results](benchmarks/ctreesitter/results.md) |
| **crsync** | 64 MiB file, 64-byte in-place mutation: **65,652 B** sent in 4501.7 ms median; no-op rescan **8.8 ms**; 300 small files fresh sync **552.0 ms** | openrsync: 67,117,211 B sent (full resend) in 885.5 ms; no-op 40.8 ms; fresh 625.4 ms; first full sync 6462.5 vs 2746.9 ms (2.4x slower) | [results](benchmarks/crsync/results.md) |
| **ccoreutils** | `cat` 8 MiB **8.13 ms**; `ls -1` 1,000 files **11.50 ms** (0.35x of `/bin/ls`); `cp -R` 2,000 files **364 ms** (0.34x of `/bin/cp`); `sort -n` 100k lines **1,228 ms** | macOS system utilities on the same digest-checked fixtures; `sort` 5.76x slower, `wc`/`sha256sum`/`base64`/`find`/`du` 1.4x–1.9x slower | [results](benchmarks/ccoreutils/results.md) |
| **mu** | Cold start **2.95 ms**, full `--mock` run 3.07 ms, peak RSS 2,080,768 KB (measured) | Python baseline cold start 17.79 ms (**6.0x faster**), RSS 12,912 KB | [results](benchmarks/mu/results.md) |
| **macos-computer-use** | Cold start **4.26 ms**; `windows --json` 64.29 ms; full-display screenshot **475 ms** (10.9 MB PNG); types 386 chars/s | `python3 -c pass` 30.59 ms; `screencapture -x` 428 ms | [results](benchmarks/macos-computer-use/results.md) |
| **cplus-anything** | 120 files / 2,520 lines scanned in **31 ms** (82,187 lines/s, 3,914 files/s); cold start 2.78 ms; binary 292.4 KiB | Python regex checker 269,880 lines/s (faster); `difftest` 16 cases in 78 ms (prebuilt) | [results](benchmarks/cplus-anything/results.md) |
| **smoo** | 5 MB / 87k-line file: open **8.9 ms**, insert **0.31 µs** per keystroke, find (12,858 matches) **28.1 ms**, RSS **22.9 MB**; `--selftest` 95 checks **12.6 ms**; GUI launch (5 MB) 1.21 s | Binary 204 KiB; 500 KB file: open 0.6 ms, RSS 10.6 MB | [results](benchmarks/smoo/results.md) |
| **fleam-ide** | Cold start **8.5 ms**; edit round trip **479 µs**; undo 56 µs; index 200 files **13.5 ms**; completion 0.06 ms; replace all (400 hits) 4.0 ms; GUI idle RSS 80.7 MB | `c+ check` diagnostic round trip 985 ms (compiler-bound); release binary 321 KB | [results](benchmarks/fleam-ide/results.md) |
| **cbrowser** | Native AppKit + WKWebView with bookmarks/find/zoom; `--selftest` **106.8 ms** (18 checks); GUI cold start **2,998.1 ms**; idle CPU **0.0 %**; idle RSS 26,672 KB | Binary 196,328 B; WebKit renders in its own content process | [results](benchmarks/cbrowser/results.md) |
| **cinkscape** | 640×400 SVG + 2×2 supersampled raster + PNG in **41.1 ms** (18.6 ms for 480×320, 70.3 ms for 180 shapes at 800×600); **0.086 ms/edit op**; 101 ops in 8.72 ms; binary 220 KB | librsvg `rsvg-convert` 71–148 ms (includes process start) — cinkscape **1.3×–3.2× faster**; mean abs pixel diff vs librsvg 1.8/255 | [results](benchmarks/cinkscape/results.md) |
| **macos-launcher** | In-process fuzzy query **10.207 µs**; cold CLI query **7.02 ms** median over 127 apps; GUI cold start 242.2 ms; idle RSS 78,624 KB | CLI time is dominated by process start | [results](benchmarks/macos-launcher/results.md) |
| **theos-reader** | 42-row frame layout **1.981 µs** (21.2M rows/s); `--stats` 9.57 ms; GUI cold start **239.9 ms**; idle RSS 86,080 KB | Binary 123,024 B; idle CPU 4.4 % | [results](benchmarks/theos-reader/results.md) |
| **cdbstudio** | 50k rows: CSV import **71.59 ms**, GROUP BY **30.96 ms**, query + JSON output **21.36 ms**, JSON export **79.99 ms**; headless GUI frame 34.72 ms | `sqlite3` CLI GROUP BY 25.21 ms (**1.23× slower**), cold catalogue 20.03 ms vs 8.64 ms (**2.32× slower**); Python query + JSON 52.16 ms and JSON export 154.56 ms (cdbstudio 2.4× / 1.9× faster) | [results](benchmarks/cdbstudio/results.md) |
| **sewing-pattern** | **360.69 µs/step** — 2,772 steps/s (**~46x realtime** at 60 Hz) for 384 particles / 1,418 constraints; max stretch 1.1201; GUI cold start 316.7 ms | 20,000 steps in 7.21 s | [results](benchmarks/sewing-pattern/results.md) |
| **cobs** | 4 s @1920x1200, 30 fps target: **118 frames**, 29.5 fps delivered, **0 dropped**, 4.57 s wall; RTMP 90 frames in 3.77 s; release binary 253,864 B | ffmpeg 9.1 avfoundation: 116 frames @3360x2100, 29.0 fps, 5.36 s wall | [results](benchmarks/cobs/results.md) |
| **cwriter** | Markdown → HTML **157.04 ms** (189 KB, 115 pages), Markdown → `.cwd` **45.44 ms**, layout **961 ms**, render page PNG **1,625 ms**; cold start **15.0 ms** | pandoc md → HTML 7,190 ms in the same session (**faster**); binary 453,224 B | [results](benchmarks/cwriter/results.md) |
| **celf** | `sections` on a 796 KB Linux ELF **9.43 ms** (84.4 MB/s, 2,576 KiB RSS); `symbols` 9.19 ms; `check` 11.72 ms; `write exec` 9.38 ms; `--selftest` 17.87 ms (33 checks) | Apple LLVM `objdump -h` 87.14 ms median, 3,408 KiB RSS on the same file (celf **0.11x the time**, lower RSS); binary 167,528 B vs 200,560 B | [results](benchmarks/celf/results.md) |
| **cssh** | connect+auth+exec **100.92 ms** median; 8 MiB SFTP get **237.56 ms** (33.7 MiB/s); binary 194,232 B | OpenSSH `ssh` 139.08 ms (1.38x faster); `scp` 940.56 ms (3.96x faster); `ssh cat` 990.92 ms (3.90x faster) | [results](benchmarks/cssh/results.md) |
| **caudacity** | 30 s stereo 44.1 kHz: **gain 1.13 ms** (26,643 xRT), normalize 5.62 ms, reverse 2.36 ms, WAV16 encode/decode 21.2/5.5 ms, peaking EQ 78.6 ms | Python loop +3 dB 2,586 ms (**2,288x slower**); ffmpeg end-to-end WAV→WAV +3 dB 282 ms (107 xRT) vs caudacity in-process 26.7 ms (1,124 xRT) | [results](benchmarks/caudacity/results.md) |
| **cgimp** | PNG decode+encode 960×600 **47.6 ms**; gaussian blur σ=2 **99.5 ms**; rotate 90° **58.8 ms**; blur σ=3 1920×1080 **275.8 ms**; `--selftest` (77 checks) 14.9 ms; GUI first frame 106.8 ms | ImageMagick (`magick`) 148.5 ms / 1,070.2 ms / 279.1 ms / 7,766.5 ms (**1.4×–28× faster**); JPEG encode 29.0 ms vs 20.6 ms (**1.4× slower**); binary 385,912 B | [results](benchmarks/cgimp/results.md) |
| **cblender** | Software viewport **35 ms/frame (28 fps) at 960×640** (Phong per pixel, 1,070-triangle studio scene); BVH ray tracer **64× faster** than brute force (480×320 in 72 ms); extrude / bevel / chamfer **0.2–0.4 µs** | Pure-Python ray-triangle reference on the same scene is ≈ 2,300× slower than the C+ BVH tracer | [results](benchmarks/cblender/results.md) |
| **cwireshark** | 200k packets (25.9 MB): dissect + table **0.698 s** (286,477 pkt/s, 37.1 MB/s); dissect + filter 0.775 s (258,170 pkt/s); fields export 1.437 s; JSON 50k 0.411 s | `tcpdump -r -nn -w /dev/null` raw read 0.043 s (4.67 M pkt/s) — cwireshark is slower, as it dissects every packet; tshark not installed | [results](benchmarks/cwireshark/results.md) |
| **doom-cplus** | **1219 tics/s** on E1M1 (0.82 ms/tic, 35× realtime at 35 Hz); 991–1957 tics/s across maps; binary 164.9 KiB | Peak RSS 23.2 MiB (proof run) / 32.8 MiB (SDL3 host) | [results](benchmarks/doom-cplus/results.md) |
| **last-drop** | **89 fps** (11.18 ms) at 300 frames → 82 fps at 600 → **92 fps** (10.93 ms) at 1200, 960×600 software 3D renderer + blood flood mesh | — | [results](benchmarks/last-drop/results.md) |
| **formula-cplus** | **80–134 fps** (12.5–7.5 ms/frame) for 20 cars + software 3D renderer across all 5 circuits; physics **0.03 ms/frame**; binary 441 KB, RSS 15.9 MB | — | [results](benchmarks/formula-cplus/results.md) |
| **cwget** | 8 MiB resume **64.9 ms**; 32-file queue **219 ms**; cold start **30.5 ms**; 16 MiB loopback 191–210 ms | curl 8.13.0 (same libcurl): resume 169 ms, queue 5.43 s, start 210.8 ms; 16 MiB sequential 177.7 ms (1.18x slower) — segmented scales 1.59x/2.59x/5.30x with a per-connection cap | [results](benchmarks/cwget/results.md) |
| **tic-tac-toe** | Impossible minimax AI **1.69–1.78 ms per game** (~0.2 ms per move); 920×660 software renderer **86–88 fps** (≈11.5 ms/frame); exhaustive proof: 569 terminal games, **0 player wins** | — | [results](benchmarks/tic-tac-toe/results.md) |
| **chaproxy** | HTTP reverse proxy **1,769 req/s** (p50 1.33 ms) vs direct **5,612 req/s** (3.17× slower); failover with a dead upstream answers every request (762 req/s); TCP relay **276 MiB/s** vs 296 MiB/s direct; binary 218,568 B, RSS 5.8–7.6 MB | Direct upstream over keep-alive (same Python upstream) | [results](benchmarks/chaproxy/results.md) |
| **cpostman** | End-to-end `send --json` **28.14 ms** median (35.5 req/s); in-process URL parse **407 ns**, JSON parse + pretty **13.2 µs**, request resolve **4.7 µs** | `curl -s -o /dev/null` 15.53 ms (**1.81x slower**); binary 215.6 KiB | [results](benchmarks/cpostman/results.md) |
| **blood-benchmarks** | C+ ports of 13 anomalyco/blood-benchmarks (42 workloads): 5 CLBG kernels, rapidhash V3, float parsing, JSON DOM, zlib/zstd/lz4/brotli on Silesia-12, markdown, yaml, regex: e.g. `nbody` 417 ms, `mandelbrot` 1092 ms, JSON twitter ×80 577 ms, markdown real-docs 58 ms (median of 3, Apple M2, Safe mode) | vs Blood/C/yyjson/PCRE2/etc. receipt numbers (EPYC) and local C references; C+ is **slower on every row** (Safe-mode checks), 1.1x–23x vs C on the same Mac; see README for per-suite tables | [results](benchmarks/blood-benchmarks/README.md) |

## Build, test, benchmark

Requires the C+ compiler (v0.3.3-alpha) and Python 3. On macOS and Linux:

```sh
# 1. install the toolchain into ~/.capy/work/cplus-sdk (idempotent)
scripts/bootstrap-toolchain.sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"

# 2. build every project (release) — or build one:
scripts/build-all.sh
cd apps/uq && ./build.sh --release

# 3. run the end-to-end tests
scripts/test-all.sh

# 4. run the benchmarks
scripts/bench-all.sh
```

Each `build.sh` honors `CPLUS=/path/to/c+` and writes its binary to
`bin/<project>` (release builds also land in `<group>/<project>/dist/`). All three `*-all.sh` scripts accept project names to filter
(`scripts/build-all.sh uq mu`), log to `build/logs/`, and print an ok/failed
summary.

**Windows:** each project ships a `build.ps1` (functional or clearly marked
unsupported for that OS API). See [docs/BUILDING.md](docs/BUILDING.md) for the
platform note — a native Windows C+ compiler binary is not published for
v0.3.3-alpha yet.

Full instructions (toolchain download, single project, tests without pytest,
troubleshooting) are in [docs/BUILDING.md](docs/BUILDING.md). The layout and
build-script contract are in [docs/CONVENTIONS.md](docs/CONVENTIONS.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for the branch model (`feature/<slug>`
→ `develop`), the project checklist, and the conventions every PR is held to.

## License

[MIT](LICENSE) © Haseeb Mir
