// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// hdf5_bridge.c: the bridge, which writes an HDF5 file of a chunked dataset again from its array and the side bytes of
// its construction set
//
// The side bytes of a file are one leaf. A record of 8-byte words comes first, each low byte first. It holds the rank,
// the element's bytes, the byte order and the chunk's flags. Then it holds the counts of the filters, the holes, the
// kept bytes and the parts. Then come the chunk's sizes, the dataset's sizes, and each filter's number and its first
// value.
//
// A table of the holes that the chunks leave in the file follows the record, three words each. The words are the
// hole's offset, its bytes and the place of its part. The table runs in the order of the offsets. The file less the
// holes follows, then the parts. The bridge takes this shape from tiff_bridge.c: holes and parts that grow on the
// movable tier, sorted once at the side fill.
//
// A part is LEB128 numbers. They give the chunk's origin on each axis, its filter mask, and 1 where the chunk passes
// through the pipeline. Then they give 1 where the file keeps the two halves of its Fletcher-32 swapped, and the
// settings of its compression. The count of the bytes of the compression's record follows, then those bytes. Then
// comes the count of the chunk's bytes outside the dataset, and those bytes, in the chunk's order.
//
// A blosc chunk's record is its parse (blosc.h). The record of an LZ4 chunk comes from hdf5_lz4_record. Deflate and
// zstd need no record. A contiguous or compact dataset is one run, and splice.c writes it
#include "../../base/error_frame/error_note.h"
#include "../../codecs/blosc/blosc.h"
#include "../../codecs/lz4/lz4.h"
#include "../splice/splice.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "codecs/deflate/deflate.h"
#include "codecs/zip/zip.h"
#include "codecs/zstd/zstd_libzstd.h"
#include "hdf5_internal.h"
#include "memoria_operor/memoria_operor.h"

#define HDF5_BRIDGE_CHECK(condition_, evacaddr_, error_, type_)                                                        \
    engine_error_check((condition_), (type_), ENGINE_MODULE_HDF5, (unsigned int)__LINE__, (const void *)(evacaddr_),   \
                       (error_))

// the words of the record before the sizes and the filters
#define HDF5_WORD_RANK 0u
#define HDF5_WORD_ELEMENT 1u
#define HDF5_WORD_BIG 2u
#define HDF5_WORD_FLAGS 3u
#define HDF5_WORD_FILTERS 4u
#define HDF5_WORD_HOLES 5u
#define HDF5_WORD_KEPT 6u
#define HDF5_WORD_PARTS 7u
#define HDF5_WORD_SIZES 8u
#define HDF5_RECORD_WORDS(rank_, filters_) (HDF5_WORD_SIZES + (2u * (rank_)) + (2u * (filters_)))
#define HDF5_HOLE_WORDS 3u

// the bytes of one LEB128 number at most
#define HDF5_NUMBER_BYTES 10u

// the block that the side fill reads the file in, for its CRC-32 and the bytes outside the holes
#define HDF5_FILL_BLOCK 4194304ULL

// the filters that the bridge writes: Deflate, the shuffle, Fletcher-32, blosc, LZ4 and zstd
#define HDF5_FILTER_DEFLATE 1u
#define HDF5_FILTER_SHUFFLE 2u
#define HDF5_FILTER_FLETCHER 3u
#define HDF5_FILTER_BLOSC 32001u
#define HDF5_FILTER_LZ4 32004u
#define HDF5_FILTER_ZSTD 32015u

static void hdf5_word_put(unsigned char *record, unsigned int word, unsigned long long value)
{
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = record + (8u * word), .val = value,
                     .width = MMGR_ENDIAN_64);
}

static unsigned long long hdf5_word(const unsigned char *record, unsigned int word)
{
    return EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = record + (8u * word), .width = MMGR_ENDIAN_64);
}

// One LEB128 number into `out`. Each byte holds seven bits of the number, the low bits first
static unsigned int hdf5_number_put(unsigned char *out, unsigned long long value)
{
    unsigned int at = 0u;
    unsigned long long left = value;
    while (left >= 0x80ULL)
    {
        out[at] = (unsigned char)((left & 0x7FULL) | 0x80ULL);
        left >>= 7u;
        at += 1u;
    }
    out[at] = (unsigned char)left;
    return at + 1u;
}

static int hdf5_number_get(const unsigned char *bytes, unsigned long long end, unsigned long long *at,
                           unsigned long long *value)
{
    *value = 0ULL;
    for (unsigned int shift = 0u; (shift < 64u) && (*at < end); shift += 7u)
    {
        const unsigned long long byte = bytes[*at];
        *at += 1ULL;
        *value |= (byte & 0x7FULL) << shift;
        if ((byte & 0x80ULL) == 0ULL)
        {
            return 1;
        }
    }
    return 0;
}

// 1 where `identifier` is a filter of the compression stage that the bridge writes
static int hdf5_codec_filter(unsigned long long identifier)
{
    return (identifier == HDF5_FILTER_DEFLATE) || (identifier == HDF5_FILTER_BLOSC) ||
           (identifier == HDF5_FILTER_LZ4) || (identifier == HDF5_FILTER_ZSTD);
}

int hdf5_bridge_filters(const Hdf5Object *object)
{
    // The stages run in the order of the pipeline: shuffles are stage 0, the compression stage 1 and Fletcher-32 stage
    // 2. A shuffle comes before the other stages, and each later stage comes once
    unsigned int stage = 0u;
    int known = 1;
    for (unsigned int place = 0u; known && (place < object->filter_count); place += 1u)
    {
        const unsigned int identifier = object->filters[place].identifier;
        const unsigned int next = (identifier == HDF5_FILTER_SHUFFLE)    ? 0u
                                  : hdf5_codec_filter(identifier)        ? 1u
                                  : (identifier == HDF5_FILTER_FLETCHER) ? 2u
                                                                         : 3u;
        known = (next < 3u) && (((next == 0u) && (stage == 0u)) || (next > stage));
        stage = (next > stage) ? next : stage;
    }
    return known;
}

void hdf5_bridge_begun(Hdf5Bridge *bridge)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = bridge, .bytes = EMBED_SIZEOF(*bridge), .val = 0);
    platform_array_begun(&bridge->holes, EMBED_SIZEOF(Hdf5Hole), platform_place_g_program_owner, PLATFORM_TIER_MOVABLE);
}

void hdf5_bridge_ended(Hdf5Bridge *bridge)
{
    platform_array_ended(&bridge->holes);
    if (bridge->parts_begun != 0u)
    {
        platform_text_ended(&bridge->parts);
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = bridge, .bytes = EMBED_SIZEOF(*bridge), .val = 0);
}

