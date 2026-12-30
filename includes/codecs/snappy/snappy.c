// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
#include "snappy.h"
#include "platform/platform.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "endian/endian.h"
#include "memoria_operor/memoria_operor.h"

#define SNAPPY_PREAMBLE_BYTES 5u
#define SNAPPY_LITERAL 0u
#define SNAPPY_COPY_ONE 1u
#define SNAPPY_COPY_TWO 2u
#define SNAPPY_LONG_LITERAL 60u

typedef struct
{
    const unsigned char *in;
    unsigned long long in_bytes;
    unsigned long long at;
    unsigned char *out;
    unsigned long long expected;
    unsigned long long written;
} SnappyWalk;

static int snappy_preamble(SnappyWalk *walk)
{
    unsigned long long value = 0ULL;
    for (unsigned int byte_count = 0u; byte_count < SNAPPY_PREAMBLE_BYTES; byte_count += 1u)
    {
        if (walk->at == walk->in_bytes)
        {
            return 0;
        }
        const unsigned int byte = walk->in[walk->at];
        walk->at += 1ULL;
        value |= (unsigned long long)(byte & 0x7Fu) << (7u * byte_count);
        if ((byte & 0x80u) == 0u)
        {
            walk->expected = value;
            return value <= 0xFFFFFFFFULL;
        }
    }
    return 0;
}

static int snappy_literal(SnappyWalk *walk, unsigned int tag)
{
    const unsigned int short_length = tag >> 2u;
    unsigned long long length = (unsigned long long)short_length + 1ULL;
    if (short_length >= SNAPPY_LONG_LITERAL)
    {
        const unsigned int length_bytes = short_length - (SNAPPY_LONG_LITERAL - 1u);
        if ((walk->in_bytes - walk->at) < length_bytes)
        {
            return 0;
        }
        length = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = walk->in + walk->at,
                            .width = (mmgr_endian_width)length_bytes) +
                 1ULL;
        walk->at += length_bytes;
    }
    if ((length > (walk->in_bytes - walk->at)) || (length > (walk->expected - walk->written)))
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = walk->out + walk->written, .src = walk->in + walk->at,
               .bytes = (embed_word)length);
    walk->at += length;
    walk->written += length;
    return 1;
}

static int snappy_copy(SnappyWalk *walk, unsigned int tag)
{
    const unsigned int type = tag & 3u;
    const unsigned int offset_bytes = (type == SNAPPY_COPY_ONE) ? 1u : ((type == SNAPPY_COPY_TWO) ? 2u : 4u);
    if ((walk->in_bytes - walk->at) < offset_bytes)
    {
        return 0;
    }
    // a read of each type's own fixed width folds to one load, where one read of the width as a value would not
    const unsigned char *const at = walk->in + walk->at;
    unsigned long long stored = 0ULL;
    if (type == SNAPPY_COPY_ONE)
    {
        stored = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_8);
    }
    else if (type == SNAPPY_COPY_TWO)
    {
        stored = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_16);
    }
    else
    {
        stored = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_32);
    }
    walk->at += offset_bytes;
    const unsigned long long offset =
        (type == SNAPPY_COPY_ONE) ? (((unsigned long long)(tag >> 5u) << 8u) | stored) : stored;
    const unsigned long long length = (type == SNAPPY_COPY_ONE) ? (4ULL + ((tag >> 2u) & 7u)) : ((tag >> 2u) + 1ULL);
    if ((offset == 0ULL) || (offset > walk->written) || (length > (walk->expected - walk->written)))
    {
        return 0;
    }
    unsigned char *const target = walk->out + walk->written;
    const unsigned char *const source = target - offset;
    if (offset >= length)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = target, .src = source, .bytes = (embed_word)length);
    }
    else
    {
        for (unsigned long long copied = 0ULL; copied < length; copied += 1ULL)
        {
            target[copied] = source[copied];
        }
    }
    walk->written += length;
    return 1;
}

