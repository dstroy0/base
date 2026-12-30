// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
#include "blosc.h"
#include "../../base/error_frame/error_note.h"
#include "../lz4/lz4.h"
#include "codecs/deflate/deflate.h"
#include "codecs/inflate/inflate.h"
#include "codecs/zstd/zstd_libzstd.h"
#include "endian/endian.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

#define BLOSC_HEADER_BYTES 16ULL
#define BLOSC_START_BYTES 4ULL
#define BLOSC_FORMAT_VERSION 2u
#define BLOSC_FORMAT_BLOSC2_FIRST 3u
#define BLOSC_FORMAT_BLOSC2_LAST 6u
#define BLOSC_CODEC_FORMAT_VERSION 1u
#define BLOSC_FLAG_SHUFFLE 0x01u
#define BLOSC_FLAG_COPIED 0x02u
#define BLOSC_FLAG_BIT_SHUFFLE 0x04u
#define BLOSC_FLAG_RESERVED 0x08u
#define BLOSC_FLAG_UNSPLIT 0x10u
#define BLOSC_CODEC_SHIFT 5u
#define BLOSC_CODEC_COUNT 5u
#define BLOSC_SPLIT_ELEMENT_BYTES_MAX 16ULL
#define BLOSC_SPLIT_ELEMENTS_MIN 128ULL
#define BLOSC_BUFFER_MAX (2147483647ULL - BLOSC_HEADER_BYTES)
#define BLOSC_BLOCK_MAX ((2147483647ULL - (255ULL * BLOSC_START_BYTES)) / 3ULL)
#define BLOSC_BIT_GROUP 8ULL
#define BLOSCLZ_FIELD_MASK 0x1Fu
#define BLOSCLZ_MATCH_SHIFT 5u
#define BLOSCLZ_LENGTH_EXTENDED 6ULL
#define BLOSCLZ_LENGTH_MINIMUM 3ULL
#define BLOSCLZ_EXTENSION_MORE 255u
#define BLOSCLZ_FAR_BASE 8191ULL
// zstd_wrap_compress of c-blosc: ZSTD_compress at the zstd level of each Blosc level from 1 to 9
#define BLOSC_LEVELS 9u
// The record's word of a zstd stream: the zstd level in its low byte, and the release of libzstd above it
#define BLOSC_ZSTD_RELEASE_SHIFT 8u
#define BLOSC_ZSTD_LEVEL_MASK 0xFFu
// zlib_wrap_compress of c-blosc: compress2, which takes deflateInit at these settings (zlib 1.3.1, compress.c)
#define BLOSC_ZLIB_MEMORY_LEVEL 8u
#define BLOSC_ZLIB_WINDOW_BITS 15u

typedef struct
{
    const unsigned char *chunk;
    unsigned long long chunk_bytes;
    unsigned char *out;
    unsigned long long total_bytes;
    unsigned long long block_bytes;
    unsigned long long element_bytes;
    unsigned int flags;
    unsigned long long streams_from;
    EngineBytesDecode stream_decode;
    unsigned char *shuffled;
} BloscChunk;

static const EngineCodec blosc_engine_codecs[BLOSC_CODEC_COUNT] = {
    ENGINE_CODEC_BLOSCLZ, ENGINE_CODEC_LZ4, ENGINE_CODEC_SNAPPY, ENGINE_CODEC_ZLIB, ENGINE_CODEC_ZSTD};

// zstd_wrap_compress of c-blosc 1.21: clevel * 2 - 1 below 9, and ZSTD_maxCLevel() at 9
static const int blosc_zstd_levels[BLOSC_LEVELS] = {1, 3, 5, 7, 9, 11, 13, 15, 22};

// The fields of a Blosc1 header, as the decode, the parse and the replay read them
typedef struct
{
    unsigned int flags;
    unsigned int codec;
    unsigned long long element_bytes;
    unsigned long long total_bytes;
    unsigned long long block_bytes;
    unsigned long long chunk_bytes;
    unsigned long long block_count;
    unsigned long long streams_from;
} BloscHead;

// The header of the `chunk_bytes` bytes at `chunk` read into `head`. The answer is 1 where its fields agree with each
// other and with the bytes, and 0 otherwise. A chunk of no bytes holds its header alone
static int blosc_head(const unsigned char *chunk, unsigned long long chunk_bytes, BloscHead *head)
{
    if (chunk_bytes < BLOSC_HEADER_BYTES)
    {
        return 0;
    }
    head->flags = chunk[2u];
    head->codec = head->flags >> BLOSC_CODEC_SHIFT;
    head->element_bytes = chunk[3u];
    head->total_bytes = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = chunk + 4u, .width = MMGR_ENDIAN_32);
    head->block_bytes = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = chunk + 8u, .width = MMGR_ENDIAN_32);
    const unsigned long long stated =
        EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = chunk + 12u, .width = MMGR_ENDIAN_32);
    head->chunk_bytes = stated;
    head->block_count = 0ULL;
    head->streams_from = BLOSC_HEADER_BYTES;
    const unsigned int both_shuffles = BLOSC_FLAG_SHUFFLE | BLOSC_FLAG_BIT_SHUFFLE;
    if ((chunk[0u] != BLOSC_FORMAT_VERSION) || (stated != chunk_bytes) || ((head->flags & BLOSC_FLAG_RESERVED) != 0u) ||
        ((head->flags & both_shuffles) == both_shuffles) || (head->element_bytes == 0ULL) ||
        (head->total_bytes > BLOSC_BUFFER_MAX))
    {
        return 0;
    }
    if (head->total_bytes == 0ULL)
    {
        return stated == BLOSC_HEADER_BYTES;
    }
    if ((head->block_bytes == 0ULL) || (head->block_bytes > head->total_bytes) || (head->block_bytes > BLOSC_BLOCK_MAX))
    {
        return 0;
    }
    if ((head->flags & BLOSC_FLAG_COPIED) != 0u)
    {
        return stated == (head->total_bytes + BLOSC_HEADER_BYTES);
    }
    head->block_count = (head->total_bytes + head->block_bytes - 1ULL) / head->block_bytes;
    head->streams_from = BLOSC_HEADER_BYTES + (head->block_count * BLOSC_START_BYTES);
    return (chunk[1u] == BLOSC_CODEC_FORMAT_VERSION) && (head->codec < BLOSC_CODEC_COUNT) &&
           (head->block_count <= ((stated - BLOSC_HEADER_BYTES) / BLOSC_START_BYTES));
}

