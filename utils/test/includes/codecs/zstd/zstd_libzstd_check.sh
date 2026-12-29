#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds zstd_libzstd_check and holds zstd_libzstd_encode to the frames of libzstd 1.4.5 and 1.5.2 to 1.5.7
# (zstd_libzstd_check.c).
#
#     utils/test/includes/codecs/zstd/zstd_libzstd_check.sh <libzstd.so | compression.zstd> [python]
#
# zstd_libzstd_vectors.py writes the expected frames with the libzstd at <libzstd.so>, 1.4.5 or a release from 1.5.2
# to 1.5.7.
# With compression.zstd it writes them with the libzstd of [python], python3 where the call names none. The check
# links no libzstd, and so its expected frames come from outside the code it tests. The text input is the source of the
# writer under test.
set -u

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: zstd_libzstd_check.sh <libzstd.so | compression.zstd> [python]"
    exit 2
fi
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/zstd_libzstd_check"
PYTHON="${2:-python3}"
rm -rf "$OUT/vectors"
mkdir -p "$OUT/vectors"
"$PYTHON" -I "$HERE/zstd_libzstd_vectors.py" "$OUT/vectors" "$1" "$TOP/includes/codecs/zstd/zstd_libzstd.c" ||
    { echo "  vectors failed: zstd_libzstd_vectors.py wrote no frames"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
# A binary of another host in the folder would run in place of the new one, and so the build removes both names first
rm -f "$OUT/zstd_libzstd_check" "$OUT/zstd_libzstd_check.exe"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/zstd_libzstd_check" "$HERE/zstd_libzstd_check.c" \
    "$TOP"/includes/codecs/zstd/zstd_*.c "$TOP"/deps/export/includes/codecs/zstd/zstd_*.c "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: zstd_libzstd_check did not compile"; exit 2; }
inputs=()
index=0
while [ -f "$OUT/vectors/in_$index" ]; do
    inputs+=("$OUT/vectors/in_$index")
    index=$((index + 1))
done
"$OUT/zstd_libzstd_check" "$OUT/vectors/frames.bin" "${inputs[@]}"
