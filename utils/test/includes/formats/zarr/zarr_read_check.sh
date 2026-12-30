#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds zarr_read_check and holds the reader of a zarr store to samples that the check makes. A store whose claimed
# sizes no buffer holds must give an error (zarr_read_check.c).
#
#     utils/test/includes/formats/zarr/zarr_read_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/zarr_read_check"
mkdir -p "$OUT"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/zarr_read_check" "$HERE/zarr_read_check.c" \
    "$TOP/includes/formats/zarr/zarr_read.c" "$TOP/includes/formats/zarr/zarr_chunks.c" \
    "$TOP"/includes/codecs/zstd/zstd_*.c "$TOP"/deps/export/includes/codecs/zstd/zstd_*.c \
    "$TOP/deps/export/includes/codecs/zip/zip_crc.c" "$TOP/includes/codecs/blosc/blosc.c" \
    "$TOP/deps/export/includes/codecs/deflate/deflate_zlib.c" "$TOP/deps/export/includes/codecs/inflate"/inflate_*.c \
    "$TOP/includes/codecs/lz4/lz4.c" "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: zarr_read_check did not compile"; exit 2; }
"$OUT/zarr_read_check"
