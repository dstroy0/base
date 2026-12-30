// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// tiff_replay.c: the record of a chunk of LZW, PackBits or zstd, and the replay that writes the chunk again from its
// samples and its record. A record ends with the bytes of the chunk past its stream, after their count.
//
// An LZW encoder takes the longest string of its table at each step (TIFF 6.0, Section 13). The decoder sets the width
// of each code from the count of its table. The one choice of an encoder is where it clears the table. The record of
// a chunk thus holds the place of each clear code in the decoded bytes. Then it holds a flag for the end code, and the
// bytes of the chunk past the stream. The replay writes each code again from the samples, and the decoder's count
// gives each width.
//
// A PackBits stream is a run of headers (TIFF 6.0, Section 9). Each header has its literal bytes or its one repeated
// byte.
// The writer of libtiff packs each row on its own, and makes the same choices each time. The record of a chunk that
// libtiff wrote holds the bytes of a row alone. The record of another chunk holds each header, and the samples give
// the bytes after each.
//
// A zstd frame comes back from the settings of libzstd that wrote it (zstd.h). Its record holds the level, then the
// flags of its checksum and of a stream of unknown size, then the release of libzstd. The writer of libtiff uses such
// a stream
#include "memoria_operor/memoria_operor.h"
#include "tiff_internal.h"

// the code of no string, which the table of the replay keeps where a string has no child or no sibling
#define TIFF_LZW_NONE 0xFFFFu

// the flag of an LZW record where an end code follows the last code
#define TIFF_LZW_ENDED 1u

// the forms of a PackBits record: the rows of libtiff, or each header of the stream
#define TIFF_PACKBITS_ROWS 0u
#define TIFF_PACKBITS_HEADERS 1u

// The codes of an LZW stream as the decoder reads them. `places`, where not EMBED_NULL, takes the place in the decoded
// bytes of each clear code as a LEB128 distance past the clear before it, into `capacity` bytes. The answer is 0 where
// the stream does not parse. Otherwise it is 1, with the count of clears, the bytes of the places, the end flag and
// the bytes that the codes take
static int tiff_lzw_parsed(const unsigned char *packed, unsigned long long bytes, unsigned char *places,
                           unsigned long long capacity, unsigned long long *clears, unsigned long long *places_bytes,
                           unsigned int *ended, unsigned long long *stream_bytes)
{
    unsigned short length[TIFF_LZW_CODES];
    for (unsigned int code = 0u; code < TIFF_LZW_CODES; code += 1u)
    {
        length[code] = (unsigned short)((code < TIFF_LZW_CLEAR) ? 1u : 0u);
    }
    unsigned long long produced = 0ULL;
    unsigned long long cleared_at = 0ULL;
    unsigned long long at = 0ULL;
    unsigned long accumulator = 0UL;
    unsigned int accumulated_bits = 0u;
    unsigned int width = TIFF_LZW_WIDTH_FIRST;
    unsigned int next = TIFF_LZW_FIRST;
    unsigned int previous = TIFF_LZW_CODES;
    *clears = 0ULL;
    *places_bytes = 0ULL;
    *ended = 0u;
    while (*ended == 0u)
    {
        while ((accumulated_bits < width) && (at < bytes))
        {
            accumulator = (accumulator << 8u) | (unsigned long)packed[at];
            at += 1ULL;
            accumulated_bits += 8u;
        }
        if (accumulated_bits < width)
        {
            break;
        }
        const unsigned int code = (unsigned int)((accumulator >> (accumulated_bits - width)) & ((1UL << width) - 1UL));
        accumulated_bits -= width;
        accumulator &= (1UL << accumulated_bits) - 1UL;
        if (code == TIFF_LZW_CLEAR)
        {
            unsigned char distance[TIFF_NUMBER_BYTES];
            const unsigned long long distance_bytes = tiff_number_put(distance, produced - cleared_at);
            if ((places != EMBED_NULL) && (distance_bytes > (capacity - *places_bytes)))
            {
                return 0;
            }
            if (places != EMBED_NULL)
            {
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &places[*places_bytes], .src = distance,
                           .bytes = (embed_word)distance_bytes);
            }
            *places_bytes += distance_bytes;
            *clears += 1ULL;
            cleared_at = produced;
            width = TIFF_LZW_WIDTH_FIRST;
            next = TIFF_LZW_FIRST;
            previous = TIFF_LZW_CODES;
            continue;
        }
        if (code == TIFF_LZW_END)
        {
            *ended = 1u;
            continue;
        }
        if ((code > next) || ((previous == TIFF_LZW_CODES) && (code >= TIFF_LZW_CLEAR)))
        {
            return 0;
        }
        if ((previous != TIFF_LZW_CODES) && (next < TIFF_LZW_CODES))
        {
            length[next] = (unsigned short)(length[previous] + 1u);
            next += 1u;
            if ((next >= ((1u << width) - 1u)) && (width < TIFF_LZW_WIDTH_LAST))
            {
                width += 1u;
            }
        }
        produced += length[code];
        previous = code;
    }
    *stream_bytes = at;
    return 1;
}

