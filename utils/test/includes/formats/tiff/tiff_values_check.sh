#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds tiff_values_check and holds the TIFF reader and bridge to the TIFFs and samples of tifffile
# (tiff_values_check.c).
#
#     utils/test/includes/formats/tiff/tiff_values_check.sh <python of tifffile>
#
# tiff_values_files.py writes the files and their samples with the tifffile of <python>. The check links neither, and
# so its expected samples come from outside the code it tests.
set -u

if [ "$#" -ne 1 ]; then
    echo "usage: tiff_values_check.sh <python of tifffile>"
    exit 2
fi
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/tiff_values_check"
rm -rf "$OUT"
mkdir -p "$OUT/files"
"$1" -I "$HERE/tiff_values_files.py" "$OUT/files" || { echo "  files failed: tiff_values_files.py wrote none"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/tiff_values_check" "$HERE/tiff_values_check.c" \
    "$TOP/includes/formats/tiff"/tiff_*.c "$TOP/includes/codecs/ljpeg/ljpeg.c" "$TOP/deps/export/includes/codecs/zip/zip_crc.c" \
    "$TOP/deps/export/includes/codecs/deflate/deflate_zlib.c" "$TOP/deps/export/includes/codecs/deflate/deflate_libdeflate.c" \
    "$TOP/deps/export/includes/codecs/inflate"/inflate_*.c \
    "$TOP"/includes/codecs/zstd/zstd_*.c "$TOP"/deps/export/includes/codecs/zstd/zstd_*.c \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: tiff_values_check did not compile"; exit 2; }
mapfile -t names < "$OUT/files/values.txt"
"$OUT/tiff_values_check" "$OUT/files" "${names[@]}"
