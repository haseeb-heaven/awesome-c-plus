# Release verification — v1.0.0

Audit workstream A1 (inventory and release integrity). All numbers below were
measured on 2026-12-26 against `origin/develop` at commit
`331799eb86ae1f81e3d7bd93d1accd1891094fad` and the published GitHub release
[v1.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v1.0.0).

## Verdict

| Area | Result |
| --- | --- |
| Checksums | **PASS** — 88 of 88 assets listed in `SHA256SUMS.txt` verify; 66/66 macOS, 22/22 Linux in the per-platform files |
| Archive extraction | **PASS with defect** — every `.tar.gz` holds one `0755` binary identical to the raw asset, but each archive also carries a macOS AppleDouble `._<name>` member |
| Asset naming | **FAIL** — 5 of 31 release links in the root README point at assets that do not exist |
| Asset coverage | **FAIL** — release covers 17 of 74 projects on macOS arm64 and 11 of 74 on Linux x86_64 |
| Tag / source provenance | **FAIL** — the release tag is a 21-project snapshot from the retired category layout, 78 commits behind `develop` |
| Dist binary equivalence | **FAIL** — 15 of 17 released macOS binaries differ from the `.dist/` binaries committed on `develop` |
| Stated counts | **FAIL** — README says 18 macOS + 12 Linux binaries; the release holds 17 + 11 project binaries |
| Compiler pin | **MISMATCH** — the repo pins C+ v0.3.3-alpha; upstream published v0.4.0-alpha on 2026-12-25, and the sources do not compile under it |

## 1. What is actually attached to v1.0.0

```
$ export GH_TOKEN=$(gh auth token --user haseeb-heaven)
$ gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json tagName,assets \
    --jq '[.assets[].name] | length'
91
```

Asset breakdown (from the `assets[]` list, 91 entries):

| Kind | Count | Names |
| --- | ---: | --- |
| macOS arm64 project binary + `.tar.gz` | 17 + 17 | `catatui`, `cpip`, `cplus-anything`, `cplusdb`, `formula-cplus`, `last-drop`, `macos-computer-use`, `macos-launcher`, `mu`, `python-parser`, `red-browser`, `rivet-actors`, `sewing-pattern`, `cody`, `stillroom-backend`, `theos-reader`, `uq` |
| Linux x86_64 project binary + `.tar.gz` | 11 + 11 | `catatui`, `cpip`, `cplus-anything`, `cplusdb`, `formula-cplus`, `last-drop`, `mu`, `python-parser`, `rivet-actors`, `stillroom-backend`, `uq` |
| Demo binaries `A_hello`…`P_std_library` (macOS only) + `.tar.gz` | 16 + 16 | from `apps/demos`, not one of the 74 projects |
| Checksums | 3 | `SHA256SUMS.txt`, `SHA256SUMS-macos-arm64.txt`, `SHA256SUMS-linux-x86_64.txt` |
| **Total** | **91** | |

No Windows assets are attached.

## 2. Checksum verification

```
$ mkdir -p ~/.capy/work/a1/release && cd ~/.capy/work/a1/release
$ gh release download v1.0.0 -R haseeb-heaven/awesome-c-plus --clobber
$ shasum -a 256 -c SHA256SUMS.txt --ignore-missing
...
OK count: 88 / FAIL count: 0
$ shasum -a 256 -c SHA256SUMS-macos-arm64.txt | grep -c ': OK$'
66
$ shasum -a 256 -c SHA256SUMS-linux-x86_64.txt | grep -c ': OK$'
22
```

`SHA256SUMS.txt` lists every one of the 88 non-checksum assets (44 raw binaries
and 44 `.tar.gz` archives) and all digests match. `SHA256SUMS-macos-arm64.txt`
has 66 lines (33 raw + 33 archives), `SHA256SUMS-linux-x86_64.txt` has 22 lines
(11 raw + 11 archives).

## 3. Archive contents and executable bits

All 44 archives were unpacked in Python and inspected member by member:

| Check | Result |
| --- | --- |
| Real binary member name equals archive basename (`uq-macos-arm64.tar.gz` → `uq-macos-arm64`) | 44 / 44 pass |
| Real binary member mode | `0o755` in 44 / 44 |
| Real binary member bytes equal the raw release asset of the same name | 44 / 44 pass |
| Extra members | 44 / 44 archives contain a second, AppleDouble `._<name>` member (average 163 bytes) |