// `count` bytes put after the parts. The parts begin on the movable tier at their first write, bounded by what the
// machine can address
static int hdf5_part_put(Hdf5Bridge *bridge, const unsigned char *bytes, unsigned long long count)
{
    if (count == 0ULL)
    {
        return 1;
    }
    if (bridge->parts_begun == 0u)
    {
        // Explicit cast widens the largest size that the machine can address
        platform_text_begun(&bridge->parts, (unsigned long long)~(embed_word)0U, platform_place_g_program_owner,
                            PLATFORM_TIER_MOVABLE);
        bridge->parts_begun = 1u;
    }
    // Explicit cast reads the bytes as the characters that the line writes, each the same byte
    return ((unsigned long long)(embed_word)count == count) &&
           (mmgr_line_put_n(&bridge->parts.line, (const char *)bytes, (embed_word)count) == (embed_word)count);
}

static int hdf5_part_number(Hdf5Bridge *bridge, unsigned long long value)
{
    unsigned char number[HDF5_NUMBER_BYTES];
    return hdf5_part_put(bridge, number, hdf5_number_put(number, value));
}

static unsigned long long hdf5_parts_size(const Hdf5Bridge *bridge)
{
    return (bridge->parts_begun != 0u) ? platform_text_size(&bridge->parts) : 0ULL;
}

// The shuffle of filter 2: byte `lane_at` of each element into the run of that lane
static void hdf5_shuffle(const unsigned char *in, embed_word length, unsigned char *out, unsigned int width)
{
    const embed_word count = (width > 1u) ? (length / width) : 0u;
    for (embed_word lane_at = 0u; lane_at < ((count > 0u) ? width : 0u); lane_at += 1u)
    {
        for (embed_word element = 0u; element < count; element += 1u)
        {
            out[(lane_at * count) + element] = in[(element * width) + lane_at];
        }
    }
    const embed_word settled = count * width;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[settled], .src = &in[settled], .bytes = length - settled);
}

// The walk of a chunk's rows, all axes but the last. For each row it gives the row's first element in the chunk. It
// also gives the elements of the row inside the dataset, which come first in the row
typedef struct
{
    // the last axis. A dataset has one axis or more, and so the walks count to it
    unsigned int last;
    unsigned long long chunk[ENGINE_ARRAY_RANK];
    unsigned long long origin[ENGINE_ARRAY_RANK];
    unsigned long long extent[ENGINE_ARRAY_RANK];
    unsigned long long position[ENGINE_ARRAY_RANK];
    unsigned long long row;
    unsigned long long inside;
    int more;
} Hdf5Rows;

static void hdf5_rows_inside(Hdf5Rows *rows)
{
    const unsigned int last = rows->last;
    int within = 1;
    for (unsigned int axis = 0u; within && (axis < last); axis += 1u)
    {
        within = (rows->origin[axis] + rows->position[axis]) < rows->extent[axis];
    }
    const unsigned long long room =
        (rows->origin[last] < rows->extent[last]) ? (rows->extent[last] - rows->origin[last]) : 0ULL;
    rows->inside = within ? ((room < rows->chunk[last]) ? room : rows->chunk[last]) : 0ULL;
}

static void hdf5_rows_begun(Hdf5Rows *rows, unsigned int last, const unsigned long long *chunk,
                            const unsigned long long *origin, const unsigned long long *extent)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = rows, .bytes = EMBED_SIZEOF(*rows), .val = 0);
    rows->last = last;
    for (unsigned int axis = 0u; axis <= last; axis += 1u)
    {
        rows->chunk[axis] = chunk[axis];
        rows->origin[axis] = origin[axis];
        rows->extent[axis] = extent[axis];
    }
    rows->more = 1;
    hdf5_rows_inside(rows);
}

static void hdf5_rows_next(Hdf5Rows *rows)
{
    rows->more = 0;
    for (unsigned int axis = rows->last; axis > 0u; axis -= 1u)
    {
        const unsigned int moving = axis - 1u;
        rows->position[moving] += 1ULL;
        if (rows->position[moving] < rows->chunk[moving])
        {
            rows->more = 1;
            break;
        }
        rows->position[moving] = 0ULL;
    }
    rows->row += 1ULL;
    if (rows->more)
    {
        hdf5_rows_inside(rows);
    }
}

// The level that the zstd filter's first value names, and 3, the filter's default, where it names none
static int hdf5_zstd_level(const Hdf5Filter *filter)
{
    // Explicit cast reads the value as the signed level that the filter stored in it
    return (filter->value_count > 0u) ? (int)filter->values[0u] : 3;
}

// The acceleration of LZ4 in a blosc chunk: c-blosc 1 codes at 10 less the level, the filter's fifth value
static unsigned int hdf5_blosc_acceleration(const Hdf5Filter *filter)
{
    const unsigned int level = (filter->value_count > 4u) ? filter->values[4u] : 5u;
    return ((level >= 1u) && (level <= 9u)) ? (10u - level) : 0u;
}

// `count` bytes at `bytes` put at the place `*at` of `record`, which has `room` bytes, and `*at` moved past them. Where
// `record` is EMBED_NULL, the place alone moves. 1, or 0 where the bytes do not fit
static int hdf5_record_put(unsigned char *record, unsigned long long room, unsigned long long *at,
                           const unsigned char *bytes, unsigned long long count)
{
    if (record != EMBED_NULL)
    {
        if (count > (room - *at))
        {
            return 0;
        }
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &record[*at], .src = bytes, .bytes = (embed_word)count);
    }
    *at += count;
    return 1;
}

