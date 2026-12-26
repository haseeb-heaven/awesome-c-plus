# Platform Support Matrix — audit (Phase 1, workstream A3)

- **Audit snapshot:** `haseeb-heaven/awesome-c-plus` at `331799e` (develop, 2026-12-26). 74 projects (67 under `apps/`, 7 under `games/`); `apps/demos` is a demo folder and excluded from the table, as are the support folders `apps/tools` and `games/common`.
- **Method:** derived from each project's `build.sh` (OS gates, `uname` branches, link flags), `build.ps1` (functional vs documented-unsupported vs missing), the files under `web/wasm/`, the committed `dist/`, and the published `v1.0.0` release assets (`gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets`).
- **Verification levels used below:**
  - **yes (dist)** — a committed `dist/<project>-macos-arm64` exists (built on this Apple Silicon host per project; not rebuilt during this audit — rebuild/test quality is workstream A2).
  - **Linux "unverified"** — the build script has no Darwin-only gate, but no Linux build or CI result for the current commit was observed (see `A3-PLAT-04`). "needs SDL3" / "needs system dev libs" means the script also requires `libsdl3-dev`, `libssl-dev`/`zlib1g-dev` or equivalent (and sometimes hard-codes `/opt/homebrew` paths).
  - **Windows** — no Windows C+ compiler binary exists for v0.3.3-alpha (the release workflow's Windows job is disabled with `if: false`); "functional script" means it invokes `c+ build … .exe` but has never been executed in CI.
  - **WASM** — a `.wasm` exists in `web/wasm/` and is built by `web/build-wasm.sh` (`formula` is stored as `formula.wasm`).
  - **v1.0.0 mac / linux** — whether a `<project>-macos-arm64.tar.gz` / `<project>-linux-x86_64.tar.gz` archive actually exists in the `v1.0.0` release (not whether it was claimed).

## 1. Matrix

| Project | macOS arm64 | Linux | Windows (`build.ps1`) | WASM | v1.0.0 asset (mac / linux) |
| --- | --- | --- | --- | --- | --- |
| catatui | yes (dist) | source-portable (unverified) | documented unsupported | — | yes / yes |
| caudacity | yes (dist) | needs SDL3 dev libs | documented unsupported | — | no / no |
| cawk | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cbash | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cbison | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cblender | yes (dist) | needs SDL3 dev libs | functional script (untested) | — | no / no |
| cbrowser | yes (dist) | no — build.sh exits on non-Darwin | documented unsupported | — | no / no |
| ccoreutils | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| ccplus | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| ccurl | yes (dist) | needs system dev libs (pkg-config) | documented unsupported | — | no / no |
| cdbstudio | yes (dist) | needs SDL3 dev libs | documented unsupported | — | no / no |
| cdu | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cduck | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cedit | yes (dist) | needs SDL3 dev libs | silent no-op (exit 0) | — | no / no |
| celf | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cemacs | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cfd | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cflex | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cformat | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cgdb | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cgimp | yes (dist) | needs SDL3 dev libs | functional script (untested) | — | no / no |
| cgit | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cgrep | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| chaproxy | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| chtop | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cinkscape | yes (dist) | needs SDL3 dev libs | functional script (untested) | — | no / no |
| cjq | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| ckafka | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cleveldb | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| clsp | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cmc | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cmemcached | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cnginx | yes (dist) | needs system dev libs (pkg-config) | documented unsupported | — | no / no |
| cobs | yes (dist) | no — build.sh exits on non-Darwin | functional script (untested) | — | no / no |
| cpg | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cpip | yes (dist) | source-portable (unverified) | functional script (untested) | yes | yes / yes |
| cplus-anything | yes (dist) | source-portable (unverified) | documented unsupported | — | yes / yes |
| cplusdb | yes (dist) | source-portable (unverified) | functional script (untested) | yes | yes / yes |
| cpostman | yes (dist) | needs SDL3 dev libs | documented unsupported | — | no / no |
| cprometheus | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cpython | yes (dist) | source-portable (unverified) | functional script (untested) | yes | no / no |
| credis | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| crsync | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| csh | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cshell-parser | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| csql-parser | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| csqlite | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cssh | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cstudio | yes (dist) | needs SDL3 | functional script (untested) | — | no / no |
| ctmux | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| ctools | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| ctreesitter | yes (dist) | source-portable (unverified) | functional script (untested) | — | no / no |
| cvi | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cwget | yes (dist) | needs system dev libs (pkg-config) | functional script (untested) | — | no / no |
| cwireshark | yes (dist) | source-portable (unverified) | documented unsupported | — | no / no |
| cwriter | yes (dist) | needs SDL3 dev libs | documented unsupported | — | no / no |
| fleam-ide | yes (dist) | needs SDL3 | functional script (untested) | — | no / no |
| macos-computer-use | yes (dist) | no — build.sh exits on non-Darwin | documented unsupported | — | yes / no |
| macos-launcher | yes (dist) | needs SDL3 | documented unsupported | — | yes / no |
| mu | yes (dist) | source-portable (unverified) | functional script (untested) | yes | yes / yes |
| rivet-actors | yes (dist) | source-portable (unverified) | documented unsupported | — | yes / yes |
| sewing-pattern | yes (dist) | not gated; Homebrew SDL3 paths hard-coded | documented unsupported | — | yes / no |
| smoo | yes (dist) | needs SDL3 | silent no-op (exit 0) | — | yes / no |
| stillroom-backend | yes (dist) | source-portable (unverified) | documented unsupported | — | yes / yes |
| theos-reader | yes (dist) | not gated; Homebrew SDL3 paths hard-coded | documented unsupported | — | yes / no |
| tic-tac-toe | yes (dist) | needs SDL3 dev libs | functional script (untested) | yes | no / no |
| uq | yes (dist) | source-portable (unverified) | functional script (untested) | yes | yes / yes |
| doom-cplus | yes (dist) | needs SDL3 dev libs | functional script (untested) | — | no / no |
| formula-cplus | yes (dist) | needs SDL3 dev libs | functional script (untested) | yes | yes / yes |
| last-drop | yes (dist) | needs SDL3 dev libs | functional script (untested) | yes | yes / yes |
| maze-3d | build.sh only — no dist | needs SDL3 dev libs | no build.ps1 | yes | no / no |
| pacman | yes (dist) | needs SDL3 dev libs | no build.ps1 | yes | no / no |
| retro-maze-3d | build.sh only — no dist | needs SDL3 dev libs | no build.ps1 | yes | no / no |
| snake | build.sh only — no dist | needs SDL3 dev libs | no build.ps1 | yes | no / no |

Stale note: `v1.0.0` was built from an older tree (commit `e3b9934`, 2026-12-25T11:12Z) whose jobs were `ai-agents/`, `apps-desktop/`, `compilers-infra/`, `games-3d/`; the release therefore contains assets for older project names (`python-parser`, `red-browser`) and for demo programs (`A_hello` … `P_std_library`), and does **not** contain most current projects. The release job log for that run (`51775919877`) records 15 macOS binaries built, with several `SKIP` lines including `batatui`, `cpip`, `uq`, `cplusdb`, `python-parser`, `rivet-actors`.

## 2. Summary counts (snapshot `331799e`)

| Dimension | Count | Evidence |
| --- | ---: | --- |
| Projects with committed macOS arm64 `dist/` | 71 / 74 | `ls apps/*/dist/*-macos-arm64 games/*/dist/*-macos-arm64`; missing: `snake`, `maze-3d`, `retro-maze-3d` |
| Projects with `build.sh` | 74 / 74 | verified |
| Projects with `build.ps1` | 70 / 74 | missing: `snake`, `maze-3d`, `retro-maze-3d`, `pacman` |
| `build.ps1` that is a silent no-op | 2 | `apps/cedit/build.ps1` (`Write-Host …; exit 0`), `apps/smoo/build.ps1` (`Write-Host …; exit 0`) |
| `build.ps1` marked unsupported | 28 | `grep -il 'not supported|unsupported' apps/*/build.ps1 games/*/build.ps1` (see per-project table) |
| Linux build scripts that exit on non-Darwin | 3 | `apps/cbrowser/build.sh:17-20`, `apps/cobs/build.sh:23-26`, `apps/macos-computer-use/build.sh:12-15` |
| Projects with WASM builds | 13 (8 games + 5 CLI) | `ls web/wasm/*.wasm` |
| macOS dist binaries linking non-system dylibs | 24 / 71 | `otool -L` inventory; SDL3 (Homebrew), `openssl@4`, `curl`, or `libclang_rt.ubsan_osx_dynamic.dylib` |
| v1.0.0 macOS archives | 33 (16 demo + 17 project) | release asset list; README claims 18 project binaries |
| v1.0.0 Linux archives | 11 | release asset list; README claims 12 |
| Windows binaries ever published | 0 | release asset list; release workflow `windows-x86_64` has `if: false` |

## 3. Findings

### A3-PLAT-01 — Release download section describes a release that does not exist
- **Severity:** HIGH
- **Affected files:** `README.md:17-20`, `README.md:27-41`, `docs/BUILDING.md:173-224`
- **Reproduction:**
  ```sh
  export GH_TOKEN=$(gh auth token --user haseeb-heaven)
  gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name' > /tmp/assets.txt
  grep -c 'macos-arm64\.tar\.gz$' /tmp/assets.txt     # 33 (16 are A_hello..P_std_library demos)
  grep -c 'linux-x86_64\.tar\.gz$' /tmp/assets.txt    # 11
  for n in cbrowser-macos-arm64.tar.gz cpython-macos-arm64.tar.gz cpython-linux-x86_64.tar.gz \
           doom-cplus-macos-arm64.tar.gz doom-cplus-linux-x86_64.tar.gz; do
    grep -qx "$n" /tmp/assets.txt && echo "ok $n" || echo "MISSING $n"; done
  ```
- **Evidence:** README says "prebuilt release binaries for every app and game (18 macOS arm64 binaries, 12 Linux x86_64 binaries)"; the actual release has 17 project macOS archives and 11 Linux archives, plus 16 demo archives. Five linked downloads are missing (the list above); the README's "Not yet on Linux" list omits the ~60 other projects that also have no Linux asset; the claim that the catatui Linux asset "is `batatui` renamed; its macOS arm64 binary is still attached as `batatui-macos-arm64`" is false — no `batatui-*` asset exists and the macOS asset is `catatui-macos-arm64`. The release was built from an old directory layout (see `/tmp/rel.log` extraction from run `51775919877`).
- **Recommended fix:** Rebuild and re-upload the v1.0.0 (or a new tag) assets from the current tree first, then regenerate the download table from the actual asset list. Until then, replace the table with a truthful statement: "v1.0.0 contains only 17 macOS and 11 Linux project binaries from an earlier snapshot; missing: …" and list them.
- **Acceptance criteria:** Every link in the README download table resolves (HTTP 200 via `gh release download`); stated counts equal actual asset counts; no mention of non-existent `batatui` assets.
- **Workstream:** docs / release

---

### A3-PLAT-02 — Four projects do not ship the artifacts the README says every project ships
- **Severity:** HIGH
- **Affected files:** `README.md:14-15` ("Every project … release build, an end-to-end test suite, measured benchmarks and screenshots. No stubs."); `games/snake/`, `games/maze-3d/`, `games/retro-maze-3d/`, `apps/cedit/`
- **Reproduction:**
  ```sh
  for p in cedit snake maze-3d retro-maze-3d; do
    for path in tests/$p benchmarks/$p docs/screenshots/$p; do [ -e "$path" ] || echo "MISSING $path"; done
  done
  ls games/snake/dist games/maze-3d/dist games/retro-maze-3d/dist 2>&1
  ```
- **Evidence:** `snake`, `maze-3d`, `retro-maze-3d` have no `tests/`, no `benchmarks/`, no `docs/screenshots/<project>/` (only a wasm png inside the project folder), no `dist/`, no `build.ps1`; `cedit` has no `benchmarks/`; `pacman` has no `build.ps1`.
- **Recommended fix:** Either ship the missing deliverables (tests, benchmark, screenshot, dist, build.ps1) or explicitly exclude the three small WASM demos from the "every project" claims and from the shipped-project count. Add a CI check that verifies the required layout for every project folder.
- **Acceptance criteria:** `scripts/test-all.sh` covers every advertised project; every project in the README project table has README/dist/tests/benchmarks/screenshot; CI enforces it.
- **Workstream:** platform / project quality

---

### A3-PLAT-03 — Two Windows build scripts are silent no-ops
- **Severity:** MEDIUM
- **Affected files:** `apps/cedit/build.ps1`, `apps/smoo/build.ps1`
- **Reproduction:** `cat apps/cedit/build.ps1 apps/smoo/build.ps1`
- **Evidence:** both scripts only `Write-Host "Build … with SDL3: c+ build …"` and `exit 0`; they do not build and do not exit non-zero. `docs/CONVENTIONS.md:98-108` states: "A silent no-op is not acceptable." `docs/BUILDING.md:58-60` says each `build.ps1` "either builds … or explains why that project is not supported".
- **Recommended fix:** Implement the build invocation for real (both have a documented command in the comment) or mark them explicitly unsupported with a non-zero exit; do one of the two.
- **Acceptance criteria:** No `build.ps1` contains `exit 0` without invoking `c+ build`; CI greps for silent no-ops.
- **Workstream:** platform

---

### A3-PLAT-04 — Linux is unverified in the current tree; CI build/test jobs are best-effort and had no completed result at the snapshot
- **Severity:** MEDIUM
- **Affected files:** `.github/workflows/ci.yml:104-116` (`continue-on-error: true`), `docs/BUILDING.md:264-271`
- **Reproduction:**
  ```sh
  grep -n 'continue-on-error' .github/workflows/ci.yml
  export GH_TOKEN=$(gh auth token --user haseeb-heaven)
  gh run view 51904528431 -R haseeb-heaven/awesome-c-plus --json jobs \
    --jq '.jobs[] | "\(.name): \(.status) \(.conclusion)"'
  ```
- **Evidence:** both `Build all projects (release, best effort)` and `Run all tests (best effort)` have `continue-on-error: true`; the workflow comment says "Once all projects have merged, remove `continue-on-error` … so failures block the PR" but all 74 projects are merged. Run `51904528431` (head `40324c0`, 2026-12-26T05:42Z) had the macOS job queued and the Linux job in progress when checked, and earlier completed run `51775919877` (release) skips several Linux builds. No current Linux CI pass can be cited in the matrix; all Linux cells are honestly marked unverified.
- **Recommended fix:** Remove `continue-on-error` from both steps once the known failures are fixed (track them first in a skipped list), add a per-project build/test status table artifact, and pin a known-good CI run for the matrix.
- **Acceptance criteria:** CI fails on build/test regressions; the platform matrix links a green CI run SHA; `docs/BUILDING.md` CI section matches the workflow.
- **Workstream:** platform / CI

---

### A3-PLAT-05 — Linux platform notes in `docs/BUILDING.md` disagree with the build scripts
- **Severity:** MEDIUM
- **Affected files:** `docs/BUILDING.md:211-216`, `apps/smoo/build.sh:16-35`, `apps/smoo/README.md:70-73`, `apps/cobs/build.sh:23-26`
- **Reproduction:**
  ```sh
  grep -n -A3 'else' apps/smoo/build.sh | head -8
  grep -n -i linux apps/cobs/README.md | head -3
  ```
- **Evidence:** BUILDING says `smoo` "compile[s] their C+ core on Linux but their entry point calls the AppKit `*_gui` shim, which has no non-macOS stub", but `apps/smoo/build.sh` has an explicit non-Darwin branch that builds the same sources against SDL3 with the `smoo_font.h` fallback and `smoo`'s README documents "On Linux, `build.sh` compiles the same C+ sources against SDL3 without the CoreText shim". BUILDING's Linux-skip list also omits `cobs` (macOS-only: ScreenCaptureKit/VideoToolbox) and does not mention that `theos-reader`/`sewing-pattern` hard-code `-I/opt/homebrew/include` and `-L/opt/homebrew/lib` in their build scripts, which will not work on Linux unless the user edits the script.
- **Recommended fix:** Regenerate the Linux notes from the actual `build.sh` gates and README declarations instead of hand-maintaining a list.
- **Acceptance criteria:** BUILDING's Linux support list matches the script-level classification in this matrix.
- **Workstream:** docs

---

### A3-PLAT-06 — Runtime dependencies beyond "system lib + SDL3" are undocumented and block relocation
- **Severity:** MEDIUM
- **Affected files:** `README.md:70-79`, `docs/BUILDING.md:84-93`, dist binaries for `ccurl`, `cnginx`, `cssh`, `cpostman`, `cmemcached`, `tic-tac-toe`
- **Reproduction:**
  ```sh
  for f in apps/ccurl/dist/ccurl-macos-arm64 apps/cnginx/dist/cnginx-macos-arm64 \
           apps/cssh/dist/cssh-macos-arm64 apps/cpostman/dist/cpostman-macos-arm64; do
    echo "== $f"; otool -L "$f" | tail -n +2; done
  ```
- **Evidence:** 24 of 71 committed macOS dist binaries link a non-system dylib. Besides SDL3 (`/opt/homebrew/opt/sdl3/lib/libSDL3.0.dylib`), `ccurl`, `cnginx` and `cssh` link `/opt/homebrew/opt/openssl@4/lib/libssl.4.dylib` / `libcrypto.4.dylib`; `cpostman` links `/opt/homebrew/opt/curl/lib/libcurl.4.dylib`; `cmemcached` and `tic-tac-toe` link `@rpath/libclang_rt.ubsan_osx_dynamic.dylib`. The README names only SDL3 and says the CLI tools link only `/usr/lib/libSystem.B.dylib`; there are absolute Homebrew `rpath`s, so the binaries are not portable.
- **Recommended fix:** Add a per-binary "runtime dependencies" column/table generated from `otool -L`/`ldd`; either link OpenSSL/zlib statically or document `brew install openssl@4 curl sdl3`; add a packaging script that rewrites rpaths to `@executable_path` and/or bundles dylibs.
- **Acceptance criteria:** README's dependency claim is true for every binary; a script verifies that no dist binary links a non-system dylib other than documented ones.
- **Workstream:** platform / docs

---

### A3-PLAT-07 — Windows support is documented but entirely untested (no compiler binary, disabled job)
- **Severity:** LOW (expected and documented, recorded for completeness)
- **Affected files:** `docs/BUILDING.md:45-65`, `docs/CONVENTIONS.md:98-108`, `.github/workflows/release.yml:314-...` (`windows-x86_64` job with `if: false`)
- **Reproduction:** `grep -n 'if: false' .github/workflows/release.yml`; inspect `apps/*/build.ps1`
- **Evidence:** The C+ v0.3.3-alpha release publishes macOS/Linux assets only (verified with `gh release view v0.3.3-alpha -R haseeb-heaven/c-plus --json assets`), so all 70 Windows scripts are unexecuted. The docs say this; the gap is only that 4 projects have no `build.ps1` at all and 2 are silent no-ops (`A3-PLAT-02/03`).
- **Recommended fix:** Keep the disabled-job documentation; add a link from `docs/BUILDING.md` to the matrix; when a Windows compiler is published, enable the job.
- **Acceptance criteria:** Windows job either runs in CI or is explicitly tracked as blocked on the compiler release; no project missing `build.ps1`.
- **Workstream:** platform

---

### A3-PLAT-08 — Build-script contract drift breaks `--debug`, `CPLUS`, and output-path expectations
- **Severity:** LOW
- **Affected files:** 38 `build.sh` files ignore `--debug` (e.g. `apps/catatui/build.sh:19`, `apps/cawk/build.sh:19` hard-code `--release`); 3 have a non-bash shebang or missing `set -euo pipefail`: `apps/cplus-anything/build.sh`, `apps/macos-computer-use/build.sh`, `apps/mu/build.sh`; 63 scripts do not define `CPLUS="${CPLUS:-c+}"`
- **Reproduction:**
  ```sh
  python3 - <<'EOF'
  import glob
  no_debug=[f for f in glob.glob('apps/*/build.sh')+glob.glob('games/*/build.sh') if '--debug' not in open(f).read()]
  print(len(no_debug))   # 38
  EOF
  for f in apps/cplus-anything/build.sh apps/macos-computer-use/build.sh apps/mu/build.sh; do head -1 "$f"; grep -c 'set -euo pipefail' "$f"; done
  ```
- **Evidence:** `docs/CONVENTIONS.md:54-69` requires all seven `build.sh` rules. The above violations are in the current tree.
- **Recommended fix:** Normalise the scripts to the convention skeleton, or relax/update the convention to the de-facto behaviour; add a script-contract lint to CI.
- **Acceptance criteria:** A lint check in CI enforces or documents the actual contract; no divergence.
- **Workstream:** platform

---

## 4. Reproduction commands

```sh
# count projects, dist binaries and build.ps1 coverage
ls -d apps/*/ games/*/ | grep -vE '/(demos|tools|common)/$' | wc -l   # 74
ls apps/*/dist/*-macos-arm64 games/*/dist/*-macos-arm64 | wc -l        # 71
ls apps/*/build.ps1 games/*/build.ps1 | wc -l                          # 71 (incl. apps/demos)

# release asset inventory
export GH_TOKEN=$(gh auth token --user haseeb-heaven)
gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name'

# non-system dylibs
for f in apps/*/dist/*-macos-arm64 games/*/dist/*-macos-arm64; do
  otool -L "$f" | tail -n +2 | grep -vE '^\s*(/usr/lib|/System)' && echo "   ^ $f"
done
```

## Phase 2 fix status (CSH-110)

- The authoritative, generated matrix now lives at [docs/PLATFORM_SUPPORT_MATRIX.md](../PLATFORM_SUPPORT_MATRIX.md) and is linked from the root README and `docs/BUILDING.md`. It covers 75 projects (68 apps + 7 games) and was re-derived from the current tree: 72/75 have `dist/`; Linux is gated only for `cbrowser`, `cobs`, `macos-computer-use`; `build.ps1` is 39 functional (untested), 4 recipe-only, 28 documented unsupported, 4 missing; 12 WASM builds; 24 macOS dist binaries link Homebrew dylibs (SDL3 ×20, openssl@4 ×3, curl ×1, UBSan ×2).
- README/BUILDING platform claims were aligned with the matrix: platform badge is "macOS release | Linux & Windows source", the runtime dependency table names the real Homebrew libraries, and the Linux/Windows notes in `docs/BUILDING.md` match the build scripts.
- The release download table in README is now derived from the live `gh release view v1.0.0` asset list (0 dead links); it reflects the current v1.0.0 assets rather than claiming full coverage. Regenerating the release itself remains the release workstream.
- **Still open:** no Linux CI build/test, no Windows job, no release-consistency check (A3-PLAT-04/05); these are CI/release workstream items.
