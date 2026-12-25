#!/usr/bin/env bash
# Rebuild docs/screenshots/celf from real celf sessions.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
C="$ROOT/apps/celf/bin/celf"
[ -x "$C" ] || bash "$ROOT/apps/celf/build.sh" >/dev/null
OUT="$ROOT/docs/screenshots/celf"
mkdir -p "$OUT"
FX="$ROOT/tests/celf/fixtures/uq-linux-x86_64"
W="$ROOT/.celf-shot"
rm -rf "$W"
mkdir -p "$W"

{
  echo "\$ celf --version"
  "$C" --version
  echo
  echo "\$ celf info tests/celf/fixtures/uq-linux-x86_64"
  "$C" info "$FX"
  echo
  echo "\$ celf header tests/celf/fixtures/uq-linux-x86_64 | head -8"
  "$C" header "$FX" | head -8
  echo
  echo "\$ celf sections tests/celf/fixtures/uq-linux-x86_64 | sed -n '5,12p'"
  "$C" sections "$FX" | sed -n '5,12p'
  echo
  echo "\$ celf symbols tests/celf/fixtures/uq-linux-x86_64 --dyn | grep -E ' (printf|main)\$'"
  "$C" symbols "$FX" --dyn | grep -E ' (printf|main)$' | head -4
  echo
  echo "\$ celf notes tests/celf/fixtures/uq-linux-x86_64 | head -6"
  "$C" notes "$FX" | head -6
  echo
  echo "\$ celf lookup tests/celf/fixtures/uq-linux-x86_64 main"
  "$C" lookup "$FX" main
  echo
  echo "\$ celf check tests/celf/fixtures/uq-linux-x86_64"
  "$C" check "$FX"
} > /tmp/celf_shot1.txt 2>&1
"$SHOT" "$OUT/session.png" "celf — ELF64 reader and inspection utilities on a real Linux CI-built ELF" < /tmp/celf_shot1.txt

{
  echo "\$ celf write exec --arch x86_64 --message 'hello from celf' -o hello"
  "$C" write exec --arch x86_64 --message "hello from celf" -o "$W/hello"
  echo "\$ celf check hello"
  "$C" check "$W/hello"
  echo "\$ celf dump hello --section .text --length 33"
  "$C" dump "$W/hello" --section .text --length 33
  echo "\$ celf segments hello"
  "$C" segments "$W/hello"
  echo "\$ celf write obj --arch aarch64 -o arm.o"
  "$C" write obj --arch aarch64 -o "$W/arm.o"
  echo "\$ celf relocs arm.o"
  "$C" relocs "$W/arm.o"
  echo "\$ celf patch hello --entry 0x401234 -o patched && celf header patched | grep Entry"
  "$C" patch "$W/hello" --entry 0x401234 -o "$W/patched" >/dev/null
  "$C" header "$W/patched" | grep "Entry point"
  echo "\$ celf --selftest"
  "$C" --selftest
} > /tmp/celf_shot2.txt 2>&1
"$SHOT" "$OUT/write.png" "celf — write and patch ELF64 executables, objects and relocations" < /tmp/celf_shot2.txt
rm -rf "$W"
echo "wrote $OUT/session.png $OUT/write.png"
