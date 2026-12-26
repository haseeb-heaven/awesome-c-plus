# Master Audit — C+ Apps & Games Showcase

**Date:** 2026-12-26
**Repository:** `haseeb-heaven/awesome-c-plus`
**Snapshot:** `develop` @ `d192974` (audit evidence collected at `331799e`, reconciled against `d192974`)
**Machine:** Apple M2 MacBook Pro (macOS arm64, 8 GB), compiler `c+ 0.3.3-alpha`
**Status:** Phase 1 synthesis — consolidates workstreams A1 (inventory/release), A2 (quality/benchmarks), A3 (docs/safety/platform/security/ecosystem) and A4 (Modern C+ adoption) into one register. Companion: [`docs/IMPLEMENTATION_ROADMAP.md`](../IMPLEMENTATION_ROADMAP.md).

This document replaces the provisional A1-only master audit. The detailed evidence lives in the workstream documents linked below; every finding ID in the register maps to one or more of them.

| Workstream | Detailed documents |
| --- | --- |
| A1 — Inventory, release integrity, CI | [PROJECT_INVENTORY.json](PROJECT_INVENTORY.json), [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md) |
| A2 — Application quality, benchmark integrity | [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md), [BENCHMARK_AUDIT.md](BENCHMARK_AUDIT.md), [quality_report.json](quality_report.json) |
| A3 — Docs facts, safety, platform, security, ecosystem | [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md), [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md), [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md), [SECURITY_AUDIT.md](SECURITY_AUDIT.md), [ECOSYSTEM_GAP_ANALYSIS.md](ECOSYSTEM_GAP_ANALYSIS.md) |
| A4 — Modern C+ adoption | [MODERN_CPLUS_AUDIT.md](../MODERN_CPLUS_AUDIT.md), [MODERN_CPLUS_INVENTORY.json](../MODERN_CPLUS_INVENTORY.json), [MODERN_CPLUS_MIGRATION_PLAN.md](../MODERN_CPLUS_MIGRATION_PLAN.md) |

## 1. Executive verdict

The showcase is a large, real, buildable body of work: **75 projects (68 apps + 7 games)**, ~336k LOC of C+ sources, 75/75 release builds that succeed on this Mac, and clean end-to-end runs for the majority of projects. It is **not release-ready** in its current public-facing state.

Four release blockers (P0) stand out:

1. **The published release is not this project.** `v1.0.0` is a 21-project snapshot from the retired category layout, 78 commits behind `develop` at the audit snapshot. It covers 17/75 projects on macOS arm64 and 11/75 on Linux, five README download links 404, and the release binaries are not the binaries committed in `dist/`.
2. **CI cannot fail on a broken build or test.** Both `Build all projects` and `Run all tests` are `continue-on-error: true`; the release workflow silently skips projects that fail to build. A red tree produces green checks.
3. **The test suite is red on this Mac.** `scripts/test-all.sh` reports 61/75 ok, 14 failed: three genuine defects (`cformat`, `stillroom-backend`, `pacman`) and eleven failures caused by GUI tests that are not lock-aware on a locked macOS session.
4. **C+ is oversold as "memory-safe".** The compiler's own documentation states C+ is an experimental alpha and not memory-safe in every situation; 50 of 74 audited build scripts pass `--no-werror`, none uses `--strict`, six Objective-C shims (3,479 LOC) sit outside C+ analysis, and two committed release binaries still link the UBSan runtime.

P1 risks cluster around the compiler pin (`0.3.3-alpha` vs upstream `0.4.0-alpha`, and every sampled project fails to compile under 0.4.0), benchmark headline integrity (one unit bug reports 2.0 MiB as "2,080,768 KB", several headlines mix measurement boundaries or workloads), missing deliverables for three games plus `cedit`'s benchmark, an unreproducible release pipeline, absent supply-chain controls (no SECURITY.md, no SBOM, incomplete licence inventory), and Windows/Linux claims that nothing verifies.

### Headline facts

