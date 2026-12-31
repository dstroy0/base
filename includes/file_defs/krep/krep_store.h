// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// krep_store.h: where a program keeps its k-files. krep writes each file whole and reads it back through these calls.
// Each program links one body of them. arto links disk/krep_disk.c, which keeps the files on the disk with no seal.
// The engine and the CLI link qry/writer/qry_krep_store.c. That body keeps each file in the query run where one runs.
// With no run, it writes the file with its seal beside it. krep thus calls no part of qry
#ifndef KREP_STORE_H
#define KREP_STORE_H

#ifdef __cplusplus
extern "C"
{
#endif

    // the `size` bytes at `bytes` kept as the k-file at `path`: 1, or 0 where they did not all go
    int krep_store_written(const char *path, const void *bytes, unsigned long long size);

    // The k-file at `path` taken for a read: its bytes into `*bytes` and their count into `*size`. `*mapped` takes the
    // kind of the bytes. KREP_READ_MAPPED names a map of the disk's file, which platform_file_unmapped lets go.
    // KREP_READ_CELL names a cell of the temporary tier, which platform_cell_released gives back. KREP_READ_STORE names
    // bytes that the store holds. The result is 1, or 0 where the store holds no such file
    int krep_store_taken(const char *path, const unsigned char **bytes, unsigned long long *size, int *mapped);

    // `count` bytes of the file at `path`, from its byte `from` on, read into `out`. `*got` takes their count. arto's
    // body reads past the cache of the system, and it thus reads what the disk holds. The result is 1, or 0 where the
    // read failed
    int krep_store_read_at(const char *path, unsigned long long from, void *out, unsigned long long count,
                           unsigned long long *got);

    // 1 where the store keeps each file whole, as a query run does. A shard goes to the disk a part at a time, and so
    // such a store takes no shard
    int krep_store_whole(void);

    // 1 where the store writes the file at `path` with its seal beside it. The library krep then streams a shard
    // through whole_file_opened. A shard goes to the disk a part at a time
    int krep_store_sealed(const char *path);

#ifdef __cplusplus
}
#endif

#endif