// The record of a frame of the LZ4 filter (filter 32004), into `record`, or its bytes alone where `record` is
// EMBED_NULL. The frame is the input's bytes in 8 bytes and the block's in 4, both high byte first, then each block
// behind its stored size in 4 bytes. The record is the block's size, then each block's kind. The kind is 0 for a block
// kept raw, and 1 for a block that lz4_block_fast writes at acceleration 1. It is 2 for any other, and its LZ4 record
// follows. -1 where the frame does not hold `data`
//
// `record` has `room` bytes, or is EMBED_NULL for the count of the bytes alone. The two calls can differ in their
// forms, as the fast compressor takes a cell of its own. A record past the room is then a refusal
static long long hdf5_lz4_record(const unsigned char *data, unsigned long long length, const unsigned char *stream,
                                 unsigned long long stream_bytes, unsigned char *scratch, unsigned char *record,
                                 unsigned long long room)
{
    if (stream_bytes < 12ULL)
    {
        return -1LL;
    }
    const unsigned long long total = EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = stream, .width = MMGR_ENDIAN_64);
    const unsigned long long declared =
        EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = &stream[8u], .width = MMGR_ENDIAN_32);
    const unsigned long long block = (declared > total) ? total : declared;
    if ((total != length) || ((block == 0ULL) && (total != 0ULL)))
    {
        return -1LL;
    }
    unsigned char number[HDF5_NUMBER_BYTES];
    unsigned long long at_record = 0ULL;
    if (!hdf5_record_put(record, room, &at_record, number, hdf5_number_put(number, declared)))
    {
        return -1LL;
    }
    unsigned long long at = 12ULL;
    for (unsigned long long made = 0ULL; made < total;)
    {
        const unsigned long long piece = ((total - made) < block) ? (total - made) : block;
        if ((stream_bytes - at) < 4ULL)
        {
            return -1LL;
        }
        const unsigned long long packed =
            EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = &stream[at], .width = MMGR_ENDIAN_32);
        at += 4ULL;
        if (packed > (stream_bytes - at))
        {
            return -1LL;
        }
        const unsigned char *const bytes = &stream[at];
        unsigned int kind = 2u;
        if (packed == piece)
        {
            kind =
                (EMBED_CALL(memor.cmp, MemoriaCfg, .src = bytes, .other = &data[made], .bytes = (embed_word)piece) == 0)
                    ? 0u
                    : 3u;
        }
        else
        {
            const Lz4FastRequest fast = {&data[made], piece, 1u, scratch, packed};
            const long long written = lz4_block_fast(&fast);
            kind = ((written == (long long)packed) && (EMBED_CALL(memor.cmp, MemoriaCfg, .src = scratch, .other = bytes,
                                                                  .bytes = (embed_word)packed) == 0))
                       ? 1u
                       : 2u;
        }
        const unsigned char kind_byte = (unsigned char)kind;
        if ((kind == 3u) || !hdf5_record_put(record, room, &at_record, &kind_byte, 1ULL))
        {
            return -1LL;
        }
        if (kind == 2u)
        {
            const Lz4ParseRequest counted = {bytes, packed, piece, EMBED_NULL, 0ULL};
            const long long record_bytes = lz4_block_parse(&counted);
            if ((record_bytes < 0LL) || !hdf5_record_put(record, room, &at_record, number,
                                                         hdf5_number_put(number, (unsigned long long)record_bytes)))
            {
                return -1LL;
            }
            if (record != EMBED_NULL)
            {
                // the parse refuses a record past the rest of the room
                const Lz4ParseRequest parse = {bytes, packed, piece, record + at_record, room - at_record};
                if (lz4_block_parse(&parse) != record_bytes)
                {
                    return -1LL;
                }
            }
            at_record += (unsigned long long)record_bytes;
        }
        at += packed;
        made += piece;
    }
    return (at == stream_bytes) ? (long long)at_record : -1LL;
}

// A frame of the LZ4 filter written again into `out` from the data and its record. Returns its bytes, or -1
static long long hdf5_lz4_written(const unsigned char *data, unsigned long long length, const unsigned char *record,
                                  unsigned long long record_bytes, unsigned char *out, unsigned long long capacity)
{
    unsigned long long at_record = 0ULL;
    unsigned long long declared = 0ULL;
    if ((capacity < 12ULL) || !hdf5_number_get(record, record_bytes, &at_record, &declared))
    {
        return -1LL;
    }
    (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = out, .val = length, .width = MMGR_ENDIAN_64);
    (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = &out[8u], .val = declared, .width = MMGR_ENDIAN_32);
    const unsigned long long block = (declared > length) ? length : declared;
    unsigned long long at = 12ULL;
    for (unsigned long long made = 0ULL; made < length;)
    {
        const unsigned long long piece = ((length - made) < block) ? (length - made) : block;
        if ((at_record >= record_bytes) || ((capacity - at) < 4ULL) || (block == 0ULL))
        {
            return -1LL;
        }
        const unsigned int kind = record[at_record];
        at_record += 1ULL;
        long long written = -1LL;
        if (kind == 0u)
        {
            written = (piece <= (capacity - at - 4ULL)) ? (long long)piece : -1LL;
            if (written >= 0LL)
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[at + 4ULL], .src = &data[made],
                           .bytes = (embed_word)piece);
            }
        }
        else if (kind == 1u)
        {
            const Lz4FastRequest fast = {&data[made], piece, 1u, &out[at + 4ULL], capacity - at - 4ULL};
            written = lz4_block_fast(&fast);
        }
        else
        {
            unsigned long long held = 0ULL;
            unsigned long long used = 0ULL;
            if (!hdf5_number_get(record, record_bytes, &at_record, &held) || (held > (record_bytes - at_record)))
            {
                return -1LL;
            }
            const Lz4ReplayRequest replay = {&data[made], piece,           record + at_record,  held,
                                             &used,       &out[at + 4ULL], capacity - at - 4ULL};
            written = lz4_block_replay(&replay);
            at_record += held;
        }
        if (written < 0LL)
        {
            return -1LL;
        }
        (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = &out[at], .val = (unsigned long long)written,
                         .width = MMGR_ENDIAN_32);
        at += 4ULL + (unsigned long long)written;
        made += piece;
    }
    return (long long)at;
}

// The compression stage's stream written from `data` into `out` under the chunk's settings and record. Returns its
// bytes, or -1
static long long hdf5_codec_written(unsigned long long identifier, const unsigned char *data, embed_word length,
                                    unsigned long long settings, const unsigned char *record,
                                    unsigned long long record_bytes, unsigned char *out, unsigned long long capacity)
{
    if (identifier == HDF5_FILTER_DEFLATE)
    {
        const DeflateZlibRequest request = {
            data,
            length,
            out,
            capacity,
            EMBED_NULL,
            0ULL,
            {(unsigned int)(settings & 0xFFULL), (unsigned int)((settings >> 8u) & 0xFFULL),
             (unsigned int)((settings >> 16u) & 0xFFULL), (unsigned int)((settings >> 24u) & 0xFFULL)}};
        return deflate_zlib_encode(&request);
    }
    if (identifier == HDF5_FILTER_ZSTD)
    {
        // Explicit casts read the level back from the 16 low bits of the settings, where it lies 32768 above itself.
        // Then they read the checksum's bit and the release's bit above it
        const ZstdLibzstdRecipe recipe = {(int)(settings & 0xFFFFULL) - 32768, (unsigned int)((settings >> 16u) & 1ULL),
                                          (unsigned int)((settings >> 17u) & 1ULL), 0u};
        const ZstdLibzstdRequest request = {data, length, out, capacity, EMBED_NULL, 0ULL, recipe};
        return zstd_libzstd_encode(&request);
    }
    if (identifier == HDF5_FILTER_BLOSC)
    {
        const BloscReplayRequest replay = {data, length, record, record_bytes, out, capacity};
        return blosc_replay(&replay);
    }
    return hdf5_lz4_written(data, length, record, record_bytes, out, capacity);
}

