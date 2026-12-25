#!/usr/bin/env bash
# Build every <category>/<project>/build.sh in the showcase.
#
# Usage: scripts/build-all.sh [--release|--debug] [project ...]
#
#   --release   Pass --release to each build.sh (default)
#   --debug     Pass --debug to each build.sh
#   project     Optional project names (or category/project) to build
#
# Each build.sh runs from its own folder, is passed the build mode, and must
# honor $CPLUS. Per-project logs are written to build/logs/<project>-build.log.
# A summary table is printed at the end; exit code is non-zero if any failed.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CATEGORIES=(compilers-infra cli-devtools ai-agents apps-desktop games-3d)
MODE="--release"
FILTER=()

usage() {
  sed -n '2,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --release | -r) MODE="--release" ;;
    --debug | -d) MODE="--debug" ;;
    -h | --help)
      usage
      exit 0
      ;;
    -*)
      echo "unknown option: $1" >&2
      exit 2
      ;;
    *) FILTER+=("$1") ;;
  esac
  shift
done

# Resolve the compiler: explicit $CPLUS, then the bootstrap install location,
# then `c+` on PATH (each candidate must actually run).
resolve_cplus() {
  if [ -n "${CPLUS:-}" ]; then
    return 0
  fi
  local sdk="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk}/bin/c+"
  if [ -x "$sdk" ] && "$sdk" --version >/dev/null 2>&1; then
    CPLUS="$sdk"
    return 0
  fi
  local onpath
  onpath="$(command -v c+ 2>/dev/null || true)"
  if [ -n "$onpath" ] && "$onpath" --version >/dev/null 2>&1; then
    CPLUS="$onpath"
    return 0
  fi
  return 1
}
if resolve_cplus; then
  export CPLUS
  PATH="$(dirname "$CPLUS"):$PATH"
  export PATH
else
  echo "warning: no working C+ compiler found (run scripts/bootstrap-toolchain.sh); builds that need it will fail." >&2
fi

matches_filter() {
  local rel="$1"
  local name="${rel##*/}"
  [ "${#FILTER[@]}" -eq 0 ] && return 0
  local want
  for want in "${FILTER[@]}"; do
    if [ "$want" = "$rel" ] || [ "$want" = "$name" ]; then
      return 0
    fi
  done
  return 1
}

projects=()
for cat in "${CATEGORIES[@]}"; do
  for script in "$ROOT/$cat"/*/build.sh; do
    [ -f "$script" ] || continue
    rel="${script#"$ROOT"/}"
    rel="${rel%/build.sh}"
    if matches_filter "$rel"; then
      projects+=("$rel")
    fi
  done
done

if [ "${#projects[@]}" -eq 0 ]; then
  echo "No projects with a build.sh found under: ${CATEGORIES[*]}"
  exit 0
fi

LOG_DIR="$ROOT/build/logs"
mkdir -p "$LOG_DIR"

names=()
statuses=()
times=()
outputs=()
failed=0
total_start=$SECONDS

for rel in "${projects[@]}"; do
  name="${rel##*/}"
  dir="$ROOT/$rel"
  log="$LOG_DIR/$name-build.log"
  start=$SECONDS
  printf '==> building %-40s ' "$rel"
  if (cd "$dir" && bash ./build.sh "$MODE") >"$log" 2>&1; then
    status="ok"
    printf 'ok\n'
  else
    status="FAILED"
    failed=$((failed + 1))
    printf 'FAILED\n'
  fi
  dur=$((SECONDS - start))
  if [ "$status" = "ok" ]; then
    out_path="$(tail -n 1 "$log" 2>/dev/null | tr -d '\r')"
  else
    out_path="-"
  fi
  names+=("$rel")
  statuses+=("$status")
  times+=("${dur}s")
  outputs+=("$out_path")
  if [ "$status" = "FAILED" ]; then
    echo "---- last 15 lines of $log ----"
    tail -n 15 "$log" | sed 's/^/    /'
    echo "----"
  fi
done

total_dur=$((SECONDS - total_start))

echo
echo "Build summary ($MODE)"
printf '%-40s %-7s %6s  %s\n' "PROJECT" "STATUS" "TIME" "OUTPUT"
printf '%-40s %-7s %6s  %s\n' "----------------------------------------" "-------" "------" "------"
for i in "${!names[@]}"; do
  printf '%-40s %-7s %6s  %s\n' "${names[$i]}" "${statuses[$i]}" "${times[$i]}" "${outputs[$i]}"
done
echo
echo "Total: ${#names[@]} project(s), $(( ${#names[@]} - failed )) ok, $failed failed, ${total_dur}s. Logs: build/logs/"

[ "$failed" -eq 0 ]
