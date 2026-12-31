#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds pdf_page_check and holds the pages that base draws to those of pdfium (pdf_page_check.c).
#
#     utils/test/includes/formats/pdf/pdf_page_check.sh <python of pypdfium2>
#
# pdf_page_files.py writes the files with the pikepdf, the reportlab and the fonttools of <python>, and draws them with
# its pypdfium2. The check links none of them, and thus its expected pages come from outside the code it tests.
set -u

if [ "$#" -ne 1 ]; then
    echo "usage: pdf_page_check.sh <python of pypdfium2>"
    exit 2
fi
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/pdf_page_check"
rm -rf "$OUT"
mkdir -p "$OUT/files"
"$1" -I "$HERE/pdf_page_files.py" "$OUT/files" || { echo "  files failed: pdf_page_files.py wrote none"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
# The files of the font and of the text hold calls that no page makes, into files that the link leaves out. A build with
# no LTO keeps each of those calls, and so the linker drops the sections that nothing reaches
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    -ffunction-sections -Wl,--gc-sections \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/pdf_page_check" "$HERE/pdf_page_check.c" \
    "$TOP/includes/formats/pdf"/pdf_*.c "$TOP/deps/export/includes/formats/jpeg/jpeg.c" \
    "$TOP/deps/export/includes/graphics/font/font.c" "$TOP/deps/export/includes/graphics/font/font_outline.c" \
    "$TOP/deps/export/includes/text/text.c" "$TOP/deps/export/includes/text/utf8"/*.c \
    "$TOP/deps/export/includes/base/arith/arith.c" "$TOP/deps/export/includes/codecs/inflate"/inflate_*.c \
    "$TOP/deps/export/includes/codecs/zip/zip_crc.c" "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: pdf_page_check did not compile"; exit 2; }
words=()
damaged=()
while read -r name width height damage; do
    words+=("$name" "$width" "$height")
    [ -z "$damage" ] || damaged+=("$name" "$width" "$height")
done < "$OUT/files/cases.txt"
status=0
"$OUT/pdf_page_check" cases "$OUT/files" "${words[@]}" || status=1
"$OUT/pdf_page_check" damage "$OUT/files" "${damaged[@]}" || status=1
exit "$status"
