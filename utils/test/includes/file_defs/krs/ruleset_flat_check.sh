#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds the two checks of the rulesets and runs them. ruleset_flat_check reads a .krs, and ruleset_relation_check reads
# the relations between the entries of files. Both go through the code that the device also runs. The .cu files of that
# code compile here as C++ for the processor of the host, and no device takes part.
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
for source in "$TOP"/includes/file_defs/krs/ruleset_flat/{flat,files}.cu "$HERE"/ruleset_{flat,relation}_check.cpp; do
    object="$OUT/$(basename "$source").o"
    # the driver of cc takes C++ too, and so each object comes from one compiler. A call through EMBED_CALL leaves out the
    # members that it does not set, which g++ warns of in C++ alone
    cc -x c++ -std=c++17 -fno-exceptions -fno-rtti "${SYSTEM_WORDS[@]}" -Wno-missing-field-initializers \
        "${EXACT_TYPES_FLAGS[@]}" -I "$TOP" -c -o "$object" "$source" || { echo "  build failed: $source did not compile"; exit 1; }
    OBJECTS+=("$object")
done
for at in 2 3; do
    program="$(basename "${OBJECTS[$at]}" .cpp.o)"
    cc -std=c11 "${SYSTEM_WORDS[@]}" -o "$OUT/$program" "${OBJECTS[$at]}" "${OBJECTS[@]:0:2}" "${SHARED_OBJECTS[@]}" \
        "${EXACT_TYPES_LIBRARIES[@]}" || { echo "  build failed: $program did not link"; exit 1; }
done
"$OUT/ruleset_flat_check" "$OUT/files" || exit 1
# Each ruleset of the tree holds no relation that is a verdict. A ruleset that names a part goes with the .krs of it, and
# the .krs of a part goes with no other
TABLES="$TOP/includes/file_defs/table"
for table in "$TABLES"/*.krs; do
    name="$(basename "$table" .krs)"
    grep -q "^part $name\b" "$TABLES"/*.krs && continue
    files=("$table")
    part="$(sed -n 's/^part \([^ ]*\).*/\1/p' "$table")"
    [ -n "$part" ] && files+=("$TABLES/$part.krs")
    "$OUT/ruleset_relation_check" "$OUT/files" "${files[@]}" > "$OUT/$name.txt" ||
        { echo "  FAILED: $name.krs holds a verdict"; grep '^verdict' "$OUT/$name.txt"; exit 1; }
done
"$OUT/ruleset_relation_check" "$OUT/files"
