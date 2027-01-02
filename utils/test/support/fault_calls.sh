#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# fault_calls.sh: a check sources it for the words that put the calls of fault_calls.c before those of the platform.
#
#     source "$TOP/utils/test/support/fault_calls.sh"
#     cc ... "${FAULT_WORDS[@]}"
#
# The words go last on the line of cc, as -fno-lto must come after any -flto. Under -flto the compiler can join a name to
# its call before the linker sees it
FAULT_TOP="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
FAULT_WORDS=(-fno-lto -I "$FAULT_TOP/utils/test/support" "$FAULT_TOP/utils/test/support/fault_calls.c")
for fault_name in cell_taken cell_cleared cell_grown cell_released file_size file_read file_read_at file_sized_read \
    folder_listed file_written file_written_at file_appended file_put file_durable file_synced folder_synced file_cut \
    file_relocated folder_made file_made file_closed file_open file_seek file_tell file_read_items file_write_items \
    file_close; do
    FAULT_WORDS+=(-Xlinker "--wrap=platform_$fault_name")
done
unset fault_name