// The settings and the record under which the compression stage writes `stream` again from `data`. The record goes
// into a cell of the temporary tier at `*record`, which the caller gives back. Returns the record's bytes, or -1 where
// the stage does not write the stream again
static long long hdf5_codec_found(const Hdf5Filter *filter, const unsigned char *data, embed_word length,
                                  const unsigned char *stream, unsigned long long stream_bytes,
                                  unsigned long long *settings, unsigned char **record, unsigned char *scratch)
{
    *settings = 0ULL;
    *record = EMBED_NULL;
    if (filter->identifier == HDF5_FILTER_DEFLATE)
    {
        DeflateZlibRecipe recipe = {0u, 0u, 0u, 0u};
        if (!deflate_zlib_found(data, length, stream, stream_bytes, &recipe))
        {
            return -1LL;
        }
        *settings = (unsigned long long)recipe.level | ((unsigned long long)recipe.memory_level << 8u) |
                    ((unsigned long long)recipe.window_bits << 16u) | ((unsigned long long)recipe.strategy << 24u);
        return 0LL;
    }
    if (filter->identifier == HDF5_FILTER_ZSTD)
    {
        // the frame's header descriptor, after its magic number, marks the checksum with its bit 2 (RFC 8878)
        const int level = hdf5_zstd_level(filter);
        const unsigned int checksum = ((stream_bytes > 4ULL) && ((stream[4u] & 4u) != 0u)) ? 1u : 0u;
        if ((level < -32768) || (level > 32767))
        {
            return -1LL;
        }
        // each release of libzstd in turn, the first that writes the stream again
        for (unsigned int release = 0u; release < ZSTD_LIBZSTD_RELEASES; release += 1u)
        {
            const ZstdLibzstdRequest request = {
                data, length, EMBED_NULL, 0ULL, stream, stream_bytes, {level, checksum, release, 0u}};
            if (zstd_libzstd_encode(&request) == (long long)stream_bytes)
            {
                // Explicit cast lays the level 32768 above itself in 16 bits, where a level below 0 stays apart. The
                // checksum's bit and the release's bit go above it
                *settings = (unsigned long long)(level + 32768) | ((unsigned long long)checksum << 16u) |
                            ((unsigned long long)release << 17u);
                return 0LL;
            }
        }
        return -1LL;
    }
    long long held = -1LL;
    if (filter->identifier == HDF5_FILTER_BLOSC)
    {
        const BloscParseRequest counted = {stream, stream_bytes, hdf5_blosc_acceleration(filter), EMBED_NULL, 0ULL};
        held = blosc_parse(&counted);
    }
    else
    {
        held = hdf5_lz4_record(data, length, stream, stream_bytes, scratch, EMBED_NULL, 0ULL);
    }
    *record = (held >= 0LL) ? (unsigned char *)platform_cell_taken(
                                  (embed_word)held + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                            : EMBED_NULL;
    if (*record == EMBED_NULL)
    {
        return -1LL;
    }
    long long filled = -1LL;
    if (filter->identifier == HDF5_FILTER_BLOSC)
    {
        const BloscParseRequest parse = {stream, stream_bytes, hdf5_blosc_acceleration(filter), *record,
                                         (unsigned long long)held};
        filled = blosc_parse(&parse);
    }
    else
    {
        filled = hdf5_lz4_record(data, length, stream, stream_bytes, scratch, *record, (unsigned long long)held);
    }
    // the record must write the stream again from the data, byte for byte
    const long long again = (filled == held) ? hdf5_codec_written(filter->identifier, data, length, 0ULL, *record,
                                                                  (unsigned long long)held, scratch, stream_bytes)
                                             : -1LL;
    if ((again != (long long)stream_bytes) ||
        (EMBED_CALL(memor.cmp, MemoriaCfg, .src = scratch, .other = stream, .bytes = (embed_word)stream_bytes) != 0))
    {
        platform_cell_released(*record, platform_place_g_program_owner);
        *record = EMBED_NULL;
        return -1LL;
    }
    return held;
}

// the chunk's bytes as the pipeline gives them, the stored bytes. 1 where the pipeline writes the stored bytes again
// from the chunk, with the settings it needs in `settings`, `record` and `swapped`. The record is a cell of the
// temporary tier, which the caller gives back
static int hdf5_pipeline_found(const Hdf5Object *object, const unsigned char *chunk, embed_word chunk_bytes,
                               const unsigned char *stored, unsigned long long stored_bytes, unsigned int mask_bits,
                               unsigned long long *settings, unsigned char **record, long long *record_bytes,
                               unsigned int *swapped)
{
    // Two cells for the stages and one for the writes that check a record, each with room for the chunk or the stored
    // bytes. They end with this call
    const embed_word room =
        (((unsigned long long)chunk_bytes > stored_bytes) ? chunk_bytes : (embed_word)stored_bytes) + 8u;
    unsigned char *const first =
        (unsigned char *)platform_cell_taken(room, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const second =
        (unsigned char *)platform_cell_taken(room, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const scratch =
        (unsigned char *)platform_cell_taken(room, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = (first != EMBED_NULL) && (second != EMBED_NULL) && (scratch != EMBED_NULL);
    *settings = 0ULL;
    *record = EMBED_NULL;
    *record_bytes = 0LL;
    unsigned char *data = first;
    unsigned char *spare = second;
    embed_word length = chunk_bytes;
    if (ok)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = data, .src = chunk, .bytes = chunk_bytes);
    }
    // Fletcher-32 follows the compression where both run, and so its stream is the stored bytes less the checksum
    int fletcher_after = 0;
    for (unsigned int place = 0u; place < object->filter_count; place += 1u)
    {
        fletcher_after = fletcher_after || ((object->filters[place].identifier == HDF5_FILTER_FLETCHER) &&
                                            (((mask_bits >> place) & 1u) == 0u));
    }
    for (unsigned int place = 0u; ok && (place < object->filter_count); place += 1u)
    {
        const Hdf5Filter *const filter = &object->filters[place];
        if (((mask_bits >> place) & 1u) != 0u)
        {
            continue;
        }
        if (filter->identifier == HDF5_FILTER_SHUFFLE)
        {
            const unsigned int width = (filter->value_count > 0u) ? filter->values[0u] : object->element_bytes;
            hdf5_shuffle(data, length, spare, width);
        }
        else if (hdf5_codec_filter(filter->identifier))
        {
            const unsigned long long stream_bytes = stored_bytes - (fletcher_after ? HDF5_SEAL_BYTES : 0u);
            ok = (stored_bytes >= HDF5_SEAL_BYTES) && (*record == EMBED_NULL);
            *record_bytes =
                ok ? hdf5_codec_found(filter, data, length, stored, stream_bytes, settings, record, scratch) : -1LL;
            ok = (*record_bytes >= 0LL);
            if (ok)
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = spare, .src = stored, .bytes = (embed_word)stream_bytes);
                length = (embed_word)stream_bytes;
            }
        }
        else
        {
            // Fletcher-32 appends its sum, which libhdf5 stores low byte first or with its two halves swapped
            const embed_u32 computed = hdf5_fletcher32(data, length);
            const embed_u32 flipped = ((computed & 0x00FF00FFu) << 8u) | ((computed >> 8u) & 0x00FF00FFu);
            const embed_u32 kept = ((unsigned long long)length + HDF5_SEAL_BYTES == stored_bytes)
                                       ? (embed_u32)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &stored[length],
                                                               .width = MMGR_ENDIAN_32)
                                       : (computed + 1u);
            *swapped = (kept != computed) ? 1u : 0u;
            ok = (kept == computed) || (kept == flipped);
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = spare, .src = data, .bytes = length);
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &spare[length], .val = kept,
                             .width = MMGR_ENDIAN_32);
            length += HDF5_SEAL_BYTES;
        }
        unsigned char *const done = spare;
        spare = data;
        data = done;
    }
    ok = ok && ((unsigned long long)length == stored_bytes) &&
         (EMBED_CALL(memor.cmp, MemoriaCfg, .src = data, .other = stored, .bytes = length) == 0);
    platform_cell_released(first, platform_place_g_program_owner);
    platform_cell_released(second, platform_place_g_program_owner);
    platform_cell_released(scratch, platform_place_g_program_owner);
    if (!ok)
    {
        platform_cell_released(*record, platform_place_g_program_owner);
        *record = EMBED_NULL;
        *record_bytes = 0LL;
    }
    return ok;
}

