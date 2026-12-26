# Master Audit — C+ Apps & Games Showcase

**Date:** 2026-12-26
**Repository:** `haseeb-heaven/awesome-c-plus`
**Snapshot:** `develop` @ `d192974` (evidence collected at `331799e`, reconciled against `d192974`)
**Machine:** Apple M2 MacBook Pro (macOS arm64, 8 GB), compiler `c+ 0.3.3-alpha`
**Status:** Phase 1 synthesis — single consolidated audit across workstreams A1–A4.
**Companion plan:** [`IMPLEMENTATION_ROADMAP.md`](IMPLEMENTATION_ROADMAP.md) (Phases 2–5, workstreams, acceptance gates).

This document replaces the provisional A1-only master audit. Every finding below keeps its source ID (`A1-xx`, `A2-PQ-xxx`, `A2-BM-xxx`, `A3-SAFE/PLAT/DOC/SEC/ECO-xx`, A4) and links to the evidence document it came from.

| Workstream | Evidence documents |
| --- | --- |
| A1 — Inventory, release integrity, CI | [PROJECT_INVENTORY.json](PROJECT_INVENTORY.json), [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md) |
| A2 — Application quality, benchmark integrity | [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md), [BENCHMARK_AUDIT.md](BENCHMARK_AUDIT.md), [quality_report.json](quality_report.json) |
| A3 — Docs facts, safety, platform, security, ecosystem | [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md), [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md), [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md), [SECURITY_AUDIT.md](SECURITY_AUDIT.md), [ECOSYSTEM_GAP_ANALYSIS.md](ECOSYSTEM_GAP_ANALYSIS.md) |
| A4 — Modern C+ adoption | [MODERN_CPLUS_AUDIT.md](../MODERN_CPLUS_AUDIT.md), [MODERN_CPLUS_INVENTORY.json](../MODERN_CPLUS_INVENTORY.json), [MODERN_CPLUS_MIGRATION_PLAN.md](../MODERN_CPLUS_MIGRATION_PLAN.md) |
| Forward plan (context for Phase 4) | [docs/plans/blood-browser-port.md](../plans/blood-browser-port.md) |

## 1. Executive summary

The showcase is a large, real, buildable body of work: **75 projects (68 apps + 7 games)**, ~336k LOC of C+ sources, 75/75 release builds succeeding on this Mac, and passing end-to-end runs for the majority of projects. It is **not release-ready** in its current public-facing state.

Four P0 release blockers:

1. **The published release is not this project.** `v1.0.0` is a 21-project snapshot from the retired category layout (78 commits behind `develop` at the audit snapshot), covering 17/75 projects on macOS arm64 and 11/75 on Linux; five README download links 404 and the release binaries are not the committed `dist/` binaries.
2. **CI cannot fail on a broken build or test.** `Build all projects` and `Run all tests` are `continue-on-error: true`; the release workflow silently skips projects that fail to build.
3. **The test suite is red on this Mac.** `scripts/test-all.sh` reports 61/75 ok, 14 failed: three genuine defects (`cformat`, `stillroom-backend`, `pacman`) and eleven failures because GUI tests are not lock-aware on a locked macOS session.
4. **C+ is oversold as "memory-safe".** Compiler docs state C+ is an experimental alpha and not memory-safe in every situation; 50 of 74 audited build scripts pass `--no-werror`, none uses `--strict`, six Objective-C shims (3,479 LOC) sit outside C+ analysis, and two committed binaries still link the UBSan runtime.

P1 risks: compiler pin conflict (`0.3.3-alpha` vs upstream `0.4.0-alpha`, where 4/4 sampled projects fail to compile); benchmark headline integrity (unit bug reports 2.0 MiB as "2,080,768 KB", mixed measurement boundaries, non-equivalent baselines); missing deliverables for three games and `cedit`'s benchmark; an unreproducible release pipeline; absent supply-chain controls; Windows/Linux claims nothing verifies; and partial Modern C+ adoption (30 of 74 projects fully modern).

## 2. Project inventory headline

Source: [PROJECT_INVENTORY.json](PROJECT_INVENTORY.json), [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md), rechecked on `develop` @ `d192974`.

