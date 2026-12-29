// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// A parquet file as an ingest source: every leaf of every row group a member, each sealed whole
//
// A parquet file is a source in the way that an archive is. The ingest names its members and seals each.
//
// The members are the footer of the file, named `footer`, and each leaf of each row group. The name of a leaf
// is `<row group>/<leaf path>`, with the row group counted from 0. The leaf path has dots as the schema gives it, such
// as `0/ms2_mzs.list.element`.
//
// parquet_members lists the footer first. Then it lists each row group in the order of the file, and its leaves in the
// order of the schema. It drops nothing.
//
// The lanes of a member are its bytes, two to a lane. The first byte is the low half, and an odd last byte gets a pad
// of 0.
//   - for `footer`, the lanes are the own bytes of the footer.
//   - for a leaf, they are the values that its column chunk stores, in the order of the file. Each is the bytes that
//     the file stores it in.
//
// A DOUBLE stays its eight little-endian bytes, and the code forms no floating point value. A BYTE_ARRAY value is its
// bytes, one after the other. A null has no value and no bytes. A member of no bytes has one lane of 0.
//
// The side of the member is what the lanes do not carry. Each part is a leaf of the side bytes, stored exact beside the
// lanes:
//   - bytes: the byte count of the member, eight bytes little-endian, which strips the pad.
//   - definition: the definition levels of a leaf, a byte each, one a level, in the order of the file.
//   - repetition: its repetition levels, the same.
//   - lengths: the value lengths of a BYTE_ARRAY leaf, four bytes little-endian each, one a value.
//
// The levels tell each null and each empty list apart. A value is present where its definition level is the ceiling
// of the leaf. A row starts where its repetition level is 0.
//
// The reader reads pages V1 and V2, and PLAIN, PLAIN_DICTIONARY and RLE_DICTIONARY values. It reads RLE and bit-packed
// levels, and uncompressed, Snappy and Zstd bodies. It refuses anything else whole, and seals nothing of the member.
#ifndef PARQUET_H
#define PARQUET_H

#include "base/ingest/ingest.h"

#ifdef __cplusplus
extern "C"
{
#endif

    // the member's lanes as an extent of rank 1 on axis x, two-byte unsigned elements. 0, or -1 where the file is not
    // parquet, the member is not one of its own, or its column chunk does not decode
    long parquet_describe(const EngineDescribeRequest *request);

    // the lanes of the member into request->out, and its side into request->side where the caller gives that. The
    // result is the written lane bytes. It is -1 where the member does not read, or the extent is not the one that
    // parquet_describe gave
    long long parquet_read(const EngineArrayRead *request);

    // every member of the parquet file at `path`, in the order above, each name allocated and the list ended by
    // EMBED_NULL, into *names. The count, or 0 where the file is not parquet or its footer does not read
    unsigned int parquet_members(const EngineIngestTools *tools, const char *path, char ***names);

    // the path of every leaf of the schema of the file at `path`, in the schema's order, each a shard's member. Each
    // name and the list take a cell of the persistent tier, and EMBED_NULL ends the list in *names. The answer is the
    // count, or 0 where the footer does not read
    unsigned int parquet_leaves(const EngineIngestTools *tools, const char *path, char ***names);

    // A shard of a parquet file holds a crystal for each leaf of its schema, in the schema's order. A leaf's member is
    // its path alone, as `ms2_mzs.list.element`. Its lanes are the values of every row group in the file's order. An
    // INT32 or a FLOAT value is one element of four bytes, and an INT64 or a DOUBLE one of eight. The values of any
    // other type are bytes, two to a lane, as a member of one row group holds them.
    //
    // The construction set holds the file less its values (parquet_shard.c). Its first leaf names the file. The writer
    // codes each page again from the values of its leaf, and the file comes back byte for byte
    typedef struct
    {
        const char *path;
        const EngineIngestTools *tools;
        EngineSideBytes *side;
        EngineError *error;
    } ParquetShardRequest;

    // The construction set of the file at `path` into `side`: a leaf for each leaf of the schema. 0, or -1 with the
    // error set. A file with a page that the writer cannot code again has no construction set
    long parquet_shard_side(const ParquetShardRequest *request);

    // The bytes a writer gives, `count` of them that lie at `at` in the file. The answer is 1 to go on, or 0 to stop
    // with the error the callee set. The leaves come in the schema's order, and so each piece names its place
    typedef int (*ParquetShardSink)(void *context, unsigned long long at, const unsigned char *bytes,
                                    unsigned long long count);

    // a column chunk's place and bytes in the file, and its CRC-32 once a writer gave it
    typedef struct
    {
        unsigned long long at;
        unsigned long long bytes;
        unsigned long long crc;
    } ParquetShardPiece;

    // A writer of a parquet file from its construction set and the lanes of each leaf in turn. It writes each column
    // chunk of a leaf whole and checks its CRC-32 and bytes. The bytes outside the chunks come at the end, and the
    // file's CRC-32 then folds the pieces in the file's order. `pieces` holds each chunk's piece in the file's order.
    // It is a cell of the writer's own, which parquet_shard_released gives back
    typedef struct
    {
        const EngineSideBytes *side;
        ParquetShardSink sink;
        void *context;
        unsigned long long leaf;
        unsigned long long chunks;
        ParquetShardPiece *pieces;
        const unsigned char *literal;
        unsigned long long literal_bytes;
    } ParquetShardWriter;

    // The writer begun over `side` with `sink` and its `context`, or EMBED_NULL where the writer only checks. 0, or -1
    // with the error set
    long parquet_shard_begun(ParquetShardWriter *writer, const EngineSideBytes *side, ParquetShardSink sink,
                             void *context, EngineError *error);

    // The next leaf from its lanes' bytes, `count` of them, as the leaf's member gives them. 0, or -1 with the error
    // set
    long parquet_shard_leaf(ParquetShardWriter *writer, const unsigned char *lanes, unsigned long long count,
                            EngineError *error);

    // The bytes outside the chunks written, and the file's CRC-32 checked. The file's bytes, or -1 with the error set
    long long parquet_shard_ended(ParquetShardWriter *writer, EngineError *error);

    // The writer's cell back to the pool, ended or not
    void parquet_shard_released(ParquetShardWriter *writer);

#ifdef __cplusplus
}
#endif

#endif
