// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// parquet_shard.c: the construction set of a parquet file's shard, and the writer that codes the file again from it
// and the values of each leaf
//
// The construction set has a leaf for each leaf of the schema. Each leaf's bytes are its record, LEB128 numbers. A blob
// in a record is its count of bytes, then the bytes. The count of a blob takes 8 bytes of LEB128, the last bytes 0x80
// with no payload, and so the build writes it after the blob.
//
// A leaf's record opens with the leaf's physical type, its width, its two level ceilings and its count of row groups.
// Then each column chunk of the leaf follows, in the order of the row groups. A chunk gives its place, its bytes, its
// codec and its pages. A kind opens each page, and the end kind closes the pages. A page then gives its header as a
// blob, the file's own bytes:
//   - a dictionary page: the record of its codec, as a blob.
//   - a data page: its levels as a blob, the file's own bytes, then its present values and its encoding. A dictionary
//     encoding gives the width of its indices and their form. The form is 0 where the hybrid encoder of Arrow writes
//     them, or 1 and the blob of their runs. A BYTE_ARRAY page gives the blob of its value lengths. The record of its
//     codec comes last, as a blob.
//
// A chunk ends with the form of its dictionary. The form is 0 where the dictionary holds its values in the order of
// their first place. Otherwise it is 1, and the blob of the dictionary's plain bytes follows.
//
// A table follows the first leaf's record. It holds the count of the chunks, then the place and the bytes of each
// chunk in the file's order. The file less its chunks follows. The first leaf's pixel_stored holds the bytes of its
// record. The table's shape comes from hdf5_bridge.c, and the side's shape from fits_side_taken.
//
// A codec's record is empty for an uncompressed page. A Snappy record is the hash of the release that wrote it
// (snappy.h), or SNAPPY_HASHES and the blob of the stream's parse. A zstd record is the level in zigzag form, then 1
// where a checksum ends the frame. Then it holds the release of libzstd that wrote the frame (zstd.h)
#include "../../codecs/snappy/snappy.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "codecs/zstd/zstd_libzstd.h"
#include "memoria_operor/memoria_operor.h"
#include "parquet_internal.h"
#include "platform/platform.h"

#define PARQUET_SHARD_NUMBER_BYTES 10u
#define PARQUET_SHARD_BLOB_BYTES 8u
#define PARQUET_SHARD_FILL_BLOCK 4194304ULL
#define PARQUET_SHARD_CHUNKS_MAX (PARQUET_LEAVES_MAX * PARQUET_ROW_GROUPS_MAX)

// the kinds of a page in a record, and the kind that closes a chunk's pages
#define PARQUET_SHARD_DICTIONARY 0ULL
#define PARQUET_SHARD_V1 1ULL
#define PARQUET_SHARD_V2 2ULL
#define PARQUET_SHARD_CHUNK_END 3ULL

// the forms of a dictionary, and of a page's indices
#define PARQUET_SHARD_FIRST 0ULL
#define PARQUET_SHARD_KEPT 1ULL
#define PARQUET_SHARD_ARROW 0ULL
#define PARQUET_SHARD_RUNS 1ULL

// The levels that the zstd record tries, in order, each with the releases of libzstd in order. Arrow writes level 1
// where the caller names none, and its own libzstd is 1.5.7. The levels from -1 to -7 come last. The record refuses a
// page of a level below -7
static const int PARQUET_SHARD_ZSTD_LEVELS[] = {1,  3,  2,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
                                                16, 17, 18, 19, 20, 21, 22, -1, -2, -3, -4, -5, -6, -7};
#define PARQUET_SHARD_ZSTD_LEVEL_COUNT                                                                                 \
    (EMBED_SIZEOF(PARQUET_SHARD_ZSTD_LEVELS) / EMBED_SIZEOF(PARQUET_SHARD_ZSTD_LEVELS[0]))
static const unsigned int PARQUET_SHARD_ZSTD_RELEASES[ZSTD_LIBZSTD_RELEASES] = {
    ZSTD_LIBZSTD_RELEASE_157, ZSTD_LIBZSTD_RELEASE_156, ZSTD_LIBZSTD_RELEASE_155,
    ZSTD_LIBZSTD_RELEASE_154, ZSTD_LIBZSTD_RELEASE_152, ZSTD_LIBZSTD_RELEASE_145};
_Static_assert(ZSTD_LIBZSTD_RELEASES == 6u,
               "PARQUET_SHARD_ZSTD_RELEASES names 6 releases, and so must name each new one");
#define PARQUET_SHARD_ZSTD_TRIES (PARQUET_SHARD_ZSTD_LEVEL_COUNT * ZSTD_LIBZSTD_RELEASES)

// the order in which the side tries the hashes of Snappy, the release of Arrow's own Snappy first
static const unsigned int PARQUET_SHARD_HASHES[SNAPPY_HASHES] = {
    SNAPPY_HASH_MASKED_WIDE, SNAPPY_HASH_CRC_WIDE, SNAPPY_HASH_MASKED, SNAPPY_HASH_CRC, SNAPPY_HASH_SHIFTED};

// ---- numbers and blobs ----

// a reader of a record's numbers and blobs. Any overrun clears ok, and every later read gives 0
typedef struct
{
    const unsigned char *bytes;
    unsigned long long end;
    unsigned long long at;
    int ok;
} ParquetShardRead;

static unsigned long long parquet_shard_number(ParquetShardRead *read)
{
    unsigned long long value = 0ULL;
    for (unsigned int shift = 0u; read->ok && (shift < (7u * PARQUET_SHARD_NUMBER_BYTES)); shift += 7u)
    {
        read->ok = read->at < read->end;
        const unsigned long long byte = read->ok ? read->bytes[read->at] : 0ULL;
        read->at += read->ok ? 1ULL : 0ULL;
        value |= (shift < 64u) ? ((byte & 0x7FULL) << shift) : 0ULL;
        if ((byte & 0x80ULL) == 0ULL)
        {
            return read->ok ? value : 0ULL;
        }
    }
    read->ok = 0;
    return 0ULL;
}

// The bytes of the next blob, and their count in `*count`. EMBED_NULL with ok cleared where the blob passes the record
static const unsigned char *parquet_shard_blob(ParquetShardRead *read, unsigned long long *count)
{
    const unsigned long long bytes = parquet_shard_number(read);
    read->ok = read->ok && (bytes <= (read->end - read->at));
    const unsigned char *const blob = read->ok ? (read->bytes + read->at) : EMBED_NULL;
    read->at += read->ok ? bytes : 0ULL;
    *count = read->ok ? bytes : 0ULL;
    return blob;
}

// One LEB128 number into `out`, as hdf5_number_put writes it. The count of its bytes
static unsigned int parquet_shard_number_put(unsigned char *out, unsigned long long value)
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

// ---- the hybrid encoder of Arrow ----

// The hybrid writer of Arrow's RleBitPackedEncoder (arrow/util/rle_encoding_internal.h). It holds eight values at a
// time. Eight of one value start a run, and a run goes on until the value changes. Values that start no run go into a
// literal run of groups of eight, and one indicator byte counts the groups. A literal run holds at most 63 groups. The
// end pads the last group with 0, or writes a short run where every value since the last run is one value
typedef struct
{
    unsigned char *out;
    unsigned long long capacity;
    unsigned long long at;
    int ok;
    unsigned int bit_width;
    unsigned long long buffered[8];
    unsigned int count;
    unsigned long long current;
    unsigned long long repeat;
    unsigned long long literal;
    unsigned long long indicator;
    int held;
} ParquetHybridWriter;

static void parquet_hybrid_byte(ParquetHybridWriter *writer, unsigned long long byte)
{
    writer->ok = writer->ok && (writer->at < writer->capacity);
    if (writer->ok)
    {
        writer->out[writer->at] = (unsigned char)(byte & 0xFFULL);
        writer->at += 1ULL;
    }
}

static void parquet_hybrid_number(ParquetHybridWriter *writer, unsigned long long value)
{
    unsigned char number[PARQUET_SHARD_NUMBER_BYTES];
    const unsigned int bytes = parquet_shard_number_put(number, value);
    for (unsigned int byte = 0u; byte < bytes; byte += 1u)
    {
        parquet_hybrid_byte(writer, number[byte]);
    }
}

// `count` values bit-packed, the least bit first, as one group of eight packs them
static void parquet_hybrid_packed(ParquetHybridWriter *writer, const unsigned long long *values, unsigned int count)
{
    unsigned long long bits = 0ULL;
    unsigned int held = 0u;
    const unsigned long long mask_bits = (1ULL << writer->bit_width) - 1ULL;
    for (unsigned int value = 0u; value < count; value += 1u)
    {
        bits |= (values[value] & mask_bits) << held;
        held += writer->bit_width;
        while (held >= 8u)
        {
            parquet_hybrid_byte(writer, bits);
            bits >>= 8u;
            held -= 8u;
        }
    }
}

// the run of the value `value`, `count` times: its header, then the value in its whole bytes
static void parquet_hybrid_repeated(ParquetHybridWriter *writer, unsigned long long count, unsigned long long value)
{
    parquet_hybrid_number(writer, count << 1u);
    for (unsigned int byte = 0u; byte < ((writer->bit_width + 7u) / 8u); byte += 1u)
    {
        parquet_hybrid_byte(writer, value >> (8u * byte));
    }
}

static void parquet_hybrid_literal_flushed(ParquetHybridWriter *writer, int update)
{
    if (!writer->held)
    {
        writer->indicator = writer->at;
        writer->held = 1;
        parquet_hybrid_byte(writer, 0ULL);
    }
    parquet_hybrid_packed(writer, writer->buffered, writer->count);
    writer->count = 0u;
    if (update && writer->ok)
    {
        writer->out[writer->indicator] = (unsigned char)(((writer->literal / 8ULL) << 1u) | 1ULL);
        writer->held = 0;
        writer->literal = 0ULL;
    }
}

static void parquet_hybrid_repeat_flushed(ParquetHybridWriter *writer)
{
    parquet_hybrid_repeated(writer, writer->repeat, writer->current);
    writer->count = 0u;
    writer->repeat = 0ULL;
}

static void parquet_hybrid_buffer_flushed(ParquetHybridWriter *writer, int done)
{
    if (writer->repeat >= 8ULL)
    {
        writer->count = 0u;
        if (writer->literal != 0ULL)
        {
            parquet_hybrid_literal_flushed(writer, 1);
        }
        return;
    }
    writer->literal += writer->count;
    parquet_hybrid_literal_flushed(writer, done || (((writer->literal / 8ULL) + 1ULL) >= 64ULL));
    writer->repeat = 0ULL;
}

static void parquet_hybrid_put(ParquetHybridWriter *writer, unsigned long long value)
{
    if (writer->current == value)
    {
        writer->repeat += 1ULL;
        if (writer->repeat > 8ULL)
        {
            return;
        }
    }
    else
    {
        if (writer->repeat >= 8ULL)
        {
            parquet_hybrid_repeat_flushed(writer);
        }
        writer->repeat = 1ULL;
        writer->current = value;
    }
    writer->buffered[writer->count] = value;
    writer->count += 1u;
    if (writer->count == 8u)
    {
        parquet_hybrid_buffer_flushed(writer, 0);
    }
}

