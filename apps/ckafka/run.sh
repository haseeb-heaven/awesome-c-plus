#!/usr/bin/env bash
# Run the built ckafka binary (builds it first when missing).
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -x "$DIR/bin/ckafka" ]; then
  bash "$DIR/build.sh" >/dev/null
fi
exec "$DIR/bin/ckafka" "$@"
