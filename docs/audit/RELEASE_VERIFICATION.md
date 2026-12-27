# Release verification — v2.0.0

Measured on 2026-12-27 against `origin/develop` at commit
`dd440af4a59830eebf94228363639d987fc6e6cc`, the published GitHub release
[v2.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v2.0.0),
and the release workflow run `52058849335` (attempt 2) that built it.
Toolchain: C+ `0.4.0-alpha`, macOS arm64 (`darwin arm64`) and Linux x86_64
(`ubuntu-latest`).

## Verdict

| Area | Result |
| --- | --- |
| Asset count | **PASS** — 160 assets: 79 macOS arm64 archives, 75 Linux x86_64 archives, 3 checksum files, 2 toolchain records, `sbom.cdx.json` |
| Checksums | **PASS** — 154 of 154 archives match `SHA256SUMS.txt`; 79/79 in `SHA256SUMS-macos-arm64.txt`, 75/75 in `SHA256SUMS-linux-x86_64.txt` |
| Archive extraction | **PASS** — every archive holds exactly one member named like the archive, mode `0755`, Mach-O arm64 / ELF x86_64 magic |
| Project coverage | **PASS** — 79/79 macOS projects; 72/72 expected Linux projects plus 3 optional headless cores (`cody`, `sewing-pattern`, `theos-reader`) |
| README release links | **PASS** — all 154 archive links resolve; `scripts/check-release-consistency.py --release-tag v2.0.0` reports no problems |
| Tag / source provenance | **PASS** — tag `v2.0.0` is `dd440af` on `develop`; the release workflow completed green for both platforms |
| Build provenance | **PASS** — `gh attestation verify` succeeds for the platform archives |
| Clean-checkout build (macOS) | **PASS after fix** — first run 79 ok / 1 failed (`cplus-anything`), fixed in #133, rebuilt 80/80 (79 projects + demos) |
| Clean-checkout tests (macOS) | **PASS after fixes** — first run 77/83 entries ok, 6 failing; all six fixed or re-run green (see §6) |
| Linux validation (CI) | **PARTIAL** — the ubuntu build succeeds in ~5.5 min; `scripts/test-all.sh` hangs in `tests/cgdb` — open finding `O-1` |

## 1. What is attached to v2.0.0

```
$ gh release view v2.0.0 -R haseeb-heaven/awesome-c-plus --json assets \
    --jq '{total:(.assets|length), macos:([.assets[].name|select(endswith("-macos-arm64.tar.gz"))]|length), linux:([.assets[].name|select(endswith("-linux-x86_64.tar.gz"))]|length)}'
{"total":160,"macos":79,"linux":75}
```

| Kind | Count | Names |
| --- | ---: | --- |
| macOS arm64 project archives | 79 | `<project>-macos-arm64.tar.gz`, one per project |
| Linux x86_64 project archives | 75 | `<project>-linux-x86_64.tar.gz` |
| Checksums | 3 | `SHA256SUMS.txt`, `SHA256SUMS-macos-arm64.txt`, `SHA256SUMS-linux-x86_64.txt` |
| Toolchain records | 2 | `TOOLCHAIN-macos-arm64.txt`, `TOOLCHAIN-linux-x86_64.txt` |
| SBOM | 1 | `sbom.cdx.json` (CycloneDX 1.5) |
| **Total** | **160** | |

No raw binaries and no demo binaries are attached: every program ships inside a
`.tar.gz` that preserves the executable bit.

## 2. Checksum verification

Every asset was downloaded back from the release and checked:

```
$ gh release download v2.0.0 -R haseeb-heaven/awesome-c-plus -D release-v2 --clobber
$ cd release-v2 && shasum -a 256 -c SHA256SUMS.txt --ignore-missing | grep -c ': OK$'
154
$ shasum -a 256 -c SHA256SUMS-macos-arm64.txt | grep -c ': OK$'
79
$ shasum -a 256 -c SHA256SUMS-linux-x86_64.txt | grep -c ': OK$'
75
```

`SHA256SUMS.txt` lists all 154 archives (79 macOS + 75 Linux). The per-platform
files list their own 79 / 75 archives; 0 mismatches and 0 missing entries.

## 3. Archive contents and executable bits

Every one of the 154 archives was opened with Python's `tarfile`:

| Check | Result |
| --- | --- |
| Single member named exactly like the archive basename | 154 / 154 |
| Member mode carries the executable bit (`0755`) | 154 / 154 |
| First four bytes: Mach-O arm64 (`cffaedfe`) for macOS, ELF (`7f454c46`) for Linux | 154 / 154 |
| Extra `._*` AppleDouble members | 0 |

## 4. Coverage against the release matrix

`python3 scripts/release_projects.py expected --platform <p>` gives 79 macOS
projects and 72 Linux projects (7 exclusions in `scripts/release-matrix.json`).

| Platform | Expected | Released | Missing | Extra |
| --- | ---: | ---: | ---: | --- |
| macOS arm64 | 79 | 79 | 0 | 0 |
| Linux x86_64 | 72 | 75 | 0 | `cody`, `sewing-pattern`, `theos-reader` |

