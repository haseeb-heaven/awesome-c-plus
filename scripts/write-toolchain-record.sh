#!/usr/bin/env bash
# Write a TOOLCHAIN.txt record describing how a release binary was built.
#
# Usage:
#   scripts/write-toolchain-record.sh [output-file] [platform-tag]
#
# Records the source commit, pinned C+ version and `c+ --version --format=json`,
# host OS/arch, clang version, SOURCE_DATE_EPOCH and the build timestamp. Attached
# to every GitHub release alongside the archives so a build can be reproduced.
set -euo pipefail

OUT="${1:-TOOLCHAIN.txt}"
PLATFORM_TAG="${2:-$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CPLUS_BIN="${CPLUS:-${CPLUS_BIN:-}}"

if [ -z "$CPLUS_BIN" ] && [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
  CPLUS_BIN="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
fi
if [ -z "$CPLUS_BIN" ]; then
  CPLUS_BIN="$(command -v c+ || true)"
fi

commit="$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)"
ref="$(git -C "$ROOT" describe --always --tags --dirty 2>/dev/null || echo unknown)"
epoch="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || date +%s)}"
clang_version="$(clang --version 2>/dev/null | head -n 1 || echo 'clang not found')"
cplus_version="unknown"
cplus_json="unavailable"
if [ -n "$CPLUS_BIN" ] && [ -x "$CPLUS_BIN" ]; then
  cplus_version="$("$CPLUS_BIN" --version 2>/dev/null | head -n 1 || echo unknown)"
  cplus_json="$("$CPLUS_BIN" --version --format=json 2>/dev/null | head -n 1 || echo unavailable)"
fi

{
  echo "# TOOLCHAIN record — C+ Apps & Games Showcase"
  echo "platform: ${PLATFORM_TAG}"
  echo "source_commit: ${commit}"
  echo "source_describe: ${ref}"
  echo "source_date_epoch: ${epoch}"
  echo "recorded_at_utc: $(date -u -r "$epoch" +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "host_os: $(uname -s)"
  echo "host_arch: $(uname -m)"
  echo "host_kernel: $(uname -r)"
  echo "host_os_release: $(uname -sr)"
  echo "clang: ${clang_version}"
  echo "cplus_version: ${cplus_version}"
  echo "cplus_version_json: ${cplus_json}"
  echo "cplus_pin: $(sed -n 's/^CPLUS_VERSION="\${CPLUS_VERSION:-\([^"}]*\)}"/\1/p' "$ROOT/scripts/bootstrap-toolchain.sh" | head -1)"
  echo "build_flags: release builds use --release --sanitize=none (see each project build.sh)"
  echo "reproduce: git checkout ${commit} && scripts/bootstrap-toolchain.sh && scripts/reproducibility-check.sh --all"
} > "$OUT"

echo "wrote $OUT"
