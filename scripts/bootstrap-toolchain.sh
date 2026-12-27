#!/usr/bin/env bash
# Download and install the C+ compiler toolchain for this host.
#
# Installs the C+ v0.4.0-alpha release asset matching the host OS/arch into
# $CPLUS_SDK_DIR (default: ~/.capy/work/cplus-sdk-0.4.0) and prints the PATH line.
# Idempotent: re-running when the requested version is already installed is a
# no-op. Pass --force to reinstall.
#
# Usage:
#   scripts/bootstrap-toolchain.sh [--force] [--version <tag>] [--dir <path>]
#
# Environment:
#   CPLUS_SDK_DIR   install directory (default: $HOME/.capy/work/cplus-sdk-0.4.0)
#   CPLUS_VERSION   release tag (default: v0.4.0-alpha)
#   CPLUS_TARBALL   use a local tarball instead of downloading
#
# The download is verified against a pinned SHA-256 (from the c-plus release
# notes) and the script aborts on a mismatch. A version without a pinned hash
# is refused unless CPLUS_ALLOW_UNPINNED=1 is set explicitly.
set -euo pipefail

CPLUS_VERSION="${CPLUS_VERSION:-v0.4.0-alpha}"
CPLUS_REPO="${CPLUS_REPO:-haseeb-heaven/c-plus}"
CPLUS_SDK_DIR="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk-0.4.0}"
FORCE=0

usage() {
  cat <<'EOF'
Usage: scripts/bootstrap-toolchain.sh [options]

Installs the C+ compiler (c+) into $CPLUS_SDK_DIR (default ~/.capy/work/cplus-sdk-0.4.0).

Options:
  --force, -f        Reinstall even when the requested version is present
  --version <tag>    Release tag to install (default: v0.4.0-alpha)
  --dir <path>       Install directory (default: $CPLUS_SDK_DIR or ~/.capy/work/cplus-sdk-0.4.0)
  -h, --help         Show this help

Environment:
  CPLUS_SDK_DIR      Install directory
  CPLUS_VERSION      Release tag
  CPLUS_TARBALL      Path to a local release tarball (skips the download)
EOF
}

print_path_hint() {
  printf '\nAdd C+ to your PATH:\n\n  export PATH="%s/bin:$PATH"\n\n' "$CPLUS_SDK_DIR"
}

detect_platform() {
  case "$(uname -s)" in
    Darwin) printf 'macos\n' ;;
    Linux) printf 'linux\n' ;;
    *) return 1 ;;
  esac
}

detect_arch() {
  case "$(uname -m)" in
    arm64 | aarch64) printf 'arm64\n' ;;
    x86_64 | amd64) printf 'x86_64\n' ;;
    *) return 1 ;;
  esac
}

list_assets() {
  if command -v gh >/dev/null 2>&1; then
    gh release view "$CPLUS_VERSION" -R "$CPLUS_REPO" --json assets \
      --jq '.assets[].name' 2>/dev/null | grep -E '\.(tar\.gz|zip)$' || true
  fi
}

# Pinned SHA-256 digests of the published C+ SDK archives, copied from the
# c-plus release notes for v0.4.0-alpha. Keep in sync when bumping the pin.
pinned_sha256() {
  case "$1:$2:$3" in
    v0.4.0-alpha:linux:x86_64) printf '2fc87b4d370349bad889cf4b89f77f39ab4907988183008b0351cfd5cb84e2c2\n' ;;
    v0.4.0-alpha:linux:arm64) printf '999b2a32339d5e92d06862cd38573d1e73803c711c0ca9856946bb7f1c5d5ad8\n' ;;
    v0.4.0-alpha:macos:arm64) printf '5fda5d6b8630f04b58eea5a807620f2f3550962c3697c8d6cb51706a486b7beb\n' ;;
    v0.4.0-alpha:macos:x86_64) printf '82225dc460d7c124c1b99451b130d40ff3088cfcd97aef0c63a245a6d1ac1f51\n' ;;
    *) return 1 ;;
  esac
}

verify_tarball_checksum() {
  local file="$1" expected actual
  expected="$(pinned_sha256 "$CPLUS_VERSION" "$PLATFORM" "$ARCH" || true)"
  if [ -z "$expected" ]; then
    if [ "${CPLUS_ALLOW_UNPINNED:-0}" = "1" ]; then
      echo "warning: no pinned SHA-256 for $CPLUS_VERSION $PLATFORM-$ARCH; skipping verification (CPLUS_ALLOW_UNPINNED=1)" >&2
      return 0
    fi
    echo "error: no pinned SHA-256 for $ASSET. Refusing to install an unverified toolchain." >&2
    echo "Add the digest to pinned_sha256() in scripts/bootstrap-toolchain.sh, or set CPLUS_ALLOW_UNPINNED=1 to override." >&2
    exit 1
  fi
  if command -v sha256sum >/dev/null 2>&1; then
    actual="$(sha256sum "$file" | awk '{print $1}')"
  elif command -v shasum >/dev/null 2>&1; then
    actual="$(shasum -a 256 "$file" | awk '{print $1}')"
  else
    echo "error: neither sha256sum nor shasum is available to verify $ASSET" >&2
    exit 1
  fi
  if [ "$actual" != "$expected" ]; then
    echo "error: SHA-256 mismatch for $ASSET" >&2
    echo "  expected $expected" >&2
    echo "  got      $actual" >&2
    echo "Refusing to extract a tampered or corrupt toolchain archive." >&2
    exit 1
  fi
  echo "Verified SHA-256 of $ASSET: $actual"
}