Example:

```
$ tar -tzvf uq-macos-arm64.tar.gz
-rwxr-xr-x  0 ...   163 ... ._uq-macos-arm64
-rwxr-xr-x  0 ... 353712 ... uq-macos-arm64
```

The `._` entries come from macOS `bsdtar`/Finder metadata and are not excluded
by `scripts/package-release.sh` (no `COPYFILE_DISABLE=1` / `--no-xattrs`). On
macOS extraction they are merged silently; on Linux they extract as a visible
`._uq-macos-arm64` junk file next to the binary.

Binary formats:

```
$ file catatui-macos-arm64 uq-macos-arm64 catatui-linux-x86_64 uq-linux-x86_64
catatui-macos-arm64:     Mach-O 64-bit executable arm64
uq-macos-arm64:          Mach-O 64-bit executable arm64
catatui-linux-x86_64:    ELF 64-bit LSB pie executable, x86-64, ...
uq-linux-x86_64:         ELF 64-bit LSB pie executable, x86-64, ...
```

Raw binary downloads arrive non-executable (as the README documents); after
`chmod +x`, `uq-macos-arm64 --help`, `mu-macos-arm64 --version` (prints
`mu 0.1.0`) and `catatui-macos-arm64 --version` (prints `catatui 0.1.0`) run.

## 4. Release links in README.md

The root README contains 31 unique
`releases/download/v1.0.0/<asset>` links. Five point at assets that are not in
the release:

| Dead link | Actual asset |
| --- | --- |
| `cpython-macos-arm64.tar.gz` | `python-parser-macos-arm64.tar.gz` |
| `cpython-linux-x86_64.tar.gz` | `python-parser-linux-x86_64.tar.gz` |
| `cbrowser-macos-arm64.tar.gz` | `red-browser-macos-arm64.tar.gz` |
| `doom-cplus-macos-arm64.tar.gz` | not attached |
| `doom-cplus-linux-x86_64.tar.gz` | not attached |

The README also says *"the `catatui` asset is `batatui` renamed; its macOS
arm64 binary is still attached as `batatui-macos-arm64`"*. The asset list
contains `catatui-macos-arm64` and no `batatui` asset.

## 5. Coverage against the 74 current projects

`PROJECT_INVENTORY.json` lists 74 projects (67 under `apps/`, 7 under `games/`).

| Platform | Released | Missing |
| --- | ---: | ---: |
| macOS arm64 | 17 | 57 |
| Linux x86_64 | 11 | 63 |

Missing on macOS arm64 (57): `caudacity, cawk, cbash, cbison, cblender,
ccoreutils, ccplus, ccurl, cdbstudio, cdu, cduck, cedit, celf, cemacs, cfd,
cflex, cformat, cgdb, cgimp, cgit, cgrep, chaproxy, chtop, cinkscape, cjq,
ckafka, cleveldb, clsp, cmc, cmemcached, cnginx, cobs, cpg, cpostman,
cprometheus, credis, crsync, csh, cshell-parser, csql-parser, csqlite, cssh,
cstudio, ctmux, ctools, ctreesitter, cvi, cwget, cwireshark, cwriter,
fleam-ide, tic-tac-toe, doom-cplus, maze-3d, pacman, retro-maze-3d, snake`.

Missing on Linux x86_64 (63): the 57 above plus `cbrowser`,
`macos-computer-use`, `macos-launcher`, `sewing-pattern`, `cody`,
`theos-reader`.

The root README claims the opposite: *"prebuilt release binaries for every app
and game (18 macOS arm64 binaries, 12 Linux x86_64 binaries)"* and *"all 18 apps
and games"*.

## 6. Tag and provenance

```
$ git log -1 --format='%H %ci %s' v1.0.0
a06f2c2ad968e1c0e7c3079f7bcee35cc3002162 2026-12-25 16:15:56 +0530 games-3d: six C+ games (...) (#6)
$ git rev-list --count v1.0.0..HEAD
78
$ git ls-tree --name-only v1.0.0
.github  .gitignore  CONTRIBUTING.md  LICENSE  README.md
ai-agents  apps-desktop  benchmarks  cli-devtools  compilers-infra  dist  docs
games-3d  scripts  tests
```

