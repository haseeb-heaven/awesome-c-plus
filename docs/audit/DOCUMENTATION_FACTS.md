# Documentation Fact Audit (Phase 1, workstream A3)

Companion to the four required deliverables (`SAFETY_GUARANTEES.md`, `PLATFORM_SUPPORT_MATRIX.md`, `SECURITY_AUDIT.md`, `ECOSYSTEM_GAP_ANALYSIS.md`). This file records every false or misleading statement found in the repository documentation — root `README.md`, `CONTRIBUTING.md`, `docs/*.md`, `docs/overviews/*.md`, and the project READMEs — with the command and observation that refutes or qualifies it, plus a list of significant claims that were checked and found true.

- **Snapshot:** `haseeb-heaven/awesome-c-plus` at `331799e` (develop, 2026-12-26). 74 projects = 67 under `apps/` + 7 under `games/` (verified: `ls -d apps/*/ | grep -vE 'demos|tools' | wc -l` → 67; `ls -d games/*/ | grep -v common | wc -l` → 7).
- All findings below use the same six fields as the other audit files (severity, affected files, reproduction, evidence, recommended fix, acceptance criteria, workstream).

## Findings

### A3-DOC-01 — Download table links missing assets and misstates release contents
- **Severity:** HIGH · **Cross-ref:** `A3-PLAT-01`
- **Affected files:** `README.md:17-20, 27-41`; `docs/BUILDING.md:173-224`
- **Reproduction:** `gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name'`; check each URL name in the README table against that list.
- **Evidence:** README says 18 macOS and 12 Linux binaries; actual release has 17 project macOS archives + 16 demo archives (33) and 11 Linux archives. Linked but absent: `cbrowser-macos-arm64.tar.gz`, `cpython-macos-arm64.tar.gz`, `cpython-linux-x86_64.tar.gz`, `doom-cplus-macos-arm64.tar.gz`, `doom-cplus-linux-x86_64.tar.gz`. Text: "the `catatui` asset is `batatui` renamed; its macOS arm64 binary is still attached as `batatui-macos-arm64`" — no `batatui-*` asset exists; the asset is `catatui-macos-arm64.tar.gz`. Stated "Not yet on Linux" list omits ~60 projects that also have no Linux archive.
- **Recommended fix:** Rebuild the release from current develop, regenerate the table from `gh release view`, and remove claims about specific assets that are not attached.
- **Acceptance criteria:** every README link resolves; counts match asset list; no non-existent asset names.
- **Workstream:** docs / release

---

### A3-DOC-02 — "Every project ... release build, tests, benchmarks, screenshots. No stubs." is false for four projects
- **Severity:** HIGH · **Cross-ref:** `A3-PLAT-02`
- **Affected files:** `README.md:14-15`; `games/snake/`, `games/maze-3d/`, `games/retro-maze-3d/`, `apps/cedit/`
- **Reproduction:** `for p in snake maze-3d retro-maze-3d cedit; do ls tests/$p benchmarks/$p docs/screenshots/$p 2>&1; done`
- **Evidence:** `snake`, `maze-3d`, `retro-maze-3d` lack `tests/`, `benchmarks/`, `docs/screenshots/<project>/`, `dist/`, `build.ps1`; `cedit` lacks `benchmarks/`. The root README's own benchmark table also flags `cedit`, `snake`, `maze-3d`, `retro-maze-3d` as "headless render / feature self-test only (no benchmark table)" — contradicting the top-line "every project has measured benchmarks".
- **Recommended fix:** Add the missing artifacts or state the exception explicitly at the top of the README and adjust the project badge/count claim; add a layout CI check.
- **Acceptance criteria:** no README claim about "every project" is contradicted by the tree or by the README itself.
- **Workstream:** docs

---

