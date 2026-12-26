#!/usr/bin/env bash
# Rebuild the docs/screenshots/chtop images from real chtop output.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHOT="$ROOT/apps/tools/termshot"
[ -x "$SHOT" ] || { echo "build apps/tools/termshot first" >&2; exit 1; }
C="$ROOT/apps/chtop/bin/chtop"
OUT="$ROOT/docs/screenshots/chtop"
mkdir -p "$OUT"

"$C" --snapshot --width 118 --height 30 --limit 24 > /tmp/chtop-main.txt
"$SHOT" "$OUT/chtop-main.png" "chtop — live process monitor: header summary, sortable table, sort by CPU%" < /tmp/chtop-main.txt

"$C" --snapshot --tree --width 118 --height 24 --limit 16 > /tmp/chtop-tree.txt
"$SHOT" "$OUT/chtop-tree.png" "chtop — process tree view (--tree)" < /tmp/chtop-tree.txt

python3 - "$C" "$OUT" "$SHOT" <<'PY'
import subprocess, sys, time
c, out, shot = sys.argv[1], sys.argv[2], sys.argv[3]
script = (
    "import threading, time\n"
    "def spin():\n"
    "    while True: time.sleep(0.01)\n"
    "for i in range(4): threading.Thread(target=spin, daemon=True, name=f'worker-{i}').start()\n"
    "time.sleep(20)\n"
)
p = subprocess.Popen([sys.executable, "-c", script])
time.sleep(0.5)
try:
    txt = subprocess.run([c, "--threads", str(p.pid)], capture_output=True, text=True).stdout
    with open("/tmp/chtop-threads.txt", "w") as f:
        f.write(txt)
    subprocess.run([shot, out + "/chtop-threads.png", "chtop — thread view of a multi-threaded process (--threads PID)"],
                   stdin=open("/tmp/chtop-threads.txt"), check=True)
finally:
    p.kill()
    p.wait()
PY
echo "wrote $OUT/chtop-main.png $OUT/chtop-tree.png $OUT/chtop-threads.png"