long long snappy_decode(const EngineBytesRequest *request)
{
    SnappyWalk walk = {request->in, request->in_bytes, 0ULL, request->out, 0ULL, 0ULL};
    if (!snappy_preamble(&walk) || (walk.expected > request->out_capacity))
    {
        return ENGINE_BYTES_ERROR;
    }
    int ok = 1;
    while (ok && (walk.at < walk.in_bytes))
    {
        const unsigned int tag = walk.in[walk.at];
        walk.at += 1ULL;
        ok = ((tag & 3u) == SNAPPY_LITERAL) ? snappy_literal(&walk, tag) : snappy_copy(&walk, tag);
    }
    if (!ok || (walk.written != walk.expected))
    {
        if (walk.written != 0ULL)
        {
            EMBED_CALL(memor.set, MemoriaCfg, .dst = request->out, .bytes = (embed_word)walk.written, .val = 0);
        }
        return ENGINE_BYTES_ERROR;
    }
    return (long long)walk.written;
}

// The forms of a token in a record. A literal holds its length in the tag, or in 1 to 4 bytes after it. A copy holds
// its offset in 1, 2 or 4 bytes
#define SNAPPY_FORM_TAG 0u
#define SNAPPY_FORM_LITERAL_MOST 4u
#define SNAPPY_FORM_COPY_ONE 5u
#define SNAPPY_FORM_COPY_TWO 6u
#define SNAPPY_FORM_COPY_FOUR 7u
#define SNAPPY_FORM_BITS 3u
#define SNAPPY_FORM_MASK 7u
// A copy of the 1-byte form holds 4 to 11 bytes and an offset under 2048. The others hold 1 to 64 bytes
#define SNAPPY_COPY_ONE_LEAST 4ULL
#define SNAPPY_COPY_ONE_MOST 11ULL
#define SNAPPY_COPY_NEAR 2048ULL
#define SNAPPY_COPY_MOST 64ULL
// the most data that a stream's length names
#define SNAPPY_DATA_MOST 0xFFFFFFFFULL

// A writer of a stream's bytes, for the compressor and for the replay
typedef struct
{
    unsigned char *out;
    unsigned long long capacity;
    unsigned long long at;
    int ok;
} SnappyOut;

// `count` bytes of `value`, the least first
static void snappy_out_number(SnappyOut *out, unsigned long long value, unsigned int count)
{
    out->ok = out->ok && (count <= (out->capacity - out->at));
    if (out->ok)
    {
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = out->out + out->at, .val = value,
                         .width = (mmgr_endian_width)count);
        out->at += count;
    }
}

static void snappy_out_bytes(SnappyOut *out, const unsigned char *bytes, unsigned long long count)
{
    out->ok = out->ok && (count <= (out->capacity - out->at));
    if (out->ok && (count != 0ULL))
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out->out + out->at, .src = bytes, .bytes = (embed_word)count);
    }
    out->at += out->ok ? count : 0ULL;
}

// The length of the data as a varint in `count` bytes. Each byte but the last sets its top bit
static void snappy_out_length(SnappyOut *out, unsigned long long value, unsigned int count)
{
    for (unsigned int byte_count = 0u; byte_count < count; byte_count += 1u)
    {
        const unsigned long long more = ((byte_count + 1u) < count) ? 0x80ULL : 0ULL;
        snappy_out_number(out, (value & 0x7FULL) | more, 1u);
        value >>= 7u;
    }
    out->ok = out->ok && (value == 0ULL);
}

// A literal of `length` bytes from `bytes`, in the form `form`
static void snappy_out_literal(SnappyOut *out, unsigned int form, const unsigned char *bytes, unsigned long long length)
{
    const unsigned long long stored = length - 1ULL;
    if (form == SNAPPY_FORM_TAG)
    {
        snappy_out_number(out, (stored << 2u) | SNAPPY_LITERAL, 1u);
    }
    else
    {
        snappy_out_number(out, ((unsigned long long)(SNAPPY_LONG_LITERAL - 1u + form) << 2u) | SNAPPY_LITERAL, 1u);
        snappy_out_number(out, stored, form);
    }
    snappy_out_bytes(out, bytes, length);
}

