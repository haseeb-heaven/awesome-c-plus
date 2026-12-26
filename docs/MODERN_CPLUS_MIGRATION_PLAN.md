# Modern C+ Migration Plan

Companion to `docs/MODERN_CPLUS_AUDIT.md` and `docs/MODERN_CPLUS_INVENTORY.json`. This plan is based on the audited `develop` tree (74 projects; 30 YES, 32 PARTIAL, 12 NO).

## 1. Principle

- **Selective, value-driven migration — not a count-chasing exercise.** Do not migrate code solely to raise the number of YES projects. PARTIAL projects that already work and are outside the priority areas stay as they are until they are touched for another reason.
- **Priority order:** databases → shells → networking → developer tools → desktop/apps → games. Within each wave, fix the C-style and partial projects with the largest memory-safety impact first; finish already-modern projects only with low-risk cleanup.
- **Compatibility is non-negotiable:** keep the C ABI (`extern`-visible functions and structs, including `csqlite`'s C API test), on-disk formats (SQLite/LevelDB/git), wire/protocol formats (HTTP, RESP, Kafka, pgsql, shell grammars) and all observable behavior. Keep performance within 5% of the current measured baseline; report "slower" rather than "loses" if C+ trails a compared tool.
- **Small, reviewable PRs:** one ownership family or one project per PR, with its existing test suite plus new memory tests. No migration PR should bundle unrelated rewrites.
- **Toolchain pin:** the repo and installed SDK are on C+ 0.3.3-alpha while upstream main is on 0.4.0-alpha. Resolve that pin (upgrade SDK + docs/build scripts, or explicitly hold at 0.3.3) before large migrations; do not mix compiler upgrades into migration PRs.

## 2. Migration recipes

### 2.1 RAII ownership (`class` + constructor + `drop()`)

- Convert C-style `X_new` / `X_free` / `X_drop(X*)` pairs into a C+ class with a constructor and `drop()`. The class owns its buffers/handles; no caller-visible destroy function is needed on new APIs.
- For C ABI surfaces, keep the existing C-compatible functions as wrappers around the RAII class so external callers and C tests remain unchanged.
- Prefer automatic scope cleanup; remove explicit `.drop()` calls only after confirming the object is not released early for memory-pressure reasons. Ensure error paths return through the destructor (or `defer` for raw handles).
- Keep public structs C-ABI stable. Put C+ class types behind `.hp` module boundaries, not in headers shared with C.

### 2.2 CTL containers

- Replace hand-rolled growable arrays (`struct { T *items; size_t n, cap; }` with `realloc`) with CTL `vector<T, arena>` or `vector<T, checked>` according to lifetime. Typical targets: argv/env lists, token/row/node arrays, connection tables, path lists, packet lists.
- Use CTL `string<arena>` / `string<checked>` for growable text builders, JSON/HTTP/protocol scratch strings and command output; keep a `.cstr()` boundary where C APIs require NUL-terminated strings.
- Use `map`/`set` only where keyed lookup is already needed; do not replace simple linear scans in hot loops without a benchmark.

### 2.3 Arena / datastack policies

- Pick one explicit lifetime boundary per arena: per request (HTTP/pgsql/RESP), per query/statement (SQLite/LevelDB), per command (shell), per parse (cshell/csql), or per compilation unit. Reset the arena at that boundary and never retain pointers past reset.
- Use `stdlib_arena` (`stdlib/arena.hp`) for variable-size AST/parse/request data; `stdlib_datastack` where stack-like rewind is needed (already used by cpip and uq). Keep process-lifetime state out of arenas.
- Replace ad-hoc bump allocators (e.g. custom `AstArena`, fixed `SEW_ARENA_BYTES` buffer, custom `Arena` chunks) with the `stdlib` policies unless the fixed-size no-heap design is an intentional constraint; document it in that case.
- Policy tags in CTL types (`vector<T, arena>`) must match the allocation site's policy. A mismatch is a runtime/compile contract failure.

### 2.4 Modern strings

- Replace `char*` + `strlen`/`strcpy`/manual growable buffers with CTL strings. Preserve C-string views at API boundaries; never let a borrowed C pointer escape an arena reset.
- For nullability, C-string APIs that accept NULL must be annotated (`CPLUS_NULLABLE`) and wrapped at the migration boundary.

### 2.5 `defer`

- No project currently uses `defer` (0/74). Use it for early-return cleanup of raw handles that cannot yet be moved into RAII: file descriptors, sockets, SDL windows/textures/audio streams, temp files and terminal state.
- Do not use `defer` as a substitute for RAII on owned heap buffers; use it for the C-library handles that have no C+ destructor.

### 2.6 Nullability contracts

- Default pointers should be non-null where the API guarantees it; add `CPLUS_NULLABLE` only to optional values/out-parameters and then check before dereferencing. In 0.3.3-alpha the annotation is advisory (`include/cplus/cplus.h:20-27`), so pair it with tests.
- 42 projects already have at least one `CPLUS_NULLABLE` site; those annotations must be completed, not counted as lifetime safety. Bounds annotations (`CPLUS_BOUNDS`/`__cplus_bounds`) are not used in any project source.

### 2.7 Checked allocator

- Prefer `stdlib_alloc`/`stdlib_release` (from `stdlib/error.hp`) over raw `malloc`/`free` when a buffer must stay on the heap outside an arena. Never mix `stdlib_alloc` memory with raw `free()` or vice versa.

## 3. Delivery waves

Estimates are focused engineer-days including tests and benchmark checks: S = 1–2, M = 3–5, L = 6–10. They are planning estimates from code size and ownership density, not measured work.

### Wave 1A — Databases

- Projects: **9** — YES 2, PARTIAL 5, NO 2. Estimated full-wave effort: **35–59 engineer-days**.
- Suggested first batch (highest memory-safety value): `csqlite`, `cleveldb`, `cpg`, `cduck`, `cdbstudio`. Then `credis` (large but high risk), `cmemcached`, and the two already-arena parsers (`csql-parser` missing `drop()`, `cplusdb` cleanup).
- Exit criteria: SQL/protocol/persistence suites unchanged; C API test (`tests/csqlite/c_api_test.c`) passes; crash/recovery tests with ASan/leak clean; no on-disk format change; benchmark within 5%.

| Project | Status | Effort | Current finding → migration target | Required tests |
| --- | --- | --- | --- | --- |
| `cpg` | NO | L (6–10) | Start with a per-connection/per-query arena and RAII row/column buffers; use CTL `vector`/`string` for protocol scratch and catalog entries.; Replace the 155 calloc/free-heavy ownership sites incrementally from connection lifetime outward; use `defer` for sockets and add nullability contracts. | tests/cpg tests (SQL, transactions, protocol, concurrency, persistence, auth); PostgreSQL wire-compat regression |
| `cduck` | NO | M (3–5) | Introduce a scoped arena for SQL/AST/result data and CTL `vector`/`string` for rows and values.; Wrap the embedded-engine handle/connection state in an RAII class with `drop()` and add `CPLUS_NULLABLE` for optional columns. | tests/cduck/test_cduck.py + fixtures; SQL compatibility corpus unchanged |
| `cleveldb` | PARTIAL | L (6–10) | Wrap memtable, skip-list, SSTable and block buffers in RAII classes; allocate per-query/per-recovery scratch from an arena.; Replace 179 `malloc`/`calloc`/`realloc`/`free` sites with checked allocator/RAII; extend the 37 nullability annotations on skip-list pointers. | tests/cleveldb/test_cleveldb.py; LevelDB interop + persistence tests unchanged |
| `credis` | PARTIAL | L (6–10) | Wrap value/keyspace/pubsub buffers in RAII classes; allocate per-command scratch from an arena; use CTL `vector`/`string` for arguments.; Migrate the 178 malloc/realloc/free sites to checked/RAII ownership (the 730 `CPLUS_NULLABLE` annotations are only annotations, not lifetime safety); use `defer` for sockets. | tests/credis tests (protocol, strings_keys, collections, expiry, persistence, pubsub, server); RESP protocol and persistence regression |
| `csqlite` | PARTIAL | L (6–10) | Convert the custom `AstArena` struct to `stdlib_arena` behind an RAII class with `drop()`, and remove explicit `Buf.drop()` calls in favour of scope RAII.; Migrate page/key/value ownership (205 malloc/free sites) to RAII buffers and CTL `vector`/arena per query; keep the on-disk SQLite format and C API ABI intact. | tests/csqlite tests (SQL, transactions, constraints, concurrency, C API); SQLite file/C-API compatibility |
| `cdbstudio` | PARTIAL | M (3–5) | Wrap result rows/columns and query buffers in RAII classes; use an arena per query result and CTL `vector` for row sets.; Replace manual `realloc`/`free` arrays with CTL containers; use `defer` for connection/schema cleanup. | tests/cdbstudio/test_cdbstudio.py; query/import/export golden output |
| `cmemcached` | PARTIAL | S (1–2) | Wrap item/slab/connection buffers in RAII classes; allocate request-local data from an arena; use CTL `vector` for tables.; Replace `malloc`/`calloc`/`realloc`/`free` item ownership with checked/RAII allocation and complete the 73 nullability annotations. | tests/cmemcached/test_cmemcached.py; memcached text protocol regression |
| `cplusdb` | YES | M (3–5) | Replace the 54 raw `malloc`/`realloc`/`free` sites with arena/CTL allocation and reduce the 147 explicit `.drop()` calls.; Add nullability annotations on optional document fields; keep git object output byte-identical. | tests/cplusdb/test_cplusdb.py; git object/ref output regression |
| `csql-parser` | YES | S (1–2) | Add a missing `drop()` to `SqlArena` (or wrap it in an RAII owner) to guarantee arena cleanup.; Replace `OutBuf` with CTL `string<arena>`; add nullability on nullable AST node pointers; keep golden output identical. | tests/csql-parser/test_csql_parser.py + golden files; parser golden output |

### Wave 1B — Shells & coreutils

- Projects: **7** — YES 5, PARTIAL 1, NO 1. Estimated full-wave effort: **25–42 engineer-days**.
- Suggested first batch: `csh` (222 manual frees, NO), `cbash` (297 raw frees, C-style drop helpers), then `ccoreutils` and `cawk`; `cbison`/`cflex` are already RAII classes — only replace internal malloc/realloc; `cshell-parser` receives a CTL string/arena cleanup pass.
- Exit criteria: shell/POSIX differential tests and grammar/lexer golden outputs unchanged; long-pipeline leak tests clean. Priority: `csh`, `cbash`, `ccoreutils`.

| Project | Status | Effort | Current finding → migration target | Required tests |
| --- | --- | --- | --- | --- |
| `csh` | NO | L (6–10) | Start with RAII for command/buffer ownership and an arena per command; use CTL `vector`/`string` for argv/env.; Replace the 222 manual `free()` paths incrementally with `drop()`, use `defer` for fd cleanup, and add nullability; preserve POSIX shell behavior via differential tests. | tests/csh/test_csh.py + fixtures; POSIX shell differential tests |
| `cbash` | PARTIAL | L (6–10) | Convert the C-style `CbBuf_drop`/`CbFields_drop` ownership helpers into RAII classes with constructors and `drop()`.; Move per-command word/expansion arrays to CTL `vector<string<arena>>` with an arena reset per command; use `defer` for fd/process cleanup. | tests/cbash/test_cbash.py; shell differential tests (bash corpus) unchanged |
| `cawk` | YES | M (3–5) | Replace `BwBuf`/`BwReader`/`BwStrList` internal `malloc`/`realloc`/`free` with the checked allocator or CTL `vector`/`string<arena>`.; Keep the lexer/executor hot loops ABI-compatible and copy-free; re-run the differential suite after each swap. | tests/cawk/test_cawk.py + suite.py + differential.py; one-token/one-line memory stress test under ASan/leak |
| `cbison` | YES | M (3–5) | Replace manual `malloc`/`realloc` inside `CbBuf`/`CbIntVec` with the checked allocator or CTL containers.; Extend RAII to parser-owned tables/buckets and remove the explicit `.drop()` calls where scope-exit cleanup suffices. | tests/cbison/test_cbison.py; grammar corpus output bit-identical |
| `ccoreutils` | YES | M (3–5) | Replace the remaining raw `free()` calls and most of the 253 explicit `.drop()` calls with scope-based RAII.; Use `defer` for directory/file descriptors and add `CPLUS_NULLABLE` to optional path/argument fields. | tests/ccoreutils/test_ccoreutils.py; POSIX differential checks for all 30 utilities |
| `cflex` | YES | M (3–5) | Replace `CfBuf`/`CfIntVec` internal `malloc`/`realloc` with the checked allocator or CTL containers.; Remove explicit `.drop()` calls where scope RAII applies; add nullability annotations on optional token state. | tests/cflex/test_cflex.py; generated scanner output bit-identical |
| `cshell-parser` | YES | S (1–2) | Convert `OutBuf` to CTL `string<arena>` or an RAII class; add nullability on `Slice` pointers (nullable when `len == 0`).; Keep arena lifetime explicit; add drop/reset tests for parse/free cycles. | tests/cshell-parser/test_cshell_parser.py + golden files; lexer/parser golden output |

### Wave 1C — Networking

- Projects: **11** — YES 3, PARTIAL 4, NO 4. Estimated full-wave effort: **27–46 engineer-days**.
- Suggested first batch: `cnginx` (NO), `chaproxy` (NO), `ccurl`, `cpostman`, `cssh`. Then `ckafka`, `cwget`, `cprometheus`, and the already-modern `cwireshark`/`rivet-actors`/`stillroom-backend` cleanup (scope-based drops, no explicit `_drop()`).
- Exit criteria: HTTP/SSH/Kafka protocol tests unchanged; failure paths leak-free; throughput/latency benchmark within 5%.

| Project | Status | Effort | Current finding → migration target | Required tests |
| --- | --- | --- | --- | --- |
| `chaproxy` | NO | M (3–5) | Wrap connection/upstream/health buffers in RAII classes with `drop()`; use CTL `vector<Conn, arena>` for peer sets.; Use the checked allocator and `defer` for socket cleanup; add nullability annotations on optional endpoints. | tests/chaproxy tests (CLI, failover, health, HTTP, TCP); failover behavior regression |
| `ckafka` | NO | M (3–5) | Introduce RAII for protocol buffers and connection state; use CTL `vector`/`string<arena>` for topic and message batches.; Use `defer` for socket cleanup and nullability annotations; keep wire framing byte-exact. | tests/ckafka/test_ckafka.py; protocol framing regression |
| `cnginx` | NO | M (3–5) | Introduce a per-request arena for request/upstream data and RAII classes for buffers; use CTL containers for routing/config tables.; Replace manual `malloc`/`strdup`/`free` ownership with checked/RAII allocation; add `defer` for sockets and nullable annotations; preserve HTTP behavior and benchmark throughput. | tests/cnginx/test_cnginx.py; HTTP/proxy behavior regression |
| `cwget` | NO | S (1–2) | Wrap URL/header/body buffers in RAII classes; use CTL `string<arena>` for response bodies; `defer` socket cleanup; nullable annotations on optional headers. | tests/cwget/test_cwget.py + range_server; HTTP range/resume regression |
| `ccurl` | PARTIAL | M (3–5) | Wrap `CURL*`/header lists/response buffers in RAII classes with `drop()` instead of scattered frees.; Use CTL `string<arena>` for URLs/headers and `defer` for early-return curl cleanup. | tests/ccurl/test_ccurl.py + local http_test_server; HTTP edge-case outputs unchanged |
| `cpostman` | PARTIAL | M (3–5) | Wrap HTTP client/response buffers and header tables in RAII classes; use CTL `vector`/`string<arena>` per request.; Use `defer` for curl/SDL cleanup and replace 78 calloc/malloc/free sites with the checked allocator; extend the 46 nullability annotations. | tests/cpostman/test_cpostman.py; request/collection golden tests |
| `cprometheus` | PARTIAL | M (3–5) | Wrap scrape/parse buffers and label sets in RAII classes with `drop()`; use an arena per scrape and CTL containers for metrics.; Use the checked allocator consistently, `defer` for HTTP cleanup, and complete the nullability contracts. | tests/cprometheus/test_cprometheus.py; metrics/PromQL output regression |
| `cssh` | PARTIAL | M (3–5) | Wrap crypto/SSH channel buffers and key material in RAII classes with `drop()`; use an arena per session.; Use `defer` for fd/socket cleanup and complete the 37 nullability annotations. | tests/cssh/test_cssh.py + ssh_test_server; SSH handshake/channel regression |
| `cwireshark` | YES | M (3–5) | Make resource-struct cleanup scope-based: replace the 21 explicit `_drop()` calls with `defer`/RAII and verify no double drops.; Move `PacketList` storage to CTL `vector<Packet, arena>`; add nullability on optional headers; replace remaining malloc with checked allocation. | tests/cwireshark/test_cwireshark.py + pcapgen; pcap parse/filter regression |
| `rivet-actors` | YES | S (1–2) | Replace remaining manual buffer handling with arena/CTL; ensure `Mailbox` drops automatically; add nullability annotations. | tests/rivet-actors/test_rivet_actors.py; actor messaging regression |
| `stillroom-backend` | YES | S (1–2) | Replace remaining raw allocation with arena/CTL; remove explicit `.drop()` calls where scope RAII applies; add nullability on request fields. | tests/stillroom-backend/test_stillroom.py; HTTP API regression |

### Wave 1D — Developer tools

- Projects: **24** — YES 10, PARTIAL 10, NO 4. Estimated full-wave effort: **55–95 engineer-days**.
- Suggested first batch: `ccplus` (L), `cgit` (NO), `cedit` (NO), `cgdb`, `ctreesitter`, `cformat`, `cemacs`, `chtop`/`ctmux` (single-guard RAII extension).
- Lower priority within the wave: YES projects (`catatui`, `cdu`, `celf`, `cfd`, `cgrep`, `cjq`, `clsp`, `cpip`, `cpython`, `uq`) get no dedicated migration unless a feature is already being changed.

| Project | Status | Effort | Current finding → migration target | Required tests |
| --- | --- | --- | --- | --- |
| `cedit` | NO | M (3–5) | Replace the C-style `editor_drop`/`md_drop`/`cd_drop` helpers and manual cleanup with RAII classes.; Move text lines/markdown buffers to CTL `vector`/`string<arena>`; use `defer` for file/screen handles and add nullability annotations. | tests/cedit/test_cedit.py + fixtures; edit/save golden output |
| `cgit` | NO | M (3–5) | Introduce RAII classes for object/pack/ref buffers; use CTL `vector`/`string<arena>` for object and ref lists.; Ensure temp files and descriptors clean up with `defer`; add nullability annotations; keep on-disk git formats byte-exact. | tests/cgit/test_cli_basics.py, test_core.py, test_history.py, test_interop.py, test_transport.py; git interop byte checks |
| `cplus-anything` | NO | S (1–2) | Use an RAII class for the output/string builder and CTL `string<arena>` for generated text; add `defer` for file cleanup and nullable annotations for optional flags. | tests/cplus-anything/test_cplus_anything.py; translation golden outputs |
| `ctools` | NO | S (1–2) | Use RAII classes and CTL strings for the tool dispatcher; add `defer` for output cleanup and `CPLUS_NULLABLE` on optional arguments. | tests/ctools/test_ctools.py + differential/suite; tool output regression |
| `ccplus` | PARTIAL | L (6–10) | Add a real constructor and `drop()` to `StrBuf`; replace `init()`/`free_all()` call sites and rely on RAII.; Replace `TokVec` and token/AST buffers with CTL `vector` or a per-compilation arena; use `defer` for temp-file cleanup. | tests/ccplus/test_ccplus.py + corpus + negative cases; self-host/emit-C output unchanged |
| `cemacs` | PARTIAL | M (3–5) | Wrap buffer/document/text storage in RAII classes; use CTL `string`/`vector` per buffer and an arena for command parsing.; Replace manual `free()` cleanup with `drop()`; use `defer` for file cleanup; extend the 9 `CPLUS_NULLABLE` annotations. | tests/cemacs/test_cemacs.py + golden files; keystroke/edit regression outputs |
| `cformat` | PARTIAL | M (3–5) | Wrap token/buffer vectors in RAII classes; use CTL `vector`/`string<arena>` per format pass.; Replace manual `realloc`/`free` paths with `drop()`; use `defer` for file cleanup and complete the 19 nullability annotations. | tests/cformat/test_cformat.py + golden files; formatted-source golden output |
| `cgdb` | PARTIAL | M (3–5) | Wrap parsed JSON/command/debugger state in RAII classes with `drop()`; keep the checked allocator for dynamic buffers.; Use `defer` for cleanup paths and CTL containers where practical; finish the nullability contracts. | tests/cgdb/test_cgdb.py; debugger command protocol regression |
| `cgimp` | PARTIAL | M (3–5) | Wrap image/layer/selection buffers in RAII classes with `drop()` and arena-backed pixel data per operation.; Replace `malloc`/`calloc`/`free` paths with the checked allocator; use `defer` for SDL surfaces and complete the 81 nullability annotations. | tests/cgimp/test_cgimp.py + pnglib; PNG round-trip golden output |
| `crsync` | PARTIAL | M (3–5) | Wrap directory-entry arrays and checksum buffers in RAII classes/CTL `vector`; keep rsync wire semantics.; Replace manual free paths with `drop`/`defer`, extend the 27 nullability annotations, and benchmark transfer speed. | tests/crsync/test_crsync.py; rsync interop/transfer regression |
| `ctreesitter` | PARTIAL | M (3–5) | Wrap tree/node/query buffers in RAII classes with `drop()`; allocate parse data from an arena and use CTL `vector` for node lists.; Replace 133 malloc/free sites with the checked allocator, use `defer` for file reads, and extend the 32 nullability annotations. | tests/ctreesitter tests (CLI, incremental, queries); parse/query golden outputs |
| `cvi` | PARTIAL | M (3–5) | Wrap editor buffer/line storage in RAII classes and CTL `vector`/`string<arena>`; remove manual free paths.; Extend the 35 nullability annotations over optional positions; use `defer` for screen/file cleanup. | tests/cvi/test_cvi.py; editor golden tests |
| `chtop` | PARTIAL | S (1–2) | Extend the `TermGuard` RAII pattern to proc/stat buffers and file descriptors; remove the explicit `.drop()` call.; Move snapshot lists to CTL `vector`/`string<arena>`, use `defer`, and complete nullability annotations. | tests/chtop/test_chtop.py; snapshot output regression |
| `ctmux` | PARTIAL | S (1–2) | Extend the `TermGuard` RAII pattern to pane/session buffers and pty descriptors; remove the explicit `.drop()` call.; Move pane lists/output buffers to CTL/checked allocation; use `defer` and add nullability annotations. | tests/ctmux/test_ctmux.py; terminal multiplexing regression |
| `clsp` | YES | M (3–5) | Replace the custom `Arena`/`Buf` internals with `stdlib_arena`/`stdlib_datastack` or the checked allocator.; Remove explicit `.drop()` calls where scope RAII applies and add nullability on optional JSON/LSP fields. | tests/clsp/test_clsp.py; LSP request/response golden tests |
| `cpip` | YES | M (3–5) | Replace the remaining manual `malloc`/`free` paths in zip/index/metadata handling with CTL/arena allocations.; Remove explicit `.drop()` calls where scope RAII applies; add nullability annotations; keep allocation policy tags matched to the arena. | tests/cpip/test_cpip.py; pip wheel/install differential checks |
| `cpython` | YES | M (3–5) | Replace remaining manual allocation in the interpreter with CTL/arena; ensure `AstArena` cleanup is automatic via `drop()`.; Add nullability annotations on optional AST/value nodes; keep interpreter output and benchmarks unchanged. | tests/cpython/test_cpython.py + corpus; Python-compat corpus regression |
| `uq` | YES | M (3–5) | Replace `Buf`'s explicit `.drop()` with scope RAII; keep the datastack policy explicit; extend the 71 nullability annotations. | tests/uq/test_uq.py + test_fidelity.py; query fidelity regression |
| `catatui` | YES | S (1–2) | Extend the existing `vector<Cell, arena>` / `string<arena>` use beyond `Buffer`/`Out` to the remaining manually grown lists.; Remove explicit `.drop()` calls where scope-exit RAII already runs; prove terminal restore on every error path. | tests/catatui/test_catatui.py (regression); render/restore test for TermGuard on error paths |
| `cdu` | YES | S (1–2) | Convert the checked-allocator `StrVec`/`SizeVec`/`ByteBuf` helpers to CTL containers where ownership permits.; Remove explicit `.drop()` calls where scope RAII applies and add `CPLUS_NULLABLE` to optional options. | tests/cdu/test_cdu.py; disk-tree golden output |
| `celf` | YES | S (1–2) | Replace checked-allocator/manual `free()` paths in the loader/writer with RAII buffers and CTL `vector<..., arena>`.; Move the 24 explicit `.drop()` calls to scope RAII where safe; complete `CPLUS_NULLABLE` on optional ELF tables. | tests/celf/test_celf.py + fixtures; ELF parse/rewrite byte-identical outputs |
| `cfd` | YES | S (1–2) | Convert `StrVec`/`SizeVec`/`ByteBuf` to CTL `vector`/`string<arena>`; remove explicit `.drop()` where scope RAII applies.; Add `defer` for directory/file handles and `CPLUS_NULLABLE` on optional match options. | tests/cfd/test_cfd.py; find-like output golden checks |
| `cgrep` | YES | S (1–2) | Convert `GrowBuf`/`StrVec`/`FileData` to CTL `vector`/`string<arena>` and rely on RAII instead of 15 explicit `.drop()` calls.; Keep the hot matching loop allocation-free; add nullability on optional match pointers. | tests/cgrep/test_cgrep.py; grep output regression |
| `cjq` | YES | S (1–2) | Replace manual `malloc`/`free` internals of `BjBuf`/`BjStrVec`/`BjArena` with the checked allocator or CTL allocation policies.; Add nullability annotations on optional JSON nodes. | tests/cjq/test_cjq.py + suite.py + differential.py; jq differential outputs unchanged |

### Wave 2 — Desktop / apps

- Projects: **16** — YES 4, PARTIAL 11, NO 1. Estimated full-wave effort: **37–64 engineer-days**.
- Selective only: start with `fleam-ide` (383 annotations but manual ownership), `cgimp`, `cinkscape`, `cstudio`, `caudacity`, `cblender`, `cody`. Keep `cmc` and other YES projects on cleanup-only.
- Exit criteria: UI/document golden outputs unchanged; ASan/leak clean; no regressions in screenshot tests.

| Project | Status | Effort | Current finding → migration target | Required tests |
| --- | --- | --- | --- | --- |
| `cbrowser` | NO | S (1–2) | Introduce RAII wrappers around view/DOM/network buffers with `drop()`; use `string<arena>` for URLs and HTML text.; Use `defer` for GL/SDL resources and `CPLUS_NULLABLE` on optional DOM pointers. | tests/cbrowser/test_cbrowser.py; headless render/fetch test |
| `fleam-ide` | PARTIAL | L (6–10) | Introduce RAII classes for buffers, JSON and LSP/DAP responses; allocate per-request data from an arena and use CTL containers for parse/token data.; The 383 `CPLUS_NULLABLE` annotations do not provide lifetime safety; replace the 76 manual allocation sites with RAII and use `defer` for SDL cleanup. | tests/fleam-ide tests (core, debug, LSP, UI); IDE protocol/UI regression |
| `caudacity` | PARTIAL | M (3–5) | Wrap audio stream/recorder/track handles in RAII classes with `drop()` instead of the C-style `audio_free()`/`gui_handle_drop()` helpers.; Move sample buffers and effect lists to CTL `vector<..., arena>` / `string<arena>` or the checked allocator. | tests/caudacity/test_caudacity.py; wav import/export golden round-trip |
| `cblender` | PARTIAL | M (3–5) | Wrap scene/mesh/material buffers in RAII classes and arena-backed allocations instead of paired `malloc`/`free`.; Use `defer` for SDL/file/thread handles and CTL `vector` for object lists. | tests/cblender/test_cblender.py + golden outputs; blend/scene import-export byte checks |
| `cinkscape` | PARTIAL | M (3–5) | Wrap document/shape/node/edge buffers in RAII classes with `drop()`; use an arena per document and per undo operation.; Replace `realloc` arrays with CTL `vector`; use `defer` for SDL/temp resources and extend the 86 nullability annotations. | tests/cinkscape/test_cinkscape.py + pngutil; SVG/render golden outputs |
| `cobs` | PARTIAL | M (3–5) | Wrap audio/video ring buffers and SDL/FFmpeg handles in RAII classes; use CTL `vector`/arena for stream queues.; Replace manual `realloc`/`free` with the checked allocator; `defer` encoder teardown; extend the 39 nullability annotations. | tests/cobs tests (CLI, GUI, muxer, record, stream); recorded stream regression |
| `cstudio` | PARTIAL | M (3–5) | Wrap document/undo/asset buffers in RAII classes; use CTL `vector`/`string<arena>` for text and media storage.; Replace manual malloc/free with the checked allocator; `defer` SDL resources; extend the 56 nullability annotations. | tests/cstudio/test_cstudio.py; editing/save golden outputs |
| `cwriter` | PARTIAL | M (3–5) | Wrap paragraph/run/document storage in RAII classes; use CTL `vector`/`string<arena>` for text; replace remaining malloc/free.; Complete the 25 nullability annotations; use `defer` for file cleanup; keep golden outputs identical. | tests/cwriter/test_cwriter.py + golden files; document export golden output |
| `cody` | PARTIAL | M (3–5) | Done 2026-12-26: `CodyDocRef` + `SdlSession` RAII classes, nullability completed (183 sites), core split into `cody_engine.hp` and compiled to wasm. Left: move the document arrays to CTL `vector`/`string<arena>` (blocked on the wasm libc arena policy) and `defer` for file descriptors. | tests/cody/test_cody.py; tests/wasm/smoke.mjs; tests/wasm/cody_browser.mjs; UI/render golden outputs |
| `macos-launcher` | PARTIAL | S (1–2) | Wrap process/application handles in RAII classes; use the checked allocator, `defer` cleanup, and extend the five nullability annotations. | tests/macos-launcher/test_macos_launcher.py; launch/quit behavior regression |
| `sewing-pattern` | PARTIAL | S (1–2) | Replace the custom fixed-buffer arena struct with a scoped `stdlib_arena` policy (or document the fixed stack buffer as intentional), wrap cloth state in an RAII class, and complete nullability annotations. | tests/sewing-pattern/test_sewing_pattern.py; cloth selftest output |
| `theos-reader` | PARTIAL | S (1–2) | Wrap theme-tree/string buffers in RAII classes; use the checked allocator, `defer` file cleanup, and extend the five nullability annotations. | tests/theos-reader/test_theos_reader.py; theme view golden outputs |
| `cmc` | YES | M (3–5) | Convert archive/screen buffers to CTL `vector`/`string<arena>` and reduce the 32 explicit `.drop()` calls.; Use `defer` for tty/file cleanup and extend nullability annotations; keep terminal behavior identical. | tests/cmc/test_cmc.py + screenshots script; file-manager interaction regression |
| `macos-computer-use` | YES | S (1–2) | Replace the five remaining malloc/free sites with CTL/arena; ensure `ArenaBuffer`/`WindowList` rely on automatic `drop()`; complete nullability. | tests/macos-computer-use/test_macos_computer_use.py; window/accessibility behavior regression |
| `mu` | YES | S (1–2) | Replace the two manual malloc/free sites with CTL/arena; ensure `Socket`/`Ring` cleanup is automatic via `drop()`; add nullability annotations. | tests/mu/test_mu.py; SSE/HTTP client golden tests |
| `tic-tac-toe` | YES | S (1–2) | Move from explicit `ui.drop()` and manual buffers to full scope RAII; add nullability on nullable board/AI pointers. | tests/tic-tac-toe/test_tic_tac_toe.py; gameplay/selftest regression |

### Wave 3 — Games

- Projects: **7** — YES 6, PARTIAL 1, NO 0. Estimated full-wave effort: **9–17 engineer-days**.
- Games are already mostly YES via shared `Framebuffer`/`Stage` RAII and game classes. Do the small cleanup items (use `Framebuffer` ctor/drop instead of `fb_init`/`fb_free`, auto-drop instead of explicit `.drop()`), and add missing headless tests (maze-3d, retro-maze-3d, snake have no `tests/<project>` suite). `doom-cplus` is the only PARTIAL game: wrap its engine/SDL ownership.

| Project | Status | Effort | Current finding → migration target | Required tests |
| --- | --- | --- | --- | --- |
| `doom-cplus` | PARTIAL | M (3–5) | Wrap engine allocations and SDL surfaces in RAII classes; use CTL `vector`/arena for level data; extend the four nullability annotations. | tests/doom-cplus/test_doom_cplus.py; headless frame/engine regression |
| `formula-cplus` | YES | S (1–2) | Rely on automatic `drop()` instead of explicit `world.drop()`/`scratch.drop()` calls; replace remaining malloc/free with CTL/arena; annotate optional audio/SDL handles. | tests/formula-cplus/test_formula.py; headless physics/render regression |
| `last-drop` | YES | S (1–2) | Make `Game`/`Framebuffer` cleanup automatic instead of explicit `drop()`; replace remaining manual malloc/free with the checked allocator/CTL; complete the four nullability annotations. | tests/last-drop/test_last_drop.py; headless gameplay/render regression |
| `maze-3d` | YES | S (1–2) | Use the `Framebuffer` constructor/`drop()` instead of `fb_init`/`fb_free`; rely on `Stage` RAII; add nullability checks on SDL pointers. | add tests/maze-3d/test_maze_3d.py (currently missing); headless selftest/frame regression |
| `pacman` | YES | S (1–2) | Use `Framebuffer` RAII; rely on `Stage` drop rather than explicit calls; extend nullability to SDL/audio pointers. | tests/pacman/test_pacman.py; headless gameplay regression |
| `retro-maze-3d` | YES | S (1–2) | Use the `Framebuffer` constructor/`drop()` instead of `fb_init`/`fb_free`; rely on `Stage` RAII; add nullability annotations. | add tests/retro-maze-3d/test_retro_maze_3d.py (currently missing); headless frame regression |
| `snake` | YES | S (1–2) | Use the `Framebuffer` constructor/`drop()`; rely on `Stage` RAII; add nullability annotations. | add tests/snake/test_snake.py (currently missing); headless gameplay regression |

## 4. Validation gate for every migration PR

1. **Build:** release build with the project's `build.sh` (`c+ build ... --release`) succeeds, plus a sanitized build using `--sanitize=address,undefined` (and `leak` where supported).
2. **Behavior:** every existing `tests/<project>/test_*.py` passes; keep golden/differential outputs byte-identical unless a documented behavior change is approved (none planned).
3. **ABI/format:** `csqlite` C API test and any file/wire format tests pass; no C-ABI struct or signature change without a compatibility wrapper.
4. **Memory:** ASan/leak run covers normal and failure paths of the migrated ownership boundary; no double-drop or leak.
5. **Performance:** run `benchmarks/<project>/bench.py` before and after; report "slower" if C+ trails the baseline, and do not accept more than 5% regression without explicit approval.
6. **Scope:** one ownership family or project per PR; no unrelated refactor, no pure token-chasing changes.

## 5. Do-not-do list

- Do **not** rewrite all 12 NO or 32 PARTIAL projects in one batch; the 30 YES projects already satisfy the modern-C+ showcase requirement.
- Do **not** replace every `malloc` with CTL/arena blindly: hot loops and fixed-size/low-level layouts stay C-compatible when allocation is not on the heap.
- Do **not** migrate annotations-only projects outside the priority waves merely to change PARTIAL → YES.
- Do **not** mix the 0.3.3 → 0.4.0 compiler upgrade into migration PRs; verify the pinned compiler first.
- Do **not** hide ownership transfer behind globals (e.g. an arena pointer in a static global); keep the lifetime owner explicit and testable.

## 6. Effort overview

| Wave | Projects | Estimated range (engineer-days, full wave) |
| --- | ---: | --- |
| Wave 1A — Databases | 9 | 35–59 |
| Wave 1B — Shells & coreutils | 7 | 25–42 |
| Wave 1C — Networking | 11 | 27–46 |
| Wave 1D — Developer tools | 24 | 55–95 |
| Wave 2 — Desktop / apps | 16 | 37–64 |
| Wave 3 — Games | 7 | 9–17 |

Total estimated range for migrating every project in all waves: **188–323 engineer-days**. This is the cost of full adoption; the recommended first batch in Waves 1A–1D is a fraction of it and should be scheduled before desktop/game cleanup.

## 7. Tracking

- Start with one issue per priority project, linked to its PR; track the three deliverables in this repo (`docs/MODERN_CPLUS_AUDIT.md`, `MODERN_CPLUS_INVENTORY.json`, `MODERN_CPLUS_MIGRATION_PLAN.md`).
- Re-run the static audit after each wave and update the inventory status/evidence; expect the YES count to rise only where a project was actually migrated.
