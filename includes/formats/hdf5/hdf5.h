// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
#ifndef HDF5_H
#define HDF5_H

#include "base/ingest/ingest.h"

#ifdef __cplusplus
extern "C"
{
#endif

    long hdf5_describe(const EngineDescribeRequest *request);

    // The read of the dataset's rows. A whole read with a side fills the side where the bridge writes the file again.
    // A contiguous or compact dataset goes through splice.c, and a chunked one through hdf5_bridge.c
    long long hdf5_read(const EngineArrayRead *request);

// the stored word of a leaf whose side bytes hold chunks (hdf5_bridge.c), and not one run of splice.c
#define HDF5_STORED_CHUNKS 0x8000000000000000ULL

    // Writes the file of leaf `leaf` again into `out`, byte for byte, from the `pixel_bytes` of `pixels`. The pixels
    // are in C order, each element low byte first, as the read gave them. Returns the file's bytes, or -1. The caller
    // checks the CRC-32
    long long hdf5_member_write(const EngineSideBytes *side, unsigned long long leaf, const unsigned char *pixels,
                                unsigned long long pixel_bytes, unsigned char *out, unsigned long long capacity,
                                EngineError *error);

#ifdef __cplusplus
}
#endif

#endif