// A copy of `length` bytes from `offset` back, in the form `form`
static void snappy_out_copy(SnappyOut *out, unsigned int form, unsigned long long offset, unsigned long long length)
{
    if (form == SNAPPY_FORM_COPY_ONE)
    {
        // the tag holds the length less 4 and the three high bits of the offset. The next byte holds its low bits
        const unsigned long long tag =
            SNAPPY_COPY_ONE | ((length - SNAPPY_COPY_ONE_LEAST) << 2u) | ((offset >> 8u) << 5u);
        snappy_out_number(out, tag | ((offset & 0xFFULL) << 8u), 2u);
    }
    else
    {
        const unsigned long long type = (form == SNAPPY_FORM_COPY_TWO) ? SNAPPY_COPY_TWO : 3ULL;
        snappy_out_number(out, type | ((length - 1ULL) << 2u), 1u);
        snappy_out_number(out, offset, (form == SNAPPY_FORM_COPY_TWO) ? 2u : 4u);
    }
}

// The reference compressor (snappy.cc of google/snappy). It codes each fragment of 2^16 bytes with a fresh table of
// 16-bit places. The search stops 15 bytes before the end of a fragment. The step of the search grows by one each 32
// misses
#define SNAPPY_FRAGMENT_BYTES 65536ULL
#define SNAPPY_MARGIN_BYTES 15ULL
#define SNAPPY_TABLE_BITS_LEAST 8u
#define SNAPPY_TABLE_BITS_NARROW 14u
#define SNAPPY_TABLE_BITS_WIDE 15u
#define SNAPPY_SKIP_FIRST 32u
#define SNAPPY_SKIP_SHIFT 5u
#define SNAPPY_MULTIPLIER 0x1E35A7BDu
// the reflected polynomial of CRC-32C
#define SNAPPY_CASTAGNOLI 0x82F63B78u
// A copy of 68 bytes or more takes 64 at a time. One of 65 to 67 takes 60 first, and so each part holds 4 at least
#define SNAPPY_COPY_CUT 68ULL
#define SNAPPY_COPY_SPLIT 60ULL
// A copy under 12 bytes takes the 1-byte offset where the offset is under 2048
#define SNAPPY_COPY_SHORT 12ULL

typedef struct
{
    const unsigned char *data;
    unsigned long long bytes;
    unsigned int hash;
    unsigned int table_bits;
    unsigned int castagnoli[256];
    unsigned short table[1u << SNAPPY_TABLE_BITS_WIDE];
} SnappyCompressor;

static unsigned int snappy_word(const SnappyCompressor *compressor, unsigned long long place)
{
    return (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = compressor->data + place,
                                    .width = MMGR_ENDIAN_32);
}

// The slot of four bytes in the table, by the release's hash
static unsigned int snappy_slot(const SnappyCompressor *compressor, unsigned int word)
{
    const unsigned int last = (1u << compressor->table_bits) - 1u;
    const unsigned int product = word * SNAPPY_MULTIPLIER;
    unsigned int slot = 0u;
    if (compressor->hash == SNAPPY_HASH_SHIFTED)
    {
        slot = product >> (32u - compressor->table_bits);
    }
    else if (compressor->hash == SNAPPY_HASH_MASKED)
    {
        slot = (product >> 18u) & last;
    }
    else if (compressor->hash == SNAPPY_HASH_MASKED_WIDE)
    {
        slot = (product >> 17u) & last;
    }
    else
    {
        // The CRC instruction takes the four bytes as its state and the byte mask of the table as its data. That mask
        // is twice the last slot, and so the slot is the CRC's masked bits less the lowest
        const unsigned int mask_bits = 2u * last;
        unsigned int state = word ^ mask_bits;
        for (unsigned int step = 0u; step < 4u; step += 1u)
        {
            state = compressor->castagnoli[state & 0xFFu] ^ (state >> 8u);
        }
        slot = (state & mask_bits) >> 1u;
    }
    return slot;
}