### A3-DOC-03 — "the memory-safe, C-compatible language" overstates C+ safety
- **Severity:** HIGH · **Cross-ref:** `A3-SAFE-01`
- **Affected files:** `README.md:10-12, 90-104`; `docs/BUILDING.md:3-5`
- **Reproduction:** `grep -n 'memory-safe' README.md docs/BUILDING.md`; compare with `haseeb-heaven/c-plus` `docs/LIMITATIONS.md:3-6`.
- **Evidence:** compiler docs explicitly call it experimental alpha, "not memory-safe in every situation", "must not be represented as production-grade memory safety". Showcase docs have no qualifier and mention none of the limits (no borrow checker/lifetimes, raw pointers, trusted C ABI, `--legacy-c` unsafe).
- **Recommended fix:** Use the compiler's own qualified wording and link its limitations.
- **Acceptance criteria:** no unqualified "memory-safe" claim in showcase docs.
- **Workstream:** docs

---

### A3-DOC-04 — Internal project count contradiction (73 vs 74)
- **Severity:** LOW
- **Affected files:** `README.md:99` ("These 73 projects exercise the language…") vs `README.md:5, 108` ("74 projects") and the badge.
- **Reproduction:** `grep -n '73 projects\|74 projects' README.md`
- **Evidence:** the tree contains 74 projects (67 + 7). The "Why C+" bullet says 73.
- **Recommended fix:** change to 74.
- **Acceptance criteria:** one project count in the README.
- **Workstream:** docs

---

### A3-DOC-05 — "Every binary in dist/ is the same build that ships in the release" is false
- **Severity:** MEDIUM · **Cross-ref:** `A3-SEC-03`
- **Affected files:** `README.md:85-86`
- **Reproduction:** download `uq-macos-arm64.tar.gz` and compare SHA-256 with `apps/uq/dist/uq-macos-arm64`.
- **Evidence:** release binary `df8d3147…` (353,712 B) vs dist `5457214b…` (489,056 B).
- **Recommended fix:** Rebuild release from the same commit as `dist/`, or remove the claim and document the two provenance paths.
- **Acceptance criteria:** hashes match for all projects or the sentence is removed.
- **Workstream:** docs / release

---

### A3-DOC-06 — Runtime dependency claim ("only system library + SDL3") is false for 24 binaries
- **Severity:** MEDIUM · **Cross-ref:** `A3-PLAT-06`
- **Affected files:** `README.md:70-79`, `docs/BUILDING.md:84-93`
- **Reproduction:** `otool -L` over all 71 macOS `dist/` binaries.
- **Evidence:** 24 link non-system dylibs: SDL3 (Homebrew), `openssl@4` (`ccurl`, `cnginx`, `cssh`), `curl` (`cpostman`), and `@rpath/libclang_rt.ubsan_osx_dynamic.dylib` (`cmemcached`, `tic-tac-toe`). `brew install sdl3` is the only dependency the README names. Absolute `/opt/homebrew` rpaths make the binaries non-portable.
- **Recommended fix:** Publish the `otool -L` dependency table; either statically link or document all brew dependencies; fix the two `--sanitize=none` omissions.
- **Acceptance criteria:** README dependency section equals the actual linkage.
- **Workstream:** docs / platform

---

### A3-DOC-07 — Windows/Linux statements in BUILDING disagree with scripts
- **Severity:** MEDIUM · **Cross-ref:** `A3-PLAT-05`
- **Affected files:** `docs/BUILDING.md:211-216`
- **Reproduction:** `sed -n '16,35p' apps/smoo/build.sh`; `grep -n 'Linux' apps/cobs/README.md`
- **Evidence:** BUILDING lists `smoo` among projects whose AppKit shim has no non-macOS stub; `smoo/build.sh` has an explicit non-Darwin SDL3 branch and `smoo` README documents Linux support. The list omits `cobs` (macOS-only) and fails to note `theos-reader`/`sewing-pattern` hard-coded `/opt/homebrew` paths.
- **Recommended fix:** Derive the platform note from scripts/README platform sections (the matrix in `PLATFORM_SUPPORT_MATRIX.md` can be the source).
- **Acceptance criteria:** BUILDING's Linux notes match the build scripts.
- **Workstream:** docs

