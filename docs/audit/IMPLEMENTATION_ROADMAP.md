# Implementation Roadmap — C+ Apps & Games Showcase

**Date:** 2026-12-26
**Baseline:** `develop` @ `d192974` (75 projects: 68 apps, 7 games)
**Companion:** [`MASTER_AUDIT.md`](MASTER_AUDIT.md) — finding IDs (`MA-xx`) refer to its register; sub-IDs (`A1-xx`, `A2-PQ/BM-xxx`, `A3-xxx`) refer to the workstream evidence documents indexed there.
**Model:** each workstream is a separate branch/PR into `develop`; a PR merges only when its acceptance criteria are evidenced on this machine.

## 0. Rules

- **Truth over polish.** Every public claim ships only with a command in this repo that produces the evidence; release tables are generated from `gh release view`, not copied by hand.
- **Never weaken a test to make it pass.** Fix the product or the fixture; a GUI test that needs a display must skip explicitly with a reason.
- **Real ports, Modern C+ only** (no `--legacy-c`); benchmarks compare like-for-like work and boundaries; when C+ is behind, say "slower".
- **Release gate:** no tag until the P0 register is empty and the Phase 5 checklist passes from a clean checkout.

## 1. Status snapshot

| Phase | Scope | State |
| --- | --- | --- |
| 1 | Audits A1–A4 + synthesis (`MASTER_AUDIT.md`, this roadmap) | **Complete** |
| 2 | P0/P1 fixes + production upgrades | **In progress** — upgrades landed; P0/P1 fixes queued |
| 3 | Toolchain decision, release automation, SBOM, coverage, docs regeneration | Planned |
| 4 | Ecosystem gaps, Modern C+ migration, new ports | Planned |
| 5 | Clean release cut and public showcase verification | Planned |