fail_missing_asset() {
  local asset="$1"
  {
    echo "error: no release asset named '$asset' in $CPLUS_REPO $CPLUS_VERSION." >&2
    local available
    available="$(list_assets)"
    if [ -n "$available" ]; then
      echo "Assets available in that release:" >&2
      echo "$available" | sed 's/^/  - /' >&2
    fi
    echo "You can also build the compiler from source:" >&2
    echo "  git clone https://github.com/$CPLUS_REPO && see its CONTRIBUTING.md" >&2
    echo "or point CPLUS_TARBALL at a local tarball and re-run." >&2
  } >&2
  exit 1
}

while [ $# -gt 0 ]; do
  case "$1" in
    --force | -f) FORCE=1 ;;
    --version)
      CPLUS_VERSION="${2:?--version requires a tag}"
      shift
      ;;
    --dir)
      CPLUS_SDK_DIR="${2:?--dir requires a path}"
      shift
      ;;
    -h | --help)
      usage
      exit 0
      ;;
    *)
      echo "unknown argument: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
  shift
done

# Idempotency: skip when the requested version is already installed and runs.
if [ "$FORCE" -eq 0 ] && [ -x "$CPLUS_SDK_DIR/bin/c+" ]; then
  installed="$("$CPLUS_SDK_DIR/bin/c+" --version 2>/dev/null | head -n 1 || true)"
  case "$installed" in
    *"${CPLUS_VERSION#v}"*)
      echo "C+ ${CPLUS_VERSION} is already installed at $CPLUS_SDK_DIR ($installed)."
      print_path_hint
      exit 0
      ;;
    *)
      echo "Found C+ at $CPLUS_SDK_DIR (${installed:-unknown version}); reinstalling $CPLUS_VERSION."
      ;;
  esac
fi

PLATFORM="$(detect_platform)" || {
  echo "error: unsupported OS '$(uname -s)'. This script supports macOS and Linux." >&2
  echo "On Windows, download the SDK asset from https://github.com/$CPLUS_REPO/releases and add bin\\ to PATH." >&2
  exit 1
}
ARCH="$(detect_arch)" || {
  echo "error: unsupported CPU architecture '$(uname -m)'." >&2
  exit 1
}
ASSET="cplus-${CPLUS_VERSION}-${PLATFORM}-${ARCH}.tar.gz"

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/cplus-bootstrap.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT
TARBALL="$TMP_DIR/$ASSET"

if [ -n "${CPLUS_TARBALL:-}" ]; then
  echo "Using local tarball: $CPLUS_TARBALL"
  cp "$CPLUS_TARBALL" "$TARBALL"
elif command -v gh >/dev/null 2>&1; then
  echo "Downloading $ASSET from $CPLUS_REPO $CPLUS_VERSION ..."
  if ! gh release download "$CPLUS_VERSION" -R "$CPLUS_REPO" -p "$ASSET" -O "$TARBALL" --clobber 2>/dev/null; then
    rm -f "$TARBALL"
    URL="https://github.com/${CPLUS_REPO}/releases/download/${CPLUS_VERSION}/${ASSET}"
    if ! curl -fsSL "$URL" -o "$TARBALL"; then
      rm -f "$TARBALL"
      fail_missing_asset "$ASSET"
    fi
  fi
else
  URL="https://github.com/${CPLUS_REPO}/releases/download/${CPLUS_VERSION}/${ASSET}"
  echo "Downloading $URL ..."
  if ! curl -fsSL "$URL" -o "$TARBALL"; then
    rm -f "$TARBALL"
    fail_missing_asset "$ASSET"
  fi
fi

verify_tarball_checksum "$TARBALL"

STAGE="$TMP_DIR/stage"
mkdir -p "$STAGE"
echo "Extracting into $CPLUS_SDK_DIR ..."
tar -xzf "$TARBALL" -C "$STAGE"
if [ ! -x "$STAGE/bin/c+" ]; then
  nested="$(find "$STAGE" -maxdepth 4 -type f -name 'c+' -perm -u+x 2>/dev/null | head -n 1)"
  if [ -n "$nested" ]; then
    STAGE="$(cd "$(dirname "$nested")/.." && pwd)"
  else
    echo "error: $ASSET does not contain an executable bin/c+." >&2
    exit 1
  fi
fi

mkdir -p "$CPLUS_SDK_DIR"
cp -R "$STAGE"/. "$CPLUS_SDK_DIR"/

if ! "$CPLUS_SDK_DIR/bin/c+" --version | head -n 1; then
  {
    echo "error: C+ was installed to $CPLUS_SDK_DIR but does not run on this machine." >&2
    if [ "$PLATFORM" = "macos" ]; then
      echo "On macOS the release bundle resolves libLLVM.dylib and libzstd.1.dylib from ../lib; check that lib/ was extracted and is readable." >&2
    else
      echo "Check the missing libraries reported above and install them with your package manager." >&2
    fi
  } >&2
  exit 1
fi
print_path_hint
