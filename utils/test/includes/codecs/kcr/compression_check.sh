#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds compression_check and holds each way to the code of a crystal to one stream (compression_check.c).
#
#     utils/test/includes/codecs/kcr/compression_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/compression_check"
mkdir -p "$OUT"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
source "$TOP/utils/test/support/fault_calls.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -I "$TOP/deps/embedded_types/include" -o "$OUT/compression_check" \
    "$HERE/compression_check.c" "$TOP/includes/codecs/kcr"/{compression_context,kcr_bytes,kcr_context,kcr_plane,kcr_range,kcr_strip}.c "$TOP/includes/codecs/tower/tower_host.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" "${FAULT_WORDS[@]}" ||
    { echo "  build failed: compression_check did not compile"; exit 2; }
status=0
"$OUT/compression_check" || status=1
# one processor, some, and words that are no count of them
for processors in 1 3 200 0 4x 99999999999999999999999999; do
    TESSERA_RUN_PROCESSORS="$processors" "$OUT/compression_check" threads || status=1
done
exit "$status"