// The codes of the replay into `out`, most significant bit first, and the width that the decoder reads each with
typedef struct
{
    unsigned char *out;
    unsigned long long capacity;
    unsigned long long at;
    unsigned long long held;
    unsigned int held_bits;
    unsigned int width;
    unsigned int next;
    unsigned int first;
    unsigned int full;
} TiffLzwWriter;

// One code at the width that the decoder reads it at, and then the decoder's count as the code moves it. 0 where the
// output has no room
static int tiff_lzw_put(TiffLzwWriter *writer, unsigned int code)
{
    writer->held = (writer->held << writer->width) | code;
    writer->held_bits += writer->width;
    while (writer->held_bits >= 8u)
    {
        if (writer->at >= writer->capacity)
        {
            writer->full = 1u;
            return 0;
        }
        writer->out[writer->at] = (unsigned char)((writer->held >> (writer->held_bits - 8u)) & 0xFFULL);
        writer->at += 1ULL;
        writer->held_bits -= 8u;
        writer->held &= (1ULL << writer->held_bits) - 1ULL;
    }
    if (code == TIFF_LZW_CLEAR)
    {
        writer->width = TIFF_LZW_WIDTH_FIRST;
        writer->next = TIFF_LZW_FIRST;
        writer->first = 1u;
        return 1;
    }
    // the decoder adds a string at each code after the first one past a clear, while its table has room
    if ((code != TIFF_LZW_END) && (writer->first == 0u) && (writer->next < TIFF_LZW_CODES))
    {
        writer->next += 1u;
        if ((writer->next >= ((1u << writer->width) - 1u)) && (writer->width < TIFF_LZW_WIDTH_LAST))
        {
            writer->width += 1u;
        }
    }
    writer->first = 0u;
    return 1;
}

// The table of the replay: each string's first child, its next sibling and its last byte. A string's children hang
// from it as a list. A step of the encoder walks the list of the string it holds
typedef struct
{
    unsigned short child[TIFF_LZW_CODES];
    unsigned short sibling[TIFF_LZW_CODES];
    unsigned char symbol[TIFF_LZW_CODES];
    unsigned int free;
} TiffLzwTable;

static void tiff_lzw_table_cleared(TiffLzwTable *table)
{
    for (unsigned int code = 0u; code < TIFF_LZW_FIRST; code += 1u)
    {
        table->child[code] = TIFF_LZW_NONE;
    }
    table->free = TIFF_LZW_FIRST;
}

// the string of `code` and then `symbol`, or TIFF_LZW_NONE where the table holds none
static unsigned int tiff_lzw_child(const TiffLzwTable *table, unsigned int code, unsigned int symbol)
{
    unsigned int walk = table->child[code];
    while ((walk != TIFF_LZW_NONE) && (table->symbol[walk] != symbol))
    {
        walk = table->sibling[walk];
    }
    return walk;
}

