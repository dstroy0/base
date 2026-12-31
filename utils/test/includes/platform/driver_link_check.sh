#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds driver_link_check with the two links of a program of Linux, and holds each to what it opens
# (driver_link_check.c). The static link opens no library. The link of a driver (PLATFORM_LINUX_DRIVER_LINK) opens the
# libraries of the system. Where the machine has a GPU, the check moves bytes to it and back.
#
# Linux alone, with the C library that the link names.
#
#     utils/test/includes/platform/driver_link_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../.." && pwd)"
OUT="$TOP/build/driver_link_check"
mkdir -p "$OUT"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
rm -f "$OUT/static" "$OUT/loader"
words=(-std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra
    "${EXACT_TYPES_FLAGS[@]}" "$HERE/driver_link_check.c" "${FILE_DEFS_LINEA[@]}" "${EXACT_TYPES_PLATFORM[@]}"
    "${EXACT_TYPES_CARCER[@]}")
cc -o "$OUT/static" "${words[@]}" "${PLATFORM_LINUX_LINK[@]}" ||
    { echo "  build failed: the static driver_link_check did not compile"; exit 2; }
cc -o "$OUT/loader" "${words[@]}" "${PLATFORM_LINUX_DRIVER_LINK[@]}" ||
    { echo "  build failed: the driver_link_check of the loader did not compile"; exit 2; }
status=0
"$OUT/static" static || status=1
"$OUT/loader" loader || status=1
exit "$status"
