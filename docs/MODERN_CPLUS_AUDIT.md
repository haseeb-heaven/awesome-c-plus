# Modern C+ Adoption Audit — awesome-c-plus

- **Repository:** `haseeb-heaven/awesome-c-plus` (branch `develop`, audited commit `331799eb86ae1f81e3d7bd93d1accd1891094fad`)
- **Date:** 2026-12-26
- **Scope:** all **74 projects** (67 apps + 7 games)
- **Companion files:** `docs/MODERN_CPLUS_INVENTORY.json` (machine-readable per-project evidence), `docs/MODERN_CPLUS_MIGRATION_PLAN.md` (prioritised migration plan)

## 1. Toolchain and version discrepancy (verified)

Installed compiler (used for this audit):

```text
$ export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
$ c+ --version
C+ 0.3.3-alpha
Language: C+ (C with memory safety, deterministic RAII, lightweight classes)
Backend: host Clang/LLVM
```

Evidence in the showcase repository pins **v0.3.3-alpha**:

- `README.md:4` — badge `C+ v0.3.3-alpha`; `README.md:28`, `README.md:258`, `README.md:342` state the release build uses C+ v0.3.3-alpha.
- `docs/BUILDING.md:4`, `docs/BUILDING.md:38` — `c+ --version   # C+ 0.3.3-alpha`; `docs/ROADMAP.md:3` — benchmarks measured on C+ 0.3.3-alpha.
- Each project `build.sh` checks for `c+ 0.3.3-alpha` (e.g. `apps/cflex/build.sh:14`, `apps/ctreesitter/build.sh:13`, `apps/ccoreutils/build.sh:13`).

Upstream `haseeb-heaven/c-plus` is on a newer version:

- `README.md` (default branch, fetched 2026-12-26): line 35 “C+ 0.4.0-alpha is an experimental compiler/SDK milestone”; line 56 “New alpha release (`v0.4.0-alpha`)”; line 68 “`c+ --version   # C+ 0.4.0-alpha`”.
- `CHANGELOG.md:3–5` documents the `v0.4.0-alpha` release and the interface-level additions; GitHub release list shows `v0.4.0-alpha` published `2026-12-25T18:20:36Z` (after `v0.3.3-alpha` published `2026-12-23T12:03:13Z`).

**Verdict:** the discrepancy is real. The showcase sources, docs, and build scripts target **0.3.3-alpha**, and the installed SDK reports **0.3.3-alpha**. Upstream main and the latest release are **0.4.0-alpha**. Until the SDK and repo docs are upgraded together (and the build scripts updated), all 74 projects should be treated as compiled/tested against 0.3.3-alpha.

## 2. Scope and method

- Inspected **355 distinct `.cp` / `.hp` files** (330,934 lines) across the 74 project folders, following quoted `#include` chains into repo-shared headers (for example `games/common/fb.hp` and `games/common/stage.hp`) and reading the included SDK headers (`stdlib/arena.hp`, `stdlib/error.hp`, `stdlib/ctl/*.hp`, `cplus/cplus.h`) to understand the ownership APIs.
- Comments and string literals were stripped before every match, so comments, README claims, generated text, sample programs (`samples/`, `examples/`), wasm alternates and vendored code are not counted as evidence.
- Every project was classified from its `.cp` sources and project `.hp` headers. Evidence is recorded as `path:line` in `MODERN_CPLUS_INVENTORY.json` and summarised here.

### Status rubric

| Status | Definition |
| --- | --- |
| **YES** | Modern C+ ownership/lifetime or container mechanism is substantive and used as the implementation style: RAII classes with constructor + `drop()`, `resource struct` + `_drop()`, CTL containers, or `stdlib` arena/datastack allocation across core modules. |
| **PARTIAL** | At least one modern construct is present but limited (e.g. `CPLUS_NULLABLE` annotations, checked allocator only, a lone RAII guard/class, or a small helper class) while ownership remains predominantly manual C. |
| **NO** | No modern C+ construct found; plain C-compatible code compiled by the C+ compiler. |

### Result

- **YES: 30 / 74** — modern ownership/container constructs are the implementation style.
- **PARTIAL: 32 / 74** — modern annotations/checked allocator/one-off RAII, but still predominantly C-style ownership.
- **NO: 12 / 74** — plain C-compatible code with no modern constructs.
- Predominantly C-style (PARTIAL + NO): **44 / 74**. This matches the preliminary split of 30 modern vs 44 predominantly C-style, but the audit separates partial adoption from pure C.

### Feature totals

| Feature | Projects with at least one site |
| --- | ---: |
| class / constructor / drop() (RAII classes) | 34 |
| `resource struct` + `_drop()` | 1 |
| CTL containers (`vector`/`array`/`string`/`map`/`set` with policy) | 9 |
| `stdlib_arena_*` or `arena<>` | 7 |
| `stdlib_datastack_*` | 2 |
| nullability annotations (`CPLUS_NULLABLE` etc.) | 42 |
| checked allocator (`stdlib_alloc` / `stdlib_release`) | 11 |
| `defer` | 0 |
| `try` / `catch` | 0 |
| raw `malloc`/`calloc`/`realloc`/`free`/`strdup` present | 55 |

Raw allocation calls in scope: **3,119** across the audited files. No project uses `defer`, `try`/`catch`, or a memory pool (`mempool_*`). There are no bounds annotations in project sources (`CPLUS_BOUNDS`/`__cplus_bounds` do not appear).

### Wave summary

| Wave | Projects | YES | PARTIAL | NO |
| --- | ---: | ---: | ---: | ---: |
| Wave 1A — Databases | 9 | 2 | 5 | 2 |
| Wave 1B — Shells & coreutils | 7 | 5 | 1 | 1 |
| Wave 1C — Networking | 11 | 3 | 4 | 4 |
| Wave 1D — Developer tools | 24 | 10 | 10 | 4 |
| Wave 2 — Desktop / apps | 16 | 4 | 11 | 1 |
| Wave 3 — Games | 7 | 6 | 1 | 0 |

## 3. Full project matrix

| Project | Wave | Status | Files | LOC | Classes | CTL | Arena/DS | Nullable | Checked alloc | Raw alloc | Effort |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `catatui` | 1D-devtools | **YES** | 1 | 5822 | 4 | 2 | 0 | 0 | 0 | 0 | S |
| `caudacity` | 2-apps | **PARTIAL** | 6 | 4914 | 0 | 0 | 0 | 7 | 0 | 28 | M |
| `cawk` | 1B-shells | **YES** | 6 | 3878 | 8 | 0 | 0 | 0 | 0 | 29 | M |
| `cbash` | 1B-shells | **PARTIAL** | 8 | 12298 | 0 | 0 | 0 | 8 | 0 | 297 | L |
| `cbison` | 1B-shells | **YES** | 5 | 2976 | 3 | 0 | 0 | 0 | 0 | 63 | M |
| `cblender` | 2-apps | **PARTIAL** | 9 | 6276 | 0 | 0 | 0 | 10 | 0 | 117 | M |
| `cbrowser` | 2-apps | **NO** | 1 | 795 | 0 | 0 | 0 | 0 | 0 | 9 | S |
| `ccoreutils` | 1B-shells | **YES** | 9 | 7726 | 9 | 0 | 0 | 0 | 81 | 8 | M |
| `ccplus` | 1D-devtools | **PARTIAL** | 10 | 9009 | 1 | 0 | 0 | 0 | 3 | 0 | L |
| `ccurl` | 1C-networking | **PARTIAL** | 4 | 3901 | 0 | 0 | 0 | 29 | 0 | 47 | M |
| `cdbstudio` | 1A-databases | **PARTIAL** | 3 | 3733 | 0 | 0 | 0 | 32 | 0 | 73 | M |
| `cdu` | 1D-devtools | **YES** | 2 | 2061 | 8 | 0 | 0 | 0 | 23 | 0 | S |
| `cduck` | 1A-databases | **NO** | 15 | 8918 | 0 | 0 | 0 | 0 | 0 | 17 | M |
| `cedit` | 1D-devtools | **NO** | 4 | 5295 | 0 | 0 | 0 | 0 | 0 | 19 | M |
| `celf` | 1D-devtools | **YES** | 4 | 3533 | 7 | 0 | 0 | 34 | 26 | 0 | S |
| `cemacs` | 1D-devtools | **PARTIAL** | 8 | 7146 | 0 | 0 | 0 | 9 | 0 | 37 | M |
| `cfd` | 1D-devtools | **YES** | 2 | 1635 | 7 | 0 | 0 | 0 | 16 | 0 | S |
| `cflex` | 1B-shells | **YES** | 5 | 3671 | 2 | 0 | 0 | 0 | 0 | 92 | M |
| `cformat` | 1D-devtools | **PARTIAL** | 6 | 3606 | 0 | 0 | 0 | 19 | 0 | 55 | M |
| `cgdb` | 1D-devtools | **PARTIAL** | 3 | 4409 | 0 | 0 | 0 | 20 | 39 | 0 | M |
| `cgimp` | 1D-devtools | **PARTIAL** | 7 | 5620 | 0 | 0 | 0 | 81 | 0 | 66 | M |
| `cgit` | 1D-devtools | **NO** | 16 | 9424 | 0 | 0 | 0 | 0 | 0 | 3 | M |
| `cgrep` | 1D-devtools | **YES** | 2 | 2724 | 11 | 0 | 0 | 3 | 14 | 7 | S |
| `chaproxy` | 1C-networking | **NO** | 6 | 5332 | 0 | 0 | 0 | 0 | 0 | 29 | M |
| `chtop` | 1D-devtools | **PARTIAL** | 1 | 2649 | 1 | 0 | 0 | 1 | 13 | 0 | S |
| `cinkscape` | 2-apps | **PARTIAL** | 9 | 5517 | 0 | 0 | 0 | 86 | 0 | 88 | M |
| `cjq` | 1D-devtools | **YES** | 4 | 2845 | 4 | 0 | 0 | 0 | 0 | 6 | S |
| `ckafka` | 1C-networking | **NO** | 1 | 3220 | 0 | 0 | 0 | 0 | 0 | 6 | M |
| `cleveldb` | 1A-databases | **PARTIAL** | 6 | 6405 | 0 | 0 | 0 | 37 | 0 | 179 | L |
| `clsp` | 1D-devtools | **YES** | 7 | 4973 | 2 | 0 | 0 | 0 | 0 | 58 | M |
| `cmc` | 2-apps | **YES** | 9 | 7561 | 4 | 0 | 0 | 10 | 29 | 0 | M |
| `cmemcached` | 1A-databases | **PARTIAL** | 1 | 2137 | 0 | 0 | 0 | 73 | 0 | 29 | S |
| `cnginx` | 1C-networking | **NO** | 1 | 3660 | 0 | 0 | 0 | 0 | 0 | 54 | M |
| `cobs` | 2-apps | **PARTIAL** | 8 | 4844 | 0 | 0 | 0 | 39 | 0 | 49 | M |
| `cpg` | 1A-databases | **NO** | 7 | 9370 | 0 | 0 | 0 | 0 | 0 | 155 | L |
| `cpip` | 1D-devtools | **YES** | 1 | 4649 | 4 | 3 | 9 | 30 | 0 | 0 | M |
| `cplus-anything` | 1D-devtools | **NO** | 1 | 1161 | 0 | 0 | 0 | 0 | 0 | 15 | S |
| `cplusdb` | 1A-databases | **YES** | 1 | 3842 | 1 | 117 | 3 | 0 | 0 | 54 | M |
| `cpostman` | 1C-networking | **PARTIAL** | 1 | 4157 | 0 | 0 | 0 | 46 | 0 | 78 | M |
| `cprometheus` | 1C-networking | **PARTIAL** | 1 | 4255 | 0 | 0 | 0 | 33 | 41 | 0 | M |
| `cpython` | 1D-devtools | **YES** | 1 | 2808 | 1 | 18 | 4 | 0 | 0 | 0 | M |
| `credis` | 1A-databases | **PARTIAL** | 1 | 7437 | 0 | 0 | 0 | 730 | 0 | 178 | L |
| `crsync` | 1D-devtools | **PARTIAL** | 6 | 3757 | 0 | 0 | 0 | 27 | 0 | 156 | M |
| `csh` | 1B-shells | **NO** | 9 | 7870 | 0 | 0 | 0 | 0 | 0 | 222 | L |
| `cshell-parser` | 1B-shells | **YES** | 6 | 3464 | 1 | 0 | 4 | 0 | 0 | 0 | S |
| `csql-parser` | 1A-databases | **YES** | 6 | 4887 | 1 | 0 | 3 | 0 | 0 | 0 | S |
| `csqlite` | 1A-databases | **PARTIAL** | 7 | 9611 | 1 | 0 | 0 | 6 | 0 | 205 | L |
| `cssh` | 1C-networking | **PARTIAL** | 10 | 5316 | 0 | 0 | 0 | 37 | 0 | 37 | M |
| `cstudio` | 2-apps | **PARTIAL** | 4 | 4883 | 0 | 0 | 0 | 56 | 0 | 94 | M |
| `ctmux` | 1D-devtools | **PARTIAL** | 1 | 4418 | 1 | 0 | 0 | 3 | 31 | 0 | S |
| `ctools` | 1D-devtools | **NO** | 2 | 947 | 0 | 0 | 0 | 0 | 0 | 0 | S |
| `ctreesitter` | 1D-devtools | **PARTIAL** | 8 | 5728 | 0 | 0 | 0 | 32 | 0 | 133 | M |
| `cvi` | 1D-devtools | **PARTIAL** | 8 | 7455 | 0 | 0 | 0 | 35 | 0 | 38 | M |
| `cwget` | 1C-networking | **NO** | 11 | 3250 | 0 | 0 | 0 | 0 | 0 | 5 | S |
| `cwireshark` | 1C-networking | **YES** | 11 | 7511 | 1 | 0 | 0 | 0 | 0 | 31 | M |
| `cwriter` | 2-apps | **PARTIAL** | 6 | 6563 | 0 | 0 | 0 | 25 | 0 | 3 | M |
| `fleam-ide` | 2-apps | **PARTIAL** | 11 | 8176 | 0 | 0 | 0 | 383 | 0 | 76 | L |
| `macos-computer-use` | 2-apps | **YES** | 1 | 1512 | 2 | 23 | 6 | 3 | 0 | 5 | S |
| `macos-launcher` | 2-apps | **PARTIAL** | 1 | 777 | 0 | 0 | 0 | 5 | 0 | 6 | S |
| `mu` | 2-apps | **YES** | 2 | 1782 | 4 | 2 | 0 | 0 | 0 | 2 | S |
| `rivet-actors` | 1C-networking | **YES** | 1 | 2695 | 3 | 28 | 0 | 0 | 0 | 0 | S |
| `sewing-pattern` | 2-apps | **PARTIAL** | 1 | 954 | 0 | 0 | 0 | 3 | 0 | 2 | S |
| `cody` | 2-apps | **PARTIAL** | 5 | 7995 | 2 | 0 | 0 | 183 | 0 | 176 | M |
| `stillroom-backend` | 1C-networking | **YES** | 1 | 3709 | 4 | 1 | 6 | 2 | 0 | 0 | S |
| `theos-reader` | 2-apps | **PARTIAL** | 1 | 829 | 0 | 0 | 0 | 5 | 0 | 13 | S |
| `tic-tac-toe` | 2-apps | **YES** | 5 | 1866 | 3 | 0 | 0 | 12 | 0 | 6 | S |
| `uq` | 1D-devtools | **YES** | 1 | 7006 | 3 | 1 | 6 | 71 | 0 | 0 | M |
| `doom-cplus` | 3-games | **PARTIAL** | 2 | 2855 | 0 | 0 | 0 | 4 | 0 | 0 | M |
| `formula-cplus` | 3-games | **YES** | 13 | 5383 | 3 | 0 | 0 | 5 | 0 | 10 | S |
| `last-drop` | 3-games | **YES** | 3 | 3226 | 3 | 0 | 0 | 4 | 0 | 23 | S |
| `maze-3d` | 3-games | **YES** | 5 | 792 | 3 | 0 | 0 | 0 | 0 | 6 | S |
| `pacman` | 3-games | **YES** | 5 | 2836 | 3 | 0 | 0 | 3 | 0 | 15 | S |
| `retro-maze-3d` | 3-games | **YES** | 5 | 927 | 3 | 0 | 0 | 0 | 0 | 6 | S |
| `snake` | 3-games | **YES** | 5 | 757 | 3 | 0 | 0 | 0 | 0 | 6 | S |

## 4. Per-project findings

Evidence lines are in the current `develop` checkout. “Raw alloc” counts direct `malloc`/`calloc`/`realloc`/`free`/`strdup` calls; wrapper helpers (for example `xmalloc`, `CbBuf_drop`) are called out in notes where they explain a low direct count.

### `catatui` — **YES**

- **Path:** `apps/catatui` · **Wave:** Wave 1D — Developer tools · **LOC:** 5822 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/catatui/src/catatui.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (4 site(s))
  - `class Buffer` — apps/catatui/src/catatui.cp:301
  - `class Out` — apps/catatui/src/catatui.cp:374
  - `class Terminal` — apps/catatui/src/catatui.cp:2995
  - `class TermGuard` — apps/catatui/src/catatui.cp:3578
  - `Buffer()` constructor — apps/catatui/src/catatui.cp:306
  - `Out()` constructor — apps/catatui/src/catatui.cp:377
  - … plus 6 more in the JSON inventory
- **CTL containers** (2 site(s))
  - apps/catatui/src/catatui.cp:302 — `vector<Cell, arena> cells;`
  - apps/catatui/src/catatui.cp:375 — `string<arena> text;`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** RAII drop() is defined but also invoked explicitly at 20 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Extend the existing `vector<Cell, arena>` / `string<arena>` use beyond `Buffer`/`Out` to the remaining manually grown lists.
- Remove explicit `.drop()` calls where scope-exit RAII already runs; prove terminal restore on every error path.
- Annotate nullable input/terminal pointers with `CPLUS_NULLABLE`.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/catatui/test_catatui.py (regression)
- render/restore test for TermGuard on error paths
- ASan + leak build of the selftest

### `caudacity` — **PARTIAL**

