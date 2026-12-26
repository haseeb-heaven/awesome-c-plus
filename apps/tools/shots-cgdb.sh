#!/usr/bin/env bash
# Rebuild the docs screenshots for cgdb from real `cgdb --dump-ui` frames.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
CGDB="$ROOT/apps/cgdb/bin/cgdb"
PY="$ROOT/apps/tools/ansi2png.py"
OUT="$ROOT/docs/screenshots/cgdb"
W="${TMPDIR:-/tmp}/cgdb-shots"
rm -rf "$W"; mkdir -p "$W" "$OUT"

if [ ! -x "$CGDB" ]; then
  "$ROOT/apps/cgdb/build.sh" >/dev/null
fi

cat > "$W/fixture.c" <<'EOF'
#include <stdio.h>
#include <string.h>

struct point { int x; int y; };

int add(int a, int b) {
    int s = a + b;
    return s;
}

int main(void) {
    struct point p = { 3, 4 };
    char name[32] = "cgdb";
    int total = add(p.x, p.y);
    for (int i = 0; i < 3; i++) {
        total = add(total, i);
    }
    printf("%s: %d\n", name, total);
    return 0;
}
EOF
cc -g -O0 -o "$W/fixture" "$W/fixture.c"

shot() {
  local name="$1" pane="$2" title="$3"; shift 3
  "$CGDB" --dump-ui --size 100x28 --ui-pane "$pane" "$@" "$W/fixture" > "$W/$name.ansi"
  python3 "$PY" --ansi "$W/$name.ansi" --title "$title" --cols 100 --rows 28 \
    --size 12 --out "$OUT/$name.png"
}

shot tui-local locals "cgdb — source window, breakpoint marker and the locals pane" \
  -ex 'break add' -ex run -ex locals
shot tui-registers registers "cgdb — registers pane while stopped in add()" \
  -ex 'break add' -ex run
shot tui-stack stack "cgdb — call stack pane" \
  -ex 'break add' -ex run -ex backtrace
shot tui-memory memory "cgdb — memory pane: memory &p 64" \
  -ex 'break main' -ex run -ex 'memory &p 64'
shot tui-disasm disassembly "cgdb — disassembly pane for add()" \
  -ex 'break add' -ex run -ex 'disassemble add'
shot tui-breakpoints breakpoints "cgdb — breakpoints pane after setting two breakpoints" \
  -ex 'break add' -ex 'break fixture.c:19' -ex 'breakpoints'