static void parquet_hybrid_flushed(ParquetHybridWriter *writer)
{
    if ((writer->literal == 0ULL) && (writer->repeat == 0ULL) && (writer->count == 0u))
    {
        return;
    }
    const int all_repeat = (writer->literal == 0ULL) && ((writer->repeat == writer->count) || (writer->count == 0u));
    if ((writer->repeat > 0ULL) && all_repeat)
    {
        parquet_hybrid_repeat_flushed(writer);
        return;
    }
    for (; (writer->count != 0u) && (writer->count < 8u); writer->count += 1u)
    {
        writer->buffered[writer->count] = 0ULL;
    }
    writer->literal += writer->count;
    parquet_hybrid_literal_flushed(writer, 1);
    writer->repeat = 0ULL;
}

// The `count` indices at `indices` as Arrow's encoder writes them at `bit_width` into `out`. The bytes, or -1 where
// they pass `capacity`
static long long parquet_hybrid_arrow(const unsigned int *indices, unsigned long long count, unsigned int bit_width,
                                      unsigned char *out, unsigned long long capacity)
{
    ParquetHybridWriter writer;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &writer, .bytes = EMBED_SIZEOF(writer), .val = 0);
    writer.out = out;
    writer.capacity = capacity;
    writer.ok = 1;
    writer.bit_width = bit_width;
    for (unsigned long long index = 0ULL; writer.ok && (index < count); index += 1ULL)
    {
        parquet_hybrid_put(&writer, indices[index]);
    }
    parquet_hybrid_flushed(&writer);
    return writer.ok ? (long long)writer.at : -1LL;
}

// The value at `place` of a run: an index where the place holds one, else the next pad of the record
static unsigned long long parquet_runs_value(const unsigned int *indices, unsigned long long count,
                                             unsigned long long place, ParquetShardRead *pads)
{
    return (place < count) ? indices[place] : parquet_shard_number(pads);
}

// The `count` indices written again from the record of their runs. The record holds the blob of the pads, which are
// the values past the indices that a run holds. Then it holds the count of the runs and each run's word. The word is
// the run's values
// times 2 for a repeated run, and its groups times 2 plus 1 for a literal run. The bytes, or -1 where the record does
// not fit the indices or `capacity`
static long long parquet_hybrid_runs(const unsigned int *indices, unsigned long long count, unsigned int bit_width,
                                     const unsigned char *record, unsigned long long record_bytes, unsigned char *out,
                                     unsigned long long capacity)
{
    ParquetShardRead read = {record, record_bytes, 0ULL, 1};
    unsigned long long pad_bytes = 0ULL;
    const unsigned char *const pad_blob = parquet_shard_blob(&read, &pad_bytes);
    ParquetShardRead pads = {pad_blob, pad_bytes, 0ULL, 1};
    const unsigned long long runs = parquet_shard_number(&read);
    ParquetHybridWriter writer;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &writer, .bytes = EMBED_SIZEOF(writer), .val = 0);
    writer.out = out;
    writer.capacity = capacity;
    writer.ok = read.ok;
    writer.bit_width = bit_width;
    unsigned long long place = 0ULL;
    for (unsigned long long run = 0ULL; writer.ok && read.ok && (run < runs); run += 1ULL)
    {
        const unsigned long long word = parquet_shard_number(&read);
        const unsigned long long size = word >> 1u;
        if ((word & 1ULL) == 0ULL)
        {
            parquet_hybrid_repeated(&writer, size, parquet_runs_value(indices, count, place, &pads));
            place += size;
            continue;
        }
        parquet_hybrid_number(&writer, word);
        for (unsigned long long group = 0ULL; writer.ok && pads.ok && (group < size); group += 1ULL)
        {
            unsigned long long values[8];
            for (unsigned int value = 0u; value < 8u; value += 1u)
            {
                values[value] = parquet_runs_value(indices, count, place + value, &pads);
            }
            parquet_hybrid_packed(&writer, values, 8u);
            place += 8ULL;
        }
    }
    const int ok =
        writer.ok && read.ok && pads.ok && (read.at == read.end) && (pads.at == pads.end) && (place >= count);
    return ok ? (long long)writer.at : -1LL;
}

// ---- references to values, sorted once ----

// one value: its bytes and their count, and its place in the order it came, or its entry in a dictionary
typedef struct
{
    const unsigned char *bytes;
    unsigned long long length;
    unsigned long long place;
} ParquetShardRef;

static int parquet_ref_bytes_order(const ParquetShardRef *left, const ParquetShardRef *right)
{
    const unsigned long long shorter = (left->length < right->length) ? left->length : right->length;
    const embed_iword compared = (shorter == 0ULL) ? 0
                                                   : EMBED_CALL(memor.cmp, MemoriaCfg, .src = left->bytes,
                                                                .other = right->bytes, .bytes = (embed_word)shorter);
    if (compared != 0)
    {
        return (compared < 0) ? -1 : 1;
    }
    return (left->length < right->length) ? -1 : ((left->length > right->length) ? 1 : 0);
}

// the bytes of the values first, then their places
static int parquet_ref_order(const void *left, const void *right)
{
    const ParquetShardRef *const one = (const ParquetShardRef *)left;
    const ParquetShardRef *const other = (const ParquetShardRef *)right;
    const int bytes = parquet_ref_bytes_order(one, other);
    if (bytes != 0)
    {
        return bytes;
    }
    return (one->place < other->place) ? -1 : ((one->place > other->place) ? 1 : 0);
}

static int parquet_ref_place_order(const void *left, const void *right)
{
    const unsigned long long one = ((const ParquetShardRef *)left)->place;
    const unsigned long long other = ((const ParquetShardRef *)right)->place;
    return (one < other) ? -1 : ((one > other) ? 1 : 0);
}

// `count` references put in the order `order`. 1, or 0 where the pool cannot meet the merge's room
static int parquet_refs_sorted(ParquetShardRef *refs, unsigned long long count,
                               int (*order)(const void *, const void *))
{
    if (count < 2ULL)
    {
        return 1;
    }
    // the merge's room ends with this call: the temporary tier
    ParquetShardRef *const merge = (ParquetShardRef *)platform_cell_taken(
        (embed_word)(count * EMBED_SIZEOF(ParquetShardRef)), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    if (merge == EMBED_NULL)
    {
        return 0;
    }
    (void)EMBED_CALL(memor.sort, MemoriaCfg, .dst = refs, .scratch = merge, .count = (embed_word)count,
                     .bytes = EMBED_SIZEOF(ParquetShardRef), .order = order);
    platform_cell_released(merge, platform_place_g_program_owner);
    return 1;
}

// The entry of `value` in the dictionary `sorted`, its entries sorted by their bytes. A binary search. -1 where no
// entry holds the value
static long long parquet_entry_found(const ParquetShardRef *sorted, unsigned long long entries,
                                     const ParquetShardRef *value)
{
    unsigned long long low = 0ULL;
    unsigned long long high = entries;
    while (low < high)
    {
        const unsigned long long middle = low + ((high - low) / 2ULL);
        const int compared = parquet_ref_bytes_order(&sorted[middle], value);
        if (compared == 0)
        {
            // an entry's place is below the count of entries, which fits a long long
            return (long long)sorted[middle].place;
        }
        low = (compared < 0) ? (middle + 1ULL) : low;
        high = (compared < 0) ? high : middle;
    }
    return -1LL;
}

// The entries of a dictionary's plain bytes into `refs`, each place its entry. A fixed-width entry takes `width` bytes,
// and a BYTE_ARRAY entry its four-byte length and then its bytes. 1, or 0 where the bytes do not hold `entries`
// entries exactly
static int parquet_entries_read(const unsigned char *plain, unsigned long long plain_bytes, unsigned int width,
                                unsigned long long entries, ParquetShardRef *refs)
{
    unsigned long long at = 0ULL;
    for (unsigned long long entry = 0ULL; entry < entries; entry += 1ULL)
    {
        unsigned long long length = width;
        if (width == 0u)
        {
            if ((plain_bytes - at) < 4ULL)
            {
                return 0;
            }
            length = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = plain + at, .width = MMGR_ENDIAN_32);
            at += 4ULL;
        }
        if (length > (plain_bytes - at))
        {
            return 0;
        }
        refs[entry].bytes = plain + at;
        refs[entry].length = length;
        refs[entry].place = entry;
        at += length;
    }
    return at == plain_bytes;
}

// ---- codecs ----

// The zstd frame's checksum flag: bit 2 of the byte after the magic number
static unsigned int parquet_zstd_checksum(const unsigned char *frame, unsigned long long bytes)
{
    return ((bytes > 4ULL) && ((frame[4] & 0x04u) != 0u)) ? 1u : 0u;
}

// The bytes `plain` coded again under `codec` and its record into `out`. The bytes, or -1 where the record does not fit
static long long parquet_shard_coded(ParquetCodec codec, const unsigned char *record, unsigned long long record_bytes,
                                     const unsigned char *plain, unsigned long long plain_bytes, unsigned char *out,
                                     unsigned long long capacity)
{
    ParquetShardRead read = {record, record_bytes, 0ULL, 1};
    if (codec == PARQUET_UNCOMPRESSED)
    {
        if ((plain_bytes > capacity) || (record_bytes != 0ULL))
        {
            return -1LL;
        }
        if (plain_bytes != 0ULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = plain, .bytes = (embed_word)plain_bytes);
        }
        return (long long)plain_bytes;
    }
    if (codec == PARQUET_SNAPPY)
    {
        const unsigned long long form = parquet_shard_number(&read);
        if (read.ok && (form < SNAPPY_HASHES) && (read.at == read.end))
        {
            const SnappyCompressRequest compress = {plain, plain_bytes, (unsigned int)form, out, capacity};
            return snappy_compress(&compress);
        }
        unsigned long long parse_bytes = 0ULL;
        const unsigned char *const parse = parquet_shard_blob(&read, &parse_bytes);
        unsigned long long used = 0ULL;
        const SnappyReplayRequest replay = {plain, plain_bytes, parse, parse_bytes, &used, out, capacity};
        return (read.ok && (form == SNAPPY_HASHES) && (read.at == read.end)) ? snappy_replay(&replay) : -1LL;
    }
    if (codec == PARQUET_ZSTD)
    {
        const unsigned long long zigzag = parquet_shard_number(&read);
        const unsigned long long checksum = parquet_shard_number(&read);
        const unsigned long long release = parquet_shard_number(&read);
        // Explicit cast takes the level back from its zigzag form, a small signed number
        const int level = (int)((long long)(zigzag >> 1u) ^ -(long long)(zigzag & 1ULL));
        // Explicit casts narrow the checksum and the release, which the test below holds to 1
        const ZstdLibzstdRecipe recipe = {level, (unsigned int)checksum, (unsigned int)release, 0u};
        const ZstdLibzstdRequest encode = {plain, plain_bytes, out, capacity, EMBED_NULL, 0ULL, recipe};
        return (read.ok && (read.at == read.end) && (checksum <= 1ULL) && (release < ZSTD_LIBZSTD_RELEASES))
                   ? zstd_libzstd_encode(&encode)
                   : -1LL;
    }
    return -1LL;
}

// ---- the side ----

// The state of a side's build: the record's text, the chunk in hand and its dictionary, and each cell that a chunk
// takes. `hash` is the last hash of Snappy that wrote a page, and `zstd_try` the last level and release of zstd. The
// next page tries each first
typedef struct
{
    const EngineIngestTools *tools;
    EngineError *error;
    const ParquetLeaf *leaf;
    unsigned int width;
    PlatformText text;
    int begun;
    unsigned int hash;
    unsigned int zstd_try;
    unsigned int *scratch;
    unsigned char *trial;
    unsigned long long trial_room;
    unsigned char *dictionary;
    unsigned long long dictionary_bytes;
    unsigned long long entries;
    ParquetShardRef *entry_refs;
    unsigned long long next_new;
    int first;
} ParquetShardBuild;

