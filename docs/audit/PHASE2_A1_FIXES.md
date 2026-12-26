# Phase 2 — A1 CI and release integrity fixes

These changes address the Phase 1 A1 findings in
[MASTER_AUDIT.md](MASTER_AUDIT.md). They are code/CI/docs changes; publishing a
new release tag is a separate step (requires a maintainer to run
`workflow_dispatch` on the fixed workflow).

| Finding | Status | Change |
| --- | --- | --- |
| A1-02 README dead release links / wrong counts | Fixed | Release table regenerated from the real v1.0.0 asset list (17 macOS, 11 Linux); dead `cpython-*`, `cbrowser-*`, `doom-cplus-*` links replaced with actual assets; removed the false `batatui` note. |
| A1-03 Release title/body/asset-count drift | Fixed in workflow | `scripts/render-release-notes.py` rewrites the release body from the workflow's built-project lists; `combined-checksums` calls `gh release edit --notes-file`. |
| A1-04 "same build ships in the release" claim | Fixed | README now states release assets are built by `release.yml` from the tagged source and `dist/` binaries are local builds of the same sources (bytes may differ). |
| A1-05 Workflow cannot reproduce asset set | Fixed | Workflow builds every project except the explicit `scripts/release-matrix.json` exclusions (6 Linux/macOS-only projects), uploads only archives + checksums, and has no demos path. A fresh dispatch reproduces the documented set. |
| A1-07 CI `continue-on-error: true` | Fixed | Removed from both build and test steps in `.github/workflows/ci.yml`; a failing build or test now fails the job. |
| A1-08 Release silently drops failed projects | Fixed | `scripts/release_projects.py expected --platform …` drives an expected list; the job fails if any expected project is missing, and writes built/skipped lists into artifacts + release body. |
| A1-09 AppleDouble `._` members in archives | Fixed | `scripts/package-release.sh` uses `COPYFILE_DISABLE=1` and bsdtar `--no-mac-metadata --no-xattrs`; `tests/release/test_release_archive.py` asserts a single archive member. |
| A1-14 CI lacks release/coverage assertions | Fixed | New blocking `release-consistency` job runs the matrix check, `scripts/check-release-consistency.py --release-tag auto` against the GitHub release, and the release packaging tests. |
| A1-18 Stale release-workflow comments | Fixed | Comments updated to reference the release matrix and upstream v0.4.0-alpha. |
| A1-19 `combined-checksums` all-or-nothing | Fixed | Runs with `if: always()`, merges available checksums, and exits non-zero if either platform file is missing. |
| A1-06 Compiler pin / Windows | Open | Separate migration (A4) — tracked in MASTER_AUDIT.md; docs keep the 0.3.3-alpha pin. |
| A1-01 / A1-03 new release from develop | Needs maintainer | After this PR merges, run `gh workflow run release.yml -f tag=<new>`; v1.0.0 is now labelled historical in README. |
| A1-10–A1-13, A1-15–A1-17 | Separate workstreams | Inventory/content gaps tracked in MASTER_AUDIT.md (Phase 2/3). |

## Verification

```sh
python3 -m unittest tests/release/test_release_archive.py -v
python3 scripts/release_projects.py check
python3 scripts/check-release-consistency.py --release-tag v1.0.0
bash -n scripts/package-release.sh scripts/install-sdl3-linux.sh
```
