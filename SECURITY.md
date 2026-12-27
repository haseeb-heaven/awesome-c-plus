# Security policy

This repository contains the **C+ Apps & Games Showcase** — sample applications
and games written in C+ (v0.4.0-alpha), their tests, benchmarks and prebuilt
binaries. It is a showcase, not a production service, and the C+ toolchain
itself is an experimental alpha.

## Supported versions

Security fixes land on the `develop` branch and, after review, on `main`. The
prebuilt binaries attached to the latest GitHub release are convenience builds;
they are not supported LTS branches. Please test findings against the latest
`develop`.

## Reporting a vulnerability

**Do not open a public issue for a security problem.**

- Use GitHub's private vulnerability reporting: on the repository page open
  **Security → Report a vulnerability** (GitHub private advisory). This is the
  preferred channel.
- Include: the affected project or file, the commit/version, reproduction steps
  or a proof of concept, the impact you observed, and whether you plan to
  publish. Do not include third-party secrets or real user data.

The maintainer aims to acknowledge a report within **5 working days**, provide
an initial assessment within **10 working days**, and coordinate disclosure
with the reporter. Please allow **90 days** before public disclosure, or a
shorter period if a fix is released earlier.

## Scope

In scope:

- The C+ application and game sources under `apps/` and `games/` (memory-safety
  defects reachable from untrusted input, command/argument injection, path
  traversal, unsafe archive/network parsing, authentication or crypto mistakes
  in the servers and clients).
- The repository's build and release tooling (`scripts/`, `.github/workflows/`),
  including supply-chain issues in dependency or toolchain downloads.
- The showcase site and WASM gallery under `web/`.

Out of scope / known limitations (documented, not vulnerabilities by
themselves):

- **The C+ compiler and standard library** — report those upstream at
  [haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus/issues) using
  its own security process. Its documented limits (no general memory safety,
  no borrow checker, trusted C FFI) are covered in
  [docs/SAFETY_GUARANTEES.md](docs/SAFETY_GUARANTEES.md) and in the compiler's
  `LIMITATIONS.md`.
- Release binaries are **not code-signed or notarised**, and macOS may require
  clearing the quarantine bit (documented in `docs/BUILDING.md`).
- Absence of a control that is already recorded as open in
  [docs/audit/SECURITY_AUDIT.md](docs/audit/SECURITY_AUDIT.md) (unsigned release
  binaries, no sanitizer/fuzz harness for C+ sources, advisory-only vulnerability
  scan, no consolidated root third-party notices file). A concrete exploit of
  one of these is still welcome as a report.
- Deliberately malformed input used only to crash a sample CLI tool with no
  impact beyond that process is a bug report, not a security advisory — open a
  normal issue (or a pull request with a test).

## Automated controls

Every push and pull request runs `.github/workflows/supply-chain.yml`:
gitleaks plus an offline scanner (`scripts/scan-secrets.py`) for committed
credentials, an action pinning/hardening policy check, an SBOM and licence
inventory freshness check (`docs/sbom.cdx.json`,
`docs/audit/DEPENDENCY_LICENCE_INVENTORY.md`), and an advisory Trivy
vulnerability scan. CodeQL analyses the Python tooling and JavaScript site.
Release binaries are checksum-verified and carry GitHub build-provenance
attestations. Report a bypass of any of these controls through the private
advisory channel above.

## Safe-harbour

Research conducted in good faith against your own checkout, without privacy
violations, service disruption or data destruction, will not lead to legal
action by the maintainer. Use only test data you own, and do not target third
party systems.

## References

- [docs/audit/SECURITY_AUDIT.md](docs/audit/SECURITY_AUDIT.md) — current
  supply-chain controls and open items.
- [docs/SAFETY_GUARANTEES.md](docs/SAFETY_GUARANTEES.md) — what C+ and this
  showcase do and do not guarantee.
- [docs/BUILDING.md](docs/BUILDING.md) — how release assets are produced and
  verified (`SHA256SUMS.txt`).