static int parquet_build_put(ParquetShardBuild *build, const unsigned char *bytes, unsigned long long count)
{
    if (count == 0ULL)
    {
        return 1;
    }
    // Explicit cast reads the bytes as the characters that the line writes, each the same byte
    return PARQUET_CHECK(
        ((unsigned long long)(embed_word)count == count) &&
            (mmgr_line_put_n(&build->text.line, (const char *)bytes, (embed_word)count) == (embed_word)count),
        &build->text, build->error, ENGINE_ERROR_RESOURCE);
}

static int parquet_build_number(ParquetShardBuild *build, unsigned long long value)
{
    unsigned char number[PARQUET_SHARD_NUMBER_BYTES];
    return parquet_build_put(build, number, parquet_shard_number_put(number, value));
}

// A blob's count begun: eight bytes that parquet_blob_ended fills. The place of the count
static unsigned long long parquet_blob_begun(ParquetShardBuild *build, int *ok)
{
    const unsigned long long place = platform_text_size(&build->text);
    const unsigned char room[PARQUET_SHARD_BLOB_BYTES] = {0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x00u};
    *ok = *ok && parquet_build_put(build, room, PARQUET_SHARD_BLOB_BYTES);
    return place;
}

// The blob's count at `place` written as eight bytes of LEB128: the bytes after the count
static int parquet_blob_ended(ParquetShardBuild *build, unsigned long long place, int ok)
{
    const unsigned long long bytes = platform_text_size(&build->text) - place - PARQUET_SHARD_BLOB_BYTES;
    unsigned char count[PARQUET_SHARD_BLOB_BYTES];
    for (unsigned int byte = 0u; byte < PARQUET_SHARD_BLOB_BYTES; byte += 1u)
    {
        const unsigned long long more = ((byte + 1u) < PARQUET_SHARD_BLOB_BYTES) ? 0x80ULL : 0ULL;
        count[byte] = (unsigned char)(((bytes >> (7u * byte)) & 0x7FULL) | more);
    }
    return ok &&
           PARQUET_CHECK((bytes >> (7u * PARQUET_SHARD_BLOB_BYTES)) == 0ULL, &bytes, build->error,
                         ENGINE_ERROR_REQUEST) &&
           PARQUET_CHECK(platform_text_rewritten(&build->text, place, count, PARQUET_SHARD_BLOB_BYTES), &build->text,
                         build->error, ENGINE_ERROR_RESOURCE);
}

static int parquet_build_blob(ParquetShardBuild *build, const unsigned char *bytes, unsigned long long count)
{
    return parquet_build_number(build, count) && parquet_build_put(build, bytes, count);
}

// The trial cell grown to hold `bytes`. 1, or 0 with the error set
static int parquet_trial_room(ParquetShardBuild *build, unsigned long long bytes)
{
    if (bytes <= build->trial_room)
    {
        return 1;
    }
    platform_cell_released(build->trial, platform_place_g_program_owner);
    // the trial ends with the side's build: the temporary tier
    build->trial = (unsigned char *)platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                        PLATFORM_TIER_TEMPORARY);
    build->trial_room = (build->trial != EMBED_NULL) ? bytes : 0ULL;
    return PARQUET_CHECK(build->trial != EMBED_NULL, &build->trial, build->error, ENGINE_ERROR_RESOURCE);
}

static int parquet_same(const unsigned char *one, const unsigned char *other, unsigned long long count)
{
    return (count == 0ULL) ||
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = one, .other = other, .bytes = (embed_word)count) == 0);
}

// The record of the codec that turns `plain` into `coded`, as a blob. 1, or 0 with the error set where no codec here
// writes it
static int parquet_codec_found(ParquetShardBuild *build, ParquetCodec codec, const unsigned char *plain,
                               unsigned long long plain_bytes, const unsigned char *coded,
                               unsigned long long coded_bytes)
{
    int ok = 1;
    const unsigned long long blob = parquet_blob_begun(build, &ok);
    int found = 0;
    if (codec == PARQUET_UNCOMPRESSED)
    {
        found = (plain_bytes == coded_bytes) && parquet_same(plain, coded, plain_bytes);
    }
    else if (codec == PARQUET_SNAPPY)
    {
        // a stream of the data's bytes holds at most a sixth more, its length and a few tags
        ok = ok && parquet_trial_room(build, 64ULL + plain_bytes + (plain_bytes / 6ULL));
        for (unsigned int tried = 0u; ok && !found && (tried <= SNAPPY_HASHES); tried += 1u)
        {
            const unsigned int hash = (tried == 0u) ? build->hash : PARQUET_SHARD_HASHES[tried - 1u];
            const SnappyCompressRequest compress = {plain, plain_bytes, hash, build->trial, build->trial_room};
            const long long written = snappy_compress(&compress);
            found = (written == (long long)coded_bytes) && parquet_same(build->trial, coded, coded_bytes);
            build->hash = found ? hash : build->hash;
            ok = !found || parquet_build_number(build, hash);
        }
        // a stream that no hash writes keeps its parse, which the replay writes again
        if (ok && !found)
        {
            const SnappyParseRequest sized = {coded, coded_bytes, plain_bytes, EMBED_NULL, 0ULL};
            const long long parse_bytes = snappy_parse(&sized);
            unsigned char *const parse =
                (parse_bytes > 0LL)
                    ? (unsigned char *)platform_cell_taken((embed_word)parse_bytes + 1u, platform_place_g_program_owner,
                                                           PLATFORM_TIER_TEMPORARY)
                    : EMBED_NULL;
            const SnappyParseRequest filled = {coded, coded_bytes, plain_bytes, parse, (unsigned long long)parse_bytes};
            found = (parse != EMBED_NULL) && (snappy_parse(&filled) == parse_bytes) &&
                    parquet_build_number(build, SNAPPY_HASHES) &&
                    parquet_build_blob(build, parse, (unsigned long long)parse_bytes);
            platform_cell_released(parse, platform_place_g_program_owner);
        }
    }
    else if (codec == PARQUET_ZSTD)
    {
        const unsigned int checksum = parquet_zstd_checksum(coded, coded_bytes);
        // the try that wrote the last page goes first, then each other try in order
        for (unsigned int tried = 0u; ok && !found && (tried <= PARQUET_SHARD_ZSTD_TRIES); tried += 1u)
        {
            const unsigned int one = (tried == 0u) ? build->zstd_try : (tried - 1u);
            if ((tried != 0u) && (one == build->zstd_try))
            {
                continue;
            }
            const int level = PARQUET_SHARD_ZSTD_LEVELS[one / ZSTD_LIBZSTD_RELEASES];
            const unsigned int release = PARQUET_SHARD_ZSTD_RELEASES[one % ZSTD_LIBZSTD_RELEASES];
            const ZstdLibzstdRequest encode = {
                plain, plain_bytes, EMBED_NULL, 0ULL, coded, coded_bytes, {level, checksum, release, 0u}};
            found = zstd_libzstd_encode(&encode) == (long long)coded_bytes;
            build->zstd_try = found ? one : build->zstd_try;
            // Explicit cast puts the level in zigzag form, a small signed number
            const unsigned long long zigzag =
                ((unsigned long long)(long long)level << 1u) ^ (unsigned long long)((long long)level >> 63u);
            ok = !found || (parquet_build_number(build, zigzag) && parquet_build_number(build, checksum) &&
                            parquet_build_number(build, release));
        }
    }
    ok = ok && PARQUET_CHECK(found, coded, build->error, ENGINE_ERROR_REQUEST);
    return parquet_blob_ended(build, blob, ok);
}

// The record of the runs of `count` indices at `region`, the hybrid bytes of a page at `bit_width`, as
// parquet_hybrid_runs reads it. The pads go first, as their blob, then the runs. 1, or 0 with the error set where the
// runs pass the region or bytes follow them
static int parquet_runs_found(ParquetShardBuild *build, const unsigned char *region, unsigned long long region_bytes,
                              unsigned long long count, unsigned int bit_width)
{
    const unsigned int value_bytes = (bit_width + 7u) / 8u;
    unsigned long long runs = 0ULL;
    int ok = 1;
    // the first pass writes the pads and counts the runs, and the second writes the runs
    for (unsigned int pass = 0u; ok && (pass < 2u); pass += 1u)
    {
        const unsigned long long blob = (pass == 0u) ? parquet_blob_begun(build, &ok) : 0ULL;
        ok = ok && ((pass == 0u) || parquet_build_number(build, runs));
        ParquetCursor cursor = {region, region_bytes, 0ULL, 0u};
        unsigned long long place = 0ULL;
        while (ok && (place < count))
        {
            const unsigned long long word = parquet_varint_read(&cursor);
            const unsigned long long size = word >> 1u;
            ok = PARQUET_CHECK((cursor.broken == 0u) && (size != 0ULL), region, build->error, ENGINE_ERROR_REQUEST);
            runs += (ok && (pass == 0u)) ? 1ULL : 0ULL;
            ok = ok && ((pass == 0u) || parquet_build_number(build, word));
            if (ok && ((word & 1ULL) == 0ULL))
            {
                ok = PARQUET_CHECK((cursor.byte_count - cursor.position) >= value_bytes, region, build->error,
                                   ENGINE_ERROR_REQUEST);
                const unsigned long long value =
                    (ok && (value_bytes != 0u))
                        ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = cursor.bytes + cursor.position,
                                     .width = (mmgr_endian_width)value_bytes)
                        : 0ULL;
                cursor.position += ok ? value_bytes : 0ULL;
                ok = ok && ((pass != 0u) || (place < count) || parquet_build_number(build, value));
                place += size;
                continue;
            }
            const unsigned long long packed = size * bit_width;
            ok = ok && PARQUET_CHECK((size <= (cursor.byte_count - cursor.position)) &&
                                         (packed <= (cursor.byte_count - cursor.position)),
                                     region, build->error, ENGINE_ERROR_REQUEST);
            const unsigned long long mask_bits = (bit_width >= 64u) ? ~0ULL : ((1ULL << bit_width) - 1ULL);
            for (unsigned long long value = 0ULL; ok && (pass == 0u) && (value < (8ULL * size)); value += 1ULL)
            {
                if ((place + value) < count)
                {
                    continue;
                }
                // a value of at most 32 bits starts in the low 7 bits of its first byte, and 8 bytes hold it
                const unsigned long long first_bit = value * bit_width;
                const unsigned long long first_byte = cursor.position + (first_bit >> 3u);
                const unsigned long long left = (cursor.position + packed) - first_byte;
                const unsigned int window_bytes = (left < 8ULL) ? (unsigned int)left : 8u;
                const unsigned long long window =
                    (window_bytes != 0u) ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = cursor.bytes + first_byte,
                                                      .width = (mmgr_endian_width)window_bytes)
                                         : 0ULL;
                ok = parquet_build_number(build, (window >> (first_bit & 7ULL)) & mask_bits);
            }
            cursor.position += packed;
            place += 8ULL * size;
        }
        ok = ok && PARQUET_CHECK(cursor.position == region_bytes, region, build->error, ENGINE_ERROR_REQUEST);
        ok = (pass != 0u) || parquet_blob_ended(build, blob, ok);
    }
    return ok;
}

