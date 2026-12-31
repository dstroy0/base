// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// side_cells.h: the cells of the side bytes of a file of one leaf, taken and given back
#ifndef SIDE_CELLS_H
#define SIDE_CELLS_H

#include "base/ingest/ingest.h"
#include "embed_types.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"
#include "platform/platform_places.h"

// The most bytes that a side can say its file has, 256 TiB. The sum of the sizes of 65536 parts of such a file fits 64
// bits
#define SIDE_MEMBER_BYTES_MOST (1ULL << 48u)

// The cells of `side` for one leaf of `bytes` bytes and a name of `name_length`. They are on the persistent tier,
// since the side outlasts the call that takes it. 1, or 0 where the pool could not hold one of them
static inline int side_cells_taken(EngineSideBytes *side, unsigned long long bytes, unsigned long long name_length)
{
    side->pixel_at = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->pixel_stored = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->byte_start = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->bytes = (unsigned char *)(((unsigned long long)(embed_word)bytes == bytes)
                                        ? platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                              PLATFORM_TIER_PERSISTENT)
                                        : EMBED_NULL);
    side->name_start = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->names = (char *)platform_cell_taken((embed_word)name_length + 1u, platform_place_g_program_owner,
                                              PLATFORM_TIER_PERSISTENT);
    side->member_crc = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_bytes = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    return (side->pixel_at != EMBED_NULL) && (side->pixel_stored != EMBED_NULL) && (side->byte_start != EMBED_NULL) &&
           (side->bytes != EMBED_NULL) && (side->name_start != EMBED_NULL) && (side->names != EMBED_NULL) &&
           (side->member_crc != EMBED_NULL) && (side->member_bytes != EMBED_NULL);
}

// every cell of `side` given back, and the side emptied
static inline void side_cells_released(EngineSideBytes *side)
{
    platform_cell_released(side->pixel_at, platform_place_g_program_owner);
    platform_cell_released(side->pixel_stored, platform_place_g_program_owner);
    platform_cell_released(side->byte_start, platform_place_g_program_owner);
    platform_cell_released(side->bytes, platform_place_g_program_owner);
    platform_cell_released(side->name_start, platform_place_g_program_owner);
    platform_cell_released(side->names, platform_place_g_program_owner);
    platform_cell_released(side->member_crc, platform_place_g_program_owner);
    platform_cell_released(side->member_bytes, platform_place_g_program_owner);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
}

#endif
