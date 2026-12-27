#!/usr/bin/env bash
# Rebuild a project from source in an isolated clean copy and compare the
# resulting binary with the committed dist/ release artifact (or with a second
# rebuild). Uses the git commit timestamp as SOURCE_DATE_EPOCH so builds are
# reproducible across machines.
#
# Usage:
#   scripts/reproducibility-check.sh [--platform <tag>] [--all] [--repeat] [project ...]
#
# Options:
#   --platform <tag>  macos-arm64 (default on Darwin) or linux-x86_64 (default on Linux)
#   --all             check every project that has a committed dist/<project>-<tag>
#   --repeat          rebuild twice and compare the two rebuilds (works without dist/)
#   --keep            keep the temporary build directories for inspection
#
# Default projects (no names, no --all): uq cgrep cjq catatui cdu.
# Exits non-zero when a rebuild differs from dist/ or fails to build.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64) DEFAULT_PLATFORM="macos-arm64" ;;
  Linux-x86_64) DEFAULT_PLATFORM="linux-x86_64" ;;
  *) DEFAULT_PLATFORM="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)" ;;
esac

PLATFORM="$DEFAULT_PLATFORM"
ALL=0
REPEAT=0
KEEP=0
PROJECTS=()

while [ $# -gt 0 ]; do
  case "$1" in
    --platform) PLATFORM="${2:?--platform needs a tag}"; shift ;;
    --all) ALL=1 ;;
    --repeat) REPEAT=1 ;;
    --keep) KEEP=1 ;;
    -h | --help) sed -n '2,20p' "${BASH_SOURCE[0]}"; exit 0 ;;
    -*) echo "unknown option: $1" >&2; exit 2 ;;
    *) PROJECTS+=("$1") ;;
  esac
  shift
done

if [ -n "${CPLUS:-}" ] && [ -x "$CPLUS" ]; then
  CPLUS_BIN="$CPLUS"