int hdf5_bridge_chunk(Hdf5Gather *gather, const unsigned long long *origin, unsigned long long address,
                      const unsigned char *stored, unsigned long long stored_bytes, unsigned int mask_bits,
                      int filtered, const unsigned char *chunk)
{
    Hdf5Bridge *const bridge = gather->bridge;
    const Hdf5Object *const object = gather->object;
    const unsigned int last = object->rank - 1u;
    if (bridge->broken)
    {
        return 1;
    }
    unsigned long long settings = 0ULL;
    unsigned char *codec_record = EMBED_NULL;
    long long codec_bytes = 0LL;
    unsigned int swapped = 0u;
    const int written =
        filtered
            ? hdf5_pipeline_found(object, chunk, gather->chunk_bytes, stored, stored_bytes, mask_bits, &settings,
                                  &codec_record, &codec_bytes, &swapped)
            : ((stored_bytes == gather->chunk_bytes) &&
               (EMBED_CALL(memor.cmp, MemoriaCfg, .src = stored, .other = chunk, .bytes = gather->chunk_bytes) == 0));
    if (!written)
    {
        bridge->broken = 1;
        return 1;
    }
    const Hdf5Hole hole = {gather->file->base + address, stored_bytes, hdf5_parts_size(bridge)};
    int ok = platform_array_appended(&bridge->holes, &hole);
    for (unsigned int axis = 0u; ok && (axis <= last); axis += 1u)
    {
        ok = hdf5_part_number(bridge, origin[axis]);
    }
    ok = ok && hdf5_part_number(bridge, mask_bits) && hdf5_part_number(bridge, filtered ? 1ULL : 0ULL) &&
         hdf5_part_number(bridge, swapped) && hdf5_part_number(bridge, settings) &&
         hdf5_part_number(bridge, (unsigned long long)codec_bytes) &&
         hdf5_part_put(bridge, codec_record, (unsigned long long)codec_bytes);
    platform_cell_released(codec_record, platform_place_g_program_owner);
    // the chunk's bytes outside the dataset, row by row: each row's elements past the dataset
    const unsigned long long element = object->element_bytes;
    unsigned long long outside = 0ULL;
    Hdf5Rows rows;
    hdf5_rows_begun(&rows, last, object->chunk, origin, object->extent);
    while (rows.more)
    {
        outside += (object->chunk[last] - rows.inside) * element;
        hdf5_rows_next(&rows);
    }
    ok = ok && hdf5_part_number(bridge, outside);
    hdf5_rows_begun(&rows, last, object->chunk, origin, object->extent);
    const unsigned long long row_bytes = object->chunk[last] * element;
    while (ok && rows.more && (outside != 0ULL))
    {
        const unsigned long long inside_bytes = rows.inside * element;
        ok = hdf5_part_put(bridge, chunk + (rows.row * row_bytes) + inside_bytes, row_bytes - inside_bytes);
        hdf5_rows_next(&rows);
    }
    return ok ? 1 : hdf5_error(gather->file, "no memory for the bridge's record of a chunk");
}

static int hdf5_hole_order(const void *left, const void *right)
{
    const unsigned long long left_offset = ((const Hdf5Hole *)left)->offset;
    const unsigned long long right_offset = ((const Hdf5Hole *)right)->offset;
    return (left_offset < right_offset) ? -1 : ((left_offset > right_offset) ? 1 : 0);
}

