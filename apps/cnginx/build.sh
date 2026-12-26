#!/usr/bin/env bash
# Build cnginx with the C+ compiler (c+ v0.4.0-alpha, macOS / Linux).
# Requires OpenSSL 3 headers/libs and zlib (both present on macOS via Homebrew,
# on Linux via libssl-dev + zlib1g-dev).
set -euo pipefail
cd "$(dirname "$0")"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

SSL_FLAGS=()
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists openssl 2>/dev/null; then
  SSL_CFLAGS="$(pkg-config --cflags openssl)"
  SSL_LIBS="$(pkg-config --libs openssl)"
  # shellcheck disable=SC2206
  SSL_FLAGS=($SSL_CFLAGS $SSL_LIBS)
else
  for p in /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3 /opt/homebrew/opt/openssl /usr/local/opt/openssl /usr; do
    if [ -f "$p/include/openssl/ssl.h" ]; then
      SSL_FLAGS=(-I "$p/include")
      LIBDIR="$p/lib"
      [ -d "$LIBDIR" ] || LIBDIR="$p/lib64"
      [ -d "$LIBDIR" ] && SSL_FLAGS+=(-L "$LIBDIR")
      SSL_FLAGS+=(-l ssl -l crypto)
      break
    fi
  done
fi
if [ ${#SSL_FLAGS[@]} -eq 0 ]; then
  echo "error: OpenSSL 3 headers not found (install openssl@3 or libssl-dev)" >&2
  exit 1
fi

mkdir -p bin
"$CPLUS" src/cnginx.cp --release --default --no-werror --sanitize=none "${SSL_FLAGS[@]}" -l z -o bin/cnginx
echo "built bin/cnginx"

mkdir -p dist
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64) cp bin/cnginx dist/cnginx-macos-arm64; echo "built dist/cnginx-macos-arm64" ;;
  Darwin-x86_64) cp bin/cnginx dist/cnginx-macos-x86_64; echo "built dist/cnginx-macos-x86_64" ;;
  Linux-x86_64) cp bin/cnginx dist/cnginx-linux-x86_64; echo "built dist/cnginx-linux-x86_64" ;;
  Linux-aarch64) cp bin/cnginx dist/cnginx-linux-aarch64; echo "built dist/cnginx-linux-aarch64" ;;
esac