---

### A3-DOC-08 — Broken image links in three project READMEs
- **Severity:** LOW
- **Affected files:** `apps/cduck/README.md:10,12,268`; `apps/cgimp/README.md:16,21,261-262`
- **Reproduction:**
  ```sh
  python3 - <<'EOF'
  import re,glob,os
  for d in ['apps/cduck','apps/cgimp']:
      t=open(d+'/README.md').read()
      for m in re.finditer(r'!\[[^\]]*\]\(([^)]+)\)',t):
          print(d, m.group(1), os.path.exists(os.path.join(d,m.group(1))))
  EOF
  ```
- **Evidence:** both READMEs use `docs/screenshots/<project>/...png`, which resolves to `apps/<project>/docs/screenshots/...` (does not exist); the files live at repository root `docs/screenshots/...`, so the correct relative path is `../../docs/screenshots/<project>/...` (`docs/CONVENTIONS.md:144-146` specifies the `../../docs/...` form). (The `![alt](url)` matches in `apps/cedit/README.md:82,184` are markdown-syntax examples, not images — not a bug.)
- **Recommended fix:** Fix the paths in both READMEs; add a link-check to CI.
- **Acceptance criteria:** all `![]()` and `[]()` relative links in every README resolve on disk.
- **Workstream:** docs

---

### A3-DOC-09 — `docs/overviews/*.md` test counts are stale
- **Severity:** LOW
- **Affected files:** `docs/overviews/compilers-infra.md` (table rows for cpython, cplusdb, rivet-actors, stillroom-backend); `docs/overviews/ai-agents.md:7-9`
- **Reproduction:**
  ```sh
  for p in cpython cplusdb rivet-actors stillroom-backend cformat cshell-parser \
           mu macos-computer-use cplus-anything; do
    echo -n "$p "; python3 -m pytest --collect-only -q tests/$p 2>/dev/null | tail -1
  done
  ```
- **Evidence:** documented vs collected:
  - compilers-infra: cpython 39 vs 47; cplusdb 30 vs 23; rivet-actors 23 vs 34; stillroom-backend 24 vs 38 (ccplus 54, cshell-parser 52, csql-parser 59, cformat 67, cflex 72, cbison 71, ckafka 30 match).
  - ai-agents: mu "20 offline tests" vs 28 `def test_` / 28 collected; macos-computer-use "14 tests" vs 20; cplus-anything "20 tests" vs 23.
- **Recommended fix:** Replace hand-maintained counts with counts generated by a script (or remove the counts).
- **Acceptance criteria:** overview numbers match `pytest --collect-only` at merge time.
- **Workstream:** docs

---

### A3-DOC-10 — CONTRIBUTING.md is stale about project count and licensing
- **Severity:** MEDIUM
- **Affected files:** `CONTRIBUTING.md:3-4` ("showcase of 17 working projects"), `CONTRIBUTING.md:5` ("Everything here is MIT-licensed")
- **Reproduction:** `head -6 CONTRIBUTING.md`; `head -3 games/doom-cplus/LICENSE`
- **Evidence:** 74 projects exist now; `games/doom-cplus` is GPL-2.0. The licence claim conflicts with the root `LICENSE` and the subproject licence.
- **Recommended fix:** Update the count and say "MIT except where noted (see THIRD_PARTY_NOTICES.md — e.g. `games/doom-cplus` is GPL-2.0)".
- **Acceptance criteria:** CONTRIBUTING matches counts and licensing.
- **Workstream:** docs

---