int hdf5_bridge_side(const Hdf5File *file, const Hdf5Object *object, const Hdf5Bridge *bridge, EngineSideBytes *side,
                     EngineError *error)
{
    if (bridge->broken)
    {
        return 1;
    }
    const unsigned long long count = bridge->holes.count;
    const unsigned long long parts_bytes = hdf5_parts_size(bridge);
    // the sorted holes, the merge and the block end with this call: cells of the temporary tier
    Hdf5Hole *const sorted = (Hdf5Hole *)platform_cell_taken((embed_word)((count + 1ULL) * EMBED_SIZEOF(Hdf5Hole)),
                                                             platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    Hdf5Hole *const merge = (Hdf5Hole *)platform_cell_taken((embed_word)((count + 1ULL) * EMBED_SIZEOF(Hdf5Hole)),
                                                            platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const block = (unsigned char *)platform_cell_taken(
        (embed_word)HDF5_FILL_BLOCK, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = HDF5_BRIDGE_CHECK((sorted != EMBED_NULL) && (merge != EMBED_NULL) && (block != EMBED_NULL), file, error,
                               ENGINE_ERROR_RESOURCE);
    for (unsigned long long hole = 0ULL; ok && (hole < count); hole += 1ULL)
    {
        ok = HDF5_BRIDGE_CHECK(platform_array_read(&bridge->holes, hole, &sorted[hole]), file, error,
                               ENGINE_ERROR_RESOURCE);
    }
    if (ok && (count > 1ULL))
    {
        (void)EMBED_CALL(memor.sort, MemoriaCfg, .dst = sorted, .scratch = merge, .count = (embed_word)count,
                         .bytes = EMBED_SIZEOF(Hdf5Hole), .order = &hdf5_hole_order);
    }
    platform_cell_released(merge, platform_place_g_program_owner);
    // chunks that share bytes, or a hole past the file, leave the side empty, and the file has no bridge
    unsigned long long held = 0ULL;
    unsigned long long past = 0ULL;
    int apart = 1;
    for (unsigned long long hole = 0ULL; ok && apart && (hole < count); hole += 1ULL)
    {
        apart = (sorted[hole].offset >= past) && (sorted[hole].bytes <= (file->file_bytes - sorted[hole].offset));
        past = sorted[hole].offset + sorted[hole].bytes;
        held += sorted[hole].bytes;
    }
    const unsigned int rank = object->rank;
    const unsigned int filters = object->filter_count;
    const unsigned long long record_bytes = 8ULL * HDF5_RECORD_WORDS(rank, filters);
    const unsigned long long table_bytes = 8ULL * HDF5_HOLE_WORDS * count;
    const unsigned long long kept = file->file_bytes - held;
    ok = ok && (!apart || splice_side_cells(file->path, record_bytes + table_bytes + kept + parts_bytes, side, error));
    if (!ok || !apart)
    {
        platform_cell_released(sorted, platform_place_g_program_owner);
        platform_cell_released(block, platform_place_g_program_owner);
        return ok;
    }
    unsigned char *const record = side->bytes;
    hdf5_word_put(record, HDF5_WORD_RANK, rank);
    hdf5_word_put(record, HDF5_WORD_ELEMENT, object->element_bytes);
    hdf5_word_put(record, HDF5_WORD_BIG, object->big_endian ? 1ULL : 0ULL);
    hdf5_word_put(record, HDF5_WORD_FLAGS, object->chunk_flags);
    hdf5_word_put(record, HDF5_WORD_FILTERS, filters);
    hdf5_word_put(record, HDF5_WORD_HOLES, count);
    hdf5_word_put(record, HDF5_WORD_KEPT, kept);
    hdf5_word_put(record, HDF5_WORD_PARTS, parts_bytes);
    for (unsigned int axis = 0u; axis < rank; axis += 1u)
    {
        hdf5_word_put(record, HDF5_WORD_SIZES + axis, object->chunk[axis]);
        hdf5_word_put(record, HDF5_WORD_SIZES + rank + axis, object->extent[axis]);
    }
    for (unsigned int place = 0u; place < filters; place += 1u)
    {
        const Hdf5Filter *const filter = &object->filters[place];
        hdf5_word_put(record, HDF5_WORD_SIZES + (2u * rank) + (2u * place), filter->identifier);
        hdf5_word_put(record, HDF5_WORD_SIZES + (2u * rank) + (2u * place) + 1u,
                      (filter->value_count > 0u) ? filter->values[0u] : object->element_bytes);
    }
    unsigned char *const table = record + record_bytes;
    for (unsigned long long hole = 0ULL; hole < count; hole += 1ULL)
    {
        hdf5_word_put(table, (unsigned int)(HDF5_HOLE_WORDS * hole), sorted[hole].offset);
        hdf5_word_put(table, (unsigned int)((HDF5_HOLE_WORDS * hole) + 1ULL), sorted[hole].bytes);
        hdf5_word_put(table, (unsigned int)((HDF5_HOLE_WORDS * hole) + 2ULL), sorted[hole].part);
    }
    // One pass over the file in blocks: every byte into the CRC-32, and the bytes outside the holes into the side
    // bytes
    unsigned long long crc = 0ULL;
    unsigned char *const kept_at = table + table_bytes;
    unsigned long long out_at = 0ULL;
    unsigned long long hole = 0ULL;
    for (unsigned long long at = 0ULL; ok && (at < file->file_bytes);)
    {
        const unsigned long long left = file->file_bytes - at;
        const unsigned long long bytes = (left < HDF5_FILL_BLOCK) ? left : HDF5_FILL_BLOCK;
        const EngineFileRange range = {file->path, at, bytes, block};
        ok = HDF5_BRIDGE_CHECK(file->tools->read(&range) == (long long)bytes, file->path, error, ENGINE_ERROR_REQUEST);
        crc = ok ? zip_crc32_continue(crc, block, bytes) : crc;
        for (unsigned long long within = 0ULL; ok && (within < bytes);)
        {
            const unsigned long long position = at + within;
            while ((hole < count) && ((sorted[hole].offset + sorted[hole].bytes) <= position))
            {
                hole += 1ULL;
            }
            const int inside = (hole < count) && (sorted[hole].offset <= position);
            const unsigned long long run_end = inside ? (sorted[hole].offset + sorted[hole].bytes)
                                                      : ((hole < count) ? sorted[hole].offset : file->file_bytes);
            const unsigned long long run =
                ((run_end - position) < (bytes - within)) ? (run_end - position) : (bytes - within);
            if (!inside)
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = kept_at + out_at, .src = block + within,
                           .bytes = (embed_word)run);
                out_at += run;
            }
            within += run;
        }
        at += bytes;
    }
    platform_cell_released(sorted, platform_place_g_program_owner);
    platform_cell_released(block, platform_place_g_program_owner);
    ok = ok && HDF5_BRIDGE_CHECK(out_at == kept, file, error, ENGINE_ERROR_LOGIC);
    ok = ok && ((parts_bytes == 0ULL) ||
                HDF5_BRIDGE_CHECK(platform_text_read(&bridge->parts, 0ULL, kept_at + kept, parts_bytes), file, error,
                                  ENGINE_ERROR_RESOURCE));
    if (!ok)
    {
        splice_side_release(side);
        return 0;
    }
    side->pixel_stored[0] = HDF5_STORED_CHUNKS;
    side->member_bytes[0] = file->file_bytes;
    side->member_crc[0] = crc;
    return 1;
}

// The chunk at `origin` built again into `chunk` from the array and its bytes outside the dataset, `outside`, in the
// file's byte order. 1, or 0 where the chunk starts outside the dataset or takes more or fewer than the `outside_bytes`
static int hdf5_chunk_built(const unsigned char *record, const unsigned long long *origin, const unsigned char *pixels,
                            const unsigned char *outside, unsigned long long outside_bytes, unsigned char *chunk)
{
    const unsigned int rank = (unsigned int)hdf5_word(record, HDF5_WORD_RANK);
    const unsigned int last = rank - 1u;
    const unsigned long long element = hdf5_word(record, HDF5_WORD_ELEMENT);
    const int big = hdf5_word(record, HDF5_WORD_BIG) != 0ULL;
    unsigned long long sizes[ENGINE_ARRAY_RANK];
    unsigned long long extent[ENGINE_ARRAY_RANK];
    unsigned long long stride[ENGINE_ARRAY_RANK];
    for (unsigned int axis = 0u; axis <= last; axis += 1u)
    {
        sizes[axis] = hdf5_word(record, HDF5_WORD_SIZES + axis);
        extent[axis] = hdf5_word(record, HDF5_WORD_SIZES + rank + axis);
        if (origin[axis] >= extent[axis])
        {
            return 0;
        }
    }
    stride[last] = 1ULL;
    for (unsigned int axis = last; axis > 0u; axis -= 1u)
    {
        stride[axis - 1u] = stride[axis] * extent[axis];
    }
    const unsigned long long row_bytes = sizes[last] * element;
    unsigned long long outside_at = 0ULL;
    Hdf5Rows rows;
    hdf5_rows_begun(&rows, last, sizes, origin, extent);
    while (rows.more)
    {
        unsigned char *const row = chunk + (rows.row * row_bytes);
        unsigned long long from = 0ULL;
        for (unsigned int axis = 0u; axis <= last; axis += 1u)
        {
            from += (origin[axis] + ((axis < last) ? rows.position[axis] : 0ULL)) * stride[axis];
        }
        const unsigned long long inside_bytes = rows.inside * element;
        if (inside_bytes != 0ULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = row, .src = pixels + (from * element),
                       .bytes = (embed_word)inside_bytes);
        }
        for (unsigned long long at = 0ULL; big && (element > 1ULL) && (at < inside_bytes); at += element)
        {
            // each element read low byte first and written high byte first: one step of the swap an element
            const embed_u64 value =
                EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = row + at, .width = (mmgr_endian_width)element);
            (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = row + at, .val = value,
                             .width = (mmgr_endian_width)element);
        }
        if ((row_bytes - inside_bytes) > (outside_bytes - outside_at))
        {
            return 0;
        }
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = row + inside_bytes, .src = outside + outside_at,
                   .bytes = (embed_word)(row_bytes - inside_bytes));
        outside_at += row_bytes - inside_bytes;
        hdf5_rows_next(&rows);
    }
    return outside_at == outside_bytes;
}

