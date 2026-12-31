#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds krep_stack_check and runs it. The check holds a shard (includes/file_defs/ksh/ksh.h) to a stack of parts. It
# reads each push, a push that stopped at any byte, a changed byte, and a part that lies inside another. The compiler is
# CC, or cc where the caller sets none.
#
#     utils/test/includes/file_defs/krep/krep_stack_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/krep_stack"
mkdir -p "$OUT/run"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
KREP="$TOP/includes/file_defs/krep"
KCR="$TOP/includes/codecs/kcr"
# the script would otherwise run a program that an earlier build made under the other name, with or without .exe
rm -f "$OUT/krep_stack_check" "$OUT/krep_stack_check.exe"

"${CC:-cc}" "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -std=c11 -O2 -Wall -Wextra \
    -ffunction-sections -fdata-sections -Wl,--gc-sections "${EXACT_TYPES_FLAGS[@]}" -I "$TOP/includes" \
    -o "$OUT/krep_stack_check" "$HERE/krep_stack_check.c" "$KREP"/krep_{io,sections}.c "$KREP/disk/krep_disk.c" \
    "$TOP/includes/file_defs/ksg/ksg_seal.c" "$PLATFORM_EXPORT/base/whole_file/whole_file.c" \
    "$KCR"/kcr_{bytes,range,context,strip,plane}.c "$KCR/compression_context.c" "$TOP/includes/codecs/tower/tower_host.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" || exit 1
"$OUT/krep_stack_check" "$OUT/run"