### A3-DOC-11 — docs/ROADMAP.md is a stale Phase-0 snapshot with no notice
- **Severity:** MEDIUM
- **Affected files:** `docs/ROADMAP.md:1-57, 100-145`
- **Reproduction:** `head -20 docs/ROADMAP.md; grep -n '29 shipped\|python-parser\|red-browser\|tic-tac-toe' docs/ROADMAP.md | head`
- **Evidence:** it says "29 shipped projects", refers to pre-rename folders `python-parser` and `red-browser`, marks `tic-tac-toe` as "Terminal tic-tac-toe … no dist binary, no bench, no screenshot" (now an SDL3+WASM app with dist/tests), and lists proposed statuses that have since been delivered (only HAS-31 `cwasm` is still in flight). It also says the `python-parser` rename is "in flight".
- **Recommended fix:** Add a dated "historical, Phase 0" banner and move current status to this audit or a maintained doc; or archive it under `docs/history/`.
- **Acceptance criteria:** no reader can mistake ROADMAP for current state.
- **Workstream:** docs

---

### A3-DOC-12 — BUILDING.md "Every project commits a release build to dist/" and per-project build-script contract are not true
- **Severity:** MEDIUM · **Cross-ref:** `A3-PLAT-02`, `A3-PLAT-08`
- **Affected files:** `docs/BUILDING.md:163-171, 124-128`; `docs/CONVENTIONS.md:54-69`
- **Reproduction:** `ls games/*/dist/*`; the checks in `A3-PLAT-02` and `A3-PLAT-08`.
- **Evidence:** 3 projects lack `dist/`; 38 of 75 `build.sh` ignore `--debug` (hard-code `--release`), 3 don't start with `#!/usr/bin/env bash` / lack `set -euo pipefail` (`cplus-anything`, `macos-computer-use`, `mu`), 63 don't set the `CPLUS="${CPLUS:-c+}"` default, and 6 project scripts do not end with an `echo` of the binary path (`apps/caudacity`, `apps/chaproxy`, `apps/cnginx`, `apps/cpg`, `apps/stillroom-backend`, `games/doom-cplus`; `apps/demos` too).
- **Recommended fix:** Make the docs match reality or fix the scripts; add a contract-lint script to CI.
- **Acceptance criteria:** the stated contract holds for all projects (or is amended).
- **Workstream:** docs / platform

---

### A3-DOC-13 — CI description is stale and hides that build/test failures cannot fail the check
- **Severity:** MEDIUM · **Cross-ref:** `A3-PLAT-04`.
- **Affected files:** `docs/BUILDING.md:264-271`; `.github/workflows/ci.yml:104-116`
- **Reproduction:** `grep -n 'continue-on-error' .github/workflows/ci.yml`
- **Evidence:** the workflow marks build and test steps `continue-on-error: true` "while apps and games are still landing"; all 74 are now merged, yet the setting remains and the BUILDING paragraph repeats the transitional wording.
- **Recommended fix:** Remove `continue-on-error` (after tracking known failures) and update the CI section.
- **Acceptance criteria:** CI fails on regressions; docs describe the actual failure semantics.
- **Workstream:** docs / CI

---

### A3-DOC-14 — Root README child links and claims about build/test commands: verified list

The following are **not** findings (checked and true), recorded so the audit is a fact check rather than only a defect list:

| Claim | Verification | Result |
| --- | --- | --- |
| 74 projects, 67 apps + 7 games | `ls` counts | true |
| All local `[](path)`/`src=` links and project-card screenshots in root README exist | Python existence check over README links | 0 missing |
| Root README project cards cover all 74 projects | regex over table rows vs directories | true |
| 70 benchmark rows with original/C+ numbers parse and the verdict ratio ("faster Xx"/"slower Xx"/parity) matches within rounding | arithmetic check | true |
| `blood-benchmarks` is "13 benchmarks / 42 workloads" | `benchmarks/blood-benchmarks/README.md:8,31` | true |
| `web/index.html` has 8 game WASM entries + 5 CLI entries, 13 `.wasm` files exist | `ls web/wasm/*.wasm` (13) and `web/build-wasm.sh:164-165` | true |
| DOOM wasm "66 KB" | `web/wasm/doom.wasm` = 68,318 B (66.7 KiB) | true |
| Showcase gallery and WASM tests pass | `node tests/showcase/test_showcase.mjs` → 12 passed; `python3 -m unittest tests/wasm/test_wasm.py` → 7 tests OK | true |
| Windowed binaries accept `--selftest` headless | ran all 14 available windowed dist binaries with `SDL_VIDEODRIVER=dummy --selftest` | all rc=0 (e.g. cwriter 70/70, smoo 95/95, cbrowser 18/18, tic-tac-toe 29/0) |
| Screenshots exist per project in `docs/screenshots/<project>/` | directory scan | 71 of 74 (missing the three WASM-only games, `A3-PLAT-02`) |
| 70 of 75 `build.sh` pass `--sanitize=none` | `grep -l` | true (exceptions listed in `A3-SAFE-04`) |
| No `--legacy-c` is passed by any build script | `grep` (only 2 comments mention it) | true |
| `release.yml` has `windows-x86_64` disabled and documented | `grep -n 'if: false' .github/workflows/release.yml` | true |
| C+ v0.3.3-alpha release has no Windows asset | `gh release view v0.3.3-alpha -R haseeb-heaven/c-plus --json assets` | true |
| All project READMEs except `cduck`/`cgimp` images and the three missing-artifact games have valid relative links | link check script | only the listed exceptions |

## Recommended priority

1. Fix `A3-DOC-01`, `A3-DOC-02`, `A3-DOC-03` (high-severity false claims that a reader would act on).
2. Regenerate counts/tables/links (`A3-DOC-04`–`A3-DOC-08`, `A3-DOC-09`).
3. Update stale docs (`A3-DOC-10`–`A3-DOC-13`) and add a doc-link/count lint to CI.

## Phase 2 fix status (CSH-110)

| Finding | Status | Change |
| --- | --- | --- |
| A3-DOC-01 (dead release links, wrong counts) | fixed | README release table rebuilt from the live v1.0.0 asset list; 0 dead links; no `batatui` claim; scope stated honestly |
| A3-DOC-02 ("every project has…") | fixed | README names the 3 WASM-only games (`maze-3d`, `retro-maze-3d`, `snake`) and `cedit` as the exceptions |
| A3-DOC-03 ("memory-safe") | fixed | qualified wording in README/BUILDING + new `docs/SAFETY_GUARANTEES.md` |
| A3-DOC-04 (73 vs 74) | fixed | 75 projects (68 apps + 7 games) consistently |
| A3-DOC-05 (dist = release) | fixed | claim removed from README/BUILDING; docs say the two builds are separate |
| A3-DOC-06 (runtime deps) | fixed | per-library dependency table in README, per-project in platform matrix |
| A3-DOC-07 (Windows/Linux notes) | fixed | `docs/BUILDING.md` notes match the build scripts |
| A3-DOC-08 (broken images) | deferred | `apps/cduck/README.md` and `apps/cgimp/README.md` are outside this workstream's file ownership — owner ticket needed |
| A3-DOC-09 (overview test counts) | fixed | `docs/overviews/compilers-infra.md` (47/23/34/38) and `docs/overviews/ai-agents.md` (28/20/23) |
| A3-DOC-10 (CONTRIBUTING) | fixed | 75 projects; MIT except `games/doom-cplus` (GPL-2.0) |
| A3-DOC-11 (stale ROADMAP) | fixed | dated historical banner added |
| A3-DOC-12 (build-script contract) | documented | `docs/BUILDING.md` and `docs/CONVENTIONS.md` state actual behaviour/deviations |
| A3-DOC-13 (CI semantics) | documented | `docs/BUILDING.md` CI section states blocking vs `continue-on-error` steps (workflow itself untouched) |
