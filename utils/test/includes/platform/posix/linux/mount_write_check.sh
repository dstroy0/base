#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds mount_write_check and holds its folder to a plain folder of the disk (mount_write_check.py). It needs Linux with /dev/fuse and
# fusermount3. A machine without one of them has nothing to check, and the script says so. The compiler is CC, or cc
# where the caller sets none.
#
#     utils/test/includes/platform/posix/linux/mount_write_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../../.." && pwd)"
OUT="$TOP/build/mount_write_check"
if [ "$(uname -s)" != Linux ] || [ ! -r /dev/fuse ] || ! command -v fusermount3 > /dev/null; then
    echo "  mount_write_check: no FUSE on this machine, and nothing to check"
    exit 0
fi
mkdir -p "$OUT"
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
"${CC:-cc}" "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]}" -std=c11 -O2 -Wall -Wextra -ffunction-sections -fdata-sections \
    -Wl,--gc-sections "${EXACT_TYPES_FLAGS[@]}" -I "$TOP/includes" -o "$OUT/mount_write_check" "$HERE/mount_write_check.c" \
    "${PLATFORM_MOUNT[@]}" "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" || exit 1
python3 -I "$HERE/mount_write_check.py" "$OUT/mount_write_check" "$OUT/work"