// The LZW stream of the `count` bytes at `in` into `out`, with a clear code at each place of `places`, as
// tiff_lzw_parsed wrote them. The answer is the bytes of the stream, or -1 where the places do not parse or the stream
// passes `capacity`
static long long tiff_lzw_written(const unsigned char *in, unsigned long long count, const unsigned char *places,
                                  unsigned long long places_bytes, unsigned long long clears, unsigned int ended,
                                  unsigned char *out, unsigned long long capacity)
{
    TiffLzwTable table;
    tiff_lzw_table_cleared(&table);
    TiffLzwWriter writer = {out, capacity, 0ULL, 0ULL, 0u, TIFF_LZW_WIDTH_FIRST, TIFF_LZW_FIRST, 1u, 0u};
    unsigned long long places_at = 0ULL;
    unsigned long long clear_at = 0ULL;
    unsigned long long left = clears;
    if ((left != 0ULL) && !tiff_number_get(places, places_bytes, &places_at, &clear_at))
    {
        return -1LL;
    }
    unsigned int held = TIFF_LZW_NONE;
    for (unsigned long long at = 0ULL; at <= count; at += 1ULL)
    {
        // each clear at this place: the string that the encoder holds goes first, and the table starts again
        while ((left != 0ULL) && (clear_at == at))
        {
            if ((held != TIFF_LZW_NONE) && !tiff_lzw_put(&writer, held))
            {
                return -1LL;
            }
            held = TIFF_LZW_NONE;
            if (!tiff_lzw_put(&writer, TIFF_LZW_CLEAR))
            {
                return -1LL;
            }
            tiff_lzw_table_cleared(&table);
            left -= 1ULL;
            unsigned long long distance = 0ULL;
            if ((left != 0ULL) && !tiff_number_get(places, places_bytes, &places_at, &distance))
            {
                return -1LL;
            }
            clear_at += distance;
        }
        if (at == count)
        {
            break;
        }
        const unsigned int symbol = in[at];
        if (held == TIFF_LZW_NONE)
        {
            held = symbol;
            continue;
        }
        const unsigned int longer = tiff_lzw_child(&table, held, symbol);
        if (longer != TIFF_LZW_NONE)
        {
            held = longer;
            continue;
        }
        if (!tiff_lzw_put(&writer, held))
        {
            return -1LL;
        }
        if (table.free < TIFF_LZW_CODES)
        {
            const unsigned int added = table.free;
            table.free += 1u;
            table.child[added] = TIFF_LZW_NONE;
            table.symbol[added] = (unsigned char)symbol;
            table.sibling[added] = table.child[held];
            table.child[held] = (unsigned short)added;
        }
        held = symbol;
    }
    // a clear past the end of the bytes is a place that the stream does not hold
    if ((left != 0ULL) || ((held != TIFF_LZW_NONE) && !tiff_lzw_put(&writer, held)) ||
        ((ended != 0u) && !tiff_lzw_put(&writer, TIFF_LZW_END)))
    {
        return -1LL;
    }
    if (writer.held_bits > 0u)
    {
        if (writer.at >= writer.capacity)
        {
            return -1LL;
        }
        out[writer.at] = (unsigned char)((writer.held << (8u - writer.held_bits)) & 0xFFULL);
        writer.at += 1ULL;
    }
    return (long long)writer.at;
}

// A record of a chunk, as the parts of tiff_bridge.c hold it: a LEB128 count, then that many bytes
static int tiff_record_counted(const unsigned char *record, unsigned long long record_bytes, unsigned long long *at,
                               unsigned long long *count)
{
    return tiff_number_get(record, record_bytes, at, count) && (*count <= (record_bytes - *at));
}

// The tail of a record, the chunk's bytes past its stream, after the record's own bytes at `*at`. 1 where it fills the
// chunk past the `written` bytes of the stream
static int tiff_record_tail(const unsigned char *record, unsigned long long record_bytes, unsigned long long at,
                            unsigned char *target, unsigned long long written, unsigned long long bytes)
{
    unsigned long long tail = 0ULL;
    if (!tiff_record_counted(record, record_bytes, &at, &tail) || ((at + tail) != record_bytes) ||
        ((written + tail) != bytes))
    {
        return 0;
    }
    if (tail != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &target[written], .src = &record[at], .bytes = (embed_word)tail);
    }
    return 1;
}

