# Implementation Roadmap — C+ Apps & Games Showcase

**Date:** 2026-12-26
**Baseline:** `develop` @ `d192974` (75 projects: 68 apps, 7 games)
**Companion:** [`docs/audit/MASTER_AUDIT.md`](audit/MASTER_AUDIT.md) — finding IDs (`MA-xx`) refer to its register; sub-IDs (`A1-xx`, `A2-PQ-xxx`, `A3-xxx`) refer to the workstream reports.
**Owner model:** each workstream is a separate branch/PR into `develop` so Phase 2 can run fully in parallel; a PR merges only when its acceptance criteria are evidenced on this machine.

## 0. Guiding rules

- **Truth over polish.** A claim ships only if a command in this repo produces the evidence. Doc tables derived from release assets are generated from `gh release view`, not copied by hand.
- **Never weaken a test to make it pass.** Fix the product or the test's fixture; a test that depends on an unlocked GUI must skip explicitly with a reason, not fail unpredictably.
- **C+ is benchmarked against real originals**, with like-for-like work and measurement boundaries; when C+ is behind, the verdict says "slower".
- **Real ports only**, Modern C+ only (no `--legacy-c`), one PR per coherent workstream.
- **Release gate:** no tag until the P0 register is empty and the Phase 5 checklist passes from a clean checkout.

## 1. Phase status

| Phase | Scope | State |
| --- | --- | --- |
| 1 | Audit A1–A4 + synthesis (`MASTER_AUDIT.md`, this roadmap) | **Complete** — PRs #104, #105, #106, #108 and this synthesis PR merged/opened into `develop` |
| 2 | P0/P1 fixes + production upgrades | **In progress** — upgrades landed (see below); P0/P1 fixes queued |
| 3 | Toolchain decision, CI/release automation, SBOM, missing coverage, docs regeneration | Planned |
| 4 | Ecosystem gaps and any genuinely missing apps | Planned (scoped by audit) |
| 5 | Clean release cut and public showcase verification | Planned |

Already landed ahead of this roadmap (verified in `develop` @ `d192974`):