// The bytes of block `block` and its count of streams. A full block of small elements splits into a stream for each
// byte of an element. The answer is the bytes, or 0 for a split block whose bytes hold no whole count of elements
static unsigned long long blosc_block_shape(unsigned int flags, unsigned long long element_bytes,
                                            unsigned long long total_bytes, unsigned long long block_bytes,
                                            unsigned long long block, unsigned long long *streams)
{
    const unsigned long long remaining = total_bytes - (block * block_bytes);
    const int partial = remaining < block_bytes;
    const unsigned long long bytes = partial ? remaining : block_bytes;
    const int split = ((flags & BLOSC_FLAG_UNSPLIT) == 0u) && (element_bytes <= BLOSC_SPLIT_ELEMENT_BYTES_MAX) &&
                      ((bytes / element_bytes) >= BLOSC_SPLIT_ELEMENTS_MIN) && !partial;
    *streams = split ? element_bytes : 1ULL;
    return (split && ((bytes % element_bytes) != 0ULL)) ? 0ULL : bytes;
}

// The shuffle of a block of `bytes` bytes: 1 for the byte shuffle, 2 for the bit shuffle, 0 for none
static unsigned int blosc_shuffle_kind(unsigned int flags, unsigned long long element_bytes, unsigned long long bytes)
{
    const int byte_shuffled = ((flags & BLOSC_FLAG_SHUFFLE) != 0u) && (element_bytes > 1ULL);
    const int bit_shuffled = ((flags & BLOSC_FLAG_BIT_SHUFFLE) != 0u) && (bytes >= element_bytes);
    return byte_shuffled ? 1u : (bit_shuffled ? 2u : 0u);
}

static unsigned long long blosc_transpose(unsigned long long word)
{
    const unsigned long long first = (word ^ (word >> 7u)) & 0x00AA00AA00AA00AAULL;
    const unsigned long long paired = word ^ first ^ (first << 7u);
    const unsigned long long second = (paired ^ (paired >> 14u)) & 0x0000CCCC0000CCCCULL;
    const unsigned long long quartered = paired ^ second ^ (second << 14u);
    const unsigned long long third = (quartered ^ (quartered >> 28u)) & 0x00000000F0F0F0F0ULL;
    return quartered ^ third ^ (third << 28u);
}

static void blosc_byte_unshuffle(const unsigned char *shuffled, unsigned char *out, unsigned long long bytes,
                                 unsigned long long element_bytes)
{
    const unsigned long long elements = bytes / element_bytes;
    for (unsigned long long lane = 0ULL; lane < element_bytes; lane += 1ULL)
    {
        const unsigned char *const plane = shuffled + (lane * elements);
        for (unsigned long long element = 0ULL; element < elements; element += 1ULL)
        {
            out[(element * element_bytes) + lane] = plane[element];
        }
    }
    const unsigned long long total_bytes = elements * element_bytes;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + total_bytes, .src = shuffled + total_bytes,
               .bytes = (embed_word)(bytes - total_bytes));
}

static void blosc_bit_unshuffle(const unsigned char *shuffled, unsigned char *out, unsigned long long bytes,
                                unsigned long long element_bytes)
{
    const unsigned long long elements = bytes / element_bytes;
    if ((elements % BLOSC_BIT_GROUP) != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = shuffled, .bytes = (embed_word)bytes);
        return;
    }
    const unsigned long long row_bytes = elements / BLOSC_BIT_GROUP;
    for (unsigned long long lane = 0ULL; lane < element_bytes; lane += 1ULL)
    {
        const unsigned char *const rows = shuffled + (lane * BLOSC_BIT_GROUP * row_bytes);
        for (unsigned long long group = 0ULL; group < row_bytes; group += 1ULL)
        {
            unsigned long long gathered = 0ULL;
            for (unsigned long long bit = 0ULL; bit < BLOSC_BIT_GROUP; bit += 1ULL)
            {
                gathered |= (unsigned long long)rows[(bit * row_bytes) + group] << (bit * 8ULL);
            }
            const unsigned long long transposed = blosc_transpose(gathered);
            unsigned char *const lanes = out + (group * BLOSC_BIT_GROUP * element_bytes) + lane;
            for (unsigned long long element = 0ULL; element < BLOSC_BIT_GROUP; element += 1ULL)
            {
                lanes[element * element_bytes] = (unsigned char)((transposed >> (element * 8ULL)) & 0xFFULL);
            }
        }
    }
    const unsigned long long total_bytes = elements * element_bytes;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + total_bytes, .src = shuffled + total_bytes,
               .bytes = (embed_word)(bytes - total_bytes));
}

