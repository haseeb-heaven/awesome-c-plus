# Master audit — Workstream A1: project inventory, release integrity, CI

Date: 2026-12-26
Repository: `haseeb-heaven/awesome-c-plus`
Base commit: `develop` @ `331799eb86ae1f81e3d7bd93d1accd1891094fad`
Machine: Apple Silicon MacBook Pro (macOS arm64), toolchain `~/.capy/work/cplus-sdk/bin/c+` (`C+ 0.3.3-alpha`)
Companion documents: [`PROJECT_INVENTORY.json`](PROJECT_INVENTORY.json) (machine-readable, one entry per project), [`RELEASE_VERIFICATION.md`](RELEASE_VERIFICATION.md) (full release evidence)

Scope of this workstream: inventory, advertised counts, release integrity, CI
gates, compiler pin, platform availability claims. Application quality and
benchmark numbers are covered by A2; docs/prose facts and modern-C+ adoption by
A3/A4.

## Verdict

- 74 projects exist and every one is linked from the root README (`67` under
  `apps/`, `7` under `games/`), so the headline badge `Projects: 74` and the
  "74 projects — 67 under `apps/` and 7 under `games/`" line are accurate.
- Every **release** claim is stale. `v1.0.0` is a 21-project snapshot from a
  retired repository layout, 78 commits behind `develop`; its assets cover 17 of
  74 projects on macOS arm64 and 11 of 74 on Linux x86_64, and 5 of the 31
  release links in the README 404.
- CI cannot catch any of this: builds and tests are marked
  `continue-on-error: true`, and the release workflow tolerates any number of
  per-project build failures.
- The compiler pin (`C+ v0.3.3-alpha`) conflicts with upstream `v0.4.0-alpha`,
  and the sources do not compile under `v0.4.0-alpha` (4 of 4 sampled projects
  failed).

## 1. Inventory

`PROJECT_INVENTORY.json` has one object per project with: `slug`, `folder`,
`kind`, `loc` (code LOC and per-extension breakdown), `primary_sources`
(path/LOC/bytes for each source), `build` (`build.sh`, `build.ps1` and its
classification, Linux statement), `tests` (dir, files, test-function count,
README), `benchmark` (`bench.py`, `results.md`), `screenshots` (dir, files,
README references), `dist` (tracked artifacts), `readme` (size + platform
mentions), `language_constructs` (classes, RAII `drop()` methods, CTL headers,
`cplus/cplus.h`), and `release_v1_0_0` (which asset, if any, exists per
platform).

Generated with `~/.capy/work/a1/inventory.py` (reads the checkout and the
release asset list) — rerun after any project change.

### Totals

| Metric | Value |
| --- | ---: |
| Projects | 74 (67 apps, 7 games) |
| Code LOC (`.cp`/`.hp`/`.h`/`.c`/`.m` in `src/`) | 335,574 (apps 320,363; games 15,211) |
| `.cp` sources / `.hp` headers / `.m` shims | 97 / 256 / 5 |
| Test files / test functions under `tests/<project>/` | 110 / 3,368 |
| Screenshots in `docs/screenshots/<project>/` | 209 (201 referenced from READMEs) |
| Tracked `dist/<project>-macos-arm64` binaries | 71 of 74 |
| Projects with a `benchmarks/<project>/bench.py` + `results.md` | 70 of 74 |
| Projects with a Windows `build.ps1` that invokes the compiler | 46 |
| Projects whose `build.ps1` explicitly declines Windows | 24 |
| Projects with no `build.ps1` | 4 (`maze-3d`, `pacman`, `retro-maze-3d`, `snake`) |
| Projects with a `v1.0.0` macOS arm64 asset | 17 |
| Projects with a `v1.0.0` Linux x86_64 asset | 11 |

Largest by LOC: `cbash` (12,290), `csqlite` (9,701), `cgit` (9,408), `cpg`
(9,363), `ccplus` (8,999). Smallest: `snake` (355), `maze-3d` (390),
`retro-maze-3d` (525). Most test functions: `cbash` (222), `csh` (141),
`credis` (130).