// The count of the bytes at `earlier` and at `at` that agree. The count stops at the end of the fragment. cellul.diff
// gives it a word at a time, as kcr_bytes_agree reads it. Its read passes its extent by a word less one byte. Thus the
// last few bytes go through it from copies with room after them
static unsigned long long snappy_agree(const SnappyCompressor *compressor, unsigned long long earlier,
                                       unsigned long long at)
{
    const unsigned long long limit = compressor->bytes - at;
    const unsigned long long over = MMGR_SWAR_BYTES - 1ULL;
    const unsigned long long in_place = (limit > over) ? (limit - over) : 0ULL;
    const unsigned long long agreed =
        EMBED_CALL(cellul.diff, CatenaFinitaCfg, .src = (const char *)&compressor->data[earlier],
                   .other = (const char *)&compressor->data[at], .cap = in_place);
    if ((agreed < in_place) || (in_place == limit))
    {
        return agreed;
    }
    char first[2u * MMGR_SWAR_BYTES] = {0};
    char second[2u * MMGR_SWAR_BYTES] = {0};
    const unsigned long long left = limit - in_place;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = first, .src = &compressor->data[earlier + in_place], .bytes = left);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = second, .src = &compressor->data[at + in_place], .bytes = left);
    return in_place + EMBED_CALL(cellul.diff, CatenaFinitaCfg, .src = first, .other = second, .cap = left);
}

// A literal in the form that the compressor writes: in the tag up to 60 bytes, else in the fewest bytes after it
static void snappy_literal_emitted(SnappyOut *out, const unsigned char *bytes, unsigned long long length)
{
    const unsigned long long stored = length - 1ULL;
    unsigned int form = SNAPPY_FORM_TAG;
    if (stored >= SNAPPY_LONG_LITERAL)
    {
        form = (stored < 0x100ULL) ? 1u : ((stored < 0x10000ULL) ? 2u : ((stored < 0x1000000ULL) ? 3u : 4u));
    }
    snappy_out_literal(out, form, bytes, length);
}

// A copy in the parts that the compressor writes, each in the 2-byte form but the last where the 1-byte form fits it
static void snappy_copy_emitted(SnappyOut *out, unsigned long long offset, unsigned long long length)
{
    while (length >= SNAPPY_COPY_CUT)
    {
        snappy_out_copy(out, SNAPPY_FORM_COPY_TWO, offset, SNAPPY_COPY_MOST);
        length -= SNAPPY_COPY_MOST;
    }
    if (length > SNAPPY_COPY_MOST)
    {
        snappy_out_copy(out, SNAPPY_FORM_COPY_TWO, offset, SNAPPY_COPY_SPLIT);
        length -= SNAPPY_COPY_SPLIT;
    }
    const int near = (length < SNAPPY_COPY_SHORT) && (offset < SNAPPY_COPY_NEAR);
    snappy_out_copy(out, near ? SNAPPY_FORM_COPY_ONE : SNAPPY_FORM_COPY_TWO, offset, length);
}