static int blosc_stream(const BloscChunk *chunk, unsigned long long *at, unsigned char *target,
                        unsigned long long stream_bytes)
{
    if ((*at > chunk->chunk_bytes) || ((chunk->chunk_bytes - *at) < BLOSC_START_BYTES))
    {
        return 0;
    }
    const unsigned long long packed_bytes =
        EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = chunk->chunk + *at, .width = MMGR_ENDIAN_32);
    const unsigned long long packed_from = *at + BLOSC_START_BYTES;
    if (packed_bytes > (chunk->chunk_bytes - packed_from))
    {
        return 0;
    }
    *at = packed_from + packed_bytes;
    if (packed_bytes == stream_bytes)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = target, .src = chunk->chunk + packed_from,
                   .bytes = (embed_word)stream_bytes);
        return 1;
    }
    const EngineBytesRequest inner = {chunk->chunk + packed_from, packed_bytes, target, stream_bytes};
    return chunk->stream_decode(&inner) == (long long)stream_bytes;
}

static int blosc_block(const BloscChunk *chunk, unsigned long long block)
{
    const unsigned long long start =
        EMBED_CALL(parva_extremitas.rd, EndianCfg,
                   .src = chunk->chunk + BLOSC_HEADER_BYTES + (block * BLOSC_START_BYTES), .width = MMGR_ENDIAN_32);
    if ((start < chunk->streams_from) || (start >= chunk->chunk_bytes))
    {
        return 0;
    }
    const unsigned long long offset = block * chunk->block_bytes;
    const unsigned long long element_bytes = chunk->element_bytes;
    unsigned long long streams = 1ULL;
    const unsigned long long bytes =
        blosc_block_shape(chunk->flags, element_bytes, chunk->total_bytes, chunk->block_bytes, block, &streams);
    if (bytes == 0ULL)
    {
        return 0;
    }
    const unsigned int kind = blosc_shuffle_kind(chunk->flags, element_bytes, bytes);
    const int byte_shuffled = kind == 1u;
    const int bit_shuffled = kind == 2u;
    // a shuffled block decodes into the scratch cell first, and a chunk with no such cell has no decode
    if ((byte_shuffled || bit_shuffled) && (chunk->shuffled == EMBED_NULL))
    {
        return 0;
    }
    unsigned char *const destination = chunk->out + offset;
    unsigned char *const target = (byte_shuffled || bit_shuffled) ? chunk->shuffled : destination;
    const unsigned long long stream_bytes = bytes / streams;
    unsigned long long at = start;
    for (unsigned long long stream = 0ULL; stream < streams; stream += 1ULL)
    {
        if (!blosc_stream(chunk, &at, target + (stream * stream_bytes), stream_bytes))
        {
            return 0;
        }
    }
    if (byte_shuffled)
    {
        blosc_byte_unshuffle(target, destination, bytes, element_bytes);
    }
    else if (bit_shuffled)
    {
        blosc_bit_unshuffle(target, destination, bytes, element_bytes);
    }
    return 1;
}

long long blosc_decode(const BloscDecodeRequest *request)
{
    if (request->bytes.in_bytes < BLOSC_HEADER_BYTES)
    {
        return ENGINE_BYTES_ERROR;
    }
    const EngineBytesRequest *const bytes = &request->bytes;
    const unsigned char *const header = bytes->in;
    const unsigned int version = header[0u];
    if ((version >= BLOSC_FORMAT_BLOSC2_FIRST) && (version <= BLOSC_FORMAT_BLOSC2_LAST))
    {
        {
            EngineNote engine_note;
            engine_note_begun(&engine_note);
            mmgr_line_put(&engine_note.line, "blosc: errored on a Blosc2 chunk (format version ");
            mmgr_line_decimal(&engine_note.line, version, 1u);
            mmgr_line_put(&engine_note.line, "); only Blosc1 chunks, format version 2, are decoded");
            mmgr_line_ch(&engine_note.line, '\n');
            engine_note_written(&engine_note);
        }
        return ENGINE_BYTES_ERROR;
    }
    BloscHead head;
    if (!blosc_head(header, bytes->in_bytes, &head))
    {
        return ENGINE_BYTES_ERROR;
    }
    const unsigned int flags = head.flags;
    const unsigned long long element_bytes = head.element_bytes;
    const unsigned long long total_bytes = head.total_bytes;
    const unsigned long long block_bytes = head.block_bytes;
    const unsigned long long chunk_bytes = head.chunk_bytes;
    if (total_bytes == 0ULL)
    {
        return 0LL;
    }
    if (total_bytes > bytes->out_capacity)
    {
        return ENGINE_BYTES_ERROR;
    }
    if ((flags & BLOSC_FLAG_COPIED) != 0u)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = bytes->out, .src = header + BLOSC_HEADER_BYTES,
                   .bytes = (embed_word)total_bytes);
        return (long long)total_bytes;
    }
    const EngineBytesDecode stream_decode = request->decode[blosc_engine_codecs[head.codec]];
    const unsigned long long block_count = head.block_count;
    if (stream_decode == EMBED_NULL)
    {
        return ENGINE_BYTES_ERROR;
    }
    const unsigned int both_shuffles = BLOSC_FLAG_SHUFFLE | BLOSC_FLAG_BIT_SHUFFLE;
    const int shuffled = (flags & both_shuffles) != 0u;
    unsigned char *const scratch =
        shuffled ? (unsigned char *)platform_cell_taken((embed_word)block_bytes, platform_place_g_program_owner,
                                                        PLATFORM_TIER_TEMPORARY)
                 : EMBED_NULL;
    if (shuffled && (scratch == EMBED_NULL))
    {
        return ENGINE_BYTES_ERROR;
    }
    const BloscChunk chunk = {header,        chunk_bytes, bytes->out,        total_bytes,   block_bytes,
                              element_bytes, flags,       head.streams_from, stream_decode, scratch};
    int decoded = 1;
    for (unsigned long long block = 0ULL; decoded && (block < block_count); block += 1ULL)
    {
        decoded = blosc_block(&chunk, block);
    }
    platform_cell_released(scratch, platform_place_g_program_owner);
    if (!decoded)
    {
        EMBED_CALL(memor.set, MemoriaCfg, .dst = bytes->out, .bytes = (embed_word)total_bytes, .val = 0);
        return ENGINE_BYTES_ERROR;
    }
    return (long long)total_bytes;
}