### Language-construct summary (from source scan)

- 109 `class` definitions across 34 projects; 873 `drop()` occurrences across
  35 projects (RAII classes such as `catatui`'s `Buffer`).
- 47 projects include `cplus/cplus.h`; the rest include the C headers directly.
- SDK helpers used: `stdlib/ctl/vector.hp` (7 projects), `stdlib/ctl/string.hp`
  (8), `stdlib/string.hp` (10), `stdlib/arena.hp` (11), `stdlib/error.hp` (20),
  plus project-local `.hp` headers.
- 5 projects use an Objective-C `.m` shim for macOS APIs (`cbrowser`, `cobs`,
  `macos-computer-use`, `macos-launcher`, `cody`), as CREW.md permits.
- `games/common/{fb.hp,stage.hp}` are shared headers included by the SDL3
  games (not counted in per-project LOC).

### Structural anomalies (data only; findings below)

| Anomaly | Detail |
| --- | --- |
| Non-project directories | `apps/demos` (16 C+ language demos), `apps/tools` (screenshot scripts), `games/common` (shared headers) — excluded from the 74 |
| Extra `tests/` dirs | `tests/{cli-ports,release,showcase,wasm}` are repo-level suites, not projects (76 dirs for 74 projects) |
| Extra `benchmarks/` dirs | `benchmarks/{blood-benchmarks,cli-ports,compare}` (74 dirs for 74 projects) |
| Extra screenshots dir | `docs/screenshots/web` |
| Missing per-project tests/bench/screenshots/dist | `maze-3d`, `retro-maze-3d`, `snake` (screenshots live in `games/<slug>/*.png` instead) |
| Missing benchmark | `cedit` (plus the three games above) |
| Tracked non-binary under `dist/` | `apps/cduck/dist/cduck.h` |

## 2. Findings

Severity: **Critical** = published artifact contradicts the project's core
promise; **High** = false or broken public claim, or a gate that lets
regressions through; **Medium** = incorrect/stale public information or
structural contract breach; **Low** = hygiene.

| ID | Severity | Title |
| --- | --- | --- |
| A1-01 | Critical | Release v1.0.0 covers 17 of 74 projects and is built from a 21-project tag in the retired layout |
| A1-02 | High | README release table has 5 dead asset links and wrong binary counts (18/12 vs 17/11) |
| A1-03 | High | Release title/body/asset-count disagree; 4 tag-era projects never shipped |
| A1-04 | High | "Every dist binary is the same build that ships in the release" is false |
| A1-05 | High | Current release.yml cannot reproduce the published asset set |
| A1-06 | High | Compiler pin (0.3.3-alpha) conflicts with upstream 0.4.0-alpha; sources fail under 0.4.0-alpha |
| A1-07 | High | CI build and test steps are `continue-on-error: true` — red builds/tests pass CI |
| A1-08 | Medium | Release workflow silently drops projects that fail to build |
| A1-09 | Medium | All 44 release tarballs contain a macOS AppleDouble `._` member |
| A1-10 | Medium | README's "all ✅ shipped, each with a release build, tests and screenshots" is false for 4 projects |
| A1-11 | Medium | Project-count drift across README, CONTRIBUTING, ROADMAP |
| A1-12 | Medium | Benchmark table covers 70 of 74 projects |
| A1-13 | Medium | Platform claims (macOS/Linux/Windows badge, per-project READMEs) exceed what builds and releases support |
| A1-14 | Medium | CI has no Windows job and no check that coverage/release state matches the repo |
| A1-15 | Low | Four games have no `build.ps1` |
| A1-16 | Low | Two `build.sh` files are committed non-executable (`100644`) |
| A1-17 | Low | Three games keep screenshots inside `games/<slug>/` instead of `docs/screenshots/<slug>/` |
| A1-18 | Low | Stale release-workflow comments ("21 showcase projects", Windows premise) |
| A1-19 | Low | `combined-checksums` is all-or-nothing per platform |
| A1-20 | Info | Checksums, archive permissions and binary identity verify (pass) |

---

### A1-01 — Critical — Release v1.0.0 covers 17 of 74 projects and is built from the retired layout

- **Severity:** Critical
- **Affected files:** GitHub release `v1.0.0`, tag `v1.0.0`, `README.md` lines 18–41
- **Reproduction:**
  ```sh
  export GH_TOKEN=$(gh auth token --user haseeb-heaven)
  gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets|length'   # 91
  git log -1 --format='%H %ci' v1.0.0        # a06f2c2 2026-12-25 16:15:56 +0530
  git rev-list --count v1.0.0..HEAD          # 78
  git ls-tree --name-only v1.0.0             # ai-agents apps-desktop cli-devtools compilers-infra games-3d dist ...
  ```
- **Evidence:** the 91 assets are 17 macOS project binaries, 11 Linux project
  binaries, 16 demo binaries, 44 `.tar.gz`, 3 checksum files. 57 current
  projects have no macOS binary and 63 have no Linux binary. The tag tree has 21
  project folders in the retired category layout with a flat top-level `dist/`;
  `develop` uses `apps/` + `games/` with per-project `dist/`. Full breakdown in
  `RELEASE_VERIFICATION.md` §1 and §5.
- **Recommended fix:** cut `v1.1.0` from current `develop` with the release
  workflow after A1-05/A1-08 are fixed; either delete or mark `v1.0.0` as
  historical, and stop linking it as "every app and game".
- **Acceptance criteria:** a release whose asset list contains
  `<slug>-macos-arm64.tar.gz` for all 74 projects that build on macOS (and
  Linux for the supported set), generated by a workflow run whose log lists
  `Built 74 macos-arm64 binaries`; README links resolve (`curl -sI` 200).
- **Workstream:** A1 (release).

### A1-02 — High — README release table has 5 dead links and wrong counts

- **Severity:** High
- **Affected files:** `README.md` lines 18–19, 28, 39, 41
- **Reproduction:**
  ```sh
  rg -n "18 macOS|12 Linux|all 18 apps" README.md
  gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name'
  ```
- **Evidence:** README says "18 macOS arm64 binaries, 12 Linux x86_64 binaries"
  and "all 18 apps and games". The release has 17 project binaries on macOS and
  11 on Linux. Of 31 unique release links in README, 5 are 404:
  `cpython-macos-arm64.tar.gz`, `cpython-linux-x86_64.tar.gz`,
  `cbrowser-macos-arm64.tar.gz`, `doom-cplus-macos-arm64.tar.gz`,
  `doom-cplus-linux-x86_64.tar.gz`. The README also claims "the `catatui` asset
  is `batatui` renamed; its macOS arm64 binary is still attached as
  `batatui-macos-arm64`" — no `batatui` asset exists; `catatui-macos-arm64`
  does.
- **Recommended fix:** regenerate the release table from the actual asset list
  (one link per existing asset; drop the `batatui` note), or better, add a CI
  check that every release URL in README exists (A1-14).
- **Acceptance criteria:** script comparing `README.md` release links against
  `gh release view --json assets` reports 0 missing and count sentences match
  the asset list.
- **Workstream:** A1 (release/docs).

### A1-03 — High — Release title/body/asset-count disagree; 4 tag-era projects never shipped

- **Severity:** High
- **Affected files:** GitHub release `v1.0.0` (title, body), tag tree
- **Reproduction:** `gh release list -R haseeb-heaven/awesome-c-plus` and the
  release body.
- **Evidence:** the release name is `C+ Showcase v1.0.0 — 21 apps & games in C+`;
  the body opens `# C+ Showcase v1.0.0 — 17 apps & games in C+` and says
  "Every project in the showcase (15 under `apps/`, 2 under `games/`)". The
  tag's 21 projects include `crow-flock`, `doom-cplus`, `marrow-diorama`,
  `raylib-cplus` — none of which has an asset. The body also says Linux covers
  "the 11 CLI/server tools", contradicting the README's 12.
- **Recommended fix:** release notes are generated by
  `.github/workflows/release.yml` from the build summary (counts produced by the
  workflow), not hand-written.
- **Acceptance criteria:** the release title, body and asset list agree on
  project count and platform split.
- **Workstream:** A1 (release).

### A1-04 — High — "Every dist binary is the same build that ships in the release" is false

- **Severity:** High
- **Affected files:** `README.md` ("Every binary in `<group>/<project>/dist/` is
  the same build that ships in the release"), release assets
- **Reproduction:** download the 17 macOS project binaries and compare bytes
  with `apps/*/dist/*-macos-arm64`, `games/*/dist/*-macos-arm64`.
- **Evidence:** 17 of 17 released project binaries differ from the tracked
  `dist/` binaries on `develop` (`cmp`); 16 of 16 demo binaries are identical.
  Every released binary also differs from the tag's `dist/` (see
  `RELEASE_VERIFICATION.md` §6).
- **Recommended fix:** make `dist/` binaries the only source of release assets
  (package from `dist/`), or remove the sentence and regenerate both from one
  build.
- **Acceptance criteria:** SHA-256 of every released binary equals the SHA-256
  of the corresponding tracked `dist/` binary, or the README no longer claims
  they match.
- **Workstream:** A1 (release).

### A1-05 — High — Current release.yml cannot reproduce the published asset set

- **Severity:** High
- **Affected files:** `.github/workflows/release.yml`, `tests/release/test_release_archive.py`
- **Reproduction:** read `release.yml`'s build loop and upload steps; compare
  with the release asset list.
- **Evidence:** the workflow skips `apps/demos` (`[ "$dir" = "apps/demos" ] &&
  continue`) yet 16 demo binaries are attached; it uploads only
  `archives/*` (and the test asserts raw staging binaries are never uploaded)
  yet 44 raw binaries are attached. The published assets therefore come from an
  older workflow or manual uploads.
- **Recommended fix:** either reintroduce demos into the workflow and stop
  attaching raw binaries (update README), or update the workflow and its test to
  match the intended contract; then regenerate the release once so assets and
  workflow agree.
- **Acceptance criteria:** a fresh `workflow_dispatch` run on `develop` produces
  the same set of asset names as the published release, and
  `tests/release/test_release_archive.py` passes against that state.
- **Workstream:** A1 (release/CI).

### A1-06 — High — Compiler pin conflicts with upstream; sources fail under 0.4.0-alpha

- **Severity:** High
- **Affected files:** `scripts/bootstrap-toolchain.sh`, `docs/BUILDING.md`,
  `docs/CONVENTIONS.md`, every `build.sh`/`build.ps1` message, sources with
  embedded `0.3.3-alpha` strings
- **Reproduction:**
  ```sh
  gh release list -R haseeb-heaven/c-plus            # v0.4.0-alpha 2026-12-25, v0.3.3-alpha 2026-12-23
  gh release view v0.4.0-alpha -R haseeb-heaven/c-plus --json assets \
    --jq '.assets[].name'                            # includes windows-x86_64.zip, windows-arm64.zip, macos-x86_64
  gh release download v0.4.0-alpha -R haseeb-heaven/c-plus -p 'cplus-v0.4.0-alpha-macos-arm64.tar.gz'
  mkdir -p /tmp/cplus040 && tar xzf cplus-v0.4.0-alpha-macos-arm64.tar.gz -C /tmp/cplus040
  cp -R apps/uq /tmp/compat-uq && cd /tmp/compat-uq
  CPLUS=/tmp/cplus040/bin/c+ bash ./build.sh --release   # 36 errors
  ```
- **Evidence:** repo pins `v0.3.3-alpha` everywhere (bootstrap default, docs,
  build-script error text, compiled-in version strings, installed toolchain
  `C+ 0.3.3-alpha`). Upstream latest is `v0.4.0-alpha` (2026-12-25T18:20:36Z)
  and is the first release with Windows compiler archives. Sampled builds under
  0.4.0 fail: `uq` 36 errors (`[CPLUS-FFI] snprintf … as index`), `catatui` 2,
  `csqlite` 27, `cpython` 2 (`[CPLUS-LIFETIME]` dangling `g_ast`). So the pin is
  code-enforced and an upgrade is a migration.
- **Recommended fix:** treat the 0.4.0-alpha upgrade as a dedicated migration
  item (fix `[CPLUS-FFI] snprintf` and lifetime findings project-wide, add a
  toolchain-version matrix in CI), and update the pin + docs in the same change;
  until then keep `v0.3.3-alpha` documented as intentional.
- **Acceptance criteria:** either all 74 projects build and pass tests under
  `v0.4.0-alpha` with the pinned version switched in
  `bootstrap-toolchain.sh` and docs, or docs explicitly state that 0.3.3-alpha
  is pinned and why.
- **Workstream:** A1 (pin verification) → A4 (migration).

### A1-07 — High — CI build/test steps are `continue-on-error: true`

- **Severity:** High
- **Affected files:** `.github/workflows/ci.yml` lines 99–110
- **Reproduction:** `rg -n "continue-on-error|Best effort" .github/workflows/ci.yml`
- **Evidence:**
  ```
  104: - name: Build all projects (release, best effort)
  105:   continue-on-error: true
  108: - name: Run all tests (best effort)
  109:   continue-on-error: true
  ```
  with the comment "Once all projects have merged, remove `continue-on-error`
  from these two steps so failures block the PR." All 74 projects have merged.
  Today a PR whose builds and tests all fail still gets a green CI check; only
  `scaffold-check`, `showcase-site` (node + wasm tests) and `c+ --version` are
  blocking.
- **Recommended fix:** drop `continue-on-error` from both steps (and from the
  workflow contract), keep the ok/failed summary in the log.
- **Acceptance criteria:** a deliberately broken `build.sh` or failing test
  makes the `build-and-test` job fail; a clean `develop` run is green on both
  matrix OSes.
- **Workstream:** A1 (CI) → Phase 2 fix.

### A1-08 — Medium — Release workflow silently drops projects that fail to build

- **Severity:** Medium
- **Affected files:** `.github/workflows/release.yml` build loops
- **Reproduction:** read `release.yml` lines ~95–140 (Linux) and ~220–260
  (macOS); the job fails only if `${#built[@]} -eq 0`.
- **Evidence:** a failing project is logged `SKIP` and omitted; there is no
  expected-project list or minimum count. This is the mechanism that leaves a
  release missing 57 of 74 projects while the job reports success.
- **Recommended fix:** derive the expected project list from `apps/*`
  + `games/*`, fail if any expected project is skipped (with an explicit
  allowlist for macOS-only/Linux-unsupported projects), and publish the
  built/skipped lists into the release body.
- **Acceptance criteria:** removing one project's build.sh or breaking one build
  fails the release job; the workflow summary enumerates built and skipped
  projects and count.
- **Workstream:** A1 (release/CI).

### A1-09 — Medium — All 44 release tarballs contain a macOS AppleDouble `._` member

- **Severity:** Medium
- **Affected files:** `scripts/package-release.sh`, release assets
- **Reproduction:**
  ```sh
  tar -tzvf uq-macos-arm64.tar.gz     # ._uq-macos-arm64  then  uq-macos-arm64
  ```
- **Evidence:** 44/44 archives have two members: the binary (`0755`, identical
  to the raw asset) and a `._<name>` AppleDouble entry (avg 163 bytes). On Linux
  extraction this leaves a junk file beside the executable.
- **Recommended fix:** in `scripts/package-release.sh` create archives with
  `COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -czf …` (or `bsdtar
  --no-xattrs`), and extend `tests/release/test_release_archive.py` to assert a
  single member.
- **Acceptance criteria:** every archive has exactly one member, mode 0755, name
  equal to its basename.
- **Workstream:** A1 (release).

### A1-10 — Medium — "all ✅ shipped, each with a release build, tests and screenshots" is false for 4 projects

- **Severity:** Medium
- **Affected files:** `README.md` line 108, `apps/maze-3d`→`games/maze-3d`,
  `games/snake`, `games/retro-maze-3d`, `apps/cedit`
- **Reproduction:** query `PROJECT_INVENTORY.json` for `tests.exists == false`
  or `benchmark.bench_py == null` or `dist.artifacts == []`.
- **Evidence:** `maze-3d`, `retro-maze-3d`, `snake` have no `tests/<project>/`
  directory, no benchmark, no `dist/` binary and no `docs/screenshots/<project>/`
  directory (their screenshot lives in `games/<slug>/<slug>-wasm.png`); `cedit`
  has no `benchmarks/cedit/bench.py` or `results.md`. README line 108 still
  claims all 74 are "all ✅ shipped, each with a release build, tests and
  screenshots"; line 99 says "These 73 projects".
- **Recommended fix:** add the missing test dirs (even a minimal
  build/run/selftest e2e), benchmarks and dist binaries for the four projects,
  or annotate the README; correct the "73" to "74".
- **Acceptance criteria:** every one of the 74 entries in
  `PROJECT_INVENTORY.json` has non-null `tests.test_file_count > 0`, `bench_py`,
  `results_md`, `screenshots.count > 0` and `dist.artifacts` (or the README
  explains the exception).
- **Workstream:** A1 (inventory) → Phase 2/3 fixes.

### A1-11 — Medium — Project-count drift across docs

- **Severity:** Medium
- **Affected files:** `README.md:99`, `CONTRIBUTING.md:4`, `docs/ROADMAP.md:14`
- **Reproduction:** `rg -n "working projects|These 73 projects|shipped projects" README.md CONTRIBUTING.md docs/ROADMAP.md`
- **Evidence:** README line 99 says "These 73 projects"; `CONTRIBUTING.md:4`
  says "showcase of 17 working projects"; `docs/ROADMAP.md:14` says "29 shipped
  projects under `apps/` (22) and `games/` (7)" and still lists retired slugs
  (`python-parser`, `red-browser`, `batatui`). Actual: 74 (67 + 7).
- **Recommended fix:** make counts generated (a docs test) or update the three
  files; retire or rewrite ROADMAP.
- **Acceptance criteria:** a repository grep finds only `74` / `67` / `7` for
  project counts in README, CONTRIBUTING and ROADMAP.
- **Workstream:** A1 (docs counts) → A3.

### A1-12 — Medium — Benchmark table covers 70 of 74 projects

- **Severity:** Medium
- **Affected files:** `README.md` benchmark table, `benchmarks/cedit`, the three games
- **Reproduction:** count `**[slug](benchmarks/slug/results.md)**` rows in README
  (`70`) and compare against the 74 project slugs.
- **Evidence:** missing rows: `cedit`, `maze-3d`, `retro-maze-3d`, `snake`. The
  same three games are listed in the gallery with the note "no benchmark table".
- **Recommended fix:** add `bench.py` + `results.md` for the four (a simple
  self-test timing for the games is enough), or explicitly list them as
  benchmark-exempt in the README table.
- **Acceptance criteria:** benchmark table rows == project count (or documented
  exemptions).
- **Workstream:** A1 (inventory) / A2 (benchmarks).

### A1-13 — Medium — Platform claims exceed build and release support

- **Severity:** Medium
- **Affected files:** `README.md:7` badge, project READMEs, `build.ps1` files, `.github/workflows/release.yml`
- **Reproduction:** see `RELEASE_VERIFICATION.md` §5; compare
  `PROJECT_INVENTORY.json` `release_v1_0_0`, `build.build_ps1_status`,
  `readme.claims`.
- **Evidence:** README badge advertises `macOS | Linux | Windows`; 0 Windows
  assets exist (release job `if: false`), 11/74 have Linux assets, 46 projects
  have a functional `build.ps1`, 24 explicitly decline Windows, 4 have none.
  25 project READMEs mention Windows while their `build.ps1` refuses to build or
  is missing (e.g. `cbash` README says "`build.ps1` builds `bin/cbash.exe`" but
  `apps/cbash/build.ps1` prints "does not target native Windows" and exits 1).
  60 project READMEs mention Linux although no Linux release asset exists.
- **Recommended fix:** either (a) keep the Windows badge only after the
  0.4.0-alpha migration enables Windows builds, or (b) change the badge to
  `macOS | Linux (source)` and add a per-project support matrix generated from
  `build.sh`/`build.ps1`; fix the `cbash` README sentence.
- **Acceptance criteria:** README platform badge matches the release asset
  matrix; no project README claims a platform its build script refuses.
- **Workstream:** A1 (platform claims) / A3.

### A1-14 — Medium — CI has no Windows job and no release/coverage assertions

- **Severity:** Medium
- **Affected files:** `.github/workflows/ci.yml`, `tests/release/test_release_archive.py`
- **Reproduction:** read `ci.yml` matrix (`os: [macos-latest, ubuntu-latest]`);
  run `python3 -m unittest tests/release/test_release_archive.py` (passes).
- **Evidence:** CI only checks workflow *text* for release packaging; it never
  checks the published release (5 dead README links, 57 missing projects) and
  has no Windows runner. `tests/release` only runs inside `scripts/test-all.sh`,
  which is non-blocking (A1-07).
- **Recommended fix:** add a blocking `release-consistency` CI job (asset names
  vs README links vs `PROJECT_INVENTORY`/project dirs) and make
  `tests/release` a blocking step; add a Windows job once 0.4.0-alpha is adopted.
- **Acceptance criteria:** a PR that adds a project or edits a release link
  fails CI if the README/release mapping is inconsistent; a Windows job reports
  status.
- **Workstream:** A1 (CI).

### A1-15 — Low — Four games have no `build.ps1`

- **Severity:** Low
- **Affected files:** `games/maze-3d`, `games/pacman`, `games/retro-maze-3d`, `games/snake`
- **Reproduction:** loop over `apps/*/build.ps1 games/*/build.ps1`.
- **Evidence:** 70 of 74 projects have `build.ps1`; the four above have only
  `build.sh`. CREW.md requires a `build.ps1` (functional or explicitly
  unsupported).
- **Recommended fix:** add `build.ps1` scripts that either build or exit with
  the documented "no Windows C+ compiler for 0.3.3-alpha" message.
- **Acceptance criteria:** every project folder contains `build.sh` and
  `build.ps1`.
- **Workstream:** A1 (inventory).

### A1-16 — Low — Two `build.sh` files are non-executable in git

- **Severity:** Low
- **Affected files:** `apps/ccoreutils/build.sh`, `apps/chaproxy/build.sh`
- **Reproduction:** `git ls-files -s apps/ccoreutils/build.sh apps/chaproxy/build.sh`
  → both `100644` (compare `apps/uq/build.sh` `100755`).
- **Evidence:** scripts invoke them as `bash ./build.sh`, so current runners
  work, but `./build.sh` directly fails and the file mode breaches convention.
- **Recommended fix:** `git update-index --chmod=+x` and re-commit.
- **Acceptance criteria:** all 74 `build.sh` files are `100755`.
- **Workstream:** A1 (inventory).

### A1-17 — Low — Three games keep screenshots outside `docs/screenshots/<project>/`

- **Severity:** Low
- **Affected files:** `games/maze-3d/maze3d-wasm.png`, `games/retro-maze-3d/retro-maze-wasm.png`, `games/snake/snake-wasm.png`
- **Reproduction:** `git ls-files 'games/*/*.png'`
- **Evidence:** CREW.md layout requires `docs/screenshots/<project>/`; these
  three games have no directory there and their READMEs point into `games/`.
- **Recommended fix:** move the PNGs to `docs/screenshots/<slug>/` and update
  the README image paths (and the root README rows).
- **Acceptance criteria:** `docs/screenshots/<slug>/` exists for all 74 projects
  and all README `src=` paths under `games/` resolve.
- **Workstream:** A1 (inventory).

### A1-18 — Low — Stale release-workflow comments

- **Severity:** Low
- **Affected files:** `.github/workflows/release.yml` lines 24–28, 296–324
- **Reproduction:** `rg -n "21 showcase|macOS-only by design" .github/workflows/release.yml`
- **Evidence:** the disabled Windows job comment says "not been validated
  against the 21 showcase projects" (now 74) and the header says "A few
  projects are macOS-only by design" listing only 5, while 63 projects have no
  Linux asset. The Windows comment also states no Windows compiler binary
  exists, which is true only for 0.3.3-alpha.
- **Recommended fix:** update the comments to reference the 74 projects, the
  platform matrix, and the 0.4.0-alpha Windows compilers.
- **Acceptance criteria:** no hard-coded stale counts in workflow comments.
- **Workstream:** A1 (CI docs).

### A1-19 — Low — `combined-checksums` is all-or-nothing per platform

- **Severity:** Low
- **Affected files:** `.github/workflows/release.yml` (`combined-checksums` job)
- **Reproduction:** read `needs: [linux-x86_64, macos-arm64]`.
- **Evidence:** if either platform job fails, `SHA256SUMS.txt` is not written
  and the release keeps a stale combined file (currently correct: 88 entries).
- **Recommended fix:** run `combined-checksums` with `if: always()` and merge
  whichever per-platform checksum files exist, or make it fail loudly with the
  release blocked.
- **Acceptance criteria:** partial failure is visible and not silently absorbed.
- **Workstream:** A1 (release).

### A1-20 — Info — Checksums, archive permissions and binary identity verify

- **Severity:** Info (pass)
- **Evidence:** 88/88 entries in `SHA256SUMS.txt` verify (`shasum -a 256 -c`),
  66/66 macOS and 22/22 Linux; every archive's real member is `0755` and
  byte-identical to the raw asset; macOS binaries are Mach-O arm64, Linux
  binaries ELF x86-64; `uq --help`, `mu --version` (`mu 0.1.0`), `catatui
  --version` (`catatui 0.1.0`) run after `chmod +x`.
- **Recommended fix:** none; keep the verification in CI after the release
  regeneration (A1-14).
- **Workstream:** A1.

## 3. CI audit (summary of the workflow state)

| Workflow | Trigger | Blocking checks | Problem |
| --- | --- | --- | --- |
| `ci.yml` | push/PR to `develop`, dispatch | `scaffold-check` (file presence + `bash -n`), `showcase-site` (node + wasm tests), `c+ --version` | `Build all projects` and `Run all tests` have `continue-on-error: true` (A1-07); matrix is macOS + Linux only (A1-14); no benchmark/coverage/release check |
| `release.yml` | tag `v*`, dispatch | archives uploaded | per-project skips tolerated (A1-08); Windows job `if: false` (A1-13); cannot reproduce published assets (A1-05); `._` members (A1-09) |
| `pages.yml` | push to `develop` touching `web/**`, dispatch | showcase gallery tests | fine |

## 4. Bottom line for Phase 2

Priorities in order: A1-01/A1-03/A1-02 (regenerate the release from `develop`
and regenerate the README release table from the asset list), A1-05/A1-08/A1-09
(fix the release pipeline before cutting the new tag), A1-07/A1-14 (make build,
test and release-consistency checks blocking), then A1-06 (0.4.0-alpha
migration, which also unlocks Windows), then the inventory gaps (A1-10, A1-12,
A1-15–A1-17) and doc count drift (A1-11, A1-13).
