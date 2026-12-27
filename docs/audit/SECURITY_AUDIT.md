# Security & Supply-Chain Audit (Phase 1, workstream A3)

- **Audit snapshot:** `haseeb-heaven/awesome-c-plus` at `331799e` (develop, 2026-12-26); release examined: `v1.0.0`.
- **Method:** repository inventory (files, workflows, release assets), `gh` queries against the live release and workflow runs, local regex secret scan, `otool -L` on committed release binaries, and comparison with the C+ compiler repository's own security/supply-chain practices (`haseeb-heaven/c-plus` at `9c15a75`).
- **Scope:** repository-level security posture and supply chain. Findings are backed by commands in this document.

## 1. What exists today

| Control | Present? | Evidence |
| --- | --- | --- |
| License at root | MIT only | `LICENSE` (MIT © 2026 Haseeb Mir); `games/doom-cplus/LICENSE` is **GPL-2.0** and `games/doom-cplus/NOTICE` records the upstream BLOOM code. |
| Release checksums | Yes (for assets that exist) | `SHA256SUMS.txt` on `v1.0.0` has 88 entries and covers every one of the 88 non-checksum assets (`comm`-style check in §4 returned no gaps). |
| Release asset signing / provenance attestation | **No** | No `.sig`, no `.asc`, no SLSA/GitHub attestation, no `provenance` in `.github/workflows/release.yml`. |
| Reproducible-build record | **No** | No `TOOLCHAIN.txt`, no reproducible build script/doc (`docs/` has none). C+ compiler repo has `docs/REPRODUCIBLE_BUILDS.md`; the showcase does not reference it. |
| SBOM | **No** | No CycloneDX/SPDX file, no SBOM generator step. |
| Dependency / vulnerability scanning | **No** | No `dependabot.yml`, no CodeQL, no Trivy/Grype/OSV/Semgrep, no `pip-audit` or `brew` dependency job. |
| Secret scanning | **No automated config** | No `.github/secret_scanning.yml`, no gitleaks/trufflehog workflow. Manual targeted scan found no live credentials (§4). |
| Static analysis / fuzzing of showcase code | **No** | No CodeQL/cppcheck/clang-tidy/sanitizer harness in CI for the 141,835 lines of `.cp`/`.hp`; the C+ compiler repo has fuzzing and ESBMC/Frama-C gates, but the showcase does not run them. |
| Security policy (`SECURITY.md`) | **No** | `ls .github` = `ci.yml pages.yml release.yml`; root has no `SECURITY.md`. |
| Workflow hardening | Partial | `ci.yml` has `permissions: contents: read`; `release.yml` needs `contents: write` for uploads; `pages.yml` has `pages: write, id-token: write`. All `uses:` are tag-pinned (`@v4`, `@v5`), not SHA-pinned. |
| Test/build gating | **Weak** | `build-all.sh --release` and `test-all.sh` in `ci.yml` have `continue-on-error: true`; workflow remains green when builds/tests fail. |
| Compiler download verification | **No** | `scripts/bootstrap-toolchain.sh` downloads `cplus-v0.3.3-alpha-<platform>-<arch>.tar.gz` over HTTPS and extracts it without checking a SHA-256 or signature (`grep -nE 'sha256|shasum' scripts/bootstrap-toolchain.sh` returns nothing). |
| Binary dependency transparency | Partial | `README.md` claims only system lib + SDL3; 24 of 71 macOS `dist/` binaries link non-system dylibs or the UBSan runtime (`A3-SAFE-04`, `A3-PLAT-06`). |
| Third-party notices | Incomplete | Only `games/doom-cplus/NOTICE`; no root `THIRD_PARTY_NOTICES.md`. The showcase contains ports of several upstreams (`buildwithblood.com`, `robzilla1738/Formula-Blood`, `floooh/pacman.c`, `anartz/Blood-Ide` etc.) and links SDL3/OpenSSL/libcurl/miniaudio at build or run time without a consolidated licence inventory. |
| CONTRIBUTING security rule | Yes | "Don't commit secrets or scratch files." (`CONTRIBUTING.md:22`) |