static void blosc_match_copy(unsigned char *out, unsigned long long written, unsigned long long distance,
                             unsigned long long length)
{
    unsigned char *const to = out + written;
    const unsigned char *const from = to - distance;
    if (distance >= length)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = to, .src = from, .bytes = (embed_word)length);
        return;
    }
    for (unsigned long long step = 0ULL; step < length; step += 1ULL)
    {
        to[step] = from[step];
    }
}

long long blosclz_decode(const EngineBytesRequest *request)
{
    const unsigned char *const in = request->in;
    const unsigned long long in_bytes = request->in_bytes;
    unsigned char *const out = request->out;
    const unsigned long long capacity = request->out_capacity;
    if (in_bytes == 0ULL)
    {
        return 0LL;
    }
    unsigned long long at = 1ULL;
    unsigned long long written = 0ULL;
    unsigned int control = in[0u] & BLOSCLZ_FIELD_MASK;
    for (;;)
    {
        if (control <= BLOSCLZ_FIELD_MASK)
        {
            const unsigned long long literal = (unsigned long long)control + 1ULL;
            if ((literal > (capacity - written)) || (literal > (in_bytes - at)))
            {
                return ENGINE_BYTES_ERROR;
            }
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + written, .src = in + at, .bytes = (embed_word)literal);
            written += literal;
            at += literal;
            if (at >= in_bytes)
            {
                return (long long)written;
            }
            control = in[at];
            at += 1ULL;
            continue;
        }
        unsigned long long length = (unsigned long long)(control >> BLOSCLZ_MATCH_SHIFT) - 1ULL;
        const unsigned int near_high = control & BLOSCLZ_FIELD_MASK;
        if (length == BLOSCLZ_LENGTH_EXTENDED)
        {
            unsigned int extension = BLOSCLZ_EXTENSION_MORE;
            while (extension == BLOSCLZ_EXTENSION_MORE)
            {
                if ((at + 1ULL) >= in_bytes)
                {
                    return ENGINE_BYTES_ERROR;
                }
                extension = in[at];
                at += 1ULL;
                length += extension;
            }
        }
        else if ((at + 1ULL) >= in_bytes)
        {
            return ENGINE_BYTES_ERROR;
        }
        const unsigned int code = in[at];
        at += 1ULL;
        length += BLOSCLZ_LENGTH_MINIMUM;
        unsigned long long distance = ((unsigned long long)near_high << 8u) + code + 1ULL;
        if ((code == BLOSCLZ_EXTENSION_MORE) && (near_high == BLOSCLZ_FIELD_MASK))
        {
            if ((at + 1ULL) >= in_bytes)
            {
                return ENGINE_BYTES_ERROR;
            }
            distance = EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = in + at, .width = MMGR_ENDIAN_16) +
                       BLOSCLZ_FAR_BASE + 1ULL;
            at += 2ULL;
        }
        if ((length > (capacity - written)) || (distance > written) || (at >= in_bytes))
        {
            return ENGINE_BYTES_ERROR;
        }
        control = in[at];
        at += 1ULL;
        blosc_match_copy(out, written, distance, length);
        written += length;
    }
}

// The forward byte shuffle of blosc_byte_unshuffle: each byte of an element into the plane of its place
static void blosc_byte_shuffle(const unsigned char *in, unsigned char *shuffled, unsigned long long bytes,
                               unsigned long long element_bytes)
{
    const unsigned long long elements = bytes / element_bytes;
    for (unsigned long long lane = 0ULL; lane < element_bytes; lane += 1ULL)
    {
        unsigned char *const plane = shuffled + (lane * elements);
        for (unsigned long long element = 0ULL; element < elements; element += 1ULL)
        {
            plane[element] = in[(element * element_bytes) + lane];
        }
    }
    const unsigned long long total_bytes = elements * element_bytes;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = shuffled + total_bytes, .src = in + total_bytes,
               .bytes = (embed_word)(bytes - total_bytes));
}

// The forward bit shuffle of blosc_bit_unshuffle. The transpose of an 8 by 8 bit matrix is its own inverse, and so the
// same groups go back through it
static void blosc_bit_shuffle(const unsigned char *in, unsigned char *shuffled, unsigned long long bytes,
                              unsigned long long element_bytes)
{
    const unsigned long long elements = bytes / element_bytes;
    if ((elements % BLOSC_BIT_GROUP) != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = shuffled, .src = in, .bytes = (embed_word)bytes);
        return;
    }
    const unsigned long long row_bytes = elements / BLOSC_BIT_GROUP;
    for (unsigned long long lane = 0ULL; lane < element_bytes; lane += 1ULL)
    {
        unsigned char *const rows = shuffled + (lane * BLOSC_BIT_GROUP * row_bytes);
        for (unsigned long long group = 0ULL; group < row_bytes; group += 1ULL)
        {
            const unsigned char *const lanes = in + (group * BLOSC_BIT_GROUP * element_bytes) + lane;
            unsigned long long gathered = 0ULL;
            for (unsigned long long element = 0ULL; element < BLOSC_BIT_GROUP; element += 1ULL)
            {
                gathered |= (unsigned long long)lanes[element * element_bytes] << (element * 8ULL);
            }
            const unsigned long long transposed = blosc_transpose(gathered);
            for (unsigned long long bit = 0ULL; bit < BLOSC_BIT_GROUP; bit += 1ULL)
            {
                rows[(bit * row_bytes) + group] = (unsigned char)((transposed >> (bit * 8ULL)) & 0xFFULL);
            }
        }
    }
    const unsigned long long total_bytes = elements * element_bytes;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = shuffled + total_bytes, .src = in + total_bytes,
               .bytes = (embed_word)(bytes - total_bytes));
}