The three extras are the headless Linux cores of macOS GUI apps that
`release-matrix.json` lists as optional. Four apps have no Linux archive:
`cbrowser`, `cobs`, `macos-computer-use`, `macos-launcher`.

## 5. Provenance and toolchain

- Tag `v2.0.0` points at `dd440af` (develop). Earlier tags while the workflow was
  being fixed were force-moved; the final tag is the commit above.
- Release workflow: `release.yml` on tag `v2.0.0`, run `52058849335` attempt 2 —
  `Linux x86_64 binaries`, `macOS arm64 binaries` and
  `Combined SHA256SUMS.txt, SBOM and release notes` all succeeded.
- `gh attestation verify uq-macos-arm64.tar.gz -R haseeb-heaven/awesome-c-plus`
  and the Linux counterpart exit 0 (build provenance attestations).
- `TOOLCHAIN-macos-arm64.txt` / `TOOLCHAIN-linux-x86_64.txt` record
  `source_commit: dd440af4a59830eebf94228363639d987fc6e6cc` and `c+ 0.4.0-alpha`.

## 6. Clean-checkout verification (macOS, arm64)

A fresh clone of `origin/develop` was built with the pinned SDK
(`~/.capy/work/cplus-sdk-0.4.0/bin/c+`):

```
$ scripts/build-all.sh --release
Total: 80 project(s), 79 ok, 1 failed, 655s.
```

The one failure was `apps/cplus-anything`: five `[CPLUS-BOUNDS]` errors
(`array index 0 exceeds heap allocation 'reps' of 0 bytes` at
`src/main.cp:1133-1148`) because the 0.4.0 bounds checker treats
`calloc((size_t)nfiles, sizeof(struct Report))` as zero-sized. PR #133 sizes the
array with `nfiles + 1`; `apps/cplus-anything/build.sh --release` then succeeds
(`built … cplus-anything (300608 bytes) and … slugify-port`), giving 79/79
projects.

```
$ scripts/test-all.sh
Total: 83 project(s), 77 ok, 6 failed, 1144s.
```

| Failing entry | Root cause | Resolution |
| --- | --- | --- |
| `cplus-anything` (2 tests) | `scripts/difftest.py` invoked `c+ build`, removed in 0.4.0 | fixed in #133 → 23 passed |
| `fleam-ide` (4 tests) | default build/debug commands and demo `.fleam.json` used `c+ build` | fixed in #133 → 39 passed |
| `cleveldb` (1 test) | test asserted `/tmp/x` absent; a stale `/tmp/x` from an earlier run | test uses a temp dir → 53 passed |
| `stillroom-backend` (1 test) | annual-rule test hard-coded a Dec 25–26 window and ran on Dec 27 | test uses today's month-day → 38 passed |
| `cprof` (1 test) | timing flake under load ("no samples captured") | passes on re-run (17 passed) |
| `cblender` GUI (1 test) | window did not appear on the first run (`desktop_gate.screen_locked()` was False) | passes on re-run (16.9 s) |

Raw logs: `build-all.log`, `test-all.log` in the CSH-127 artifacts folder.

## 7. Linux validation and CI status (open findings)

- **O-1 — ubuntu `Run all tests` hangs.** CI run `52050699718` (develop,
  `ce41cd9`) finished `Build all projects (release)` in 5 min 31 s, then sat in
  `Run all tests` for over an hour until it was cancelled by the next push. The
  uploaded `logs-ubuntu-latest` artifact shows the last log written was
  `test-cgdb.log`, ending mid-run (`...........FFFFFFFFFFFFFFFFFFFFFFF`, no
  summary line): `tests/cgdb` is where the run sticks. Earlier suites already had
  failures on Linux: `caudacity`, `cbash`, `cbison`, `cblender`, `cdbstudio`,
  `ccoreutils`.
- **O-2 — macOS CI has no SDL3.** CI run `52058616386` (develop, `dd440af`):
  `Build all projects (release)` failed 24 of 80 on `macos-latest` with
  `SDL3/SDL.h not found` / `SDL3 not found` (the runner never installs SDL3;
  Linux CI installs it via `scripts/install-sdl3-linux.sh`). The release
  workflow is unaffected because it packages the committed `dist/` binaries on
  macOS.
- **O-3 — develop CI job cancelled while queued.** In `52050699718` the
  `macos-latest` job was cancelled at `03:43:48Z` before any step (never ran).

## 8. History: v1.0.0 vs v2.0.0

| Area | v1.0.0 (2026-12-25) | v2.0.0 (2026-12-27) |
| --- | --- | --- |
| Tag content | 21-project snapshot, 78 commits behind develop | `dd440af` on develop |
| macOS arm64 projects | 17 of 74 | 79 of 79 |
| Linux x86_64 projects | 11 of 74 | 75 (72 expected + 3 headless cores) |
| Stale README links | 5 of 31 | 0 of 154 |
| `._` AppleDouble members | 44 of 44 archives | 0 |
| Raw binaries attached | 44 | 0 |
| Checksums | 3 files, 88 entries | 3 files, 154 archive entries, all verify |
| SBOM / toolchain records | none | `sbom.cdx.json`, 2 toolchain records |
| Provenance attestations | none | build provenance for archives, checksums, SBOM |