## 2. Findings

### A3-SEC-01 — No vulnerability disclosure policy or security contact
- **Severity:** HIGH
- **Affected files:** repository root (missing `SECURITY.md`), `.github/`
- **Reproduction:** `ls SECURITY.md .github/SECURITY.md 2>&1`
- **Evidence:** both absent. GitHub's "Security" tab has no `SECURITY.md` content. The repository ships 71 prebuilt executables and a release workflow with `contents: write`; there is no stated reporting channel or handling policy.
- **Recommended fix:** Add `SECURITY.md` (or `.github/SECURITY.md`) naming a private reporting channel (GitHub Security Advisories), supported versions (only `v1.0.0`/develop), response expectations, and the handling of the GPL-2.0 subdirectory and third-party binaries.
- **Acceptance criteria:** `SECURITY.md` exists at root or `.github/` and is linked from `README.md`; GitHub shows the policy.
- **Workstream:** security

---

### A3-SEC-02 — No SBOM and an incomplete/misleading licence inventory
- **Severity:** HIGH
- **Affected files:** `LICENSE`, `README.md:379-381`, `CONTRIBUTING.md:3-5`, `games/doom-cplus/LICENSE`, `games/doom-cplus/NOTICE`
- **Reproduction:**
  ```sh
  head -20 games/doom-cplus/LICENSE     # GNU GENERAL PUBLIC LICENSE Version 2
  grep -n 'MIT-licensed' CONTRIBUTING.md
  find . -maxdepth 3 \( -iname 'THIRD_PARTY*' -o -iname '*sbom*' -o -iname '*.spdx*' -o -iname '*.cdx*' \)
  ```
- **Evidence:** `CONTRIBUTING.md:3-5` says "Everything here is MIT-licensed", but `games/doom-cplus` is GPL-2.0 (its README/NOTICE say the port keeps GPL-2.0). Root `README.md` License section lists only MIT. No root third-party notices or SBOM exists. The repo contains or builds against: DOOM shareware `doom1.wad` (id Software shareware, redistributed at `web/wasm/doom1.wad`, 4,196,020 bytes), SDL3 (zlib), OpenSSL (Apache-2.0), zlib, libcurl (curl), miniaudio (public domain/MIT-0), and ports of Blood/other MIT projects with README credits but no consolidated notice file.
- **Recommended fix:** Add `THIRD_PARTY_NOTICES.md` listing every vendored/bundled/ported component with source URL, version/commit, licence, and where it appears; correct `CONTRIBUTING.md` and the README license section to say "MIT unless noted (see THIRD_PARTY_NOTICES.md)"; generate an SBOM (e.g. `syft`/CycloneDX) for source and for released archives in CI.
- **Acceptance criteria:** SBOM artifact attached to each release; `THIRD_PARTY_NOTICES.md` covers every non-MIT component in the tree and anchors `doom1.wad`; README/CONTRIBUTING no longer claim the whole repo is MIT.
- **Workstream:** security / docs

---

### A3-SEC-03 — Release artifacts are stale, not reproducible from `dist/`, unsigned, and downloaded compiler is unverified
- **Severity:** HIGH
- **Affected files:** `README.md:17-41`, `scripts/bootstrap-toolchain.sh`, `.github/workflows/release.yml`, `v1.0.0` assets
- **Reproduction:**
  ```sh
  export GH_TOKEN=$(gh auth token --user haseeb-heaven)
  gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name' | wc -l   # 91
  curl -sL -H "Authorization: token $GH_TOKEN" \
    https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/uq-macos-arm64.tar.gz -o /tmp/uq.tgz
  tar xzf /tmp/uq.tgz -C /tmp && shasum -a 256 /tmp/uq-macos-arm64 apps/uq/dist/uq-macos-arm64
  grep -nE 'sha256|shasum|verify' scripts/bootstrap-toolchain.sh   # no checksum verification
  ```