// The part of a page past its levels: its values, plain or as dictionary indices. `present` values. The record takes
// the encoding, the indices' width and form, and the lengths of a BYTE_ARRAY page's values
static int parquet_values_found(ParquetShardBuild *build, unsigned int encoding, const unsigned char *region,
                                unsigned long long region_bytes, unsigned long long present)
{
    const unsigned int width = build->width;
    const int indexed = (encoding == PARQUET_PLAIN_DICTIONARY) || (encoding == PARQUET_RLE_DICTIONARY);
    int ok = PARQUET_CHECK(indexed || (encoding == PARQUET_PLAIN), region, build->error, ENGINE_ERROR_REQUEST) &&
             parquet_build_number(build, indexed ? 1ULL : 0ULL);
    if (ok && !indexed)
    {
        ok = PARQUET_CHECK((width == 0u) || (present == (region_bytes / width)), region, build->error,
                           ENGINE_ERROR_REQUEST) &&
             PARQUET_CHECK((width == 0u) || ((region_bytes % width) == 0ULL), region, build->error,
                           ENGINE_ERROR_REQUEST);
        if (ok && (width == 0u))
        {
            const unsigned long long blob = parquet_blob_begun(build, &ok);
            unsigned long long at = 0ULL;
            for (unsigned long long value = 0ULL; ok && (value < present); value += 1ULL)
            {
                ok = PARQUET_CHECK((region_bytes - at) >= 4ULL, region, build->error, ENGINE_ERROR_REQUEST);
                const unsigned long long length =
                    ok ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = region + at, .width = MMGR_ENDIAN_32) : 0ULL;
                at += 4ULL;
                ok = ok && PARQUET_CHECK(length <= (region_bytes - at), region, build->error, ENGINE_ERROR_REQUEST) &&
                     parquet_build_number(build, length);
                at += length;
            }
            ok = parquet_blob_ended(build, blob, ok) &&
                 PARQUET_CHECK(at == region_bytes, region, build->error, ENGINE_ERROR_REQUEST);
        }
        return ok;
    }
    // The record holds the width of the indices plus 1. A page of no present value may store no width byte, and its
    // record then holds 0
    if (ok && (present == 0ULL) && (region_bytes == 0ULL))
    {
        return parquet_build_number(build, 0ULL) && parquet_build_number(build, PARQUET_SHARD_ARROW) &&
               ((width != 0u) || parquet_build_blob(build, EMBED_NULL, 0ULL));
    }
    ok = ok && PARQUET_CHECK((region_bytes != 0ULL) && (build->dictionary != EMBED_NULL), region, build->error,
                             ENGINE_ERROR_REQUEST);
    const unsigned int bit_width = ok ? region[0] : 0u;
    const ParquetHybridRead read = {region + 1u, region_bytes - 1ULL, bit_width, present, build->scratch};
    ok = ok && PARQUET_CHECK(parquet_hybrid_decode(&read), region, build->error, ENGINE_ERROR_REQUEST) &&
         parquet_build_number(build, (unsigned long long)bit_width + 1ULL);
    for (unsigned long long value = 0ULL; ok && (value < present); value += 1ULL)
    {
        const unsigned long long entry = build->scratch[value];
        ok = PARQUET_CHECK(entry < build->entries, region, build->error, ENGINE_ERROR_REQUEST);
        build->first = build->first && (entry <= build->next_new);
        build->next_new += (entry == build->next_new) ? 1ULL : 0ULL;
    }
    // the indices as Arrow's encoder writes them, or the record of their runs
    ok = ok && parquet_trial_room(build, region_bytes + 64ULL);
    const long long arrow =
        ok ? parquet_hybrid_arrow(build->scratch, present, bit_width, build->trial, build->trial_room) : -1LL;
    const int arrowed =
        (arrow == (long long)(region_bytes - 1ULL)) && parquet_same(build->trial, region + 1u, region_bytes - 1ULL);
    ok = ok && parquet_build_number(build, arrowed ? PARQUET_SHARD_ARROW : PARQUET_SHARD_RUNS);
    if (ok && !arrowed)
    {
        const unsigned long long blob = parquet_blob_begun(build, &ok);
        ok = ok && parquet_runs_found(build, region + 1u, region_bytes - 1ULL, present, bit_width);
        ok = parquet_blob_ended(build, blob, ok);
    }
    if (ok && (width == 0u))
    {
        const unsigned long long blob = parquet_blob_begun(build, &ok);
        for (unsigned long long value = 0ULL; ok && (value < present); value += 1ULL)
        {
            ok = parquet_build_number(build, build->entry_refs[build->scratch[value]].length);
        }
        ok = parquet_blob_ended(build, blob, ok);
    }
    return ok;
}

