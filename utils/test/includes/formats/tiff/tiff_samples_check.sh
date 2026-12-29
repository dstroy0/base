#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds tiff_samples_check and holds the TIFF reader and bridge to files of more than one sample in a pixel
# (tiff_samples_check.c).
#
#     utils/test/includes/formats/tiff/tiff_samples_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/tiff_samples_check"
mkdir -p "$OUT/files"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/tiff_samples_check" "$HERE/tiff_samples_check.c" \
    "$TOP/includes/formats/tiff"/tiff_*.c "$TOP/includes/codecs/ljpeg/ljpeg.c" "$TOP/deps/export/includes/codecs/zip/zip_crc.c" \
    "$TOP/deps/export/includes/codecs/deflate/deflate_zlib.c" "$TOP/deps/export/includes/codecs/deflate/deflate_libdeflate.c" \
    "$TOP/deps/export/includes/codecs/inflate"/inflate_*.c \
    "$TOP"/includes/codecs/zstd/zstd_*.c "$TOP"/deps/export/includes/codecs/zstd/zstd_*.c \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: tiff_samples_check did not compile"; exit 2; }
"$OUT/tiff_samples_check" "$OUT/files"
