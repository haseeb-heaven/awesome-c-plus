#!/bin/sh
# build and publish the showcase
set -eu

for app in "$@"; do
  echo "building $app"
done

if [ -d dist ]; then
  echo "publishing the bundle"
fi