| Metric | Value |
| --- | ---: |
| Projects | **75** (68 apps, 7 games) — includes `cwasm`, merged after the A1 snapshot |
| Non-project dirs excluded | `apps/demos`, `apps/tools`, `games/common` |
| Code LOC (`src/`, A1 snapshot of 74) | 335,574 (apps 320,363; games 15,211) |
| Test files / test functions | 110 / 3,368 |
| Screenshots | 209 in `docs/screenshots/` |
| Release build (`scripts/build-all.sh --release`) | 75/75 ok, 468 s |
| Test suite (`scripts/test-all.sh`) | 61/75 ok, 14 failed, 1,070 s |
| Benchmarks | 72 `results.md` / 73 `bench.py`; missing: `cedit`, `maze-3d`, `retro-maze-3d`, `snake` |
| Tracked `dist/` binaries | 71/74 at A1 snapshot |
| `build.ps1` | 40 functional, 28 explicit unsupported, 2 silent no-ops, 4 missing (snapshot) |
| `--sanitize=none` in `build.sh` | 71/76 current scripts; missing in 5 (`cmemcached`, `tic-tac-toe`, `maze-3d`, `retro-maze-3d`, `snake`) |
| Release `v1.0.0` coverage | 17 macOS + 11 Linux project binaries (plus 16 demo binaries, 44 tarballs, 88 checksummed assets) |
| Compiler pin | repo/SDK `0.3.3-alpha`; upstream latest `0.4.0-alpha` (2026-12-25) |
| Modern C+ adoption | 30 YES / 32 PARTIAL / 12 NO (74 projects) |
| Raw allocation sites | 3,119 across 55 projects (`malloc`/`calloc`/`realloc`/`free`/`strdup`) |

