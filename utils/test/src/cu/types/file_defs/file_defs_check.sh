#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# Builds the checks of the k-file formats and of the run, and runs them in one query run. No check needs a device.
#
#   - `kqr_check` holds the reader and the writer of the .kqr, on a record that it writes and on the one of sm_86.
#   - `who_check` holds a who to what the who table gives.
#   - `qry_rows_check`, `qry_files_check`, `qry_named_check` and `qry_settled_check` hold what a run gives its members.
#   - `kfile_lines_check` holds the lines of a k-file, in the run and after it.
#   - `krf_check` and `ksc_check` hold the readers and the writers of the .krf and the .ksc.
#   - `qry_dropped_check` holds a run that drops a record, on a writer of its own.
#
#     utils/test/src/cu/types/file_defs/file_defs_check.sh
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../../../../../.." && pwd)"
QRY_TOP="$TOP"
source "$TOP/includes/file_defs/qry/qry_run.sh"
OUT="$TOP/build/file_defs_check"
TABLES="$TOP/includes/file_defs/table"
mkdir -p "$OUT"

WORDS=(cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -Wall -Wextra
    "${EXACT_TYPES_FLAGS[@]}")
# what every check links: the formats, the readers and writers under check, MMgr's line, the platform and the carcer
shared_objects_built WORDS "${FILE_DEFS_FORMATS[@]}" "$TOP/includes/file_defs/kfile_lines/kfile_lines.c" \
    "$TOP"/includes/file_defs/{ksc/ksc,krf/krf}.c "$TOP"/includes/file_defs/kqr/kqr_record/*.c \
    "${FILE_DEFS_LINEA[@]}" "${EXACT_TYPES_PLATFORM[@]}" "${EXACT_TYPES_CARCER[@]}" || exit 1
LINKED=("${SHARED_OBJECTS[@]}")
CHECKS=(kqr/kqr_check who/who_check qry/qry_rows_check qry/qry_files_check qry/qry_named_check qry/qry_settled_check
    kfile_lines/kfile_lines_check krf/krf_check ksc/ksc_check)
SOURCES=("${CHECKS[@]/#/$HERE/}")
shared_objects_built WORDS "${SOURCES[@]/%/.c}" || exit 1
at=0
for check in "${CHECKS[@]}"; do
    cc -std=c11 "${FILE_DEFS_LTO_CC[@]}" "${PLATFORM_LINUX_WORDS[@]+"${PLATFORM_LINUX_WORDS[@]}"}" -O2 -o "$OUT/${check#*/}" \
        "${SHARED_OBJECTS[$at]}" "${LINKED[@]}" "${EXACT_TYPES_LIBRARIES[@]}" > "$OUT/${check#*/}.log" 2>&1 &
    at=$((at + 1))
done
wait
for check in "${CHECKS[@]}"; do
    [ -f "$OUT/${check#*/}" ] || [ -f "$OUT/${check#*/}.exe" ] ||
        { echo "  build failed: ${check#*/} did not link"; tail -20 "$OUT/${check#*/}.log"; exit 1; }
done

qry_writer_built "$OUT"
# the checks run in a run of their own, which ends with the subshell. Its writer writes the records and their files
(
    unset QRY
    run_started "$OUT/runs"
    "$OUT/kqr_check" "$OUT" "$TABLES/sm_86.kqr" &&
        "$OUT/who_check" "$OUT" &&
        "$OUT/qry_rows_check" &&
        "$OUT/qry_files_check" "$OUT" &&
        "$OUT/qry_named_check" &&
        "$OUT/qry_settled_check" &&
        "$OUT/kfile_lines_check" "$OUT" &&
        "$OUT/krf_check" "$OUT" &&
        "$OUT/ksc_check" "$OUT" "$TABLES/sm_86.ksc"
) || exit 1
# the files of that run that one record does not hold, each in its place after the end of the run
"$OUT/qry_files_check" "$OUT" placed || exit 1
"$OUT/kfile_lines_check" "$OUT" alone || exit 1
bash "$HERE/qry/qry_dropped_check.sh" "$QRY_WRITER" "$OUT/dropped" "$TOP" || exit 1
echo "  file defs check exit 0"
