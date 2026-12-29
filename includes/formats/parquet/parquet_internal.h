// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// What the parquet_*.c pieces share: its includes, bounds, types and the functions one piece calls in another
#ifndef PARQUET_INTERNAL_H
#define PARQUET_INTERNAL_H

#include "parquet.h"

#include "codecs/zip/zip.h"
#include "endian/endian.h"

#define PARQUET_CHECK(condition_, evacaddr_, error_, type_)                                                            \
    engine_error_check((condition_), (type_), ENGINE_MODULE_PARQUET, (unsigned int)__LINE__,                           \
                       (const void *)(evacaddr_), (error_))

// the four bytes that open and close a parquet file, and the trailer before the closing four: the footer's length,
// four bytes little-endian
#define PARQUET_MAGIC "PAR1"
#define PARQUET_MAGIC_BYTES 4u
#define PARQUET_TRAILER_BYTES 8u

// the max leaves of a schema and row groups that a footer can name, and the dotted path of a leaf with its
// terminator. Then the max bytes of a footer, and the deepest that a schema and a skipped Thrift value can nest
#define PARQUET_LEAVES_MAX 64u
#define PARQUET_ROW_GROUPS_MAX 256u
#define PARQUET_PATH_BYTES 128u
#define PARQUET_FOOTER_BYTES_MAX (16ULL * 1024ULL * 1024ULL)
#define PARQUET_SCHEMA_DEPTH_MAX 16u
#define PARQUET_THRIFT_DEPTH_MAX 16u

// a level is at max the depth of the schema plus one for the leaf, and a byte holds it
_Static_assert((PARQUET_SCHEMA_DEPTH_MAX + 1u) <= 0xFFu,
               "PARQUET_SCHEMA_DEPTH_MAX: a definition or repetition level must fit the byte it is stored in");

// Thrift compact protocol type codes. A struct field's code 0 is the stop byte
#define PARQUET_THRIFT_STOP 0u
#define PARQUET_THRIFT_TRUE 1u
#define PARQUET_THRIFT_FALSE 2u
#define PARQUET_THRIFT_BYTE 3u
#define PARQUET_THRIFT_I16 4u
#define PARQUET_THRIFT_I32 5u
#define PARQUET_THRIFT_I64 6u
#define PARQUET_THRIFT_DOUBLE 7u
#define PARQUET_THRIFT_BINARY 8u
#define PARQUET_THRIFT_LIST 9u
#define PARQUET_THRIFT_SET 10u
#define PARQUET_THRIFT_MAP 11u
#define PARQUET_THRIFT_STRUCT 12u

// the physical types parquet stores, numbered as the format numbers them
typedef enum
{
    PARQUET_BOOLEAN = 0,
    PARQUET_INT32 = 1,
    PARQUET_INT64 = 2,
    PARQUET_INT96 = 3,
    PARQUET_FLOAT = 4,
    PARQUET_DOUBLE = 5,
    PARQUET_BYTE_ARRAY = 6,
    PARQUET_FIXED_LEN_BYTE_ARRAY = 7
} ParquetPhysical;

// the codecs parquet names, numbered as the format numbers them
typedef enum
{
    PARQUET_UNCOMPRESSED = 0,
    PARQUET_SNAPPY = 1,
    PARQUET_GZIP = 2,
    PARQUET_LZO = 3,
    PARQUET_BROTLI = 4,
    PARQUET_LZ4 = 5,
    PARQUET_ZSTD = 6,
    PARQUET_LZ4_RAW = 7
} ParquetCodec;

// one leaf column of the schema: its dotted path, its type and its two level ceilings
typedef struct
{
    char path[PARQUET_PATH_BYTES];
    ParquetPhysical physical;
    unsigned int fixed_bytes;
    unsigned int definition_max;
    unsigned int repetition_max;
} ParquetLeaf;

// one column chunk's place in the file and the sizes the footer states for it
typedef struct
{
    unsigned long long first_byte;
    unsigned long long compressed_bytes;
    unsigned long long uncompressed_bytes;
    unsigned long long level_count;
    ParquetCodec codec;
} ParquetChunk;

typedef struct
{
    unsigned long long rows;
    ParquetChunk chunk[PARQUET_LEAVES_MAX];
} ParquetRowGroup;