// The present values of a page: the definition levels at their ceiling, or every level where the ceiling is 0
static int parquet_present_counted(ParquetShardBuild *build, const unsigned char *levels, unsigned long long bytes,
                                   unsigned long long level_count, unsigned long long *present)
{
    const unsigned int max = build->leaf->definition_max;
    *present = level_count;
    if (max == 0u)
    {
        return 1;
    }
    const ParquetHybridRead read = {levels, bytes, parquet_level_width(max), level_count, build->scratch};
    if (!PARQUET_CHECK(parquet_hybrid_decode(&read), levels, build->error, ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    unsigned long long counted = 0ULL;
    for (unsigned long long level = 0ULL; level < level_count; level += 1ULL)
    {
        counted += (build->scratch[level] == max) ? 1ULL : 0ULL;
    }
    *present = counted;
    return 1;
}

// A cell of `bytes` bytes on the temporary tier, which the caller gives back. EMBED_NULL with the error set where the
// pool cannot meet it
static unsigned char *parquet_build_cell(ParquetShardBuild *build, unsigned long long bytes)
{
    unsigned char *const cell = (unsigned char *)platform_cell_taken(
        (embed_word)bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    (void)PARQUET_CHECK(cell != EMBED_NULL, &cell, build->error, ENGINE_ERROR_RESOURCE);
    return cell;
}

// A dictionary page: its plain bytes kept for the chunk and its entries read, and its codec's record. The entries must
// differ, since the writer finds each value's entry by its bytes
static int parquet_dictionary_found(ParquetShardBuild *build, const ParquetPageHeader *header,
                                    const unsigned char *body, ParquetCodec codec)
{
    platform_cell_released(build->entry_refs, platform_place_g_program_owner);
    platform_cell_released(build->dictionary, platform_place_g_program_owner);
    build->entry_refs = EMBED_NULL;
    build->dictionary_bytes = header->uncompressed_bytes;
    build->entries = header->level_count;
    build->next_new = 0ULL;
    build->first = 1;
    build->dictionary = parquet_build_cell(build, build->dictionary_bytes);
    const EngineBytesRequest inflate = {body, header->compressed_bytes, build->dictionary, build->dictionary_bytes};
    int ok =
        (build->dictionary != EMBED_NULL) &&
        PARQUET_CHECK((header->encoding == PARQUET_PLAIN) || (header->encoding == PARQUET_PLAIN_DICTIONARY), header,
                      build->error, ENGINE_ERROR_REQUEST) &&
        PARQUET_CHECK(parquet_body_inflate(build->tools, &inflate, codec), body, build->error, ENGINE_ERROR_REQUEST) &&
        PARQUET_CHECK(build->entries <= (build->dictionary_bytes + 1ULL), header, build->error, ENGINE_ERROR_REQUEST);
    // the entries last for the chunk: the temporary tier, given back at the next dictionary or the build's end
    build->entry_refs =
        ok ? (ParquetShardRef *)platform_cell_cleared(build->entries + 1ULL, EMBED_SIZEOF(ParquetShardRef),
                                                      platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    ok = ok &&
         PARQUET_CHECK(build->entry_refs != EMBED_NULL, &build->entry_refs, build->error, ENGINE_ERROR_RESOURCE) &&
         PARQUET_CHECK(parquet_entries_read(build->dictionary, build->dictionary_bytes, build->width, build->entries,
                                            build->entry_refs),
                       build->dictionary, build->error, ENGINE_ERROR_REQUEST);
    // a sorted copy shows two entries of the same bytes side by side
    ParquetShardRef *const sorted = ok ? (ParquetShardRef *)platform_cell_taken(
                                             (embed_word)((build->entries + 1ULL) * EMBED_SIZEOF(ParquetShardRef)),
                                             platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                                       : EMBED_NULL;
    ok = ok && PARQUET_CHECK(sorted != EMBED_NULL, &sorted, build->error, ENGINE_ERROR_RESOURCE);
    if (ok && (build->entries != 0ULL))
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = sorted, .src = build->entry_refs,
                   .bytes = (embed_word)(build->entries * EMBED_SIZEOF(ParquetShardRef)));
        ok = PARQUET_CHECK(parquet_refs_sorted(sorted, build->entries, &parquet_ref_order), sorted, build->error,
                           ENGINE_ERROR_RESOURCE);
    }
    for (unsigned long long entry = 1ULL; ok && (entry < build->entries); entry += 1ULL)
    {
        ok = PARQUET_CHECK(parquet_ref_bytes_order(&sorted[entry - 1ULL], &sorted[entry]) != 0, &sorted[entry],
                           build->error, ENGINE_ERROR_REQUEST);
    }
    platform_cell_released(sorted, platform_place_g_program_owner);
    return ok && parquet_codec_found(build, codec, build->dictionary, build->dictionary_bytes, body,
                                     header->compressed_bytes);
}

// A data page, V1 or V2: its levels, its present values, its values' record and its codec's record
static int parquet_data_found(ParquetShardBuild *build, const ParquetPageHeader *header, const unsigned char *body,
                              ParquetCodec codec)
{
    const ParquetLeaf *const leaf = build->leaf;
    const int v1 = header->page_type == PARQUET_DATA_PAGE;
    // a V1 body decodes whole. A V2 body keeps its levels plain, and only its values may pass the codec
    const unsigned long long level_bytes = v1 ? 0ULL : (header->repetition_bytes + header->definition_bytes);
    int ok = PARQUET_CHECK((level_bytes <= header->compressed_bytes) && (level_bytes <= header->uncompressed_bytes),
                           header, build->error, ENGINE_ERROR_REQUEST);
    const unsigned long long plain_bytes = ok ? (header->uncompressed_bytes - level_bytes) : 0ULL;
    const unsigned long long coded_bytes = ok ? (header->compressed_bytes - level_bytes) : 0ULL;
    const ParquetCodec page_codec = (v1 || (header->values_compressed != 0u)) ? codec : PARQUET_UNCOMPRESSED;
    unsigned char *const plain = ok ? parquet_build_cell(build, plain_bytes) : EMBED_NULL;
    const EngineBytesRequest inflate = {body + level_bytes, coded_bytes, plain, plain_bytes};
    ok = (plain != EMBED_NULL) && PARQUET_CHECK(parquet_body_inflate(build->tools, &inflate, page_codec), body,
                                                build->error, ENGINE_ERROR_REQUEST);
    // V1 levels lie at the body's start, each run of them after its four-byte length: the repetition levels, then the
    // definition levels. A ceiling of 0 stores no run
    const unsigned char *levels = body;
    unsigned long long levels_kept = level_bytes;
    const unsigned char *definition = body + header->repetition_bytes;
    unsigned long long definition_bytes = header->definition_bytes;
    if (ok && v1)
    {
        unsigned long long at = 0ULL;
        for (unsigned int run = 0u; ok && (run < 2u); run += 1u)
        {
            const unsigned int max = (run == 0u) ? leaf->repetition_max : leaf->definition_max;
            if (max == 0u)
            {
                continue;
            }
            ok = PARQUET_CHECK((plain_bytes - at) >= 4ULL, plain, build->error, ENGINE_ERROR_REQUEST);
            const unsigned long long length =
                ok ? EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = plain + at, .width = MMGR_ENDIAN_32) : 0ULL;
            ok = ok && PARQUET_CHECK(length <= (plain_bytes - at - 4ULL), plain, build->error, ENGINE_ERROR_REQUEST);
            definition = plain + at + 4ULL;
            definition_bytes = length;
            at += ok ? (4ULL + length) : 0ULL;
        }
        levels = plain;
        levels_kept = at;
    }
    const unsigned char *const values = v1 ? (plain + levels_kept) : plain;
    const unsigned long long values_bytes = v1 ? (plain_bytes - levels_kept) : plain_bytes;
    unsigned long long present = 0ULL;
    ok = ok && parquet_build_blob(build, levels, levels_kept) &&
         parquet_present_counted(build, definition, definition_bytes, header->level_count, &present) &&
         parquet_build_number(build, present) &&
         parquet_values_found(build, header->encoding, values, values_bytes, present) &&
         parquet_codec_found(build, page_codec, plain, plain_bytes, body + level_bytes, coded_bytes);
    platform_cell_released(plain, platform_place_g_program_owner);
    return ok;
}

// The record of one column chunk: its place, its bytes, its codec, its pages and the form of its dictionary
static int parquet_chunk_found(ParquetShardBuild *build, const char *path, const ParquetChunk *chunk)
{
    platform_cell_released(build->scratch, platform_place_g_program_owner);
    build->scratch = (unsigned int *)platform_cell_cleared(chunk->level_count + 1ULL, EMBED_SIZEOF(unsigned int),
                                                           platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const bytes = parquet_build_cell(build, chunk->compressed_bytes);
    int ok = PARQUET_CHECK(build->scratch != EMBED_NULL, &build->scratch, build->error, ENGINE_ERROR_RESOURCE) &&
             (bytes != EMBED_NULL);
    if (ok)
    {
        const EngineFileRange range = {path, chunk->first_byte, chunk->compressed_bytes, bytes};
        ok = PARQUET_CHECK(build->tools->read(&range) == (long long)chunk->compressed_bytes, path, build->error,
                           ENGINE_ERROR_REQUEST);
    }
    ok = ok && parquet_build_number(build, chunk->first_byte) && parquet_build_number(build, chunk->compressed_bytes) &&
         parquet_build_number(build, chunk->codec);
    platform_cell_released(build->dictionary, platform_place_g_program_owner);
    build->dictionary = EMBED_NULL;
    build->entries = 0ULL;
    ParquetCursor pages = {bytes, chunk->compressed_bytes, 0ULL, 0u};
    unsigned long long levels_done = 0ULL;
    while (ok && (pages.position < pages.byte_count))
    {
        const unsigned long long header_at = pages.position;
        ParquetPageHeader header;
        ok = PARQUET_CHECK(parquet_page_header_read(&pages, &header) &&
                               (header.compressed_bytes <= (pages.byte_count - pages.position)),
                           bytes, build->error, ENGINE_ERROR_REQUEST);
        const unsigned char *const body = bytes + pages.position;
        const unsigned long long kind = (header.page_type == PARQUET_DICTIONARY_PAGE) ? PARQUET_SHARD_DICTIONARY
                                        : (header.page_type == PARQUET_DATA_PAGE)     ? PARQUET_SHARD_V1
                                        : (header.page_type == PARQUET_DATA_PAGE_V2)  ? PARQUET_SHARD_V2
                                                                                      : PARQUET_SHARD_CHUNK_END;
        ok = ok && PARQUET_CHECK(kind != PARQUET_SHARD_CHUNK_END, &header, build->error, ENGINE_ERROR_REQUEST) &&
             PARQUET_CHECK((kind == PARQUET_SHARD_DICTIONARY) ||
                               (header.level_count <= (chunk->level_count - levels_done)),
                           &header, build->error, ENGINE_ERROR_REQUEST) &&
             parquet_build_number(build, kind) &&
             parquet_build_blob(build, bytes + header_at, pages.position - header_at);
        pages.position += ok ? header.compressed_bytes : 0ULL;
        if (ok && (kind == PARQUET_SHARD_DICTIONARY))
        {
            ok = parquet_dictionary_found(build, &header, body, chunk->codec);
        }
        else if (ok)
        {
            ok = parquet_data_found(build, &header, body, chunk->codec);
            levels_done += header.level_count;
        }
    }
    ok = ok && PARQUET_CHECK(levels_done == chunk->level_count, chunk, build->error, ENGINE_ERROR_REQUEST) &&
         parquet_build_number(build, PARQUET_SHARD_CHUNK_END);
    // a dictionary in the order of its values' first places needs no bytes of its own
    const int first = (build->dictionary == EMBED_NULL) || (build->first && (build->next_new == build->entries));
    ok = ok && parquet_build_number(build, first ? PARQUET_SHARD_FIRST : PARQUET_SHARD_KEPT) &&
         (first || parquet_build_blob(build, build->dictionary, build->dictionary_bytes));
    platform_cell_released(bytes, platform_place_g_program_owner);
    return ok;
}

static int parquet_piece_order(const void *left, const void *right)
{
    const unsigned long long one = ((const ParquetShardPiece *)left)->at;
    const unsigned long long other = ((const ParquetShardPiece *)right)->at;
    return (one < other) ? -1 : ((one > other) ? 1 : 0);
}

// The table of the chunks after the first leaf's record, and the file less its chunks after it. One pass over the file
// in blocks takes the CRC-32 of every byte and the bytes outside the chunks, as hdf5_bridge_side takes them
static int parquet_outside_found(ParquetShardBuild *build, const char *path, unsigned long long file_bytes,
                                 const ParquetShardPiece *pieces, unsigned long long count, unsigned long long *crc)
{
    int ok = parquet_build_number(build, count);
    for (unsigned long long piece = 0ULL; ok && (piece < count); piece += 1ULL)
    {
        ok = parquet_build_number(build, pieces[piece].at) && parquet_build_number(build, pieces[piece].bytes);
    }
    unsigned char *const block = ok ? parquet_build_cell(build, PARQUET_SHARD_FILL_BLOCK) : EMBED_NULL;
    ok = ok && (block != EMBED_NULL);
    unsigned long long piece = 0ULL;
    *crc = 0ULL;
    for (unsigned long long at = 0ULL; ok && (at < file_bytes);)
    {
        const unsigned long long left = file_bytes - at;
        const unsigned long long bytes = (left < PARQUET_SHARD_FILL_BLOCK) ? left : PARQUET_SHARD_FILL_BLOCK;
        const EngineFileRange range = {path, at, bytes, block};
        ok = PARQUET_CHECK(build->tools->read(&range) == (long long)bytes, path, build->error, ENGINE_ERROR_REQUEST);
        *crc = ok ? zip_crc32_continue(*crc, block, bytes) : *crc;
        for (unsigned long long within = 0ULL; ok && (within < bytes);)
        {
            const unsigned long long position = at + within;
            while ((piece < count) && ((pieces[piece].at + pieces[piece].bytes) <= position))
            {
                piece += 1ULL;
            }
            const int inside = (piece < count) && (pieces[piece].at <= position);
            const unsigned long long run_end =
                inside ? (pieces[piece].at + pieces[piece].bytes) : ((piece < count) ? pieces[piece].at : file_bytes);
            const unsigned long long run =
                ((run_end - position) < (bytes - within)) ? (run_end - position) : (bytes - within);
            ok = inside || parquet_build_put(build, block + within, run);
            within += run;
        }
        at += bytes;
    }
    platform_cell_released(block, platform_place_g_program_owner);
    return ok;
}

// The side's tables, as fits_side_taken takes them. They hold a leaf for each leaf of the schema, with the file's bytes
// in each member. The file's name goes on the first leaf alone. The bytes copy the build's text. 1, or 0 with the
// error set
static int parquet_side_taken(ParquetShardBuild *build, const char *path, unsigned long long leaves,
                              const unsigned long long *starts, EngineSideBytes *side)
{
    const char *const slash =
        EMBED_CALL(cellul.chr_last, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR, .byte = '/');
    const char *const back =
        EMBED_CALL(cellul.chr_last, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR, .byte = '\\');
    const char *const last = ((back != EMBED_NULL) && ((slash == EMBED_NULL) || (back > slash))) ? back : slash;
    const char *const name = (last != EMBED_NULL) ? (last + 1) : path;
    const unsigned long long name_length =
        EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = name, .cap = PLATFORM_TEXT_TO_TERMINATOR);
    const unsigned long long bytes = platform_text_size(&build->text);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    const embed_word words = (embed_word)leaves + 1u;
    // The side goes back to the caller, which gives it back through krep_side_release. No call holds that life: the
    // persistent tier
    side->pixel_at = (unsigned long long *)platform_cell_cleared(
        words, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->pixel_stored = (unsigned long long *)platform_cell_cleared(
        words, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->byte_start = (unsigned long long *)platform_cell_cleared(
        words, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->bytes = (unsigned char *)platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                       PLATFORM_TIER_PERSISTENT);
    side->name_start = (unsigned long long *)platform_cell_cleared(
        words, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->names = (char *)platform_cell_taken((embed_word)name_length + 1u, platform_place_g_program_owner,
                                              PLATFORM_TIER_PERSISTENT);
    side->member_crc = (unsigned long long *)platform_cell_cleared(
        words, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_bytes = (unsigned long long *)platform_cell_cleared(
        words, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    int ok = PARQUET_CHECK((side->pixel_at != EMBED_NULL) && (side->pixel_stored != EMBED_NULL) &&
                               (side->byte_start != EMBED_NULL) && (side->bytes != EMBED_NULL) &&
                               (side->name_start != EMBED_NULL) && (side->names != EMBED_NULL) &&
                               (side->member_crc != EMBED_NULL) && (side->member_bytes != EMBED_NULL),
                           side, build->error, ENGINE_ERROR_RESOURCE) &&
             PARQUET_CHECK(platform_text_read(&build->text, 0ULL, side->bytes, bytes), &build->text, build->error,
                           ENGINE_ERROR_RESOURCE);
    if (ok)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = side->names, .src = name, .bytes = (embed_word)name_length);
        for (unsigned long long leaf = 0ULL; leaf < leaves; leaf += 1ULL)
        {
            side->byte_start[leaf] = starts[leaf];
            side->name_start[leaf + 1ULL] = name_length;
        }
        side->byte_start[leaves] = bytes;
        side->leaves = leaves;
    }
    return ok;
}

static void parquet_shard_side_release(EngineSideBytes *side)
{
    platform_cell_released(side->pixel_at, platform_place_g_program_owner);
    platform_cell_released(side->pixel_stored, platform_place_g_program_owner);
    platform_cell_released(side->byte_start, platform_place_g_program_owner);
    platform_cell_released(side->bytes, platform_place_g_program_owner);
    platform_cell_released(side->name_start, platform_place_g_program_owner);
    platform_cell_released(side->names, platform_place_g_program_owner);
    platform_cell_released(side->member_crc, platform_place_g_program_owner);
    platform_cell_released(side->member_bytes, platform_place_g_program_owner);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
}

// The chunks of every row group and leaf of `footer`, sorted by their places into `pieces`. 1, or 0 with the error set
// where two chunks share bytes or a chunk passes the file's footer
static int parquet_pieces_found(const ParquetFooter *footer, ParquetShardPiece *pieces, EngineError *error)
{
    unsigned long long count = 0ULL;
    for (unsigned int group = 0u; group < footer->row_group_count; group += 1u)
    {
        for (unsigned int leaf = 0u; leaf < footer->leaf_count; leaf += 1u)
        {
            const ParquetChunk *const chunk = &footer->row_group[group].chunk[leaf];
            pieces[count].at = chunk->first_byte;
            pieces[count].bytes = chunk->compressed_bytes;
            pieces[count].crc = 0ULL;
            count += 1ULL;
        }
    }
    // the merge's room ends with this call: the temporary tier
    ParquetShardPiece *const merge =
        (ParquetShardPiece *)platform_cell_taken((embed_word)((count + 1ULL) * EMBED_SIZEOF(ParquetShardPiece)),
                                                 platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = PARQUET_CHECK(merge != EMBED_NULL, &merge, error, ENGINE_ERROR_RESOURCE);
    if (ok && (count > 1ULL))
    {
        (void)EMBED_CALL(memor.sort, MemoriaCfg, .dst = pieces, .scratch = merge, .count = (embed_word)count,
                         .bytes = EMBED_SIZEOF(ParquetShardPiece), .order = &parquet_piece_order);
    }
    platform_cell_released(merge, platform_place_g_program_owner);
    unsigned long long past = PARQUET_MAGIC_BYTES;
    for (unsigned long long piece = 0ULL; ok && (piece < count); piece += 1ULL)
    {
        ok =
            PARQUET_CHECK((pieces[piece].at >= past) && (pieces[piece].bytes <= (footer->footer_at - pieces[piece].at)),
                          &pieces[piece], error, ENGINE_ERROR_REQUEST);
        past = pieces[piece].at + pieces[piece].bytes;
    }
    return ok;
}

long parquet_shard_side(const ParquetShardRequest *request)
{
    if ((request == EMBED_NULL) || (request->error == EMBED_NULL) || (request->side == EMBED_NULL))
    {
        return -1L;
    }
    EngineError *const error = request->error;
    ParquetShardBuild build;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &build, .bytes = EMBED_SIZEOF(build), .val = 0);
    build.tools = request->tools;
    build.error = error;
    build.hash = SNAPPY_HASH_MASKED_WIDE;
    // the footer, the pieces and the leaves' starts end with this call: the temporary tier
    ParquetFooter *const footer = (ParquetFooter *)platform_cell_taken(
        EMBED_SIZEOF(ParquetFooter), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    ParquetShardPiece *const pieces = (ParquetShardPiece *)platform_cell_taken(
        (embed_word)((PARQUET_SHARD_CHUNKS_MAX + 1u) * EMBED_SIZEOF(ParquetShardPiece)), platform_place_g_program_owner,
        PLATFORM_TIER_TEMPORARY);
    unsigned long long starts[PARQUET_LEAVES_MAX + 1u];
    int ok = PARQUET_CHECK((footer != EMBED_NULL) && (pieces != EMBED_NULL), &footer, error, ENGINE_ERROR_RESOURCE) &&
             parquet_footer_read(request->tools, request->path, footer, error) &&
             PARQUET_CHECK((footer->leaf_count != 0u) && (footer->row_group_count != 0u), footer, error,
                           ENGINE_ERROR_REQUEST) &&
             parquet_pieces_found(footer, pieces, error);
    const long long file_bytes = ok ? request->tools->size(request->path) : -1LL;
    ok = ok && PARQUET_CHECK(file_bytes > 0LL, request->path, error, ENGINE_ERROR_REQUEST);
    if (ok)
    {
        // Explicit cast widens the largest size that the machine can address
        platform_text_begun(&build.text, (unsigned long long)~(embed_word)0U, platform_place_g_program_owner,
                            PLATFORM_TIER_MOVABLE);
        build.begun = 1;
    }
    unsigned long long crc = 0ULL;
    unsigned long long first_record = 0ULL;
    for (unsigned int leaf = 0u; ok && (leaf < footer->leaf_count); leaf += 1u)
    {
        build.leaf = &footer->leaf[leaf];
        build.width = parquet_value_width(build.leaf);
        starts[leaf] = platform_text_size(&build.text);
        ok = PARQUET_CHECK((build.width != 0u) || (build.leaf->physical == PARQUET_BYTE_ARRAY), build.leaf, error,
                           ENGINE_ERROR_REQUEST) &&
             parquet_build_number(&build, (unsigned long long)build.leaf->physical) &&
             parquet_build_number(&build, build.width) && parquet_build_number(&build, build.leaf->definition_max) &&
             parquet_build_number(&build, build.leaf->repetition_max) &&
             parquet_build_number(&build, footer->row_group_count);
        for (unsigned int group = 0u; ok && (group < footer->row_group_count); group += 1u)
        {
            ok = parquet_chunk_found(&build, request->path, &footer->row_group[group].chunk[leaf]);
        }
        if (ok && (leaf == 0u))
        {
            first_record = platform_text_size(&build.text) - starts[0];
            ok = parquet_outside_found(&build, request->path, (unsigned long long)file_bytes, pieces,
                                       (unsigned long long)footer->row_group_count * footer->leaf_count, &crc);
        }
    }
    // a side that the pool meets in part goes back whole
    const int taken = ok && parquet_side_taken(&build, request->path, footer->leaf_count, starts, request->side);
    if (ok && !taken)
    {
        parquet_shard_side_release(request->side);
    }
    ok = taken;
    if (ok)
    {
        request->side->pixel_stored[0] = first_record;
        for (unsigned long long leaf = 0ULL; leaf < request->side->leaves; leaf += 1ULL)
        {
            request->side->member_bytes[leaf] = (unsigned long long)file_bytes;
            request->side->member_crc[leaf] = crc;
        }
    }
    if (build.begun)
    {
        platform_text_ended(&build.text);
    }
    platform_cell_released(build.entry_refs, platform_place_g_program_owner);
    platform_cell_released(build.dictionary, platform_place_g_program_owner);
    platform_cell_released(build.trial, platform_place_g_program_owner);
    platform_cell_released(build.scratch, platform_place_g_program_owner);
    platform_cell_released(pieces, platform_place_g_program_owner);
    platform_cell_released(footer, platform_place_g_program_owner);
    return ok ? 0L : -1L;
}

// ---- the writer ----

// one page of a chunk as the writer reads its record. `values_at` and `values_bytes` place its values in the chunk's
// part of the lanes. `index_at` places a dictionary page's indices among the chunk's indices
typedef struct
{
    unsigned long long kind;
    const unsigned char *header;
    unsigned long long header_bytes;
    ParquetPageHeader parsed;
    const unsigned char *levels;
    unsigned long long levels_bytes;
    unsigned long long present;
    unsigned long long indexed;
    unsigned long long bit_width;
    unsigned long long index_form;
    const unsigned char *runs;
    unsigned long long runs_bytes;
    const unsigned char *lengths;
    unsigned long long lengths_bytes;
    const unsigned char *codec;
    unsigned long long codec_bytes;
    unsigned long long values_at;
    unsigned long long values_bytes;
    unsigned long long index_at;
} ParquetShardPage;

// The record of the next page, or the end of the chunk's pages with `page->kind` PARQUET_SHARD_CHUNK_END. 1, or 0
// where the record does not read
static int parquet_page_read(ParquetShardRead *read, unsigned int width, ParquetShardPage *page)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = page, .bytes = EMBED_SIZEOF(*page), .val = 0);
    page->kind = parquet_shard_number(read);
    if (!read->ok || (page->kind == PARQUET_SHARD_CHUNK_END))
    {
        return read->ok;
    }
    page->header = parquet_shard_blob(read, &page->header_bytes);
    ParquetCursor cursor = {page->header, page->header_bytes, 0ULL, 0u};
    int ok = read->ok && (page->kind < PARQUET_SHARD_CHUNK_END) && parquet_page_header_read(&cursor, &page->parsed) &&
             (cursor.position == page->header_bytes);
    if (ok && (page->kind != PARQUET_SHARD_DICTIONARY))
    {
        page->levels = parquet_shard_blob(read, &page->levels_bytes);
        page->present = parquet_shard_number(read);
        page->indexed = parquet_shard_number(read);
        if (page->indexed != 0ULL)
        {
            page->bit_width = parquet_shard_number(read);
            page->index_form = parquet_shard_number(read);
            page->runs =
                (page->index_form == PARQUET_SHARD_RUNS) ? parquet_shard_blob(read, &page->runs_bytes) : EMBED_NULL;
        }
        page->lengths = (width == 0u) ? parquet_shard_blob(read, &page->lengths_bytes) : EMBED_NULL;
        ok = read->ok && (page->bit_width <= (PARQUET_HYBRID_BITS_MAX + 1ULL)) &&
             ((page->index_form == PARQUET_SHARD_ARROW) || (page->index_form == PARQUET_SHARD_RUNS));
    }
    page->codec = parquet_shard_blob(read, &page->codec_bytes);
    return ok && read->ok;
}

// The values' bytes of a page from its lengths, or its present values times `width`. 1, or 0 where the lengths do not
// read
static int parquet_page_values(ParquetShardPage *page, unsigned int width)
{
    if (width != 0u)
    {
        page->values_bytes = page->present * width;
        return 1;
    }
    ParquetShardRead lengths = {page->lengths, page->lengths_bytes, 0ULL, 1};
    unsigned long long total = 0ULL;
    for (unsigned long long value = 0ULL; lengths.ok && (value < page->present); value += 1ULL)
    {
        total += parquet_shard_number(&lengths);
    }
    page->values_bytes = total;
    return lengths.ok && (lengths.at == lengths.end);
}

// The state of one chunk's write: its pages, its dictionary and its indices, and the values of its part of the lanes
typedef struct
{
    const unsigned char *values;
    unsigned long long values_bytes;
    unsigned int width;
    ParquetCodec codec;
    ParquetShardPage *pages;
    unsigned long long page_count;
    ParquetShardRef *dictionary;
    unsigned long long entries;
    unsigned int *indices;
    unsigned long long index_count;
    const unsigned char *kept;
    unsigned long long kept_bytes;
    unsigned long long form;
} ParquetShardChunk;

// The value at `value` of `page` into `ref`, from its lengths where `lengths` reads them in turn
static void parquet_value_ref(const ParquetShardChunk *chunk, const ParquetShardPage *page, ParquetShardRead *lengths,
                              unsigned long long *at, ParquetShardRef *ref)
{
    ref->length = (chunk->width != 0u) ? chunk->width : parquet_shard_number(lengths);
    ref->bytes = chunk->values + page->values_at + *at;
    *at += ref->length;
}

// The chunk's dictionary, from its kept bytes or from its values in the order of their first places. Each dictionary
// value also gets its index into the chunk's indices. 1, or 0 where the dictionary does not hold the values
static int parquet_dictionary_built(ParquetShardChunk *chunk, unsigned long long entries)
{
    // the refs of every dictionary value, sorted by their bytes and places
    ParquetShardRef *const refs =
        (ParquetShardRef *)platform_cell_cleared(chunk->index_count + 1ULL, EMBED_SIZEOF(ParquetShardRef),
                                                 platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = refs != EMBED_NULL;
    unsigned long long count = 0ULL;
    for (unsigned long long page = 0ULL; ok && (page < chunk->page_count); page += 1ULL)
    {
        const ParquetShardPage *const one = &chunk->pages[page];
        if ((one->kind == PARQUET_SHARD_DICTIONARY) || (one->indexed == 0ULL))
        {
            continue;
        }
        ParquetShardRead lengths = {one->lengths, one->lengths_bytes, 0ULL, 1};
        unsigned long long at = 0ULL;
        for (unsigned long long value = 0ULL; value < one->present; value += 1ULL)
        {
            parquet_value_ref(chunk, one, &lengths, &at, &refs[count]);
            refs[count].place = count;
            count += 1ULL;
        }
    }
    chunk->dictionary =
        ok ? (ParquetShardRef *)platform_cell_cleared(entries + 1ULL, EMBED_SIZEOF(ParquetShardRef),
                                                      platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    chunk->entries = entries;
    ok = ok && (chunk->dictionary != EMBED_NULL) && (count == chunk->index_count);
    if (ok && (chunk->form == PARQUET_SHARD_KEPT))
    {
        ok = parquet_entries_read(chunk->kept, chunk->kept_bytes, chunk->width, entries, chunk->dictionary);
    }
    else if (ok)
    {
        // The first of each run of equal values in the sorted refs is the value's first place. Those firsts in the
        // order of their places are the dictionary
        ok = parquet_refs_sorted(refs, count, &parquet_ref_order);
        unsigned long long found = 0ULL;
        for (unsigned long long value = 0ULL; ok && (value < count); value += 1ULL)
        {
            if ((value != 0ULL) && (parquet_ref_bytes_order(&refs[value - 1ULL], &refs[value]) == 0))
            {
                continue;
            }
            ok = found < entries;
            if (ok)
            {
                chunk->dictionary[found] = refs[value];
            }
            found += 1ULL;
        }
        ok = ok && (found == entries) && parquet_refs_sorted(chunk->dictionary, entries, &parquet_ref_place_order);
        for (unsigned long long entry = 0ULL; ok && (entry < entries); entry += 1ULL)
        {
            chunk->dictionary[entry].place = entry;
        }
        // the refs go back to the order of their places, for the indices below
        ok = ok && parquet_refs_sorted(refs, count, &parquet_ref_place_order);
    }
    // each value's entry, by a binary search of the entries sorted by their bytes
    ParquetShardRef *const sorted =
        ok ? (ParquetShardRef *)platform_cell_taken((embed_word)((entries + 1ULL) * EMBED_SIZEOF(ParquetShardRef)),
                                                    platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    ok = ok && (sorted != EMBED_NULL);
    if (ok && (entries != 0ULL))
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = sorted, .src = chunk->dictionary,
                   .bytes = (embed_word)(entries * EMBED_SIZEOF(ParquetShardRef)));
        ok = parquet_refs_sorted(sorted, entries, &parquet_ref_order);
    }
    for (unsigned long long value = 0ULL; ok && (value < count); value += 1ULL)
    {
        const long long entry = parquet_entry_found(sorted, entries, &refs[value]);
        ok = entry >= 0LL;
        // an entry's place is below the count of entries, which the hybrid width of 32 bits bounds
        chunk->indices[value] = ok ? (unsigned int)entry : 0u;
    }
    platform_cell_released(sorted, platform_place_g_program_owner);
    platform_cell_released(refs, platform_place_g_program_owner);
    return ok;
}

// The plain values of a page or of the dictionary into `out` at `*at`. A BYTE_ARRAY value takes its four-byte length
// first. 1, or 0 where they pass `room`
static int parquet_plain_put(const ParquetShardRef *ref, unsigned int width, unsigned char *out,
                             unsigned long long room, unsigned long long *at)
{
    const unsigned long long needed = ref->length + ((width == 0u) ? 4ULL : 0ULL);
    if (needed > (room - *at))
    {
        return 0;
    }
    if (width == 0u)
    {
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = out + *at, .val = ref->length, .width = MMGR_ENDIAN_32);
        *at += 4ULL;
    }
    if (ref->length != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + *at, .src = ref->bytes, .bytes = (embed_word)ref->length);
    }
    *at += ref->length;
    return 1;
}

// One page's plain bytes into `plain`, `room` bytes, as the file holds them before its codec. They are the
// dictionary's entries, or the levels and then the values of a data page. The bytes, or -1 where they do not fit
static long long parquet_page_plain(const ParquetShardChunk *chunk, const ParquetShardPage *page, unsigned char *plain,
                                    unsigned long long room)
{
    unsigned long long at = 0ULL;
    int ok = 1;
    if (page->kind == PARQUET_SHARD_DICTIONARY)
    {
        for (unsigned long long entry = 0ULL; ok && (entry < chunk->entries); entry += 1ULL)
        {
            ok = parquet_plain_put(&chunk->dictionary[entry], chunk->width, plain, room, &at);
        }
        return ok ? (long long)at : -1LL;
    }
    ok = page->levels_bytes <= room;
    if (ok && (page->levels_bytes != 0ULL))
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = plain, .src = page->levels, .bytes = (embed_word)page->levels_bytes);
    }
    at = ok ? page->levels_bytes : 0ULL;
    // the record holds the indices' width plus 1, and 0 where the page stores no width byte
    if (ok && (page->indexed != 0ULL) && (page->bit_width != 0ULL))
    {
        ok = (at < room) && (page->index_at <= chunk->index_count) &&
             (page->present <= (chunk->index_count - page->index_at));
        // the width is at most 32 as parquet_page_read holds it, and fits its byte
        const unsigned int bit_width = (unsigned int)(page->bit_width - 1ULL);
        if (ok)
        {
            plain[at] = (unsigned char)bit_width;
            at += 1ULL;
        }
        const unsigned int *const indices = chunk->indices + page->index_at;
        const long long written = !ok ? -1LL
                                  : (page->index_form == PARQUET_SHARD_ARROW)
                                      ? parquet_hybrid_arrow(indices, page->present, bit_width, plain + at, room - at)
                                      : parquet_hybrid_runs(indices, page->present, bit_width, page->runs,
                                                            page->runs_bytes, plain + at, room - at);
        ok = written >= 0LL;
        at += ok ? (unsigned long long)written : 0ULL;
        return ok ? (long long)at : -1LL;
    }
    if (ok && (page->indexed == 0ULL))
    {
        ParquetShardRead lengths = {page->lengths, page->lengths_bytes, 0ULL, 1};
        unsigned long long value_at = 0ULL;
        for (unsigned long long value = 0ULL; ok && (value < page->present); value += 1ULL)
        {
            ParquetShardRef ref;
            parquet_value_ref(chunk, page, &lengths, &value_at, &ref);
            ok = parquet_plain_put(&ref, chunk->width, plain, room, &at);
        }
    }
    return ok ? (long long)at : -1LL;
}

// One page written into `out` at `*at`: its header, then its body coded again from its plain bytes. A V2 page keeps
// its levels plain ahead of its coded values. 1, or 0 where the body is not the size its header gives
static int parquet_page_written(const ParquetShardChunk *chunk, const ParquetShardPage *page, unsigned char *plain,
                                unsigned long long plain_room, unsigned char *out, unsigned long long room,
                                unsigned long long *at)
{
    const ParquetPageHeader *const parsed = &page->parsed;
    int ok = (page->header_bytes <= (room - *at)) && (parsed->compressed_bytes <= (room - *at - page->header_bytes));
    if (!ok)
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + *at, .src = page->header, .bytes = (embed_word)page->header_bytes);
    *at += page->header_bytes;
    const long long plain_bytes = parquet_page_plain(chunk, page, plain, plain_room);
    ok = (plain_bytes >= 0LL) && ((unsigned long long)plain_bytes == parsed->uncompressed_bytes);
    const int v2 = page->kind == PARQUET_SHARD_V2;
    const unsigned long long level_bytes = v2 ? page->levels_bytes : 0ULL;
    const ParquetCodec codec = (!v2 || (parsed->values_compressed != 0u)) ? chunk->codec : PARQUET_UNCOMPRESSED;
    if (ok && (level_bytes != 0ULL))
    {
        ok = level_bytes <= parsed->compressed_bytes;
        if (ok)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + *at, .src = plain, .bytes = (embed_word)level_bytes);
        }
    }
    const long long coded = ok ? parquet_shard_coded(codec, page->codec, page->codec_bytes, plain + level_bytes,
                                                     (unsigned long long)plain_bytes - level_bytes,
                                                     out + *at + level_bytes, parsed->compressed_bytes - level_bytes)
                               : -1LL;
    ok = (coded >= 0LL) && (((unsigned long long)coded + level_bytes) == parsed->compressed_bytes);
    *at += ok ? parsed->compressed_bytes : 0ULL;
    return ok;
}