// The record's tail after `head` bytes of it: the count and the bytes of the chunk past its stream. The answer is the
// record's bytes, or -1 where `capacity` holds too few
static long long tiff_record_ended(unsigned char *out, unsigned long long capacity, unsigned long long head,
                                   const unsigned char *packed, unsigned long long stream_bytes,
                                   unsigned long long bytes)
{
    unsigned char count[TIFF_NUMBER_BYTES];
    const unsigned long long tail = bytes - stream_bytes;
    const unsigned long long count_bytes = tiff_number_put(count, tail);
    if ((count_bytes + tail) > (capacity - head))
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[head], .src = count, .bytes = (embed_word)count_bytes);
    if (tail != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[head + count_bytes], .src = &packed[stream_bytes],
                   .bytes = (embed_word)tail);
    }
    return (long long)(head + count_bytes + tail);
}

long long tiff_lzw_replay(const unsigned char *record, unsigned long long record_bytes, const unsigned char *in,
                          unsigned long long count, unsigned char *target, unsigned long long bytes)
{
    unsigned long long at = 0ULL;
    unsigned long long clears = 0ULL;
    unsigned long long places_bytes = 0ULL;
    if ((record_bytes == 0ULL) || !tiff_number_get(record, record_bytes, &at, &clears) ||
        !tiff_record_counted(record, record_bytes, &at, &places_bytes))
    {
        return -1LL;
    }
    const unsigned char *const places = &record[at];
    at += places_bytes;
    if (at >= record_bytes)
    {
        return -1LL;
    }
    const unsigned int ended = record[at] & TIFF_LZW_ENDED;
    at += 1ULL;
    const long long written = tiff_lzw_written(in, count, places, places_bytes, clears, ended, target, bytes);
    return ((written >= 0LL) && tiff_record_tail(record, record_bytes, at, target, (unsigned long long)written, bytes))
               ? (long long)bytes
               : -1LL;
}

long long tiff_lzw_record(const unsigned char *packed, unsigned long long bytes, const unsigned char *in,
                          unsigned long long count, unsigned char *out, unsigned long long capacity)
{
    unsigned long long clears = 0ULL;
    unsigned long long places_bytes = 0ULL;
    unsigned long long stream_bytes = 0ULL;
    unsigned int ended = 0u;
    if (!tiff_lzw_parsed(packed, bytes, EMBED_NULL, 0ULL, &clears, &places_bytes, &ended, &stream_bytes))
    {
        return -1LL;
    }
    unsigned char head[2u * TIFF_NUMBER_BYTES];
    const unsigned long long clears_bytes = tiff_number_put(head, clears);
    const unsigned long long head_bytes = clears_bytes + tiff_number_put(&head[clears_bytes], places_bytes);
    if ((head_bytes + places_bytes + 1ULL) > capacity)
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = head, .bytes = (embed_word)head_bytes);
    unsigned long long again = 0ULL;
    unsigned long long placed = 0ULL;
    (void)tiff_lzw_parsed(packed, bytes, &out[head_bytes], places_bytes, &again, &placed, &ended, &stream_bytes);
    out[head_bytes + places_bytes] = (unsigned char)((ended != 0u) ? TIFF_LZW_ENDED : 0u);
    const long long record_bytes =
        tiff_record_ended(out, capacity, head_bytes + places_bytes + 1ULL, packed, stream_bytes, bytes);
    if (record_bytes < 0LL)
    {
        return -1LL;
    }
    // the replay of the record must write the stream again, or the chunk has no record. Its bytes end with this call:
    // a cell of the temporary tier
    unsigned char *const replayed = (unsigned char *)platform_cell_taken(
        (embed_word)bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int same =
        (replayed != EMBED_NULL) &&
        (tiff_lzw_replay(out, (unsigned long long)record_bytes, in, count, replayed, bytes) == (long long)bytes) &&
        (EMBED_CALL(memor.cmp, MemoriaCfg, .src = replayed, .other = packed, .bytes = (embed_word)bytes) == 0);
    platform_cell_released(replayed, platform_place_g_program_owner);
    return same ? record_bytes : -1LL;
}

