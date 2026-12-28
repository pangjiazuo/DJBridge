#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
LIB="${PSA_SOURCE:-$HOME/.espressif/v6.1.1/esp-idf/components/mbedtls/mbedtls/tf-psa-crypto}"
PSA_BUILD="${PSA_BUILD:-psa14}"
dir="$(mktemp -d)"
trap 'rm -f "$dir/test" "$dir/state"; rmdir "$dir"' EXIT
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I tests/host -I main -I "$LIB/include" -I "$LIB/drivers/builtin/include" -I "$PSA_BUILD/include" main/{mini,session,secure}.c tests/host/test_profile.c "$PSA_BUILD/core/libtfpsacrypto.a" -o "$dir/test"
"$dir/test" save "$dir/state"
if LC_ALL=C grep -Fq 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa' "$dir/state"; then exit 1;fi
"$dir/test" load "$dir/state"
if command -v swiftc >/dev/null && [ "$(uname)" = Darwin ]; then
    ios="../../iOS_PRJ/DJBridge"
    trap 'rm -f "$dir/test" "$dir/state" "$dir/pair-test"; rmdir "$dir"' EXIT
    swiftc "$ios/DJBridge/Channel.swift" "$ios/Tests/PairingCheck.swift" -o "$dir/pair-test"
    "$dir/pair-test" "$dir/test"
fi
