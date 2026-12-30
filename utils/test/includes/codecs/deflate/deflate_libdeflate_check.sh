#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds deflate_libdeflate_check and holds deflate_libdeflate_encode to the streams of libdeflate 1.0 to 1.8 and
# 1.19 to 1.26 (deflate_libdeflate_check.c).
#
#     utils/test/includes/codecs/deflate/deflate_libdeflate_check.sh <release>=<libdeflate.so> ... [-- python]
#
# deflate_libdeflate_vectors.py writes the expected streams with each libdeflate that the call names, as 1.8=<path>.
# A library exports no release, and so the call names it. The check links no libdeflate, and so its expected streams
# come from outside the code it tests. The text input is the source of the writer under test.
set -u

if [ "$#" -lt 1 ]; then
    echo "usage: deflate_libdeflate_check.sh <release>=<libdeflate.so> ... [-- python]"
    exit 2
fi
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/deflate_libdeflate_check"
PYTHON=python3
libraries=()
while [ "$#" -gt 0 ]; do
    if [ "$1" = "--" ]; then
        PYTHON="${2:-python3}"
        break
    fi
    libraries+=("$1")
    shift
done
rm -rf "$OUT/vectors"
mkdir -p "$OUT/vectors"
"$PYTHON" -I "$HERE/deflate_libdeflate_vectors.py" "$OUT/vectors" \
    "$TOP/deps/export/includes/codecs/deflate/deflate_libdeflate.c" "${libraries[@]}" ||
    { echo "  vectors failed: deflate_libdeflate_vectors.py wrote no streams"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
# A binary of another host in the folder would run in place of the new one, and so the build removes both names first
rm -f "$OUT/deflate_libdeflate_check" "$OUT/deflate_libdeflate_check.exe"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/deflate_libdeflate_check" "$HERE/deflate_libdeflate_check.c" \
    "$TOP/deps/export/includes/codecs/deflate/deflate_libdeflate.c" "$TOP/deps/export/includes/codecs/zip/zip_crc.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: deflate_libdeflate_check did not compile"; exit 2; }
inputs=()
index=0
while [ -f "$OUT/vectors/in_$index" ]; do
    inputs+=("$OUT/vectors/in_$index")
    index=$((index + 1))
done
"$OUT/deflate_libdeflate_check" "$OUT/vectors/streams.bin" "${inputs[@]}"
