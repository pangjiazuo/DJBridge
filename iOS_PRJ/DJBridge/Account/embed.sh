#!/bin/bash
set -e
# Use an ad-hoc identity for Python modules in unsigned builds.
export EXPANDED_CODE_SIGN_IDENTITY="${EXPANDED_CODE_SIGN_IDENTITY:--}"
cd "$PROJECT_DIR"
source "$PROJECT_DIR/Python.xcframework/build/utils.sh"
echo "bc9f39700897cbd1fd5da2c2a5f8c31064cf5a0ac116556aaa2acfcf82b4a415  Account/cloud.py" | shasum -a 256 -c -
install_stdlib Python.xcframework
stdlib="$CODESIGNING_FOLDER_PATH/python/lib/python3.13"
# Exclude CPython test fixtures, including sample certificates, and desktop tools.
: "${CODESIGNING_FOLDER_PATH:?missing app bundle path}"
rm -rf "$stdlib"/{test,idlelib,tkinter,turtledemo,ensurepip}
for path in "$stdlib"/lib-dynload/*.so; do
 case "${path##*/}" in
    _hashlib.*|_sha1.*|_sha2.*|_uuid.*|_json.*|_opcode.*|_struct.*|binascii.*|math.*|_bisect.*|_random.*|_heapq.*|unicodedata.*|zlib.*|_blake2.*|_sha3.*|_md5.*|_datetime.*|_contextvars.*) install_dylib Python.xcframework python/lib/python3.13/lib-dynload/ "$path";;
    *) /bin/rm "$path";;
 esac
done
cp Account/{cloud,aiohttp,flow}.py Account/LICENSE.upstream "$stdlib/"