- **Evidence:** extracted `uq-macos-arm64` hash `df8d3147…` vs committed `dist/` `5457214b…` (353,712 vs 489,056 bytes). README says "Every binary in `<group>/<project>/dist/` is the same build that ships in the release" — false. The release tag's assets were produced from a pre-restructure tree (contains `python-parser`, `red-browser`, 16 demo binaries, and omits ~60 current projects). There is no signature or attestation; `bootstrap-toolchain.sh` extracts an unverified tarball from GitHub releases.
- **Recommended fix:** Rebuild the release from the current commit; publish a `SHA256SUMS.txt` plus a signed attestation (`actions/attest-build-provenance` or `gpg --detach-sign`); compare `dist/`/release hashes in CI; add SHA-256 verification (and a pinned hash) for the compiler tarball in `bootstrap-toolchain.sh`, failing closed if it does not match `c-plus`'s published checksum.
- **Acceptance criteria:** release workflow attaches a provenance attestation and regenerated checksums; `dist/` and release hashes match for every project; `bootstrap-toolchain.sh` aborts on a checksum mismatch.
- **Workstream:** security / release

---

### A3-SEC-04 — CI supply chain is unpinned and does not block on failures
- **Severity:** HIGH
- **Affected files:** `.github/workflows/ci.yml`, `pages.yml`, `release.yml`
- **Reproduction:**
  ```sh
  grep -nE 'uses:|continue-on-error' .github/workflows/*.yml
  ls .github/dependabot.yml .github/workflows/codeql*.yml 2>&1
  ```
- **Evidence:** every action reference is a mutable major tag (`actions/checkout@v4`, `actions/setup-python@v5`, `actions/upload-artifact@v4`, `actions/deploy-pages@v4`), none SHA-pinned; `ci.yml` has `continue-on-error: true` on "Build all projects (release, best effort)" and "Run all tests (best effort)"; no Dependabot configuration; no CodeQL/static analysis; no dependency vulnerability scanning. The C+ compiler repo's own `check_ci_policy.py` explicitly forbids `continue-on-error: true` and mutable action refs; the showcase does the opposite.
- **Recommended fix:** Pin all `uses:` to full SHAs (with Dependabot grouped updates), remove `continue-on-error`, add `permissions` least privilege everywhere (already mostly done), add a CodeQL or equivalent static analysis workflow and secret scanning. Reuse the compiler repo's `check_ci_policy.py` rules if suitable.
- **Acceptance criteria:** no mutable action refs; CI fails on build/test failure; Dependabot + CodeQL enabled; secret scanning configured.
- **Workstream:** security / CI

---

### A3-SEC-05 — No static analysis, fuzzing or sanitizer execution for showcase code
- **Severity:** MEDIUM
- **Affected files:** `.github/workflows/ci.yml`; 50 build scripts using `--no-werror` (`A3-SAFE-02`); no sanitizer build in CI
- **Reproduction:**
  ```sh
  grep -l -- '--no-werror' apps/*/build.sh games/*/build.sh | wc -l   # 50
  grep -rn 'sanitize\|fuzz\|codeql\|clang-tidy\|cppcheck' .github/workflows/ || true
  ```
- **Evidence:** no workflow runs a sanitizer build (`--sanitize=address|undefined`) over the projects, no fuzzer, no static-analysis tool; warnings-as-errors is disabled in 50 scripts. The compiler repo has fail-closed safety gates (spec conformance, ownership suite, ABI gate, fuzz smoke, injected defects) — none is invoked against the showcase sources beyond normal compilation.
- **Recommended fix:** Add a CI job that builds at least the core libraries (uq, csqlite, cleveldb, cplusdb, quantum parsers) with the host-supported sanitizers and runs their tests; add a seed-corpus fuzz job for parsing projects; re-enable warnings-as-errors.
- **Acceptance criteria:** CI runs a sanitizer pass and a fuzz smoke on parser/DB projects; `--no-werror` is gone from release builds.
- **Workstream:** security / CI

