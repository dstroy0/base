#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds fits_read_check and holds the FITS reader to files of known elements (fits_read_check.c).
#
#     utils/test/includes/formats/fits/fits_read_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/fits_read_check"
mkdir -p "$OUT/files"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
source "$TOP/utils/test/support/fault_calls.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/fits_read_check" "$HERE/fits_read_check.c" "$TOP/includes/formats/fits/fits.c" \
    "$TOP/includes/formats/fits/fits_tiles.c" "$TOP/includes/codecs/rice/rice.c" "$TOP/includes/codecs/plio/plio.c" \
    "$TOP/includes/codecs/hcompress/hcompress.c" \
    "$TOP/deps/export/includes/codecs/inflate/inflate_blocks.c" "$TOP/deps/export/includes/codecs/inflate/inflate_huffman.c" \
    "$TOP/deps/export/includes/codecs/zip/zip_crc.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" "${FAULT_WORDS[@]}" ||
    { echo "  build failed: fits_read_check did not compile"; exit 2; }
# the reader notes each file that it refuses, and the walks make many of them
"$OUT/fits_read_check" "$OUT/files" 2> "$OUT/notes.txt"