// One row of `count` bytes as libtiff packs it (tif_packbits.c, PackBitsEncode). The answer is the bytes it wrote at
// `out`, or -1 where `capacity` holds too few
static long long tiff_packbits_row(const unsigned char *in, unsigned long long count, unsigned char *out,
                                   unsigned long long capacity)
{
    enum
    {
        TIFF_PACK_BASE,
        TIFF_PACK_LITERAL,
        TIFF_PACK_RUN,
        TIFF_PACK_LITERAL_RUN
    } state = TIFF_PACK_BASE;
    unsigned long long put = 0ULL;
    unsigned long long literal = 0ULL;
    unsigned long long at = 0ULL;
    while (at < count)
    {
        const unsigned char value = in[at];
        // the run of this byte: it, and the bytes after it equal to it
        unsigned long long run = 1ULL + EMBED_CALL(memor.run, MemoriaCfg, .src = &in[at + 1ULL],
                                                   .bytes = (embed_word)(count - at - 1ULL), .val = value);
        at += run;
        // each pass is one step of libtiff's switch, and a step that goes again (its goto) passes once more
        int goes = 1;
        while (goes)
        {
            // a byte that a literal takes needs one byte of room, and each other step that writes needs two
            const unsigned long long room = (state == TIFF_PACK_LITERAL_RUN)
                                                ? 0ULL
                                                : (((state == TIFF_PACK_LITERAL) && (run == 1ULL)) ? 1ULL : 2ULL);
            if ((capacity - put) < room)
            {
                return -1LL;
            }
            if (state == TIFF_PACK_LITERAL_RUN)
            {
                // a run of two between two literals joins them into one literal
                const int joined = (run == 1ULL) && (out[put - 2ULL] == 0xFFu) && (out[literal] < 126u);
                if (joined)
                {
                    out[literal] = (unsigned char)(out[literal] + 2u);
                    out[put - 2ULL] = out[put - 1ULL];
                }
                state = !joined ? TIFF_PACK_RUN : (out[literal] == 127u) ? TIFF_PACK_BASE : TIFF_PACK_LITERAL;
                continue;
            }
            if (run > 1ULL)
            {
                state = (state == TIFF_PACK_LITERAL) ? TIFF_PACK_LITERAL_RUN : TIFF_PACK_RUN;
                const unsigned long long taken = (run > 128ULL) ? 128ULL : run;
                out[put] = (unsigned char)(257ULL - taken);
                out[put + 1ULL] = value;
                put += 2ULL;
                // a run past 128 bytes goes again with the bytes that remain
                goes = run > 128ULL;
                run -= taken;
                continue;
            }
            if (state == TIFF_PACK_LITERAL)
            {
                out[literal] = (unsigned char)(out[literal] + 1u);
                state = (out[literal] == 127u) ? TIFF_PACK_BASE : TIFF_PACK_LITERAL;
                out[put] = value;
                put += 1ULL;
                goes = 0;
                continue;
            }
            literal = put;
            out[put] = 0u;
            out[put + 1ULL] = value;
            put += 2ULL;
            state = TIFF_PACK_LITERAL;
            goes = 0;
        }
    }
    return (long long)put;
}

// The bytes of the stream that a PackBits header takes, itself included, and in `*gives` the bytes it decodes to. A
// header below 128 begins a literal, one above 128 a run of one byte, and 128 is a header that gives nothing
static unsigned long long tiff_packbits_header(unsigned int value, unsigned long long *gives)
{
    *gives = (value < 128u) ? ((unsigned long long)value + 1ULL) : ((value > 128u) ? (257ULL - value) : 0ULL);
    return (value < 128u) ? ((unsigned long long)value + 2ULL) : ((value > 128u) ? 2ULL : 1ULL);
}