// One fragment, from a cleared table
static void snappy_fragment(SnappyCompressor *compressor, SnappyOut *out)
{
    const unsigned long long bytes = compressor->bytes;
    const int wide = (compressor->hash == SNAPPY_HASH_MASKED_WIDE) || (compressor->hash == SNAPPY_HASH_CRC_WIDE);
    const unsigned int most = wide ? SNAPPY_TABLE_BITS_WIDE : SNAPPY_TABLE_BITS_NARROW;
    unsigned int bits = SNAPPY_TABLE_BITS_LEAST;
    while ((bits < most) && ((1ULL << bits) < bytes))
    {
        bits += 1u;
    }
    compressor->table_bits = bits;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = compressor->table,
               .bytes = (embed_word)((1ULL << bits) * EMBED_SIZEOF(compressor->table[0])), .val = 0);
    unsigned long long emitted = 0ULL;
    if (bytes >= SNAPPY_MARGIN_BYTES)
    {
        const unsigned long long limit = bytes - SNAPPY_MARGIN_BYTES;
        unsigned long long place = 1ULL;
        unsigned int next_slot = snappy_slot(compressor, snappy_word(compressor, place));
        int searching = 1;
        while (searching && out->ok)
        {
            unsigned int skip = SNAPPY_SKIP_FIRST;
            unsigned long long next_place = place;
            unsigned long long candidate = 0ULL;
            int found = 0;
            while (!found)
            {
                place = next_place;
                const unsigned int slot = next_slot;
                const unsigned int step = skip >> SNAPPY_SKIP_SHIFT;
                skip += step;
                next_place = place + step;
                if (next_place > limit)
                {
                    break;
                }
                next_slot = snappy_slot(compressor, snappy_word(compressor, next_place));
                candidate = compressor->table[slot];
                compressor->table[slot] = (unsigned short)place;
                found = snappy_word(compressor, place) == snappy_word(compressor, candidate);
            }
            if (!found)
            {
                break;
            }
            snappy_literal_emitted(out, compressor->data + emitted, place - emitted);
            int matching = 1;
            while (matching && out->ok)
            {
                const unsigned long long matched =
                    SNAPPY_COPY_ONE_LEAST +
                    snappy_agree(compressor, candidate + SNAPPY_COPY_ONE_LEAST, place + SNAPPY_COPY_ONE_LEAST);
                snappy_copy_emitted(out, place - candidate, matched);
                place += matched;
                emitted = place;
                if (place >= limit)
                {
                    searching = 0;
                    break;
                }
                // the place before the match's end and the place at it both go into the table
                compressor->table[snappy_slot(compressor, snappy_word(compressor, place - 1ULL))] =
                    (unsigned short)(place - 1ULL);
                const unsigned int slot = snappy_slot(compressor, snappy_word(compressor, place));
                candidate = compressor->table[slot];
                compressor->table[slot] = (unsigned short)place;
                matching = snappy_word(compressor, place) == snappy_word(compressor, candidate);
            }
            if (searching)
            {
                place += 1ULL;
                next_slot = snappy_slot(compressor, snappy_word(compressor, place));
            }
        }
    }
    if (emitted < bytes)
    {
        snappy_literal_emitted(out, compressor->data + emitted, bytes - emitted);
    }
}

