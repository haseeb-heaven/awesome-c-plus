#!/usr/bin/env bash
# Build ccurl (HTTP/1.1 client library + CLI) with the C+ compiler.
#
# Requires: C+ 0.4.0-alpha (or newer) on PATH / in $CPLUS, OpenSSL headers +
# libraries, zlib headers + library. On macOS with Homebrew:
#   brew install openssl@3 (or openssl) zlib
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

# ---- dependency flags (OpenSSL + zlib) ----
SSL_CFLAGS=""
SSL_LIBS="-lssl -lcrypto"
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists openssl 2>/dev/null; then
  SSL_CFLAGS="$(pkg-config --cflags openssl)"
  SSL_LIBS="$(pkg-config --libs openssl)"
else
  for prefix in /opt/homebrew/opt/openssl@3 /opt/homebrew/opt/openssl /usr/local/opt/openssl@3 /usr/local/opt/openssl /usr; do
    if [ -f "$prefix/include/openssl/ssl.h" ]; then
      SSL_CFLAGS="-I$prefix/include"
      SSL_LIBS="-L$prefix/lib -lssl -lcrypto"
      break
    fi
  done
fi

SRC="$PROJECT_DIR/src"
mkdir -p "$PROJECT_DIR/bin"

# shellcheck disable=SC2086
"$CPLUS" build "$SRC/ccurl.cp" "$SRC/ccurl_lib.cp" $MODE --no-werror --sanitize=none \
  -I "$SRC" $SSL_CFLAGS $SSL_LIBS -lz -o "$PROJECT_DIR/bin/ccurl"
echo "built bin/ccurl"

# shellcheck disable=SC2086
"$CPLUS" build "$SRC/libclient.cp" "$SRC/ccurl_lib.cp" $MODE --no-werror --sanitize=none \
  -I "$SRC" $SSL_CFLAGS $SSL_LIBS -lz -o "$PROJECT_DIR/bin/ccurl-libclient"
echo "built bin/ccurl-libclient"

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  [ "$OS" = "darwin" ] && OS="macos"
  ARCH="$(uname -m)"
  case "$ARCH" in
    arm64|aarch64) ARCH="arm64" ;;
    x86_64|amd64) ARCH="x86_64" ;;
  esac
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/ccurl" "$PROJECT_DIR/dist/ccurl-${OS}-${ARCH}"
  echo "copied dist/ccurl-${OS}-${ARCH}"
fi
echo "bin/ccurl"
