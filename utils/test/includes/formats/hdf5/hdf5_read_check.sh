#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds hdf5_read_check and holds the HDF5 reader and bridge to the files of libhdf5 (hdf5_read_check.c).
#
#     utils/test/includes/formats/hdf5/hdf5_read_check.sh <python of h5py>
#
# hdf5_read_files.py writes the files and their samples with the h5py and the hdf5plugin of <python>. The check links
# neither, and thus its expected samples come from outside the code it tests. The reader gives a note for each damaged
# file, and those notes go to notes.txt beside the files.
set -u

if [ "$#" -ne 1 ]; then
    echo "usage: hdf5_read_check.sh <python of h5py>"
    exit 2
fi
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/hdf5_read_check"
rm -rf "$OUT"
mkdir -p "$OUT/files"
"$1" -I "$HERE/hdf5_read_files.py" "$OUT/files" || { echo "  files failed: hdf5_read_files.py wrote none"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
source "$TOP/utils/test/support/fault_calls.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/hdf5_read_check" "$HERE/hdf5_read_check.c" \
    "$TOP/includes/formats/hdf5"/hdf5_*.c "$TOP/includes/formats/splice/splice.c" \
    "$TOP/includes/codecs/blosc/blosc.c" "$TOP/includes/codecs/lz4/lz4.c" \
    "$TOP/deps/export/includes/codecs/zip/zip_crc.c" "$TOP/deps/export/includes/codecs/deflate/deflate_zlib.c" \
    "$TOP/deps/export/includes/codecs/inflate"/inflate_*.c \
    "$TOP"/includes/codecs/zstd/zstd_*.c "$TOP"/deps/export/includes/codecs/zstd/zstd_*.c \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" "${FAULT_WORDS[@]}" ||
    { echo "  build failed: hdf5_read_check did not compile"; exit 2; }
words=()
damaged=()
while read -r name member outcome damage; do
    words+=("$name" "$member" "$outcome")
    [ -z "$damage" ] || damaged+=("$name")
done < "$OUT/files/cases.txt"
status=0
"$OUT/hdf5_read_check" cases "$OUT/files" "${words[@]}" 2> "$OUT/files/notes.txt" || status=1
# the two walks share no file that they write, and so they run at the same time
"$OUT/hdf5_read_check" faults "$OUT/files" "${words[@]}" 2> "$OUT/files/faults.txt" &
faults=$!
"$OUT/hdf5_read_check" damage "$OUT/files" "${damaged[@]}" 2>> "$OUT/files/notes.txt" || status=1
wait "$faults" || status=1
exit "$status"