- **Path:** `apps/caudacity` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 4914 · **Effort:** M (3–5 engineer-days)
- **Files inspected (6):** `apps/caudacity/src/dsp.hp`, `apps/caudacity/src/engine.hp`, `apps/caudacity/src/formats.hp`, `apps/caudacity/src/gui.hp`, `apps/caudacity/src/main.cp`, `apps/caudacity/src/script.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (7 site(s))
  - apps/caudacity/src/main.cp:149 — `static void check(TestCount *tc, int cond, const char *name, CPLUS_NULLABLE const char *detail) {`
  - apps/caudacity/src/main.cp:757 — `const char * CPLUS_NULLABLE out_path = NULL;`
  - apps/caudacity/src/main.cp:846 — `const char * CPLUS_NULLABLE out = NULL;`
  - apps/caudacity/src/main.cp:850 — `char * CPLUS_NULLABLE end = NULL;`
  - apps/caudacity/src/main.cp:964 — `const char * CPLUS_NULLABLE file = NULL;`

**Manual memory management findings:** 28 raw call-site(s) — calloc: 1, free: 19, malloc: 6, realloc: 2.
- malloc — apps/caudacity/src/dsp.hp:335 — `fresh = (float *)malloc((a->frames > 0 ? a->frames : 1) * (size_t)new_channels * sizeof(float));`
- calloc — apps/caudacity/src/dsp.hp:85 — `fresh = (float *)calloc(frames * (size_t)channels, sizeof(float));`
- realloc — apps/caudacity/src/dsp.hp:60 — `p = (float *)realloc(a->data, a->cap * (size_t)a->channels * sizeof(float));`
- free — apps/caudacity/src/dsp.hp:35 — `free(a->data);`

**Assessment:** Nullability annotations are present (7 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap audio stream/recorder/track handles in RAII classes with `drop()` instead of the C-style `audio_free()`/`gui_handle_drop()` helpers.
- Move sample buffers and effect lists to CTL `vector<..., arena>` / `string<arena>` or the checked allocator.
- Use `defer` for early-return cleanup of files and audio devices; complete `CPLUS_NULLABLE` coverage.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/caudacity/test_caudacity.py
- wav import/export golden round-trip
- ASan/leak run over selftest

### `cawk` — **YES**

- **Path:** `apps/cawk` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 3878 · **Effort:** M (3–5 engineer-days)
- **Files inspected (6):** `apps/cawk/src/cawk.cp`, `apps/cawk/src/cawk_base.hp`, `apps/cawk/src/cawk_exec.hp`, `apps/cawk/src/cawk_lex.hp`, `apps/cawk/src/cawk_parse.hp`, `apps/cawk/src/cawk_run.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (8 site(s))
  - `class BwStrList` — apps/cawk/src/cawk.cp:9
  - `class BwArena` — apps/cawk/src/cawk_base.hp:27
  - `class BwBuf` — apps/cawk/src/cawk_base.hp:81
  - `class BwOut` — apps/cawk/src/cawk_base.hp:138
  - `class BwReader` — apps/cawk/src/cawk_base.hp:189
  - `BwStrList()` constructor — apps/cawk/src/cawk.cp:14
  - … plus 7 more in the JSON inventory

**Manual memory management findings:** 29 raw call-site(s) — free: 24, malloc: 3, realloc: 2.
- malloc — apps/cawk/src/cawk_base.hp:53 — `BwChunk *nc = (BwChunk *)malloc(sizeof(BwChunk) + cap);`
- realloc — apps/cawk/src/cawk_base.hp:78 — `return (char *)realloc(old, n);`
- free — apps/cawk/src/cawk.cp:21 — `free(this->items);`

**Assessment:** drop() implementations are present with no explicit .drop() call sites; cleanup relies on compiler RAII. Core types are RAII classes, but 29 raw allocation calls remain inside/around them.

**Recommended migration:**
- Replace `BwBuf`/`BwReader`/`BwStrList` internal `malloc`/`realloc`/`free` with the checked allocator or CTL `vector`/`string<arena>`.
- Keep the lexer/executor hot loops ABI-compatible and copy-free; re-run the differential suite after each swap.
- Add `CPLUS_NULLABLE` to optional record/field pointers.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cawk/test_cawk.py + suite.py + differential.py
- one-token/one-line memory stress test under ASan/leak
- benchmark vs gawk within 5%

### `cbash` — **PARTIAL**

- **Path:** `apps/cbash` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 12298 · **Effort:** L (6–10 engineer-days)
- **Files inspected (8):** `apps/cbash/src/cb_arith.hp`, `apps/cbash/src/cb_ast.hp`, `apps/cbash/src/cb_builtins.hp`, `apps/cbash/src/cb_core.hp`, `apps/cbash/src/cb_exec.hp`, `apps/cbash/src/cb_expand.hp`, `apps/cbash/src/cb_line.hp`, `apps/cbash/src/cbash.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (8 site(s))
  - apps/cbash/src/cbash.cp:65 — `char * CPLUS_NULLABLE out = (char *)0;`
  - apps/cbash/src/cbash.cp:342 — `CbVar * CPLUS_NULLABLE hf = cb_find_var(sh, "HISTFILE");`
  - apps/cbash/src/cbash.cp:353 — `CbVar * CPLUS_NULLABLE hs = cb_find_var(sh, "HISTSIZE");`
  - apps/cbash/src/cbash.cp:364 — `char * CPLUS_NULLABLE hf = (char *)0;`
  - apps/cbash/src/cbash.cp:370 — `char * CPLUS_NULLABLE hs = (char *)0;`

**Manual memory management findings:** 297 raw call-site(s) — free: 295, malloc: 1, realloc: 1.
- malloc — apps/cbash/src/cb_core.hp:44 — `void *p = malloc(n == 0u ? 1u : n);`
- realloc — apps/cbash/src/cb_core.hp:51 — `void *np = realloc(p, n == 0u ? 1u : n);`
- free — apps/cbash/src/cb_arith.hp:115 — `free(v->value);`

**Assessment:** Nullability annotations are present (8 sites) but manual C ownership dominates. Many `free()` calls (295) against few direct allocations indicate allocation wrapper helpers — inspect and migrate those wrappers first.

**Recommended migration:**
- Convert the C-style `CbBuf_drop`/`CbFields_drop` ownership helpers into RAII classes with constructors and `drop()`.
- Move per-command word/expansion arrays to CTL `vector<string<arena>>` with an arena reset per command; use `defer` for fd/process cleanup.
- Migrate the remaining `free()` sites and extend the existing `CPLUS_NULLABLE` annotations.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cbash/test_cbash.py
- shell differential tests (bash corpus) unchanged
- ASan/leak run over long pipelines and error paths

### `cbison` — **YES**

- **Path:** `apps/cbison` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 2976 · **Effort:** M (3–5 engineer-days)
- **Files inspected (5):** `apps/cbison/src/cbison.cp`, `apps/cbison/src/cbison_core.hp`, `apps/cbison/src/cbison_gen.hp`, `apps/cbison/src/cbison_grammar.hp`, `apps/cbison/src/cbison_lalr.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class CbBuf` — apps/cbison/src/cbison_core.hp:63
  - `class CbIntVec` — apps/cbison/src/cbison_core.hp:145
  - `class CbHashSet` — apps/cbison/src/cbison_core.hp:209
  - `CbBuf()` constructor — apps/cbison/src/cbison_core.hp:68
  - `CbIntVec()` constructor — apps/cbison/src/cbison_core.hp:150
  - `CbHashSet()` constructor — apps/cbison/src/cbison_core.hp:214
  - … plus 4 more in the JSON inventory

**Manual memory management findings:** 63 raw call-site(s) — free: 61, malloc: 1, realloc: 1.
- malloc — apps/cbison/src/cbison_core.hp:13 — `void *p = malloc(n == 0u ? 1u : n);`
- realloc — apps/cbison/src/cbison_core.hp:22 — `void *p = realloc(old, n == 0u ? 1u : n);`
- free — apps/cbison/src/cbison.cp:399 — `free(text);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 14 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 63 raw allocation calls remain inside/around them.

**Recommended migration:**
- Replace manual `malloc`/`realloc` inside `CbBuf`/`CbIntVec` with the checked allocator or CTL containers.
- Extend RAII to parser-owned tables/buckets and remove the explicit `.drop()` calls where scope-exit cleanup suffices.
- Annotate optional rule/symbol pointers as nullable.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cbison/test_cbison.py
- grammar corpus output bit-identical
- ASan/leak run over conflicting grammars

### `cblender` — **PARTIAL**

- **Path:** `apps/cblender` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 6276 · **Effort:** M (3–5 engineer-days)
- **Files inspected (9):** `apps/cblender/src/cb_gui.hp`, `apps/cblender/src/cb_json.hp`, `apps/cblender/src/cb_math.hp`, `apps/cblender/src/cb_mesh.hp`, `apps/cblender/src/cb_render.hp`, `apps/cblender/src/cb_scene.hp`, `apps/cblender/src/cb_scene_io.hp`, `apps/cblender/src/cb_undo.hp`, `apps/cblender/src/main.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (10 site(s))
  - apps/cblender/src/cb_scene_io.hp:494 — `static inline char *cb_read_file(const char *path, CPLUS_NULLABLE size_t *len_out) {`
  - apps/cblender/src/main.cp:1395 — `CPLUS_NULLABLE const char *scene_path = NULL;`
  - apps/cblender/src/main.cp:1464 — `CPLUS_NULLABLE const char *scene_path = NULL;`
  - apps/cblender/src/main.cp:1465 — `CPLUS_NULLABLE const char *out_path = NULL;`
  - apps/cblender/src/main.cp:1552 — `CPLUS_NULLABLE const char *scene_path = NULL;`

**Manual memory management findings:** 117 raw call-site(s) — calloc: 7, free: 76, malloc: 27, realloc: 7.
- malloc — apps/cblender/src/cb_gui.hp:354 — `uint32_t *buf = (uint32_t *)malloc((size_t)pw * (size_t)ph * sizeof(uint32_t));`
- calloc — apps/cblender/src/cb_json.hp:67 — `JVal *v = (JVal *)calloc(1, sizeof(JVal));`
- realloc — apps/cblender/src/cb_json.hp:91 — `JVal **ni = (JVal **)realloc(v->items, (size_t)nc * sizeof(JVal *));`
- free — apps/cblender/src/cb_gui.hp:335 — `free(text);`

**Assessment:** Nullability annotations are present (10 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap scene/mesh/material buffers in RAII classes and arena-backed allocations instead of paired `malloc`/`free`.
- Use `defer` for SDL/file/thread handles and CTL `vector` for object lists.
- Extend `CPLUS_NULLABLE` to nullable scene nodes and buffers.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cblender/test_cblender.py + golden outputs
- blend/scene import-export byte checks
- ASan/leak run

### `cbrowser` — **NO**

- **Path:** `apps/cbrowser` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 795 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/cbrowser/src/main.cp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 9 raw call-site(s) — free: 6, malloc: 3.
- malloc — apps/cbrowser/src/main.cp:60 — `char *out = (char *)malloc(n);`
- free — apps/cbrowser/src/main.cp:340 — `free(buf);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Introduce RAII wrappers around view/DOM/network buffers with `drop()`; use `string<arena>` for URLs and HTML text.
- Use `defer` for GL/SDL resources and `CPLUS_NULLABLE` on optional DOM pointers.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cbrowser/test_cbrowser.py
- headless render/fetch test
- ASan/leak run

### `ccoreutils` — **YES**

- **Path:** `apps/ccoreutils` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 7726 · **Effort:** M (3–5 engineer-days)
- **Files inspected (9):** `apps/ccoreutils/src/ccoreutils.cp`, `apps/ccoreutils/src/core.hp`, `apps/ccoreutils/src/selftest.hp`, `apps/ccoreutils/src/ut_fs.hp`, `apps/ccoreutils/src/ut_fs2.hp`, `apps/ccoreutils/src/ut_meta.hp`, `apps/ccoreutils/src/ut_proc.hp`, `apps/ccoreutils/src/ut_text.hp`, `apps/ccoreutils/src/ut_text2.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (9 site(s))
  - `class StrVec` — apps/ccoreutils/src/core.hp:114
  - `class Buf` — apps/ccoreutils/src/core.hp:217
  - `class SizeVec` — apps/ccoreutils/src/core.hp:337
  - `class LsList` — apps/ccoreutils/src/ut_fs.hp:40
  - `class DuSeen` — apps/ccoreutils/src/ut_meta.hp:887
  - `drop()` definition — apps/ccoreutils/src/core.hp:207
  - … plus 4 more in the JSON inventory
- **Checked allocator (stdlib_alloc / stdlib_release)** (81 site(s))
  - apps/ccoreutils/src/core.hp:69 — `copy = (char *)stdlib_alloc(len + 1u);`
  - apps/ccoreutils/src/core.hp:83 — `copy = (char *)stdlib_alloc(len + 1u);`
  - apps/ccoreutils/src/core.hp:150 — `grown = stdlib_realloc(this->items, next * sizeof(char *));`
  - apps/ccoreutils/src/core.hp:162 — `copy = (char *)stdlib_alloc(len + 1u);`

**Manual memory management findings:** 8 raw call-site(s) — free: 8.
- free — apps/ccoreutils/src/ccoreutils.cp:103 — `free(cwd);`
- Checked-allocator sites: 81 (e.g. apps/ccoreutils/src/core.hp:69)

**Assessment:** RAII drop() is defined but also invoked explicitly at 253 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 8 raw allocation calls remain inside/around them.

**Recommended migration:**
- Replace the remaining raw `free()` calls and most of the 253 explicit `.drop()` calls with scope-based RAII.
- Use `defer` for directory/file descriptors and add `CPLUS_NULLABLE` to optional path/argument fields.
- Consider CTL `vector<string<arena>>` for argument/path lists.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ccoreutils/test_ccoreutils.py
- POSIX differential checks for all 30 utilities
- ASan/leak run across error paths

### `ccplus` — **PARTIAL**

- **Path:** `apps/ccplus` · **Wave:** Wave 1D — Developer tools · **LOC:** 9009 · **Effort:** L (6–10 engineer-days)
- **Files inspected (10):** `apps/ccplus/src/cc_ast.hp`, `apps/ccplus/src/cc_builtin.hp`, `apps/ccplus/src/cc_check.hp`, `apps/ccplus/src/cc_emit.hp`, `apps/ccplus/src/cc_lex.hp`, `apps/ccplus/src/cc_parse.hp`, `apps/ccplus/src/cc_pp.hp`, `apps/ccplus/src/cc_type.hp`, `apps/ccplus/src/cc_util.hp`, `apps/ccplus/src/ccplus.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class StrBuf` — apps/ccplus/src/cc_util.hp:83
- **Checked allocator (stdlib_alloc / stdlib_release)** (3 site(s))
  - apps/ccplus/src/cc_util.hp:22 — `p = stdlib_alloc(n == 0 ? 1 : n);`
  - apps/ccplus/src/cc_util.hp:28 — `q = stdlib_realloc(p, n == 0 ? 1 : n);`
  - apps/ccplus/src/cc_util.hp:151 — `stdlib_release(this->data);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 3 (e.g. apps/ccplus/src/cc_util.hp:22)

**Assessment:** Uses the checked allocator (3 sites) but no RAII/CTL lifetime layer. Modern class/RAII constructs exist but are small/peripheral relative to the C-style implementation.

**Recommended migration:**
- Add a real constructor and `drop()` to `StrBuf`; replace `init()`/`free_all()` call sites and rely on RAII.
- Replace `TokVec` and token/AST buffers with CTL `vector` or a per-compilation arena; use `defer` for temp-file cleanup.
- Add `CPLUS_NULLABLE` to optional AST/token pointers.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ccplus/test_ccplus.py + corpus + negative cases
- self-host/emit-C output unchanged
- ASan/leak run; compile-time benchmark

### `ccurl` — **PARTIAL**

- **Path:** `apps/ccurl` · **Wave:** Wave 1C — Networking · **LOC:** 3901 · **Effort:** M (3–5 engineer-days)
- **Files inspected (4):** `apps/ccurl/src/ccurl.cp`, `apps/ccurl/src/ccurl.hp`, `apps/ccurl/src/ccurl_lib.cp`, `apps/ccurl/src/libclient.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (29 site(s))
  - apps/ccurl/src/ccurl.cp:299 — `static char * CPLUS_NULLABLE urle(const unsigned char *in, size_t len) {`
  - apps/ccurl/src/ccurl.cp:318 — `unsigned char * CPLUS_NULLABLE data = NULL;`
  - apps/ccurl/src/ccurl.cp:338 — `char * CPLUS_NULLABLE encoded = NULL;`
  - apps/ccurl/src/ccurl.cp:339 — `unsigned char * CPLUS_NULLABLE file_data = NULL;`
  - apps/ccurl/src/ccurl.cp:382 — `char * CPLUS_NULLABLE end = NULL;`

**Manual memory management findings:** 47 raw call-site(s) — calloc: 4, free: 30, malloc: 8, realloc: 5.
- malloc — apps/ccurl/src/ccurl.cp:261 — `buf = (unsigned char *)malloc(cap);`
- calloc — apps/ccurl/src/ccurl.cp:293 — `if (len == 0) { free(buf); buf = (unsigned char *)calloc(1, 1); }`
- realloc — apps/ccurl/src/ccurl.cp:271 — `nb = (unsigned char *)realloc(buf, cap);`
- free — apps/ccurl/src/ccurl.cp:282 — `if (buf) free(buf);`

**Assessment:** Nullability annotations are present (29 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap `CURL*`/header lists/response buffers in RAII classes with `drop()` instead of scattered frees.
- Use CTL `string<arena>` for URLs/headers and `defer` for early-return curl cleanup.
- Complete `CPLUS_NULLABLE` annotations on optional response/header fields.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ccurl/test_ccurl.py + local http_test_server
- HTTP edge-case outputs unchanged
- ASan/leak run over failed transfers

### `cdbstudio` — **PARTIAL**

- **Path:** `apps/cdbstudio` · **Wave:** Wave 1A — Databases · **LOC:** 3733 · **Effort:** M (3–5 engineer-days)
- **Files inspected (3):** `apps/cdbstudio/src/cdb_core.hp`, `apps/cdbstudio/src/cdb_gui.hp`, `apps/cdbstudio/src/cdbstudio.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (32 site(s))
  - apps/cdbstudio/src/cdb_core.hp:272 — `CPLUS_NULLABLE char **fields = NULL;`
  - apps/cdbstudio/src/cdb_core.hp:465 — `CPLUS_NULLABLE sqlite3_stmt *st = NULL;`
  - apps/cdbstudio/src/cdb_core.hp:584 — `CPLUS_NULLABLE sqlite3_stmt *st = NULL;`
  - apps/cdbstudio/src/cdb_core.hp:630 — `CPLUS_NULLABLE char *text = NULL;`
  - apps/cdbstudio/src/cdb_core.hp:675 — `CPLUS_NULLABLE char *text = NULL;`

**Manual memory management findings:** 73 raw call-site(s) — calloc: 2, free: 55, malloc: 4, realloc: 12.
- malloc — apps/cdbstudio/src/cdb_core.hp:48 — `char *p = (char *)malloc(n);`
- calloc — apps/cdbstudio/src/cdb_core.hp:507 — `char **names = (char **)calloc((size_t)ncols, sizeof(char *));`
- realloc — apps/cdbstudio/src/cdb_core.hp:82 — `char *nd = (char *)realloc(b->data, cap);`
- free — apps/cdbstudio/src/cdb_core.hp:68 — `free(b->data);`

**Assessment:** Nullability annotations are present (32 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap result rows/columns and query buffers in RAII classes; use an arena per query result and CTL `vector` for row sets.
- Replace manual `realloc`/`free` arrays with CTL containers; use `defer` for connection/schema cleanup.
- Extend the 32 `CPLUS_NULLABLE` annotations to nullable values and error paths.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cdbstudio/test_cdbstudio.py
- query/import/export golden output
- ASan/leak run over failed queries

### `cdu` — **YES**

- **Path:** `apps/cdu` · **Wave:** Wave 1D — Developer tools · **LOC:** 2061 · **Effort:** S (1–2 engineer-days)
- **Files inspected (2):** `apps/cdu/src/cdu.cp`, `apps/cdu/src/cli_common.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (8 site(s))
  - `class EntryTable` — apps/cdu/src/cdu.cp:37
  - `class InodeSet` — apps/cdu/src/cdu.cp:124
  - `class BduOptions` — apps/cdu/src/cdu.cp:186
  - `class BduScanner` — apps/cdu/src/cdu.cp:333
  - `class StrVec` — apps/cdu/src/cli_common.hp:25
  - `BduOptions()` constructor — apps/cdu/src/cdu.cp:226
  - … plus 7 more in the JSON inventory
- **Checked allocator (stdlib_alloc / stdlib_release)** (23 site(s))
  - apps/cdu/src/cdu.cp:64 — `bdu_entry *grown = (bdu_entry *)stdlib_realloc(`
  - apps/cdu/src/cdu.cp:72 — `copy = (char *)stdlib_alloc(n + 1u);`
  - apps/cdu/src/cdu.cp:97 — `stdlib_release(this->items[i].path);`
  - apps/cdu/src/cdu.cp:99 — `stdlib_release(this->items);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 23 (e.g. apps/cdu/src/cdu.cp:64)

**Assessment:** RAII drop() is defined but also invoked explicitly at 7 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Uses the checked C+ allocator and RAII classes; no raw malloc-family calls in the scanned sources.

**Recommended migration:**
- Convert the checked-allocator `StrVec`/`SizeVec`/`ByteBuf` helpers to CTL containers where ownership permits.
- Remove explicit `.drop()` calls where scope RAII applies and add `CPLUS_NULLABLE` to optional options.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cdu/test_cdu.py
- disk-tree golden output
- ASan/leak run

### `cduck` — **NO**

- **Path:** `apps/cduck` · **Wave:** Wave 1A — Databases · **LOC:** 8918 · **Effort:** M (3–5 engineer-days)
- **Files inspected (15):** `apps/cduck/src/cduck.cp`, `apps/cduck/src/cduck_ast.hp`, `apps/cduck/src/cduck_base.hp`, `apps/cduck/src/cduck_col.hp`, `apps/cduck/src/cduck_csv.hp`, `apps/cduck/src/cduck_embed.cp`, `apps/cduck/src/cduck_engine.hp`, `apps/cduck/src/cduck_eval.hp`, `apps/cduck/src/cduck_lex.hp`, `apps/cduck/src/cduck_ops.hp`, `apps/cduck/src/cduck_out.hp`, `apps/cduck/src/cduck_parquet.hp`, `apps/cduck/src/cduck_parse.hp`, `apps/cduck/src/cduck_plan.hp`, `apps/cduck/src/cduck_query.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 17 raw call-site(s) — free: 8, malloc: 7, realloc: 2.
- malloc — apps/cduck/src/cduck.cp:73 — `char **ni = (char **)malloc(sizeof(char *) * (size_t)ncap);`
- realloc — apps/cduck/src/cduck.cp:191 — `char *nb = (char *)realloc(buf, (size_t)ncap);`
- free — apps/cduck/src/cduck.cp:76 — `free(l->items);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Introduce a scoped arena for SQL/AST/result data and CTL `vector`/`string` for rows and values.
- Wrap the embedded-engine handle/connection state in an RAII class with `drop()` and add `CPLUS_NULLABLE` for optional columns.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cduck/test_cduck.py + fixtures
- SQL compatibility corpus unchanged
- ASan/leak run

### `cedit` — **NO**

- **Path:** `apps/cedit` · **Wave:** Wave 1D — Developer tools · **LOC:** 5295 · **Effort:** M (3–5 engineer-days)
- **Files inspected (4):** `apps/cedit/src/cedit.cp`, `apps/cedit/src/cedit_hl.hp`, `apps/cedit/src/cedit_md.hp`, `apps/cedit/src/cedit_text.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 19 raw call-site(s) — free: 10, malloc: 2, realloc: 7.
- malloc — apps/cedit/src/cedit.cp:2174 — `data = (char *)malloc((size_t)size + 1u);`
- realloc — apps/cedit/src/cedit.cp:805 — `PRow *next = (PRow *)realloc(v->items, (size_t)ncap * sizeof(PRow));`
- free — apps/cedit/src/cedit.cp:831 — `free(b->items);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Replace the C-style `editor_drop`/`md_drop`/`cd_drop` helpers and manual cleanup with RAII classes.
- Move text lines/markdown buffers to CTL `vector`/`string<arena>`; use `defer` for file/screen handles and add nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cedit/test_cedit.py + fixtures
- edit/save golden output
- ASan/leak run over open/close failures

### `celf` — **YES**

- **Path:** `apps/celf` · **Wave:** Wave 1D — Developer tools · **LOC:** 3533 · **Effort:** S (1–2 engineer-days)
- **Files inspected (4):** `apps/celf/src/celf.cp`, `apps/celf/src/elf_format.hp`, `apps/celf/src/elf_image.hp`, `apps/celf/src/elf_writer.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (7 site(s))
  - `class ElfSection` — apps/celf/src/elf_image.hp:31
  - `class ElfSegment` — apps/celf/src/elf_image.hp:45
  - `class ElfSymbol` — apps/celf/src/elf_image.hp:56
  - `class ElfReloc` — apps/celf/src/elf_image.hp:66
  - `class ElfDynEntry` — apps/celf/src/elf_image.hp:75
  - `ElfImage()` constructor — apps/celf/src/elf_image.hp:111
  - … plus 4 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (34 site(s))
  - apps/celf/src/celf.cp:65 — `char * CPLUS_NULLABLE end = (char *)0;`
  - apps/celf/src/celf.cp:142 — `const char * CPLUS_NULLABLE name;`
  - apps/celf/src/celf.cp:156 — `const char * CPLUS_NULLABLE name = elf_section_type_name(type);`
  - apps/celf/src/celf.cp:165 — `const char * CPLUS_NULLABLE name = elf_segment_type_name(type);`
  - apps/celf/src/celf.cp:334 — `ElfSymbol * CPLUS_NULLABLE items;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (26 site(s))
  - apps/celf/src/celf.cp:369 — `stdlib_release(items);`
  - apps/celf/src/celf.cp:422 — `stdlib_release(items);`
  - apps/celf/src/celf.cp:471 — `stdlib_release(items);`
  - apps/celf/src/celf.cp:785 — `stdlib_release(items);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 26 (e.g. apps/celf/src/celf.cp:369)

**Assessment:** RAII drop() is defined but also invoked explicitly at 24 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Uses the checked C+ allocator and RAII classes; no raw malloc-family calls in the scanned sources.

**Recommended migration:**
- Replace checked-allocator/manual `free()` paths in the loader/writer with RAII buffers and CTL `vector<..., arena>`.
- Move the 24 explicit `.drop()` calls to scope RAII where safe; complete `CPLUS_NULLABLE` on optional ELF tables.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/celf/test_celf.py + fixtures
- ELF parse/rewrite byte-identical outputs
- ASan/leak run over malformed ELF inputs

### `cemacs` — **PARTIAL**

- **Path:** `apps/cemacs` · **Wave:** Wave 1D — Developer tools · **LOC:** 7146 · **Effort:** M (3–5 engineer-days)
- **Files inspected (8):** `apps/cemacs/src/ce_base.hp`, `apps/cemacs/src/ce_cmd.hp`, `apps/cemacs/src/ce_editor.hp`, `apps/cemacs/src/ce_lex.hp`, `apps/cemacs/src/ce_lisp.hp`, `apps/cemacs/src/ce_loop.hp`, `apps/cemacs/src/ce_ui.hp`, `apps/cemacs/src/cemacs.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (9 site(s))
  - apps/cemacs/src/cemacs.cp:123 — `static CPLUS_NULLABLE const char *arg_value(const char *a, int *i, int argc, char **argv, const char *opt, bool *missing) {`
  - apps/cemacs/src/cemacs.cp:138 — `CPLUS_NULLABLE const char *script_path = NULL;`
  - apps/cemacs/src/cemacs.cp:139 — `CPLUS_NULLABLE const char *keys_str = NULL;`
  - apps/cemacs/src/cemacs.cp:140 — `CPLUS_NULLABLE const char *eval_str = NULL;`
  - apps/cemacs/src/cemacs.cp:141 — `CPLUS_NULLABLE const char *init_file = NULL;`

**Manual memory management findings:** 37 raw call-site(s) — free: 35, malloc: 1, realloc: 1.
- malloc — apps/cemacs/src/ce_base.hp:28 — `void *p = malloc(n ? n : 1);`
- realloc — apps/cemacs/src/ce_base.hp:37 — `void *q = realloc(p, n ? n : 1);`
- free — apps/cemacs/src/ce_base.hp:70 — `free(s->data);`

**Assessment:** Nullability annotations are present (9 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap buffer/document/text storage in RAII classes; use CTL `string`/`vector` per buffer and an arena for command parsing.
- Replace manual `free()` cleanup with `drop()`; use `defer` for file cleanup; extend the 9 `CPLUS_NULLABLE` annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cemacs/test_cemacs.py + golden files
- keystroke/edit regression outputs
- ASan/leak run

### `cfd` — **YES**

- **Path:** `apps/cfd` · **Wave:** Wave 1D — Developer tools · **LOC:** 1635 · **Effort:** S (1–2 engineer-days)
- **Files inspected (2):** `apps/cfd/src/cfd.cp`, `apps/cfd/src/cli_common.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (7 site(s))
  - `class BfdOptions` — apps/cfd/src/cfd.cp:75
  - `class BfdMatcher` — apps/cfd/src/cfd.cp:232
  - `class BfdFinder` — apps/cfd/src/cfd.cp:301
  - `class StrVec` — apps/cfd/src/cli_common.hp:25
  - `class SizeVec` — apps/cfd/src/cli_common.hp:100
  - `BfdOptions()` constructor — apps/cfd/src/cfd.cp:105
  - … plus 7 more in the JSON inventory
- **Checked allocator (stdlib_alloc / stdlib_release)** (16 site(s))
  - apps/cfd/src/cfd.cp:339 — `nd = (dev_t *)stdlib_calloc(next, sizeof(dev_t));`
  - apps/cfd/src/cfd.cp:340 — `ni = (ino_t *)stdlib_calloc(next, sizeof(ino_t));`
  - apps/cfd/src/cfd.cp:343 — `stdlib_release(nd);`
  - apps/cfd/src/cfd.cp:345 — `stdlib_release(ni);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 16 (e.g. apps/cfd/src/cfd.cp:339)

**Assessment:** RAII drop() is defined but also invoked explicitly at 8 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Uses the checked C+ allocator and RAII classes; no raw malloc-family calls in the scanned sources.

**Recommended migration:**
- Convert `StrVec`/`SizeVec`/`ByteBuf` to CTL `vector`/`string<arena>`; remove explicit `.drop()` where scope RAII applies.
- Add `defer` for directory/file handles and `CPLUS_NULLABLE` on optional match options.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cfd/test_cfd.py
- find-like output golden checks
- ASan/leak run

### `cflex` — **YES**

- **Path:** `apps/cflex` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 3671 · **Effort:** M (3–5 engineer-days)
- **Files inspected (5):** `apps/cflex/src/cflex.cp`, `apps/cflex/src/cflex_core.hp`, `apps/cflex/src/cflex_gen.hp`, `apps/cflex/src/cflex_nfa.hp`, `apps/cflex/src/cflex_regex.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (2 site(s))
  - `class CfBuf` — apps/cflex/src/cflex_core.hp:47
  - `class CfIntVec` — apps/cflex/src/cflex_core.hp:130
  - `CfBuf()` constructor — apps/cflex/src/cflex_core.hp:52
  - `CfIntVec()` constructor — apps/cflex/src/cflex_core.hp:135
  - `drop()` definition — apps/cflex/src/cflex_core.hp:58
  - `drop()` definition — apps/cflex/src/cflex_core.hp:141
  - … plus 1 more in the JSON inventory

**Manual memory management findings:** 92 raw call-site(s) — free: 90, malloc: 1, realloc: 1.
- malloc — apps/cflex/src/cflex_core.hp:15 — `void *p = malloc(n == 0u ? 1u : n);`
- realloc — apps/cflex/src/cflex_core.hp:24 — `void *p = realloc(old, n == 0u ? 1u : n);`
- free — apps/cflex/src/cflex.cp:132 — `free(sp->macros[i].name);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 21 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 92 raw allocation calls remain inside/around them.

**Recommended migration:**
- Replace `CfBuf`/`CfIntVec` internal `malloc`/`realloc` with the checked allocator or CTL containers.
- Remove explicit `.drop()` calls where scope RAII applies; add nullability annotations on optional token state.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cflex/test_cflex.py
- generated scanner output bit-identical
- ASan/leak run

### `cformat` — **PARTIAL**

- **Path:** `apps/cformat` · **Wave:** Wave 1D — Developer tools · **LOC:** 3606 · **Effort:** M (3–5 engineer-days)
- **Files inspected (6):** `apps/cformat/src/cf_diff.hp`, `apps/cformat/src/cf_fmt.hp`, `apps/cformat/src/cf_lex.hp`, `apps/cformat/src/cf_selftest.hp`, `apps/cformat/src/cf_util.hp`, `apps/cformat/src/cformat.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (19 site(s))
  - apps/cformat/src/cf_selftest.hp:54 — `char * CPLUS_NULLABLE out = (char * CPLUS_NULLABLE)0;`
  - apps/cformat/src/cf_selftest.hp:54 — `char * CPLUS_NULLABLE out = (char * CPLUS_NULLABLE)0;`
  - apps/cformat/src/cf_selftest.hp:76 — `char * CPLUS_NULLABLE out2 = (char * CPLUS_NULLABLE)0;`
  - apps/cformat/src/cf_selftest.hp:76 — `char * CPLUS_NULLABLE out2 = (char * CPLUS_NULLABLE)0;`
  - apps/cformat/src/cf_selftest.hp:104 — `char * CPLUS_NULLABLE out = (char * CPLUS_NULLABLE)0;`

**Manual memory management findings:** 55 raw call-site(s) — calloc: 2, free: 38, malloc: 5, realloc: 10.
- malloc — apps/cformat/src/cf_diff.hp:106 — `int *snap = (int *)malloc(vsize * sizeof(int));`
- calloc — apps/cformat/src/cf_diff.hp:95 — `int *v = (int *)calloc(vsize, sizeof(int));`
- realloc — apps/cformat/src/cf_diff.hp:55 — `CfOp *next = (CfOp *)realloc(v->items, ncap * sizeof(CfOp));`
- free — apps/cformat/src/cf_diff.hp:46 — `free(v->items);`

**Assessment:** Nullability annotations are present (19 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap token/buffer vectors in RAII classes; use CTL `vector`/`string<arena>` per format pass.
- Replace manual `realloc`/`free` paths with `drop()`; use `defer` for file cleanup and complete the 19 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cformat/test_cformat.py + golden files
- formatted-source golden output
- ASan/leak run

### `cgdb` — **PARTIAL**

- **Path:** `apps/cgdb` · **Wave:** Wave 1D — Developer tools · **LOC:** 4409 · **Effort:** M (3–5 engineer-days)
- **Files inspected (3):** `apps/cgdb/src/backend.hp`, `apps/cgdb/src/cgdb.cp`, `apps/cgdb/src/cjson.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (20 site(s))
  - apps/cgdb/src/cgdb.cp:905 — `CPLUS_NULLABLE char **args = nullptr;`
  - apps/cgdb/src/cgdb.cp:1127 — `CPLUS_NULLABLE char *count_s;`
  - apps/cgdb/src/cgdb.cp:1128 — `CPLUS_NULLABLE char *unit;`
  - apps/cgdb/src/cgdb.cp:1250 — `CPLUS_NULLABLE char *file = nullptr;`
  - apps/cgdb/src/cgdb.cp:2904 — `CPLUS_NULLABLE char **argv = nullptr;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (39 site(s))
  - apps/cgdb/src/backend.hp:104 — `grown = (unsigned char *)stdlib_realloc(b->rbuf, next);`
  - apps/cgdb/src/backend.hp:340 — `stdlib_release(b->rbuf);`
  - apps/cgdb/src/backend.hp:391 — `stdlib_release(b->rbuf);`
  - apps/cgdb/src/cgdb.cp:258 — `stdlib_release(a->src_lines[i]);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 39 (e.g. apps/cgdb/src/backend.hp:104)

**Assessment:** Nullability annotations are present (20 sites) but manual C ownership dominates. Uses the checked allocator (39 sites) but no RAII/CTL lifetime layer.

**Recommended migration:**
- Wrap parsed JSON/command/debugger state in RAII classes with `drop()`; keep the checked allocator for dynamic buffers.
- Use `defer` for cleanup paths and CTL containers where practical; finish the nullability contracts.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cgdb/test_cgdb.py
- debugger command protocol regression
- ASan/leak run

### `cgimp` — **PARTIAL**

- **Path:** `apps/cgimp` · **Wave:** Wave 1D — Developer tools · **LOC:** 5620 · **Effort:** M (3–5 engineer-days)
- **Files inspected (7):** `apps/cgimp/src/cgimp.cp`, `apps/cgimp/src/cgimp_doc.hp`, `apps/cgimp/src/cgimp_filter.hp`, `apps/cgimp/src/cgimp_gui.hp`, `apps/cgimp/src/cgimp_image.hp`, `apps/cgimp/src/cgimp_ops.hp`, `apps/cgimp/src/cgimp_sel.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (81 site(s))
  - apps/cgimp/src/cgimp.cp:52 — `static int cg_opt_str(int argc, char **argv, int start, const char *name, CPLUS_NULLABLE const char **out) {`
  - apps/cgimp/src/cgimp.cp:77 — `CPLUS_NULLABLE const char *v = nullptr;`
  - apps/cgimp/src/cgimp.cp:89 — `CPLUS_NULLABLE const char *v = nullptr;`
  - apps/cgimp/src/cgimp.cp:336 — `CPLUS_NULLABLE const char *fmode = nullptr;`
  - apps/cgimp/src/cgimp.cp:455 — `CPLUS_NULLABLE const char *bgs = nullptr;`

**Manual memory management findings:** 66 raw call-site(s) — calloc: 13, free: 42, malloc: 10, realloc: 1.
- malloc — apps/cgimp/src/cgimp_doc.hp:212 — `d->sel = (unsigned char *)malloc((size_t)src->w * (size_t)src->h);`
- calloc — apps/cgimp/src/cgimp_doc.hp:126 — `CgDoc *d = (CgDoc *)calloc(1, sizeof(CgDoc));`
- realloc — apps/cgimp/src/cgimp_doc.hp:115 — `CgLayer *nl = (CgLayer *)realloc(d->layers, (size_t)ncap * sizeof(CgLayer));`
- free — apps/cgimp/src/cgimp.cp:805 — `free(m);`

**Assessment:** Nullability annotations are present (81 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap image/layer/selection buffers in RAII classes with `drop()` and arena-backed pixel data per operation.
- Replace `malloc`/`calloc`/`free` paths with the checked allocator; use `defer` for SDL surfaces and complete the 81 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cgimp/test_cgimp.py + pnglib
- PNG round-trip golden output
- ASan/leak run

### `cgit` — **NO**

- **Path:** `apps/cgit` · **Wave:** Wave 1D — Developer tools · **LOC:** 9424 · **Effort:** M (3–5 engineer-days)
- **Files inspected (16):** `apps/cgit/src/cgit.cp`, `apps/cgit/src/cmd_core.hp`, `apps/cgit/src/cmd_sync.hp`, `apps/cgit/src/cmd_transport.hp`, `apps/cgit/src/diff.hp`, `apps/cgit/src/http.hp`, `apps/cgit/src/ignore.hp`, `apps/cgit/src/index.hp`, `apps/cgit/src/merge.hp`, `apps/cgit/src/object.hp`, `apps/cgit/src/refs.hp`, `apps/cgit/src/selftest.hp`, `apps/cgit/src/sha1.hp`, `apps/cgit/src/util.hp`, `apps/cgit/src/worktree.hp`, `apps/cgit/src/zlibio.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 3 raw call-site(s) — free: 1, malloc: 1, realloc: 1.
- malloc — apps/cgit/src/util.hp:26 — `void *p = malloc(n == 0u ? 1u : n);`
- realloc — apps/cgit/src/util.hp:35 — `void *q = realloc(p, n == 0u ? 1u : n);`
- free — apps/cgit/src/util.hp:45 — `free(p);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Introduce RAII classes for object/pack/ref buffers; use CTL `vector`/`string<arena>` for object and ref lists.
- Ensure temp files and descriptors clean up with `defer`; add nullability annotations; keep on-disk git formats byte-exact.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cgit/test_cli_basics.py, test_core.py, test_history.py, test_interop.py, test_transport.py
- git interop byte checks
- ASan/leak run

### `cgrep` — **YES**

- **Path:** `apps/cgrep` · **Wave:** Wave 1D — Developer tools · **LOC:** 2724 · **Effort:** S (1–2 engineer-days)
- **Files inspected (2):** `apps/cgrep/src/cgrep.cp`, `apps/cgrep/src/cli_common.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (11 site(s))
  - `class GrepSlot` — apps/cgrep/src/cgrep.cp:168
  - `class GrowBuf` — apps/cgrep/src/cgrep.cp:349
  - `class GrepMatcher` — apps/cgrep/src/cgrep.cp:625
  - `class FileData` — apps/cgrep/src/cgrep.cp:789
  - `class GrepOptions` — apps/cgrep/src/cgrep.cp:897
  - `GrowBuf()` constructor — apps/cgrep/src/cgrep.cp:354
  - … plus 8 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (3 site(s))
  - apps/cgrep/src/cgrep.cp:287 — `static const char * CPLUS_NULLABLE bgrep_buf_find(const char *hay, size_t hlen,`
  - apps/cgrep/src/cgrep.cp:526 — `void * CPLUS_NULLABLE mapped = (void * CPLUS_NULLABLE)0;`
  - apps/cgrep/src/cgrep.cp:526 — `void * CPLUS_NULLABLE mapped = (void * CPLUS_NULLABLE)0;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (14 site(s))
  - apps/cgrep/src/cgrep.cp:809 — `grown = (bgrep_span *)stdlib_realloc(this->spans,`
  - apps/cgrep/src/cgrep.cp:890 — `stdlib_release(this->spans);`
  - apps/cgrep/src/cgrep.cp:1158 — `stdlib_release(this->par_files[i].path);`
  - apps/cgrep/src/cgrep.cp:1160 — `stdlib_release(this->par_files);`

**Manual memory management findings:** 7 raw call-site(s) — calloc: 1, free: 5, malloc: 1.
- malloc — apps/cgrep/src/cgrep.cp:378 — `grown = (char *)malloc(next);`
- calloc — apps/cgrep/src/cgrep.cp:1353 — `results = (grep_result *)calloc(n, sizeof(grep_result));`
- free — apps/cgrep/src/cgrep.cp:361 — `free(this->bytes);`
- Checked-allocator sites: 14 (e.g. apps/cgrep/src/cgrep.cp:809)

**Assessment:** RAII drop() is defined but also invoked explicitly at 15 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 7 raw allocation calls remain inside/around them.

**Recommended migration:**
- Convert `GrowBuf`/`StrVec`/`FileData` to CTL `vector`/`string<arena>` and rely on RAII instead of 15 explicit `.drop()` calls.
- Keep the hot matching loop allocation-free; add nullability on optional match pointers.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cgrep/test_cgrep.py
- grep output regression
- benchmark within 5%

### `chaproxy` — **NO**

- **Path:** `apps/chaproxy` · **Wave:** Wave 1C — Networking · **LOC:** 5332 · **Effort:** M (3–5 engineer-days)
- **Files inspected (6):** `apps/chaproxy/src/balance.hp`, `apps/chaproxy/src/chaproxy.cp`, `apps/chaproxy/src/config.hp`, `apps/chaproxy/src/http.hp`, `apps/chaproxy/src/stats.hp`, `apps/chaproxy/src/util.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 29 raw call-site(s) — calloc: 7, free: 13, malloc: 7, realloc: 2.
- malloc — apps/chaproxy/src/chaproxy.cp:629 — `c->resp.raw = (char *)malloc((size_t)hend + 1);`
- calloc — apps/chaproxy/src/chaproxy.cp:1963 — `p->conns = (Conn *)calloc((size_t)p->max_conns, sizeof(Conn));`
- realloc — apps/chaproxy/src/config.hp:916 — `grown = (char *)realloc(data, next_cap);`
- free — apps/chaproxy/src/chaproxy.cp:2181 — `free(map.pfds);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Wrap connection/upstream/health buffers in RAII classes with `drop()`; use CTL `vector<Conn, arena>` for peer sets.
- Use the checked allocator and `defer` for socket cleanup; add nullability annotations on optional endpoints.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/chaproxy tests (CLI, failover, health, HTTP, TCP)
- failover behavior regression
- ASan/leak run over dropped connections

### `chtop` — **PARTIAL**

- **Path:** `apps/chtop` · **Wave:** Wave 1D — Developer tools · **LOC:** 2649 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/chtop/src/chtop.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class TermGuard` — apps/chtop/src/chtop.cp:1813
  - `TermGuard()` constructor — apps/chtop/src/chtop.cp:1817
  - `drop()` definition — apps/chtop/src/chtop.cp:1822
  - 1 explicit `.drop()` call sites (e.g. apps/chtop/src/chtop.cp:2173)
- **Nullability annotations (CPLUS_NULLABLE)** (1 site(s))
  - apps/chtop/src/chtop.cp:2451 — `CPLUS_NULLABLE const char *send_sig = (const char *)0;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (13 site(s))
  - apps/chtop/src/chtop.cp:2264 — `ChtopState *st = (ChtopState *)stdlib_alloc(sizeof(ChtopState));`
  - apps/chtop/src/chtop.cp:2333 — `stdlib_release(st);`
  - apps/chtop/src/chtop.cp:2342 — `ChtopState *st = (ChtopState *)stdlib_alloc(sizeof(ChtopState));`
  - apps/chtop/src/chtop.cp:2405 — `stdlib_release(st);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 13 (e.g. apps/chtop/src/chtop.cp:2264)

**Assessment:** Nullability annotations are present (1 sites) but manual C ownership dominates. Uses the checked allocator (13 sites) but no RAII/CTL lifetime layer. Modern class/RAII constructs exist but are small/peripheral relative to the C-style implementation.

**Recommended migration:**
- Extend the `TermGuard` RAII pattern to proc/stat buffers and file descriptors; remove the explicit `.drop()` call.
- Move snapshot lists to CTL `vector`/`string<arena>`, use `defer`, and complete nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/chtop/test_chtop.py
- snapshot output regression
- ASan/leak run

### `cinkscape` — **PARTIAL**

- **Path:** `apps/cinkscape` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 5517 · **Effort:** M (3–5 engineer-days)
- **Files inspected (9):** `apps/cinkscape/src/common.hp`, `apps/cinkscape/src/edit.hp`, `apps/cinkscape/src/font5x7.hp`, `apps/cinkscape/src/geometry.hp`, `apps/cinkscape/src/gui.hp`, `apps/cinkscape/src/main.cp`, `apps/cinkscape/src/raster.hp`, `apps/cinkscape/src/selftest.hp`, `apps/cinkscape/src/svg.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (86 site(s))
  - apps/cinkscape/src/edit.hp:18 — `CPLUS_NULLABLE char **undo;`
  - apps/cinkscape/src/edit.hp:20 — `CPLUS_NULLABLE char **redo;`
  - apps/cinkscape/src/edit.hp:56 — `static inline int hist_push(CPLUS_NULLABLE char ***stack, int *n, int *cap, const char *data) {`
  - apps/cinkscape/src/edit.hp:65 — `CPLUS_NULLABLE char **ns = (CPLUS_NULLABLE char **)realloc(*stack, sizeof(char *) * (size_t)ncap);`
  - apps/cinkscape/src/edit.hp:65 — `CPLUS_NULLABLE char **ns = (CPLUS_NULLABLE char **)realloc(*stack, sizeof(char *) * (size_t)ncap);`

**Manual memory management findings:** 88 raw call-site(s) — calloc: 3, free: 72, malloc: 8, realloc: 5.
- malloc — apps/cinkscape/src/edit.hp:70 — `CPLUS_NULLABLE char *copy = (CPLUS_NULLABLE char *)malloc(strlen(data) + 1);`
- calloc — apps/cinkscape/src/gui.hp:1368 — `Gui *a = (Gui *)calloc(1, sizeof(Gui));`
- realloc — apps/cinkscape/src/edit.hp:65 — `CPLUS_NULLABLE char **ns = (CPLUS_NULLABLE char **)realloc(*stack, sizeof(char *) * (size_t)ncap);`
- free — apps/cinkscape/src/edit.hp:41 — `for (int i = 0; i < *n; i++) free(stack[i]);`

**Assessment:** Nullability annotations are present (86 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap document/shape/node/edge buffers in RAII classes with `drop()`; use an arena per document and per undo operation.
- Replace `realloc` arrays with CTL `vector`; use `defer` for SDL/temp resources and extend the 86 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cinkscape/test_cinkscape.py + pngutil
- SVG/render golden outputs
- ASan/leak run

### `cjq` — **YES**

- **Path:** `apps/cjq` · **Wave:** Wave 1D — Developer tools · **LOC:** 2845 · **Effort:** S (1–2 engineer-days)
- **Files inspected (4):** `apps/cjq/src/cjq.cp`, `apps/cjq/src/cjq_json.hp`, `apps/cjq/src/cjq_query.hp`, `apps/cjq/src/cjq_run.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (4 site(s))
  - `class BjBuf` — apps/cjq/src/cjq.cp:12
  - `class BjStrVec` — apps/cjq/src/cjq.cp:51
  - `class BjArena` — apps/cjq/src/cjq_json.hp:26
  - `class BjVars` — apps/cjq/src/cjq_run.hp:14
  - `BjBuf()` constructor — apps/cjq/src/cjq.cp:17
  - `BjStrVec()` constructor — apps/cjq/src/cjq.cp:56
  - … plus 6 more in the JSON inventory

**Manual memory management findings:** 6 raw call-site(s) — free: 3, malloc: 1, realloc: 2.
- malloc — apps/cjq/src/cjq_json.hp:52 — `BjChunk *nc = (BjChunk *)malloc(sizeof(BjChunk) + cap);`
- realloc — apps/cjq/src/cjq.cp:39 — `char *next = (char *)realloc(this->data, ncap);`
- free — apps/cjq/src/cjq.cp:24 — `free(this->data);`

**Assessment:** drop() implementations are present with no explicit .drop() call sites; cleanup relies on compiler RAII. Core types are RAII classes, but 6 raw allocation calls remain inside/around them.

**Recommended migration:**
- Replace manual `malloc`/`free` internals of `BjBuf`/`BjStrVec`/`BjArena` with the checked allocator or CTL allocation policies.
- Add nullability annotations on optional JSON nodes.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cjq/test_cjq.py + suite.py + differential.py
- jq differential outputs unchanged
- ASan/leak run

### `ckafka` — **NO**

- **Path:** `apps/ckafka` · **Wave:** Wave 1C — Networking · **LOC:** 3220 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/ckafka/src/ckafka.cp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 6 raw call-site(s) — free: 4, malloc: 2.
- malloc — apps/ckafka/src/ckafka.cp:1613 — `c->in = (unsigned char *)malloc(IN_CAP);`
- free — apps/ckafka/src/ckafka.cp:1483 — `free(c->in);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Introduce RAII for protocol buffers and connection state; use CTL `vector`/`string<arena>` for topic and message batches.
- Use `defer` for socket cleanup and nullability annotations; keep wire framing byte-exact.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ckafka/test_ckafka.py
- protocol framing regression
- ASan/leak run

### `cleveldb` — **PARTIAL**

- **Path:** `apps/cleveldb` · **Wave:** Wave 1A — Databases · **LOC:** 6405 · **Effort:** L (6–10 engineer-days)
- **Files inspected (6):** `apps/cleveldb/src/cldb.db.hp`, `apps/cleveldb/src/cldb.main.cp`, `apps/cleveldb/src/cldb.skiplist.hp`, `apps/cleveldb/src/cldb.sst.hp`, `apps/cleveldb/src/cldb.util.hp`, `apps/cleveldb/src/cldb.wal.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (37 site(s))
  - apps/cleveldb/src/cldb.db.hp:486 — `static CPLUS_NULLABLE SstTable *db_get_table(DB *db, uint64_t number, int *err) {`
  - apps/cleveldb/src/cldb.db.hp:572 — `static void ii_init(InternalIter *ii, CPLUS_NULLABLE Skiplist *mem, SstTable **tables,`
  - apps/cleveldb/src/cldb.db.hp:1813 — `CPLUS_NULLABLE uint64_t *corrupt_records) {`
  - apps/cleveldb/src/cldb.main.cp:87 — `CPLUS_NULLABLE char *end = NULL;`
  - apps/cleveldb/src/cldb.main.cp:445 — `CPLUS_NULLABLE char *key = NULL;`

**Manual memory management findings:** 179 raw call-site(s) — calloc: 6, free: 131, malloc: 29, realloc: 11, strdup: 2.
- malloc — apps/cleveldb/src/cldb.db.hp:170 — `dst->smallest = (char *)malloc((size_t)src->smallest_len + 1);`
- calloc — apps/cleveldb/src/cldb.db.hp:186 — `Version *v = (Version *)calloc(1, sizeof(Version));`
- realloc — apps/cleveldb/src/cldb.db.hp:204 — `FileMeta *grown = (FileMeta *)realloc(old, sizeof(FileMeta) * (size_t)ncap);`
- free — apps/cleveldb/src/cldb.db.hp:157 — `free(f->smallest);`
- strdup — apps/cleveldb/src/cldb.db.hp:501 — `h->path = strdup(path);`

**Assessment:** Nullability annotations are present (37 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap memtable, skip-list, SSTable and block buffers in RAII classes; allocate per-query/per-recovery scratch from an arena.
- Replace 179 `malloc`/`calloc`/`realloc`/`free` sites with checked allocator/RAII; extend the 37 nullability annotations on skip-list pointers.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cleveldb/test_cleveldb.py
- LevelDB interop + persistence tests unchanged
- crash/recovery ASan/leak run; benchmark within 5%

### `clsp` — **YES**

- **Path:** `apps/clsp` · **Wave:** Wave 1D — Developer tools · **LOC:** 4973 · **Effort:** M (3–5 engineer-days)
- **Files inspected (7):** `apps/clsp/src/clsp.cp`, `apps/clsp/src/clsp_analysis.hp`, `apps/clsp/src/clsp_base.hp`, `apps/clsp/src/clsp_cplus.hp`, `apps/clsp/src/clsp_json.hp`, `apps/clsp/src/clsp_server.hp`, `apps/clsp/src/clsp_text.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (2 site(s))
  - `class Arena` — apps/clsp/src/clsp_base.hp:26
  - `class Buf` — apps/clsp/src/clsp_base.hp:112
  - `Arena()` constructor — apps/clsp/src/clsp_base.hp:30
  - `Buf()` constructor — apps/clsp/src/clsp_base.hp:117
  - `drop()` definition — apps/clsp/src/clsp_base.hp:35
  - `drop()` definition — apps/clsp/src/clsp_base.hp:123
  - … plus 1 more in the JSON inventory

**Manual memory management findings:** 58 raw call-site(s) — calloc: 5, free: 27, malloc: 3, realloc: 5, strdup: 18.
- malloc — apps/clsp/src/clsp_base.hp:67 — `ClspChunk *nc = (ClspChunk *)malloc(sizeof(ClspChunk) + cap);`
- calloc — apps/clsp/src/clsp.cp:88 — `const char **files = (const char **)calloc((size_t)argc + 1u, sizeof(char *));`
- realloc — apps/clsp/src/clsp_base.hp:140 — `char *nd = (char *)realloc(this->data, ncap);`
- free — apps/clsp/src/clsp.cp:98 — `free(files);`
- strdup — apps/clsp/src/clsp_analysis.hp:79 — `d->message = a->strdup(msg);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 39 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 58 raw allocation calls remain inside/around them.

**Recommended migration:**
- Replace the custom `Arena`/`Buf` internals with `stdlib_arena`/`stdlib_datastack` or the checked allocator.
- Remove explicit `.drop()` calls where scope RAII applies and add nullability on optional JSON/LSP fields.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/clsp/test_clsp.py
- LSP request/response golden tests
- ASan/leak run

### `cmc` — **YES**

- **Path:** `apps/cmc` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 7561 · **Effort:** M (3–5 engineer-days)
- **Files inspected (9):** `apps/cmc/src/app.hp`, `apps/cmc/src/archive.hp`, `apps/cmc/src/cmc.hp`, `apps/cmc/src/editor.hp`, `apps/cmc/src/fs.hp`, `apps/cmc/src/keys.hp`, `apps/cmc/src/main.cp`, `apps/cmc/src/screen.hp`, `apps/cmc/src/viewer.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (4 site(s))
  - `class ArcList` — apps/cmc/src/archive.hp:276
  - `class Out` — apps/cmc/src/screen.hp:17
  - `class Screen` — apps/cmc/src/screen.hp:216
  - `class TermGuard` — apps/cmc/src/screen.hp:545
  - `TermGuard()` constructor — apps/cmc/src/screen.hp:550
  - `drop()` definition — apps/cmc/src/archive.hp:287
  - … plus 4 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (10 site(s))
  - apps/cmc/src/fs.hp:109 — `static Entry * CPLUS_NULLABLE el_at(EntryList *l, int i) {`
  - apps/cmc/src/fs.hp:265 — `static Entry * CPLUS_NULLABLE pane_sel(Pane *p) {`
  - apps/cmc/src/main.cp:1238 — `const char * CPLUS_NULLABLE left = (const char * CPLUS_NULLABLE)0;`
  - apps/cmc/src/main.cp:1238 — `const char * CPLUS_NULLABLE left = (const char * CPLUS_NULLABLE)0;`
  - apps/cmc/src/main.cp:1239 — `const char * CPLUS_NULLABLE right = (const char * CPLUS_NULLABLE)0;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (29 site(s))
  - apps/cmc/src/app.hp:161 — `if (l->items[i] != (char *)0) stdlib_release(l->items[i]);`
  - apps/cmc/src/app.hp:164 — `if (l->items != (char **)0) stdlib_release(l->items);`
  - apps/cmc/src/app.hp:180 — `if (l->items[i] != (char *)0) stdlib_release(l->items[i]);`
  - apps/cmc/src/app.hp:191 — `void *grown = stdlib_realloc(l->items, (size_t)next * sizeof(char *));`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 29 (e.g. apps/cmc/src/app.hp:161)

**Assessment:** RAII drop() is defined but also invoked explicitly at 32 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Uses the checked C+ allocator and RAII classes; no raw malloc-family calls in the scanned sources.

**Recommended migration:**
- Convert archive/screen buffers to CTL `vector`/`string<arena>` and reduce the 32 explicit `.drop()` calls.
- Use `defer` for tty/file cleanup and extend nullability annotations; keep terminal behavior identical.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cmc/test_cmc.py + screenshots script
- file-manager interaction regression
- ASan/leak run

### `cmemcached` — **PARTIAL**

- **Path:** `apps/cmemcached` · **Wave:** Wave 1A — Databases · **LOC:** 2137 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/cmemcached/src/cmemcached.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (73 site(s))
  - apps/cmemcached/src/cmemcached.cp:79 — `CPLUS_NULLABLE Item *hnext;`
  - apps/cmemcached/src/cmemcached.cp:80 — `CPLUS_NULLABLE Item *lru_prev;`
  - apps/cmemcached/src/cmemcached.cp:81 — `CPLUS_NULLABLE Item *lru_next;`
  - apps/cmemcached/src/cmemcached.cp:116 — `CPLUS_NULLABLE Item *lru_head;`
  - apps/cmemcached/src/cmemcached.cp:117 — `CPLUS_NULLABLE Item *lru_tail;`

**Manual memory management findings:** 29 raw call-site(s) — calloc: 5, free: 17, malloc: 3, realloc: 4.
- malloc — apps/cmemcached/src/cmemcached.cp:396 — `CPLUS_NULLABLE Item *it = (Item *)malloc(ntotal);`
- calloc — apps/cmemcached/src/cmemcached.cp:311 — `CPLUS_NULLABLE Item **nbk = (Item **)calloc(nb, sizeof(Item *));`
- realloc — apps/cmemcached/src/cmemcached.cp:174 — `CPLUS_NULLABLE SizeCount *ns = (SizeCount *)realloc(c->sizes, cap * sizeof(SizeCount));`
- free — apps/cmemcached/src/cmemcached.cp:324 — `free(c->buckets);`

**Assessment:** Nullability annotations are present (73 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap item/slab/connection buffers in RAII classes; allocate request-local data from an arena; use CTL `vector` for tables.
- Replace `malloc`/`calloc`/`realloc`/`free` item ownership with checked/RAII allocation and complete the 73 nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cmemcached/test_cmemcached.py
- memcached text protocol regression
- ASan/leak run; benchmark within 5%

### `cnginx` — **NO**

- **Path:** `apps/cnginx` · **Wave:** Wave 1C — Networking · **LOC:** 3660 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/cnginx/src/cnginx.cp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 54 raw call-site(s) — calloc: 5, free: 36, malloc: 9, realloc: 2, strdup: 2.
- malloc — apps/cnginx/src/cnginx.cp:437 — `char *big = (char *)malloc((size_t)n + 1);`
- calloc — apps/cnginx/src/cnginx.cp:2999 — `Conn *conns = (Conn *)calloc((size_t)maxconns, sizeof(Conn));`
- realloc — apps/cnginx/src/cnginx.cp:409 — `char *nb = (char *)realloc(*buf, ncap);`
- free — apps/cnginx/src/cnginx.cp:443 — `free(big);`
- strdup — apps/cnginx/src/cnginx.cp:2066 — `names[count] = strdup(de->d_name);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Introduce a per-request arena for request/upstream data and RAII classes for buffers; use CTL containers for routing/config tables.
- Replace manual `malloc`/`strdup`/`free` ownership with checked/RAII allocation; add `defer` for sockets and nullable annotations; preserve HTTP behavior and benchmark throughput.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cnginx/test_cnginx.py
- HTTP/proxy behavior regression
- ASan/leak run; benchmark throughput within 5%

### `cobs` — **PARTIAL**

- **Path:** `apps/cobs` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 4844 · **Effort:** M (3–5 engineer-days)
- **Files inspected (8):** `apps/cobs/src/gui.cp`, `apps/cobs/src/main.cp`, `apps/cobs/src/mp4.cp`, `apps/cobs/src/mp4.hp`, `apps/cobs/src/recorder.cp`, `apps/cobs/src/recorder.hp`, `apps/cobs/src/rtmp.cp`, `apps/cobs/src/rtmp.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (39 site(s))
  - apps/cobs/src/gui.cp:80 — `CPLUS_NULLABLE Field *focus;`
  - apps/cobs/src/gui.cp:261 — `CPLUS_NULLABLE char *end = NULL;`
  - apps/cobs/src/gui.cp:274 — `CPLUS_NULLABLE const char *p = strstr(obj, pat);`
  - apps/cobs/src/gui.cp:298 — `CPLUS_NULLABLE const char *p = strstr(obj, pat);`
  - apps/cobs/src/gui.cp:394 — `static int gui_build_opts(Gui *g, int preview_only, cobs_capture_opts *o, CPLUS_NULLABLE int *out_w,`

**Manual memory management findings:** 49 raw call-site(s) — calloc: 2, free: 35, malloc: 7, realloc: 5.
- malloc — apps/cobs/src/gui.cp:318 — `char *buf = (char *)malloc(cap);`
- calloc — apps/cobs/src/gui.cp:1125 — `Gui *g = (Gui *)calloc(1, sizeof(Gui));`
- realloc — apps/cobs/src/mp4.cp:48 — `uint8_t *np = (uint8_t *)realloc(b->p, ncap);`
- free — apps/cobs/src/gui.cp:372 — `free(buf);`

**Assessment:** Nullability annotations are present (39 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap audio/video ring buffers and SDL/FFmpeg handles in RAII classes; use CTL `vector`/arena for stream queues.
- Replace manual `realloc`/`free` with the checked allocator; `defer` encoder teardown; extend the 39 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cobs tests (CLI, GUI, muxer, record, stream)
- recorded stream regression
- ASan/leak run

### `cpg` — **NO**

- **Path:** `apps/cpg` · **Wave:** Wave 1A — Databases · **LOC:** 9370 · **Effort:** L (6–10 engineer-days)
- **Files inspected (7):** `apps/cpg/src/ast.hp`, `apps/cpg/src/cpg.cp`, `apps/cpg/src/engine.hp`, `apps/cpg/src/exec.hp`, `apps/cpg/src/sql.hp`, `apps/cpg/src/util.hp`, `apps/cpg/src/wire.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 155 raw call-site(s) — calloc: 28, free: 108, malloc: 17, realloc: 2.
- malloc — apps/cpg/src/ast.hp:64 — `v.s = (char *)malloc((size_t)len + 1);`
- calloc — apps/cpg/src/ast.hp:195 — `Expr *e = (Expr *)calloc(1, sizeof(Expr));`
- realloc — apps/cpg/src/util.hp:59 — `char *nd = (char *)realloc(b->data, nc);`
- free — apps/cpg/src/ast.hp:80 — `if (v->type == VAL_TEXT && v->s) free(v->s);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Start with a per-connection/per-query arena and RAII row/column buffers; use CTL `vector`/`string` for protocol scratch and catalog entries.
- Replace the 155 calloc/free-heavy ownership sites incrementally from connection lifetime outward; use `defer` for sockets and add nullability contracts.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cpg tests (SQL, transactions, protocol, concurrency, persistence, auth)
- PostgreSQL wire-compat regression
- ASan/leak run; benchmark within 5%

### `cpip` — **YES**

- **Path:** `apps/cpip` · **Wave:** Wave 1D — Developer tools · **LOC:** 4649 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/cpip/src/cpip.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (4 site(s))
  - `class Buf` — apps/cpip/src/cpip.cp:118
  - `class Zip` — apps/cpip/src/cpip.cp:948
  - `class JDoc` — apps/cpip/src/cpip.cp:1114
  - `class StageArena` — apps/cpip/src/cpip.cp:1851
  - `Buf()` constructor — apps/cpip/src/cpip.cp:125
  - `Zip()` constructor — apps/cpip/src/cpip.cp:955
  - … plus 7 more in the JSON inventory
- **CTL containers** (3 site(s))
  - apps/cpip/src/cpip.cp:950 — `vector<ZipEntry, arena> entries;`
  - apps/cpip/src/cpip.cp:1979 — `vector<RecordRow, arena> rows;`
  - apps/cpip/src/cpip.cp:2012 — `vector<StagedFile, arena> staged;`
- **Arena allocator (stdlib_arena)** (6 site(s))
  - apps/cpip/src/cpip.cp:1123 — `if (stdlib_arena_init(&this->arena, 8u * 1024u * 1024u, &e) == STDLIB_OK)`
  - apps/cpip/src/cpip.cp:1129 — `if (this->active) stdlib_arena_destroy(&this->arena, &e);`
  - apps/cpip/src/cpip.cp:1137 — `void *p = stdlib_arena_alloc(&this->arena, n, 16u, &e);`
  - apps/cpip/src/cpip.cp:1858 — `if (stdlib_arena_init(&this->arena, cap, &e) == STDLIB_OK) this->active = 1;`
  - apps/cpip/src/cpip.cp:1863 — `if (this->active) stdlib_arena_destroy(&this->arena, &e);`
- **Datastack allocator (stdlib_datastack)** (3 site(s))
  - apps/cpip/src/cpip.cp:131 — `if (stdlib_datastack_init_vm(&this->stack, 64u * 1024u * 1024u, &e) == STDLIB_OK)`
  - apps/cpip/src/cpip.cp:137 — `if (this->active) stdlib_datastack_destroy(&this->stack, &e);`
  - apps/cpip/src/cpip.cp:156 — `void *next = stdlib_datastack_realloc(&this->stack, this->data, old_bytes, ncap + 1u, 16u, &e);`
- **Nullability annotations (CPLUS_NULLABLE)** (30 site(s))
  - apps/cpip/src/cpip.cp:1167 — `static void jpush(JDoc *d, JVal *v, CPLUS_NULLABLE char *key, JVal *item) {`
  - apps/cpip/src/cpip.cp:1186 — `static CPLUS_NULLABLE JVal *jparse(JDoc *d, const char **p);`
  - apps/cpip/src/cpip.cp:1188 — `static CPLUS_NULLABLE char *jparse_string(JDoc *d, const char **p) {`
  - apps/cpip/src/cpip.cp:1224 — `static CPLUS_NULLABLE JVal *jparse(JDoc *d, const char **p) {`
  - apps/cpip/src/cpip.cp:1280 — `static CPLUS_NULLABLE JVal *jget(JVal *obj, const char *key) {`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** RAII drop() is defined but also invoked explicitly at 65 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace the remaining manual `malloc`/`free` paths in zip/index/metadata handling with CTL/arena allocations.
- Remove explicit `.drop()` calls where scope RAII applies; add nullability annotations; keep allocation policy tags matched to the arena.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cpip/test_cpip.py
- pip wheel/install differential checks
- ASan/leak run

### `cplus-anything` — **NO**

- **Path:** `apps/cplus-anything` · **Wave:** Wave 1D — Developer tools · **LOC:** 1161 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/cplus-anything/src/main.cp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 15 raw call-site(s) — calloc: 5, free: 8, malloc: 1, realloc: 1.
- malloc — apps/cplus-anything/src/main.cp:665 — `char *copy = (char *)malloc(bl + 1);`
- calloc — apps/cplus-anything/src/main.cp:255 — `char *p = (char *)calloc(n + 1, 1);`
- realloc — apps/cplus-anything/src/main.cp:269 — `struct Finding *nf = (struct Finding *)realloc(r->findings, (size_t)nc * sizeof(struct Finding));`
- free — apps/cplus-anything/src/main.cp:286 — `for (int i = 0; i < r->count; i++) free(r->findings[i].text);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Use an RAII class for the output/string builder and CTL `string<arena>` for generated text; add `defer` for file cleanup and nullable annotations for optional flags.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cplus-anything/test_cplus_anything.py
- translation golden outputs
- ASan/leak run

### `cplusdb` — **YES**

- **Path:** `apps/cplusdb` · **Wave:** Wave 1A — Databases · **LOC:** 3842 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/cplusdb/src/cplusdb.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class Db` — apps/cplusdb/src/cplusdb.cp:799
  - `Db()` constructor — apps/cplusdb/src/cplusdb.cp:815
  - `drop()` definition — apps/cplusdb/src/cplusdb.cp:872
  - 147 explicit `.drop()` call sites (e.g. apps/cplusdb/src/cplusdb.cp:597)
- **CTL containers** (117 site(s))
  - apps/cplusdb/src/cplusdb.cp:128 — `static void sb_adds(string<arena> *s, const char *p) { s->append(p); }`
  - apps/cplusdb/src/cplusdb.cp:129 — `static void sb_addc(string<arena> *s, char c) { s->push(c); }`
  - apps/cplusdb/src/cplusdb.cp:130 — `static void sb_addn(string<arena> *s, const char *p, int n) {`
  - apps/cplusdb/src/cplusdb.cp:133 — `static void sb_addint(string<arena> *s, long v) {`
  - apps/cplusdb/src/cplusdb.cp:138 — `static void sb_add_double(string<arena> *s, double v) {`
- **Arena allocator (stdlib_arena)** (3 site(s))
  - apps/cplusdb/src/cplusdb.cp:825 — `if (stdlib_arena_init(&this->mem, DB_ARENA_BYTES, &e) == STDLIB_OK) this->ready = 1;`
  - apps/cplusdb/src/cplusdb.cp:832 — `char *p = (char *)stdlib_arena_alloc(&this->mem, n, 8, &e);`
  - apps/cplusdb/src/cplusdb.cp:879 — `stdlib_arena_destroy(&this->mem, &e);`

**Manual memory management findings:** 54 raw call-site(s) — free: 40, malloc: 10, realloc: 4.
- malloc — apps/cplusdb/src/cplusdb.cp:220 — `char *buf = (char *)malloc((size_t)(len / 4 + 2) * 3 + 4);`
- realloc — apps/cplusdb/src/cplusdb.cp:462 — `char **grown = (char **)realloc(names, sizeof(char *) * (size_t)ncap);`
- free — apps/cplusdb/src/cplusdb.cp:223 — `if (len % 4 != 0) { free(buf); return 0; }`

**Assessment:** RAII drop() is defined but also invoked explicitly at 147 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace the 54 raw `malloc`/`realloc`/`free` sites with arena/CTL allocation and reduce the 147 explicit `.drop()` calls.
- Add nullability annotations on optional document fields; keep git object output byte-identical.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cplusdb/test_cplusdb.py
- git object/ref output regression
- ASan/leak run

### `cpostman` — **PARTIAL**

- **Path:** `apps/cpostman` · **Wave:** Wave 1C — Networking · **LOC:** 4157 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/cpostman/src/cpostman.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (46 site(s))
  - apps/cpostman/src/cpostman.cp:115 — `static CPLUS_NULLABLE char *cp_strdup(const char *s) {`
  - apps/cpostman/src/cpostman.cp:153 — `static CPLUS_NULLABLE JVal *jv_new(int type) {`
  - apps/cpostman/src/cpostman.cp:177 — `static CPLUS_NULLABLE JVal *jv_str_new(const char *s) {`
  - apps/cpostman/src/cpostman.cp:183 — `static CPLUS_NULLABLE JVal *jv_num_new(double d) {`
  - apps/cpostman/src/cpostman.cp:189 — `static CPLUS_NULLABLE JVal *jv_bool_new(int b) {`

**Manual memory management findings:** 78 raw call-site(s) — calloc: 15, free: 53, malloc: 5, realloc: 5.
- malloc — apps/cpostman/src/cpostman.cp:55 — `b->data = (char *)malloc(b->cap);`
- calloc — apps/cpostman/src/cpostman.cp:154 — `JVal *v = (JVal *)calloc(1, sizeof(JVal));`
- realloc — apps/cpostman/src/cpostman.cp:72 — `char *nd = (char *)realloc(b->data, nc);`
- free — apps/cpostman/src/cpostman.cp:60 — `free(b->data);`

**Assessment:** Nullability annotations are present (46 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap HTTP client/response buffers and header tables in RAII classes; use CTL `vector`/`string<arena>` per request.
- Use `defer` for curl/SDL cleanup and replace 78 calloc/malloc/free sites with the checked allocator; extend the 46 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cpostman/test_cpostman.py
- request/collection golden tests
- ASan/leak run

### `cprometheus` — **PARTIAL**

- **Path:** `apps/cprometheus` · **Wave:** Wave 1C — Networking · **LOC:** 4255 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/cprometheus/src/cprometheus.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (33 site(s))
  - apps/cprometheus/src/cprometheus.cp:92 — `static CPLUS_NULLABLE char *cstr_dup(const char *s) {`
  - apps/cprometheus/src/cprometheus.cp:210 — `CPLUS_NULLABLE char *end = NULL;`
  - apps/cprometheus/src/cprometheus.cp:534 — `CPLUS_NULLABLE char *tend = NULL;`
  - apps/cprometheus/src/cprometheus.cp:751 — `static CPLUS_NULLABLE void *qa_alloc(QArena *a, size_t n) {`
  - apps/cprometheus/src/cprometheus.cp:873 — `CPLUS_NULLABLE char *end = NULL;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (41 site(s))
  - apps/cprometheus/src/cprometheus.cp:94 — `char *p = (char *)stdlib_alloc(n + 1);`
  - apps/cprometheus/src/cprometheus.cp:117 — `char *grown = (char *)stdlib_realloc(b->data, next);`
  - apps/cprometheus/src/cprometheus.cp:157 — `if (b->data != NULL) stdlib_release(b->data);`
  - apps/cprometheus/src/cprometheus.cp:650 — `s->samples = (Sample *)stdlib_alloc((size_t)s->cap * sizeof(Sample));`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 41 (e.g. apps/cprometheus/src/cprometheus.cp:94)

**Assessment:** Nullability annotations are present (33 sites) but manual C ownership dominates. Uses the checked allocator (41 sites) but no RAII/CTL lifetime layer.

**Recommended migration:**
- Wrap scrape/parse buffers and label sets in RAII classes with `drop()`; use an arena per scrape and CTL containers for metrics.
- Use the checked allocator consistently, `defer` for HTTP cleanup, and complete the nullability contracts.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cprometheus/test_cprometheus.py
- metrics/PromQL output regression
- ASan/leak run

### `cpython` — **YES**

- **Path:** `apps/cpython` · **Wave:** Wave 1D — Developer tools · **LOC:** 2808 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/cpython/src/cpython.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class AstArena` — apps/cpython/src/cpython.cp:42
  - `AstArena()` constructor — apps/cpython/src/cpython.cp:46
  - `drop()` definition — apps/cpython/src/cpython.cp:66
  - 6 explicit `.drop()` call sites (e.g. apps/cpython/src/cpython.cp:2023)
- **CTL containers** (18 site(s))
  - apps/cpython/src/cpython.cp:78 — `static void buf_putn(string<arena> *b, const char *s, size_t n) {`
  - apps/cpython/src/cpython.cp:81 — `static void buf_puts(string<arena> *b, const char *s) { b->append(s); }`
  - apps/cpython/src/cpython.cp:82 — `static void buf_putc(string<arena> *b, char c) { b->push(c); }`
  - apps/cpython/src/cpython.cp:83 — `static void buf_putint(string<arena> *b, long v) {`
  - apps/cpython/src/cpython.cp:1090 — `static void utf8_push(string<arena> *out, unsigned int cp) {`
- **Arena allocator (stdlib_arena)** (4 site(s))
  - apps/cpython/src/cpython.cp:49 — `if (stdlib_arena_init(&this->mem, bytes, &e) == STDLIB_OK) this->ready = 1;`
  - apps/cpython/src/cpython.cp:56 — `void *p = stdlib_arena_alloc(&this->mem, n, 16, &e);`
  - apps/cpython/src/cpython.cp:63 — `stdlib_arena_do_reset(&this->mem, &e);`
  - apps/cpython/src/cpython.cp:68 — `stdlib_arena_destroy(&this->mem, &e);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** RAII drop() is defined but also invoked explicitly at 6 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace remaining manual allocation in the interpreter with CTL/arena; ensure `AstArena` cleanup is automatic via `drop()`.
- Add nullability annotations on optional AST/value nodes; keep interpreter output and benchmarks unchanged.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cpython/test_cpython.py + corpus
- Python-compat corpus regression
- ASan/leak run; benchmark within 5%

### `credis` — **PARTIAL**

- **Path:** `apps/credis` · **Wave:** Wave 1A — Databases · **LOC:** 7437 · **Effort:** L (6–10 engineer-days)
- **Files inspected (1):** `apps/credis/src/credis.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (730 site(s))
  - apps/credis/src/credis.cp:68 — `CPLUS_NULLABLE char *p;`
  - apps/credis/src/credis.cp:74 — `b->p = (CPLUS_NULLABLE char *)0;`
  - apps/credis/src/credis.cp:81 — `b->p = (CPLUS_NULLABLE char *)0;`
  - apps/credis/src/credis.cp:91 — `char *np = (CPLUS_NULLABLE char *)realloc(b->p, ncap);`
  - apps/credis/src/credis.cp:121 — `char *big = (CPLUS_NULLABLE char *)malloc((size_t)n + 1u);`

**Manual memory management findings:** 178 raw call-site(s) — calloc: 15, free: 114, malloc: 37, realloc: 12.
- malloc — apps/credis/src/credis.cp:121 — `char *big = (CPLUS_NULLABLE char *)malloc((size_t)n + 1u);`
- calloc — apps/credis/src/credis.cp:402 — `d->buckets = (CPLUS_NULLABLE DNode **)calloc((size_t)d->nbuckets, sizeof(DNode *));`
- realloc — apps/credis/src/credis.cp:91 — `char *np = (CPLUS_NULLABLE char *)realloc(b->p, ncap);`
- free — apps/credis/src/credis.cp:80 — `if (b->p) free(b->p);`

**Assessment:** Nullability annotations are present (730 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap value/keyspace/pubsub buffers in RAII classes; allocate per-command scratch from an arena; use CTL `vector`/`string` for arguments.
- Migrate the 178 malloc/realloc/free sites to checked/RAII ownership (the 730 `CPLUS_NULLABLE` annotations are only annotations, not lifetime safety); use `defer` for sockets.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/credis tests (protocol, strings_keys, collections, expiry, persistence, pubsub, server)
- RESP protocol and persistence regression
- ASan/leak run; benchmark within 5%

### `crsync` — **PARTIAL**

- **Path:** `apps/crsync` · **Wave:** Wave 1D — Developer tools · **LOC:** 3757 · **Effort:** M (3–5 engineer-days)
- **Files inspected (6):** `apps/crsync/src/crsync.cp`, `apps/crsync/src/crsync_common.hp`, `apps/crsync/src/crsync_delta.hp`, `apps/crsync/src/crsync_mem.hp`, `apps/crsync/src/crsync_proto.hp`, `apps/crsync/src/crsync_sha256.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (27 site(s))
  - apps/crsync/src/crsync.cp:340 — `CPLUS_NULLABLE char *s = (char *)0;`
  - apps/crsync/src/crsync.cp:407 — `CPLUS_NULLABLE char *msg = (char *)0;`
  - apps/crsync/src/crsync.cp:770 — `CPLUS_NULLABLE const char *name_override) {`
  - apps/crsync/src/crsync.cp:894 — `CPLUS_NULLABLE char *rel = (char *)0;`
  - apps/crsync/src/crsync.cp:897 — `CPLUS_NULLABLE char *full;`

**Manual memory management findings:** 156 raw call-site(s) — free: 154, malloc: 1, realloc: 1.
- malloc — apps/crsync/src/crsync_mem.hp:17 — `void *p = malloc(n > 0 ? n : 1u);`
- realloc — apps/crsync/src/crsync_mem.hp:29 — `void *np = realloc(oldp, n > 0 ? n : 1u);`
- free — apps/crsync/src/crsync.cp:161 — `free(buf);`

**Assessment:** Nullability annotations are present (27 sites) but manual C ownership dominates. Many `free()` calls (154) against few direct allocations indicate allocation wrapper helpers — inspect and migrate those wrappers first.

**Recommended migration:**
- Wrap directory-entry arrays and checksum buffers in RAII classes/CTL `vector`; keep rsync wire semantics.
- Replace manual free paths with `drop`/`defer`, extend the 27 nullability annotations, and benchmark transfer speed.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/crsync/test_crsync.py
- rsync interop/transfer regression
- ASan/leak run

### `csh` — **NO**

- **Path:** `apps/csh` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 7870 · **Effort:** L (6–10 engineer-days)
- **Files inspected (9):** `apps/csh/src/csh_base.hp`, `apps/csh/src/csh_builtin.hp`, `apps/csh/src/csh_exec.hp`, `apps/csh/src/csh_expand.hp`, `apps/csh/src/csh_lex.hp`, `apps/csh/src/csh_line.hp`, `apps/csh/src/csh_main.cp`, `apps/csh/src/csh_parse.hp`, `apps/csh/src/csh_var.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 222 raw call-site(s) — free: 220, malloc: 1, realloc: 1.
- malloc — apps/csh/src/csh_base.hp:45 — `void *p = malloc(n ? n : 1u);`
- realloc — apps/csh/src/csh_base.hp:54 — `void *q = realloc(p, n ? n : 1u);`
- free — apps/csh/src/csh_base.hp:135 — `free(b->data);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+. Many `free()` calls (220) against few direct allocations indicate allocation wrapper helpers — inspect and migrate those wrappers first.

**Recommended migration:**
- Start with RAII for command/buffer ownership and an arena per command; use CTL `vector`/`string` for argv/env.
- Replace the 222 manual `free()` paths incrementally with `drop()`, use `defer` for fd cleanup, and add nullability; preserve POSIX shell behavior via differential tests.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/csh/test_csh.py + fixtures
- POSIX shell differential tests
- ASan/leak run over pipelines/functions/errors

### `cshell-parser` — **YES**

- **Path:** `apps/cshell-parser` · **Wave:** Wave 1B — Shells & coreutils · **LOC:** 3464 · **Effort:** S (1–2 engineer-days)
- **Files inspected (6):** `apps/cshell-parser/src/cshell.hp`, `apps/cshell-parser/src/cshell_ast.hp`, `apps/cshell-parser/src/cshell_core.hp`, `apps/cshell-parser/src/cshell_lexer.hp`, `apps/cshell-parser/src/cshell_parser.cp`, `apps/cshell-parser/src/cshell_print.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class ShellArena` — apps/cshell-parser/src/cshell_core.hp:49
  - `ShellArena()` constructor — apps/cshell-parser/src/cshell_core.hp:53
  - `drop()` definition — apps/cshell-parser/src/cshell_core.hp:73
- **Arena allocator (stdlib_arena)** (4 site(s))
  - apps/cshell-parser/src/cshell_core.hp:56 — `if (stdlib_arena_init(&this->mem, bytes, &e) == STDLIB_OK) this->ready = 1;`
  - apps/cshell-parser/src/cshell_core.hp:63 — `void *p = stdlib_arena_alloc(&this->mem, n, 16, &e);`
  - apps/cshell-parser/src/cshell_core.hp:70 — `stdlib_arena_do_reset(&this->mem, &e);`
  - apps/cshell-parser/src/cshell_core.hp:75 — `stdlib_arena_destroy(&this->mem, &e);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** drop() implementations are present with no explicit .drop() call sites; cleanup relies on compiler RAII. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Convert `OutBuf` to CTL `string<arena>` or an RAII class; add nullability on `Slice` pointers (nullable when `len == 0`).
- Keep arena lifetime explicit; add drop/reset tests for parse/free cycles.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cshell-parser/test_cshell_parser.py + golden files
- lexer/parser golden output
- ASan/leak run over repeated parses

### `csql-parser` — **YES**

- **Path:** `apps/csql-parser` · **Wave:** Wave 1A — Databases · **LOC:** 4887 · **Effort:** S (1–2 engineer-days)
- **Files inspected (6):** `apps/csql-parser/src/csql.hp`, `apps/csql-parser/src/csql_ast.hp`, `apps/csql-parser/src/csql_core.hp`, `apps/csql-parser/src/csql_lexer.hp`, `apps/csql-parser/src/csql_parser.cp`, `apps/csql-parser/src/csql_print.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class SqlArena` — apps/csql-parser/src/csql_core.hp:55
  - `SqlArena()` constructor — apps/csql-parser/src/csql_core.hp:59
- **Arena allocator (stdlib_arena)** (3 site(s))
  - apps/csql-parser/src/csql_core.hp:62 — `if (stdlib_arena_init(&this->mem, bytes, &e) == STDLIB_OK) this->ready = 1;`
  - apps/csql-parser/src/csql_core.hp:69 — `void *p = stdlib_arena_alloc(&this->mem, n, 16, &e);`
  - apps/csql-parser/src/csql_core.hp:76 — `stdlib_arena_do_reset(&this->mem, &e);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Add a missing `drop()` to `SqlArena` (or wrap it in an RAII owner) to guarantee arena cleanup.
- Replace `OutBuf` with CTL `string<arena>`; add nullability on nullable AST node pointers; keep golden output identical.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/csql-parser/test_csql_parser.py + golden files
- parser golden output
- ASan/leak run

### `csqlite` — **PARTIAL**

- **Path:** `apps/csqlite` · **Wave:** Wave 1A — Databases · **LOC:** 9611 · **Effort:** L (6–10 engineer-days)
- **Files inspected (7):** `apps/csqlite/src/btree.hp`, `apps/csqlite/src/csqlite.cp`, `apps/csqlite/src/csqlite_lib.cp`, `apps/csqlite/src/engine.hp`, `apps/csqlite/src/pager.hp`, `apps/csqlite/src/sql.hp`, `apps/csqlite/src/util.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class Buf` — apps/csqlite/src/util.hp:37
  - `Buf()` constructor — apps/csqlite/src/util.hp:42
  - `drop()` definition — apps/csqlite/src/util.hp:48
  - 32 explicit `.drop()` call sites (e.g. apps/csqlite/src/csqlite.cp:173)
- **Nullability annotations (CPLUS_NULLABLE)** (6 site(s))
  - apps/csqlite/src/csqlite.cp:726 — `CPLUS_NULLABLE char *err = 0;`
  - apps/csqlite/src/csqlite.cp:756 — `CPLUS_NULLABLE char *err = 0;`
  - apps/csqlite/src/csqlite.cp:833 — `static CPLUS_NULLABLE char *cli_read_file(const char *path) {`
  - apps/csqlite/src/csqlite.cp:869 — `CPLUS_NULLABLE const char *dbpath = 0;`
  - apps/csqlite/src/pager.hp:420 — `CPLUS_NULLABLE const char *crash_j = getenv("CSQLITE_CRASH_AFTER_JOURNAL");`

**Manual memory management findings:** 205 raw call-site(s) — calloc: 8, free: 121, malloc: 73, realloc: 3.
- malloc — apps/csqlite/src/csqlite.cp:67 — `r->rows = (CliCell **)malloc(sizeof(CliCell *));`
- calloc — apps/csqlite/src/engine.hp:4182 — `csqlite_stmt *stmt = (csqlite_stmt *)calloc(1, sizeof(csqlite_stmt));`
- realloc — apps/csqlite/src/csqlite.cp:63 — `CliCell **nr = (CliCell **)realloc(r->rows, sizeof(CliCell *) * (size_t)ncap);`
- free — apps/csqlite/src/csqlite.cp:49 — `if (r->rows[i][c].text != (char *)0) free(r->rows[i][c].text);`

**Assessment:** Nullability annotations are present (6 sites) but manual C ownership dominates. Modern class/RAII constructs exist but are small/peripheral relative to the C-style implementation.

**Recommended migration:**
- Convert the custom `AstArena` struct to `stdlib_arena` behind an RAII class with `drop()`, and remove explicit `Buf.drop()` calls in favour of scope RAII.
- Migrate page/key/value ownership (205 malloc/free sites) to RAII buffers and CTL `vector`/arena per query; keep the on-disk SQLite format and C API ABI intact.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/csqlite tests (SQL, transactions, constraints, concurrency, C API)
- SQLite file/C-API compatibility
- ASan/leak run; benchmark within 5%

### `cssh` — **PARTIAL**

- **Path:** `apps/cssh` · **Wave:** Wave 1C — Networking · **LOC:** 5316 · **Effort:** M (3–5 engineer-days)
- **Files inspected (10):** `apps/cssh/src/cssh.cp`, `apps/cssh/src/cssh_config.hp`, `apps/cssh/src/cssh_crypto.hp`, `apps/cssh/src/cssh_keys.hp`, `apps/cssh/src/cssh_known.hp`, `apps/cssh/src/cssh_selftest.hp`, `apps/cssh/src/cssh_session.hp`, `apps/cssh/src/cssh_sftp.hp`, `apps/cssh/src/cssh_transport.hp`, `apps/cssh/src/cssh_util.hp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (37 site(s))
  - apps/cssh/src/cssh.cp:238 — `struct CsTransport *CPLUS_NULLABLE prev = NULL;`
  - apps/cssh/src/cssh.cp:240 — `struct CsTransport *CPLUS_NULLABLE first = NULL;`
  - apps/cssh/src/cssh.cp:841 — `struct CsTransport *CPLUS_NULLABLE tr = NULL;`
  - apps/cssh/src/cssh.cp:842 — `struct CsTransport *CPLUS_NULLABLE proxy = NULL;`
  - apps/cssh/src/cssh_keys.hp:93 — `CPLUS_NULLABLE const unsigned char *ciphername = NULL;`

**Manual memory management findings:** 37 raw call-site(s) — free: 35, malloc: 1, realloc: 1.
- malloc — apps/cssh/src/cssh_util.hp:22 — `void *p = malloc(n == 0 ? 1 : n);`
- realloc — apps/cssh/src/cssh_util.hp:31 — `void *q = realloc(p, n == 0 ? 1 : n);`
- free — apps/cssh/src/cssh.cp:195 — `free(tr);`

**Assessment:** Nullability annotations are present (37 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap crypto/SSH channel buffers and key material in RAII classes with `drop()`; use an arena per session.
- Use `defer` for fd/socket cleanup and complete the 37 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cssh/test_cssh.py + ssh_test_server
- SSH handshake/channel regression
- ASan/leak run

### `cstudio` — **PARTIAL**

- **Path:** `apps/cstudio` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 4883 · **Effort:** M (3–5 engineer-days)
- **Files inspected (4):** `apps/cstudio/src/main.cp`, `apps/cstudio/src/studio_core.cp`, `apps/cstudio/src/studio_gui.cp`, `apps/cstudio/src/studio_proc.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (56 site(s))
  - apps/cstudio/src/main.cp:31 — `CPLUS_NULLABLE char *buf = studio_slurp(file, &got);`
  - apps/cstudio/src/main.cp:60 — `CPLUS_NULLABLE char *buf = studio_slurp(file, &got);`
  - apps/cstudio/src/main.cp:127 — `CPLUS_NULLABLE StudioDoc *d = studio_doc_new();`
  - apps/cstudio/src/main.cp:184 — `CPLUS_NULLABLE StudioDoc *d = studio_doc_new();`
  - apps/cstudio/src/main.cp:205 — `CPLUS_NULLABLE StudioDoc *d = studio_doc_new();`

**Manual memory management findings:** 94 raw call-site(s) — calloc: 1, free: 59, malloc: 33, realloc: 1.
- malloc — apps/cstudio/src/main.cp:66 — `StudioToken *toks = (StudioToken *)malloc(sizeof(StudioToken) * (size_t)max_tokens);`
- calloc — apps/cstudio/src/studio_core.cp:123 — `CPLUS_NULLABLE StudioDoc *d = (CPLUS_NULLABLE StudioDoc *)calloc(1, sizeof(StudioDoc));`
- realloc — apps/cstudio/src/studio_core.cp:146 — `CPLUS_NULLABLE char *nb = (CPLUS_NULLABLE char *)realloc(d->data, (size_t)cap);`
- free — apps/cstudio/src/main.cp:38 — `free(buf);`

**Assessment:** Nullability annotations are present (56 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap document/undo/asset buffers in RAII classes; use CTL `vector`/`string<arena>` for text and media storage.
- Replace manual malloc/free with the checked allocator; `defer` SDL resources; extend the 56 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cstudio/test_cstudio.py
- editing/save golden outputs
- ASan/leak run

### `ctmux` — **PARTIAL**

- **Path:** `apps/ctmux` · **Wave:** Wave 1D — Developer tools · **LOC:** 4418 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/ctmux/src/ctmux.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class TermGuard` — apps/ctmux/src/ctmux.cp:3488
  - `TermGuard()` constructor — apps/ctmux/src/ctmux.cp:3492
  - `drop()` definition — apps/ctmux/src/ctmux.cp:3497
  - 1 explicit `.drop()` call sites (e.g. apps/ctmux/src/ctmux.cp:3627)
- **Nullability annotations (CPLUS_NULLABLE)** (3 site(s))
  - apps/ctmux/src/ctmux.cp:1091 — `static CPLUS_NULLABLE Window *session_cur_window(SessionState *s) {`
  - apps/ctmux/src/ctmux.cp:1099 — `static CPLUS_NULLABLE Pane *window_active_pane(Window *w) {`
  - apps/ctmux/src/ctmux.cp:4357 — `CPLUS_NULLABLE const char *mapped = (const char *)0;`
- **Checked allocator (stdlib_alloc / stdlib_release)** (31 site(s))
  - apps/ctmux/src/ctmux.cp:82 — `char *copy = (char *)stdlib_alloc(n + 1u);`
  - apps/ctmux/src/ctmux.cp:102 — `stdlib_release(b->data);`
  - apps/ctmux/src/ctmux.cp:114 — `char *grown = (char *)stdlib_realloc(b->data, next);`
  - apps/ctmux/src/ctmux.cp:289 — `stdlib_release(p->hist[i]);`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.
- Checked-allocator sites: 31 (e.g. apps/ctmux/src/ctmux.cp:82)

**Assessment:** Nullability annotations are present (3 sites) but manual C ownership dominates. Uses the checked allocator (31 sites) but no RAII/CTL lifetime layer. Modern class/RAII constructs exist but are small/peripheral relative to the C-style implementation.

**Recommended migration:**
- Extend the `TermGuard` RAII pattern to pane/session buffers and pty descriptors; remove the explicit `.drop()` call.
- Move pane lists/output buffers to CTL/checked allocation; use `defer` and add nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ctmux/test_ctmux.py
- terminal multiplexing regression
- ASan/leak run

### `ctools` — **NO**

- **Path:** `apps/ctools` · **Wave:** Wave 1D — Developer tools · **LOC:** 947 · **Effort:** S (1–2 engineer-days)
- **Files inspected (2):** `apps/ctools/src/ctools.cp`, `apps/ctools/src/shim_template.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+. Very little dynamic allocation; any modest static ownership still uses C-style helpers.

**Recommended migration:**
- Use RAII classes and CTL strings for the tool dispatcher; add `defer` for output cleanup and `CPLUS_NULLABLE` on optional arguments.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ctools/test_ctools.py + differential/suite
- tool output regression
- ASan/leak run

### `ctreesitter` — **PARTIAL**

- **Path:** `apps/ctreesitter` · **Wave:** Wave 1D — Developer tools · **LOC:** 5728 · **Effort:** M (3–5 engineer-days)
- **Files inspected (8):** `apps/ctreesitter/src/ct_embedded.hp`, `apps/ctreesitter/src/ct_grammar.hp`, `apps/ctreesitter/src/ct_highlight.hp`, `apps/ctreesitter/src/ct_parse.hp`, `apps/ctreesitter/src/ct_query.hp`, `apps/ctreesitter/src/ct_regex.hp`, `apps/ctreesitter/src/ct_tree.hp`, `apps/ctreesitter/src/ctreesitter.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (32 site(s))
  - apps/ctreesitter/src/ctreesitter.cp:114 — `static CPLUS_NULLABLE const char *grammar_from_ext(const char *path) {`
  - apps/ctreesitter/src/ctreesitter.cp:151 — `CPLUS_NULLABLE char *src = (char *)0;`
  - apps/ctreesitter/src/ctreesitter.cp:222 — `static CPLUS_NULLABLE const char *next_arg(int argc, char **argv, int *i, const char *flag) {`
  - apps/ctreesitter/src/ctreesitter.cp:234 — `CPLUS_NULLABLE const char *file = (const char *)0;`
  - apps/ctreesitter/src/ctreesitter.cp:235 — `CPLUS_NULLABLE const char *gspec = (const char *)0;`

**Manual memory management findings:** 133 raw call-site(s) — calloc: 2, free: 109, malloc: 18, realloc: 1, strdup: 3.
- malloc — apps/ctreesitter/src/ct_grammar.hp:95 — `char *p = (char *)malloc(n + 1);`
- calloc — apps/ctreesitter/src/ct_grammar.hp:541 — `CtAlt *alt = (CtAlt *)calloc(1, sizeof(CtAlt));`
- realloc — apps/ctreesitter/src/ct_regex.hp:24 — `void *next = realloc(ptr, size);`
- free — apps/ctreesitter/src/ct_grammar.hp:111 — `free(g->syms[i].name);`
- strdup — apps/ctreesitter/src/ctreesitter.cp:368 — `qtext = strdup(qfile == (const char *)0 ? inline_q : inline_q);`

**Assessment:** Nullability annotations are present (32 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap tree/node/query buffers in RAII classes with `drop()`; allocate parse data from an arena and use CTL `vector` for node lists.
- Replace 133 malloc/free sites with the checked allocator, use `defer` for file reads, and extend the 32 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/ctreesitter tests (CLI, incremental, queries)
- parse/query golden outputs
- ASan/leak run

### `cvi` — **PARTIAL**

- **Path:** `apps/cvi` · **Wave:** Wave 1D — Developer tools · **LOC:** 7455 · **Effort:** M (3–5 engineer-days)
- **Files inspected (8):** `apps/cvi/src/cvi_buf.hp`, `apps/cvi/src/cvi_editor.hp`, `apps/cvi/src/cvi_regex.hp`, `apps/cvi/src/cvi_render.hp`, `apps/cvi/src/cvi_syntax.hp`, `apps/cvi/src/cvi_term.hp`, `apps/cvi/src/cvi_util.hp`, `apps/cvi/src/main.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (35 site(s))
  - apps/cvi/src/cvi_buf.hp:15 — `CPLUS_NULLABLE char *t;`
  - apps/cvi/src/cvi_buf.hp:21 — `CPLUS_NULLABLE char *text;`
  - apps/cvi/src/cvi_buf.hp:43 — `CPLUS_NULLABLE unsigned char *syn_state;`
  - apps/cvi/src/cvi_buf.hp:75 — `CPLUS_NULLABLE char *np = (CPLUS_NULLABLE char *)malloc((size_t)ncap);`
  - apps/cvi/src/cvi_buf.hp:75 — `CPLUS_NULLABLE char *np = (CPLUS_NULLABLE char *)malloc((size_t)ncap);`

**Manual memory management findings:** 38 raw call-site(s) — free: 29, malloc: 8, realloc: 1.
- malloc — apps/cvi/src/cvi_buf.hp:75 — `CPLUS_NULLABLE char *np = (CPLUS_NULLABLE char *)malloc((size_t)ncap);`
- realloc — apps/cvi/src/cvi_util.hp:58 — `CPLUS_NULLABLE void *p = realloc(old, n > 0 ? n : 1);`
- free — apps/cvi/src/cvi_buf.hp:65 — `if (l->t != NULL) free(l->t);`

**Assessment:** Nullability annotations are present (35 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap editor buffer/line storage in RAII classes and CTL `vector`/`string<arena>`; remove manual free paths.
- Extend the 35 nullability annotations over optional positions; use `defer` for screen/file cleanup.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cvi/test_cvi.py
- editor golden tests
- ASan/leak run

### `cwget` — **NO**

- **Path:** `apps/cwget` · **Wave:** Wave 1C — Networking · **LOC:** 3250 · **Effort:** S (1–2 engineer-days)
- **Files inspected (11):** `apps/cwget/src/cwget.cp`, `apps/cwget/src/download.hp`, `apps/cwget/src/options.hp`, `apps/cwget/src/plan.hp`, `apps/cwget/src/progress.hp`, `apps/cwget/src/selftest.hp`, `apps/cwget/src/sha256.hp`, `apps/cwget/src/state.hp`, `apps/cwget/src/transfer.hp`, `apps/cwget/src/url.hp`, `apps/cwget/src/util.hp`

**Modern C+ features found:**

- None found — no matching class/constructor/drop, CTL, arena/datastack/pool, defer, try/catch, nullability annotation or checked-allocator use.

**Manual memory management findings:** 5 raw call-site(s) — free: 2, malloc: 1, realloc: 2.
- malloc — apps/cwget/src/util.hp:66 — `sb->data = (char *)malloc(64u);`
- realloc — apps/cwget/src/options.hp:147 — `Job *grown = (Job *)realloc(o->jobs, (size_t)next * sizeof(Job));`
- free — apps/cwget/src/options.hp:87 — `free(o->jobs);`

**Assessment:** No modern C+ constructs found (no class/constructor/drop, CTL, arena/datastack/pool, defer/try-catch, nullability annotations, or checked allocator); the source is plain C-compatible code compiled by c+.

**Recommended migration:**
- Wrap URL/header/body buffers in RAII classes; use CTL `string<arena>` for response bodies; `defer` socket cleanup; nullable annotations on optional headers.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cwget/test_cwget.py + range_server
- HTTP range/resume regression
- ASan/leak run

### `cwireshark` — **YES**

- **Path:** `apps/cwireshark` · **Wave:** Wave 1C — Networking · **LOC:** 7511 · **Effort:** M (3–5 engineer-days)
- **Files inspected (11):** `apps/cwireshark/src/analyze.hp`, `apps/cwireshark/src/capture.hp`, `apps/cwireshark/src/common.hp`, `apps/cwireshark/src/cwireshark.cp`, `apps/cwireshark/src/dissect.hp`, `apps/cwireshark/src/filter.hp`, `apps/cwireshark/src/follow.hp`, `apps/cwireshark/src/pcap.hp`, `apps/cwireshark/src/selftest.hp`, `apps/cwireshark/src/store.hp`, `apps/cwireshark/src/tui.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (1 site(s))
  - `class Filter` — apps/cwireshark/src/filter.hp:556
- **resource struct RAII** (5 site(s))
  - `resource struct Capture` — apps/cwireshark/src/capture.hp:34
  - `resource struct Buf` — apps/cwireshark/src/common.hp:184
  - `resource struct PcapReader` — apps/cwireshark/src/pcap.hp:26
  - `resource struct PcapWriter` — apps/cwireshark/src/pcap.hp:316
  - `resource struct PacketList` — apps/cwireshark/src/store.hp:21
  - `Capture_drop()` — apps/cwireshark/src/capture.hp:49
  - … plus 4 more in the JSON inventory

**Manual memory management findings:** 31 raw call-site(s) — calloc: 1, free: 28, malloc: 1, realloc: 1.
- malloc — apps/cwireshark/src/common.hp:40 — `void *p = malloc(n == 0 ? 1 : n);`
- calloc — apps/cwireshark/src/common.hp:58 — `void *p = calloc(count == 0 ? 1 : count, size == 0 ? 1 : size);`
- realloc — apps/cwireshark/src/common.hp:49 — `void *q = realloc(p, n == 0 ? 1 : n);`
- free — apps/cwireshark/src/analyze.hp:164 — `free(rows);`

**Assessment:** Core types are RAII classes, but 31 raw allocation calls remain inside/around them.

**Recommended migration:**
- Make resource-struct cleanup scope-based: replace the 21 explicit `_drop()` calls with `defer`/RAII and verify no double drops.
- Move `PacketList` storage to CTL `vector<Packet, arena>`; add nullability on optional headers; replace remaining malloc with checked allocation.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cwireshark/test_cwireshark.py + pcapgen
- pcap parse/filter regression
- ASan/leak run over malformed captures

### `cwriter` — **PARTIAL**

- **Path:** `apps/cwriter` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 6563 · **Effort:** M (3–5 engineer-days)
- **Files inspected (6):** `apps/cwriter/src/cwriter_core.cp`, `apps/cwriter/src/cwriter_io.cp`, `apps/cwriter/src/cwriter_layout.cp`, `apps/cwriter/src/cwriter_mem.cp`, `apps/cwriter/src/cwriter_render.cp`, `apps/cwriter/src/main.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (25 site(s))
  - apps/cwriter/src/cwriter_core.cp:80 — `static CPLUS_NULLABLE char *cw_dup(const char *s) {`
  - apps/cwriter/src/cwriter_core.cp:89 — `static CPLUS_NULLABLE char *cw_dupn(const char *s, int n) {`
  - apps/cwriter/src/cwriter_core.cp:839 — `CPLUS_NULLABLE char *cw_read_file(const char *path, int *len_out, char *err, int errsz) {`
  - apps/cwriter/src/cwriter_core.cp:852 — `CPLUS_NULLABLE char *buf = NULL;`
  - apps/cwriter/src/cwriter_core.cp:897 — `CPLUS_NULLABLE char *out = NULL;`

**Manual memory management findings:** 3 raw call-site(s) — free: 1, malloc: 2.
- malloc — apps/cwriter/src/cwriter_mem.cp:13 — `return malloc(n);`
- free — apps/cwriter/src/cwriter_mem.cp:24 — `free(p);`

**Assessment:** Nullability annotations are present (25 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap paragraph/run/document storage in RAII classes; use CTL `vector`/`string<arena>` for text; replace remaining malloc/free.
- Complete the 25 nullability annotations; use `defer` for file cleanup; keep golden outputs identical.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cwriter/test_cwriter.py + golden files
- document export golden output
- ASan/leak run

### `fleam-ide` — **PARTIAL**

- **Path:** `apps/fleam-ide` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 8176 · **Effort:** L (6–10 engineer-days)
- **Files inspected (11):** `apps/fleam-ide/src/fleam_app.hp`, `apps/fleam-ide/src/fleam_core.hp`, `apps/fleam-ide/src/fleam_dap.hp`, `apps/fleam-ide/src/fleam_demo_ui.hp`, `apps/fleam-ide/src/fleam_headless.hp`, `apps/fleam-ide/src/fleam_json.hp`, `apps/fleam-ide/src/fleam_lsp.hp`, `apps/fleam-ide/src/fleam_proc.hp`, `apps/fleam-ide/src/fleam_selftest.hp`, `apps/fleam-ide/src/fleam_ui.hp`, `apps/fleam-ide/src/main.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (383 site(s))
  - apps/fleam-ide/src/fleam_app.hp:139 — `if (a->console.p != (CPLUS_NULLABLE char *)0) {`
  - apps/fleam-ide/src/fleam_app.hp:158 — `static CPLUS_NULLABLE Doc *app_doc(App *a) {`
  - apps/fleam-ide/src/fleam_app.hp:159 — `if (a->ndocs <= 0 || a->active < 0 || a->active >= a->ndocs) return (CPLUS_NULLABLE Doc *)0;`
  - apps/fleam-ide/src/fleam_app.hp:292 — `if (d == (CPLUS_NULLABLE Doc *)0) return;`
  - apps/fleam-ide/src/fleam_app.hp:339 — `if (d == (CPLUS_NULLABLE Doc *)0) return;`

**Manual memory management findings:** 76 raw call-site(s) — calloc: 7, free: 43, malloc: 13, realloc: 13.
- malloc — apps/fleam-ide/src/fleam_core.hp:247 — `buf = (char *)malloc((size_t)n + 1);`
- calloc — apps/fleam-ide/src/fleam_demo_ui.hp:33 — `Ui *u = (Ui *)calloc(1, sizeof(Ui));`
- realloc — apps/fleam-ide/src/fleam_core.hp:58 — `char *np = (char *)realloc(s->p, (size_t)cap);`
- free — apps/fleam-ide/src/fleam_core.hp:50 — `if (s->p != (CPLUS_NULLABLE char *)0) free(s->p);`

**Assessment:** Nullability annotations are present (383 sites) but manual C ownership dominates.

**Recommended migration:**
- Introduce RAII classes for buffers, JSON and LSP/DAP responses; allocate per-request data from an arena and use CTL containers for parse/token data.
- The 383 `CPLUS_NULLABLE` annotations do not provide lifetime safety; replace the 76 manual allocation sites with RAII and use `defer` for SDL cleanup.

**Estimated effort:** L — 6–10 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/fleam-ide tests (core, debug, LSP, UI)
- IDE protocol/UI regression
- ASan/leak run

### `macos-computer-use` — **YES**

- **Path:** `apps/macos-computer-use` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 1512 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/macos-computer-use/src/main.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (2 site(s))
  - `class ArenaBuffer` — apps/macos-computer-use/src/main.cp:62
  - `class WindowList` — apps/macos-computer-use/src/main.cp:98
  - `ArenaBuffer()` constructor — apps/macos-computer-use/src/main.cp:68
  - `WindowList()` constructor — apps/macos-computer-use/src/main.cp:104
  - `drop()` definition — apps/macos-computer-use/src/main.cp:89
  - `drop()` definition — apps/macos-computer-use/src/main.cp:128
- **CTL containers** (23 site(s))
  - apps/macos-computer-use/src/main.cp:37 — `static void text_adds(string<arena> *s, const char *p) {`
  - apps/macos-computer-use/src/main.cp:44 — `static void text_addc(string<arena> *s, char ch) { s->push_back(ch); }`
  - apps/macos-computer-use/src/main.cp:46 — `static const char *text_c(string<arena> *s) {`
  - apps/macos-computer-use/src/main.cp:51 — `static size_t text_len(string<arena> *s) { return s->len(); }`
  - apps/macos-computer-use/src/main.cp:54 — `static void join_args(string<arena> *out, int argc, char **argv, int from) {`
- **Arena allocator (stdlib_arena)** (6 site(s))
  - apps/macos-computer-use/src/main.cp:73 — `if (stdlib_arena_init(&this->mem, capacity, &err) == STDLIB_OK) {`
  - apps/macos-computer-use/src/main.cp:74 — `this->data = (char *)stdlib_arena_alloc(&this->mem, capacity, 16u, &err);`
  - apps/macos-computer-use/src/main.cp:91 — `stdlib_arena_destroy(&this->mem, &err);`
  - apps/macos-computer-use/src/main.cp:110 — `if (stdlib_arena_init(&this->mem, need, &err) == STDLIB_OK) {`
  - apps/macos-computer-use/src/main.cp:111 — `this->items = (mc_window *)stdlib_arena_alloc(&this->mem,`
- **Nullability annotations (CPLUS_NULLABLE)** (3 site(s))
  - apps/macos-computer-use/src/main.cp:1365 — `CPLUS_NULLABLE const char *wsel = nullptr;`
  - apps/macos-computer-use/src/main.cp:1366 — `CPLUS_NULLABLE const char *find = nullptr;`
  - apps/macos-computer-use/src/main.cp:1438 — `CPLUS_NULLABLE const char *code = nullptr;`

**Manual memory management findings:** 5 raw call-site(s) — free: 3, malloc: 2.
- malloc — apps/macos-computer-use/src/main.cp:1070 — `char *buf = (char *)malloc(1u << 18);`
- free — apps/macos-computer-use/src/main.cp:1078 — `free(buf);`

**Assessment:** drop() implementations are present with no explicit .drop() call sites; cleanup relies on compiler RAII. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace the five remaining malloc/free sites with CTL/arena; ensure `ArenaBuffer`/`WindowList` rely on automatic `drop()`; complete nullability.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/macos-computer-use/test_macos_computer_use.py
- window/accessibility behavior regression
- ASan/leak run

### `macos-launcher` — **PARTIAL**

- **Path:** `apps/macos-launcher` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 777 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/macos-launcher/src/launcher_core.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (5 site(s))
  - apps/macos-launcher/src/launcher_core.cp:30 — `static CPLUS_NULLABLE char *lch_pool_dup(LchIndex *idx, const char *s) {`
  - apps/macos-launcher/src/launcher_core.cp:393 — `static int lch_query(const LchIndex *idx, CPLUS_NULLABLE const char *query, int limit, LchHit *out) {`
  - apps/macos-launcher/src/launcher_core.cp:495 — `int launcher_query_into(CPLUS_NULLABLE const char *q, int max, LchHit *out) {`
  - apps/macos-launcher/src/launcher_core.cp:607 — `CPLUS_NULLABLE const char *query = NULL;`
  - apps/macos-launcher/src/launcher_core.cp:714 — `int launcher_run_gui(CPLUS_NULLABLE const char *initial_query) {`

**Manual memory management findings:** 6 raw call-site(s) — calloc: 1, free: 3, malloc: 2.
- malloc — apps/macos-launcher/src/launcher_core.cp:142 — `g_index.pool = (char *)malloc(LCH_POOL_BYTES);`
- calloc — apps/macos-launcher/src/launcher_core.cp:507 — `LchIndex *idx = (LchIndex *)calloc(1, sizeof(LchIndex));`
- free — apps/macos-launcher/src/launcher_core.cp:512 — `free(idx);`

**Assessment:** Nullability annotations are present (5 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap process/application handles in RAII classes; use the checked allocator, `defer` cleanup, and extend the five nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/macos-launcher/test_macos_launcher.py
- launch/quit behavior regression
- ASan/leak run

### `mu` — **YES**

- **Path:** `apps/mu` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 1782 · **Effort:** S (1–2 engineer-days)
- **Files inspected (2):** `apps/mu/src/main.cp`, `apps/mu/src/mu.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (4 site(s))
  - `class SseState` — apps/mu/src/mu.hp:216
  - `class Ring` — apps/mu/src/mu.hp:406
  - `class Socket` — apps/mu/src/mu.hp:495
  - `class ParsedUrl` — apps/mu/src/mu.hp:577
  - `SseState()` constructor — apps/mu/src/mu.hp:230
  - `Ring()` constructor — apps/mu/src/mu.hp:414
  - … plus 4 more in the JSON inventory
- **CTL containers** (2 site(s))
  - apps/mu/src/mu.hp:408 — `vector<size_t, arena> offs;`
  - apps/mu/src/mu.hp:409 — `vector<size_t, arena> lens;`

**Manual memory management findings:** 2 raw call-site(s) — free: 1, malloc: 1.
- malloc — apps/mu/src/mu.hp:1422 — `char *line = (char *)malloc(1 << 20);`
- free — apps/mu/src/mu.hp:1431 — `free(line);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 2 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace the two manual malloc/free sites with CTL/arena; ensure `Socket`/`Ring` cleanup is automatic via `drop()`; add nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/mu/test_mu.py
- SSE/HTTP client golden tests
- ASan/leak run

### `rivet-actors` — **YES**

- **Path:** `apps/rivet-actors` · **Wave:** Wave 1C — Networking · **LOC:** 2695 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/rivet-actors/src/rivet_actors.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Mailbox` — apps/rivet-actors/src/rivet_actors.cp:135
  - `class ConnTable` — apps/rivet-actors/src/rivet_actors.cp:192
  - `class Runtime` — apps/rivet-actors/src/rivet_actors.cp:334
  - `Mailbox()` constructor — apps/rivet-actors/src/rivet_actors.cp:138
  - `drop()` definition — apps/rivet-actors/src/rivet_actors.cp:172
  - `drop()` definition — apps/rivet-actors/src/rivet_actors.cp:360
  - … plus 1 more in the JSON inventory
- **CTL containers** (28 site(s))
  - apps/rivet-actors/src/rivet_actors.cp:136 — `vector<MailEntry, arena> q;`
  - apps/rivet-actors/src/rivet_actors.cp:436 — `static void sb_adds(string<arena> *s, const char *p) { s->append(p); }`
  - apps/rivet-actors/src/rivet_actors.cp:437 — `static void sb_addc(string<arena> *s, char c) {`
  - apps/rivet-actors/src/rivet_actors.cp:443 — `static void sb_addint(string<arena> *s, long v) {`
  - apps/rivet-actors/src/rivet_actors.cp:450 — `static void json_quote(string<arena> *s, const char *p) {`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** RAII drop() is defined but also invoked explicitly at 14 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace remaining manual buffer handling with arena/CTL; ensure `Mailbox` drops automatically; add nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/rivet-actors/test_rivet_actors.py
- actor messaging regression
- ASan/leak run

### `sewing-pattern` — **PARTIAL**

- **Path:** `apps/sewing-pattern` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 954 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/sewing-pattern/src/cloth_core.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (3 site(s))
  - apps/sewing-pattern/src/cloth_core.cp:20 — `static CPLUS_NULLABLE void *sew_alloc(Cloth *c, size_t bytes) {`
  - apps/sewing-pattern/src/cloth_core.cp:831 — `CPLUS_NULLABLE const char *svg_path = NULL;`
  - apps/sewing-pattern/src/cloth_core.cp:832 — `CPLUS_NULLABLE const char *json_path = NULL;`

**Manual memory management findings:** 2 raw call-site(s) — free: 1, malloc: 1.
- malloc — apps/sewing-pattern/src/cloth_core.cp:38 — `c->arena = (unsigned char *)malloc(SEW_ARENA_BYTES);`
- free — apps/sewing-pattern/src/cloth_core.cp:30 — `if (c->arena != NULL) free(c->arena);`

**Assessment:** Nullability annotations are present (3 sites) but manual C ownership dominates.

**Recommended migration:**
- Replace the custom fixed-buffer arena struct with a scoped `stdlib_arena` policy (or document the fixed stack buffer as intentional), wrap cloth state in an RAII class, and complete nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/sewing-pattern/test_sewing_pattern.py
- cloth selftest output
- ASan/leak run

### `cody` — **PARTIAL**

- **Path:** `apps/cody` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 7995 · **Effort:** M (3–5 engineer-days)
- **Files inspected (5):** `apps/cody/src/cody_engine.hp`, `apps/cody/src/cody_core.hp`, `apps/cody/src/cody_ui.cp`, `apps/cody/src/cody_sdl.hp`, `apps/cody/src/cody_core.cp`
- **Re-audited 2026-12-26 (Cody rename + modern C+ pass)** — the core moved to `cody_engine.hp` so the same source also compiles to wasm32 (`apps/cody/wasm/`).

**Modern C+ features found:**

- **Classes + `drop()` RAII** (2) — `CodyDocRef` (`cody_core.hp:281`) owns a document handle per scope; `SdlSession` (`cody_sdl.hp:12`) owns the SDL window + renderer and tears them down in `drop()` on every return from `cody_run_gui`.
  - apps/cody/src/cody_core.hp:281 — `class CodyDocRef {`
  - apps/cody/src/cody_sdl.hp:12 — `class SdlSession {`
- **Nullability annotations (CPLUS_NULLABLE)** (183 site(s)) across the engine, header, UI and SDL session.

**Manual memory management findings:** 176 raw call-site(s) — the document, its piece/line/undo arrays and the UI caches are still plain `malloc`/`realloc`/`free` behind the public C-ABI core API (the wasm build shares this code, so CTL container policies are not used in the engine).

**Assessment:** RAII classes with constructor + `drop()` are now used for the document guard and the SDL session, and nullability annotations are complete; allocation of the document's own arrays is still manual C ownership (kept because the same source compiles with the freestanding wasm libc).

**Recommended migration:**
- Move the document arrays into a C+ class owning CTL `vector`/`string<arena>` once the wasm libc provides the arena policy (or keep a wasm-specific allocator shim).
- Use `defer` for remaining raw handles (open file descriptors) in the file I/O helpers.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/cody/test_cody.py
- tests/wasm/smoke.mjs + tests/wasm/cody_browser.mjs (browser build)
- UI/render golden outputs
- ASan/leak run

### `stillroom-backend` — **YES**

- **Path:** `apps/stillroom-backend` · **Wave:** Wave 1C — Networking · **LOC:** 3709 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/stillroom-backend/src/stillroom.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (4 site(s))
  - `class Json` — apps/stillroom-backend/src/stillroom.cp:719
  - `class RequestArena` — apps/stillroom-backend/src/stillroom.cp:775
  - `class Store` — apps/stillroom-backend/src/stillroom.cp:843
  - `class Stillroom` — apps/stillroom-backend/src/stillroom.cp:1589
  - `Json()` constructor — apps/stillroom-backend/src/stillroom.cp:722
  - `RequestArena()` constructor — apps/stillroom-backend/src/stillroom.cp:784
  - … plus 6 more in the JSON inventory
- **CTL containers** (1 site(s))
  - apps/stillroom-backend/src/stillroom.cp:720 — `string<arena> s;`
- **Arena allocator (stdlib_arena)** (6 site(s))
  - apps/stillroom-backend/src/stillroom.cp:792 — `if (stdlib_arena_init(&this->arena, cap, &e) == STDLIB_OK) {`
  - apps/stillroom-backend/src/stillroom.cp:801 — `char *p = (char *)stdlib_arena_alloc(&this->arena, n, 8, &e);`
  - apps/stillroom-backend/src/stillroom.cp:806 — `size_t used = stdlib_arena_used(&this->arena);`
  - apps/stillroom-backend/src/stillroom.cp:821 — `stdlib_arena_do_reset(&this->arena, &e);`
  - apps/stillroom-backend/src/stillroom.cp:826 — `size_t used(void) { return stdlib_arena_used(&this->arena); }`
- **Nullability annotations (CPLUS_NULLABLE)** (2 site(s))
  - apps/stillroom-backend/src/stillroom.cp:799 — `CPLUS_NULLABLE char *alloc(size_t n) {`
  - apps/stillroom-backend/src/stillroom.cp:811 — `CPLUS_NULLABLE char *strndup(const char *s, size_t n) {`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** RAII drop() is defined but also invoked explicitly at 15 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace remaining raw allocation with arena/CTL; remove explicit `.drop()` calls where scope RAII applies; add nullability on request fields.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/stillroom-backend/test_stillroom.py
- HTTP API regression
- ASan/leak run

### `theos-reader` — **PARTIAL**

- **Path:** `apps/theos-reader` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 829 · **Effort:** S (1–2 engineer-days)
- **Files inspected (1):** `apps/theos-reader/src/theos_core.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (5 site(s))
  - apps/theos-reader/src/theos_core.cp:29 — `static CPLUS_NULLABLE void *theos_arena_alloc(TheosArena *a, size_t n) {`
  - apps/theos-reader/src/theos_core.cp:93 — `static CPLUS_NULLABLE TheosLine *theos_line_at(const Theos *t, uint32_t i) {`
  - apps/theos-reader/src/theos_core.cp:296 — `static int theos_search_all(Theos *t, CPLUS_NULLABLE const char *term, int *out, int max_out) {`
  - apps/theos-reader/src/theos_core.cp:748 — `CPLUS_NULLABLE const char *file = NULL;`
  - apps/theos-reader/src/theos_core.cp:749 — `CPLUS_NULLABLE const char *search = NULL;`

**Manual memory management findings:** 13 raw call-site(s) — calloc: 1, free: 8, malloc: 4.
- malloc — apps/theos-reader/src/theos_core.cp:35 — `TheosArenaPage *p = (TheosArenaPage *)malloc(sizeof(TheosArenaPage));`
- calloc — apps/theos-reader/src/theos_core.cp:108 — `TheosLinePage *np = (TheosLinePage *)calloc(1, sizeof(TheosLinePage));`
- free — apps/theos-reader/src/theos_core.cp:39 — `free(p);`

**Assessment:** Nullability annotations are present (5 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap theme-tree/string buffers in RAII classes; use the checked allocator, `defer` file cleanup, and extend the five nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/theos-reader/test_theos_reader.py
- theme view golden outputs
- ASan/leak run

### `tic-tac-toe` — **YES**

- **Path:** `apps/tic-tac-toe` · **Wave:** Wave 2 — Desktop / apps · **LOC:** 1866 · **Effort:** S (1–2 engineer-days)
- **Files inspected (5):** `apps/tic-tac-toe/src/core.cp`, `apps/tic-tac-toe/src/game.hp`, `apps/tic-tac-toe/src/main.cp`, `games/common/fb.hp`, `games/common/stage.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class TicTacToeGame` — apps/tic-tac-toe/src/game.hp:344
  - `class Framebuffer` — games/common/fb.hp:12
  - `class Stage` — games/common/stage.hp:53
  - `TicTacToeGame()` constructor — apps/tic-tac-toe/src/game.hp:406
  - `Framebuffer()` constructor — games/common/fb.hp:17
  - `Framebuffer()` constructor — games/common/fb.hp:24
  - … plus 4 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (12 site(s))
  - apps/tic-tac-toe/src/game.hp:23 — `#ifndef CPLUS_NULLABLE`
  - apps/tic-tac-toe/src/game.hp:24 — `#define CPLUS_NULLABLE`
  - apps/tic-tac-toe/src/game.hp:232 — `static inline int ttt_winner_line(const int *b, CPLUS_NULLABLE int *out_line) {`
  - apps/tic-tac-toe/src/game.hp:255 — `static int ttt_minimax(int *b, int player, int depth, CPLUS_NULLABLE long *nodes) {`
  - apps/tic-tac-toe/src/game.hp:289 — `static int ttt_pick_move(int *b, int difficulty, CPLUS_NULLABLE unsigned *rng, CPLUS_NULLABLE long *nodes) {`

**Manual memory management findings:** 6 raw call-site(s) — free: 3, malloc: 3.
- malloc — games/common/fb.hp:20 — `this->px = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));`
- free — games/common/fb.hp:32 — `free(this->px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 1 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 6 raw allocation calls remain inside/around them.

**Recommended migration:**
- Move from explicit `ui.drop()` and manual buffers to full scope RAII; add nullability on nullable board/AI pointers.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/tic-tac-toe/test_tic_tac_toe.py
- gameplay/selftest regression
- ASan/leak run

### `uq` — **YES**

- **Path:** `apps/uq` · **Wave:** Wave 1D — Developer tools · **LOC:** 7006 · **Effort:** M (3–5 engineer-days)
- **Files inspected (1):** `apps/uq/src/uq.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Buf` — apps/uq/src/uq.cp:69
  - `class Doc` — apps/uq/src/uq.cp:157
  - `class YDoc` — apps/uq/src/uq.cp:930
  - `Buf()` constructor — apps/uq/src/uq.cp:76
  - `Doc()` constructor — apps/uq/src/uq.cp:161
  - `YDoc()` constructor — apps/uq/src/uq.cp:933
  - … plus 4 more in the JSON inventory
- **CTL containers** (1 site(s))
  - apps/uq/src/uq.cp:931 — `vector<YLine, arena> lines;`
- **Datastack allocator (stdlib_datastack)** (6 site(s))
  - apps/uq/src/uq.cp:82 — `if (stdlib_datastack_init_vm(&this->stack, 64u * 1024u * 1024u, &e) == STDLIB_OK)`
  - apps/uq/src/uq.cp:88 — `if (this->active) stdlib_datastack_destroy(&this->stack, &e);`
  - apps/uq/src/uq.cp:107 — `void *next = stdlib_datastack_realloc(&this->stack, this->data, old_bytes, ncap + 1u, 16u, &e);`
  - apps/uq/src/uq.cp:164 — `if (stdlib_datastack_init_vm(&this->store, 512u * 1024u * 1024u, &e) == STDLIB_OK)`
  - apps/uq/src/uq.cp:170 — `if (this->active) stdlib_datastack_destroy(&this->store, &e);`
- **Nullability annotations (CPLUS_NULLABLE)** (71 site(s))
  - apps/uq/src/uq.cp:349 — `static CPLUS_NULLABLE Node *node_get(Node *obj, const char *key) {`
  - apps/uq/src/uq.cp:397 — `static CPLUS_NULLABLE Node *node_deref(Node *n) {`
  - apps/uq/src/uq.cp:530 — `static CPLUS_NULLABLE Node *jp_value(Src *p, int depth);`
  - apps/uq/src/uq.cp:532 — `static CPLUS_NULLABLE char *jp_string(Src *p) {`
  - apps/uq/src/uq.cp:624 — `static CPLUS_NULLABLE Node *jp_value_inner(Src *p, int depth) {`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** RAII drop() is defined but also invoked explicitly at 5 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Modern containers/allocators are used in core data structures; remaining raw allocation is a migration target.

**Recommended migration:**
- Replace `Buf`'s explicit `.drop()` with scope RAII; keep the datastack policy explicit; extend the 71 nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/uq/test_uq.py + test_fidelity.py
- query fidelity regression
- ASan/leak run

### `doom-cplus` — **PARTIAL**

- **Path:** `games/doom-cplus` · **Wave:** Wave 3 — Games · **LOC:** 2855 · **Effort:** M (3–5 engineer-days)
- **Files inspected (2):** `games/doom-cplus/src/doom.cp`, `games/doom-cplus/src/doom_engine.cp`

**Modern C+ features found:**

- **Nullability annotations (CPLUS_NULLABLE)** (4 site(s))
  - games/doom-cplus/src/doom.cp:10 — `#ifndef CPLUS_NULLABLE`
  - games/doom-cplus/src/doom.cp:11 — `#define CPLUS_NULLABLE`
  - games/doom-cplus/src/doom.cp:292 — `const char * CPLUS_NULLABLE shot_path = NULL;`
  - games/doom-cplus/src/doom.cp:293 — `const char * CPLUS_NULLABLE record_dir = NULL;`

**Manual memory management findings:** 0 raw `malloc`/`calloc`/`realloc`/`free`/`strdup` call sites in the audited files.

**Assessment:** Nullability annotations are present (4 sites) but manual C ownership dominates.

**Recommended migration:**
- Wrap engine allocations and SDL surfaces in RAII classes; use CTL `vector`/arena for level data; extend the four nullability annotations.

**Estimated effort:** M — 3–5 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/doom-cplus/test_doom_cplus.py
- headless frame/engine regression
- ASan/leak run

### `formula-cplus` — **YES**

- **Path:** `games/formula-cplus` · **Wave:** Wave 3 — Games · **LOC:** 5383 · **Effort:** S (1–2 engineer-days)
- **Files inspected (13):** `games/formula-cplus/src/audio.hp`, `games/formula-cplus/src/font.hp`, `games/formula-cplus/src/game.hp`, `games/formula-cplus/src/main.cp`, `games/formula-cplus/src/mathx.hp`, `games/formula-cplus/src/physics.hp`, `games/formula-cplus/src/race.hp`, `games/formula-cplus/src/render.hp`, `games/formula-cplus/src/showroom.hp`, `games/formula-cplus/src/stage.hp`, `games/formula-cplus/src/track.hp`, `games/formula-cplus/src/ui.hp`, `games/formula-cplus/src/world.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Audio` — games/formula-cplus/src/audio.hp:70
  - `class TriMesh` — games/formula-cplus/src/render.hp:20
  - `class Stage` — games/formula-cplus/src/stage.hp:53
  - `Audio()` constructor — games/formula-cplus/src/audio.hp:74
  - `TriMesh()` constructor — games/formula-cplus/src/render.hp:25
  - `Stage()` constructor — games/formula-cplus/src/stage.hp:67
  - … plus 4 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (5 site(s))
  - games/formula-cplus/src/main.cp:200 — `static void render_summary(Game *g, uint32_t *px, int frames, double dt_measure, CPLUS_NULLABLE const char *ppm) {`
  - games/formula-cplus/src/main.cp:213 — `static int headless_frames(int cid, int warm_frames, int frames, uint32_t seed, CPLUS_NULLABLE const char *ppm, int screen) {`
  - games/formula-cplus/src/main.cp:445 — `static int windowed(Game *g, TriMesh *world, TriMesh *scratch, uint32_t *px, CPLUS_NULLABLE const char *shot, double seconds, int mute) {`
  - games/formula-cplus/src/main.cp:519 — `CPLUS_NULLABLE const char *ppm = NULL;`
  - games/formula-cplus/src/main.cp:520 — `CPLUS_NULLABLE const char *shot = NULL;`

**Manual memory management findings:** 10 raw call-site(s) — free: 5, malloc: 5.
- malloc — games/formula-cplus/src/main.cp:217 — `uint32_t *px = (uint32_t *)malloc((size_t)RW * RH * sizeof(uint32_t));`
- free — games/formula-cplus/src/main.cp:250 — `free(px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 11 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 10 raw allocation calls remain inside/around them.

**Recommended migration:**
- Rely on automatic `drop()` instead of explicit `world.drop()`/`scratch.drop()` calls; replace remaining malloc/free with CTL/arena; annotate optional audio/SDL handles.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/formula-cplus/test_formula.py
- headless physics/render regression
- ASan/leak run

### `last-drop` — **YES**

- **Path:** `games/last-drop` · **Wave:** Wave 3 — Games · **LOC:** 3226 · **Effort:** S (1–2 engineer-days)
- **Files inspected (3):** `games/last-drop/src/core.hp`, `games/last-drop/src/main.cp`, `games/last-drop/src/stage.hp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Framebuffer` — games/last-drop/src/core.hp:60
  - `class Game` — games/last-drop/src/core.hp:792
  - `class Stage` — games/last-drop/src/stage.hp:53
  - `Framebuffer()` constructor — games/last-drop/src/core.hp:65
  - `Framebuffer()` constructor — games/last-drop/src/core.hp:72
  - `Stage()` constructor — games/last-drop/src/stage.hp:68
  - … plus 4 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (4 site(s))
  - games/last-drop/src/main.cp:545 — `static int windowed(const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {`
  - games/last-drop/src/main.cp:667 — `CPLUS_NULLABLE const char *ppm = NULL;`
  - games/last-drop/src/main.cp:668 — `CPLUS_NULLABLE const char *shot = NULL;`
  - games/last-drop/src/main.cp:669 — `CPLUS_NULLABLE const char *audio = NULL;`

**Manual memory management findings:** 23 raw call-site(s) — free: 12, malloc: 11.
- malloc — games/last-drop/src/core.hp:68 — `this->px = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));`
- free — games/last-drop/src/core.hp:80 — `free(this->px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 3 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 23 raw allocation calls remain inside/around them.

**Recommended migration:**
- Make `Game`/`Framebuffer` cleanup automatic instead of explicit `drop()`; replace remaining manual malloc/free with the checked allocator/CTL; complete the four nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/last-drop/test_last_drop.py
- headless gameplay/render regression
- ASan/leak run

### `maze-3d` — **YES**

- **Path:** `games/maze-3d` · **Wave:** Wave 3 — Games · **LOC:** 792 · **Effort:** S (1–2 engineer-days)
- **Files inspected (5):** `games/common/fb.hp`, `games/common/stage.hp`, `games/maze-3d/src/core.cp`, `games/maze-3d/src/game.hp`, `games/maze-3d/src/main.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Framebuffer` — games/common/fb.hp:12
  - `class Stage` — games/common/stage.hp:53
  - `class Maze3DGame` — games/maze-3d/src/game.hp:36
  - `Framebuffer()` constructor — games/common/fb.hp:17
  - `Framebuffer()` constructor — games/common/fb.hp:24
  - `Stage()` constructor — games/common/stage.hp:67
  - … plus 3 more in the JSON inventory

**Manual memory management findings:** 6 raw call-site(s) — free: 3, malloc: 3.
- malloc — games/common/fb.hp:20 — `this->px = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));`
- free — games/common/fb.hp:32 — `free(this->px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 1 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 6 raw allocation calls remain inside/around them.

**Recommended migration:**
- Use the `Framebuffer` constructor/`drop()` instead of `fb_init`/`fb_free`; rely on `Stage` RAII; add nullability checks on SDL pointers.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- add tests/maze-3d/test_maze_3d.py (currently missing)
- headless selftest/frame regression
- ASan/leak run

### `pacman` — **YES**

- **Path:** `games/pacman` · **Wave:** Wave 3 — Games · **LOC:** 2836 · **Effort:** S (1–2 engineer-days)
- **Files inspected (5):** `games/common/fb.hp`, `games/common/stage.hp`, `games/pacman/src/core.cp`, `games/pacman/src/game.hp`, `games/pacman/src/main.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Framebuffer` — games/common/fb.hp:12
  - `class Stage` — games/common/stage.hp:53
  - `class PacGame` — games/pacman/src/game.hp:418
  - `Framebuffer()` constructor — games/common/fb.hp:17
  - `Framebuffer()` constructor — games/common/fb.hp:24
  - `Stage()` constructor — games/common/stage.hp:67
  - … plus 4 more in the JSON inventory
- **Nullability annotations (CPLUS_NULLABLE)** (3 site(s))
  - games/pacman/src/main.cp:828 — `CPLUS_NULLABLE const char *shot_path = NULL;`
  - games/pacman/src/main.cp:829 — `CPLUS_NULLABLE const char *sched = NULL;`
  - games/pacman/src/main.cp:830 — `CPLUS_NULLABLE const char *scenario = NULL;`

**Manual memory management findings:** 15 raw call-site(s) — free: 8, malloc: 7.
- malloc — games/common/fb.hp:20 — `this->px = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));`
- free — games/common/fb.hp:32 — `free(this->px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 3 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 15 raw allocation calls remain inside/around them.

**Recommended migration:**
- Use `Framebuffer` RAII; rely on `Stage` drop rather than explicit calls; extend nullability to SDL/audio pointers.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- tests/pacman/test_pacman.py
- headless gameplay regression
- ASan/leak run

### `retro-maze-3d` — **YES**

- **Path:** `games/retro-maze-3d` · **Wave:** Wave 3 — Games · **LOC:** 927 · **Effort:** S (1–2 engineer-days)
- **Files inspected (5):** `games/common/fb.hp`, `games/common/stage.hp`, `games/retro-maze-3d/src/core.cp`, `games/retro-maze-3d/src/game.hp`, `games/retro-maze-3d/src/main.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Framebuffer` — games/common/fb.hp:12
  - `class Stage` — games/common/stage.hp:53
  - `class RetroMazeGame` — games/retro-maze-3d/src/game.hp:43
  - `Framebuffer()` constructor — games/common/fb.hp:17
  - `Framebuffer()` constructor — games/common/fb.hp:24
  - `Stage()` constructor — games/common/stage.hp:67
  - … plus 3 more in the JSON inventory

**Manual memory management findings:** 6 raw call-site(s) — free: 3, malloc: 3.
- malloc — games/common/fb.hp:20 — `this->px = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));`
- free — games/common/fb.hp:32 — `free(this->px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 1 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 6 raw allocation calls remain inside/around them.

**Recommended migration:**
- Use the `Framebuffer` constructor/`drop()` instead of `fb_init`/`fb_free`; rely on `Stage` RAII; add nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- add tests/retro-maze-3d/test_retro_maze_3d.py (currently missing)
- headless frame regression
- ASan/leak run

### `snake` — **YES**

- **Path:** `games/snake` · **Wave:** Wave 3 — Games · **LOC:** 757 · **Effort:** S (1–2 engineer-days)
- **Files inspected (5):** `games/common/fb.hp`, `games/common/stage.hp`, `games/snake/src/core.cp`, `games/snake/src/game.hp`, `games/snake/src/main.cp`

**Modern C+ features found:**

- **RAII classes / constructors / drop()** (3 site(s))
  - `class Framebuffer` — games/common/fb.hp:12
  - `class Stage` — games/common/stage.hp:53
  - `class SnakeGame` — games/snake/src/game.hp:37
  - `Framebuffer()` constructor — games/common/fb.hp:17
  - `Framebuffer()` constructor — games/common/fb.hp:24
  - `Stage()` constructor — games/common/stage.hp:67
  - … plus 3 more in the JSON inventory

**Manual memory management findings:** 6 raw call-site(s) — free: 3, malloc: 3.
- malloc — games/common/fb.hp:20 — `this->px = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));`
- free — games/common/fb.hp:32 — `free(this->px);`

**Assessment:** RAII drop() is defined but also invoked explicitly at 1 call sites (early/manual cleanup); verify scope-based cleanup covers all paths. Core types are RAII classes, but 6 raw allocation calls remain inside/around them.

**Recommended migration:**
- Use the `Framebuffer` constructor/`drop()`; rely on `Stage` RAII; add nullability annotations.

**Estimated effort:** S — 1–2 engineer-days (focused migration + tests).

**Regression tests required:**
- add tests/snake/test_snake.py (currently missing)
- headless gameplay regression
- ASan/leak run

## 5. Caveats

- Static classification only: no migrations were applied in this thread. Build/test status of individual projects is covered by the separate inventory/quality audits.
- `CPLUS_NULLABLE` is an advisory annotation in the 0.3.3-alpha SDK (`include/cplus/cplus.h:20-27` defines it empty); presence of annotations is evidence of adoption intent, not proof of runtime null safety.
- Match counts are occurrences (definitions + uses); they are supporting evidence, not a quality score. Classification was reviewed project by project against the rubric.
- Some projects use allocation wrapper helpers (e.g. `xmalloc`, `CbBuf_drop`) that hide raw `malloc`/`free`; raw site counts can therefore understate manual ownership. This is noted in each affected project.