elif [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
  CPLUS_BIN="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
elif command -v c+ >/dev/null 2>&1; then
  CPLUS_BIN="$(command -v c+)"
else
  echo "error: C+ compiler not found (set CPLUS or run scripts/bootstrap-toolchain.sh)" >&2
  exit 1
fi
export CPLUS="$CPLUS_BIN" CPLUS_BIN

if command -v sha256sum >/dev/null 2>&1; then
  sha_file() { sha256sum "$1" | awk '{print $1}'; }
else
  sha_file() { shasum -a 256 "$1" | awk '{print $1}'; }
fi

find_project_dir() {
  local name="$1" g
  for g in apps games; do
    if [ -f "$ROOT/$g/$name/build.sh" ]; then
      echo "$ROOT/$g/$name"
      return 0
    fi
  done
  return 1
}

if [ "${#PROJECTS[@]}" -eq 0 ]; then
  if [ "$ALL" -eq 1 ]; then
    for d in "$ROOT"/apps/* "$ROOT"/games/*; do
      [ -f "$d/build.sh" ] || continue
      name="$(basename "$d")"
      [ "$name" = "demos" ] && continue
      [ "$name" = "tools" ] && continue
      [ "$name" = "common" ] && continue
      if [ "$REPEAT" -eq 1 ] || [ -f "$d/dist/${name}-${PLATFORM}" ]; then
        PROJECTS+=("$name")
      fi
    done
  else
    PROJECTS=(uq cgrep cjq catatui cdu)
  fi
fi

export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct)}"

TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/cplus-repro.XXXXXX")"
if [ "$KEEP" -eq 0 ]; then
  trap 'rm -rf "$TMP_BASE"' EXIT
else
  echo "temporary builds kept in $TMP_BASE"
fi

# Build one project in a clean copy; prints the path of the built binary.
build_copy() {
  local src_dir="$1" dest_root="$2" name="$3" is_game="$4"
  mkdir -p "$dest_root/$(basename "$(dirname "$src_dir")")"
  local dest="$dest_root/$(basename "$(dirname "$src_dir")")/$name"
  cp -R "$src_dir" "$dest"
  rm -rf "$dest/bin" "$dest/dist" "$dest/build"
  if [ "$is_game" = "1" ] && [ -d "$ROOT/games/common" ]; then
    cp -R "$ROOT/games/common" "$dest_root/games/common"
  fi
  if ! (cd "$dest" && bash ./build.sh) >"$dest_root/build.log" 2>&1; then
    tail -n 12 "$dest_root/build.log" >&2
    return 1
  fi
  local bin="$dest/bin/$name"
  if [ ! -f "$bin" ]; then
    bin="$(find "$dest/bin" -maxdepth 1 -type f -perm -u+x ! -name '*.o' ! -name '*.wasm' 2>/dev/null | head -n 1)"
  fi
  [ -n "$bin" ] && [ -f "$bin" ] || return 1
  echo "$bin"
}

pass=0; diff=0; fail=0; skip=0
printf '%-16s %-8s %s\n' PROJECT RESULT DETAIL
for name in "${PROJECTS[@]}"; do
  src="$(find_project_dir "$name" || true)"
  if [ -z "$src" ]; then
    printf '%-16s %-8s %s\n' "$name" "FAIL" "project not found"
    fail=$((fail + 1))
    continue
  fi
  group="$(basename "$(dirname "$src")")"
  is_game=0
  [ "$group" = "games" ] && is_game=1
  distbin="$src/dist/${name}-${PLATFORM}"

  a_root="$TMP_BASE/a-$name"
  mkdir -p "$a_root"
  a_bin="$(build_copy "$src" "$a_root" "$name" "$is_game" || true)"
  if [ -z "$a_bin" ] || [ ! -f "$a_bin" ]; then
    printf '%-16s %-8s %s\n' "$name" "FAIL" "clean rebuild failed (see log above)"
    fail=$((fail + 1))
    continue
  fi
  a_hash="$(sha_file "$a_bin")"

  if [ "$REPEAT" -eq 1 ]; then
    b_root="$TMP_BASE/b-$name"
    mkdir -p "$b_root"
    b_bin="$(build_copy "$src" "$b_root" "$name" "$is_game" || true)"
    if [ -z "$b_bin" ] || [ ! -f "$b_bin" ]; then
      printf '%-16s %-8s %s\n' "$name" "FAIL" "second rebuild failed"
      fail=$((fail + 1))
      continue
    fi
    b_hash="$(sha_file "$b_bin")"
    if [ "$a_hash" = "$b_hash" ]; then
      printf '%-16s %-8s %s\n' "$name" "PASS" "two clean rebuilds identical (${a_hash:0:12})"
      pass=$((pass + 1))
    else
      printf '%-16s %-8s %s\n' "$name" "DIFF" "rebuild ${a_hash:0:12} != ${b_hash:0:12}"
      diff=$((diff + 1))
    fi
    continue
  fi

  if [ ! -f "$distbin" ]; then
    printf '%-16s %-8s %s\n' "$name" "SKIP" "no committed dist/${name}-${PLATFORM}"
    skip=$((skip + 1))
    continue
  fi
  dist_hash="$(sha_file "$distbin")"
  if [ "$a_hash" = "$dist_hash" ]; then
    printf '%-16s %-8s %s\n' "$name" "PASS" "rebuild matches dist (${a_hash:0:12})"
    pass=$((pass + 1))
  else
    printf '%-16s %-8s %s\n' "$name" "DIFF" "rebuild ${a_hash:0:12} != dist ${dist_hash:0:12}"
    diff=$((diff + 1))
  fi
done

echo
echo "reproducibility check ($PLATFORM, SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH): $pass pass, $diff diff, $fail fail, $skip skip"
[ "$diff" -eq 0 ] && [ "$fail" -eq 0 ]