// The bytes of a blosclz match after its control byte. They are the bytes that extend its length, then its near
// distance, then its far distance where it has one. 0 where the stream ends before them
static unsigned long long blosclz_match_bytes(const unsigned char *in, unsigned long long in_bytes,
                                              unsigned long long at, unsigned int control, unsigned long long *length,
                                              unsigned long long *distance)
{
    const unsigned long long from = at;
    *length = (unsigned long long)(control >> BLOSCLZ_MATCH_SHIFT) - 1ULL;
    const unsigned int near_high = control & BLOSCLZ_FIELD_MASK;
    if (*length == BLOSCLZ_LENGTH_EXTENDED)
    {
        unsigned int extension = BLOSCLZ_EXTENSION_MORE;
        while (extension == BLOSCLZ_EXTENSION_MORE)
        {
            if (at >= in_bytes)
            {
                return 0ULL;
            }
            extension = in[at];
            at += 1ULL;
            *length += extension;
        }
    }
    if (at >= in_bytes)
    {
        return 0ULL;
    }
    const unsigned int code = in[at];
    at += 1ULL;
    *length += BLOSCLZ_LENGTH_MINIMUM;
    *distance = ((unsigned long long)near_high << 8u) + code + 1ULL;
    if ((code == BLOSCLZ_EXTENSION_MORE) && (near_high == BLOSCLZ_FIELD_MASK))
    {
        if ((in_bytes - at) < 2ULL)
        {
            return 0ULL;
        }
        *distance = EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = in + at, .width = MMGR_ENDIAN_16) +
                    BLOSCLZ_FAR_BASE + 1ULL;
        at += 2ULL;
    }
    return at - from;
}

// The parse of a blosclz stream, which blosclz_replay writes again from the bytes it decodes to. The record is the
// stream with the bytes of its literals taken out. Those bytes are the data's own bytes at the place of the output.
// The record into `record`, or its count of bytes alone where `record` is EMBED_NULL. The stream must decode to
// `out_bytes` bytes. Returns the record's bytes, or ENGINE_BYTES_ERROR
static long long blosclz_parse(const unsigned char *in, unsigned long long in_bytes, unsigned long long out_bytes,
                               unsigned char *record, unsigned long long capacity)
{
    if ((in_bytes == 0ULL) || ((record != EMBED_NULL) && (capacity < 1ULL)))
    {
        return (in_bytes == out_bytes) ? 0LL : ENGINE_BYTES_ERROR;
    }
    unsigned long long kept = 1ULL;
    if (record != EMBED_NULL)
    {
        record[0u] = in[0u];
    }
    unsigned long long at = 1ULL;
    unsigned long long written = 0ULL;
    unsigned int control = in[0u] & BLOSCLZ_FIELD_MASK;
    for (;;)
    {
        unsigned long long taken = 0ULL;
        if (control <= BLOSCLZ_FIELD_MASK)
        {
            const unsigned long long literal = (unsigned long long)control + 1ULL;
            if ((literal > (out_bytes - written)) || (literal > (in_bytes - at)))
            {
                return ENGINE_BYTES_ERROR;
            }
            written += literal;
            at += literal;
            if (at == in_bytes)
            {
                return (written == out_bytes) ? (long long)kept : ENGINE_BYTES_ERROR;
            }
        }
        else
        {
            unsigned long long length = 0ULL;
            unsigned long long distance = 0ULL;
            taken = blosclz_match_bytes(in, in_bytes, at, control, &length, &distance);
            if ((taken == 0ULL) || (length > (out_bytes - written)) || (distance > written) ||
                ((at + taken) >= in_bytes))
            {
                return ENGINE_BYTES_ERROR;
            }
            written += length;
        }
        // the match's bytes and the next control byte go into the record
        if ((record != EMBED_NULL) && ((taken + 1ULL) > (capacity - kept)))
        {
            return ENGINE_BYTES_ERROR;
        }
        if (record != EMBED_NULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = record + kept, .src = in + at,
                       .bytes = (embed_word)(taken + 1ULL));
        }
        kept += taken + 1ULL;
        at += taken;
        control = in[at];
        at += 1ULL;
    }
}

// A blosclz stream written again into `out` from its record and the `data_bytes` bytes it decodes to. `*record_used`
// takes the record's bytes that the stream read. Returns the stream's bytes, or ENGINE_BYTES_ERROR
static long long blosclz_replay(const unsigned char *data, unsigned long long data_bytes, const unsigned char *record,
                                unsigned long long record_bytes, unsigned long long *record_used, unsigned char *out,
                                unsigned long long capacity)
{
    *record_used = 0ULL;
    if (data_bytes == 0ULL)
    {
        return 0LL;
    }
    if ((record_bytes < 1ULL) || (capacity < 1ULL))
    {
        return ENGINE_BYTES_ERROR;
    }
    out[0u] = record[0u];
    unsigned long long kept = 1ULL;
    unsigned long long at = 1ULL;
    unsigned long long written = 0ULL;
    unsigned int control = record[0u] & BLOSCLZ_FIELD_MASK;
    for (;;)
    {
        unsigned long long taken = 0ULL;
        if (control <= BLOSCLZ_FIELD_MASK)
        {
            const unsigned long long literal = (unsigned long long)control + 1ULL;
            if ((literal > (data_bytes - written)) || (literal > (capacity - at)))
            {
                return ENGINE_BYTES_ERROR;
            }
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + at, .src = data + written, .bytes = (embed_word)literal);
            written += literal;
            at += literal;
            // the stream ends on the literal that reaches the end of the data, as the parse checks
            if (written == data_bytes)
            {
                *record_used = kept;
                return (long long)at;
            }
        }
        else
        {
            unsigned long long length = 0ULL;
            unsigned long long distance = 0ULL;
            taken = blosclz_match_bytes(record, record_bytes, kept, control, &length, &distance);
            if ((taken == 0ULL) || (length > (data_bytes - written)) || (distance > written))
            {
                return ENGINE_BYTES_ERROR;
            }
            written += length;
        }
        if (((taken + 1ULL) > (record_bytes - kept)) || ((taken + 1ULL) > (capacity - at)))
        {
            return ENGINE_BYTES_ERROR;
        }
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + at, .src = record + kept, .bytes = (embed_word)(taken + 1ULL));
        control = record[kept + taken];
        kept += taken + 1ULL;
        at += taken + 1ULL;
    }
}

