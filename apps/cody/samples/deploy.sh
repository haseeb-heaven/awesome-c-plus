#!/usr/bin/env bash
# deploy.sh — build and copy the release binary
set -euo pipefail

for target in macos-arm64 linux-x86_64; do
  echo "building $target"
  case "$target" in
    macos-*) ./build.sh ;;
    *) make release ;;
  esac
done

if [ -z "${DEPLOY_TOKEN:-}" ]; then
  echo "missing DEPLOY_TOKEN" >&2
  exit 1
fi
echo "uploading $(ls dist | wc -l) artifacts"
