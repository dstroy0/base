// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// spawn_lines.h: the read of a pipe line by line (spawn_lines.c), and the table that reaches it
#ifndef SPAWN_LINES_H
#define SPAWN_LINES_H

#include "base/system_calls/command_line_base_calls.h"

// what `pipe_handle` writes, read until it ends, line by line into `line`, sized for `capacity` (spawn_lines.c). The
// call passes each line to `each` with `context` and its bytes, with its end left off. It passes a line longer than the
// capacity in pieces of the length of the capacity. It passes what is after the last end as it ends
void spawn_lines_read(const SpawnLinesCtx *args);

typedef struct
{
    void (*read)(const SpawnLinesCtx *args);
} SpawnLinesNs;
EMBED_TABLE_LAYOUT(SpawnLinesNs, read);
EMBED_TABLE_STORAGE SpawnLinesNs spawn_lines_internal EMBED_UNUSED = {
    .read = spawn_lines_read,
};

#endif