// The pages of a chunk's record read into the chunk's table, and their values placed. The read stops past the chunk's
// end kind and its dictionary's form. 1, or 0 where the record does not read
static int parquet_chunk_pages(ParquetShardRead *read, ParquetShardChunk *chunk, unsigned long long *plain_most,
                               unsigned long long *entries)
{
    unsigned long long values_at = 0ULL;
    unsigned long long index_at = 0ULL;
    for (unsigned long long page = 0ULL; read->ok && (page < chunk->page_count); page += 1ULL)
    {
        ParquetShardPage *const one = &chunk->pages[page];
        if (!parquet_page_read(read, chunk->width, one) || (one->kind == PARQUET_SHARD_CHUNK_END) ||
            !parquet_page_values(one, chunk->width))
        {
            return 0;
        }
        one->values_at = values_at;
        one->index_at = index_at;
        values_at += (one->kind == PARQUET_SHARD_DICTIONARY) ? 0ULL : one->values_bytes;
        index_at += ((one->kind != PARQUET_SHARD_DICTIONARY) && (one->indexed != 0ULL)) ? one->present : 0ULL;
        *plain_most = (one->parsed.uncompressed_bytes > *plain_most) ? one->parsed.uncompressed_bytes : *plain_most;
        *entries = (one->kind == PARQUET_SHARD_DICTIONARY) ? one->parsed.level_count : *entries;
    }
    ParquetShardPage end;
    const int ended = parquet_page_read(read, chunk->width, &end) && (end.kind == PARQUET_SHARD_CHUNK_END);
    chunk->form = parquet_shard_number(read);
    chunk->kept = (chunk->form == PARQUET_SHARD_KEPT) ? parquet_shard_blob(read, &chunk->kept_bytes) : EMBED_NULL;
    chunk->values_bytes = values_at;
    chunk->index_count = index_at;
    return ended && read->ok && ((chunk->form == PARQUET_SHARD_FIRST) || (chunk->form == PARQUET_SHARD_KEPT));
}