| Metric | Value | Source |
| --- | ---: | --- |
| Projects | 75 (68 apps, 7 games) incl. `cwasm` | develop @ `d192974` |
| Code LOC (`src/`, snapshot of 74 + `cwasm`) | 335,574 (A1 snapshot) | A1 |
| Test files / test functions | 110 / 3,368 | A1 |
| Screenshots | 209 in `docs/screenshots/` (74 snapshot) | A1 |
| Release build (`scripts/build-all.sh --release`) | 75/75 ok, 468 s | A2 |
| Test suite (`scripts/test-all.sh`) | 61/75 ok, 14 failed, 1,070 s | A2 |
| Benchmarks | 72 `results.md` / 73 `bench.py`; missing for `cedit`, `maze-3d`, `retro-maze-3d`, `snake` | A2 |
| `build.ps1` | 40 functional, 28 explicit unsupported, 2 silent no-ops, 4 missing (snapshot) | A3 |
| `--sanitize=none` in `build.sh` | 71 of 76 current scripts; missing in `cmemcached`, `tic-tac-toe`, `maze-3d`, `retro-maze-3d`, `snake` | rechecked @ `d192974` |
| Release `v1.0.0` assets | 88 checksummed; 17 macOS + 11 Linux project binaries (incl. 16 demo binaries, 44 tarballs) | A1 |
| Compiler pin | repo & SDK `0.3.3-alpha`; upstream latest `0.4.0-alpha` | A1/A3/A4 |
| Modern C+ adoption | 30 YES / 32 PARTIAL / 12 NO (74 projects) | A4 |
| Raw allocation call sites | 3,119 across 55 projects (`malloc`/`calloc`/`realloc`/`free`/`strdup`) | A4 |

## 2. What changed since the audit snapshot

Reconciled on `develop` @ `d192974` (2026-12-26):

