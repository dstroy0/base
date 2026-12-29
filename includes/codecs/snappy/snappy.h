// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
#ifndef SNAPPY_H
#define SNAPPY_H

#include "base/ingest/ingest.h"

#ifdef __cplusplus
extern "C"
{
#endif

    long long snappy_decode(const EngineBytesRequest *request);

    // The hash of each release of the reference compressor (google/snappy). The releases share one parse and one
    // form of each token. They differ in the hash of four bytes and in the largest table. A table holds 2^b slots,
    // where 2^b is the least power of two at or above the fragment's bytes, from 2^8 to the release's largest.
    //   - SHIFTED: 1.1.8 and before. The top b bits of the product with 0x1e35a7bd, at most 2^14 slots.
    //   - MASKED: 1.1.9, and 1.1.10 with no CRC instruction. The product's bits from bit 18, at most 2^14 slots.
    //   - CRC: 1.1.10 with the CRC-32C instruction of SSE4.2 or of Arm. At most 2^14 slots.
    //   - MASKED_WIDE: 1.2.0 and after, with no CRC instruction. The product's bits from bit 17, at most 2^15 slots.
    //   - CRC_WIDE: 1.2.0 and after, with the CRC-32C instruction. At most 2^15 slots.
#define SNAPPY_HASH_SHIFTED 0u
#define SNAPPY_HASH_MASKED 1u
#define SNAPPY_HASH_CRC 2u
#define SNAPPY_HASH_MASKED_WIDE 3u
#define SNAPPY_HASH_CRC_WIDE 4u
#define SNAPPY_HASHES 5u

    // A stream that the reference compressor writes from `data` under the hash `hash`, as snappy::RawCompress does at
    // level 1. Its parse is a function of the data and the hash alone. A stream that it wrote thus needs no record of
    // its tokens
    typedef struct
    {
        const unsigned char *data;
        unsigned long long data_bytes;
        unsigned int hash;
        unsigned char *out;
        unsigned long long out_capacity;
    } SnappyCompressRequest;

    // The stream's bytes written to `out`, or ENGINE_BYTES_ERROR where they pass its room or the hash is unknown
    long long snappy_compress(const SnappyCompressRequest *request);

    // The parse of a stream, which snappy_replay writes again from the bytes the stream decodes to. A stream is the
    // length of its data, then its tokens. Each token is a literal or a copy, and the format gives each one more than
    // one form. The record thus keeps each form.
    //
    // The record is LEB128 numbers. The bytes of the length come first, then the count of tokens. Each token then gives
    // its length times 8 plus its form. Forms 0 to 4 are a literal, its length in the tag or in 1 to 4 bytes after it.
    // Forms 5 to 7 are a copy with an offset of 1, 2 or 4 bytes, and the offset follows
    typedef struct
    {
        const unsigned char *in;
        unsigned long long in_bytes;
        unsigned long long out_bytes;
        unsigned char *record;
        unsigned long long record_capacity;
    } SnappyParseRequest;

    // The record of the stream `in` into `record`, or its count of bytes alone where `record` is EMBED_NULL. The stream
    // must decode to `out_bytes` bytes. The record's bytes, or ENGINE_BYTES_ERROR
    long long snappy_parse(const SnappyParseRequest *request);

    // A stream written again from its record and the `data_bytes` bytes it decodes to. `*record_used` takes the
    // record's bytes that the stream read, and so records can lie one after another
    typedef struct
    {
        const unsigned char *data;
        unsigned long long data_bytes;
        const unsigned char *record;
        unsigned long long record_bytes;
        unsigned long long *record_used;
        unsigned char *out;
        unsigned long long out_capacity;
    } SnappyReplayRequest;

    // The stream's bytes written to `out`, or ENGINE_BYTES_ERROR where the record does not fit the data or the room
    long long snappy_replay(const SnappyReplayRequest *request);

#ifdef __cplusplus
}
#endif

#endif