- `cwasm` — WebAssembly binary reader/validator (HAS-31, PR #102). Closes the last undelivered mission item.
- `cgimp` — browser-playable WASM image editor (PR #107).
- `cbrowser` — production desktop browser (PR #109).
- `smoo` — production-ready editor (PR #110).
- `theos-reader` — production desktop reader (PR #111).

## 2. Phase 2 — Trust and integrity (P0/P1)

Nine independent workstreams. 2A–2F can run in parallel; 2H (benchmarks) must land before 2I (README regeneration).

### 2A — Release and CI integrity (MA-01, MA-02, MA-10)

1. Remove `continue-on-error: true` from `ci.yml` build and test steps; make a failed project fail the job. Pin GitHub Actions by commit SHA.
2. Add a coverage job that fails when a project under `apps/` or `games/` (excluding `demos`, `tools`, `common`) lacks `build.sh`, `tests/`, `benchmarks/`, `docs/screenshots/<slug>/` or `dist/<slug>-macos-arm64` in the release build, or when `dist/` artifacts differ from a fresh `--release` rebuild.
3. Rewrite `release.yml`: explicit expected-project list, hard failure on any project that does not build, attach raw binaries + `._`-free tarballs (`COPYFILE_DISABLE=1`), emit `SHA256SUMS.txt`, `sbom.json`, and a `BUILD_MANIFEST.json` with commit SHA, compiler version, per-file SHA-256 and flags.
4. Do not attach the 16 `apps/demos` binaries to the project release unless listed in the manifest as demos.
5. Add a Linux job (container) that builds and runs headless tests; windowed apps report "not run (no display)" rather than failing.

**Exit gate:** a deliberate compile error makes CI red; a deliberate missing test dir makes the coverage job red; a release dry-run from `develop` produces the exact asset list in the manifest.

### 2B — Green test suite (MA-03)

1. `cformat`: exclude `apps/clsp/examples/broken.cp` from the idempotency corpus (or move it to a negative-test list).
2. `stillroom-backend`: align server response and test expectation on one message; fix whichever contradicts the documented API.
3. `pacman`: repair the browser gameplay assertion so scripted input drives a real state change, or gate it explicitly behind the WASM harness availability.
4. Add a GUI-session preflight helper used by every GUI test: when `CGSSessionScreenIsLocked` is true (or no display on Linux), skip with a clear reason; non-GUI tests in the same project must still run.
5. Make `scripts/test-all.sh` produce a machine-readable summary (`tests/results.json`) with passed/failed/skipped counts per project.

**Exit gate:** `scripts/test-all.sh` exits 0 on this Mac when unlocked, and exits 0 with explicit GUI skips when locked; no project is silently omitted.

### 2C — Missing deliverables (MA-06)

1. `maze-3d`, `retro-maze-3d`, `snake`: add `tests/<game>/test_*.py` (headless logic + WASM smoke), `benchmarks/<game>/bench.py` + `results.md`, `docs/screenshots/<game>/` (move or copy from `games/<game>/*.png` and reference from README), `dist/<game>-macos-arm64 --release` binary, and `build.ps1` (functional or explicitly unsupported with reason). Add `--sanitize=none` to their `build.sh`.
2. `cedit`: add `benchmarks/cedit/bench.py` + `results.md` (edit/open/save throughput, no external original available — say so).
3. Rebuild `cmemcached` and `tic-tac-toe` release binaries with `--sanitize=none`; verify `otool -L` no longer shows `libclang_rt.ubsan_osx_dynamic.dylib`.

**Exit gate:** coverage job from 2A passes; `otool -L` audit reports zero UBSan dylib links across all dist binaries.

### 2D — Benchmark correctness (MA-07)

1. `benchmarks/mu/bench.py`: on Darwin always divide `ru_maxrss` bytes by 1024; remove the `> 10_000_000` heuristic. Regenerate `mu/results.md` and `benchmarks/compare` rows; restore the honest streaming-vs-mock story.
2. `cshell-parser`: headline uses the like-for-like cold median (`--check` 281 ms vs dash 62 ms, `C+ slower 4.5x`) or explicitly labels the in-process comparison; never mix boundaries.
3. `sewing-pattern`: regenerate the table from the raw JSON (7,213.80 ms / 90,896 KB / 5.6% or the corrected measured values — whichever the rerun confirms).
4. `cblender`: relabel 2,310x as "C+ with BVH + shadows + Phong vs unshaded brute-force Python reference" or replace the baseline; use median, not min.
5. `cpip`: report median in prose and table, or rename to "best of N" everywhere; `crsync`: correct prose to table (5.1x slower); `macos-launcher`: fix idle CPU table to JSON value; `rivet-actors`/`cplusdb`/`stillroom-backend`: one verdict per project across `results.md` and `benchmarks/compare/cli.md`.

**Exit gate:** no benchmark doc reports `2,080,768 KB`; every `results.md` table row matches its JSON block; no project has two conflicting verdicts.

### 2E — Benchmark comparability and method standard (MA-08, MA-09)

1. Publish `benchmarks/METHODOLOGY.md`: median-of-N (N ≥ 5, warm-up stated), record machine/OS/compiler/baseline version/host load, record dataset equivalence, and define allowed comparison classes (same work, same boundary, same platform).
2. Reclassify or relabel each non-equivalent headline listed in MA-08: either add a comparable baseline or annotate the row with what differs. Where a real original can be installed locally (nginx, memcached, DuckDB, LevelDB, ImageMagick, pandoc), add the local baseline in a follow-up task and mark the existing non-equivalent row as "reference only".
3. Replace single-run and best-of measurements with medians across the flagged projects (`cgimp`, `chtop`, `ctmux`, `cgit` partial rows, `cvi` micro-bench, `smoo`, `cmemcached`, `cnginx`, `ckafka`, `cpostgres`-adjacent rows).
4. Root README picks one sub-metric per project; add a "mixed/slower" note where the project's own table has slower rows (`csqlite`, `cduck`) or fix the headline.

**Exit gate:** `METHODOLOGY.md` exists; every root-README row cites a `results.md` cell that uses the same metric and boundary.

### 2F — Safety, platform and docs truth (MA-04, MA-12, MA-13, MA-18)

1. Rewrite safety wording: replace "the memory-safe, C-compatible language" with accurate framing and link to a new `docs/SAFETY.md` that states what C+ 0.3.3-alpha checks, what it does not, the 6 ObjC shims, and the build flags used.
2. Remove `--no-werror` where the project compiles clean; record each remaining occurrence with a reason. Adopt `--strict` in CI for new code.
3. Platform matrix: update the README badge to what is actually supported (`macOS arm64`, `Linux (partial, CI-verified)`, `Windows (unofficial, scripts provided, untested)`), align the 25 project READMEs with their `build.ps1`, fix the two silent no-op `build.ps1`, and fix the "only system library + SDL3" claim by listing real runtime dependencies.
4. Regenerate project counts and test counts from `docs/audit/PROJECT_INVENTORY.json` (single source of truth) — CONTRIBUTING, ROADMAP, overviews, root README. Fix broken `cduck`/`cgimp` images.
5. Normalise build-script contract: accept `CPLUS` and `CPLUS_BIN`, implement `--debug` correctly, output to `bin/<slug>`, `chmod +x` the two non-executable scripts. Remove stale release-workflow comments.
6. Fix `cobs` argument validation order (validate RTMP URL before display probe) and game dependency docs.

**Exit gate:** grep for "memory-safe" returns only qualified statements; every project README platform note matches its `build.ps1`; doc counts equal the inventory.

### 2G — Supply-chain controls (MA-11, MA-19)

1. Add `SECURITY.md` (disclosure policy + contact).
2. Add per-project and consolidated licence inventory; state `doom-cplus` is GPL-2.0 (remove "everything MIT").
3. Generate CycloneDX SBOM in the release workflow (toolchain + third-party libs + project list) and attach it.
4. `bootstrap-toolchain.sh`: verify the compiler tarball SHA-256 against the release checksums before extraction; fail closed.
5. Optional hardening: CodeQL/build-action scanning, a smoke fuzz run for parsers (`cshell-parser`, `csql-parser`, `cjq`, `cwasm`), secret scanning workflow.

**Exit gate:** `SECURITY.md` and `sbom.json` exist in the next release; bootstrap fails on a tampered checksum.

### 2H — README regeneration (CSH-91, follows 2C–2F)

- Regenerate the root README benchmark table and project gallery from the corrected per-project results and the inventory; verdict wording "C+ faster Xx" / "C+ slower Xx"; one merged project+gallery layout.

**Exit gate:** every README row traces to a `results.md` value and every project card traces to the inventory.

## 3. Phase 3 — Toolchain and CI hardening

### 3A — Compiler pin decision (MA-05)

**Decision required before Phase 3B:** stay on `0.3.3-alpha` or migrate to `0.4.0-alpha`.

- **Option A — migrate to 0.4.0-alpha:** fixes the docs/public mismatch and unlocks Windows compilers. Cost: fix all compile errors across 75 projects (`uq` 36, `csqlite` 27, `catatui` 2, `cpython` 2 in the sample), re-run every test and benchmark, rebuild every `dist/` binary, and verify no runtime regressions. Sequential after Phase 2 so the tree is green first.
- **Option B — hold on 0.3.3-alpha:** cheaper and keeps measured numbers stable; must correct the repo's claim to say the pin is deliberate and document why, and drop the Windows badge claim.

Recommended: **Option A after Phase 2 closes**, run as its own workstream with per-project commits and the full test matrix as acceptance.

### 3B — Toolchain upgrade execution (if Option A)

1. Bump SDK/CI pin and `docs/BUILDING.md`; keep 0.3.3 pinned in a compatibility note.
2. Fix compile errors project-by-project; land in batches by category.
3. Re-run `scripts/test-all.sh` and `scripts/build-all.sh --release`; regenerate all benchmarks.
4. Rebuild `dist/` with the new compiler; re-verify UBSan-free binaries.

**Exit gate:** 75/75 build, test suite green under locked-session rules, benchmark deltas within noise or disclosed.

### 3C — Release automation and docs regeneration (MA-10, MA-13)

- Release workflow emits raw binaries + clean tarballs + checksums + SBOM + build manifest; docs generation scripts for project tables; release notes generated from merged PR titles.

## 4. Phase 4 — Ecosystem gaps and Modern C+ migration

### 4A — Ecosystem gaps (MA-17)

Ordered by value; each is a separate project with tests, benchmark where applicable, README, screenshots and release binary:

1. **Official C+ language server (HIGH)** — adapter over `c+ check --diagnostics-format=json`, workspace symbols/go-to-definition, VS Code extension; basis can be `apps/clsp`.
2. **Package manager / manifest / lockfile (HIGH)** — local manifest + lockfile first, optional `c+ fetch`; registry later.
3. **Profiler integration (MEDIUM)** — sampling + allocation-profile workflow documented and tested.
4. **`c+ fmt` integration (MEDIUM)** — adopt `apps/cformat` CLI semantics.
5. **Shared-library authoring guide + test (MEDIUM)**.
6. **Plugin ABI contract (LOW)**, **`c+ init` templates (LOW)**, **doc generator (LOW)**.

These belong to the compiler repo unless delivered as showcase reference implementations; keep the showcase itself to working apps.

### 4B — Modern C+ migration (MA-14)

Follows [`docs/MODERN_CPLUS_MIGRATION_PLAN.md`](MODERN_CPLUS_MIGRATION_PLAN.md). Value-driven, not count-chasing:

| Wave | Scope | Projects | Est. engineer-days |
| --- | --- | ---: | ---: |
| 1A | Databases | 9 | 35–59 |
| 1B | Shells & coreutils | 7 | 25–42 |
| 1C | Networking | 11 | 27–46 |
| 1D | Developer tools | 24 | 55–95 |
| 2 | Desktop/apps | remainder | per plan |
| 3 | Games | 7 | per plan |

Each migration PR: one ownership family or one project, existing suite green, leak/ASan clean, C ABI and on-disk/wire formats unchanged, benchmark within 5%. No migration PR bundles a compiler upgrade.

## 5. Phase 5 — Release cut and public verification

Ordered checklist; every item must be evidenced from a **clean clone** of `develop`:

1. P0 register empty; `MASTER_AUDIT.md` updated with the closure evidence.
2. `git clone` fresh, `scripts/bootstrap-toolchain.sh` (with checksum), `scripts/build-all.sh --release` → 75/75.
3. `scripts/test-all.sh` → exit 0 (GUI tests unlocked or explicitly skipped with reasons).
4. Coverage job passes (every project has build script, tests, benchmark, docs screenshot, dist binary).
5. Release workflow dry-run produces raw binaries + tarballs for all 75 macOS arm64 projects (and documented Linux set), `SHA256SUMS.txt`, `sbom.json`, `BUILD_MANIFEST.json`; all hashes verify.
6. Tag the release from `develop`; update release title/body; verify every README download link resolves (link check returns 200).
7. Root README benchmark table and project gallery regenerated from results/inventory; benchmark verdicts consistent with per-project tables; count correct.
8. Docs consistency sweep: README, CONTRIBUTING, BUILDING, ROADMAP, overviews, audit register all agree with inventory.
9. Showcase site (`haseeb-heaven/c-plus` `website/`) manifest includes only production-grade projects; screenshots and WASM demos verified live (`cgimp` Play and any other `web/index.html?app=` entries).
10. Linux validation run recorded in the release notes; Windows clearly labelled untested (or verified if 0.4.0 migration landed).
11. `develop` and `main` synced; merged branches removed; release notes list the changes since `v1.0.0`.

## 6. Finding → phase map

| Master ID | Severity | Phase | Task |
| --- | --- | --- | --- |
| MA-01 | P0 | 2A, 5 | release rebuild + README release table |
| MA-02 | P0 | 2A | CI and release gates |
| MA-03 | P0 | 2B | test suite green |
| MA-04 | P0 | 2F | safety wording, flags, shims, UBSan |
| MA-05 | P1 | 3A–3B | compiler pin decision/migration |
| MA-06 | P1 | 2C | missing deliverables |
| MA-07 | P1 | 2D | benchmark correctness fixes |
| MA-08 | P1 | 2E | comparability labels/baselines |
| MA-09 | P1 | 2E | methodology standard |
| MA-10 | P1 | 2A | release provenance |
| MA-11 | P1 | 2G | supply chain |
| MA-12 | P1 | 2F | platform claims |
| MA-13 | P1 | 2F | documentation drift |
| MA-14 | P1 | 4B | Modern C+ migration |
| MA-15 | P2 | 2F | cobs validation order |
| MA-16 | P2 | 2F | dependency docs |
| MA-17 | P2 | 4A | ecosystem gaps |
| MA-18 | P2 | 2F | script contract hygiene |
| MA-19 | P2 | 2G | toolchain bootstrap checksum |

## 7. Risks and open decisions

| ID | Item | Impact | Mitigation / owner |
| --- | --- | --- | --- |
| D1 | Stay on C+ 0.3.3-alpha or migrate to 0.4.0-alpha? | 0.4.0 unlocks Windows but breaks all sampled projects | Decide after Phase 2 is green; migrate as a separate workstream |
| D2 | Public safety wording | Legal/trust exposure from "memory-safe" claim | Adopt accurate framing in 2F; link compiler `LIMITATIONS.md` |
| D3 | GPL-2.0 `doom-cplus` in an MIT-claimed repo | Licence misstatement | Explicit per-project licence inventory in 2G |
| D4 | Release signing / notarization | macOS Gatekeeper friction; unsigned binaries | Document clearly; notarization optional follow-up |
| D5 | Benchmarks with no installable original (nginx, memcached, LevelDB, DuckDB) | Weaker parity evidence | Install baselines in CI image where feasible; label reference-only otherwise |
| R1 | GUI tests depend on desktop session state | Flaky red suite | Lock-aware preflight (2B) |
| R2 | Benchmark numbers depend on a quiet host | Non-reproducible headline numbers | Methodology locks to median with recorded host load (2E) |
| R3 | Disk space on the device | Builds/benchmarks fail mid-run | Clean worktrees and `bin/` before Phase 3 rebuilds |

## 8. Definition of Done (every Phase 2 task)

- Code/doc change on a `feature/*` branch, PR into `develop`.
- Acceptance criteria from the finding evidenced with command output on this machine.
- Affected project tests pass (or skip explicitly for locked GUI) and at least one test covers the new behaviour where behaviour changed.
- Root README / project README updated if a claim or number changed.
- `MASTER_AUDIT.md` register status updated when the finding closes.