// The count of the pages of the chunk whose record starts at `read`, which the count leaves in place
static unsigned long long parquet_pages_counted(const ParquetShardRead *read, unsigned int width)
{
    ParquetShardRead ahead = *read;
    unsigned long long count = 0ULL;
    ParquetShardPage page;
    while (parquet_page_read(&ahead, width, &page) && (page.kind != PARQUET_SHARD_CHUNK_END))
    {
        count += 1ULL;
    }
    return ahead.ok ? count : 0ULL;
}

static void parquet_chunk_release(ParquetShardChunk *chunk)
{
    platform_cell_released(chunk->indices, platform_place_g_program_owner);
    platform_cell_released(chunk->dictionary, platform_place_g_program_owner);
    platform_cell_released(chunk->pages, platform_place_g_program_owner);
    chunk->indices = EMBED_NULL;
    chunk->dictionary = EMBED_NULL;
    chunk->pages = EMBED_NULL;
}

// The piece of the chunk at `at` in the writer's table, by a binary search. EMBED_NULL where no chunk starts there
static ParquetShardPiece *parquet_piece_found(const ParquetShardWriter *writer, unsigned long long at)
{
    ParquetShardPiece *const pieces = writer->pieces;
    unsigned long long low = 0ULL;
    unsigned long long high = writer->chunks;
    while (low < high)
    {
        const unsigned long long middle = low + ((high - low) / 2ULL);
        if (pieces[middle].at == at)
        {
            return &pieces[middle];
        }
        low = (pieces[middle].at < at) ? (middle + 1ULL) : low;
        high = (pieces[middle].at < at) ? high : middle;
    }
    return EMBED_NULL;
}