// The zstd or zlib stream of the `plain_bytes` bytes at `plain` under the record's `word`, into `out`, `room` bytes
// at most. Where `against` is not EMBED_NULL, the writer holds the stream to it, and `out` may be EMBED_NULL. The
// answer is the stream's bytes, or a value below 0 where it differs or passes the room
static long long blosc_stream_coded(EngineCodec codec, unsigned int word, const unsigned char *plain,
                                    unsigned long long plain_bytes, unsigned char *out, unsigned long long room,
                                    const unsigned char *against, unsigned long long against_bytes)
{
    if (codec == ENGINE_CODEC_ZSTD)
    {
        // Explicit cast takes the zstd level of the word's low byte, 22 at most
        const ZstdLibzstdRecipe recipe = {(int)(word & BLOSC_ZSTD_LEVEL_MASK), 0u, word >> BLOSC_ZSTD_RELEASE_SHIFT,
                                          0u};
        const ZstdLibzstdRequest request = {plain, plain_bytes, out, room, against, against_bytes, recipe};
        return zstd_libzstd_encode(&request);
    }
    const DeflateZlibRecipe recipe = {word, BLOSC_ZLIB_MEMORY_LEVEL, BLOSC_ZLIB_WINDOW_BITS, DEFLATE_ZLIB_DEFAULT};
    const DeflateZlibRequest request = {plain, plain_bytes, out, room, against, against_bytes, recipe};
    return deflate_zlib_encode(&request);
}

// The record's word of the zstd or zlib stream of `packed` bytes at `stream`, whose `plain_bytes` bytes lie at
// `plain`. The search first tries `*found`, the word of the stream before, then each level of Blosc. A zstd stream
// tries each release of libzstd at each level. The answer is the word, which `*found` then holds, or 0 where none
// writes the stream again
static unsigned int blosc_stream_word(EngineCodec codec, const unsigned char *plain, unsigned long long plain_bytes,
                                      const unsigned char *stream, unsigned long long packed, unsigned int *found)
{
    if ((*found != 0u) &&
        (blosc_stream_coded(codec, *found, plain, plain_bytes, EMBED_NULL, 0ULL, stream, packed) == (long long)packed))
    {
        return *found;
    }
    const unsigned int releases = (codec == ENGINE_CODEC_ZSTD) ? ZSTD_LIBZSTD_RELEASES : 1u;
    for (unsigned int level = 0u; level < BLOSC_LEVELS; level += 1u)
    {
        for (unsigned int release = 0u; release < releases; release += 1u)
        {
            // Explicit cast takes a zstd level from 1 to 22
            const unsigned int word =
                (codec == ENGINE_CODEC_ZSTD)
                    ? ((unsigned int)blosc_zstd_levels[level] | (release << BLOSC_ZSTD_RELEASE_SHIFT))
                    : (level + 1u);
            if ((word != *found) && (blosc_stream_coded(codec, word, plain, plain_bytes, EMBED_NULL, 0ULL, stream,
                                                        packed) == (long long)packed))
            {
                *found = word;
                return word;
            }
        }
    }
    return 0u;
}

// The record's bytes `count` from `from` put at `*at`, or counted alone where the record is EMBED_NULL. 1, or 0 for no
// room
static int blosc_recorded(const BloscParseRequest *request, unsigned long long *at, const unsigned char *from,
                          unsigned long long count)
{
    if ((request->record != EMBED_NULL) && (count > (request->record_capacity - *at)))
    {
        return 0;
    }
    if ((request->record != EMBED_NULL) && (count != 0ULL))
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = request->record + *at, .src = from, .bytes = (embed_word)count);
    }
    *at += count;
    return 1;
}

