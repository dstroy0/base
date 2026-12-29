#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds snappy_check and holds snappy_compress to the streams of the Snappy in pyarrow, and each stream's parse to its
# replay (snappy_check.c).
#
#     utils/test/includes/codecs/snappy/snappy_check.sh [python]
#
# snappy_vectors.py writes the expected streams with the pyarrow of [python], python3 where none is given. The check
# links no Snappy, and so its expected streams come from outside the code it tests. The text input is the source of the
# code under test.
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
OUT="$TOP/build/snappy_check"
PYTHON="${1:-python3}"
rm -rf "$OUT/vectors"
mkdir -p "$OUT/vectors"
"$PYTHON" -I "$HERE/snappy_vectors.py" "$OUT/vectors" "$TOP/includes/codecs/snappy/snappy.c" ||
    { echo "  vectors failed: snappy_vectors.py wrote no streams"; exit 2; }
source "$TOP/utils/tools/toolchain_where.sh"
source "$TOP/includes/build_sources.sh"
cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra \
    "${EXACT_TYPES_FLAGS[@]}" -o "$OUT/snappy_check" "$HERE/snappy_check.c" "$TOP/includes/codecs/snappy/snappy.c" \
    "${EXACT_TYPES_PLATFORM_PROGRAM[@]}" ||
    { echo "  build failed: snappy_check did not compile"; exit 2; }
"$OUT/snappy_check" "$OUT/vectors"