// the footer as this reader stores it, and where its bytes sit in the file. Large: the reader takes it from the heap
typedef struct
{
    unsigned long long rows;
    unsigned long long footer_at;
    unsigned long long footer_bytes;
    unsigned int leaf_count;
    unsigned int row_group_count;
    ParquetLeaf leaf[PARQUET_LEAVES_MAX];
    ParquetRowGroup row_group[PARQUET_ROW_GROUPS_MAX];
} ParquetFooter;

// bytes that the call adds to. The first pass has no cell and counts the bytes. The second pass fills one cell, which
// the call takes once at that count
typedef struct
{
    unsigned char *bytes;
    unsigned long long count;
    unsigned long long room;
} ParquetBytes;

// one decoded column chunk: every present value's bytes in the file's order, a BYTE_ARRAY value's length four bytes
// little-endian each, and every level a byte
typedef struct
{
    ParquetBytes values;
    ParquetBytes lengths;
    unsigned char *definition;
    unsigned char *repetition;
    unsigned long long levels;
    unsigned long long present;
    unsigned long long rows;
} ParquetColumn;

// page types
#define PARQUET_DATA_PAGE 0u
#define PARQUET_DICTIONARY_PAGE 2u
#define PARQUET_DATA_PAGE_V2 3u

// encodings
#define PARQUET_PLAIN 0u
#define PARQUET_PLAIN_DICTIONARY 2u
#define PARQUET_RLE 3u
#define PARQUET_RLE_DICTIONARY 8u

// the widest level or dictionary index the hybrid decoder carries, in bits
#define PARQUET_HYBRID_BITS_MAX 32u

// every field a page header carries that this reader reads
typedef struct
{
    unsigned int page_type;
    unsigned long long uncompressed_bytes;
    unsigned long long compressed_bytes;
    unsigned long long level_count;
    unsigned int encoding;
    unsigned int definition_encoding;
    unsigned int repetition_encoding;
    unsigned long long definition_bytes;
    unsigned long long repetition_bytes;
    unsigned int values_compressed;
} ParquetPageHeader;

// one run of RLE and bit-packed hybrid levels or dictionary indices, and where it decodes to
typedef struct
{
    const unsigned char *bytes;
    unsigned long long byte_count;
    unsigned int bit_width;
    unsigned long long value_count;
    unsigned int *out;
} ParquetHybridRead;

// a cursor over bytes stored in memory. Any overrun sets broken, and every later read returns zero
typedef struct
{
    const unsigned char *bytes;
    unsigned long long byte_count;
    unsigned long long position;
    unsigned int broken;
} ParquetCursor;

unsigned int parquet_byte_read(ParquetCursor *cursor);

unsigned long long parquet_varint_read(ParquetCursor *cursor);

unsigned long long parquet_nonnegative_read(ParquetCursor *cursor);

const unsigned char *parquet_binary_read(ParquetCursor *cursor, unsigned long long *length);

unsigned long long parquet_list_header_read(ParquetCursor *cursor, unsigned int *element_type);

unsigned int parquet_field_read(ParquetCursor *cursor, long long *field_id);

void parquet_value_skip(ParquetCursor *cursor, unsigned int type);

int parquet_bytes_append(ParquetBytes *bytes, const unsigned char *from, unsigned long long count);

int parquet_footer_read(const EngineIngestTools *tools, const char *path, ParquetFooter *footer, EngineError *error);

int parquet_column_read(const EngineIngestTools *tools, const char *path, const ParquetFooter *footer,
                        unsigned int row_group, unsigned int leaf, ParquetColumn *column, EngineError *error);

void parquet_column_release(ParquetColumn *column);

// the stored width of one fixed-width value of `leaf`, or 0 for a BYTE_ARRAY and a type the reader does not carry
unsigned int parquet_value_width(const ParquetLeaf *leaf);

// the bit width of a level whose ceiling is `max`: the fewest bits that hold 0 to max
unsigned int parquet_level_width(unsigned int max);

// one hybrid run of RLE runs and bit-packed groups into read->out, up to read->value_count. 1, or 0 where it does not
// decode
int parquet_hybrid_decode(const ParquetHybridRead *read);

// one page header at the cursor, for all three page types. 1, or 0 where it does not read
int parquet_page_header_read(ParquetCursor *cursor, ParquetPageHeader *header);

// one page body through the codec `codec`, which must fill request->out_capacity exactly. 1, or 0 where it does not
int parquet_body_inflate(const EngineIngestTools *tools, const EngineBytesRequest *request, ParquetCodec codec);

#endif
