# Phase 1 Audit — index

**Synthesis of all four workstreams (A1–A4):** [`MASTER_AUDIT.md`](MASTER_AUDIT.md) (P0–P3 register) and [`IMPLEMENTATION_ROADMAP.md`](IMPLEMENTATION_ROADMAP.md) (phased tasks and release gates). The pages below are the per-workstream evidence.

# Phase 1 Audit A3 — documentation, safety, platform, security, ecosystem

Snapshot: `haseeb-heaven/awesome-c-plus` at `331799e` (develop, 2026-12-26), toolchain `c+ 0.3.3-alpha`; compiler reference `haseeb-heaven/c-plus` at `9c15a75` (`v0.4.0-alpha` docs). No application source was modified.

| Deliverable | Contents |
| --- | --- |
| [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md) | What C+ 0.3.3-alpha statically and dynamically guards, explicit remaining UB/limits from compiler docs, local probe evidence, and how the showcase build flags weaken those guarantees (findings `A3-SAFE-01..07`). |
| [PLATFORM_SUPPORT_MATRIX.md](PLATFORM_SUPPORT_MATRIX.md) | Per-project macOS arm64 / Linux / Windows / WASM matrix for all 74 projects plus release-asset reality and findings `A3-PLAT-01..08`. |
| [DOCUMENTATION_FACTS.md](DOCUMENTATION_FACTS.md) | Every false/misleading statement found in root README, `docs/*.md`, overviews and project READMEs (findings `A3-DOC-01..13`) and the claims verified true. |
| [SECURITY_AUDIT.md](SECURITY_AUDIT.md) | Existing and missing supply-chain controls (SECURITY.md, SBOM, licences, scanning, fuzzing, signing, reproducible builds) with findings `A3-SEC-01..08`. |
| [ECOSYSTEM_GAP_ANALYSIS.md](ECOSYSTEM_GAP_ANALYSIS.md) | Existing C+ ecosystem capability inventory and only the genuinely missing candidates (LSP, package manager/manifest/lockfile, profiler, formatter integration, shared-library guide, plugin contract, scaffolding, docs generator). |

## Top findings

| ID | Severity | Summary |
| --- | --- | --- |
| A3-SAFE-01 / A3-DOC-03 | HIGH | Showcase docs call C+ "the memory-safe… language" while the compiler docs say it is experimental alpha and "not memory-safe in every situation". |
| A3-SAFE-02 | HIGH | 50 of 74 project build scripts pass `--no-werror`; none uses `--strict`. |
| A3-PLAT-01 / A3-DOC-01 | HIGH | The download table lists 5 release assets that do not exist, states 18 macOS / 12 Linux binaries, and the v1.0.0 release is from an obsolete tree (17 project macOS + 11 Linux archives, plus 16 demo assets). |
| A3-PLAT-02 / A3-DOC-02 | HIGH | "Every project has release build, tests, benchmarks, screenshots" is false: `snake`, `maze-3d`, `retro-maze-3d` lack tests/benchmarks/screenshots/dist/build.ps1; `cedit` lacks benchmarks; `pacman` lacks build.ps1. |
| A3-DOC-05 / A3-SEC-03 | HIGH/MEDIUM | `dist/` binary ≠ release asset (hash mismatch), release assets are unsigned, and `bootstrap-toolchain.sh` does not verify the compiler tarball checksum. |
| A3-SEC-01 / A3-SEC-02 / A3-SEC-04 | HIGH | No SECURITY.md, no SBOM, no consolidated third-party licences (doom-cplus is GPL-2.0 vs "Everything here is MIT-licensed"), unpinned CI actions, `continue-on-error` hides build/test failures. |
| A3-ECO-01 / A3-ECO-02 | HIGH (gap) | No official C+ language server and no package manager/manifest/lockfile exist yet. |

Severity scale: **HIGH** = a reader would rely on a materially false or unsafe claim / missing critical control; **MEDIUM** = misleading or weakened safeguard with limited practical impact; **LOW** = minor inaccuracy; **INFO** = observation/decision.

## Phase 2 remediation (CSH-110)

User-facing docs were rewritten to match reality; the audit files above remain as the Phase 1 snapshot.

| Finding | Status | Where fixed |
| --- | --- | --- |
| A3-SAFE-01 / A3-DOC-03 (unqualified "memory-safe") | fixed | `README.md` tagline, Safety guarantees section; `docs/BUILDING.md`; new user-facing `docs/SAFETY_GUARANTEES.md` |
| A3-SAFE-02 (51 `--no-werror`, 0 `--strict`) | documented | counts in `docs/SAFETY_GUARANTEES.md` and generated `docs/PLATFORM_SUPPORT_MATRIX.md`; build scripts not changed |
| A3-SAFE-03 (ObjC shims) | documented | `docs/SAFETY_GUARANTEES.md`, root README Safety section |
| A3-SAFE-04 (UBSan dylib in two dist binaries) | documented | runtime dependency table in `README.md` and `docs/PLATFORM_SUPPORT_MATRIX.md` |
| A3-DOC-01 (dead release links) | fixed | README release table now generated from `gh release view` asset names; 0 dead links |
| A3-DOC-02 (every project has…) | fixed | README states the four exceptions accurately |
| A3-DOC-04 (project count) | fixed | 75 consistently (68 apps + 7 games) |
| A3-DOC-05 (dist = release) | fixed | claim removed; docs state the two builds are separate |
| A3-DOC-06 (runtime dependencies) | fixed | per-dependency table in README + generated matrix |
| A3-DOC-07 (Windows/Linux notes) | fixed | `docs/BUILDING.md` platform notes derived from the generated matrix |
| A3-DOC-08 (broken images) | fixed | `apps/cduck/README.md`, `apps/cgimp/README.md` paths |
| A3-DOC-09 (overview test counts) | fixed | `docs/overviews/compilers-infra.md`, `docs/overviews/ai-agents.md` |
| A3-DOC-10 (CONTRIBUTING counts/licence) | fixed | 75 projects, GPL-2.0 exception for `games/doom-cplus` |
| A3-DOC-11 (stale ROADMAP) | fixed | historical banner added to `docs/ROADMAP.md` |
| A3-DOC-12 (build-script contract) | documented | `docs/BUILDING.md` states the actual flag/CPLUS/debug behaviour |
| A3-DOC-13 (CI semantics) | documented | `docs/BUILDING.md` CI section states blocking vs `continue-on-error` steps |
| A3-PLAT-01..08 | documented | generated `docs/PLATFORM_SUPPORT_MATRIX.md` (75 projects, flags, deps, WASM) |
| A3-SEC-01..08, A3-ECO-01..02 | open | security/supply-chain and ecosystem workstreams |

## Decision D1 — migration to C+ 0.4.0-alpha (CSH-113)

Haseeb approved migrating the showcase from 0.3.3-alpha to 0.4.0-alpha on
2026-12-26. The shared pin, CI workflows, build/test scripts, docs and the
first cut of per-project source fixes landed through the migration lead
(CSH-113); the remaining per-app compiler errors are being fixed in the four
batch threads (CSH-114 to CSH-117). The new failure matrix, error classes and
remediation patterns live in [../MIGRATION_0.4.0.md](../MIGRATION_0.4.0.md).
The audit files above stay as the Phase 1 0.3.3-alpha snapshot.
