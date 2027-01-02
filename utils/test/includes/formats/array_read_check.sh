#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds array_read_check and holds the readers of NPY, NIfTI and NRRD to the files of other writers
# (array_read_check.c).
#
#     utils/test/includes/formats/array_read_check.sh <python of nibabel>
#
# array_read_files.py writes the files with the numpy, the nibabel and the pynrrd of <python>. The check links none of
# them, and thus its expected elements come from outside the code it tests.
set -u

if [ "$#" -ne 1 ]; then
    echo "usage: array_read_check.sh <python of nibabel>"
    exit 2
fi
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../.." && pwd)"
OUT="$TOP/build/array_read_check"
rm -rf "$OUT"
mkdir -p "$OUT/files"
"$1" -I "$HERE/array_read_files.py" "$OUT/files" || { echo "  files failed: array_read_files.py wrote none"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
source "$TOP/utils/test/support/fault_calls.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/array_read_check" "$HERE/array_read_check.c" \
    "$TOP/includes/formats/npy"/npy_*.c "$TOP/includes/formats/nifti/nifti.c" "$TOP/includes/formats/nrrd"/nrrd_*.c \
    "$TOP/includes/formats/splice/splice.c" "$TOP/includes/codecs/zip"/zip_*.c \
    "$TOP/deps/export/includes/codecs/zip/zip_crc.c" "$TOP/deps/export/includes/codecs/inflate"/inflate_*.c \
    "$TOP/deps/export/includes/codecs/deflate/deflate_zlib.c" "$TOP/deps/export/includes/codecs/deflate/deflate_libdeflate.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" "${FAULT_WORDS[@]}" ||
    { echo "  build failed: array_read_check did not compile"; exit 2; }
words=()
while read -r -a case_words; do
    words+=("${case_words[@]}")
done < "$OUT/files/cases.txt"
# the readers note each file that they refuse, and the check prints its own lines after them
status=0
"$OUT/array_read_check" cases "$OUT/files" "${words[@]}" 2> "$OUT/notes.txt" || status=1
"$OUT/array_read_check" damage "$OUT/files" "${words[@]}" 2>> "$OUT/notes.txt" || status=1
"$OUT/array_read_check" faults "$OUT/files" "${words[@]}" 2>> "$OUT/notes.txt" || status=1
exit "$status"