---

### A3-SEC-06 — No reproducible-build metadata or toolchain provenance for released binaries
- **Severity:** MEDIUM
- **Affected files:** `scripts/*.sh`, `.github/workflows/release.yml`, `docs/BUILDING.md`
- **Reproduction:** `ls docs/ | grep -i reproduc`; `grep -rn 'TOOLCHAIN\|SOURCE_DATE_EPOCH' .github scripts docs | head`
- **Evidence:** no record of the exact compiler build (git SHA/build id), SDK contents, clang version, or flags per released binary; `c+ --version --format=json` (available in the compiler) is not captured; the C+ compiler repo ships `docs/REPRODUCIBLE_BUILDS.md` and a toolchain record, but the showcase does not. The stale release shows this drift is real (`dist/` ≠ release).
- **Recommended fix:** In the release job, write a `TOOLCHAIN.txt` per platform (compiler version + `--version --format=json` output, clang, OS, source commit) into the archives; document how to rebuild one archive from a clean checkout; attach the record as a release asset.
- **Acceptance criteria:** each release archive contains `TOOLCHAIN.txt`; a documented clean-checkout rebuild reproduces the archive's binary hash or records the known differences.
- **Workstream:** security / release

---

### A3-SEC-07 — No automated secret scanning; manual scan found no live secrets
- **Severity:** LOW
- **Affected files:** `.github/`, repository contents
- **Reproduction:**
  ```sh
  rg -l --hidden -g '!.git' 'BEGIN (RSA|OPENSSH|EC|DSA) PRIVATE KEY|ghp_[A-Za-z0-9]{20,}|AKIA[0-9A-Z]{16}|sk-[A-Za-z0-9]{20,}' .
  ```
- **Evidence:** the only matches are the literal PEM header string (`-----BEGIN OPENSSH PRIVATE KEY-----`) inside `apps/cssh/src/cssh_keys.hp` and `apps/cssh/src/cssh_selftest.hp` (parser code and a test fixture), not key material. No live tokens/keys found. No scanning workflow/config exists.
- **Recommended fix:** Enable GitHub secret scanning + push protection (public repo) and add a gitleaks/trufflehog pre-commit or CI job; keep the cssh header literal allow-listed.
- **Acceptance criteria:** automated secret scan runs in CI and is documented.
- **Workstream:** security

---

### A3-SEC-08 — `README.md` runtime-dependency claim hides third-party binary risk
- **Severity:** LOW
- **Affected files:** `README.md:70-84`
- **Reproduction:** see `A3-PLAT-06` (`otool -L` loop).
- **Evidence:** 24/71 macOS binaries dynamically load Homebrew libraries; 2 load the UBSan runtime; the README says "CLI tools and demos are self-contained and link only the system library". A user trusting that statement will not install the OpenSSL/curl/SDL3 versions the binaries actually need and may get silent library drift.
- **Recommended fix:** Generate and publish the dependency list per binary; prefer static linking or a documented `brew install` list with pinned versions.
- **Acceptance criteria:** documented dependencies match `otool -L` output for every committed binary.
- **Workstream:** security / docs

---

## 3. Comparison with the C+ compiler repository's posture (context, not a showcase finding)

The compiler repo (`haseeb-heaven/c-plus` `9c15a75`) already has: `docs/REPRODUCIBLE_BUILDS.md`, `THIRD_PARTY_NOTICES.md`, a fail-closed safety-gate workflow (`safety-gates.yml`), a scheduled fuzz campaign (`safety-campaign.yml`), a CI-policy check that forbids `continue-on-error` and mutable action refs, ESBMC/Frama-C verification scripts, and release qualification. None of these practices is applied to the showcase repository; adopting them (or linking to them) is the lowest-effort improvement path.

## 4. Verification commands (outputs summarised)

