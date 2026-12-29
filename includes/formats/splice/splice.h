// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// splice.h: the side bytes of a file whose samples lie in one run of its bytes, and the file written again from them.
// The run holds the samples themselves, or one raw Deflate stream of a member that holds them. npy, npz, NRRD, NIfTI
// and .stack keep their samples so. Each read fills the side, and one writer serves them all
#ifndef SPLICE_H
#define SPLICE_H

#include "base/ingest/ingest.h"

#ifdef __cplusplus
extern "C"
{
#endif

    // One file as a read found it. The run starts `run_at` bytes into the file and holds `run_bytes`. Where `inflated`
    // is EMBED_NULL, the run is the samples, and `samples_at` is 0. Else the run is the raw Deflate stream of the
    // `inflated_bytes` at `inflated` [BORROWS], and the samples lie `samples_at` bytes into them. `swapped` is 1 where
    // the file holds each element high byte first. `fortran` is 1 where the file holds the first axis fastest. The
    // extent is the one that the read gave, in C order
    typedef struct
    {
        const EngineIngestTools *tools;
        const char *path;
        unsigned long long file_bytes;
        unsigned long long run_at;
        unsigned long long run_bytes;
        const unsigned char *inflated;
        unsigned long long inflated_bytes;
        unsigned long long samples_at;
        unsigned int swapped;
        unsigned int fortran;
        const EngineArrayExtent *extent;
    } SpliceSource;

    // The side bytes of the file into `side`: one leaf, the file's bytes outside the run, and the record that writes
    // the run again. A run of Deflate that no setting of zlib 1.3.1 writes again leaves the side empty, with no error,
    // and the file then has no bridge. 1, or 0 with the error set
    int splice_side_taken(const SpliceSource *source, EngineSideBytes *side, EngineError *error);

    // The raw Deflate stream inside the gzip member of `member_bytes` bytes that starts `member_at` bytes into the file
    // (RFC 1952). The member ends the file, with its CRC-32 and its size after the stream. 1 where the header parses,
    // with the stream's place and bytes, or 0
    int splice_gzip_run(const EngineIngestTools *tools, const char *path, unsigned long long member_at,
                        unsigned long long member_bytes, unsigned long long *run_at, unsigned long long *run_bytes);

    // The cells of a side of one leaf, with room for `bytes` side bytes, and the file's name past its last separator of
    // either kind. The leaf's bytes, CRC-32 and stored word stay for the caller to set. 1, or 0 with the error set and
    // no cell held
    int splice_side_cells(const char *path, unsigned long long bytes, EngineSideBytes *side, EngineError *error);

    // the cells of the side given back, and the side empty
    void splice_side_release(EngineSideBytes *side);

    // Writes the file of leaf `leaf` again into `out`, byte for byte, from the `pixel_bytes` of `pixels`. The pixels
    // are in C order, each element low byte first, as the read gave them. Returns the file's bytes, or -1. The caller
    // checks the CRC-32
    long long splice_member_write(const EngineSideBytes *side, unsigned long long leaf, const unsigned char *pixels,
                                  unsigned long long pixel_bytes, unsigned char *out, unsigned long long capacity,
                                  EngineError *error);

#ifdef __cplusplus
}
#endif

#endif
