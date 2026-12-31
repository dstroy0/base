// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// qry_krep_store.c: the k-files of a program that runs queries (krep_store.h). In a run, each file goes into the run,
// and a read takes it as the run stores it. With no run, the file goes to the disk with its seal beside it, and a read
// maps the disk's file. The engine and the CLI link this body through qry's writer folder
#include "platform/platform.h"
#include "../../krep/krep.h"
#include "../../krep/krep_store.h"
#include "../../ksg/ksg.h"
#include "qry_member.h"

int krep_store_written(const char *path, const void *bytes, unsigned long long size)
{
    return qry_member_written(path, bytes, size) != 0ULL;
}

int krep_store_taken(const char *path, KrepFileRead *read)
{
    read->cell = EMBED_NULL;
    read->mapped = (qry_member_run() == EMBED_NULL) ? KREP_READ_MAPPED : KREP_READ_STORE;
    if (read->mapped == KREP_READ_MAPPED)
    {
        read->bytes = platform_file_mapped(path, &read->size);
        return read->bytes != EMBED_NULL;
    }
    return qry_member_file_blob(path, &read->bytes, &read->size);
}

int krep_store_read_at(const char *path, unsigned long long from, void *out, unsigned long long count,
                       unsigned long long *got)
{
    return platform_file_read_at(path, from, out, count, got);
}

int krep_store_whole(void)
{
    return qry_member_run() != EMBED_NULL;
}

int krep_store_sealed(const char *path)
{
    return (qry_member_run() == EMBED_NULL) && ksg_type_sealed(path);
}