```sh
# 1. release checksums cover all present assets
export GH_TOKEN=$(gh auth token --user haseeb-heaven)
gh release view v1.0.0 -R haseeb-heaven/awesome-c-plus --json assets --jq '.assets[].name' > /tmp/assets.txt
curl -sL -H "Authorization: token $GH_TOKEN" \
  https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v1.0.0/SHA256SUMS.txt -o /tmp/SHA256SUMS.txt
wc -l /tmp/SHA256SUMS.txt    # 88
# every *.tar.gz asset is listed; no checksum entry refers to a missing asset

# 2. non-system linkage
for f in apps/*/dist/*-macos-arm64 games/*/dist/*-macos-arm64; do
  otool -L "$f" | tail -n +2 | grep -vE '^\s*(/usr/lib|/System)' && echo " <- $f"
done

# 3. secret-like pattern scan
rg -l --hidden -g '!.git' 'BEGIN (RSA|OPENSSH|EC|DSA) PRIVATE KEY|ghp_[A-Za-z0-9]{20,}|AKIA[0-9A-Z]{16}|sk-[A-Za-z0-9]{20,}' .
# only apps/cssh/src/cssh_keys.hp and apps/cssh/src/cssh_selftest.hp (literal PEM headers)
```

## Phase 2 fix status (CSH-110)

- **A3-SEC-01 — fixed (policy).** New root [SECURITY.md](../../SECURITY.md) with a private GitHub advisory disclosure channel, scope, response targets, safe-harbour and references to this audit and to `docs/SAFETY_GUARANTEES.md`.
- **A3-SEC-02 (SBOM) — open.** Not in this documentation workstream.
- **A3-SEC-03 (unsigned release / stale assets / dist≠release) — documented / open.** README and `docs/BUILDING.md` now state that release binaries are not signed, that `dist/` and release assets are built separately, and that the README release table is derived from the live asset list. Signing and release regeneration remain a release workstream task.
- **A3-SEC-04 (licence inventory) — partially fixed.** CONTRIBUTING and the README licence section state MIT except `games/doom-cplus` (GPL-2.0); a consolidated THIRD_PARTY_NOTICES file is still open.
- **A3-SEC-05 (`bootstrap-toolchain.sh` checksum) — open.** Scripts are outside this workstream.
- **A3-SEC-06 / A3-SEC-07 (workflow pinning, `continue-on-error`, no fuzzing/SAST) — documented / open.** `docs/BUILDING.md` CI section describes the actual failure semantics; the workflow itself is untouched.

## Phase 3 fix status (workstream A1 — release automation and supply chain)

All evidence below was produced locally on the M2 MacBook Pro (macOS arm64,
C+ 0.4.0-alpha) against `develop` @ `ad7342a`.

