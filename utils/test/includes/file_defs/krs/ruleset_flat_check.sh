#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds ruleset_flat_check and runs it. The check reads a .krs through the code that the device also runs. The .cu files
# of that code compile here as C++ for the processor of the host, and no device takes part.
#
#     utils/test/includes/file_defs/krs/ruleset_flat_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../.." && pwd)"
QRY_TOP="$TOP"
source "$TOP/includes/file_defs/qry/qry_run.sh"
OUT="$TOP/build/ruleset_flat_check"
mkdir -p "$OUT/files"

SYSTEM_WORDS=("${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra)
WORDS=(cc -std=c11 "${SYSTEM_WORDS[@]}" "${EXACT_TYPES_FLAGS[@]}")
shared_objects_built WORDS "${FILE_DEFS_FORMATS[@]}" "${FILE_DEFS_LINEA[@]}" \
    "${EXACT_TYPES_PLATFORM[@]}" "${EXACT_TYPES_CARCER[@]}" || exit 1

OBJECTS=()
for source in "$HERE/ruleset_flat_check.cpp" "$TOP"/includes/file_defs/krs/ruleset_flat/{flat,files}.cu; do
    object="$OUT/$(basename "$source").o"
    # the driver of cc takes C++ too, and so each object comes from one compiler. A call through EMBED_CALL leaves out the
    # members that it does not set, which g++ warns of in C++ alone
    cc -x c++ -std=c++17 -fno-exceptions -fno-rtti "${SYSTEM_WORDS[@]}" -Wno-missing-field-initializers \
        "${EXACT_TYPES_FLAGS[@]}" -I "$TOP" -c -o "$object" "$source" || { echo "  build failed: $source did not compile"; exit 1; }
    OBJECTS+=("$object")
done
cc -std=c11 "${SYSTEM_WORDS[@]}" -o "$OUT/ruleset_flat_check" "${OBJECTS[@]}" "${SHARED_OBJECTS[@]}" \
    "${EXACT_TYPES_LIBRARIES[@]}" || { echo "  build failed: ruleset_flat_check did not link"; exit 1; }
"$OUT/ruleset_flat_check" "$OUT/files"
