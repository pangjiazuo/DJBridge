#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
for t in mini session routines engine boardlog; do
  cc -std=c11 -I main -Wall -Wextra -Werror -pedantic ${CFLAGS:-} main/mini.c main/session.c main/routines.c "tests/test_$t.c" -o "$dir/test"
  "$dir/test"
done