long long blosc_parse(const BloscParseRequest *request)
{
    const unsigned char *const chunk = request->chunk;
    BloscHead head;
    if ((chunk == EMBED_NULL) || !blosc_head(chunk, request->chunk_bytes, &head))
    {
        return ENGINE_BYTES_ERROR;
    }
    const int copied = ((head.flags & BLOSC_FLAG_COPIED) != 0u) || (head.total_bytes == 0ULL);
    // a snappy stream has a parse of its own, which the record does not hold yet
    const EngineCodec codec = blosc_engine_codecs[(head.codec < BLOSC_CODEC_COUNT) ? head.codec : 0u];
    const int leveled = (codec == ENGINE_CODEC_ZSTD) || (codec == ENGINE_CODEC_ZLIB);
    if (!copied && (codec != ENGINE_CODEC_LZ4) && (codec != ENGINE_CODEC_BLOSCLZ) && !leveled)
    {
        return ENGINE_BYTES_ERROR;
    }
    unsigned long long at = 0ULL;
    int ok = blosc_recorded(request, &at, chunk, BLOSC_HEADER_BYTES) &&
             blosc_recorded(request, &at, chunk + BLOSC_HEADER_BYTES, head.streams_from - BLOSC_HEADER_BYTES);
    // a stream decoded and coded again by the fast compressor, to hold against the chunk's own
    const int tried = !copied && (codec == ENGINE_CODEC_LZ4) && (request->acceleration != 0u);
    // the plain block and its code again end with this call: cells of the temporary tier
    unsigned char *const plain =
        (tried || (!copied && leveled))
            ? (unsigned char *)platform_cell_taken((embed_word)head.block_bytes + 1u, platform_place_g_program_owner,
                                                   PLATFORM_TIER_TEMPORARY)
            : EMBED_NULL;
    // the word of the zstd or zlib stream before, which the next stream tries first
    unsigned int found = 0u;
    unsigned char *const again =
        tried ? (unsigned char *)platform_cell_taken((embed_word)head.block_bytes + 1u, platform_place_g_program_owner,
                                                     PLATFORM_TIER_TEMPORARY)
              : EMBED_NULL;
    ok = ok && (!tried || ((plain != EMBED_NULL) && (again != EMBED_NULL))) &&
         (copied || !leveled || (plain != EMBED_NULL));
    unsigned long long covered = 0ULL;
    for (unsigned long long block = 0ULL; ok && (block < head.block_count); block += 1ULL)
    {
        const unsigned long long start =
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = chunk + BLOSC_HEADER_BYTES + (block * BLOSC_START_BYTES),
                       .width = MMGR_ENDIAN_32);
        unsigned long long streams = 1ULL;
        const unsigned long long bytes =
            blosc_block_shape(head.flags, head.element_bytes, head.total_bytes, head.block_bytes, block, &streams);
        ok = (bytes != 0ULL) && (start >= head.streams_from) && (start <= head.chunk_bytes);
        const unsigned long long stream_bytes = ok ? (bytes / streams) : 0ULL;
        unsigned long long place = start;
        for (unsigned long long stream = 0ULL; ok && (stream < streams); stream += 1ULL)
        {
            ok = (head.chunk_bytes - place) >= BLOSC_START_BYTES;
            const unsigned long long packed =
                ok ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = chunk + place, .width = MMGR_ENDIAN_32) : 0ULL;
            ok = ok && blosc_recorded(request, &at, chunk + place, BLOSC_START_BYTES) &&
                 (packed <= (head.chunk_bytes - place - BLOSC_START_BYTES));
            place += BLOSC_START_BYTES;
            if (ok && leveled && (packed != stream_bytes))
            {
                // the stream's plain bytes, then the level and release that write it again from them
                const EngineBytesRequest decode = {chunk + place, packed, plain, stream_bytes};
                const long long decoded =
                    (codec == ENGINE_CODEC_ZSTD) ? zstd_decode(&decode) : inflate_zlib_decode(&decode);
                const unsigned int word =
                    (decoded == (long long)stream_bytes)
                        ? blosc_stream_word(codec, plain, stream_bytes, chunk + place, packed, &found)
                        : 0u;
                unsigned char bytes_of_word[4];
                (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes_of_word, .val = word,
                                 .width = MMGR_ENDIAN_32);
                ok = (word != 0u) && blosc_recorded(request, &at, bytes_of_word, BLOSC_START_BYTES);
            }
            else if (ok && (packed != stream_bytes))
            {
                int same = 0;
                if (tried)
                {
                    const EngineBytesRequest decode = {chunk + place, packed, plain, stream_bytes};
                    const Lz4FastRequest fast = {plain, stream_bytes, request->acceleration, again, packed};
                    same = (lz4_block_decode(&decode) == (long long)stream_bytes) &&
                           (lz4_block_fast(&fast) == (long long)packed) &&
                           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = again, .other = chunk + place,
                                       .bytes = (embed_word)packed) == 0);
                }
                unsigned char word[4];
                (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = word, .val = same ? request->acceleration : 0u,
                                 .width = MMGR_ENDIAN_32);
                ok = blosc_recorded(request, &at, word, BLOSC_START_BYTES);
                unsigned char *const into = (request->record != EMBED_NULL) ? (request->record + at) : EMBED_NULL;
                const unsigned long long room =
                    (request->record != EMBED_NULL) ? (request->record_capacity - at) : 0ULL;
                const Lz4ParseRequest parse = {chunk + place, packed, stream_bytes, into, room};
                const long long recorded = (!ok || same) ? 0LL
                                           : (codec == ENGINE_CODEC_LZ4)
                                               ? lz4_block_parse(&parse)
                                               : blosclz_parse(chunk + place, packed, stream_bytes, into, room);
                ok = ok && (recorded >= 0LL);
                at += ok ? (unsigned long long)recorded : 0ULL;
            }
            place += packed;
        }
        covered += ok ? (place - start) : 0ULL;
    }
    platform_cell_released(again, platform_place_g_program_owner);
    platform_cell_released(plain, platform_place_g_program_owner);
    // The replay writes each block at its start. The blocks of a coded chunk must thus lie over the bytes past the
    // starts, each byte once. The record then leaves out no byte of the chunk. A copied chunk has no blocks, and its
    // bytes past the header are its data
    ok = ok && (copied || (covered == (head.chunk_bytes - head.streams_from)));
    return ok ? (long long)at : ENGINE_BYTES_ERROR;
}