Landed ahead of this roadmap (verified in `develop` @ `d192974`): `cwasm` (#102, HAS-31), `cgimp` browser-playable WASM (#107), `cbrowser` production (#109), `smoo` production (#110), `theos-reader` production (#111).

---

## Phase 2 — Trust and integrity

**Goal:** close every P0 and P1 finding about release state, CI honesty, test greenness, benchmark integrity, safety claims, documentation truth and supply chain.

### 2A — Release and CI integrity — MA-01, MA-02, MA-10, MA-18, MA-19

- **Deliverables:** `ci.yml` without `continue-on-error` and with SHA-pinned actions; new coverage/consistency job checked against `PROJECT_INVENTORY.json`; rewritten `release.yml` (explicit expected-project list, fail on missing build, raw binaries + `COPYFILE_DISABLE=1` tarballs, `SHA256SUMS.txt`, `sbom.json`, `BUILD_MANIFEST.json`); Linux CI job; `bootstrap-toolchain.sh` checksum verification.
- **Acceptance criteria:** deliberate compile error → CI red; missing `tests/` dir → coverage job red; release dry-run fails on one broken project; dry-run manifest reproduces every asset; zero `._` members; checksums verify; tampered compiler tarball aborts bootstrap.
- **Parallelism:** independent of 2B, 2D, 2E, 2F, 2G. 2H (README regeneration) depends on 2A, 2C, 2D, 2E, 2F.

### 2B — Green test suite — MA-03

- **Deliverables:** fixes for `cformat` (exclude `apps/clsp/examples/broken.cp` from positive corpus), `stillroom-backend` (align message with documented API), `pacman` (repair scripted-input assertion); shared GUI lock/display preflight with explicit skip reasons; `tests/results.json` summary.
- **Acceptance criteria:** `scripts/test-all.sh` exits 0 on this Mac both unlocked and locked (with explicit GUI skips); no project silently omitted.
- **Parallelism:** independent PR; can run alongside everything in Phase 2.

### 2C — Missing deliverables — MA-06 (and MA-04 rebuild part)

- **Deliverables:** for `maze-3d`, `retro-maze-3d`, `snake` — `tests/<game>/test_*.py`, `benchmarks/<game>/bench.py` + `results.md`, `docs/screenshots/<game>/`, `dist/<game>-macos-arm64` (`--release`), `build.ps1` (functional or explicit unsupported), `--sanitize=none`; `benchmarks/cedit/bench.py` + `results.md`; rebuild `cmemcached` and `tic-tac-toe` with `--sanitize=none`.
- **Acceptance criteria:** coverage job passes for all 75 projects; `otool -L` audit reports zero UBSan dylib links across every dist binary.
- **Parallelism:** the three games (one PR per game or one games PR) and `cedit` can run in parallel; the UBSan rebuild is a tiny independent PR.

### 2D — Benchmark correctness — MA-07

- **Deliverables:** `mu` RSS conversion by platform + regenerated `results.md` and compare rows; cshell-parser cold-median headline; sewing-pattern table regenerated from JSON; cblender baseline relabelled and median; cpip/crsync/macos-launcher text corrected; mu streaming slowdown disclosed.
- **Acceptance criteria:** no results file reports a 7-digit KB value; every table matches its JSON block; zero cross-doc verdict contradictions for `rivet-actors`, `cplusdb`, `stillroom-backend`; README cshell-parser row cites the cold figure.
- **Parallelism:** independent per-project fixes; can split across agents (`mu`+`compare`, `cshell-parser`+`README`, remaining projects).

### 2E — Benchmark comparability and methodology — MA-08, MA-09

- **Deliverables:** new `benchmarks/METHODOLOGY.md`; relabelled or re-baselined headline rows listed in MA-08; medians replacing single-run/best-of on flagged projects; one headline metric per project (flag mixed rows for `csqlite`, `cduck`).
- **Acceptance criteria:** every README benchmark row cites a `results.md` cell with the same metric, boundary and platform; flagged rows either have a local comparable baseline or are labelled "reference only — differs in X"; no single-run headline without a stated reason.
- **Parallelism:** methodology doc first (quick), then per-project fixes in parallel; runs alongside 2D (coordinate on the same files).

### 2F — Safety, platform and docs truth — MA-04, MA-12, MA-13, MA-15, MA-16, MA-18

- **Deliverables:** `docs/SAFETY.md`; reworded "memory-safe" copy in README/BUILDING; `--no-werror` removed where clean or justified; corrected platform badge/matrix and ~25 project READMEs; fixed silent no-op `build.ps1`; runtime-dependency table; regenerated counts/test counts from inventory; fixed broken cduck/cgimp images; CONTRIBUTING/ROADMAP updates; `cobs` URL validation order; game dependency docs; `chmod +x` build scripts and stale workflow comments removed.
- **Acceptance criteria:** "memory-safe" only appears qualified; every project README platform note matches its `build.ps1`; doc counts equal the inventory; no broken relative image links; `cobs` malformed URL gives URL error; `git ls-files -s '*/build.sh'` all `100755`.
- **Parallelism:** safety wording + platform matrix + docs counts can be three parallel PRs.

### 2G — Supply-chain controls — MA-11

- **Deliverables:** `SECURITY.md`; per-project + consolidated licence inventory (doom-cplus GPL-2.0); CycloneDX SBOM in release; secret scanning workflow; optional SAST + parser fuzz smoke run.
- **Acceptance criteria:** `SECURITY.md` and `sbom.json` exist in the next release; licence inventory covers all 75 projects; CI secret-scan job runs.
- **Parallelism:** independent of other workstreams (SBOM attachment coordinates with 2A release workflow).

### 2H — README regeneration — MA-06, MA-08 (CSH-91 style)

- **Deliverables:** regenerate root README benchmark table + merged project/screenshot gallery from corrected per-project results and the inventory; verdict wording "C+ faster Xx" / "C+ slower Xx"; correct counts.
- **Acceptance criteria:** every README row traces to a `results.md` value and every project card to the inventory.
- **Parallelism:** runs last in Phase 2, after 2C–2F.

**Phase 2 exit gate:** P0 register empty; all Phase 2 PRs merged; `scripts/build-all.sh --release` 75/75 and `scripts/test-all.sh` exit 0 from a clean clone on this Mac.

---

## Phase 3 — Toolchain, CI hardening and evergreen docs

**Goal:** resolve the compiler pin and make the release process self-verifying.

### 3A — Compiler pin decision — MA-05

- **Deliverable:** decision record (Option A migrate to `0.4.0-alpha`, or Option B hold `0.3.3-alpha` and correct the claim/Windows badge). Recommended: Option A after Phase 2 is green, because 0.4.0 unlocks the first Windows compilers and ends the upstream/docs mismatch.
- **Acceptance criteria:** decision documented in `docs/BUILDING.md` (and tracker); no source or doc still implies a version the repo does not use.
- **Parallelism:** decision required before 3B only; everything in Phase 2 is independent of it.

### 3B — Compiler migration execution (if Option A) — MA-05

- **Deliverables:** SDK/CI pin bump; project-by-project compile fixes in category batches (`uq`, `csqlite`, `catatui`, `cpython` first from the sample); rerun full test matrix and benchmarks; rebuild all `dist/`.
- **Acceptance criteria:** 75/75 build under 0.4.0-alpha; test suite green; benchmark deltas within noise or disclosed; `otool -L` clean.
- **Parallelism:** batch by category across parallel PRs once the SDK pin and first fixes merge.

### 3C — Release automation, SBOM and evergreen docs — MA-10, MA-13

- **Deliverables:** release notes generated from merged PRs; docs tables generated by script from inventory/results; `docs/ROADMAP.md` rewritten or marked superseded by this roadmap.
- **Acceptance criteria:** release notes list changes since the previous tag; regenerating docs is one script and produces no diff when run on a clean tree.
- **Parallelism:** overlaps with 2A/2G outputs; can run in parallel with 3B.

---

## Phase 4 — Ecosystem, Modern C+ and new ports

**Goal:** close genuine ecosystem gaps, raise Modern C+ adoption where it matters, and add only genuinely missing projects.

### 4A — Ecosystem gaps — MA-17

Value order; each item is its own project/PR with tests, benchmark where applicable, README, screenshot and release binary (compiler-repo work unless delivered as a showcase reference):

1. Official C+ language server (HIGH) — adapter over `c+ check --diagnostics-format=json`, workspace symbols/definition, VS Code extension (can build on `apps/clsp`).
2. Package manager / manifest / lockfile (HIGH) — local manifest + lockfile first, deterministic offline build, registry later.
3. CPU/memory profiler integration (MEDIUM).
4. `c+ fmt` integration (MEDIUM) adopting `apps/cformat` CLI semantics.
5. Shared-library authoring guide + C-consumer test (MEDIUM).
6. Plugin ABI contract (LOW), `c+ init` templates (LOW), doc generator (LOW).

- **Acceptance criteria:** per item from [ECOSYSTEM_GAP_ANALYSIS.md](ECOSYSTEM_GAP_ANALYSIS.md) (live diagnostics/hover/definition; reproducible offline build from a lockfile; `c+ fmt --check` from a clean SDK; documented shared-library example loaded by plain C).
- **Parallelism:** items 1, 2, 3, 5 are independent and can run in parallel; 4, 6, 7, 8 are small follow-ups.

### 4B — Modern C+ migration — MA-14

Follows [`MODERN_CPLUS_MIGRATION_PLAN.md`](../MODERN_CPLUS_MIGRATION_PLAN.md), value-driven, one ownership family or one project per PR.

| Wave | Scope | Projects | Est. engineer-days | Parallelism |
| --- | --- | ---: | ---: | --- |
| 1A | Databases | 9 | 35–59 | Per-project PRs in parallel; `csqlite`, `cleveldb`, `cpg`, `cduck`, `cdbstudio` first |
| 1B | Shells & coreutils | 7 | 25–42 | Per-project PRs in parallel; `csh`, `cbash`, `ccoreutils` first |
| 1C | Networking | 11 | 27–46 | Per-project PRs; `cnginx`, `chaproxy`, `ccurl`, `cpostman` first |
| 1D | Developer tools | 24 | 55–95 | `ccplus`, `cgit`, `cedit`, `cgdb`, `ctreesitter` first; YES projects skipped unless touched |
| 2 | Desktop/apps | remainder | per plan | Only when a project is touched for another reason |
| 3 | Games | 7 | per plan | Low priority |

- **Acceptance criteria per PR:** existing suite green, leak/ASan clean, C ABI and on-disk/wire formats unchanged, benchmark within 5%, no compiler upgrade bundled.
- **Parallelism:** waves can overlap by category; different projects are independent branches.

### 4C — New ports (only after audit)

- **Candidate already planned:** Blood Browser → Modern C+ (`apps/bloodbrowser`), see [docs/plans/blood-browser-port.md](../plans/blood-browser-port.md) — large multi-wave port; start only after Phase 2/3 gates so the release is trustworthy first.
- **Rule:** add only genuinely missing capability, never a toy; each new project ships the full deliverable set (tests, benchmark, screenshots, README, release binary).

---

## Phase 5 — Release cut and public verification

**Goal:** publish a release that matches the repository and keep `develop`/`main`/showcase consistent.

Ordered checklist, every item evidenced from a **clean clone** of `develop`:

1. P0 register empty; `MASTER_AUDIT.md` register updated with closure evidence.
2. Fresh clone → `scripts/bootstrap-toolchain.sh` (checksum-verified) → `scripts/build-all.sh --release` → 75/75.
3. `scripts/test-all.sh` → exit 0 (GUI tests unlocked or explicitly skipped with reasons).
4. Coverage job passes.
5. Release dry-run produces raw binaries + clean tarballs for all 75 macOS arm64 projects (plus documented Linux set), `SHA256SUMS.txt`, `sbom.json`, `BUILD_MANIFEST.json`; all hashes verify.
6. Tag from `develop`; update release title/body; every README download link returns HTTP 200.
7. Root README benchmark table and project gallery regenerated; verdicts match per-project tables; counts match inventory.
8. Docs consistency sweep: README, CONTRIBUTING, BUILDING, ROADMAP, overviews, audit register agree with inventory.
9. Showcase site manifest includes only production-grade projects; WASM demos (`web/index.html?app=…`, including `cgimp`) verified live.
10. Linux validation run recorded in release notes; Windows marked untested unless 3B landed.
11. `develop` and `main` synced; merged branches deleted; release notes list changes since `v1.0.0`.

- **Parallelism:** items 7–10 can be verified in parallel once items 1–6 pass.

---

## Finding → phase map

| Master ID | Severity | Phase / workstream |
| --- | --- | --- |
| MA-01 | P0 | 2A + 5 |
| MA-02 | P0 | 2A |
| MA-03 | P0 | 2B |
| MA-04 | P0 | 2F + 2C |
| MA-05 | P1 | 3A–3B |
| MA-06 | P1 | 2C + 2H |
| MA-07 | P1 | 2D |
| MA-08 | P1 | 2E |
| MA-09 | P1 | 2E |
| MA-10 | P1 | 2A |
| MA-11 | P1 | 2G |
| MA-12 | P1 | 2F |
| MA-13 | P1 | 2F |
| MA-14 | P1 | 4B |
| MA-15 | P2 | 2F |
| MA-16 | P2 | 2F |
| MA-17 | P2 | 4A |
| MA-18 | P2 | 2F + 2A |
| MA-19 | P2 | 2A / 2G |

## Risks and open decisions

| ID | Item | Impact | Mitigation / owner |
| --- | --- | --- | --- |
| D1 | Stay on C+ 0.3.3-alpha or migrate to 0.4.0-alpha? | 0.4.0 unlocks Windows but breaks all sampled projects | Decide after Phase 2 is green; migrate as a separate workstream |
| D2 | Public safety wording | Trust/legal exposure from "memory-safe" claim | Adopt accurate framing in 2F; link compiler `LIMITATIONS.md` |
| D3 | GPL-2.0 `doom-cplus` in an MIT-claimed repo | Licence misstatement | Per-project licence inventory in 2G |
| D4 | Release signing / notarization | macOS Gatekeeper friction | Document clearly; notarization optional follow-up |
| D5 | Benchmarks with no installable original (nginx, memcached, LevelDB, DuckDB) | Weaker parity evidence | Install baselines in CI image where feasible; label reference-only otherwise |
| R1 | GUI tests depend on desktop session state | Flaky red suite | Lock-aware preflight (2B) |
| R2 | Benchmark numbers depend on a quiet host | Non-reproducible headline numbers | Median-of-N with recorded host load (2E) |
| R3 | Disk space on the device | Builds/benchmarks fail mid-run | Clean worktrees and `bin/` before rebuild batches |

## Definition of Done (every task)

- Change on a `feature/*` branch, PR into `develop`; no app, test, benchmark or workflow file touched without its own PR scope.
- Acceptance criteria from the finding evidenced with command output on this machine.
- Affected tests pass (or skip explicitly for locked GUI), with a test covering new behaviour where behaviour changed.
- Root/project README updated if a claim or number changed; `MASTER_AUDIT.md` register status updated when the finding closes.