The tag still uses the retired category layout (`ai-agents/`, `apps-desktop/`,
`cli-devtools/`, `compilers-infra/`, `games-3d/`) and a single top-level
`dist/` directory, with 21 project folders. `develop` has since moved to
`apps/` + `games/` with per-project `dist/`, renamed three projects
(`batatui` → `catatui`, `python-parser` → `cpython`, `red-browser` →
`cbrowser`) and dropped three tag-era games (`crow-flock`, `marrow-diorama`,
`raylib-cplus`).

Consequences:

- The release title is `C+ Showcase v1.0.0 — 21 apps & games in C+`, the
  release body opens with `17 apps & games in C+` (15 apps, 2 games), and 17
  project binaries are attached. Even for its own tag the release is short 4 of
  21 projects (`crow-flock`, `doom-cplus`, `marrow-diorama`, `raylib-cplus`).
- The release body's sentence *"Every project in the showcase (15 under
  `apps/`, 2 under `games/`)"* describes neither the tag (21 projects, old
  layout) nor `develop` (74 projects, `apps/` + `games/`).

### Release binaries vs committed `dist/` binaries

The root README states *"Every binary in `<group>/<project>/dist/` is the same
build that ships in the release."* Byte comparison against the 71 tracked
`dist/<project>-macos-arm64` files on `develop`:

```
DIFF     17 of 17 released project binaries (15 apps + formula-cplus, last-drop)
SAME     16 demos (A_hello … P_std_library)
ABSENT   57 projects have no release asset at all
```

Every released project binary also differs from the `dist/` binaries committed
at tag `v1.0.0` (built by the release workflow at a later source ref), so the
release cannot be traced to the tag's committed artifacts either.

### Workflow cannot reproduce the current asset set

`.github/workflows/release.yml` on `develop`:

- skips `apps/demos` entirely (`[ "$dir" = "apps/demos" ] && continue`), yet 16
  demo binaries are attached to the release;
- uploads only `archives/*` and `SHA256SUMS-*.txt` (`gh release upload "$TAG"
  archives/*`), and `tests/release/test_release_archive.py` asserts that raw
  staging binaries are never uploaded — yet 44 raw binaries are attached.

So the published asset set was produced by an earlier workflow or by manual
uploads and cannot be regenerated from `develop` as it stands.

## 7. Compiler version

| Source | Value |
| --- | --- |
| `scripts/bootstrap-toolchain.sh` default | `CPLUS_VERSION=v0.3.3-alpha` |
| `docs/BUILDING.md`, `docs/CONVENTIONS.md`, README badge and text | v0.3.3-alpha |
| `build.sh` / `build.ps1` error text (all 74 projects) | "Install c+ 0.3.3-alpha" |
| Version strings compiled into sources (`cformat`, `cemacs`, `caudacity`, `cinkscape`, `crsync`, `cprometheus`) | `0.3.3-alpha` |
| Installed toolchain `c+ --version` | `C+ 0.3.3-alpha` |
| Upstream `haseeb-heaven/c-plus` latest release (`gh release list`) | `C+ v0.4.0-alpha`, published `2026-12-25T18:20:36Z` |

`v0.4.0-alpha` is also the first C+ release that publishes Windows compiler
assets (`cplus-v0.4.0-alpha-windows-x86_64.zip`,
`cplus-v0.4.0-alpha-windows-arm64.zip`) and a `macos-x86_64` build. The pinned
`v0.3.3-alpha` release has only macOS arm64 + Linux assets.

### Do the sources compile under v0.4.0-alpha?

No — a sample of four projects copied out of the tree and built with the
`v0.4.0-alpha` macOS arm64 compiler (`~/.capy/work/cplus-sdk-040/bin/c+`):

| Project | Result | Error count | First error |
| --- | --- | ---: | --- |
| `uq` | FAIL (30 s) | 36 | `[CPLUS-FFI] snprintf return value used as index into its destination 'tmp'` |
| `catatui` | FAIL (20 s) | 2 | same `[CPLUS-FFI]` snprintf diagnostic |
| `csqlite` | FAIL (18 s) | 27 | same `[CPLUS-FFI]` diagnostic in `src/util.hp` |
| `cpython` | FAIL (13 s) | 2 | `[CPLUS-LIFETIME] address of automatic local 'ast' may still be stored in global 'g_ast'` |

Reproduction:

```sh
gh release download v0.4.0-alpha -R haseeb-heaven/c-plus \
  -p 'cplus-v0.4.0-alpha-macos-arm64.tar.gz' --clobber
mkdir -p /tmp/cplus040 && tar xzf cplus-v0.4.0-alpha-macos-arm64.tar.gz -C /tmp/cplus040
cp -R apps/uq /tmp/compat-uq && cd /tmp/compat-uq
CPLUS=/tmp/cplus040/bin/c+ bash ./build.sh --release   # fails, 36 errors
```

The pin to `v0.3.3-alpha` is therefore enforced by the code, not just by docs.
Upgrading to `v0.4.0-alpha` is a migration (stricter FFI/lifetime/borrow
diagnostics), and it is the precondition for any Windows release.

## 8. What the current release workflow tolerates

`.github/workflows/release.yml` builds each project in a loop. A project whose
`build.sh` fails is logged as `SKIP` and left out of `staging/`; the job only
fails when **zero** binaries were produced:

```
# comment at release.yml:28 — "Each project is built on its own, failures are
# reported in the job log and the summary, and the job fails only if nothing
# at all was produced."
if [ "${#built[@]}" -eq 0 ]; then ... exit 1; fi
```

There is no expected-project list, no coverage threshold, and no comparison
against `README.md`. A build regression on any subset of projects produces a
green release job with fewer assets — which is how the release ended up with
17 of 74 projects. The `windows-x86_64` job is `if: false` and is skipped
(green) on every run. `combined-checksums` needs both platform jobs, so a
failed platform job stops `SHA256SUMS.txt` from being written.

---

Artifacts used for this report were downloaded to `~/.capy/work/a1/release/`
(91 assets, `release.json`, checksum files); the 0.4.0 compatibility build logs
are in `/tmp/compat/*.log`.

---

## Phase 2 fix status (workstream A1)

Applied in `.github/workflows/*`, `scripts/release_projects.py`,
`scripts/release-matrix.json`, `scripts/verify-cplus-version.sh`,
`scripts/install-sdl3-linux.sh`, `scripts/render-release-notes.py`,
`scripts/check-release-consistency.py` and `scripts/package-release.sh`.

| Finding | Status | Evidence |
| --- | --- | --- |
| A1-07 CI `continue-on-error` | **Fixed** | `ci.yml` build/test steps are blocking; local gate proof: `scripts/build-all.sh` and `scripts/test-all.sh` exit 1 on a simulated failure (summary `0 ok, 1 failed`). |
| A1-08 release silently drops projects | **Fixed** | `release.yml` compares the built set against `scripts/release_projects.py expected --platform <tag>` and exits 1 when an expected project is missing; built/skipped lists go into artifacts and the release body. |
| A1-09 AppleDouble `._` archive members | **Fixed** | `scripts/package-release.sh` uses `COPYFILE_DISABLE=1` + bsdtar `--no-mac-metadata --no-xattrs`; verified locally with a quarantined file: single `-rwxr-xr-x` member. |
| A1-19 all-or-nothing combined checksums | **Fixed** | `combined-checksums` now `if: always()`, merges available files, and exits 1 when either platform checksum is missing. |
| A1-05 / A1-04 reproducible asset set & dist parity | **Fixed in workflow** | macOS job packages the committed `dist/<project>-macos-arm64` when present (88 tracked dist binaries) so release assets are byte-identical to dist, falling back to a source build only where no dist exists (`maze-3d`, `retro-maze-3d`, `snake`); Linux builds from source; only archives + checksums are uploaded. |
| A1-03 release notes drift | **Fixed in workflow** | `scripts/render-release-notes.py` regenerates the release body from the workflow's built lists. |
| A1-14 release consistency gate | **Partially fixed** | Blocking `release-consistency` job runs the platform matrix check + `tests/release`; the README-vs-release check (A1-02) runs as a clearly-marked advisory step until the README release section is regenerated by the docs owner. |
| A1-18 stale comments | **Fixed** | Windows-skeleton comments updated to the current project set and v0.4.0-alpha facts. |
| Compiler pin / toolchain | **Verified** | `scripts/verify-cplus-version.sh` asserts `c+ --version` matches `CPLUS_VERSION` in `bootstrap-toolchain.sh` (locally: `C+ 0.3.3-alpha`, pin `v0.3.3-alpha`); called in CI and both release jobs. |
| Action pinning | **Fixed** | All `uses:` in `ci.yml`, `release.yml`, `pages.yml` pinned to commit SHAs (resolved via GitHub API for v4/v5/v3). |
| Linux build coverage | **Fixed** | CI and Linux release job install SDL3 (apt, falling back to a headless source build in `scripts/install-sdl3-linux.sh`) because 15 projects link SDL3. |
| A1-06 compiler 0.4.0-alpha migration | **Open** | Separate A4 workstream; pin remains v0.3.3-alpha. |
| A1-01 / A1-02 / A1-03 publish new release | **Open** | README.md and the published release are outside this workstream's file ownership; Phase 5 publishes the new tag via the fixed workflow. |

