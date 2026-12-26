#!/usr/bin/env bash
# Package staged release binaries as .tar.gz archives.
#
# GitHub release assets are plain HTTP downloads: a raw binary always lands
# with mode 0644, so every downloaded program fails with "permission denied"
# until it is chmod +x'd. A .tar.gz stores the Unix mode, so extracting the
# archive gives a ready-to-run executable.
#
# Usage: scripts/package-release.sh <platform-tag>
#
# Reads   staging/<project>-<platform-tag>   (binaries, already verified)
# Writes  archives/<project>-<platform-tag>.tar.gz
#         SHA256SUMS-<platform-tag>.txt      (checksums of the archives)
set -euo pipefail

TAG="${1:?usage: package-release.sh <platform-tag>}"
[ -d staging ] || { echo "package-release: missing staging/" >&2; exit 1; }

shopt -s nullglob
files=(staging/*)
[ "${#files[@]}" -gt 0 ] || { echo "package-release: no binaries in staging/" >&2; exit 1; }

# macOS bsdtar embeds extended attributes as AppleDouble `._<name>` members
# unless told otherwise; COPYFILE_DISABLE=1 also covers GNU tar on macOS.
tar_flags=()
if tar --version 2>/dev/null | grep -q bsdtar; then
  tar_flags=(--no-mac-metadata --no-xattrs)
fi

rm -rf archives
mkdir -p archives
for f in "${files[@]}"; do
  name="$(basename "$f")"
  chmod +x "$f"
  COPYFILE_DISABLE=1 tar "${tar_flags[@]}" -czf "archives/${name}.tar.gz" -C staging "$name"
done

if command -v sha256sum >/dev/null 2>&1; then
  (cd archives && sha256sum ./* > "../SHA256SUMS-${TAG}.txt")
else
  (cd archives && shasum -a 256 ./* > "../SHA256SUMS-${TAG}.txt")
fi
cat "SHA256SUMS-${TAG}.txt"