Changes since the audit snapshot (`d192974`): `cwasm` shipped (#102, HAS-31); `cgimp` WASM (#107), `cbrowser` production (#109), `cody` production (#110), `theos-reader` production (#111) merged; README now states 75 projects, matching the tree. Still open and re-verified: the release table claims, `continue-on-error`, "memory-safe" wording, the five missing `--sanitize=none` flags, the three games' missing tests/benchmarks/build.ps1 (they now have `wasm/` builds and a `.png` in their own folder), and `cedit`'s missing benchmark.

## 3. Severity model

| Level | Definition | Gate |
| --- | --- | --- |
| **P0 — Release blocker** | Published/documented artifact contradicts the project's core promise; hidden red state; an unsafe claim a reader would rely on. | Must be fixed before any release or public showcase update. |
| **P1 — Must fix (Phase 2)** | False public claim, missing required deliverable, benchmark integrity defect, absent critical control. | Must close in Phase 2. |
| **P2 — Should fix** | Stale/incorrect information, inconsistent methodology, missing hardening. | Phase 2/3. |
| **P3 — Hygiene** | Polish, metadata, edge cases. | Best-effort. |

Source mappings: A1 Critical→P0, High→P1, Medium→P2, Low→P3; A2 P1–P3 kept; A3 HIGH→P1, MEDIUM→P2, LOW→P3; A4 adoption verdicts form MA-14.

## 4. Findings register (deduplicated, ranked)

| ID | Sev | Finding (one line) | Affected files | Workstream |
| --- | --- | --- | --- | --- |
| MA-01 | P0 | Release `v1.0.0` stale/partial; README links 404; dist ≠ release | `.github/workflows/release.yml`, `README.md`, `dist/*` | 2A |
| MA-02 | P0 | CI hides build/test failures; no coverage/release assertions | `.github/workflows/ci.yml`, `release.yml` | 2A |
| MA-03 | P0 | Test suite red: 3 defects + 11 lock-dependent GUI failures | `tests/cformat`, `tests/stillroom-backend`, `tests/pacman`, GUI tests | 2B |
| MA-04 | P0 | "Memory-safe" overclaim; `--no-werror`; ObjC shims; UBSan-linked binaries | `README.md`, `docs/BUILDING.md`, 50 `build.sh`, 6 `.m` shims, `apps/cmemcached/dist`, `apps/tic-tac-toe/dist` | 2F / 2C |
| MA-05 | P1 | Compiler pin 0.3.3-alpha vs upstream 0.4.0-alpha; sources fail under 0.4.0 | `.github/workflows/*`, `docs/BUILDING.md`, all `build.sh`, 75 projects | 3A–3B |
| MA-06 | P1 | Missing deliverables: 3 games + `cedit` benchmark; README "all shipped" false | `games/{maze-3d,retro-maze-3d,snake}`, `apps/cedit`, `README.md`, `benchmarks/` | 2C |
| MA-07 | P1 | Benchmark correctness defects (mu RSS, cshell-parser boundary, sewing-pattern, cblender, cpip, crsync, macos-launcher, mu streaming) | `benchmarks/mu`, `cshell-parser`, `sewing-pattern`, `cblender`, `cpip`, `crsync`, `macos-launcher`, `README.md` | 2D |
| MA-08 | P1 | Headline comparability (non-equivalent work/boundary/platform) | `README.md`, `benchmarks/*/results.md`, `benchmarks/compare/cli.md` | 2E |
| MA-09 | P1 | Method hygiene (statistic, warm-ups, host load, provenance, contradictions) | `benchmarks/*`, `benchmarks/compare/cli.md` | 2E |
| MA-10 | P1 | Release pipeline not reproducible; no manifest/SBOM/provenance | `.github/workflows/release.yml` | 2A |
| MA-11 | P1 | Supply-chain controls missing (SECURITY.md, SBOM, licences, checksum, SAST) | repo root, `scripts/bootstrap-toolchain.sh`, `.github/workflows/` | 2G |
| MA-12 | P1 | Platform support overstated (Windows/Linux + runtime deps + script contract) | `README.md`, `docs/BUILDING.md`, project READMEs, `build.ps1`, `build.sh` | 2F |
| MA-13 | P1 | Documentation drift (counts, ROADMAP, overviews, broken images) | `CONTRIBUTING.md`, `docs/ROADMAP.md`, `docs/overviews/*`, project READMEs | 2F |
| MA-14 | P1 | Modern C+ adoption partial (30/32/12), 3,119 raw allocation sites | 55 project `src/` trees + `docs/MODERN_CPLUS_MIGRATION_PLAN.md` | 4B |
| MA-15 | P2 | `cobs` validates display before RTMP URL | `apps/cobs/src` | 2F |
| MA-16 | P2 | Game dependency docs incomplete; "self-contained" claim | `games/*/README.md`, `README.md` | 2F |
| MA-17 | P2 | Ecosystem gaps: LSP, package manager, profiler, `c+ fmt`, shared-lib guide, plugin ABI, `c+ init`, doc generator | compiler repo + showcase reference apps | 4A |
| MA-18 | P2 | Script/workflow hygiene (non-executable `build.sh`, stale comments, checksum granularity) | two `build.sh`, `release.yml` | 2F |
| MA-19 | P2 | Toolchain bootstrap lacks checksum verification; unsigned release assets | `scripts/bootstrap-toolchain.sh`, release artifacts | 2G |

## 5. Finding detail

Format per finding: **Sources → Affected files → Evidence → Recommended fix → Acceptance criteria → Workstream.**

### MA-01 [P0] — Release `v1.0.0` does not match the repository

- **Sources:** A1-01, A1-02, A1-03, A1-04, A1-09, A3-PLAT-01, A3-DOC-01, A3-DOC-05, A3-SEC-03, A2-PQ-002. Evidence: [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md), [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md).
- **Affected files:** `README.md` (release download table), tag `v1.0.0` / GitHub release, `apps/*/dist/*`, `.github/workflows/release.yml`.
- **Evidence:** tag `a06f2c2` predates the current layout and is 78 commits behind; 17 macOS / 11 Linux project archives vs README's claimed 18/12; 5 of 31 links 404 (`cpython-*`, `cbrowser-*`, `doom-cplus-*`, `batatui-macos-arm64`); 17/17 released macOS binaries hash-differ from tracked `dist/`; all 44 tarballs carry a macOS `._` member; 88/88 checksums verify over the stale set.
- **Fix:** cut a fresh release from `develop` after Phase 2 gates; generate the README release table and counts from `gh release view --json assets`; ensure release binaries are rebuilt from the tagged commit; build tarballs with `COPYFILE_DISABLE=1`.
- **Acceptance:** every README download link resolves (HTTP 200); the release contains all 75 macOS arm64 project binaries (plus documented Linux set); every asset hash equals a fresh clean-checkout `--release` build of the tag; no tarball contains a `._` member; `SHA256SUMS.txt` verifies 100%.
- **Workstream:** 2A (build), 5 (cut).

### MA-02 [P0] — CI and the release workflow hide failures

- **Sources:** A1-05, A1-07, A1-08, A1-14, A1-19, A3-DOC-13, A3-SEC-04. Evidence: [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md), [SECURITY_AUDIT.md](SECURITY_AUDIT.md).
- **Affected files:** `.github/workflows/ci.yml` (lines 105, 109 `continue-on-error: true`), `.github/workflows/release.yml`.
- **Evidence:** a red build or test still produces a green check; release job skips projects that fail to build; no job asserts every project has artifacts; no Windows job; `combined-checksums` is all-or-nothing per platform; actions tag-pinned.
- **Fix:** drop `continue-on-error`; add a coverage/consistency job against `PROJECT_INVENTORY.json`; make `release.yml` fail if any expected project does not build; pin actions by SHA; split checksum upload per asset.
- **Acceptance:** a deliberate compile error turns CI red; a deliberately missing `tests/` dir turns the coverage job red; a release dry-run fails when one project fails; actions pinned by SHA.
- **Workstream:** 2A.

### MA-03 [P0] — Test suite is not green

- **Sources:** A2-PQ-004, A2-PQ-005, A2-PQ-006, A2-PQ-007, A2-PQ-009. Evidence: [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md).
- **Affected files:** `tests/cformat/`, `tests/stillroom-backend/`, `tests/pacman/`, GUI test suites (`tests/cblender`, `cbrowser`, `cdbstudio`, `cobs`, `cpostman`, `cstudio`, `macos-computer-use`, `macos-launcher`, `sewing-pattern`, `cody`, `theos-reader`), `scripts/test-all.sh`.
- **Evidence:** 61/75 ok, 14 failed. `cformat` idempotency test parses intentionally invalid `apps/clsp/examples/broken.cp`; `stillroom-backend` expected message differs from server output; `pacman` WASM gameplay assertions fail after scripted input; 11 projects fail only GUI/window/ScreenCaptureKit tests while `CGSSessionScreenIsLocked=true`.
- **Fix:** exclude the broken fixture from the positive corpus; align stillroom message with the documented API; repair pacman's scripted-input assertion; add a lock/display preflight that skips GUI tests with a reason while still running headless tests; emit `tests/results.json`.
- **Acceptance:** `scripts/test-all.sh` exits 0 unlocked and locked (with explicit skips); no project silently omitted; summary JSON lists pass/fail/skip per project.
- **Workstream:** 2B.

### MA-04 [P0] — Safety claims exceed what C+ 0.3.3-alpha guarantees

- **Sources:** A3-SAFE-01…07, A2-PQ-003, A3-DOC-03. Evidence: [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md), [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md).
- **Affected files:** `README.md` ("the memory-safe, C-compatible language"), `docs/BUILDING.md`, 50 project `build.sh` (`--no-werror`), 6 `.m` shims (3,479 LOC), `apps/cmemcached/dist`, `apps/tic-tac-toe/dist`, WASM pipeline.
- **Evidence:** compiler docs call C+ experimental alpha and "not memory-safe in every situation"; runtime probe aborts on dynamic OOB, null constant rejected, static OOB rejected; 0 projects use `--strict`; `cmemcached` and `tic-tac-toe` dist binaries link `libclang_rt.ubsan_osx_dynamic.dylib`; browser WASM path is lowering-only and skips C+ static checks; safety limits are not stated anywhere.
- **Fix:** add `docs/SAFETY.md` stating what is checked and what is not (incl. shims and WASM), reword README/BUILDING, rebuild `cmemcached`, `tic-tac-toe`, `maze-3d`, `retro-maze-3d`, `snake` with `--sanitize=none`, remove `--no-werror` where clean or record the reason.
- **Acceptance:** grep for "memory-safe" returns only qualified statements; `otool -L` on all dist binaries shows zero UBSan runtime links; `docs/SAFETY.md` exists and is linked from README.
- **Workstream:** 2F (docs), 2C (rebuild).

### MA-05 [P1] — Compiler pin conflict (0.3.3-alpha vs 0.4.0-alpha)

- **Sources:** A1-06, A3-SAFE-06, A3-PLAT-07, A4. Evidence: [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md), [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md), [MODERN_CPLUS_AUDIT.md](../MODERN_CPLUS_AUDIT.md).
- **Affected files:** `.github/workflows/*`, `docs/BUILDING.md`, `scripts/bootstrap-toolchain.sh`, every `build.sh`.
- **Evidence:** installed SDK and repo pin `0.3.3-alpha`; upstream `v0.4.0-alpha` released 2026-12-25 with the first Windows compilers; sampled builds under 0.4.0 fail (`uq` 36 errors, `catatui` 2, `csqlite` 27, `cpython` 2).
- **Fix:** decide D1 — migrate to 0.4.0-alpha as its own workstream after Phase 2 is green (fix compile errors per project, rerun tests/benchmarks, rebuild dist), or hold 0.3.3 and correct docs/claims and the Windows badge.
- **Status (2026-12-26): decided — migrate.** Shared pin/CI/scripts/docs moved to 0.4.0-alpha; per-project source fixes tracked in [../MIGRATION_0.4.0.md](../MIGRATION_0.4.0.md) (open until 75/75 build on 0.4.0).
- **Acceptance:** either 75/75 build + green tests on 0.4.0-alpha with docs updated, or docs explicitly state the pin rationale and Windows is marked untested.
- **Workstream:** 3A–3B.

### MA-06 [P1] — Missing required deliverables

- **Sources:** A2-PQ-001, A2-PQ-008, A1-10, A1-12, A1-15, A1-17, A3-PLAT-02, A3-DOC-02. Evidence: [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md), [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md).
- **Affected files:** `games/maze-3d`, `games/retro-maze-3d`, `games/snake` (no `tests/`, `benchmarks/`, `docs/screenshots/<slug>/`, `dist/`, `build.ps1`; now have `wasm/` and local `*.png`), `apps/cedit` (no benchmark), `README.md` ("all ✅ shipped" and benchmark table covering 70/74).
- **Evidence:** README claims every project ships release build, tests, benchmarks, screenshots; only 72 `results.md`/73 `bench.py` exist; the three games are 355–525 LOC and have no tests or bench.
- **Fix:** add tests, benchmark + measured results, docs screenshots dir, dist release binary and `build.ps1` for the three games; add `benchmarks/cedit/bench.py` + `results.md`; regenerate README claims from inventory.
- **Acceptance:** coverage job (MA-02) passes; every project has build.sh, tests/, benchmarks/results.md, docs/screenshots/<slug>/ and a release binary.
- **Workstream:** 2C, 2H.

### MA-07 [P1] — Benchmark correctness defects

- **Sources:** A2-BM-001…009. Evidence: [BENCHMARK_AUDIT.md](BENCHMARK_AUDIT.md).
- **Affected files:** `benchmarks/mu/bench.py` + `results.md`, `benchmarks/cshell-parser/results.md`, `README.md`, `benchmarks/sewing-pattern/results.md`, `benchmarks/cblender/results.md`, `benchmarks/cpip/results.md`, `benchmarks/crsync/results.md`, `benchmarks/macos-launcher/results.md`, `benchmarks/compare/cli.md`.
- **Evidence:** `mu` `rss_kb()` divides only when `v > 10_000_000`, so 2,080,768 bytes prints as "2080768 KB" (true 2,032 KiB) and the committed table (12,304 KB) is stale; cshell-parser README compares in-process 133 ms to cold dash 62 ms (true cold 281 ms vs 62 ms = 4.5x slower, 8.1x vs bash); sewing-pattern table contradicts its raw JSON (7,213.80 vs 4,406.96 ms); cblender 2,310x vs brute-force unshaded Python; cpip reports min as median; crsync prose 4.1x vs table 5.1x; macos-launcher CPU 1.5% vs JSON 0.1%; mu README hides 6–8x streaming slowdown.
- **Fix:** convert macOS `ru_maxrss` bytes by platform (no magnitude heuristic); use the cold median for cshell-parser headline; regenerate sewing-pattern from JSON; relabel cblender baseline and use medians; correct cpip/crsync/macos-launcher text from raw data; disclose mu streaming in README.
- **Acceptance:** no results file reports a 7-digit KB value; every table exactly matches its JSON block; no project has conflicting verdicts across docs; README row for cshell-parser cites the cold figure.
- **Workstream:** 2D.

### MA-08 [P1] — Headline comparisons are not like-for-like

- **Sources:** A2-BM-010, A2-BM-013, A2-BM-015, A2-BM-016. Evidence: [BENCHMARK_AUDIT.md](BENCHMARK_AUDIT.md) (methodology matrix).
- **Affected files:** `README.md` benchmark table; `benchmarks/*/results.md`; `benchmarks/compare/cli.md`.
- **Evidence:** caudacity 2,288x vs Python loop while ffmpeg row is 107–1,124x; ccplus vs clang with different headers; ccurl baseline runs under Rosetta; cnginx vs Python ThreadingHTTPServer (not nginx); cpg client/server TCP vs in-process SQLite; cduck parses CSV per query while baselines preload; cleveldb SQLite journal OFF; cinkscape in-process vs process; cobs resolution mismatch; cformat different output; cwriter pandoc under load; cwireshark tcpdump no-dissection lower bound; csqlite/cduck most-favourable sub-metric; cprometheus mislabeled 10k vs 200k samples; cbrowser compares external published figures.
- **Fix:** introduce a `benchmarks/METHODOLOGY.md` (comparison classes, median-of-N, records); relabel or add comparable local baselines per flagged row; pick one consistent headline metric per project and flag mixed results.
- **Acceptance:** every README row cites a `results.md` cell with the same metric, boundary and platform; every flagged mismatch is either replaced by a local baseline or labeled "reference only — differs in X".
- **Workstream:** 2E.

### MA-09 [P1] — Benchmark method hygiene and contradictions

- **Sources:** A2-BM-004, 005, 006, 007, 008, 010, 011, 012, 014, A2-PQ-009. Evidence: [BENCHMARK_AUDIT.md](BENCHMARK_AUDIT.md).
- **Affected files:** `benchmarks/*`, `benchmarks/compare/cli.md`.
- **Evidence:** statistic varies (best-of/single run where peers use medians) across `cgimp`, `chtop`, `ctmux`, `cgit`, `cvi`, `cody`, `cmemcached`, `cnginx`, `ckafka`; host load and machine spec disclosed unevenly; flags/baseline versions not recorded; verdict contradictions for rivet-actors (1.5x slower vs 1.93x faster), cplusdb (4.5x vs 1.20x), stillroom-backend (1.7x vs 1.23x); cbison uses Bison 2.3.
- **Fix:** standardise on median-of-N with stated warm-up; record machine/OS/compiler/baseline version/host load in every `results.md`; regenerate flagged single-run rows; reconcile `benchmarks/compare/cli.md` with per-project results or delete stale rows.
- **Acceptance:** methodology doc exists; no results file relies on a single run without a stated reason; zero cross-document verdict conflicts.
- **Workstream:** 2E.

### MA-10 [P1] — Release pipeline cannot reproduce the published assets

- **Sources:** A1-05, A1-08, A1-09, A1-19, A3-SEC-03, A3-SEC-06. Evidence: [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md), [SECURITY_AUDIT.md](SECURITY_AUDIT.md).
- **Affected files:** `.github/workflows/release.yml`, release assets.
- **Evidence:** workflow skips `apps/demos`, uploads only archives while the release carries 44 raw binaries, no `COPYFILE_DISABLE`, no build manifest, no SBOM, unsigned artifacts.
- **Fix:** rewrite `release.yml` with explicit expected-project list, raw binary + clean tarball per project, `SHA256SUMS.txt`, `sbom.json`, `BUILD_MANIFEST.json` (commit, compiler version, flags, per-file hashes), and failure on any missing project.
- **Acceptance:** a dry run from a clean clone reproduces every published asset byte-for-byte from the manifest; checksums verify; no `._` entries.
- **Workstream:** 2A.

### MA-11 [P1] — Supply-chain controls missing

- **Sources:** A3-SEC-01…08. Evidence: [SECURITY_AUDIT.md](SECURITY_AUDIT.md).
- **Affected files:** repo root (no `SECURITY.md`, no licence inventory), `scripts/bootstrap-toolchain.sh`, `.github/workflows/*`.
- **Evidence:** no vulnerability disclosure policy; no SBOM; "Everything MIT" contradicts `doom-cplus` GPL-2.0; bootstrap downloads the compiler tarball without checksum verification; actions tag-pinned; no SAST/fuzzing/sanitizer runs; manual scan found no live secrets.
- **Fix:** add `SECURITY.md`; add per-project licence inventory and correct the licence claim; attach CycloneDX SBOM to releases; verify compiler tarball SHA-256 in bootstrap; add secret scanning, SAST and a parser fuzz smoke run.
- **Acceptance:** `SECURITY.md` and `sbom.json` present in the next release; bootstrap exits non-zero on a tampered checksum; licence inventory lists every project's licence.
- **Workstream:** 2G, 2A.

### MA-12 [P1] — Platform support claims exceed reality

- **Sources:** A1-13, A1-15, A3-PLAT-02…08, A3-DOC-06, A3-DOC-07, A3-DOC-12. Evidence: [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md), [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md).
- **Affected files:** `README.md` badges/claims, `docs/BUILDING.md`, ~25 project READMEs, `build.ps1` files, `build.sh` contract.
- **Evidence:** badge claims Windows but no Windows compiler exists, so 70 `build.ps1` are unexecuted (2 silent no-ops, 4 missing, 28 explicitly unsupported); Linux only 11/74 release assets and unverified in the current tree; "only system library + SDL3" false for 24 binaries; script contract drift (`--debug`, `CPLUS` vs `CPLUS_BIN`, output paths).
- **Fix:** correct the badge/matrix (macOS supported, Linux partial/CI-verified, Windows untested); align each README with its `build.ps1`; fix the two no-op scripts; list real runtime dependencies; normalise the build-script contract.
- **Acceptance:** platform matrix generated from scripts; every project README matches its script; dependency table lists real libs/brew/apt packages.
- **Workstream:** 2F.

### MA-13 [P1] — Documentation drift

- **Sources:** A3-DOC-04, 08, 09, 10, 11, 12, A1-11. Evidence: [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md).
- **Affected files:** `CONTRIBUTING.md` (17 projects, "everything MIT"), `docs/ROADMAP.md` (stale Phase-0), `docs/overviews/*.md` (8 stale test counts), `apps/cduck/README.md`, `apps/cgimp/README.md` (broken images), `README.md`.
- **Evidence:** counts disagree across docs; overviews list outdated test counts; project count drift; broken images.
- **Fix:** make `docs/audit/PROJECT_INVENTORY.json` the single source for counts; regenerate the affected doc sections; fix image paths; mark ROADMAP superseded or rewrite it from this roadmap.
- **Acceptance:** generated counts equal inventory; zero broken relative image links in docs; CONTRIBUTING matches actual layout/licences.
- **Workstream:** 2F.

### MA-14 [P1] — Modern C+ adoption is partial

- **Sources:** A4 ([MODERN_CPLUS_AUDIT.md](../MODERN_CPLUS_AUDIT.md), [MODERN_CPLUS_MIGRATION_PLAN.md](../MODERN_CPLUS_MIGRATION_PLAN.md)).
- **Affected files:** 55 project `src/` trees using raw allocation; 12 NO and 32 PARTIAL projects in `MODERN_CPLUS_INVENTORY.json`.
- **Evidence:** 30 YES / 32 PARTIAL / 12 NO; 3,119 raw alloc/free sites; 0 projects use `defer`, `try`/`catch` or memory pools; no bounds annotations; `CPLUS_NULLABLE` is advisory.
- **Fix:** follow the migration plan (Wave 1A databases → 1B shells → 1C networking → 1D dev tools → 2 desktop → 3 games), value-driven, one ownership family per PR, C ABI/formats unchanged, benchmarks within 5%.
- **Acceptance:** each migration PR keeps its suite green, is leak/ASan clean, preserves on-disk/wire formats and benchmark parity; no compiler upgrade inside a migration PR.
- **Workstream:** 4B.

### MA-15 [P2] — `cobs` argument validation order

- **Sources:** A2-PQ-010. Evidence: [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md).
- **Affected files:** `apps/cobs/src`.
- **Evidence:** reports "no display available for capture" before rejecting malformed RTMP URLs.
- **Fix:** validate URL arguments before probing displays. **Acceptance:** malformed URL test reports the URL error on a displayless host. **Workstream:** 2F.

### MA-16 [P2] — Dependency documentation for games

- **Sources:** A2-PQ-011, A3-DOC-06. Evidence: [PROJECT_QUALITY_REPORT.md](PROJECT_QUALITY_REPORT.md), [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md).
- **Affected files:** `games/*/README.md`, `README.md`.
- **Evidence:** game READMEs omit SDL3/build prerequisites; root "self-contained" claim is misleading.
- **Fix:** add prerequisites to each game README; reword root claim. **Acceptance:** each game README lists its build deps and commands verifiable on a clean Mac. **Workstream:** 2F.

### MA-17 [P2] — Ecosystem gaps

- **Sources:** A3-ECO-01…08. Evidence: [ECOSYSTEM_GAP_ANALYSIS.md](ECOSYSTEM_GAP_ANALYSIS.md).
- **Affected files:** compiler repo (primary), showcase reference apps.
- **Evidence:** absent official C+ LSP (HIGH), package manager/manifest/lockfile (HIGH), CPU/memory profiler, `c+ fmt` integration, shared-library authoring guide, plugin ABI, `c+ init`, doc generator. FFI/CMake/pkg-config/`c+ test/bench`/`cformat`/`clsp`/`cgdb`/grammars already exist.
- **Fix:** deliver in value order starting with LSP and manifest/lockfile; keep showcase to working apps.
- **Acceptance:** per ECO item (live diagnostics/hover/definition via LSP; manifest + lockfile reproducible offline build; `c+ fmt --check` from a clean SDK; documented shared-library example loaded by a C consumer).
- **Workstream:** 4A.

### MA-18 [P2] — Script and workflow hygiene

- **Sources:** A1-16, A1-18, A1-19, A3-PLAT-08. Evidence: [RELEASE_VERIFICATION.md](RELEASE_VERIFICATION.md), [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md).
- **Affected files:** two non-executable `build.sh`, `.github/workflows/release.yml` (stale comments, combined checksum upload).
- **Fix:** `chmod +x`, remove stale comments, per-asset checksums. **Acceptance:** `git ls-files -s '*/build.sh'` all `100755`; release uploads checksums incrementally. **Workstream:** 2F, 2A.

### MA-19 [P2] — Toolchain bootstrap trust

- **Sources:** A3-SEC-03. Evidence: [SECURITY_AUDIT.md](SECURITY_AUDIT.md).
- **Affected files:** `scripts/bootstrap-toolchain.sh`.
- **Evidence:** downloads the compiler release without checksum verification; assets unsigned.
- **Fix:** pin SHA-256 and fail closed. **Acceptance:** tampered tarball aborts download. **Workstream:** 2G.

## 6. Verified pass (no action)

| Check | Evidence |
| --- | --- |
| Release checksums | `shasum -a 256 -c SHA256SUMS.txt`: 88/88 OK (over the stale set) |
| Archive payloads | one `0755` member per tarball matching the raw asset (apart from `._`, MA-01) |
| No live secrets | manual scan in A3 |
| Showcase manifest tests | `node tests/showcase/test_showcase.mjs`: 12/12 |
| WASM tests | `python3 -m unittest tests/wasm/test_wasm.py`: 7/7 |
| Windowed dist `--selftest` | 14/14 rc=0 |
| Release builds | `scripts/build-all.sh --release`: 75/75 (468 s) |

## 7. Release readiness

| Area | State | Verdict |
| --- | --- | --- |
| Source builds | 75/75 | Pass |
| Tests | 61/75 (3 real + 11 env) | **Fail** (MA-03) |
| Benchmarks | 72/75 present; integrity defects | **Conditional** (MA-06…09) |
| Release artifacts | stale, partial, unreproducible | **Fail** (MA-01, MA-10) |
| CI | hides failures | **Fail** (MA-02) |
| Docs accuracy | multiple false claims | **Fail** (MA-04, MA-12, MA-13) |
| Security posture | no SECURITY.md/SBOM/licence inventory | **Fail** (MA-11) |
| Modern C+ | 30/74 full | tracked, not a release gate |

**Bottom line:** no new release and no public showcase repoint until MA-01…MA-04 are closed. See [IMPLEMENTATION_ROADMAP.md](IMPLEMENTATION_ROADMAP.md).

## 8. Methodology

- **A1** built the inventory from the checkout + `gh release view v1.0.0 --json assets`, verified checksums, and sampled 0.4.0 compatibility builds (`~/.capy/work/a1/inventory.py`).
- **A2** ran `scripts/build-all.sh --release` (468 s) and `scripts/test-all.sh` (1,070 s) on the device, re-ran flagged benchmarks, and compared every prose claim against raw JSON (`docs/audit/quality_report.json`).
- **A3** probed the installed compiler for static/runtime checks, audited build-script flags, inspected compiler sources at `9c15a75` (`v0.4.0-alpha`), and ran showcase/WASM suites.
- **A4** scanned 355 distinct `.cp`/`.hp` files with comments/strings stripped (examples, WASM, vendored excluded), with `file:line` evidence in `docs/MODERN_CPLUS_INVENTORY.json`.
- Re-run any acceptance command after a fix; the roadmap requires evidence from this machine.