// One chunk of the leaf written from its record at `read` and the lanes from `values`. Its bytes go to the sink at
// their place, and its CRC-32 into its piece. `*used` takes the lanes' bytes that its values take
static int parquet_chunk_written(ParquetShardWriter *writer, ParquetShardRead *read, unsigned int width,
                                 const unsigned char *values, unsigned long long values_left, unsigned long long *used,
                                 EngineError *error)
{
    const unsigned long long at = parquet_shard_number(read);
    const unsigned long long bytes = parquet_shard_number(read);
    const unsigned long long codec = parquet_shard_number(read);
    ParquetShardPiece *const piece = read->ok ? parquet_piece_found(writer, at) : EMBED_NULL;
    ParquetShardChunk chunk;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &chunk, .bytes = EMBED_SIZEOF(chunk), .val = 0);
    chunk.values = values;
    chunk.width = width;
    // Explicit cast reads the codec that the record stored from the footer's own number
    chunk.codec = (ParquetCodec)codec;
    chunk.page_count = parquet_pages_counted(read, width);
    // the chunk's cells end with this call: the temporary tier
    chunk.pages = (ParquetShardPage *)platform_cell_cleared(chunk.page_count + 1ULL, EMBED_SIZEOF(ParquetShardPage),
                                                            platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned long long plain_most = 0ULL;
    unsigned long long entries = 0ULL;
    int ok =
        PARQUET_CHECK((piece != EMBED_NULL) && (piece->bytes == bytes) && (codec <= PARQUET_LZ4_RAW), read, error,
                      ENGINE_ERROR_REQUEST) &&
        PARQUET_CHECK(chunk.pages != EMBED_NULL, &chunk.pages, error, ENGINE_ERROR_RESOURCE) &&
        PARQUET_CHECK(parquet_chunk_pages(read, &chunk, &plain_most, &entries) && (chunk.values_bytes <= values_left),
                      read, error, ENGINE_ERROR_REQUEST);
    chunk.indices = ok ? (unsigned int *)platform_cell_cleared(chunk.index_count + 1ULL, EMBED_SIZEOF(unsigned int),
                                                               platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                       : EMBED_NULL;
    ok = ok && PARQUET_CHECK(chunk.indices != EMBED_NULL, &chunk.indices, error, ENGINE_ERROR_RESOURCE);
    const int dictionary = (chunk.page_count != 0ULL) && (chunk.pages[0].kind == PARQUET_SHARD_DICTIONARY);
    ok = ok &&
         (!dictionary || PARQUET_CHECK(parquet_dictionary_built(&chunk, entries), &chunk, error, ENGINE_ERROR_REQUEST));
    unsigned char *const plain =
        ok ? (unsigned char *)platform_cell_taken((embed_word)plain_most + 1u, platform_place_g_program_owner,
                                                  PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    unsigned char *const out = ok ? (unsigned char *)platform_cell_taken(
                                        (embed_word)bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                                  : EMBED_NULL;
    ok = ok && PARQUET_CHECK((plain != EMBED_NULL) && (out != EMBED_NULL), &out, error, ENGINE_ERROR_RESOURCE);
    unsigned long long written = 0ULL;
    for (unsigned long long page = 0ULL; ok && (page < chunk.page_count); page += 1ULL)
    {
        ok = PARQUET_CHECK(parquet_page_written(&chunk, &chunk.pages[page], plain, plain_most, out, bytes, &written),
                           &chunk.pages[page], error, ENGINE_ERROR_LOGIC);
    }
    ok = ok && PARQUET_CHECK(written == bytes, &written, error, ENGINE_ERROR_LOGIC);
    if (ok)
    {
        piece->crc = zip_crc32(out, bytes);
        ok = (writer->sink == EMBED_NULL) || writer->sink(writer->context, at, out, bytes);
    }
    *used = chunk.values_bytes;
    platform_cell_released(out, platform_place_g_program_owner);
    platform_cell_released(plain, platform_place_g_program_owner);
    parquet_chunk_release(&chunk);
    return ok;
}

long parquet_shard_begun(ParquetShardWriter *writer, const EngineSideBytes *side, ParquetShardSink sink, void *context,
                         EngineError *error)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = writer, .bytes = EMBED_SIZEOF(*writer), .val = 0);
    if (!PARQUET_CHECK((side != EMBED_NULL) && (side->leaves != 0ULL) &&
                           (side->pixel_stored[0] <= (side->byte_start[1] - side->byte_start[0])),
                       side, error, ENGINE_ERROR_REQUEST))
    {
        return -1L;
    }
    // the table of the chunks follows the first leaf's record, and the file less its chunks follows the table
    const unsigned long long start = side->byte_start[0] + side->pixel_stored[0];
    ParquetShardRead read = {side->bytes, side->byte_start[1], start, 1};
    const unsigned long long chunks = parquet_shard_number(&read);
    int ok = PARQUET_CHECK(read.ok && (chunks <= PARQUET_SHARD_CHUNKS_MAX), &read, error, ENGINE_ERROR_REQUEST);
    // the table goes back through parquet_shard_released, past this call: the persistent tier
    ParquetShardPiece *const pieces =
        ok ? (ParquetShardPiece *)platform_cell_cleared(chunks + 1ULL, EMBED_SIZEOF(ParquetShardPiece),
                                                        platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT)
           : EMBED_NULL;
    ok = ok && PARQUET_CHECK(pieces != EMBED_NULL, &pieces, error, ENGINE_ERROR_RESOURCE);
    unsigned long long held = 0ULL;
    for (unsigned long long piece = 0ULL; ok && (piece < chunks); piece += 1ULL)
    {
        pieces[piece].at = parquet_shard_number(&read);
        pieces[piece].bytes = parquet_shard_number(&read);
        ok = PARQUET_CHECK(read.ok && ((piece == 0ULL) ||
                                       (pieces[piece].at >= (pieces[piece - 1ULL].at + pieces[piece - 1ULL].bytes))),
                           &pieces[piece], error, ENGINE_ERROR_REQUEST);
        held += pieces[piece].bytes;
    }
    const unsigned long long whole = side->member_bytes[0];
    ok = ok &&
         PARQUET_CHECK((held <= whole) && ((whole - held) == (read.end - read.at)), &held, error, ENGINE_ERROR_REQUEST);
    if (!ok)
    {
        platform_cell_released(pieces, platform_place_g_program_owner);
        return -1L;
    }
    writer->side = side;
    writer->sink = sink;
    writer->context = context;
    writer->chunks = chunks;
    writer->pieces = pieces;
    writer->literal = side->bytes + read.at;
    writer->literal_bytes = read.end - read.at;
    return 0L;
}

long parquet_shard_leaf(ParquetShardWriter *writer, const unsigned char *lanes, unsigned long long count,
                        EngineError *error)
{
    const EngineSideBytes *const side = writer->side;
    const unsigned long long leaf = writer->leaf;
    if (!PARQUET_CHECK((side != EMBED_NULL) && (writer->pieces != EMBED_NULL) && (lanes != EMBED_NULL) &&
                           (leaf < side->leaves),
                       writer, error, ENGINE_ERROR_REQUEST))
    {
        return -1L;
    }
    // the first leaf's record ends before its table
    const unsigned long long end =
        (leaf == 0ULL) ? (side->byte_start[0] + side->pixel_stored[0]) : side->byte_start[leaf + 1ULL];
    ParquetShardRead read = {side->bytes, end, side->byte_start[leaf], 1};
    const unsigned long long physical = parquet_shard_number(&read);
    const unsigned long long width = parquet_shard_number(&read);
    (void)parquet_shard_number(&read);
    (void)parquet_shard_number(&read);
    const unsigned long long groups = parquet_shard_number(&read);
    int ok = PARQUET_CHECK(read.ok && (physical <= PARQUET_FIXED_LEN_BYTE_ARRAY) && (width <= 0xFFFFFFFFULL) &&
                               (groups <= PARQUET_ROW_GROUPS_MAX),
                           &read, error, ENGINE_ERROR_REQUEST);
    unsigned long long used = 0ULL;
    for (unsigned long long group = 0ULL; ok && (group < groups); group += 1ULL)
    {
        unsigned long long chunk_used = 0ULL;
        // the width is a value's bytes, below 2^32 as the check above holds
        ok = parquet_chunk_written(writer, &read, (unsigned int)width, lanes + used, count - used, &chunk_used, error);
        used += chunk_used;
    }
    // The lanes hold the values and at most the pad of their last element. A leaf of no value has one element of 0
    ok = ok && PARQUET_CHECK((read.at == read.end) && (used <= count) &&
                                 (((count - used) < 8ULL) || ((used == 0ULL) && (count <= 8ULL))),
                             &read, error, ENGINE_ERROR_REQUEST);
    writer->leaf += ok ? 1ULL : 0ULL;
    return ok ? 0L : -1L;
}

long long parquet_shard_ended(ParquetShardWriter *writer, EngineError *error)
{
    const EngineSideBytes *const side = writer->side;
    if (!PARQUET_CHECK((side != EMBED_NULL) && (writer->pieces != EMBED_NULL) && (writer->leaf == side->leaves), writer,
                       error, ENGINE_ERROR_REQUEST))
    {
        return -1LL;
    }
    const ParquetShardPiece *const pieces = writer->pieces;
    // the bytes outside the chunks fill each gap between them, and the CRC-32 folds the pieces in the file's order
    unsigned long long crc = 0ULL;
    unsigned long long at = 0ULL;
    unsigned long long literal_at = 0ULL;
    int ok = 1;
    for (unsigned long long piece = 0ULL; ok && (piece <= writer->chunks); piece += 1ULL)
    {
        const unsigned long long next = (piece < writer->chunks) ? pieces[piece].at : side->member_bytes[0];
        const unsigned long long gap = next - at;
        ok = PARQUET_CHECK((next >= at) && (gap <= (writer->literal_bytes - literal_at)), &pieces[piece], error,
                           ENGINE_ERROR_LOGIC);
        if (ok && (gap != 0ULL))
        {
            crc = zip_crc32_continue(crc, writer->literal + literal_at, gap);
            ok = (writer->sink == EMBED_NULL) || writer->sink(writer->context, at, writer->literal + literal_at, gap);
        }
        literal_at += ok ? gap : 0ULL;
        if (ok && (piece < writer->chunks))
        {
            crc = zip_crc32_combined(crc, pieces[piece].crc, pieces[piece].bytes);
            at = pieces[piece].at + pieces[piece].bytes;
        }
    }
    ok = ok && PARQUET_CHECK((literal_at == writer->literal_bytes) && (crc == side->member_crc[0]), &crc, error,
                             ENGINE_ERROR_LOGIC);
    return ok ? (long long)side->member_bytes[0] : -1LL;
}

void parquet_shard_released(ParquetShardWriter *writer)
{
    platform_cell_released(writer->pieces, platform_place_g_program_owner);
    writer->pieces = EMBED_NULL;
}