## Phase 3 fix status (workstream A1 — release automation and supply chain)

Landed on `develop` @ `ad7342a`; the compiler pin is now **v0.4.0-alpha** (the
Phase 2 pin note above describes the earlier state).

| Item | Status | Evidence (local runs on macOS arm64) |
| --- | --- | --- |
| Release SBOM | **Automated** | `release.yml` `combined-checksums` regenerates `sbom.cdx.json` from the tagged checkout, verifies the merged `SHA256SUMS.txt` against the downloaded archives, uploads the SBOM and attests it. Generator verified locally: 75 projects, 7 third-party libraries, DOOM WAD, C+ SDK; `--check` passes. |
| Checksum verification | **Automated** | `scripts/verify-checksums.sh` runs inside both platform jobs after packaging and in `combined-checksums` over the merged file. Local run: 2 archives verified, tampered archive failed with exit 1. |
| Toolchain record | **Automated** | `scripts/write-toolchain-record.sh` writes `TOOLCHAIN-linux-x86_64.txt` / `TOOLCHAIN-macos-arm64.txt` (commit, `c+ --version --format=json`, clang, host, SOURCE_DATE_EPOCH) and the workflow attaches both. Local sample: `cplus_version_json` = `{"compiler_version":"0.4.0-alpha",...}`. |
| Build provenance | **Automated** | `actions/attest-build-provenance` pinned to v3 SHA `977bb373ede98d70efdf65b84cb5f73e068dcc2a`; job permissions `contents: write`, `id-token: write`, `attestations: write`. Attests archives + per-platform checksums + TOOLCHAIN in platform jobs and `SHA256SUMS.txt` + `sbom.cdx.json` in the combined job. Verify after a release with `gh attestation verify <asset> -R haseeb-heaven/awesome-c-plus`. |
| Reproducible builds | **Verified** | `scripts/reproducibility-check.sh` rebuilds from a clean copy with `SOURCE_DATE_EPOCH` set to the git commit timestamp and compares SHA-256 to committed `dist/`: **5/5 PASS** (`uq`, `cgrep`, `cjq`, `catatui`, `cdu`); `--repeat cdu` produced identical rebuilds. |
| Compiler download checksum | **Automated** | `scripts/bootstrap-toolchain.sh` pins SHA-256 for v0.4.0-alpha `linux-x86_64`, `linux-arm64`, `macos-arm64`, `macos-x86_64`; verified the genuine `macos-arm64` tarball and rejected a tampered copy (exit 1). |
| Action pinning & policy | **Verified by CI** | `scripts/check-workflow-policy.py` (35 pinned references, one allowlisted advisory `continue-on-error`), actionlint v1.7.7 clean on all 5 workflows. |
| Supply-chain scanning | **CI jobs added** | `.github/workflows/supply-chain.yml`: gitleaks + local secret scan (blocking), policy + actionlint (blocking), SBOM/licence freshness (blocking), Trivy vuln scan (advisory, `exit-code: 0`). `.github/workflows/codeql.yml`: CodeQL `python` + `javascript-typescript`, `security-extended`. |
| Signing | **Needs maintainer** | GPG/minisign code signing is not enabled because it needs a signing key in repository secrets. |
| Repo settings | **Needs maintainer** | Enable GitHub secret scanning + push protection; keep CodeQL default setup off (advanced workflow used). |

A new release still has to be cut in Phase 5: run the `Release binaries`
workflow, then confirm the assets include `sbom.cdx.json`, both TOOLCHAIN
records and that `gh attestation verify` succeeds for the archives and
`SHA256SUMS.txt`.