// The headers of a PackBits stream written again with the bytes that the samples give after each. The answer is the
// stream's bytes, or -1 where the headers ask for other than the `count` samples or pass `capacity`
static long long tiff_packbits_headed(const unsigned char *headers, unsigned long long header_count,
                                      const unsigned char *in, unsigned long long count, unsigned char *out,
                                      unsigned long long capacity)
{
    unsigned long long put = 0ULL;
    unsigned long long taken = 0ULL;
    for (unsigned long long header = 0ULL; header < header_count; header += 1ULL)
    {
        const unsigned int value = headers[header];
        unsigned long long gives = 0ULL;
        const unsigned long long stream = tiff_packbits_header(value, &gives);
        const unsigned long long literal = (value < 128u) ? gives : 0ULL;
        const unsigned long long run = (value > 128u) ? gives : 0ULL;
        if ((stream > (capacity - put)) || (gives > (count - taken)))
        {
            return -1LL;
        }
        out[put] = (unsigned char)value;
        put += 1ULL;
        if (literal != 0ULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[put], .src = &in[taken], .bytes = (embed_word)literal);
            put += literal;
        }
        if (run != 0ULL)
        {
            out[put] = in[taken];
            put += 1ULL;
        }
        taken += gives;
    }
    return (taken == count) ? (long long)put : -1LL;
}

// The stream of libtiff's rows of `row_bytes` each, over the `count` samples. The answer is its bytes, or -1
static long long tiff_packbits_rows(const unsigned char *in, unsigned long long count, unsigned long long row_bytes,
                                    unsigned char *out, unsigned long long capacity)
{
    unsigned long long put = 0ULL;
    for (unsigned long long at = 0ULL; at < count; at += row_bytes)
    {
        const unsigned long long row = ((count - at) < row_bytes) ? (count - at) : row_bytes;
        const long long written = tiff_packbits_row(&in[at], row, &out[put], capacity - put);
        if (written < 0LL)
        {
            return -1LL;
        }
        put += (unsigned long long)written;
    }
    return (long long)put;
}

long long tiff_packbits_replay(const unsigned char *record, unsigned long long record_bytes, const unsigned char *in,
                               unsigned long long count, unsigned char *target, unsigned long long bytes)
{
    unsigned long long at = 1ULL;
    unsigned long long value = 0ULL;
    if ((record_bytes == 0ULL) || !tiff_number_get(record, record_bytes, &at, &value))
    {
        return -1LL;
    }
    const unsigned int form = record[0];
    long long written = -1LL;
    if ((form == TIFF_PACKBITS_ROWS) && (value != 0ULL))
    {
        written = tiff_packbits_rows(in, count, value, target, bytes);
    }
    else if ((form == TIFF_PACKBITS_HEADERS) && (value <= (record_bytes - at)))
    {
        written = tiff_packbits_headed(&record[at], value, in, count, target, bytes);
        at += value;
    }
    return ((written >= 0LL) && tiff_record_tail(record, record_bytes, at, target, (unsigned long long)written, bytes))
               ? (long long)bytes
               : -1LL;
}

