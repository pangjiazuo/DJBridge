#!/bin/bash
# Fetch the same BeeWare runtime used for the iOS build.
set -euo pipefail
cd "$(dirname "$0")"
if [ -e Python.xcframework ]; then
    echo 'Python.xcframework 已存在，未覆盖。'
    exit 0
fi
tmp="$(mktemp -d .python-build.XXXXXXXX)"
trap 'rm -rf "$tmp"' EXIT
url=https://github.com/beeware/Python-Apple-support/releases/download/3.13-b20/Python-3.13-iOS-support.b20.tar.gz
curl -fLsS --retry 3 "$url" -o "$tmp/python.tar.gz"
echo "817b564fc4cc89be39ae1b165c8e1840efcbbfa3dfdd4e66dc2937319ce229a5  $tmp/python.tar.gz" | shasum -a 256 -c -
tar -xzf "$tmp/python.tar.gz" -C "$tmp" Python.xcframework
mv "$tmp/Python.xcframework" .
