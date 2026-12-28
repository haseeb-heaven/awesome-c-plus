#!/usr/bin/env bash
# Build cplus-browser (C+ port of Falco) — macOS / Linux.
#
# Streams land as src/<module>/*.cp directories.  This script discovers them,
# compiles every module source it finds and passes -D FC_HAVE_<MODULE> (and
# -D FC_SELFTEST_<MODULE> when the module exposes fc_<module>_selftest), so
# the CLI compiles as the Wave 0 stub before the modules exist and as the full
# Wave 1 renderer once they land.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h|--help)
      echo "usage: build.sh [--release|--debug]"
      exit 0
      ;;
  esac
done

SRC_DIR="$PROJECT_DIR/src"
MODULES=(base cli dom html css style layout paint fonts canvas png svg image net)

SOURCES=("$SRC_DIR/main.cp")
DEFINES=()

have_mod=0
for mod in "${MODULES[@]}"; do
  dir="$SRC_DIR/$mod"
  [ -d "$dir" ] || continue
  shopt -s nullglob
  files=("$dir"/*.cp)
  shopt -u nullglob
  [ "${#files[@]}" -gt 0 ] || continue
  SOURCES+=("${files[@]}")
  upper="$(echo "$mod" | tr '[:lower:]' '[:upper:]')"
  DEFINES+=("-D" "FC_HAVE_${upper}")
  if grep -rEq "fc_${mod}_selftest[[:space:]]*\(" "$dir" --include='*.cp'; then
    DEFINES+=("-D" "FC_SELFTEST_${upper}")
  fi
done

has_module() {
  local m="$1" d
  for d in "${DEFINES[@]}"; do
    [ "$d" = "FC_HAVE_$m" ] && return 0
  done
  return 1
}

# The render pipeline needs HTML/DOM/CSS/style/layout/paint/canvas/PNG + net.
PIPELINE_OK=1
for need in DOM HTML CSS STYLE LAYOUT PAINT CANVAS PNG NET; do
  if ! has_module "$need"; then
    PIPELINE_OK=0
  fi
done
if [ "$PIPELINE_OK" = "1" ]; then
  DEFINES+=("-D" "FC_PIPELINE")
fi

# Optional C shims (e.g. CoreText font lookup, SDL3) when present.
shopt -s nullglob
shims=("$PROJECT_DIR"/shims/*.c)
shopt -u nullglob
if [ "${#shims[@]}" -gt 0 ]; then
  SOURCES+=("${shims[@]}")
fi

# System libraries for the modules that need them.
LDFLAGS=()
BREW_PREFIX="$(brew --prefix 2>/dev/null || true)"
if has_module NET || has_module PNG; then
  if [ -n "$BREW_PREFIX" ]; then
    [ -d "$BREW_PREFIX/opt/openssl@3/lib" ] && LDFLAGS+=("-L$BREW_PREFIX/opt/openssl@3/lib")
    [ -d "$BREW_PREFIX/opt/openssl@3/include" ] && LDFLAGS+=("-I$BREW_PREFIX/opt/openssl@3/include")
    [ -d "$BREW_PREFIX/opt/brotli/lib" ] && LDFLAGS+=("-L$BREW_PREFIX/opt/brotli/lib")
    [ -d "$BREW_PREFIX/opt/brotli/include" ] && LDFLAGS+=("-I$BREW_PREFIX/opt/brotli/include")
    [ -d "$BREW_PREFIX/opt/zlib/lib" ] && LDFLAGS+=("-L$BREW_PREFIX/opt/zlib/lib")
    [ -d "$BREW_PREFIX/opt/zlib/include" ] && LDFLAGS+=("-I$BREW_PREFIX/opt/zlib/include")
  fi
  LDFLAGS+=("-lz")
fi
if has_module NET; then
  LDFLAGS+=("-lssl" "-lcrypto" "-lbrotlidec" "-lbrotlicommon")
fi
if has_module FONTS; then
  LDFLAGS+=("-lm")
  if [ "$(uname -s)" = "Darwin" ]; then
    LDFLAGS+=("-framework" "CoreText" "-framework" "CoreFoundation")
  fi
fi

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" "$MODE" --no-werror --sanitize=none -I "$PROJECT_DIR/src/include" \
  "${DEFINES[@]}" "${LDFLAGS[@]}" "${SOURCES[@]}" -o "$PROJECT_DIR/bin/cplus-browser"
echo "built bin/cplus-browser"

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  [ "$OS" = "darwin" ] && OS="macos"
  ARCH="$(uname -m)"
  case "$ARCH" in
    arm64|aarch64) ARCH="arm64" ;;
    x86_64|amd64) ARCH="x86_64" ;;
  esac
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/cplus-browser" "$PROJECT_DIR/dist/cplus-browser-${OS}-${ARCH}"
  echo "copied dist/cplus-browser-${OS}-${ARCH}"
fi
echo "bin/cplus-browser"