- **`cwasm` shipped** (PR #102, issue HAS-31) — the last mission item that was undelivered at audit time. README now says 75 projects / 68 apps / 7 games, matching the tree.
- **Phase 2 production upgrades landed**: `cgimp` browser-playable WASM (#107), `cbrowser` production desktop browser (#109), `smoo` production editor (#110), `theos-reader` production reader (#111).
- Still open and verified on current `develop`: `v1.0.0` release table in root README (18/12 claims, dead links), `continue-on-error` in `.github/workflows/ci.yml`, "memory-safe" wording in `README.md` and `docs/BUILDING.md`, the five release scripts without `--sanitize=none`, `maze-3d`/`retro-maze-3d`/`snake` still without `tests/`, `benchmarks/`, `docs/screenshots/<project>/` and `build.ps1`; `cedit` still without a benchmark. The three games now carry `wasm/` builds and a `.png` screenshot inside `games/<slug>/` (A1-17 still applies).

## 3. Severity model

| Level | Definition | Gate |
| --- | --- | --- |
| **P0 — Release blocker** | Published or documented artifact contradicts the project's core promise; hidden red state; an unsafe claim a reader would rely on. | Must be fixed before any release or public showcase update. |
| **P1 — Must fix (Phase 2)** | False public claim, missing required deliverable, benchmark integrity defect, absent critical control. | Must close in Phase 2. |
| **P2 — Should fix** | Stale or incorrect information, inconsistent methodology, missing hardening. | Schedule in Phase 2/3. |
| **P3 — Hygiene** | Polish, metadata, edge cases. | Best-effort. |

A1 used Critical/High/Medium/Low, A2 used P1–P3, A3 used HIGH/MEDIUM/LOW, A4 used adoption verdicts. They are normalised here to P0–P3.

## 4. Consolidated findings register

`Status` is the state of the finding on `develop` @ `d192974` where it was rechecked; otherwise it reflects the source report.

### P0 — Release blockers

| Master ID | Finding | Sources | Status |
| --- | --- | --- | --- |
| **MA-01** | Release `v1.0.0` is a retired-layout snapshot covering 17/75 macOS and 11/75 Linux projects; 5 README download links 404; release binaries ≠ committed `dist/` binaries (17/17 hashes differ); 44 tarballs carry AppleDouble `._` members. | A1-01, A1-02, A1-03, A1-04, A1-09, A3-PLAT-01, A3-DOC-01, A3-DOC-05, A3-SEC-03, A2-PQ-002 | Open |
| **MA-02** | CI hides failures: `continue-on-error: true` on build and test steps, release workflow skips failed projects and cannot reproduce the published asset set, no coverage/release-consistency assertions, no Windows job, unpinned actions. | A1-05, A1-07, A1-08, A1-14, A1-19, A3-DOC-13, A3-SEC-04 | Open |
| **MA-03** | Test suite is not green: 61/75 ok, 14 failed — 3 real defects (`cformat` idempotency includes intentionally invalid example; `stillroom-backend` message mismatch; `pacman` browser gameplay assertions) and 11 GUI failures on a locked session because tests are not lock-aware. | A2-PQ-004, A2-PQ-005, A2-PQ-006, A2-PQ-007, A2-PQ-009 | Open |
| **MA-04** | Safety overclaim: root README/BUILDING say "the memory-safe, C-compatible language" while the compiler docs say experimental alpha and not memory-safe in every situation; 50/74 build scripts use `--no-werror`, none `--strict`; 6 ObjC shims (3,479 LOC) outside C+ analysis; `cmemcached` and `tic-tac-toe` dist binaries link `libclang_rt.ubsan_osx_dynamic.dylib`; WASM pipeline is lower-only; safety limits unstated. | A3-SAFE-01…07, A2-PQ-003, A3-DOC-03 | Open |

### P1 — Must fix in Phase 2

| Master ID | Finding | Sources | Status |
| --- | --- | --- | --- |
| **MA-05** | Compiler pin conflict: repo/SDK pin `0.3.3-alpha`; upstream ships `0.4.0-alpha` (first with Windows compilers). 4/4 sampled projects fail under 0.4.0 (`uq` 36 errors, `catatui` 2, `csqlite` 27, `cpython` 2). Upgrading is a migration, not a version bump. | A1-06, A3-SAFE-06, A3-PLAT-07, A4 | Open — decision |
| **MA-06** | Missing deliverables: `maze-3d`, `retro-maze-3d`, `snake` have no tests, benchmarks, `docs/screenshots/` directory, `dist` binary or `build.ps1`; `cedit` has no benchmark; root README claims every project ships tests/benchmarks/screenshots and benchmark table covers only 70/74; screenshots kept inside `games/<slug>/`. | A2-PQ-001, A2-PQ-008, A1-10, A1-12, A1-15, A1-17, A3-PLAT-02, A3-DOC-02, A2-BM-008 | Open |
| **MA-07** | Benchmark correctness defects: `mu` RSS unit bug reports 2,032 KiB as "2,080,768 KB" and its results table is stale; `cshell-parser` README headline mixes in-process 133 ms with cold `dash` 62 ms (true cold ratio 4.5x slower vs dash, 8.1x vs bash); `sewing-pattern` table contradicts its own JSON; `cblender` 2,310x compares different algorithms; `cpip` reports best-of as median; `crsync` prose 4.1x vs table 5.1x; `macos-launcher` CPU 1.5% vs JSON 0.1%; `mu` README hides 6–8x streaming slowdown. | A2-BM-001…009 | Open |
| **MA-08** | Headline comparability: several root-README ratios compare non-equivalent work, platforms or measurement boundaries (`caudacity`, `ccplus`, `ccurl` Rosetta, `cnginx` vs Python, `cpg` TCP vs in-process, `cduck` parse-per-query vs preloaded, `cleveldb` SQLite journal OFF, `cinkscape` in-process vs process, `cobs` resolution mismatch, `cformat` different output, `cwriter` pandoc under load, `cwireshark` tcpdump raw, `csqlite` fastest-only, `csql-parser`, `ctreesitter`, `cprometheus` mislabeled sample count, `cwget` queue row, `cbrowser` external figures). | A2-BM-010, A2-BM-013, A2-BM-015, A2-BM-016 | Open |
| **MA-09** | Benchmark method hygiene: statistic varies (best-of/single run where peers use medians), warm-ups mostly unstated, machine/host-load disclosure uneven, flags and baseline provenance unrecorded; cross-document verdict contradictions (`rivet-actors` 1.5x slower vs 1.93x faster; `cplusdb` 4.5x vs 1.20x; `stillroom-backend` 1.7x vs 1.23x); legacy baseline (`bison 2.3`). | A2-BM-004, 005, 006, 007, 008, 010, 011, 012, 014, A2-PQ-009 | Open |
| **MA-10** | Release pipeline/provenance: `release.yml` skips `apps/demos`, uploads archives though 44 raw binaries were attached, does not emit `._`-free tarballs, no reproducible-build metadata or toolchain provenance, no signing. | A1-05, A1-08, A1-09, A1-19, A3-SEC-03, A3-SEC-06 | Open |
| **MA-11** | Supply-chain controls missing: no `SECURITY.md`, no SBOM, incomplete licence inventory (`doom-cplus` is GPL-2.0 vs "Everything MIT"), `bootstrap-toolchain.sh` does not verify the compiler tarball checksum, CI actions tag-pinned, no static analysis/fuzzing/sanitizer runs, no automated secret scanning (manual scan found none). | A3-SEC-01…08 | Open |
| **MA-12** | Platform support overstated: badge claims Windows; no Windows compiler exists so all `build.ps1` scripts are unexecuted (2 are silent no-ops, 4 missing, 28 explicitly unsupported); Linux unverified in current tree and only 11/74 release assets; 25 project READMEs mention Windows where `build.ps1` declines; "only system library + SDL3" is false for 24 binaries; build-script contract drift (`--debug`, `CPLUS` vs `CPLUS_BIN`, output paths). | A1-13, A1-15, A3-PLAT-02…08, A3-DOC-06, A3-DOC-07, A3-DOC-12 | Open |
| **MA-13** | Documentation drift: `CONTRIBUTING` says 17 projects / everything MIT; `docs/ROADMAP.md` is a stale Phase-0 snapshot; `docs/overviews/*` test counts stale (8 mismatches); broken images in `cduck`/`cgimp`; BUILDING claims every project commits a dist binary and the CI description is stale; project count drift across docs (README now 75 at `d192974`, but internal prose still needs one source of truth). | A3-DOC-04, 08, 09, 10, 11, 12, A1-11 | Open |
| **MA-14** | Modern C+ adoption is partial: 30 YES / 32 PARTIAL / 12 NO; 55 projects still call raw allocation (3,119 sites); 0 projects use `defer`, `try`/`catch` or memory pools; no bounds annotations; `CPLUS_NULLABLE` is advisory and not lifetime safety. | A4 (audit + migration plan) | Open — plan approved? |

### P2 — Should fix

| Master ID | Finding | Sources | Status |
| --- | --- | --- | --- |
| **MA-15** | `cobs` reports "no display available for capture" before validating malformed RTMP URLs. | A2-PQ-010 | Open |
| **MA-16** | Dependency documentation incomplete for game READMEs; root "self-contained" claim. | A2-PQ-011, A3-DOC-06 | Open |
| **MA-17** | Ecosystem gaps (compiler + showcase): no official C+ LSP (HIGH), no package manager/manifest/lockfile (HIGH), no CPU/memory profiler integration, no `c+ fmt`, no shared-library authoring guide, no plugin ABI contract (LOW), no `c+ init` scaffolding (LOW), no doc generator (LOW). FFI, CMake/pkg-config, `c+ test/bench`, `cformat`, `clsp`, `cgdb`, grammars already exist. | A3-ECO-01…08 | Open |
| **MA-18** | Build-script and workflow hygiene: two `build.sh` committed non-executable; stale release-workflow comments; `combined-checksums` all-or-nothing per platform; inputs/flags not uniformly documented. | A1-16, A1-18, A1-19, A3-PLAT-08 | Open |
| **MA-19** | Toolchain bootstrap trust: `bootstrap-toolchain.sh` downloads without checksum verification; compiler release assets unsigned. | A3-SEC-03 | Open |

### Verified pass (no action)

| Check | Evidence |
| --- | --- |
| Release checksums | `shasum -a 256 -c SHA256SUMS.txt`: 88/88 OK |
| Archive payloads | One real `0755` member per tarball, identical to raw asset (apart from the `._` member, MA-01) |
| No live secrets | Manual scan in A3 |
| Showcase manifest tests | `node tests/showcase/test_showcase.mjs`: 12/12 |
| WASM tests | `python3 -m unittest tests/wasm/test_wasm.py`: 7/7 |
| Windowed dist `--selftest` | 14/14 rc=0 |
| Release builds | `scripts/build-all.sh --release`: 75/75 at snapshot |

## 5. Release readiness assessment

| Area | State | Verdict |
| --- | --- | --- |
| Source builds | 75/75 by `scripts/build-all.sh --release` | Pass |
| Tests | 61/75, 3 real defects + 11 env-dependent | **Fail** (MA-03) |
| Benchmarks | Present for 72/75; several integrity defects | **Conditional** (MA-06…09) |
| Release artifacts | Stale, partial, unreproducible, unsigned | **Fail** (MA-01, MA-10) |
| CI | Hides failures | **Fail** (MA-02) |
| Docs accuracy | Multiple false/misleading claims | **Fail** (MA-04, MA-12, MA-13) |
| Security posture | No SECURITY.md/SBOM/licence inventory | **Fail** (MA-11) |
| Modern C+ | 30/74 full adoption | Tracked, not a release gate (MA-14) |

**Bottom line:** do not publish a new release or point the public showcase site at new binaries until MA-01 through MA-04 are closed. [IMPLEMENTATION_ROADMAP.md](../IMPLEMENTATION_ROADMAP.md) sequences the work and states the exit gates.

## 6. Methodology and reproducibility

- **A1** generated the inventory from the checkout plus `gh release view v1.0.0 --json assets`, verified checksums with `shasum -a 256 -c`, and sampled compiler 0.4.0 compatibility builds in `/tmp/compat/`. Script: `~/.capy/work/a1/inventory.py`.
- **A2** ran `scripts/build-all.sh --release` (468 s) and `scripts/test-all.sh` (1,070 s) on the device, re-ran individual benchmarks (including `benchmarks/mu/bench.py`) and compared prose against raw JSON. Per-project matrices and 73 benchmark reviews are in `docs/audit/quality_report.json`.
- **A3** probed the installed compiler for static/runtime bounds and null checks, checked every build script's flags, fetched C+ compiler sources at `9c15a75` (`v0.4.0-alpha` docs), and ran the showcase/WASM test suites.
- **A4** scanned 355 distinct `.cp`/`.hp` files with comments and strings stripped (examples, WASM, vendored excluded) and recorded per-project `file:line` evidence in `docs/MODERN_CPLUS_INVENTORY.json`.
- Re-run any check after a fix; the register's acceptance criteria live with each finding in the source reports and are restated as task acceptance criteria in the roadmap.
