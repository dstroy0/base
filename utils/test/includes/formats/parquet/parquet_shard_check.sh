#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds parquet_shard_check and holds the shard of each parquet file that pyarrow writes to the file itself
# (parquet_shard_check.c).
#
#     utils/test/includes/formats/parquet/parquet_shard_check.sh [python]
#
# parquet_shard_files.py writes the files with the pyarrow of [python], python3 where the call names none
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/parquet_shard_check"
PYTHON="${1:-python3}"
rm -rf "$OUT/files"
mkdir -p "$OUT/files"
"$PYTHON" -I "$HERE/parquet_shard_files.py" "$OUT/files" ||
    { echo "  files failed: parquet_shard_files.py wrote no files"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
source "$TOP/utils/test/support/fault_calls.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/parquet_shard_check" "$HERE/parquet_shard_check.c" \
    "$TOP/includes/formats/parquet"/parquet_*.c "$TOP/includes/codecs/snappy/snappy.c" \
    "$TOP"/includes/codecs/zstd/zstd_*.c "$TOP"/deps/export/includes/codecs/zstd/zstd_*.c "$TOP/deps/export/includes/codecs/zip/zip_crc.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" "${FAULT_WORDS[@]}" ||
    { echo "  build failed: parquet_shard_check did not compile"; exit 2; }
names=()
for file in "$OUT/files"/*.parquet; do
    name="$(basename "$file" .parquet)"
    names+=("$name")
done
# the writer notes each page that it refuses, and the walks make many of them
"$OUT/parquet_shard_check" "$OUT/files" "${names[@]}" 2> "$OUT/notes.txt"