long long blosc_replay(const BloscReplayRequest *request)
{
    const unsigned char *const record = request->record;
    unsigned char *const out = request->out;
    BloscHead head;
    const unsigned long long stated =
        ((record != EMBED_NULL) && (request->record_bytes >= BLOSC_HEADER_BYTES))
            ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = record + 12u, .width = MMGR_ENDIAN_32)
            : 0ULL;
    int ok = (stated != 0ULL) && (out != EMBED_NULL) && (stated <= request->out_capacity) &&
             blosc_head(record, stated, &head) && (head.total_bytes == request->data_bytes);
    if (!ok)
    {
        return ENGINE_BYTES_ERROR;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = out, .bytes = (embed_word)stated, .val = 0);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = record, .bytes = (embed_word)BLOSC_HEADER_BYTES);
    if (((head.flags & BLOSC_FLAG_COPIED) != 0u) || (head.total_bytes == 0ULL))
    {
        if (head.total_bytes != 0ULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + BLOSC_HEADER_BYTES, .src = request->data,
                       .bytes = (embed_word)head.total_bytes);
        }
        return (request->record_bytes == BLOSC_HEADER_BYTES) ? (long long)stated : ENGINE_BYTES_ERROR;
    }
    unsigned long long at = head.streams_from;
    const EngineCodec codec = blosc_engine_codecs[head.codec];
    const int leveled = (codec == ENGINE_CODEC_ZSTD) || (codec == ENGINE_CODEC_ZLIB);
    ok = ((codec == ENGINE_CODEC_LZ4) || (codec == ENGINE_CODEC_BLOSCLZ) || leveled) && (request->record_bytes >= at);
    if (ok)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + BLOSC_HEADER_BYTES, .src = record + BLOSC_HEADER_BYTES,
                   .bytes = (embed_word)(at - BLOSC_HEADER_BYTES));
    }
    unsigned char *const shuffled =
        ok ? (unsigned char *)platform_cell_taken((embed_word)head.block_bytes, platform_place_g_program_owner,
                                                  PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    ok = ok && (shuffled != EMBED_NULL);
    for (unsigned long long block = 0ULL; ok && (block < head.block_count); block += 1ULL)
    {
        unsigned long long streams = 1ULL;
        const unsigned long long bytes =
            blosc_block_shape(head.flags, head.element_bytes, head.total_bytes, head.block_bytes, block, &streams);
        const unsigned long long start =
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = record + BLOSC_HEADER_BYTES + (block * BLOSC_START_BYTES),
                       .width = MMGR_ENDIAN_32);
        ok = (bytes != 0ULL) && (start >= head.streams_from) && (start <= stated);
        const unsigned char *const plain = request->data + (block * head.block_bytes);
        const unsigned int kind = ok ? blosc_shuffle_kind(head.flags, head.element_bytes, bytes) : 0u;
        if (kind == 1u)
        {
            blosc_byte_shuffle(plain, shuffled, bytes, head.element_bytes);
        }
        else if (kind == 2u)
        {
            blosc_bit_shuffle(plain, shuffled, bytes, head.element_bytes);
        }
        const unsigned char *const source = (kind != 0u) ? shuffled : plain;
        const unsigned long long stream_bytes = ok ? (bytes / streams) : 0ULL;
        unsigned long long place = start;
        for (unsigned long long stream = 0ULL; ok && (stream < streams); stream += 1ULL)
        {
            ok = ((request->record_bytes - at) >= BLOSC_START_BYTES) && ((stated - place) >= BLOSC_START_BYTES);
            const unsigned long long packed =
                ok ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = record + at, .width = MMGR_ENDIAN_32) : 0ULL;
            if (ok)
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + place, .src = record + at,
                           .bytes = (embed_word)BLOSC_START_BYTES);
            }
            at += BLOSC_START_BYTES;
            place += BLOSC_START_BYTES;
            ok = ok && (packed <= (stated - place));
            const unsigned char *const data = source + (stream * stream_bytes);
            if (ok && (packed == stream_bytes))
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + place, .src = data, .bytes = (embed_word)stream_bytes);
            }
            else if (ok && leveled)
            {
                ok = (request->record_bytes - at) >= BLOSC_START_BYTES;
                // Explicit cast takes the record's word of 32 bits
                const unsigned int word = ok ? (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg,
                                                                        .src = record + at, .width = MMGR_ENDIAN_32)
                                             : 0u;
                at += ok ? BLOSC_START_BYTES : 0ULL;
                ok = ok && (word != 0u) &&
                     (blosc_stream_coded(codec, word, data, stream_bytes, out + place, packed, EMBED_NULL, 0ULL) ==
                      (long long)packed);
            }
            else if (ok)
            {
                ok = (request->record_bytes - at) >= BLOSC_START_BYTES;
                const unsigned int acceleration =
                    ok ? (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = record + at,
                                                  .width = MMGR_ENDIAN_32)
                       : 0u;
                at += ok ? BLOSC_START_BYTES : 0ULL;
                unsigned long long used = 0ULL;
                const Lz4ReplayRequest replay = {data,  stream_bytes, record + at, request->record_bytes - at,
                                                 &used, out + place,  packed};
                const Lz4FastRequest fast = {data, stream_bytes, acceleration, out + place, packed};
                const long long written =
                    (codec == ENGINE_CODEC_BLOSCLZ)
                        ? ((acceleration == 0u) ? blosclz_replay(data, stream_bytes, record + at,
                                                                 request->record_bytes - at, &used, out + place, packed)
                                                : ENGINE_BYTES_ERROR)
                    : (acceleration != 0u) ? lz4_block_fast(&fast)
                                           : lz4_block_replay(&replay);
                ok = ok && (written == (long long)packed);
                at += (acceleration == 0u) ? used : 0ULL;
            }
            place += packed;
        }
    }
    platform_cell_released(shuffled, platform_place_g_program_owner);
    ok = ok && (at == request->record_bytes);
    return ok ? (long long)stated : ENGINE_BYTES_ERROR;
}