// The chunk passed through the pipeline into `out`, in the order of the filters. The compression stage writes its
// stream from `settings` and the bytes of `codec_record`. Returns its bytes, or -1
static long long hdf5_chunk_filtered(const unsigned char *record, unsigned char *chunk, embed_word chunk_bytes,
                                     unsigned char *spare, unsigned long long mask_bits, unsigned long long swapped,
                                     unsigned long long settings, const unsigned char *codec_record,
                                     unsigned long long codec_bytes, unsigned char *out, unsigned long long out_bytes)
{
    const unsigned int rank = (unsigned int)hdf5_word(record, HDF5_WORD_RANK);
    const unsigned int filters = (unsigned int)hdf5_word(record, HDF5_WORD_FILTERS);
    unsigned char *data = chunk;
    unsigned char *other = spare;
    embed_word length = chunk_bytes;
    for (unsigned int place = 0u; place < filters; place += 1u)
    {
        const unsigned long long identifier = hdf5_word(record, HDF5_WORD_SIZES + (2u * rank) + (2u * place));
        const unsigned long long value = hdf5_word(record, HDF5_WORD_SIZES + (2u * rank) + (2u * place) + 1u);
        if (((mask_bits >> place) & 1ULL) != 0ULL)
        {
            continue;
        }
        if (identifier == HDF5_FILTER_SHUFFLE)
        {
            hdf5_shuffle(data, length, other, (unsigned int)value);
        }
        else if (hdf5_codec_filter(identifier))
        {
            const long long written =
                hdf5_codec_written(identifier, data, length, settings, codec_record, codec_bytes, other, out_bytes);
            if (written < 0LL)
            {
                return -1LL;
            }
            length = (embed_word)written;
        }
        else if ((identifier == HDF5_FILTER_FLETCHER) && (((unsigned long long)length + HDF5_SEAL_BYTES) <= out_bytes))
        {
            const embed_u32 computed = hdf5_fletcher32(data, length);
            const embed_u32 sum =
                (swapped != 0ULL) ? (((computed & 0x00FF00FFu) << 8u) | ((computed >> 8u) & 0x00FF00FFu)) : computed;
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = other, .src = data, .bytes = length);
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &other[length], .val = sum,
                             .width = MMGR_ENDIAN_32);
            length += HDF5_SEAL_BYTES;
        }
        else
        {
            return -1LL;
        }
        unsigned char *const done = other;
        other = data;
        data = done;
    }
    if ((unsigned long long)length != out_bytes)
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = data, .bytes = length);
    return (long long)length;
}

