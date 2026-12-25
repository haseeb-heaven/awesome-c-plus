#!/usr/bin/env bash
# Rebuild the docs/screenshots/ctmux images from a real ctmux session.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHOT="$ROOT/apps/tools/termshot"
[ -x "$SHOT" ] || { echo "build apps/tools/termshot first" >&2; exit 1; }
C="$ROOT/apps/ctmux/bin/ctmux"
OUT="$ROOT/docs/screenshots/ctmux"
mkdir -p "$OUT"
W="$(mktemp -d "${TMPDIR:-/tmp}/ctmux-shot-XXXXXX")"
export CTMUX_TMPDIR="$W/sock" CTMUX_SHELL=/bin/sh
mkdir -p "$CTMUX_TMPDIR"
cleanup() { "$C" kill-server >/dev/null 2>&1 || true; rm -rf "$W"; }
trap cleanup EXIT

# --- two-panes.png: a session with a vertical split, output in both panes ---
"$C" new-session -d -s demo >/dev/null
"$C" send-keys -t demo "echo 'ctmux — terminal multiplexer in Modern C+'" Enter >/dev/null
"$C" send-keys -t demo "ls -1 apps | head -8" Enter >/dev/null
sleep 0.5
"$C" split-window -t demo -v >/dev/null
"$C" send-keys -t demo "uname -sm" Enter >/dev/null
"$C" send-keys -t demo "echo; seq 1 6" Enter >/dev/null
sleep 0.5
"$C" capture-screen -t demo --width 100 --height 24 > "$W/two-panes.txt"
"$SHOT" "$OUT/two-panes.png" "ctmux — two panes (prefix % split), status bar with window list and clock" < "$W/two-panes.txt"

# --- copy-mode.png: scrollback search inside an attached client's copy mode ---
"$C" send-keys -t demo "seq 1 120" Enter >/dev/null
sleep 0.6
python3 - "$C" "$W/copy-mode.txt" <<'PY'
import os, pty, sys, time, fcntl, termios, struct, select, subprocess
c, outfile = sys.argv[1], sys.argv[2]
pid, fd = pty.fork()
if pid == 0:
    os.execv(c, [c, "attach", "-t", "demo"])
fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
def drain(sec):
    end = time.time() + sec
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                if not os.read(fd, 65536):
                    break
            except OSError:
                break
# wait until the server reports the client attached
for _ in range(60):
    out = subprocess.run([c, "ls"], capture_output=True, text=True).stdout
    if "attached=1" in out:
        break
    time.sleep(0.1)
drain(0.3)
os.write(fd, b"\x02[")
drain(0.3)
os.write(fd, b"/97\r")
drain(0.5)
# capture the composited frame while the client is still attached (copy mode is live)
frame = subprocess.run([c, "capture-screen", "-t", "demo", "--width", "100", "--height", "24"],
                       capture_output=True, text=True).stdout
with open(outfile, "w") as f:
    f.write(frame)
try:
    os.kill(pid, 9)
    os.waitpid(pid, 0)
except OSError:
    pass
PY
"$SHOT" "$OUT/copy-mode.png" "ctmux — copy mode: scrollback search (/97) with the matched line selected" < "$W/copy-mode.txt"
echo "wrote $OUT/two-panes.png $OUT/copy-mode.png"