long long tiff_packbits_record(const unsigned char *packed, unsigned long long bytes, const unsigned char *in,
                               unsigned long long count, unsigned long long row_bytes, unsigned char *out,
                               unsigned long long capacity)
{
    // the rows of libtiff first, which hold a count alone. Their stream ends with this call: a cell of the temporary
    // tier
    unsigned char *const rows = (unsigned char *)platform_cell_taken(
        (embed_word)bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const long long rows_bytes =
        ((rows != EMBED_NULL) && (row_bytes != 0ULL)) ? tiff_packbits_rows(in, count, row_bytes, rows, bytes) : -1LL;
    const int libtiff = (rows_bytes >= 0LL) && (EMBED_CALL(memor.cmp, MemoriaCfg, .src = rows, .other = packed,
                                                           .bytes = (embed_word)rows_bytes) == 0);
    platform_cell_released(rows, platform_place_g_program_owner);
    if (capacity < (1ULL + TIFF_NUMBER_BYTES))
    {
        return -1LL;
    }
    if (libtiff)
    {
        out[0] = TIFF_PACKBITS_ROWS;
        const unsigned long long head = 1ULL + tiff_number_put(&out[1], row_bytes);
        return tiff_record_ended(out, capacity, head, packed, (unsigned long long)rows_bytes, bytes);
    }
    // each header of the stream, as the decoder walks it. The walk ends at the last whole header, and the bytes past it
    // go to the tail
    unsigned long long headers = 0ULL;
    unsigned long long taken = 0ULL;
    unsigned long long at = 0ULL;
    while ((at < bytes) && (taken < count))
    {
        unsigned long long gives = 0ULL;
        const unsigned long long step = tiff_packbits_header(packed[at], &gives);
        if ((step > (bytes - at)) || (gives > (count - taken)))
        {
            break;
        }
        at += step;
        taken += gives;
        headers += 1ULL;
    }
    out[0] = TIFF_PACKBITS_HEADERS;
    const unsigned long long head = 1ULL + tiff_number_put(&out[1], headers);
    if (headers > (capacity - head))
    {
        return -1LL;
    }
    unsigned long long walked = 0ULL;
    for (unsigned long long header = 0ULL; header < headers; header += 1ULL)
    {
        unsigned long long gives = 0ULL;
        out[head + header] = packed[walked];
        walked += tiff_packbits_header(packed[walked], &gives);
    }
    const long long record_bytes = tiff_record_ended(out, capacity, head + headers, packed, walked, bytes);
    if (record_bytes < 0LL)
    {
        return -1LL;
    }
    // the replay must write the stream again: a header's bytes must be the samples that it gives
    unsigned char *const replayed = (unsigned char *)platform_cell_taken(
        (embed_word)bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int same =
        (replayed != EMBED_NULL) &&
        (tiff_packbits_replay(out, (unsigned long long)record_bytes, in, count, replayed, bytes) == (long long)bytes) &&
        (EMBED_CALL(memor.cmp, MemoriaCfg, .src = replayed, .other = packed, .bytes = (embed_word)bytes) == 0);
    platform_cell_released(replayed, platform_place_g_program_owner);
    return same ? record_bytes : -1LL;
}

// The levels that the zstd record tries, in order, each with the releases of libzstd in order. Where the caller names
// no level, tifffile writes level 3 through imagecodecs, and libtiff writes level 9. A path of libzstd that the writer
// does not keep writes no frame. The levels from -1 to -7 come last. The libtiff of a GDAL build that links libzstd
// 1.4.5 writes the frames of 1.4.5
static const int TIFF_ZSTD_LEVELS[] = {3,  1,  2,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
                                       16, 17, 18, 19, 20, 21, 22, -1, -2, -3, -4, -5, -6, -7};
#define TIFF_ZSTD_LEVEL_COUNT (EMBED_SIZEOF(TIFF_ZSTD_LEVELS) / EMBED_SIZEOF(TIFF_ZSTD_LEVELS[0]))
static const unsigned int TIFF_ZSTD_RELEASES[ZSTD_LIBZSTD_RELEASES] = {
    ZSTD_LIBZSTD_RELEASE_157, ZSTD_LIBZSTD_RELEASE_156, ZSTD_LIBZSTD_RELEASE_155,
    ZSTD_LIBZSTD_RELEASE_154, ZSTD_LIBZSTD_RELEASE_152, ZSTD_LIBZSTD_RELEASE_145};
_Static_assert(ZSTD_LIBZSTD_RELEASES == 6u, "TIFF_ZSTD_RELEASES names 6 releases, and so must name each new one");
#define TIFF_ZSTD_TRIES (TIFF_ZSTD_LEVEL_COUNT * ZSTD_LIBZSTD_RELEASES)

// The bytes of a zstd frame's magic number, then the flags of its descriptor (RFC 8878, Section 3.1.1.1.1). A frame
// whose descriptor names no size and not one segment comes from a stream that never knew the input's size
#define TIFF_ZSTD_MAGIC_BYTES 4ULL
#define TIFF_ZSTD_CHECKSUM_FLAG 0x04u
#define TIFF_ZSTD_SIZED_FLAGS 0xE0u
// The flags of the record: its checksum, and a frame of unknown size
#define TIFF_ZSTD_RECORD_CHECKSUM 1ULL
#define TIFF_ZSTD_RECORD_UNSIZED 2ULL

long long tiff_zstd_replay(const unsigned char *record, unsigned long long record_bytes, const unsigned char *in,
                           unsigned long long count, unsigned char *target, unsigned long long bytes)
{
    unsigned long long at = 0ULL;
    unsigned long long zigzag = 0ULL;
    unsigned long long flags = 0ULL;
    unsigned long long release = 0ULL;
    if (!tiff_number_get(record, record_bytes, &at, &zigzag) || !tiff_number_get(record, record_bytes, &at, &flags) ||
        !tiff_number_get(record, record_bytes, &at, &release) ||
        (flags > (TIFF_ZSTD_RECORD_CHECKSUM | TIFF_ZSTD_RECORD_UNSIZED)) || (release >= ZSTD_LIBZSTD_RELEASES) ||
        (zigzag > 0xFFFFULL))
    {
        return -1LL;
    }
    // Explicit cast takes the level back from its zigzag form, a small signed number
    const int level = (int)((long long)(zigzag >> 1u) ^ -(long long)(zigzag & 1ULL));
    const ZstdLibzstdRecipe recipe = {level, ((flags & TIFF_ZSTD_RECORD_CHECKSUM) != 0ULL) ? 1u : 0u,
                                      (unsigned int)release, ((flags & TIFF_ZSTD_RECORD_UNSIZED) != 0ULL) ? 1u : 0u};
    const ZstdLibzstdRequest encode = {in, count, target, bytes, EMBED_NULL, 0ULL, recipe};
    const long long written = zstd_libzstd_encode(&encode);
    return ((written >= 0LL) && tiff_record_tail(record, record_bytes, at, target, (unsigned long long)written, bytes))
               ? (long long)bytes
               : -1LL;
}

long long tiff_zstd_record(const unsigned char *packed, unsigned long long bytes, const unsigned char *in,
                           unsigned long long count, unsigned int *tried, unsigned char *out,
                           unsigned long long capacity)
{
    if (bytes <= TIFF_ZSTD_MAGIC_BYTES)
    {
        return -1LL;
    }
    const unsigned int checksum = ((packed[TIFF_ZSTD_MAGIC_BYTES] & TIFF_ZSTD_CHECKSUM_FLAG) != 0u) ? 1u : 0u;
    const unsigned int unsized = ((packed[TIFF_ZSTD_MAGIC_BYTES] & TIFF_ZSTD_SIZED_FLAGS) == 0u) ? 1u : 0u;
    long long written = -1LL;
    unsigned int one = 0u;
    // the try that wrote the last chunk goes first, then each other try in order
    for (unsigned int attempt = 0u; (written < 0LL) && (attempt <= TIFF_ZSTD_TRIES); attempt += 1u)
    {
        one = (attempt == 0u) ? *tried : (attempt - 1u);
        if (((attempt != 0u) && (one == *tried)) || (one >= TIFF_ZSTD_TRIES))
        {
            continue;
        }
        const ZstdLibzstdRecipe recipe = {TIFF_ZSTD_LEVELS[one / ZSTD_LIBZSTD_RELEASES], checksum,
                                          TIFF_ZSTD_RELEASES[one % ZSTD_LIBZSTD_RELEASES], unsized};
        const ZstdLibzstdRequest encode = {in, count, EMBED_NULL, 0ULL, packed, bytes, recipe};
        written = zstd_libzstd_encode(&encode);
    }
    if (written < 0LL)
    {
        return -1LL;
    }
    *tried = one;
    const int level = TIFF_ZSTD_LEVELS[one / ZSTD_LIBZSTD_RELEASES];
    // Explicit cast puts the level in zigzag form, a small signed number
    const unsigned long long zigzag =
        ((unsigned long long)(long long)level << 1u) ^ (unsigned long long)((long long)level >> 63u);
    unsigned char head[3u * TIFF_NUMBER_BYTES];
    unsigned long long head_bytes = tiff_number_put(head, zigzag);
    head_bytes += tiff_number_put(&head[head_bytes], checksum + (unsized * TIFF_ZSTD_RECORD_UNSIZED));
    head_bytes += tiff_number_put(&head[head_bytes], TIFF_ZSTD_RELEASES[one % ZSTD_LIBZSTD_RELEASES]);
    if (head_bytes > capacity)
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = head, .bytes = (embed_word)head_bytes);
    return tiff_record_ended(out, capacity, head_bytes, packed, (unsigned long long)written, bytes);
}