long long snappy_compress(const SnappyCompressRequest *request)
{
    if ((request->hash >= SNAPPY_HASHES) || (request->data_bytes > SNAPPY_DATA_MOST) ||
        ((request->data == EMBED_NULL) && (request->data_bytes != 0ULL)))
    {
        return ENGINE_BYTES_ERROR;
    }
    SnappyCompressor *const compressor = (SnappyCompressor *)platform_cell_cleared(
        1u, EMBED_SIZEOF(SnappyCompressor), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    if (compressor == EMBED_NULL)
    {
        return ENGINE_BYTES_ERROR;
    }
    // the table of CRC-32C by byte, one shift of the polynomial for each bit
    for (unsigned int index = 0u; index < 256u; index += 1u)
    {
        unsigned int value = index;
        for (unsigned int bit = 0u; bit < 8u; bit += 1u)
        {
            value = (value >> 1u) ^ (SNAPPY_CASTAGNOLI & (0u - (value & 1u)));
        }
        compressor->castagnoli[index] = value;
    }
    compressor->hash = request->hash;
    SnappyOut out = {request->out, request->out_capacity, 0ULL, 1};
    unsigned int length_bytes = 1u;
    while ((request->data_bytes >> (7u * length_bytes)) != 0ULL)
    {
        length_bytes += 1u;
    }
    snappy_out_length(&out, request->data_bytes, length_bytes);
    for (unsigned long long from = 0ULL; out.ok && (from < request->data_bytes); from += SNAPPY_FRAGMENT_BYTES)
    {
        const unsigned long long left = request->data_bytes - from;
        compressor->data = request->data + from;
        compressor->bytes = (left < SNAPPY_FRAGMENT_BYTES) ? left : SNAPPY_FRAGMENT_BYTES;
        snappy_fragment(compressor, &out);
    }
    platform_cell_released(compressor, platform_place_g_program_owner);
    return out.ok ? (long long)out.at : ENGINE_BYTES_ERROR;
}

// A walk that writes a record, or counts its bytes where `record` is EMBED_NULL, as lz4_record_number writes one
typedef struct
{
    unsigned char *record;
    unsigned long long capacity;
    unsigned long long written;
    int ok;
} SnappyRecord;

static void snappy_record_number(SnappyRecord *record, unsigned long long value)
{
    do
    {
        const unsigned int low = (unsigned int)(value & 0x7FULL);
        value >>= 7u;
        const unsigned int byte = low | ((value != 0ULL) ? 0x80u : 0u);
        record->ok = record->ok && ((record->record == EMBED_NULL) || (record->written < record->capacity));
        if (record->ok && (record->record != EMBED_NULL))
        {
            record->record[record->written] = (unsigned char)byte;
        }
        record->written += 1ULL;
    } while (value != 0ULL);
}

long long snappy_parse(const SnappyParseRequest *request)
{
    SnappyWalk walk = {request->in, request->in_bytes, 0ULL, EMBED_NULL, 0ULL, 0ULL};
    if (!snappy_preamble(&walk) || (walk.expected != request->out_bytes))
    {
        return ENGINE_BYTES_ERROR;
    }
    const unsigned long long first = walk.at;
    // the first pass counts the tokens, and the second writes them after the count
    unsigned long long tokens = 0ULL;
    SnappyRecord record = {request->record, request->record_capacity, 0ULL, 1};
    for (unsigned int pass = 0u; pass < 2u; pass += 1u)
    {
        if (pass == 1u)
        {
            snappy_record_number(&record, first);
            snappy_record_number(&record, tokens);
        }
        unsigned long long at = first;
        unsigned long long made = 0ULL;
        unsigned long long counted = 0ULL;
        while (at < walk.in_bytes)
        {
            const unsigned int tag = walk.in[at];
            at += 1ULL;
            const unsigned int type = tag & 3u;
            unsigned long long length = 0ULL;
            unsigned long long offset = 0ULL;
            unsigned int form = 0u;
            if (type == SNAPPY_LITERAL)
            {
                const unsigned int short_length = tag >> 2u;
                length = (unsigned long long)short_length + 1ULL;
                if (short_length >= SNAPPY_LONG_LITERAL)
                {
                    form = short_length - (SNAPPY_LONG_LITERAL - 1u);
                    if ((walk.in_bytes - at) < form)
                    {
                        return ENGINE_BYTES_ERROR;
                    }
                    length = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = walk.in + at,
                                        .width = (mmgr_endian_width)form) +
                             1ULL;
                    at += form;
                }
                if ((length > (walk.in_bytes - at)) || (length > (request->out_bytes - made)))
                {
                    return ENGINE_BYTES_ERROR;
                }
                at += length;
            }
            else
            {
                const unsigned int offset_bytes =
                    (type == SNAPPY_COPY_ONE) ? 1u : ((type == SNAPPY_COPY_TWO) ? 2u : 4u);
                if ((walk.in_bytes - at) < offset_bytes)
                {
                    return ENGINE_BYTES_ERROR;
                }
                const unsigned long long stored = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = walk.in + at,
                                                             .width = (mmgr_endian_width)offset_bytes);
                at += offset_bytes;
                offset = (type == SNAPPY_COPY_ONE) ? (((unsigned long long)(tag >> 5u) << 8u) | stored) : stored;
                length = (type == SNAPPY_COPY_ONE) ? (SNAPPY_COPY_ONE_LEAST + ((tag >> 2u) & 7u))
                                                   : ((unsigned long long)(tag >> 2u) + 1ULL);
                form = SNAPPY_FORM_LITERAL_MOST + type;
                if ((offset == 0ULL) || (offset > made) || (length > (request->out_bytes - made)))
                {
                    return ENGINE_BYTES_ERROR;
                }
            }
            made += length;
            counted += 1ULL;
            if (pass == 1u)
            {
                snappy_record_number(&record, (length << SNAPPY_FORM_BITS) | form);
                if (type != SNAPPY_LITERAL)
                {
                    snappy_record_number(&record, offset);
                }
            }
        }
        if (made != request->out_bytes)
        {
            return ENGINE_BYTES_ERROR;
        }
        tokens = counted;
    }
    return record.ok ? (long long)record.written : ENGINE_BYTES_ERROR;
}

