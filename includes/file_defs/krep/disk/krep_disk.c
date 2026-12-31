// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// krep_disk.c: the k-files of a program with no query run, kept on the disk where their paths lie (krep_store.h). arto
// links this body. A write puts the file whole, with no seal until the program turns the seal on (krep_disk.h). Each
// write goes beside its place and to the device, and then into its place. The names of its folder go to the device
// after it.
//
// Each read of a file, a part or a head goes past the cache of the system and reads what the device holds. The walk of
// a shard's tags alone reads through the cache (krep_io.c). A check that reads a file back thus checks the file that
// stays. The file sits in a folder of its own, since every build that globs krep's folder links the body of qry
#include "krep_disk.h"
#include "../krep_internal.h"
#include "base/whole_file/whole_file.h"
#include "platform/platform.h"

// the store's one switch: 1 where each file of a type that ksg seals takes its seal beside it
typedef struct
{
    int sealed;
} KrepDiskCtx;

static KrepDiskCtx s_krep_disk;

void krep_disk_sealing(int sealed)
{
    s_krep_disk.sealed = (sealed != 0);
}

int krep_store_sealed(const char *path)
{
    return (s_krep_disk.sealed != 0) && ksg_type_sealed(path);
}

int krep_store_written(const char *path, const void *bytes, unsigned long long size)
{
    if (krep_store_sealed(path))
    {
        return whole_file_written(path, bytes, size);
    }
    // the writer holds two paths, too many bytes for the stack of a thread of the pool. One write is in its course at
    // a time, as krep_io.c holds one shard
    static KrepBeside s_beside = {-1, {0}, {0}};
    const int begun = krep_beside_begun(&s_beside, path);
    const int put = begun && krep_beside_put(&s_beside, bytes, size);
    return krep_beside_ended(&s_beside, put) && put;
}

int krep_store_taken(const char *path, const unsigned char **bytes, unsigned long long *size, int *mapped)
{
    // The cell takes one byte more, and a file of no bytes thus takes a cell too. The caller gives it back with
    // krep_file_given before its call returns: a cell of the temporary tier
    *mapped = KREP_READ_CELL;
    *bytes = EMBED_NULL;
    unsigned long long length = 0ULL;
    unsigned long long got = 0ULL;
    unsigned char *const cell =
        (platform_file_size(path, &length) && ((length + 1ULL) != 0ULL))
            ? (unsigned char *)platform_cell_taken((embed_word)length + 1u, platform_place_g_program_owner,
                                                   PLATFORM_TIER_TEMPORARY)
            : EMBED_NULL;
    if ((cell == EMBED_NULL) || !platform_file_read_uncached(path, 0ULL, cell, length, &got) || (got != length))
    {
        platform_cell_released(cell, platform_place_g_program_owner);
        *size = 0ULL;
        return 0;
    }
    *bytes = cell;
    *size = length;
    return 1;
}

int krep_store_read_at(const char *path, unsigned long long from, void *out, unsigned long long count,
                       unsigned long long *got)
{
    return platform_file_read_uncached(path, from, out, count, got);
}

int krep_store_whole(void)
{
    return 0;
}