| Finding | Status | What changed / evidence |
| --- | --- | --- |
| A3-SEC-02 SBOM | **Fixed (artifact + CI)** | `scripts/generate-sbom.py` discovers all 75 projects and scans each `build.sh`/`build.ps1` and source include for third-party libraries. Outputs `docs/sbom.cdx.json` (CycloneDX 1.5: 75 application components, 7 third-party libraries — SDL3, OpenSSL, zlib, libcurl, miniaudio, stb, SQLite — the DOOM shareware WAD and the C+ toolchain, with dependency graph) and `docs/audit/DEPENDENCY_LICENCE_INVENTORY.md`. `--check` mode is a blocking CI job and `release.yml` regenerates and attaches `sbom.cdx.json`. |
| A3-SEC-02 licence inventory | **Fixed (inventory); root notices open** | Per-project licence is read from `LICENSE` files (`games/doom-cplus` is GPL-2.0-only; all others MIT). Consolidated root `THIRD_PARTY_NOTICES.md` and README/CONTRIBUTING wording remain with the docs owner. |
| A3-SEC-03 unsigned assets / checksum verification | **Partially fixed** | `release.yml` now verifies per-platform and merged checksums (`scripts/verify-checksums.sh`) before upload and runs `actions/attest-build-provenance@v3` (`977bb373…`, pinned) for archives, checksum files, TOOLCHAIN records and the SBOM. GPG/minisign **code signing still requires a signing key and repository secret**, so it is not enabled. |
| A3-SEC-03 unverified compiler download | **Fixed** | `scripts/bootstrap-toolchain.sh` verifies the downloaded (or local) SDK tarball against pinned SHA-256 digests for v0.4.0-alpha and aborts on mismatch. Local run: genuine `macos-arm64` archive verified (`5fda5d6b…`); a tampered 1 KB archive was rejected with exit 1. |
| A3-SEC-04 action pinning | **Verified** | `scripts/check-workflow-policy.py` reports **35/35** `uses:` references pinned to 40-char SHAs across 5 workflows; the one remaining `continue-on-error: true` is the documented README-vs-release advisory and is allowlisted by name. |
| A3-SEC-04 static analysis | **Fixed (supported languages)** | `.github/workflows/codeql.yml` runs CodeQL (pinned `github/codeql-action@v4` SHA) with `security-extended` on `python` and `javascript-typescript`, plus weekly schedule. C+ `.cp/.hp` files are not a CodeQL language, so they remain covered only by compiler diagnostics. |
| A3-SEC-04 vulnerability scanning | **Advisory** | `.github/workflows/supply-chain.yml` runs Trivy filesystem scan (pinned `aquasecurity/trivy-action@v0.36.0` SHA) for CRITICAL/HIGH fixed vulns with `exit-code: 0`; the repository has no lockfiles so the scan is advisory until reviewed. |
| A3-SEC-06 reproducible-build metadata | **Fixed (tooling)** | `scripts/reproducibility-check.sh` rebuilds projects in clean copies with the git commit timestamp as `SOURCE_DATE_EPOCH` and compares against committed `dist/`; local run: `uq`, `cgrep`, `cjq`, `catatui`, `cdu` **5/5 PASS**, byte-identical to `dist/`. `scripts/write-toolchain-record.sh` writes `TOOLCHAIN-<platform>.txt` (commit, `c+ --version --format=json`, clang, host), attached to every release. |
| A3-SEC-07 secret scanning | **Fixed** | `.github/workflows/supply-chain.yml` runs `gitleaks/gitleaks-action@v2` (pinned) with `scripts/gitleaks.toml` (allowlists the cssh PEM header literals, audit pattern examples and one cssh SSH debug capture) and a zero-dependency `scripts/scan-secrets.py`. Local run: 1,626 tracked files scanned, **0 live findings**; gitleaks 8.30.1 reported **no leaks**. |
| A3-SEC-05 sanitizer/fuzz/static analysis of C+ code | **Open** | Unchanged; not a supply-chain workflow item. |

### Actions / repository settings a maintainer must apply

- **Secret scanning + push protection** (GitHub Settings → Code security): enable
  the platform scanners; the CI gitleaks job works without them.
- **CodeQL default setup** should stay **off** (advanced setup is used via
  `.github/workflows/codeql.yml`) to avoid conflicting analyses.
- **Artifact attestations** require no settings on a public repository; verify
  with `gh attestation download` / `gh attestation verify <file> -R haseeb-heaven/awesome-c-plus`
  after the next release. If the organisation disables attestations, the
  release jobs need `attestations: write` re-approved.
- **Code signing / notarisation** still needs a signing certificate or GPG key
  stored as repository secrets, which this workstream intentionally does not
  create.

### Verification commands

```sh
python3 scripts/generate-sbom.py --check        # SBOM + licence inventory fresh
python3 scripts/scan-secrets.py                 # 0 live findings
python3 scripts/check-workflow-policy.py        # 35 pinned refs, policy OK
actionlint -shellcheck= .github/workflows/*.yml # clean
scripts/reproducibility-check.sh                # 5/5 pass
scripts/bootstrap-toolchain.sh --dir /tmp/sdk    # pinned SHA-256 verified
python3 -m unittest tests/release/test_release_archive.py -v   # 5/5 OK
```