long long hdf5_member_write(const EngineSideBytes *side, unsigned long long leaf, const unsigned char *pixels,
                            unsigned long long pixel_bytes, unsigned char *out, unsigned long long capacity,
                            EngineError *error)
{
    if (!HDF5_BRIDGE_CHECK((side != EMBED_NULL) && (leaf < side->leaves), side, error, ENGINE_ERROR_REQUEST))
    {
        return -1LL;
    }
    if ((side->pixel_stored[leaf] & HDF5_STORED_CHUNKS) == 0ULL)
    {
        return splice_member_write(side, leaf, pixels, pixel_bytes, out, capacity, error);
    }
    const unsigned long long start = side->byte_start[leaf];
    const unsigned long long held = side->byte_start[leaf + 1ULL] - start;
    const unsigned char *const record = side->bytes + start;
    const unsigned long long whole = side->member_bytes[leaf];
    const unsigned int rank = (held >= (8ULL * HDF5_WORD_SIZES)) ? (unsigned int)hdf5_word(record, HDF5_WORD_RANK) : 0u;
    const unsigned int filters = (rank != 0u) ? (unsigned int)hdf5_word(record, HDF5_WORD_FILTERS) : 0u;
    const unsigned long long element = (rank != 0u) ? hdf5_word(record, HDF5_WORD_ELEMENT) : 0ULL;
    const unsigned long long count = (rank != 0u) ? hdf5_word(record, HDF5_WORD_HOLES) : 0ULL;
    const unsigned long long kept = (rank != 0u) ? hdf5_word(record, HDF5_WORD_KEPT) : 0ULL;
    const unsigned long long parts_bytes = (rank != 0u) ? hdf5_word(record, HDF5_WORD_PARTS) : 0ULL;
    const unsigned long long record_bytes = 8ULL * HDF5_RECORD_WORDS(rank, filters);
    // the record must name a rank and filters it holds, and bytes that the side holds
    int ok =
        HDF5_BRIDGE_CHECK((rank != 0u) && (rank <= ENGINE_ARRAY_RANK) && (filters <= HDF5_FILTERS) &&
                              (element >= 1ULL) && (element <= 8ULL) && (count <= whole) && (kept <= whole) &&
                              (whole <= capacity) && (out != EMBED_NULL) && (pixels != EMBED_NULL) &&
                              (record_bytes <= held) && (count <= ((held - record_bytes) / (8ULL * HDF5_HOLE_WORDS))) &&
                              (kept <= (held - record_bytes - (8ULL * HDF5_HOLE_WORDS * count))) &&
                              (parts_bytes == (held - record_bytes - (8ULL * HDF5_HOLE_WORDS * count) - kept)),
                          record, error, ENGINE_ERROR_LOGIC);
    unsigned long long chunk_bytes = element;
    unsigned long long samples = element;
    for (unsigned int axis = 0u; ok && (axis < rank); axis += 1u)
    {
        // each product stays under the chunk that a read takes, or under the pixels given, and so none wraps
        const unsigned long long side_of_chunk = hdf5_word(record, HDF5_WORD_SIZES + axis);
        const unsigned long long extent = hdf5_word(record, HDF5_WORD_SIZES + rank + axis);
        ok = HDF5_BRIDGE_CHECK((side_of_chunk != 0ULL) && (chunk_bytes <= (HDF5_LARGEST_CHUNK / side_of_chunk)) &&
                                   (extent != 0ULL) && (samples <= (pixel_bytes / extent)),
                               record, error, ENGINE_ERROR_LOGIC);
        chunk_bytes *= ok ? side_of_chunk : 1ULL;
        samples *= ok ? extent : 1ULL;
    }
    ok = ok && HDF5_BRIDGE_CHECK(samples == pixel_bytes, record, error, ENGINE_ERROR_LOGIC);
    if (!ok)
    {
        return -1LL;
    }
    const unsigned char *const table = record + record_bytes;
    const unsigned char *const kept_bytes = table + (8ULL * HDF5_HOLE_WORDS * count);
    const unsigned char *const parts = kept_bytes + kept;
    // the file's bytes outside the holes, laid at their offsets
    unsigned long long from = 0ULL;
    unsigned long long past = 0ULL;
    for (unsigned long long hole = 0ULL; ok && (hole <= count); hole += 1ULL)
    {
        const unsigned long long offset =
            (hole < count) ? hdf5_word(table, (unsigned int)(HDF5_HOLE_WORDS * hole)) : whole;
        const unsigned long long bytes =
            (hole < count) ? hdf5_word(table, (unsigned int)((HDF5_HOLE_WORDS * hole) + 1ULL)) : 0ULL;
        ok = HDF5_BRIDGE_CHECK((offset >= past) && (offset <= whole) && (bytes <= (whole - offset)) &&
                                   ((offset - past) <= (kept - from)),
                               table, error, ENGINE_ERROR_LOGIC);
        if (ok)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + past, .src = kept_bytes + from,
                       .bytes = (embed_word)(offset - past));
            from += offset - past;
            past = offset + bytes;
        }
    }
    ok = ok && HDF5_BRIDGE_CHECK(from == kept, table, error, ENGINE_ERROR_LOGIC);
    // the chunk and its spare end with this call: cells of the temporary tier
    const embed_word room = (embed_word)chunk_bytes + (embed_word)(chunk_bytes / 8u) + 1024u;
    unsigned char *const chunk =
        ok ? (unsigned char *)platform_cell_taken(room, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    unsigned char *const spare =
        ok ? (unsigned char *)platform_cell_taken(room, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    ok = ok && HDF5_BRIDGE_CHECK((chunk != EMBED_NULL) && (spare != EMBED_NULL), &room, error, ENGINE_ERROR_RESOURCE);
    for (unsigned long long hole = 0ULL; ok && (hole < count); hole += 1ULL)
    {
        const unsigned long long offset = hdf5_word(table, (unsigned int)(HDF5_HOLE_WORDS * hole));
        const unsigned long long bytes = hdf5_word(table, (unsigned int)((HDF5_HOLE_WORDS * hole) + 1ULL));
        unsigned long long at = hdf5_word(table, (unsigned int)((HDF5_HOLE_WORDS * hole) + 2ULL));
        unsigned long long origin[ENGINE_ARRAY_RANK] = {0ULL};
        // the part starts inside the parts, and so each place in it does too
        ok = HDF5_BRIDGE_CHECK(at <= parts_bytes, table, error, ENGINE_ERROR_LOGIC);
        if (!ok)
        {
            break;
        }
        for (unsigned int axis = 0u; ok && (axis < rank); axis += 1u)
        {
            ok = hdf5_number_get(parts, parts_bytes, &at, &origin[axis]);
        }
        unsigned long long mask_bits = 0ULL;
        unsigned long long filtered = 0ULL;
        unsigned long long swapped = 0ULL;
        unsigned long long settings = 0ULL;
        unsigned long long codec_bytes = 0ULL;
        unsigned long long outside = 0ULL;
        ok = ok && hdf5_number_get(parts, parts_bytes, &at, &mask_bits) &&
             hdf5_number_get(parts, parts_bytes, &at, &filtered) &&
             hdf5_number_get(parts, parts_bytes, &at, &swapped) &&
             hdf5_number_get(parts, parts_bytes, &at, &settings) &&
             hdf5_number_get(parts, parts_bytes, &at, &codec_bytes) && (codec_bytes <= (parts_bytes - at));
        const unsigned char *const codec_record = parts + at;
        at += ok ? codec_bytes : 0ULL;
        ok = ok && hdf5_number_get(parts, parts_bytes, &at, &outside);
        ok = HDF5_BRIDGE_CHECK(ok && (outside <= (parts_bytes - at)) && (outside <= chunk_bytes) &&
                                   (filtered || (bytes == chunk_bytes)) && (bytes <= room),
                               parts, error, ENGINE_ERROR_LOGIC);
        ok = ok && HDF5_BRIDGE_CHECK(hdf5_chunk_built(record, origin, pixels, parts + at, outside, chunk), parts, error,
                                     ENGINE_ERROR_LOGIC);
        if (ok)
        {
            if (filtered == 0ULL)
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + offset, .src = chunk, .bytes = (embed_word)bytes);
            }
            else
            {
                ok = HDF5_BRIDGE_CHECK(hdf5_chunk_filtered(record, chunk, (embed_word)chunk_bytes, spare, mask_bits,
                                                           swapped, settings, codec_record, codec_bytes, out + offset,
                                                           bytes) == (long long)bytes,
                                       parts, error, ENGINE_ERROR_LOGIC);
            }
        }
    }
    platform_cell_released(chunk, platform_place_g_program_owner);
    platform_cell_released(spare, platform_place_g_program_owner);
    return ok ? (long long)whole : -1LL;
}
