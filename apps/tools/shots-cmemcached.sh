#!/usr/bin/env bash
# Rebuild the docs screenshots for cmemcached from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
BIN="$ROOT/apps/cmemcached/bin/cmemcached"
[ -x "$BIN" ] || (cd "$ROOT/apps/cmemcached" && ./build.sh >/dev/null)
OUT="$ROOT/docs/screenshots/cmemcached"
mkdir -p "$OUT"
PORT=11212

"$BIN" -p $PORT -m 64 > /tmp/cmemcached-shot.log 2>&1 &
SPID=$!
trap 'kill $SPID 2>/dev/null || true' EXIT
sleep 0.3

{
  echo "\$ cmemcached -p $PORT -m 64 &"
  cat /tmp/cmemcached-shot.log
  python3 - "$PORT" <<'PY'
import socket, sys, time
port = int(sys.argv[1])

def talk(payload, wait=0.3):
    s = socket.create_connection(("127.0.0.1", port))
    s.settimeout(0.2)
    s.sendall(payload)
    out = b""
    t0 = time.time()
    while time.time() - t0 < wait:
        try:
            chunk = s.recv(65536)
            if not chunk:
                break
            out += chunk
        except socket.timeout:
            break
    s.close()
    return out.decode(errors="replace")

def show(command, payload, wait=0.3):
    print()
    print("$ " + command)
    sys.stdout.write(talk(payload, wait))
    sys.stdout.flush()

show("printf 'set greeting 0 0 5\\r\\nhello\\r\\nget greeting\\r\\n' | nc 127.0.0.1 %d" % port,
     b"set greeting 0 0 5\r\nhello\r\nget greeting\r\n")
show("printf 'add greeting 0 0 2\\r\\nno\\r\\nappend greeting 0 0 6\\r\\n world\\r\\nget greeting\\r\\n' | nc 127.0.0.1 %d" % port,
     b"add greeting 0 0 2\r\nno\r\nappend greeting 0 0 6\r\n world\r\nget greeting\r\n")
show("printf 'set hits 0 0 1\\r\\n0\\r\\nincr hits 41\\r\\ngets hits\\r\\n' | nc 127.0.0.1 %d" % port,
     b"set hits 0 0 1\r\n0\r\nincr hits 41\r\ngets hits\r\n")
print()
print("$ printf 'set ttlcheck 0 2 4\\r\\ntemp\\r\\nget ttlcheck\\r\\n' | nc 127.0.0.1 %d" % port)
sys.stdout.write(talk(b"set ttlcheck 0 2 4\r\ntemp\r\nget ttlcheck\r\n"))
sys.stdout.flush()
print("$ sleep 2.2 && printf 'get ttlcheck\\r\\n' | nc 127.0.0.1 %d" % port)
time.sleep(2.2)
sys.stdout.write(talk(b"get ttlcheck\r\n"))
sys.stdout.flush()
print()
print("$ printf 'stats\\r\\nquit\\r\\n' | nc 127.0.0.1 %d" % port)
sys.stdout.write(talk(b"stats\r\nquit\r\n"))
sys.stdout.flush()
PY
  echo
  echo "\$ cmemcached --selftest | tail -3"
  "$BIN" --selftest | tail -3
} > /tmp/cmemcached_shot1.txt 2>&1
fold -w 148 /tmp/cmemcached_shot1.txt > /tmp/cmemcached_shot1f.txt
"$SHOT" "$OUT/cmemcached-session.png" "cmemcached — memcached text protocol session: storage, retrieval, incr, cas, expiry and stats" < /tmp/cmemcached_shot1f.txt

{
  echo "\$ python3 benchmarks/cmemcached/bench.py --requests 5000 --sequential 500"
  (cd "$ROOT" && python3 benchmarks/cmemcached/bench.py --requests 5000 --sequential 500)
} > /tmp/cmemcached_shot2.txt 2>&1
fold -w 148 /tmp/cmemcached_shot2.txt > /tmp/cmemcached_shot2f.txt
"$SHOT" "$OUT/cmemcached-benchmark.png" "cmemcached — pipelined throughput, latency and memory vs a Python socket baseline" < /tmp/cmemcached_shot2f.txt

kill $SPID 2>/dev/null || true
trap - EXIT
echo "wrote $OUT/cmemcached-session.png $OUT/cmemcached-benchmark.png"