// A walk that reads a record's numbers, as lz4_number reads them
typedef struct
{
    const unsigned char *record;
    unsigned long long bytes;
    unsigned long long at;
    int ok;
} SnappyNumbers;

static unsigned long long snappy_number(SnappyNumbers *numbers)
{
    unsigned long long value = 0ULL;
    unsigned int shift = 0u;
    unsigned int byte = 0x80u;
    while (numbers->ok && ((byte & 0x80u) != 0u))
    {
        // a number past 63 bits is no length of a stream
        numbers->ok = (numbers->at < numbers->bytes) && (shift < 63u);
        byte = numbers->ok ? numbers->record[numbers->at] : 0u;
        numbers->at += numbers->ok ? 1ULL : 0ULL;
        value |= (unsigned long long)(byte & 0x7Fu) << shift;
        shift += 7u;
    }
    return numbers->ok ? value : 0ULL;
}

// 1 where a token of `form` holds `length` bytes from `offset` back, as the format bounds each field
static int snappy_form_holds(unsigned int form, unsigned long long length, unsigned long long offset)
{
    const unsigned long long stored = length - 1ULL;
    int holds = length != 0ULL;
    if (form == SNAPPY_FORM_TAG)
    {
        holds = holds && (stored < SNAPPY_LONG_LITERAL);
    }
    else if (form <= SNAPPY_FORM_LITERAL_MOST)
    {
        holds = holds && ((stored >> (8u * form)) == 0ULL);
    }
    else if (form == SNAPPY_FORM_COPY_ONE)
    {
        holds = (length >= SNAPPY_COPY_ONE_LEAST) && (length <= SNAPPY_COPY_ONE_MOST) && (offset < SNAPPY_COPY_NEAR);
    }
    else
    {
        const unsigned long long reach = (form == SNAPPY_FORM_COPY_TWO) ? 0xFFFFULL : SNAPPY_DATA_MOST;
        holds = holds && (length <= SNAPPY_COPY_MOST) && (offset <= reach);
    }
    return holds;
}

long long snappy_replay(const SnappyReplayRequest *request)
{
    SnappyNumbers numbers = {request->record, request->record_bytes, 0ULL, 1};
    const unsigned long long length_bytes = snappy_number(&numbers);
    const unsigned long long tokens = snappy_number(&numbers);
    SnappyOut out = {request->out, request->out_capacity, 0ULL, 1};
    out.ok = numbers.ok && (length_bytes != 0ULL) && (length_bytes <= SNAPPY_PREAMBLE_BYTES) &&
             (request->data_bytes <= SNAPPY_DATA_MOST);
    if (out.ok)
    {
        snappy_out_length(&out, request->data_bytes, (unsigned int)length_bytes);
    }
    unsigned long long made = 0ULL;
    for (unsigned long long token = 0ULL; out.ok && (token < tokens); token += 1ULL)
    {
        const unsigned long long word = snappy_number(&numbers);
        const unsigned int form = (unsigned int)(word & SNAPPY_FORM_MASK);
        const unsigned long long length = word >> SNAPPY_FORM_BITS;
        const int literal = form <= SNAPPY_FORM_LITERAL_MOST;
        const unsigned long long offset = literal ? 0ULL : snappy_number(&numbers);
        out.ok = numbers.ok && snappy_form_holds(form, length, offset) && (length <= (request->data_bytes - made)) &&
                 (literal || ((offset != 0ULL) && (offset <= made)));
        if (out.ok && literal)
        {
            snappy_out_literal(&out, form, request->data + made, length);
        }
        else if (out.ok)
        {
            snappy_out_copy(&out, form, offset, length);
        }
        made += out.ok ? length : 0ULL;
    }
    out.ok = out.ok && (made == request->data_bytes);
    if (request->record_used != EMBED_NULL)
    {
        *request->record_used = numbers.at;
    }
    return out.ok ? (long long)out.at : ENGINE_BYTES_ERROR;
}
