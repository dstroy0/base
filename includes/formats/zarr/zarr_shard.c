// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// zarr_shard.c: a store's shard. It gives the construction set, and the writer of the store from its images
#include "../../base/error_frame/error_note.h"
#include "../../codecs/blosc/blosc.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "codecs/deflate/deflate.h"
#include "codecs/inflate/inflate.h"
#include "codecs/zip/zip.h"
#include "codecs/zstd/zstd_libzstd.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"
#include "zarr_internal.h"

// the most elements of one chunk, far past any chunk of a store and below the overflow of its bytes
#define ZARR_SHARD_CHUNK_ELEMENTS_MAX (1ULL << 40u)
// the most decimal digits of a chunk's place on an axis, which keeps the place below 2^64
#define ZARR_SHARD_DIGITS_MAX 19u

static unsigned long long zarr_shard_record_bytes(unsigned long long rank)
{
    return 8ULL * (ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * rank));
}

static unsigned long long zarr_shard_word(const unsigned char *record, unsigned long long word)
{
    return (unsigned long long)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &record[8ULL * word],
                                          .width = MMGR_ENDIAN_64);
}

static void zarr_shard_word_put(unsigned char *record, unsigned long long word, unsigned long long value)
{
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &record[8ULL * word], .val = value,
                     .width = MMGR_ENDIAN_64);
}

// The path of the store's file `name` into `path`. 1, or 0 where it does not fit
static int zarr_shard_path(const char *root, const char *name, char *path)
{
    VerbaLinea line = mmgr_line_over(path, ZARR_PATH_CAPACITY);
    mmgr_line_put(&line, root);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    const int formed = mmgr_line_ok(&line);
    (void)mmgr_line_finish(&line);
    return formed;
}

// A walk of the store's folders. The first pass counts the files and the bytes of their names. The second puts each
// name, with its terminator, in `names`. `path` holds the folder of the walk, `length` bytes of it
typedef struct
{
    char path[ZARR_PATH_CAPACITY];
    embed_word root_length;
    embed_word length;
    char *names;
    unsigned long long name_bytes;
    unsigned long long files;
    int ok;
} ZarrShardWalk;

static void zarr_shard_entry(void *context, const char *name, int folder);

static void zarr_shard_walked(ZarrShardWalk *walk)
{
    walk->ok = walk->ok && platform_folder_listed(walk->path, zarr_shard_entry, walk);
}

static void zarr_shard_entry(void *context, const char *name, int folder)
{
    ZarrShardWalk *const walk = (ZarrShardWalk *)context;
    const embed_word length = walk->length;
    VerbaLinea line = mmgr_line_over(&walk->path[length], ZARR_PATH_CAPACITY - length);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    const int formed = mmgr_line_ok(&line);
    const embed_word added = mmgr_line_finish(&line);
    walk->ok = walk->ok && formed;
    if (walk->ok && (folder != 0))
    {
        walk->length = length + added;
        zarr_shard_walked(walk);
        walk->length = length;
    }
    else if (walk->ok)
    {
        // a name counts from the root, past the separator after it
        const char *const relative = &walk->path[walk->root_length + 1u];
        const embed_word bytes = (length + added) - (walk->root_length + 1u);
        if (walk->names != EMBED_NULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &walk->names[walk->name_bytes], .src = relative, .bytes = bytes);
            walk->names[walk->name_bytes + bytes] = '\0';
        }
        walk->name_bytes += (unsigned long long)bytes + 1ULL;
        walk->files += 1ULL;
    }
    walk->path[length] = '\0';
}

// the order of two names by their bytes, each as an unsigned value
static int zarr_shard_name_order(const void *left, const void *right)
{
    const char *const one = *(const char *const *)left;
    const char *const other = *(const char *const *)right;
    const embed_word one_length =
        EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = one, .cap = PLATFORM_TEXT_TO_TERMINATOR);
    const embed_word other_length =
        EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = other, .cap = PLATFORM_TEXT_TO_TERMINATOR);
    // the shorter name's terminator, 0, comes before each byte of the longer one, and so it takes part in the compare
    const embed_word shorter = (one_length < other_length) ? one_length : other_length;
    const embed_iword order = EMBED_CALL(memor.cmp, MemoriaCfg, .src = one, .other = other, .bytes = shorter + 1u);
    return (order < 0) ? -1 : ((order > 0) ? 1 : 0);
}

// The place on each axis of the chunk of `array` whose key is `name`. The answer is 1, or 0 where `name` is the key of
// no chunk of the array. The name's digits give the places. The key of those places must be the name
static int zarr_shard_places(const ZarrShardArray *array, const char *name, unsigned long long *places)
{
    const ZarrLayout *const layout = array->layout;
    const unsigned int rank = layout->extent.rank;
    embed_word prefix = 0u;
    while (array->path[prefix] != '\0')
    {
        prefix += 1u;
    }
    int ok = 1;
    for (embed_word letter = 0u; ok && (letter < prefix); letter += 1u)
    {
        ok = name[letter] == array->path[letter];
    }
    ok = ok && ((prefix == 0u) || (name[prefix] == '/'));
    const char *const key = (prefix == 0u) ? name : &name[prefix + 1u];
    unsigned int count = 0u;
    embed_word at = 0u;
    while (ok && (key[at] != '\0'))
    {
        const int digit = (key[at] >= '0') && (key[at] <= '9');
        unsigned int digits = 0u;
        unsigned long long place = 0ULL;
        while (digit && (key[at] >= '0') && (key[at] <= '9') && (digits < ZARR_SHARD_DIGITS_MAX))
        {
            place = (place * 10ULL) + (unsigned long long)(key[at] - '0');
            digits += 1u;
            at += 1u;
        }
        ok = (digits == 0u) || (count < rank);
        if (ok && (digits != 0u))
        {
            // the key of an N5 block names the last axis of the layout first (zarr_key)
            places[(layout->format == ZARR_FORMAT_N5) ? (rank - 1u - count) : count] = place;
            count += 1u;
        }
        at += (digits == 0u) ? 1u : 0u;
    }
    char formed[ZARR_PATH_CAPACITY];
    ok = ok && (count == rank) && (rank != 0u) && zarr_key(layout, "", places, rank, formed);
    // An empty root's key starts with its separator
    for (embed_word place = 0u; ok && ((place == 0u) || (key[place - 1u] != '\0')); place += 1u)
    {
        ok = formed[place + 1u] == key[place];
    }
    for (unsigned int axis = 0u; ok && (axis < rank); axis += 1u)
    {
        const unsigned long long chunk = layout->chunk[axis];
        ok = (chunk != 0ULL) && (places[axis] < ((layout->extent.sizes[axis] + chunk - 1ULL) / chunk));
    }
    return ok;
}

// The record of the chunk of `array` at `places` into `record`, and its count of elements. The answer is 1, or 0 where
// the writer does not code the chunk again. A chunk must take one channel alone
static int zarr_shard_recorded(const ZarrShardArray *array, const unsigned long long *places, unsigned char *record,
                               unsigned long long *elements)
{
    const ZarrLayout *const layout = array->layout;
    const unsigned int rank = layout->extent.rank;
    const int channel = array->channel_axis;
    unsigned long long fill = 0ULL;
    for (unsigned int place = 0u; place < layout->extent.element_bytes; place += 1u)
    {
        fill |= (unsigned long long)layout->fill[place] << (8u * place);
    }
    int ok = (channel < 0) || (((unsigned int)channel < rank) && (layout->chunk[channel] == 1ULL));
    const EngineCodec codec = layout->chain.codec[0];
    const unsigned long long kind = (layout->chain.count == 0u)     ? ZARR_SHARD_RAW
                                    : (codec == ENGINE_CODEC_BLOSC) ? ZARR_SHARD_BLOSC
                                    : ((codec == ENGINE_CODEC_ZLIB) || (codec == ENGINE_CODEC_GZIP))
                                        ? ZARR_SHARD_DEFLATE
                                        : ZARR_SHARD_ZSTD;
    zarr_shard_word_put(record, 0ULL, kind);
    zarr_shard_word_put(record, 1ULL, (unsigned long long)(long long)layout->chain.zstd_level);
    zarr_shard_word_put(record, 2ULL,
                        layout->chain.zstd_checksum | ((layout->format == ZARR_FORMAT_N5) ? ZARR_SHARD_FLAG_N5 : 0ULL) |
                            (ZARR_SHARD_VERSION << ZARR_SHARD_VERSION_AT));
    zarr_shard_word_put(record, 3ULL, layout->big_endian);
    zarr_shard_word_put(record, 4ULL, array->image + ((ok && (channel >= 0)) ? places[channel] : 0ULL));
    zarr_shard_word_put(record, 5ULL, layout->extent.element_bytes);
    zarr_shard_word_put(record, 6ULL, fill);
    zarr_shard_word_put(record, 7ULL, rank);
    zarr_shard_word_put(record, 8ULL, (channel >= 0) ? (unsigned long long)channel : rank);
    unsigned long long count = 1ULL;
    for (unsigned int axis = 0u; axis < rank; axis += 1u)
    {
        const unsigned long long word = ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * axis);
        zarr_shard_word_put(record, word, layout->extent.sizes[axis]);
        zarr_shard_word_put(record, word + 1ULL, layout->chunk[axis]);
        zarr_shard_word_put(record, word + 2ULL, places[axis] * layout->chunk[axis]);
        zarr_shard_word_put(record, word + 3ULL, array->tile[axis]);
        ok = ok && (layout->chunk[axis] <= (ZARR_SHARD_CHUNK_ELEMENTS_MAX / count));
        count *= ok ? layout->chunk[axis] : 1ULL;
    }
    *elements = count;
    return ok;
}

// The array whose chunk the member `name` is, or -1 where it is the chunk of none, and the chunk's record. An array's
// chunk thus never goes whole into the side bytes
static int zarr_shard_member(const ZarrShardRequest *request, const char *name, unsigned char *record,
                             unsigned long long *elements, int *recorded)
{
    unsigned long long places[ENGINE_ARRAY_RANK];
    for (unsigned int array = 0u; array < request->count; array += 1u)
    {
        if (zarr_shard_places(&request->arrays[array], name, places))
        {
            *recorded = zarr_shard_recorded(&request->arrays[array], places, record, elements);
            return (int)array;
        }
    }
    *recorded = 0;
    return -1;
}

static int zarr_shard_side_taken(EngineSideBytes *side, unsigned long long leaves, unsigned long long names,
                                 unsigned long long bytes)
{
    const embed_word cells = (embed_word)leaves + 1u;
    side->leaves = leaves;
    // The side is a local of the ingest, which gives it back before its call returns. It outlasts this call, and so it
    // is on the persistent tier
    side->pixel_at = (unsigned long long *)platform_cell_cleared(
        cells, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->pixel_stored = (unsigned long long *)platform_cell_cleared(
        cells, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->byte_start = (unsigned long long *)platform_cell_cleared(
        cells, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->name_start = (unsigned long long *)platform_cell_cleared(
        cells, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_crc = (unsigned long long *)platform_cell_cleared(
        cells, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_bytes = (unsigned long long *)platform_cell_cleared(
        cells, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->names =
        (char *)platform_cell_taken((embed_word)names + 1u, platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->bytes = (unsigned char *)platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                       PLATFORM_TIER_PERSISTENT);
    return (side->pixel_at != EMBED_NULL) && (side->pixel_stored != EMBED_NULL) && (side->byte_start != EMBED_NULL) &&
           (side->name_start != EMBED_NULL) && (side->member_crc != EMBED_NULL) && (side->member_bytes != EMBED_NULL) &&
           (side->names != EMBED_NULL) && (side->bytes != EMBED_NULL);
}

// the bytes of a zlib or gzip chunk's parse before its gzip header: its form, then zlib's four settings
#define ZARR_SHARD_DEFLATE_HEAD 5ULL
// the forms of a zlib or gzip chunk's parse
#define ZARR_SHARD_FORM_ZLIB 1u
#define ZARR_SHARD_FORM_GZIP 2u
// the bytes of a gzip member's trailer: the CRC-32 of its content, then the content's bytes (RFC 1952, Section 2.3)
#define ZARR_SHARD_GZIP_TRAILER 8ULL

// The bytes of the header of an N5 block of mode 0 and `rank` axes. The mode and the count of axes take two bytes each.
// Four bytes of the block's extent on each axis follow. All of them are big-endian (N5, "Chunk storage")
static unsigned long long zarr_shard_n5_head_bytes(unsigned int rank)
{
    return 4ULL + (4ULL * rank);
}

// The bytes of the header of the N5 block at `file`, of `size` bytes. The answer is -1 where the header is not of mode
// 0 and `rank` axes. A block of mode 1 holds a count of elements of its own, and the writer gives no such block
static long long zarr_shard_n5_head(unsigned int rank, const unsigned char *file, unsigned long long size)
{
    const unsigned long long head = zarr_shard_n5_head_bytes(rank);
    const int headed = (size >= head) &&
                       (EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = file, .width = MMGR_ENDIAN_16) == 0ULL) &&
                       (EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = &file[2], .width = MMGR_ENDIAN_16) == rank);
    return headed ? (long long)head : -1LL;
}

// The flag of the N5 block at `file`, `size` bytes, whose record is `record`. It is ZARR_SHARD_FLAG_N5_WHOLE where the
// header names the whole chunk on each axis, and 0 where it names the box inside the array. An inner block is both,
// and takes 0. The answer is ~0 where the header is of neither
static unsigned long long zarr_shard_n5_kind(const unsigned char *record, const unsigned char *file,
                                             unsigned long long size)
{
    const unsigned long long rank = zarr_shard_word(record, 7ULL);
    if ((rank == 0ULL) || (rank > ENGINE_ARRAY_RANK) || (zarr_shard_n5_head((unsigned int)rank, file, size) < 0LL))
    {
        return ~0ULL;
    }
    int whole = 1;
    int boxed = 1;
    for (unsigned long long axis = 0ULL; axis < rank; axis += 1ULL)
    {
        const unsigned long long word = ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * axis);
        const unsigned long long length = zarr_shard_word(record, word);
        const unsigned long long chunk = zarr_shard_word(record, word + 1ULL);
        const unsigned long long start = zarr_shard_word(record, word + 2ULL);
        const unsigned long long left = (start < length) ? (length - start) : 0ULL;
        // the header names the axes in the order of N5, the last axis of the record first
        const unsigned long long extent =
            EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = &file[4ULL + (4ULL * (rank - 1ULL - axis))],
                       .width = MMGR_ENDIAN_32);
        whole = whole && (extent == chunk);
        boxed = boxed && (extent == ((left < chunk) ? left : chunk));
    }
    return boxed ? 0ULL : (whole ? ZARR_SHARD_FLAG_N5_WHOLE : ~0ULL);
}

// The bytes of the elements of the N5 block whose header zarr_shard_n5_head read at `file`. They are the product of
// the extents that its header names, each at most the layout's chunk. 0 where an extent is 0 or passes the chunk
static unsigned long long zarr_shard_n5_box_bytes(const ZarrLayout *layout, const unsigned char *file)
{
    const unsigned int rank = layout->extent.rank;
    unsigned long long bytes = layout->extent.element_bytes;
    for (unsigned int axis = 0u; axis < rank; axis += 1u)
    {
        // the header names the axes in the order of N5, the last axis of the layout first
        const unsigned long long extent =
            EMBED_CALL(magna_extremitas.rd, EndianCfg, .src = &file[4u + (4u * axis)], .width = MMGR_ENDIAN_32);
        const int inside = (extent != 0ULL) && (extent <= layout->chunk[rank - 1u - axis]);
        bytes = inside ? (bytes * extent) : 0ULL;
    }
    return bytes;
}

// The parse of the zlib or gzip chunk of `size` bytes at `file`. Where `into` is EMBED_NULL the answer is the bytes of
// the parse alone, and no stream decodes. Else the chunk decodes into `raw`, which holds its `raw_bytes` elements, and
// the search finds zlib's settings for it. The parse then goes to `into`, in its `room` bytes. The answer is the bytes,
// or -1 for a chunk that zlib 1.3.1 did not write or a single gzip member does not hold
static long long zarr_shard_deflate_parse(EngineCodec codec, const unsigned char *file, unsigned long long size,
                                          unsigned char *raw, unsigned long long raw_bytes, unsigned char *into,
                                          unsigned long long room)
{
    const unsigned int gzip = (codec == ENGINE_CODEC_GZIP) ? 1u : 0u;
    const long long header = (gzip != 0u) ? inflate_gzip_header(file, size) : 0LL;
    if ((header < 0LL) || ((gzip != 0u) && ((size - (unsigned long long)header) < ZARR_SHARD_GZIP_TRAILER)))
    {
        return -1LL;
    }
    const unsigned long long parse_bytes = ZARR_SHARD_DEFLATE_HEAD + (unsigned long long)header;
    if (into == EMBED_NULL)
    {
        return (long long)parse_bytes;
    }
    if ((room < parse_bytes) || (raw == EMBED_NULL))
    {
        return -1LL;
    }
    const EngineBytesRequest decode = {file, size, raw, raw_bytes};
    const long long decoded = (gzip != 0u) ? inflate_gzip_decode(&decode) : inflate_zlib_decode(&decode);
    DeflateZlibRecipe recipe = {0u, 0u, 0u, 0u};
    // A gzip chunk's stream lies between its header and its trailer. A chunk of two members thus matches no stream
    const unsigned long long stream_bytes =
        (gzip != 0u) ? (size - (unsigned long long)header - ZARR_SHARD_GZIP_TRAILER) : size;
    const int found = (decoded == (long long)raw_bytes) &&
                      ((gzip != 0u) ? deflate_zlib_raw_found(raw, raw_bytes, &file[header], stream_bytes, &recipe)
                                    : deflate_zlib_found(raw, raw_bytes, file, size, &recipe));
    if (!found)
    {
        return -1LL;
    }
    into[0] = (unsigned char)((gzip != 0u) ? ZARR_SHARD_FORM_GZIP : ZARR_SHARD_FORM_ZLIB);
    into[1] = (unsigned char)recipe.level;
    into[2] = (unsigned char)recipe.memory_level;
    into[3] = (unsigned char)recipe.window_bits;
    into[4] = (unsigned char)recipe.strategy;
    if (header > 0LL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &into[ZARR_SHARD_DEFLATE_HEAD], .src = file,
                   .bytes = (embed_word)header);
    }
    return (long long)parse_bytes;
}

// The zlib or gzip chunk written again into `frame`, `frame_bytes` of it, from its `raw_bytes` elements at `raw` and
// its parse. The answer is the bytes written, or -1 where the parse is not one of a zlib or gzip chunk
static long long zarr_shard_deflate_written(const unsigned char *parse, unsigned long long parse_bytes,
                                            const unsigned char *raw, unsigned long long raw_bytes,
                                            unsigned char *frame, unsigned long long frame_bytes)
{
    const unsigned int form = (parse_bytes >= ZARR_SHARD_DEFLATE_HEAD) ? parse[0] : 0u;
    const unsigned long long header = parse_bytes - ZARR_SHARD_DEFLATE_HEAD;
    const unsigned long long framing = header + ZARR_SHARD_GZIP_TRAILER;
    if (((form == ZARR_SHARD_FORM_ZLIB) && (header != 0ULL)) ||
        ((form == ZARR_SHARD_FORM_GZIP) && ((header == 0ULL) || (framing > frame_bytes))) ||
        ((form != ZARR_SHARD_FORM_ZLIB) && (form != ZARR_SHARD_FORM_GZIP)))
    {
        return -1LL;
    }
    const DeflateZlibRecipe recipe = {parse[1], parse[2], parse[3], parse[4]};
    if (form == ZARR_SHARD_FORM_ZLIB)
    {
        const DeflateZlibRequest request = {raw, raw_bytes, frame, frame_bytes, EMBED_NULL, 0ULL, recipe};
        return deflate_zlib_encode(&request);
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = frame, .src = &parse[ZARR_SHARD_DEFLATE_HEAD],
               .bytes = (embed_word)header);
    const DeflateZlibRequest request = {raw,        raw_bytes, &frame[header], frame_bytes - framing,
                                        EMBED_NULL, 0ULL,      recipe};
    const long long stream = deflate_zlib_raw_encode(&request);
    if (stream < 0LL)
    {
        return -1LL;
    }
    unsigned char *const trailer = &frame[header + (unsigned long long)stream];
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = trailer, .val = zip_crc32(raw, raw_bytes),
                     .width = MMGR_ENDIAN_32);
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &trailer[4], .val = raw_bytes & 0xFFFFFFFFULL,
                     .width = MMGR_ENDIAN_32);
    return (long long)(framing + (unsigned long long)stream);
}

// The bytes of the parse that a chunk's record holds after its words. A blosc chunk has one (blosc.h), a zlib or gzip
// chunk one too, and a chunk of another kind has 0. The chunk's `size` bytes lie in `scratch`, and `raw` holds room for
// its `raw_bytes` elements. The parse goes to `into` where it is not EMBED_NULL, in its `room` bytes. The answer is the
// bytes, or -1 for a chunk that the writer cannot write again
static long long zarr_shard_parse(const ZarrLayout *layout, const unsigned char *record, const unsigned char *scratch,
                                  unsigned long long size, unsigned char *raw, unsigned long long raw_bytes,
                                  unsigned char *into, unsigned long long room)
{
    const unsigned long long kind = zarr_shard_word(record, 0ULL);
    // an N5 block's stream follows its header, and the block holds the elements of its box alone
    const long long head =
        (layout->format == ZARR_FORMAT_N5) ? zarr_shard_n5_head(layout->extent.rank, scratch, size) : 0LL;
    if (head < 0LL)
    {
        return -1LL;
    }
    if (kind == ZARR_SHARD_DEFLATE)
    {
        const unsigned long long box_bytes =
            (layout->format == ZARR_FORMAT_N5) ? zarr_shard_n5_box_bytes(layout, scratch) : raw_bytes;
        return zarr_shard_deflate_parse(layout->chain.codec[0], &scratch[head], size - (unsigned long long)head, raw,
                                        (box_bytes <= raw_bytes) ? box_bytes : 0ULL, into, room);
    }
    if (kind != ZARR_SHARD_BLOSC)
    {
        return 0LL;
    }
    const BloscParseRequest parse = {&scratch[head], size - (unsigned long long)head, layout->chain.blosc_acceleration,
                                     into, room};
    const long long bytes = blosc_parse(&parse);
    return (bytes > 0LL) ? bytes : -1LL;
}

int zarr_shard_deflate_tested(const ZarrLayout *layout, const char *array_root)
{
    const unsigned int rank = layout->extent.rank;
    const unsigned long long origin[ENGINE_ARRAY_RANK] = {0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL};
    char path[ZARR_PATH_CAPACITY];
    unsigned long long size = 0ULL;
    unsigned long long elements = layout->extent.element_bytes;
    // a side of 0, or elements of 0 bytes, stops the loop before it divides by 0
    for (unsigned int axis = 0u; (elements != 0ULL) && (axis < rank); axis += 1u)
    {
        elements = (layout->chunk[axis] <= (ZARR_SHARD_CHUNK_ELEMENTS_MAX / elements))
                       ? (elements * layout->chunk[axis])
                       : 0ULL;
    }
    if ((rank == 0u) || (elements == 0ULL) || !zarr_key(layout, array_root, origin, rank, path))
    {
        return 0;
    }
    // an array whose first chunk is its fill value alone keeps no file of it, and its other chunks check in the side
    if (!platform_file_size(path, &size))
    {
        return 1;
    }
    // The chunk's file, its elements and its parse end with this call: cells of the temporary tier
    unsigned char *const file = (unsigned char *)platform_cell_taken(
        (embed_word)size + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const raw = (unsigned char *)platform_cell_taken(
        (embed_word)elements + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned long long got = 0ULL;
    const int read =
        (file != EMBED_NULL) && (raw != EMBED_NULL) && platform_file_read(path, file, size, &got) && (got == size);
    // an N5 block's stream follows its header, and the block holds the elements of its box alone
    const int n5 = layout->format == ZARR_FORMAT_N5;
    const long long head = (read && n5) ? zarr_shard_n5_head(rank, file, size) : 0LL;
    const unsigned long long stream_at = (head > 0LL) ? (unsigned long long)head : 0ULL;
    const unsigned long long box_bytes = (head > 0LL) ? zarr_shard_n5_box_bytes(layout, file) : elements;
    const long long parse_bytes = (read && (head >= 0LL) && (box_bytes != 0ULL))
                                      ? zarr_shard_deflate_parse(layout->chain.codec[0], &file[stream_at],
                                                                 size - stream_at, EMBED_NULL, 0ULL, EMBED_NULL, 0ULL)
                                      : -1LL;
    unsigned char *const parse =
        (parse_bytes > 0LL) ? (unsigned char *)platform_cell_taken(
                                  (embed_word)parse_bytes, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                            : EMBED_NULL;
    const int found = (parse != EMBED_NULL) &&
                      (zarr_shard_deflate_parse(layout->chain.codec[0], &file[stream_at], size - stream_at, raw,
                                                box_bytes, parse, (unsigned long long)parse_bytes) == parse_bytes);
    platform_cell_released(parse, platform_place_g_program_owner);
    platform_cell_released(raw, platform_place_g_program_owner);
    platform_cell_released(file, platform_place_g_program_owner);
    return found;
}

// The chunk `name`, `length` bytes of it, in a note with the reason `reason` that the store does not go into a shard
static void zarr_shard_chunk_noted(const char *name, embed_word length, const char *reason)
{
    EngineNote engine_note;
    engine_note_begun(&engine_note);
    mmgr_line_put(&engine_note.line, "  zarr: the chunk ");
    mmgr_line_put_max(&engine_note.line, name, length);
    mmgr_line_put(&engine_note.line, reason);
    mmgr_line_ch(&engine_note.line, '\n');
    engine_note_written(&engine_note);
}

// The members put in the side in the order of `sorted`: names, sizes, records and the whole files' bytes. The file of
// a chunk goes into `scratch` for its CRC-32 and its parse, and a zlib or gzip chunk decodes into `raw`, which holds
// `raw_room` bytes. The answer is 1, or 0 with the error set
static int zarr_shard_members(const ZarrShardRequest *request, const char *const *sorted, unsigned char *scratch,
                              unsigned long long scratch_bytes, unsigned char *raw, unsigned long long raw_room,
                              unsigned long long side_bytes)
{
    EngineSideBytes *const side = request->side;
    EngineError *const error = request->error;
    char path[ZARR_PATH_CAPACITY];
    unsigned long long name_at = 0ULL;
    unsigned long long byte_at = 0ULL;
    int ok = 1;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        const char *const name = sorted[member];
        const unsigned long long length =
            EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = name, .cap = PLATFORM_TEXT_TO_TERMINATOR);
        side->name_start[member] = name_at;
        side->byte_start[member] = byte_at;
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &side->names[name_at], .src = name, .bytes = (embed_word)length);
        name_at += length;
        unsigned long long elements = 0ULL;
        int recorded = 0;
        const int array = zarr_shard_member(request, name, &side->bytes[byte_at], &elements, &recorded);
        unsigned long long size = 0ULL;
        ok = ZARR_CHECK((array < 0) || recorded, name, error, ENGINE_ERROR_REQUEST) &&
             ZARR_IO(zarr_shard_path(request->root, name, path) && platform_file_size(path, &size), name, error);
        const int chunk = array >= 0;
        unsigned char *const into = chunk ? scratch : &side->bytes[byte_at];
        const unsigned long long room = chunk ? scratch_bytes : size;
        unsigned long long got = 0ULL;
        ok = ok && ZARR_CHECK(size <= room, name, error, ENGINE_ERROR_LOGIC) &&
             ZARR_IO(platform_file_read(path, into, room, &got) && (got == size), path, error);
        side->member_bytes[member] = size;
        side->member_crc[member] = ok ? zip_crc32(into, size) : 0ULL;
        side->pixel_stored[member] = chunk ? elements : 0ULL;
        // an N5 block's header shows whether it holds the whole chunk or the box inside the array
        unsigned char *const kept = &side->bytes[byte_at];
        const int n5 = ok && chunk && ((zarr_shard_word(kept, 2ULL) & ZARR_SHARD_FLAG_N5) != 0ULL);
        const unsigned long long n5_kind = n5 ? zarr_shard_n5_kind(kept, scratch, size) : 0ULL;
        ok = ok && ZARR_CHECK(n5_kind != ~0ULL, name, error, ENGINE_ERROR_REQUEST);
        if (ok && n5)
        {
            zarr_shard_word_put(kept, 2ULL, zarr_shard_word(kept, 2ULL) | n5_kind);
        }
        const unsigned long long words =
            chunk ? zarr_shard_record_bytes(request->arrays[array].layout->extent.rank) : 0ULL;
        const unsigned long long parse_at = byte_at + words;
        // a zlib or gzip chunk alone decodes in its parse
        const int deflated = ok && chunk && (zarr_shard_word(&side->bytes[byte_at], 0ULL) == ZARR_SHARD_DEFLATE);
        const unsigned long long raw_bytes =
            deflated ? (elements * request->arrays[array].layout->extent.element_bytes) : 0ULL;
        ok = ok && ZARR_CHECK(raw_bytes <= raw_room, name, error, ENGINE_ERROR_LOGIC);
        const long long parsed =
            (ok && chunk) ? zarr_shard_parse(request->arrays[array].layout, &side->bytes[byte_at], scratch, size, raw,
                                             raw_bytes, &side->bytes[parse_at], side_bytes - parse_at)
                          : 0LL;
        if (ok && (parsed < 0LL))
        {
            zarr_shard_chunk_noted(name, (embed_word)length,
                                   " has a stream that the coder of its kind here does not write again");
        }
        ok = ok && ZARR_CHECK(parsed >= 0LL, name, error, ENGINE_ERROR_REQUEST);
        byte_at += chunk ? (words + (ok ? (unsigned long long)parsed : 0ULL)) : size;
    }
    side->name_start[side->leaves] = name_at;
    side->byte_start[side->leaves] = byte_at;
    return ok;
}

// The release of libzstd that wrote the zstd chunks of array `array`, put into the record of each of them. The chunks
// of `sorted` go in order through zstd_decode into `raw`, and the writer codes each again under each release. The
// releases that write each chunk again stay, until one release alone stays. Two releases can write the same frame of
// a chunk, as 1.5.4 and 1.5.5 do from btopt up. The array's chunks take the first release that stays, and release 0
// where all stay. The writer then checks each chunk.
//
// `scratch` holds the largest chunk's file, and `raw` the largest chunk's elements. The answer is 1, or 0 with the
// error set
static int zarr_shard_released_by(const ZarrShardRequest *request, const char *const *sorted, unsigned int array,
                                  unsigned char *scratch, unsigned long long scratch_bytes, unsigned char *raw,
                                  unsigned long long raw_room)
{
    EngineSideBytes *const side = request->side;
    EngineError *const error = request->error;
    const ZarrLayout *const layout = request->arrays[array].layout;
    char path[ZARR_PATH_CAPACITY];
    unsigned char record[8u * (ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * ENGINE_ARRAY_RANK))];
    // a bit for each release that writes every chunk so far
    unsigned int kept_releases = (1u << ZSTD_LIBZSTD_RELEASES) - 1u;
    int ok = 1;
    for (unsigned long long member = 0ULL;
         ok && ((kept_releases & (kept_releases - 1u)) != 0u) && (member < side->leaves); member += 1ULL)
    {
        unsigned long long elements = 0ULL;
        int recorded = 0;
        if ((zarr_shard_member(request, sorted[member], record, &elements, &recorded) != (int)array) || !recorded ||
            (zarr_shard_word(record, 0ULL) != ZARR_SHARD_ZSTD))
        {
            continue;
        }
        const unsigned long long size = side->member_bytes[member];
        const unsigned long long whole_bytes = elements * layout->extent.element_bytes;
        unsigned long long got = 0ULL;
        ok = ZARR_IO(zarr_shard_path(request->root, sorted[member], path) && (size <= scratch_bytes) &&
                         platform_file_read(path, scratch, scratch_bytes, &got) && (got == size),
                     sorted[member], error) &&
             ZARR_CHECK(whole_bytes <= raw_room, sorted[member], error, ENGINE_ERROR_LOGIC);
        // the frame of an N5 block follows its header, and holds the elements of the box that the header names
        const int n5 = layout->format == ZARR_FORMAT_N5;
        const long long head = (ok && n5) ? zarr_shard_n5_head(layout->extent.rank, scratch, size) : 0LL;
        if (!ok || (head < 0LL))
        {
            continue;
        }
        const unsigned long long raw_bytes = n5 ? zarr_shard_n5_box_bytes(layout, scratch) : whole_bytes;
        const unsigned long long frame_bytes = size - (unsigned long long)head;
        const EngineBytesRequest decode = {&scratch[head], frame_bytes, raw, raw_room};
        if (zstd_decode(&decode) != (long long)raw_bytes)
        {
            continue;
        }
        unsigned int matched = 0u;
        for (unsigned int one = 0u; one < ZSTD_LIBZSTD_RELEASES; one += 1u)
        {
            // Explicit casts narrow the level and the checksum, which zarr_shard_recorded takes from the layout. The
            // checksum is the lowest bit of its word, under the flags of N5 and the version
            const ZstdLibzstdRecipe recipe = {(int)(long long)zarr_shard_word(record, 1ULL),
                                              (unsigned int)(zarr_shard_word(record, 2ULL) & 1ULL), one, 0u};
            const ZstdLibzstdRequest encode = {raw, raw_bytes, EMBED_NULL, 0ULL, &scratch[head], frame_bytes, recipe};
            matched |= (zstd_libzstd_encode(&encode) == (long long)frame_bytes) ? (1u << one) : 0u;
        }
        // a chunk that no release writes again, or that no release of the others writes, goes raw and names none
        kept_releases = ((kept_releases & matched) != 0u) ? (kept_releases & matched) : kept_releases;
    }
    unsigned long long release = ZSTD_LIBZSTD_RELEASE_156;
    for (unsigned int one = ZSTD_LIBZSTD_RELEASES; one > 0u; one -= 1u)
    {
        release = ((kept_releases & (1u << (one - 1u))) != 0u) ? (one - 1u) : release;
    }
    for (unsigned long long member = 0ULL; ok && (release != ZSTD_LIBZSTD_RELEASE_156) && (member < side->leaves);
         member += 1ULL)
    {
        unsigned long long elements = 0ULL;
        int recorded = 0;
        if ((zarr_shard_member(request, sorted[member], record, &elements, &recorded) == (int)array) && recorded &&
            (zarr_shard_word(record, 0ULL) == ZARR_SHARD_ZSTD))
        {
            unsigned char *const kept = &side->bytes[side->byte_start[member]];
            zarr_shard_word_put(kept, 2ULL, zarr_shard_word(kept, 2ULL) | (release << 1u));
        }
    }
    return ok;
}

long zarr_shard_side(const ZarrShardRequest *request)
{
    if ((request == EMBED_NULL) || (request->error == EMBED_NULL) || (request->side == EMBED_NULL) ||
        (request->root == EMBED_NULL) || ((request->arrays == EMBED_NULL) && (request->count != 0u)))
    {
        return ZARR_ERROR;
    }
    EngineError *const error = request->error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = request->side, .bytes = EMBED_SIZEOF(*request->side), .val = 0);
    ZarrShardWalk *const walk = (ZarrShardWalk *)platform_cell_cleared(
        1u, EMBED_SIZEOF(ZarrShardWalk), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = ZARR_CHECK(walk != EMBED_NULL, &walk, error, ENGINE_ERROR_RESOURCE);
    if (ok)
    {
        VerbaLinea line = mmgr_line_over(walk->path, ZARR_PATH_CAPACITY);
        mmgr_line_put(&line, request->root);
        const int rooted = mmgr_line_ok(&line);
        walk->root_length = mmgr_line_finish(&line);
        walk->length = walk->root_length;
        walk->ok = ZARR_CHECK(rooted, request->root, error, ENGINE_ERROR_REQUEST);
        zarr_shard_walked(walk);
        ok = ZARR_IO(walk->ok, request->root, error) &&
             ZARR_CHECK(walk->files != 0ULL, walk, error, ENGINE_ERROR_REQUEST);
    }
    // the second pass fills the names that the first one counted
    const unsigned long long files = ok ? walk->files : 0ULL;
    const unsigned long long name_bytes = ok ? walk->name_bytes : 0ULL;
    // the names, their order and the merge end with this call: cells of the temporary tier
    char *const names = ok ? (char *)platform_cell_taken((embed_word)name_bytes + 1u, platform_place_g_program_owner,
                                                         PLATFORM_TIER_TEMPORARY)
                           : EMBED_NULL;
    const char **const sorted =
        ok ? (const char **)platform_cell_cleared((embed_word)files + 1u, EMBED_SIZEOF(const char *),
                                                  platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    const char **const merged =
        ok ? (const char **)platform_cell_cleared((embed_word)files + 1u, EMBED_SIZEOF(const char *),
                                                  platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    ok = ok && ZARR_CHECK((names != EMBED_NULL) && (sorted != EMBED_NULL) && (merged != EMBED_NULL), &names, error,
                          ENGINE_ERROR_RESOURCE);
    if (ok)
    {
        walk->names = names;
        walk->name_bytes = 0ULL;
        walk->files = 0ULL;
        walk->length = walk->root_length;
        zarr_shard_walked(walk);
        // a store that changed between the passes names other files than the first pass counted
        ok = ZARR_IO(walk->ok, request->root, error) &&
             ZARR_CHECK((walk->files == files) && (walk->name_bytes == name_bytes), walk, error, ENGINE_ERROR_LOGIC);
    }
    unsigned long long at = 0ULL;
    for (unsigned long long file = 0ULL; ok && (file < files); file += 1ULL)
    {
        sorted[file] = &names[at];
        at += EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = &names[at], .cap = PLATFORM_TEXT_TO_TERMINATOR) + 1ULL;
    }
    // The system lists a folder in an order of its own. The bytes of the names give one order on every system. Each
    // system then writes the same shard of a store
    ok = ok && ZARR_CHECK(EMBED_CALL(memor.sort, MemoriaCfg, .dst = (void *)sorted, .scratch = (void *)merged,
                                     .count = (embed_word)files, .bytes = EMBED_SIZEOF(const char *),
                                     .order = zarr_shard_name_order),
                          sorted, error, ENGINE_ERROR_LOGIC);
    // the first pass over the members sizes the side bytes, the largest chunk's file and the largest zstd chunk's
    // elements
    unsigned long long side_bytes = 0ULL;
    unsigned long long scratch_bytes = 0ULL;
    unsigned long long raw_room = 0ULL;
    char path[ZARR_PATH_CAPACITY];
    unsigned char record[8u * (ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * ENGINE_ARRAY_RANK))];
    for (unsigned long long file = 0ULL; ok && (file < files); file += 1ULL)
    {
        unsigned long long elements = 0ULL;
        int recorded = 0;
        const int array = zarr_shard_member(request, sorted[file], record, &elements, &recorded);
        unsigned long long size = 0ULL;
        ok = ZARR_IO(zarr_shard_path(request->root, sorted[file], path) && platform_file_size(path, &size),
                     sorted[file], error);
        side_bytes += (array >= 0) ? zarr_shard_record_bytes(request->arrays[array].layout->extent.rank) : size;
        scratch_bytes = ((array >= 0) && (size > scratch_bytes)) ? size : scratch_bytes;
        const unsigned long long kind = ((array >= 0) && recorded) ? zarr_shard_word(record, 0ULL) : 0ULL;
        const unsigned long long raw_bytes = ((kind == ZARR_SHARD_ZSTD) || (kind == ZARR_SHARD_DEFLATE))
                                                 ? (elements * request->arrays[array].layout->extent.element_bytes)
                                                 : 0ULL;
        raw_room = (raw_bytes > raw_room) ? raw_bytes : raw_room;
    }
    unsigned char *const scratch =
        ok ? (unsigned char *)platform_cell_taken((embed_word)scratch_bytes + 1u, platform_place_g_program_owner,
                                                  PLATFORM_TIER_TEMPORARY)
           : EMBED_NULL;
    ok = ok && ZARR_CHECK(scratch != EMBED_NULL, &scratch, error, ENGINE_ERROR_RESOURCE);
    // a blosc, zlib or gzip chunk's record holds its parse, whose bytes come from the chunk's file
    for (unsigned long long file = 0ULL; ok && (file < files); file += 1ULL)
    {
        unsigned long long elements = 0ULL;
        int recorded = 0;
        const int array = zarr_shard_member(request, sorted[file], record, &elements, &recorded);
        const unsigned long long kind = ((array >= 0) && recorded) ? zarr_shard_word(record, 0ULL) : 0ULL;
        if ((kind != ZARR_SHARD_BLOSC) && (kind != ZARR_SHARD_DEFLATE))
        {
            continue;
        }
        unsigned long long size = 0ULL;
        unsigned long long got = 0ULL;
        ok = ZARR_IO(zarr_shard_path(request->root, sorted[file], path) && platform_file_size(path, &size) &&
                         (size <= scratch_bytes) && platform_file_read(path, scratch, scratch_bytes, &got) &&
                         (got == size),
                     sorted[file], error);
        const long long parsed = ok ? zarr_shard_parse(request->arrays[array].layout, record, scratch, size, EMBED_NULL,
                                                       0ULL, EMBED_NULL, 0ULL)
                                    : -1LL;
        ok = ok && ZARR_CHECK(parsed >= 0LL, sorted[file], error, ENGINE_ERROR_REQUEST);
        side_bytes += ok ? (unsigned long long)parsed : 0ULL;
    }
    // the elements of one zstd, zlib or gzip chunk end with this call: a cell of the temporary tier
    unsigned char *const raw =
        (ok && (raw_room != 0ULL))
            ? (unsigned char *)platform_cell_taken((embed_word)raw_room + 1u, platform_place_g_program_owner,
                                                   PLATFORM_TIER_TEMPORARY)
            : EMBED_NULL;
    ok = ok && ZARR_CHECK((raw_room == 0ULL) || (raw != EMBED_NULL), &raw, error, ENGINE_ERROR_RESOURCE);
    ok = ok &&
         ZARR_CHECK(zarr_shard_side_taken(request->side, files, name_bytes, side_bytes), &scratch, error,
                    ENGINE_ERROR_RESOURCE) &&
         zarr_shard_members(request, sorted, scratch, scratch_bytes, raw, raw_room, side_bytes);
    for (unsigned int array = 0u; ok && (raw != EMBED_NULL) && (array < request->count); array += 1u)
    {
        ok = zarr_shard_released_by(request, sorted, array, scratch, scratch_bytes, raw, raw_room);
    }
    platform_cell_released(raw, platform_place_g_program_owner);
    platform_cell_released(scratch, platform_place_g_program_owner);
    platform_cell_released(merged, platform_place_g_program_owner);
    platform_cell_released(sorted, platform_place_g_program_owner);
    platform_cell_released(names, platform_place_g_program_owner);
    platform_cell_released(walk, platform_place_g_program_owner);
    return ok ? 0L : (long)ZARR_ERROR;
}

// A chunk's record as the writer reads it
typedef struct
{
    unsigned long long kind;
    long long level;
    unsigned long long checksum;
    unsigned long long release;
    // 1 where the chunk is the block of an N5 dataset, and 1 in `n5_whole` where the block holds the whole chunk
    unsigned long long n5;
    unsigned long long n5_whole;
    unsigned long long big_endian;
    unsigned long long image;
    unsigned long long element_bytes;
    unsigned long long fill;
    unsigned int rank;
    unsigned int channel_axis;
    unsigned long long size[ENGINE_ARRAY_RANK];
    unsigned long long chunk[ENGINE_ARRAY_RANK];
    unsigned long long start[ENGINE_ARRAY_RANK];
    unsigned long long tile[ENGINE_ARRAY_RANK];
    const unsigned char *parse;
    unsigned long long parse_bytes;
} ZarrShardChunk;

// The words of the record of member `member` after its rank read into `chunk`, for a rank from 1 to ENGINE_ARRAY_RANK
// that the record holds. The answer is 1, or 0 where a shard writes no such record. Its words must place the chunk
// in its array. Its elements must be those that the member counts
static int zarr_shard_chunk_words(const EngineSideBytes *side, unsigned long long member, unsigned long long rank,
                                  ZarrShardChunk *chunk)
{
    const unsigned char *const record = &side->bytes[side->byte_start[member]];
    const unsigned long long length = side->byte_start[member + 1ULL] - side->byte_start[member];
    chunk->kind = zarr_shard_word(record, 0ULL);
    chunk->parse = &record[zarr_shard_record_bytes(rank)];
    chunk->parse_bytes = length - zarr_shard_record_bytes(rank);
    chunk->level = (long long)zarr_shard_word(record, 1ULL);
    const unsigned long long flags = zarr_shard_word(record, 2ULL);
    chunk->checksum = flags & 1ULL;
    chunk->release = (flags & ~(ZARR_SHARD_FLAG_N5 | ZARR_SHARD_FLAG_N5_WHOLE | ZARR_SHARD_VERSION_MASK)) >> 1u;
    chunk->n5 = ((flags & ZARR_SHARD_FLAG_N5) != 0ULL) ? 1ULL : 0ULL;
    chunk->n5_whole = ((flags & ZARR_SHARD_FLAG_N5_WHOLE) != 0ULL) ? 1ULL : 0ULL;
    chunk->big_endian = zarr_shard_word(record, 3ULL);
    chunk->image = zarr_shard_word(record, 4ULL);
    chunk->element_bytes = zarr_shard_word(record, 5ULL);
    chunk->fill = zarr_shard_word(record, 6ULL);
    const unsigned long long channel = zarr_shard_word(record, 8ULL);
    chunk->channel_axis = (unsigned int)((channel <= rank) ? channel : rank);
    const unsigned long long bytes = chunk->element_bytes;
    // a blosc, zlib or gzip chunk's record alone holds a parse after its words
    const int parsed = (chunk->kind == ZARR_SHARD_BLOSC) || (chunk->kind == ZARR_SHARD_DEFLATE);
    int ok = (((flags & ZARR_SHARD_VERSION_MASK) >> ZARR_SHARD_VERSION_AT) == ZARR_SHARD_VERSION) &&
             ((chunk->kind == ZARR_SHARD_RAW) || (chunk->kind == ZARR_SHARD_ZSTD) || parsed) &&
             (parsed == (chunk->parse_bytes != 0ULL)) && (chunk->release < ZSTD_LIBZSTD_RELEASES) &&
             (chunk->big_endian <= 1ULL) &&
             ((bytes == 1ULL) || (bytes == 2ULL) || (bytes == 4ULL) || (bytes == 8ULL)) && (channel <= rank) &&
             (chunk->level >= -(1LL << 17u)) && (chunk->level <= 22LL);
    unsigned long long elements = 1ULL;
    for (unsigned int axis = 0u; ok && (axis < rank); axis += 1u)
    {
        const unsigned long long word = ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * axis);
        chunk->size[axis] = zarr_shard_word(record, word);
        chunk->chunk[axis] = zarr_shard_word(record, word + 1ULL);
        chunk->start[axis] = zarr_shard_word(record, word + 2ULL);
        chunk->tile[axis] = zarr_shard_word(record, word + 3ULL);
        ok = (chunk->chunk[axis] != 0ULL) && (chunk->start[axis] < chunk->size[axis]) &&
             (chunk->tile[axis] <= chunk->size[axis]) &&
             (chunk->chunk[axis] <= (ZARR_SHARD_CHUNK_ELEMENTS_MAX / elements)) &&
             ((axis != chunk->channel_axis) || (chunk->chunk[axis] == 1ULL));
        elements *= ok ? chunk->chunk[axis] : 1ULL;
    }
    // the cell of the chunk's coded bytes takes one byte more, and so the largest word would wrap to a cell of none
    return ok && (elements == side->pixel_stored[member]) && ((side->member_bytes[member] + 1ULL) != 0ULL);
}

// The record of member `member` read into `chunk`. The answer is 1, or 0 where a shard writes no such record. The
// words go into a chunk of this call, and then into `chunk` with the rank. Each caller thus holds the rank's bound of
// 1 to ENGINE_ARRAY_RANK, and its chunk goes to no other call
static int zarr_shard_chunk_read(const EngineSideBytes *side, unsigned long long member, ZarrShardChunk *chunk)
{
    const unsigned char *const record = &side->bytes[side->byte_start[member]];
    const unsigned long long length = side->byte_start[member + 1ULL] - side->byte_start[member];
    const unsigned long long rank = (length >= zarr_shard_record_bytes(0ULL)) ? zarr_shard_word(record, 7ULL) : 0ULL;
    ZarrShardChunk words;
    if ((rank == 0ULL) || (rank > ENGINE_ARRAY_RANK) || (length < zarr_shard_record_bytes(rank)) ||
        !zarr_shard_chunk_words(side, member, rank, &words))
    {
        return 0;
    }
    *chunk = words;
    // the bound above holds the rank at ENGINE_ARRAY_RANK or less, and so it fits an unsigned int
    chunk->rank = (unsigned int)rank;
    return 1;
}

// The chunk's elements cut from its image's `elements` into `out`, in the chunk's own order. A place past the array's
// end takes the fill value, as zarr writes a chunk at the array's edge. The image's c axis is 1 long, and so the
// chunk's place on it moves no element. The answer is 1, or 0 for an image too small
static int zarr_shard_gathered(const ZarrShardChunk *chunk, const unsigned char *elements, unsigned long long count,
                               unsigned char *out)
{
    const unsigned int rank = chunk->rank;
    const unsigned int last = rank - 1u;
    const unsigned long long bytes = chunk->element_bytes;
    unsigned long long stride[ENGINE_ARRAY_RANK];
    unsigned long long image = 1ULL;
    int fits = 1;
    for (unsigned int axis = rank; axis > 0u; axis -= 1u)
    {
        const int channel = (axis - 1u) == chunk->channel_axis;
        const unsigned long long size = channel ? 1ULL : chunk->size[axis - 1u];
        stride[axis - 1u] = channel ? 0ULL : image;
        // the image's elements fit the `count` bytes given, and so no product of its sizes passes a word
        fits = fits && (size <= ((count / bytes) / image));
        image *= fits ? size : 1ULL;
    }
    if (!fits || ((image * bytes) != count))
    {
        return 0;
    }
    unsigned char fill[8];
    for (unsigned int place = 0u; place < 8u; place += 1u)
    {
        fill[place] = (unsigned char)((chunk->fill >> (8u * place)) & 0xFFULL);
    }
    unsigned long long rows = 1ULL;
    for (unsigned int axis = 0u; axis < last; axis += 1u)
    {
        rows *= chunk->chunk[axis];
    }
    const unsigned long long run = chunk->chunk[last];
    const unsigned long long begin = chunk->start[last];
    const unsigned long long inside = ((chunk->size[last] - begin) < run) ? (chunk->size[last] - begin) : run;
    unsigned long long counter[ENGINE_ARRAY_RANK] = {0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL};
    unsigned long long at = 0ULL;
    for (unsigned long long row = 0ULL; row < rows; row += 1ULL)
    {
        int within = 1;
        unsigned long long from = begin * stride[last];
        for (unsigned int axis = 0u; axis < last; axis += 1u)
        {
            const unsigned long long place = chunk->start[axis] + counter[axis];
            within = within && (place < chunk->size[axis]);
            from += place * stride[axis];
        }
        const unsigned long long kept = within ? inside : 0ULL;
        if (kept != 0ULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[at * bytes], .src = &elements[from * bytes],
                       .bytes = (embed_word)(kept * bytes));
        }
        for (unsigned long long element = kept; element < run; element += 1ULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[(at + element) * bytes], .src = fill,
                       .bytes = (embed_word)bytes);
        }
        at += run;
        // the places of the axes before the last count as an odometer, the last of them the fastest
        for (unsigned int axis = last; axis > 0u; axis -= 1u)
        {
            counter[axis - 1u] += 1ULL;
            if (counter[axis - 1u] < chunk->chunk[axis - 1u])
            {
                break;
            }
            counter[axis - 1u] = 0ULL;
        }
    }
    return 1;
}

// The `written` bytes at `bytes` that a coder wrote for the chunk of member `member`, checked against the member's
// CRC-32 and bytes, then given to the sink. A chunk that its coder did not write under the record's settings or parse
// differs here, and the file never comes back as other bytes. 1, or 0 with the error set
static int zarr_shard_frame_given(ZarrShardWriter *writer, unsigned long long member, const unsigned char *bytes,
                                  long long written, EngineError *error)
{
    const EngineSideBytes *const side = writer->side;
    const unsigned long long frame_bytes = side->member_bytes[member];
    const int same = (written >= 0LL) && ((unsigned long long)written == frame_bytes) &&
                     (zip_crc32(bytes, frame_bytes) == side->member_crc[member]);
    if (!same)
    {
        const unsigned long long name_at = side->name_start[member];
        zarr_shard_chunk_noted(&side->names[name_at], (embed_word)(side->name_start[member + 1ULL] - name_at),
                               " does not come back byte for byte from its elements. Another program than the coders "
                               "here wrote it, or the shard is damaged");
    }
    const int ok = ZARR_CHECK(same, &side->member_crc[member], error, ENGINE_ERROR_LOGIC) &&
                   ((writer->sink == EMBED_NULL) || writer->sink(writer->context, member, bytes, frame_bytes));
    writer->chunks += ok ? 1ULL : 0ULL;
    writer->bytes += ok ? frame_bytes : 0ULL;
    return ok;
}

// The box of an N5 block, cut in place from the chunk's elements in `raw`, in the chunk's own order. The block's
// header goes into `head`. The box holds the elements of the chunk inside the array alone (N5, "Chunk storage"), or the
// whole chunk where the record says so. Each row of the box lies at or below its place in the chunk, and so each row
// moves down. The answer is the box's elements
static unsigned long long zarr_shard_n5_cut(const ZarrShardChunk *chunk, unsigned char *raw, unsigned char *head)
{
    const unsigned int rank = chunk->rank;
    const unsigned int last = rank - 1u;
    const unsigned long long bytes = chunk->element_bytes;
    unsigned long long box[ENGINE_ARRAY_RANK];
    (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = head, .val = 0ULL, .width = MMGR_ENDIAN_16);
    (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = &head[2], .val = rank, .width = MMGR_ENDIAN_16);
    for (unsigned int axis = 0u; axis <= last; axis += 1u)
    {
        const unsigned long long left = chunk->size[axis] - chunk->start[axis];
        box[axis] = ((chunk->n5_whole == 0ULL) && (left < chunk->chunk[axis])) ? left : chunk->chunk[axis];
    }
    // the header names the axes in the order of N5, the last axis of the layout first
    for (unsigned int axis = 0u; axis <= last; axis += 1u)
    {
        (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = &head[4u + (4u * axis)], .val = box[last - axis],
                         .width = MMGR_ENDIAN_32);
    }
    unsigned long long rows = 1ULL;
    for (unsigned int axis = 0u; axis < last; axis += 1u)
    {
        rows *= box[axis];
    }
    unsigned long long counter[ENGINE_ARRAY_RANK] = {0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL};
    for (unsigned long long row = 0ULL; row < rows; row += 1ULL)
    {
        unsigned long long from = 0ULL;
        for (unsigned int axis = 0u; axis < last; axis += 1u)
        {
            from = (from + counter[axis]) * chunk->chunk[axis + 1u];
        }
        EMBED_CALL(memor.move_down, MemoriaCfg, .dst = &raw[row * box[last] * bytes], .src = &raw[from * bytes],
                   .bytes = (embed_word)(box[last] * bytes));
        // the places of the axes before the last count as an odometer over the box, the last of them the fastest
        for (unsigned int axis = last; axis > 0u; axis -= 1u)
        {
            counter[axis - 1u] += 1ULL;
            if (counter[axis - 1u] < box[axis - 1u])
            {
                break;
            }
            counter[axis - 1u] = 0ULL;
        }
    }
    return rows * box[last];
}

// The chunk of member `member` coded again from its elements in `raw`, in the chunk's own order. An N5 block takes
// its header, then the elements of its box. Its bytes and its CRC-32 must equal the member's, and it then goes to the
// sink. 1, or 0 with the error set
static int zarr_shard_chunk_given(ZarrShardWriter *writer, unsigned long long member, const ZarrShardChunk *chunk,
                                  unsigned char *raw, EngineError *error)
{
    const EngineSideBytes *const side = writer->side;
    const unsigned long long frame_bytes = side->member_bytes[member];
    const int n5 = chunk->n5 != 0ULL;
    const unsigned long long head = n5 ? zarr_shard_n5_head_bytes(chunk->rank) : 0ULL;
    const int coded = (chunk->kind != ZARR_SHARD_RAW) || n5;
    unsigned char *const frame =
        coded ? (unsigned char *)platform_cell_taken((embed_word)frame_bytes + 1u, platform_place_g_program_owner,
                                                     PLATFORM_TIER_TEMPORARY)
              : EMBED_NULL;
    int ok =
        ZARR_CHECK((!coded || (frame != EMBED_NULL)) && (head <= frame_bytes), &frame, error, ENGINE_ERROR_RESOURCE);
    if (ok && (chunk->big_endian != 0ULL))
    {
        zarr_swap(raw, side->pixel_stored[member], (unsigned int)chunk->element_bytes);
    }
    const unsigned long long elements = (ok && n5) ? zarr_shard_n5_cut(chunk, raw, frame) : side->pixel_stored[member];
    const unsigned long long raw_bytes = elements * chunk->element_bytes;
    unsigned char *const out = coded ? &frame[head] : EMBED_NULL;
    const unsigned long long room = frame_bytes - head;
    long long written = (long long)raw_bytes;
    if (ok && (chunk->kind == ZARR_SHARD_RAW) && n5)
    {
        written = (raw_bytes <= room) ? (long long)raw_bytes : -1LL;
        if (written >= 0LL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = raw, .bytes = (embed_word)raw_bytes);
        }
    }
    else if (ok && (chunk->kind == ZARR_SHARD_ZSTD))
    {
        // Explicit casts narrow the level, the checksum and the release, which zarr_shard_chunk_read holds in range
        const ZstdLibzstdRecipe recipe = {(int)chunk->level, (unsigned int)chunk->checksum,
                                          (unsigned int)chunk->release, 0u};
        const ZstdLibzstdRequest request = {raw, raw_bytes, out, room, EMBED_NULL, 0ULL, recipe};
        written = zstd_libzstd_encode(&request);
    }
    else if (ok && (chunk->kind == ZARR_SHARD_BLOSC))
    {
        const BloscReplayRequest request = {raw, raw_bytes, chunk->parse, chunk->parse_bytes, out, room};
        written = blosc_replay(&request);
    }
    else if (ok && (chunk->kind == ZARR_SHARD_DEFLATE))
    {
        written = zarr_shard_deflate_written(chunk->parse, chunk->parse_bytes, raw, raw_bytes, out, room);
    }
    written = (written >= 0LL) ? (written + (long long)head) : written;
    ok = ok && zarr_shard_frame_given(writer, member, coded ? frame : raw, written, error);
    platform_cell_released(frame, platform_place_g_program_owner);
    return ok;
}

// The chunk of member `member` cut from its image's elements and given as zarr_shard_chunk_given gives it. 1, or 0
// with the error set
static int zarr_shard_chunk_written(ZarrShardWriter *writer, unsigned long long member, const ZarrShardChunk *chunk,
                                    const unsigned char *elements, unsigned long long count, EngineError *error)
{
    const unsigned long long raw_bytes = writer->side->pixel_stored[member] * chunk->element_bytes;
    unsigned char *const raw = (unsigned char *)platform_cell_taken(
        (embed_word)raw_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int ok = ZARR_CHECK(raw != EMBED_NULL, &raw, error, ENGINE_ERROR_RESOURCE) &&
                   ZARR_CHECK(zarr_shard_gathered(chunk, elements, count, raw), chunk, error, ENGINE_ERROR_LOGIC) &&
                   zarr_shard_chunk_given(writer, member, chunk, raw, error);
    platform_cell_released(raw, platform_place_g_program_owner);
    return ok;
}

// 1 where the image of the chunk goes as tiles: each axis but the c axis has a tile
static int zarr_shard_chunk_tiled(const ZarrShardChunk *chunk)
{
    unsigned int cut = 0u;
    unsigned int whole = 0u;
    for (unsigned int axis = 0u; axis < chunk->rank; axis += 1u)
    {
        const int channel = axis == chunk->channel_axis;
        cut |= (!channel && (chunk->tile[axis] != 0ULL)) ? 1u : 0u;
        whole |= (!channel && (chunk->tile[axis] == 0ULL)) ? 1u : 0u;
    }
    return (cut != 0u) && (whole == 0u);
}

// The place of the first tile that the chunk meets on each axis into `first`, and of the last into `last`. The tiles
// that it meets, 1 where its image goes whole. A chunk has ZARR_SHARD_CHUNK_ELEMENTS_MAX elements at most and meets a
// tile with one of them at least, and so the product does not wrap
static unsigned long long zarr_shard_chunk_met(const ZarrShardChunk *chunk, unsigned long long *first,
                                               unsigned long long *last)
{
    const int tiled = zarr_shard_chunk_tiled(chunk);
    unsigned long long met = 1ULL;
    for (unsigned int axis = 0u; axis < ENGINE_ARRAY_RANK; axis += 1u)
    {
        first[axis] = 0ULL;
        last[axis] = 0ULL;
        if (!tiled || (axis >= chunk->rank) || (axis == chunk->channel_axis))
        {
            continue;
        }
        const unsigned long long room = chunk->size[axis] - chunk->start[axis];
        const unsigned long long inside = (chunk->chunk[axis] < room) ? chunk->chunk[axis] : room;
        first[axis] = chunk->start[axis] / chunk->tile[axis];
        last[axis] = (chunk->start[axis] + (inside - 1ULL)) / chunk->tile[axis];
        met *= (last[axis] - first[axis]) + 1ULL;
    }
    return met;
}

// the order of two crystals: their images, then their places from the first axis
static int zarr_shard_crystal_order(const void *left, const void *right)
{
    const ZarrShardCrystal *const one = (const ZarrShardCrystal *)left;
    const ZarrShardCrystal *const other = (const ZarrShardCrystal *)right;
    int order = (one->image < other->image) ? -1 : ((one->image > other->image) ? 1 : 0);
    for (unsigned int axis = 0u; (order == 0) && (axis < ENGINE_ARRAY_RANK); axis += 1u)
    {
        order = (one->place[axis] < other->place[axis]) ? -1 : ((one->place[axis] > other->place[axis]) ? 1 : 0);
    }
    return order;
}

// the first crystal of the writer that does not come before `crystal`, or the count where each one does
static unsigned long long zarr_shard_crystal_at(const ZarrShardWriter *writer, const ZarrShardCrystal *crystal)
{
    unsigned long long low = 0ULL;
    unsigned long long high = writer->crystal_count;
    while (low < high)
    {
        const unsigned long long middle = low + ((high - low) / 2ULL);
        const int before = zarr_shard_crystal_order(&writer->crystals[middle], crystal) < 0;
        low = before ? (middle + 1ULL) : low;
        high = before ? high : middle;
    }
    return low;
}

// The writer at the image of its crystal `first`. Past the last crystal it has no image, and its image is the largest
// word
static void zarr_shard_image_at(ZarrShardWriter *writer, unsigned long long first)
{
    writer->first = first;
    writer->tile = 0ULL;
    writer->image = (first < writer->crystal_count) ? writer->crystals[first].image : ~0ULL;
    writer->grid.found = 0u;
    writer->grid.tiles = 0ULL;
}

// the writer past the crystals of its image, at the next image that has a chunk
static void zarr_shard_image_next(ZarrShardWriter *writer)
{
    unsigned long long next = writer->first;
    while ((next < writer->crystal_count) && (writer->crystals[next].image == writer->image))
    {
        next += 1ULL;
    }
    zarr_shard_image_at(writer, next);
}

// the version of the record of member `member` in a note, where it is not the writer's own
static void zarr_shard_version_noted(const EngineSideBytes *side, unsigned long long member)
{
    const unsigned long long length = side->byte_start[member + 1ULL] - side->byte_start[member];
    const unsigned long long flags = (length >= zarr_shard_record_bytes(0ULL))
                                         ? zarr_shard_word(&side->bytes[side->byte_start[member]], 2ULL)
                                         : 0ULL;
    const unsigned long long version = (flags & ZARR_SHARD_VERSION_MASK) >> ZARR_SHARD_VERSION_AT;
    if ((length < zarr_shard_record_bytes(0ULL)) || (version == ZARR_SHARD_VERSION))
    {
        return;
    }
    EngineNote engine_note;
    engine_note_begun(&engine_note);
    mmgr_line_put(&engine_note.line, "  zarr: the chunks of the shard have version ");
    mmgr_line_decimal(&engine_note.line, version, 1u);
    mmgr_line_put(&engine_note.line, ", and this program reads version ");
    mmgr_line_decimal(&engine_note.line, ZARR_SHARD_VERSION, 1u);
    mmgr_line_put(&engine_note.line, " alone\n");
    engine_note_written(&engine_note);
}

// The table of the crystals of the writer's side: the tiles that each chunk meets, sorted once, each kept once. The
// writer's owner takes cells of its own under it until the writer ends, and so it goes on the persistent tier. 1, or 0
// with the error set
static int zarr_shard_crystals_tabled(ZarrShardWriter *writer, EngineError *error)
{
    const EngineSideBytes *const side = writer->side;
    const unsigned long long room = (~0ULL / EMBED_SIZEOF(ZarrShardCrystal)) - 1ULL;
    unsigned long long first[ENGINE_ARRAY_RANK];
    unsigned long long last[ENGINE_ARRAY_RANK];
    unsigned long long count = 0ULL;
    int ok = 1;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        if (side->pixel_stored[member] == 0ULL)
        {
            continue;
        }
        const int read = zarr_shard_chunk_read(side, member, &chunk);
        if (!read)
        {
            zarr_shard_version_noted(side, member);
        }
        // the largest word is the image of a writer past its last crystal, and no store has as many images
        ok = ZARR_CHECK(read && (chunk.image != ~0ULL), &side->byte_start[member], error, ENGINE_ERROR_LOGIC);
        const unsigned long long met = ok ? zarr_shard_chunk_met(&chunk, first, last) : 0ULL;
        ok = ok && ZARR_CHECK(met <= (room - count), &side->byte_start[member], error, ENGINE_ERROR_RESOURCE);
        count += ok ? met : 0ULL;
    }
    if (!ok || (count == 0ULL))
    {
        return ok;
    }
    writer->crystals = (ZarrShardCrystal *)platform_cell_cleared(
        (embed_word)count, EMBED_SIZEOF(ZarrShardCrystal), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    // the merge of the sort ends with this call: a cell of the temporary tier
    ZarrShardCrystal *const merged = (ZarrShardCrystal *)platform_cell_cleared(
        (embed_word)count, EMBED_SIZEOF(ZarrShardCrystal), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    ok = ZARR_CHECK((writer->crystals != EMBED_NULL) && (merged != EMBED_NULL), &writer->crystals, error,
                    ENGINE_ERROR_RESOURCE);
    unsigned long long at = 0ULL;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        if ((side->pixel_stored[member] == 0ULL) || !zarr_shard_chunk_read(side, member, &chunk))
        {
            continue;
        }
        const unsigned long long met = zarr_shard_chunk_met(&chunk, first, last);
        for (unsigned long long tile = 0ULL; tile < met; tile += 1ULL)
        {
            // the tile's place in the box of the tiles that the chunk meets counts as an odometer
            unsigned long long index = tile;
            writer->crystals[at].image = chunk.image;
            for (unsigned int axis = ENGINE_ARRAY_RANK; axis > 0u; axis -= 1u)
            {
                const unsigned long long across = (last[axis - 1u] - first[axis - 1u]) + 1ULL;
                writer->crystals[at].place[axis - 1u] = first[axis - 1u] + (index % across);
                index /= across;
            }
            at += 1ULL;
        }
    }
    ok = ok && ZARR_CHECK(EMBED_CALL(memor.sort, MemoriaCfg, .dst = writer->crystals, .scratch = merged,
                                     .count = (embed_word)count, .bytes = EMBED_SIZEOF(ZarrShardCrystal),
                                     .order = zarr_shard_crystal_order),
                          writer->crystals, error, ENGINE_ERROR_LOGIC);
    platform_cell_released(merged, platform_place_g_program_owner);
    for (unsigned long long next = 0ULL; ok && (next < count); next += 1ULL)
    {
        if ((writer->crystal_count == 0ULL) ||
            (zarr_shard_crystal_order(&writer->crystals[writer->crystal_count - 1ULL], &writer->crystals[next]) != 0))
        {
            writer->crystals[writer->crystal_count] = writer->crystals[next];
            writer->crystal_count += 1ULL;
        }
    }
    return ok;
}

long zarr_shard_image(ZarrShardWriter *writer, const unsigned char *elements, unsigned long long count,
                      EngineError *error)
{
    if ((writer == EMBED_NULL) || (error == EMBED_NULL) || (writer->side == EMBED_NULL))
    {
        return (long)ZARR_ERROR;
    }
    const EngineSideBytes *const side = writer->side;
    int ok = ZARR_CHECK((elements != EMBED_NULL) && (writer->first < writer->crystal_count), &elements, error,
                        ENGINE_ERROR_REQUEST);
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        if (side->pixel_stored[member] == 0ULL)
        {
            continue;
        }
        ok = ZARR_CHECK(zarr_shard_chunk_read(side, member, &chunk), &side->byte_start[member], error,
                        ENGINE_ERROR_LOGIC);
        ok = ok && ((chunk.image != writer->image) ||
                    zarr_shard_chunk_written(writer, member, &chunk, elements, count, error));
    }
    zarr_shard_image_next(writer);
    return ok ? 0L : (long)ZARR_ERROR;
}

long zarr_shard_tiled(EngineSideBytes *side, const ZarrShardArray *arrays, unsigned int count, EngineError *error)
{
    if ((side == EMBED_NULL) || (arrays == EMBED_NULL) || (error == EMBED_NULL))
    {
        return (long)ZARR_ERROR;
    }
    int ok = 1;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        if (side->pixel_stored[member] == 0ULL)
        {
            continue;
        }
        ok = ZARR_CHECK(zarr_shard_chunk_read(side, member, &chunk), &side->byte_start[member], error,
                        ENGINE_ERROR_LOGIC);
        // the array of the chunk is the last whose first image is not past the chunk's image
        unsigned int owner = 0u;
        for (unsigned int array = 0u; ok && (array < count); array += 1u)
        {
            owner = (arrays[array].image <= chunk.image) ? array : owner;
        }
        unsigned char *const record = &side->bytes[side->byte_start[member]];
        for (unsigned int axis = 0u; ok && (axis < chunk.rank); axis += 1u)
        {
            zarr_shard_word_put(record, ZARR_SHARD_HEAD_WORDS + (ZARR_SHARD_AXIS_WORDS * axis) + 3ULL,
                                arrays[owner].tile[axis]);
        }
    }
    return ok ? 0L : (long)ZARR_ERROR;
}

// The bytes that a chunk holds while it streams: its frame, its coder's stream and the stream of its read
static unsigned long long zarr_shard_stream_bytes(const EngineSideBytes *side, unsigned long long member,
                                                  const ZarrShardChunk *chunk)
{
    const unsigned long long raw_bytes = side->pixel_stored[member] * chunk->element_bytes;
    const int level = (int)chunk->level;
    return side->member_bytes[member] + 1ULL + zstd_libzstd_stream_held(raw_bytes, level) +
           zstd_stream_held(zstd_libzstd_window(raw_bytes, level));
}

unsigned long long zarr_shard_working(const EngineSideBytes *side)
{
    unsigned long long most = 0ULL;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; (side != EMBED_NULL) && (member < side->leaves); member += 1ULL)
    {
        if ((side->pixel_stored[member] == 0ULL) || !zarr_shard_chunk_read(side, member, &chunk) ||
            (chunk.kind != ZARR_SHARD_ZSTD) || (chunk.checksum != 0ULL) || (chunk.big_endian != 0ULL) ||
            (chunk.n5 != 0ULL))
        {
            continue;
        }
        // the cut is the first axis whose tile is shorter than the chunk, and each axis after it adds its chunks
        int cut = -1;
        int inside = 1;
        unsigned long long open = 1ULL;
        for (unsigned int axis = 0u; axis < chunk.rank; axis += 1u)
        {
            if (axis == chunk.channel_axis)
            {
                continue;
            }
            inside = inside && (chunk.chunk[axis] <= (chunk.size[axis] - chunk.start[axis]));
            const unsigned long long across =
                (cut >= 0) ? (((chunk.size[axis] - 1ULL) / chunk.chunk[axis]) + 1ULL) : 1ULL;
            // the image has no more chunks than the side, and each count past them stops there
            open = (open > (side->leaves / across)) ? side->leaves : (open * across);
            cut = ((cut < 0) && (chunk.tile[axis] != 0ULL) && (chunk.tile[axis] < chunk.chunk[axis])) ? (int)axis : cut;
        }
        if ((cut < 0) || !inside)
        {
            continue;
        }
        const unsigned long long one = zarr_shard_stream_bytes(side, member, &chunk);
        const unsigned long long held = (one > (~0ULL / open)) ? ~0ULL : (open * one);
        most = (held > most) ? held : most;
    }
    return most;
}

// The chunks of the grid of `chunk` that its tiles keep open at one time, `leaves` at most. 0 where the image goes
// whole. The tiles go in the array's order. Up to the first axis where a tile cuts a chunk, a tile meets whole chunks
// alone. A row of tiles on that axis meets the chunks across it, and every chunk on each axis after it. Those stay open
// from one tile to the next, and with no such axis a chunk ends in the tile that opens it
static unsigned long long zarr_shard_open_count(const ZarrShardChunk *chunk, unsigned long long leaves)
{
    unsigned long long open = 1ULL;
    int cut = 0;
    for (unsigned int axis = 0u; axis < chunk->rank; axis += 1u)
    {
        if (axis == chunk->channel_axis)
        {
            continue;
        }
        const unsigned long long tile = chunk->tile[axis];
        const unsigned long long width = chunk->chunk[axis];
        if (tile == 0ULL)
        {
            return 0ULL;
        }
        unsigned long long across = (chunk->size[axis] / width) + (((chunk->size[axis] % width) != 0ULL) ? 1ULL : 0ULL);
        if ((cut == 0) && (tile != chunk->size[axis]))
        {
            cut = (tile % width) != 0ULL;
            // a tile that divides the chunk meets one, and any other may start and end inside a chunk
            across = (cut == 0) ? (tile / width) : (((width % tile) == 0ULL) ? 1ULL : ((tile / width) + 2ULL));
        }
        if (across == 0ULL)
        {
            return 0ULL;
        }
        // a count past the side's own chunks stops there, and so no product wraps
        open = (open > (leaves / across)) ? leaves : (open * across);
    }
    return (cut != 0) ? open : 1ULL;
}

ZarrShardHeld zarr_shard_open_held(const EngineSideBytes *side)
{
    ZarrShardHeld held = {0ULL, 0ULL, 0ULL, 0ULL};
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; (side != EMBED_NULL) && (member < side->leaves); member += 1ULL)
    {
        const int read = (side->pixel_stored[member] != 0ULL) && zarr_shard_chunk_read(side, member, &chunk);
        const unsigned long long open = read ? zarr_shard_open_count(&chunk, side->leaves) : 0ULL;
        if (open == 0ULL)
        {
            continue;
        }
        // A chunk streams where a tile cuts it and it lies whole inside its array, as zarr_shard_working takes it
        int streamed = (chunk.kind == ZARR_SHARD_ZSTD) && (chunk.checksum == 0ULL) && (chunk.big_endian == 0ULL) &&
                       (chunk.n5 == 0ULL);
        int cut = 0;
        unsigned long long tile_elements = 1ULL;
        for (unsigned int axis = 0u; axis < chunk.rank; axis += 1u)
        {
            const int channel = axis == chunk.channel_axis;
            streamed = streamed && (channel || (chunk.chunk[axis] <= (chunk.size[axis] - chunk.start[axis])));
            cut = cut || (!channel && (chunk.tile[axis] < chunk.chunk[axis]));
            tile_elements *= channel ? 1ULL : chunk.tile[axis];
        }
        const unsigned long long one = (streamed && cut) ? zarr_shard_stream_bytes(side, member, &chunk)
                                                         : ((side->pixel_stored[member] * chunk.element_bytes) + 1ULL);
        const unsigned long long bytes = (one > (~0ULL / open)) ? ~0ULL : (open * one);
        if (bytes > held.bytes)
        {
            held = (ZarrShardHeld){open, bytes, tile_elements, chunk.element_bytes};
        }
    }
    return held;
}

// The table of the open chunks, with room for the most that a grid of the side keeps open. It lasts as long as its
// chunks do, and so it lies on their tier, under them. 1, or 0 with the error set
static int zarr_shard_open_tabled(ZarrShardWriter *writer, EngineError *error)
{
    const EngineSideBytes *const side = writer->side;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; member < side->leaves; member += 1ULL)
    {
        const int read = (side->pixel_stored[member] != 0ULL) && zarr_shard_chunk_read(side, member, &chunk);
        const unsigned long long open = read ? zarr_shard_open_count(&chunk, side->leaves) : 0ULL;
        writer->open_most = (open > writer->open_most) ? open : writer->open_most;
    }
    if (writer->open_most != 0ULL)
    {
        writer->open = (ZarrShardOpen *)platform_cell_cleared(writer->open_most, EMBED_SIZEOF(ZarrShardOpen),
                                                              platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    }
    return ZARR_CHECK((writer->open_most == 0ULL) || (writer->open != EMBED_NULL), &writer->open, error,
                      ENGINE_ERROR_RESOURCE);
}

long zarr_shard_begun(ZarrShardWriter *writer, const EngineSideBytes *side, ZarrShardSink sink, void *context,
                      EngineError *error)
{
    if ((writer == EMBED_NULL) || (error == EMBED_NULL))
    {
        return (long)ZARR_ERROR;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = writer, .bytes = EMBED_SIZEOF(*writer), .val = 0);
    writer->side = side;
    writer->sink = sink;
    writer->context = context;
    if (!ZARR_CHECK((side != EMBED_NULL) && (side->leaves != 0ULL), writer, error, ENGINE_ERROR_REQUEST))
    {
        return (long)ZARR_ERROR;
    }
    const int ok = zarr_shard_crystals_tabled(writer, error) && zarr_shard_open_tabled(writer, error);
    if (!ok)
    {
        // a begin that failed keeps no table
        zarr_shard_released(writer);
    }
    zarr_shard_image_at(writer, 0ULL);
    return ok ? 0L : (long)ZARR_ERROR;
}

// The grid of the writer's image from the record of its first chunk. A tiled image has a tile on each axis but its c
// axis, and counts its crystals as its tiles
static void zarr_shard_grid_read(ZarrShardWriter *writer)
{
    const EngineSideBytes *const side = writer->side;
    ZarrShardGrid *const grid = &writer->grid;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = grid, .bytes = EMBED_SIZEOF(*grid), .val = 0);
    grid->image = writer->image;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; (grid->found == 0u) && (member < side->leaves); member += 1ULL)
    {
        if ((side->pixel_stored[member] == 0ULL) || !zarr_shard_chunk_read(side, member, &chunk) ||
            (chunk.image != writer->image))
        {
            continue;
        }
        grid->found = 1u;
        grid->rank = chunk.rank;
        grid->channel_axis = chunk.channel_axis;
        grid->channel = (chunk.channel_axis < chunk.rank) ? chunk.start[chunk.channel_axis] : 0ULL;
        grid->element_bytes = chunk.element_bytes;
        for (unsigned int axis = 0u; axis < chunk.rank; axis += 1u)
        {
            grid->size[axis] = chunk.size[axis];
            grid->tile[axis] = chunk.tile[axis];
        }
        // the image after this one has no crystal before the end of this image's
        const ZarrShardCrystal after = {.image = writer->image + 1ULL};
        grid->tiles = zarr_shard_chunk_tiled(&chunk) ? (zarr_shard_crystal_at(writer, &after) - writer->first) : 0ULL;
    }
}

// the grid of the writer's image, read again where the writer is past the grid it holds
static const ZarrShardGrid *zarr_shard_grid_of(ZarrShardWriter *writer)
{
    if ((writer->first < writer->crystal_count) &&
        ((writer->grid.found == 0u) || (writer->grid.image != writer->image)))
    {
        zarr_shard_grid_read(writer);
    }
    return &writer->grid;
}

unsigned long long zarr_shard_tiles(ZarrShardWriter *writer)
{
    // past the last crystal there is no image, and the grid of the image before it stays
    return ((writer == EMBED_NULL) || (writer->side == EMBED_NULL) || (writer->first >= writer->crystal_count))
               ? 0ULL
               : zarr_shard_grid_of(writer)->tiles;
}

unsigned long long zarr_shard_crystals(const ZarrShardWriter *writer)
{
    return (writer == EMBED_NULL) ? 0ULL : writer->crystal_count;
}

void zarr_shard_tile_box(const ZarrShardWriter *writer, unsigned long long ahead, unsigned long long *low,
                         unsigned long long *high)
{
    const ZarrShardGrid *const grid = &writer->grid;
    const unsigned long long index = writer->first + writer->tile + ahead;
    for (unsigned int axis = 0u; axis < grid->rank; axis += 1u)
    {
        if (axis == grid->channel_axis)
        {
            low[axis] = grid->channel;
            high[axis] = grid->channel + 1ULL;
            continue;
        }
        // a place past the last crystal has a box of no element
        const int held = index < writer->crystal_count;
        const unsigned long long tile = (grid->tile[axis] != 0ULL) ? grid->tile[axis] : grid->size[axis];
        low[axis] = held ? (writer->crystals[index].place[axis] * tile) : 0ULL;
        high[axis] = held ? ((tile < (grid->size[axis] - low[axis])) ? (low[axis] + tile) : grid->size[axis]) : 0ULL;
    }
}

// The part of a tile's elements in the box `low` to `high` copied into the chunk's `raw`. `tile_low` and `tile_high`
// give the tile's box. The tile and the chunk each lie in the array's order with the c axis 1 long
static void zarr_shard_box_copied(const ZarrShardChunk *chunk, const unsigned long long *tile_low,
                                  const unsigned long long *tile_high, const unsigned long long *low,
                                  const unsigned long long *high, const unsigned char *elements, unsigned char *raw)
{
    const unsigned int rank = chunk->rank;
    const unsigned int last = rank - 1u;
    const unsigned long long bytes = chunk->element_bytes;
    unsigned long long tile_stride[ENGINE_ARRAY_RANK];
    unsigned long long chunk_stride[ENGINE_ARRAY_RANK];
    unsigned long long tile_span = 1ULL;
    unsigned long long chunk_span = 1ULL;
    for (unsigned int axis = rank; axis > 0u; axis -= 1u)
    {
        const unsigned int at = axis - 1u;
        const int channel = at == chunk->channel_axis;
        tile_stride[at] = channel ? 0ULL : tile_span;
        chunk_stride[at] = channel ? 0ULL : chunk_span;
        tile_span *= channel ? 1ULL : (tile_high[at] - tile_low[at]);
        chunk_span *= channel ? 1ULL : chunk->chunk[at];
    }
    const unsigned long long run = (last == chunk->channel_axis) ? 1ULL : (high[last] - low[last]);
    unsigned long long place[ENGINE_ARRAY_RANK];
    for (unsigned int axis = 0u; axis < rank; axis += 1u)
    {
        place[axis] = low[axis];
    }
    int more = 1;
    while (more)
    {
        unsigned long long from = 0ULL;
        unsigned long long to = 0ULL;
        for (unsigned int axis = 0u; axis < rank; axis += 1u)
        {
            from += (place[axis] - tile_low[axis]) * tile_stride[axis];
            to += (place[axis] - chunk->start[axis]) * chunk_stride[axis];
        }
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &raw[to * bytes], .src = &elements[from * bytes],
                   .bytes = (embed_word)(run * bytes));
        // the places of the axes before the last count as an odometer
        more = 0;
        for (unsigned int axis = rank; (more == 0) && (axis > 1u); axis -= 1u)
        {
            place[axis - 2u] += 1ULL;
            more = place[axis - 2u] < high[axis - 2u];
            place[axis - 2u] = more ? place[axis - 2u] : low[axis - 2u];
        }
    }
}

// The open chunk of member `member`, taken where the writer holds none. A chunk `streamed` takes its coder's stream
// and the cell of its frame. Each other chunk's elements start as the fill value, as zarr writes a chunk at the
// array's edge. EMBED_NULL where the pool has no room, with the error set
static ZarrShardOpen *zarr_shard_opened(ZarrShardWriter *writer, unsigned long long member, const ZarrShardChunk *chunk,
                                        int streamed, EngineError *error)
{
    for (unsigned long long at = 0ULL; at < writer->opened; at += 1ULL)
    {
        if (writer->open[at].member == member)
        {
            return &writer->open[at];
        }
    }
    const unsigned long long elements = writer->side->pixel_stored[member];
    const unsigned long long bytes = chunk->element_bytes;
    // the table has room for each chunk of a grid, and only a damaged side opens more than its grid has
    if (!ZARR_CHECK(writer->opened < writer->open_most, &writer->opened, error, ENGINE_ERROR_LOGIC))
    {
        return EMBED_NULL;
    }
    ZarrShardOpen *const open = &writer->open[writer->opened];
    EMBED_CALL(memor.set, MemoriaCfg, .dst = open, .bytes = EMBED_SIZEOF(*open), .val = 0);
    open->member = member;
    // The chunk lasts across the calls of the tiles that fill it, and no caller holds it. Its cells thus go on the
    // persistent tier. A streamed chunk holds its frame and its coder's window, and no element
    if (streamed)
    {
        const unsigned long long frame_bytes = writer->side->member_bytes[member];
        // Explicit casts narrow the level, the checksum and the release, which zarr_shard_chunk_read holds in range
        const ZstdLibzstdRecipe recipe = {(int)chunk->level, (unsigned int)chunk->checksum,
                                          (unsigned int)chunk->release, 0u};
        open->frame = (unsigned char *)platform_cell_taken((embed_word)frame_bytes + 1u, platform_place_g_program_owner,
                                                           PLATFORM_TIER_PERSISTENT);
        const int begun =
            (open->frame != EMBED_NULL) &&
            (zstd_libzstd_stream_begun(&open->stream, elements * bytes, recipe, open->frame, frame_bytes) == 0L);
        if (!ZARR_CHECK(begun, &open->frame, error, ENGINE_ERROR_RESOURCE))
        {
            platform_cell_released(open->frame, platform_place_g_program_owner);
            return EMBED_NULL;
        }
        writer->opened += 1ULL;
        return open;
    }
    unsigned char *const raw = (unsigned char *)platform_cell_taken(
        (embed_word)(elements * bytes) + 1u, platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    if (!ZARR_CHECK(raw != EMBED_NULL, &writer->opened, error, ENGINE_ERROR_RESOURCE))
    {
        return EMBED_NULL;
    }
    unsigned char fill[8];
    for (unsigned int place = 0u; place < 8u; place += 1u)
    {
        fill[place] = (unsigned char)((chunk->fill >> (8u * place)) & 0xFFULL);
    }
    if (chunk->fill == 0ULL)
    {
        EMBED_CALL(memor.set, MemoriaCfg, .dst = raw, .bytes = (embed_word)(elements * bytes), .val = 0);
    }
    for (unsigned long long element = 0ULL; (chunk->fill != 0ULL) && (element < elements); element += 1ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &raw[element * bytes], .src = fill, .bytes = (embed_word)bytes);
    }
    open->raw = raw;
    writer->opened += 1ULL;
    return open;
}

// Every cell of the open chunk back to its pool
static void zarr_shard_open_released(ZarrShardOpen *open)
{
    zstd_libzstd_stream_released(&open->stream);
    platform_cell_released(open->frame, platform_place_g_program_owner);
    platform_cell_released(open->raw, platform_place_g_program_owner);
    open->frame = EMBED_NULL;
    open->raw = EMBED_NULL;
}

// The place in the chunk's own order of the element at `place`, its c axis 1 long
static unsigned long long zarr_shard_chunk_place(const ZarrShardChunk *chunk, const unsigned long long *place)
{
    unsigned long long at = 0ULL;
    for (unsigned int axis = 0u; axis < chunk->rank; axis += 1u)
    {
        const int channel = axis == chunk->channel_axis;
        at = (at * (channel ? 1ULL : chunk->chunk[axis])) + (channel ? 0ULL : (place[axis] - chunk->start[axis]));
    }
    return at;
}

// 1 where the box `low` to `high` of `meets` elements is one run of the chunk's bytes that starts at `held`
static int zarr_shard_run_next(const ZarrShardChunk *chunk, const unsigned long long *low,
                               const unsigned long long *high, unsigned long long meets, unsigned long long held)
{
    unsigned long long last[ENGINE_ARRAY_RANK];
    for (unsigned int axis = 0u; axis < chunk->rank; axis += 1u)
    {
        last[axis] = high[axis] - 1ULL;
    }
    const unsigned long long first = zarr_shard_chunk_place(chunk, low);
    return (first == held) && ((zarr_shard_chunk_place(chunk, last) - first + 1ULL) == meets);
}

// 1 where the chunk goes to its coder as its tiles come. It must be a zstd chunk with no checksum, in the order of its
// element's bytes, and lie whole inside its array. Its first tile must lie inside it and start it as one run. An N5
// block has a header before its frame, and so it never streams
static int zarr_shard_streams(const ZarrShardChunk *chunk, const unsigned long long *tile_low,
                              const unsigned long long *tile_high, const unsigned long long *low,
                              const unsigned long long *high, unsigned long long meets)
{
    int inside = (chunk->kind == ZARR_SHARD_ZSTD) && (chunk->checksum == 0ULL) && (chunk->big_endian == 0ULL) &&
                 (chunk->n5 == 0ULL);
    for (unsigned int axis = 0u; inside && (axis < chunk->rank); axis += 1u)
    {
        inside = (axis == chunk->channel_axis) || ((chunk->chunk[axis] <= (chunk->size[axis] - chunk->start[axis])) &&
                                                   (tile_low[axis] == low[axis]) && (tile_high[axis] == high[axis]));
    }
    return inside && zarr_shard_run_next(chunk, low, high, meets, 0ULL);
}

// The box where the tile `tile_low` to `tile_high` meets the chunk into `low` and `high`, and the chunk's elements
// inside the array into `inside`. The c axis holds the image's channel alone. The elements of the box
static unsigned long long zarr_shard_meets(const ZarrShardChunk *chunk, const unsigned long long *tile_low,
                                           const unsigned long long *tile_high, unsigned long long *low,
                                           unsigned long long *high, unsigned long long *inside)
{
    unsigned long long meets = 1ULL;
    *inside = 1ULL;
    for (unsigned int axis = 0u; axis < chunk->rank; axis += 1u)
    {
        const unsigned long long end = (chunk->chunk[axis] < (chunk->size[axis] - chunk->start[axis]))
                                           ? (chunk->start[axis] + chunk->chunk[axis])
                                           : chunk->size[axis];
        low[axis] = (tile_low[axis] > chunk->start[axis]) ? tile_low[axis] : chunk->start[axis];
        high[axis] = (tile_high[axis] < end) ? tile_high[axis] : end;
        meets *= (low[axis] < high[axis]) ? (high[axis] - low[axis]) : 0ULL;
        *inside *= end - chunk->start[axis];
    }
    return meets;
}

// 1 where the chunk is of the grid's array: its rank, its c axis, the bytes of its element, its sizes and tiles. Each
// record names these for itself, and a tile's box and elements are the grid's
static int zarr_shard_of_grid(const ZarrShardChunk *chunk, const ZarrShardGrid *grid)
{
    int same = (chunk->rank == grid->rank) && (chunk->channel_axis == grid->channel_axis) &&
               (chunk->element_bytes == grid->element_bytes);
    for (unsigned int axis = 0u; same && (axis < grid->rank); axis += 1u)
    {
        same = (chunk->size[axis] == grid->size[axis]) && (chunk->tile[axis] == grid->tile[axis]);
    }
    return same;
}

// The chunk of member `member` into `chunk`, and the first tile that meets it into `first`, counted in the image's
// crystals. The first is the tile that holds the chunk's first element. 1 where three things are true. The
// chunk is of the writer's image. It streams from that tile as zarr_shard_tile decides it. That tile lies at or past
// the writer's next tile
static int zarr_shard_streamed_at(const ZarrShardWriter *writer, unsigned long long member, ZarrShardChunk *chunk,
                                  unsigned long long *first)
{
    const EngineSideBytes *const side = writer->side;
    const ZarrShardGrid *const grid = &writer->grid;
    if ((side->pixel_stored[member] == 0ULL) || !zarr_shard_chunk_read(side, member, chunk) ||
        (chunk->image != writer->image) || !zarr_shard_of_grid(chunk, grid))
    {
        return 0;
    }
    ZarrShardCrystal starts = {.image = writer->image};
    unsigned long long last[ENGINE_ARRAY_RANK];
    (void)zarr_shard_chunk_met(chunk, starts.place, last);
    const unsigned long long index = zarr_shard_crystal_at(writer, &starts) - writer->first;
    *first = index;
    if (index < writer->tile)
    {
        return 0;
    }
    unsigned long long tile_low[ENGINE_ARRAY_RANK];
    unsigned long long tile_high[ENGINE_ARRAY_RANK];
    unsigned long long low[ENGINE_ARRAY_RANK];
    unsigned long long high[ENGINE_ARRAY_RANK];
    unsigned long long inside = 0ULL;
    zarr_shard_tile_box(writer, index - writer->tile, tile_low, tile_high);
    const unsigned long long meets = zarr_shard_meets(chunk, tile_low, tile_high, low, high, &inside);
    return (meets != 0ULL) && zarr_shard_streams(chunk, tile_low, tile_high, low, high, meets);
}

long zarr_shard_ahead_opened(ZarrShardWriter *writer, EngineError *error)
{
    if ((writer == EMBED_NULL) || (error == EMBED_NULL) || (writer->side == EMBED_NULL))
    {
        return (long)ZARR_ERROR;
    }
    const EngineSideBytes *const side = writer->side;
    const ZarrShardGrid *const grid = zarr_shard_grid_of(writer);
    int ok = 1;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; ok && (grid->tiles != 0ULL) && (member < side->leaves); member += 1ULL)
    {
        unsigned long long first = 0ULL;
        if (zarr_shard_streamed_at(writer, member, &chunk, &first) && (first == writer->tile))
        {
            ok = zarr_shard_opened(writer, member, &chunk, 1, error) != EMBED_NULL;
        }
    }
    return ok ? 0L : (long)ZARR_ERROR;
}

unsigned long long zarr_shard_tiles_open(ZarrShardWriter *writer)
{
    const ZarrShardGrid *const grid = zarr_shard_grid_of(writer);
    unsigned long long most = (grid->tiles > writer->tile) ? (grid->tiles - writer->tile) : 0ULL;
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; (most != 0ULL) && (member < writer->side->leaves); member += 1ULL)
    {
        unsigned long long first = 0ULL;
        if (zarr_shard_streamed_at(writer, member, &chunk, &first) && (first > writer->tile) &&
            ((first - writer->tile) < most))
        {
            most = first - writer->tile;
        }
    }
    return most;
}

long zarr_shard_tile(ZarrShardWriter *writer, const unsigned char *elements, unsigned long long count,
                     EngineError *error)
{
    if ((writer == EMBED_NULL) || (error == EMBED_NULL) || (writer->side == EMBED_NULL))
    {
        return (long)ZARR_ERROR;
    }
    const EngineSideBytes *const side = writer->side;
    const ZarrShardGrid *const grid = zarr_shard_grid_of(writer);
    unsigned long long tile_low[ENGINE_ARRAY_RANK];
    unsigned long long tile_high[ENGINE_ARRAY_RANK];
    zarr_shard_tile_box(writer, 0ULL, tile_low, tile_high);
    unsigned long long expected = grid->element_bytes;
    for (unsigned int axis = 0u; axis < grid->rank; axis += 1u)
    {
        expected *= tile_high[axis] - tile_low[axis];
    }
    int ok = ZARR_CHECK((elements != EMBED_NULL) && (grid->tiles != 0ULL) && (writer->tile < grid->tiles) &&
                            (count == expected),
                        &writer->tile, error, ENGINE_ERROR_REQUEST);
    ZarrShardChunk chunk;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        if (side->pixel_stored[member] == 0ULL)
        {
            continue;
        }
        ok = ZARR_CHECK(zarr_shard_chunk_read(side, member, &chunk), &side->byte_start[member], error,
                        ENGINE_ERROR_LOGIC);
        if (!ok || (chunk.image != writer->image))
        {
            continue;
        }
        ok = ZARR_CHECK(zarr_shard_of_grid(&chunk, grid), &side->byte_start[member], error, ENGINE_ERROR_LOGIC);
        if (!ok)
        {
            continue;
        }
        unsigned long long low[ENGINE_ARRAY_RANK];
        unsigned long long high[ENGINE_ARRAY_RANK];
        unsigned long long inside = 0ULL;
        const unsigned long long meets = zarr_shard_meets(&chunk, tile_low, tile_high, low, high, &inside);
        if (meets == 0ULL)
        {
            continue;
        }
        const int streamed = zarr_shard_streams(&chunk, tile_low, tile_high, low, high, meets);
        ZarrShardOpen *const open = zarr_shard_opened(writer, member, &chunk, streamed, error);
        ok = open != EMBED_NULL;
        if (!ok)
        {
            continue;
        }
        // A streamed chunk takes the tile's elements as the next run of its bytes, in its own order. Each other chunk
        // takes them at their places
        if (open->frame != EMBED_NULL)
        {
            ok = ZARR_CHECK(zarr_shard_run_next(&chunk, low, high, meets, open->held), &open->held, error,
                            ENGINE_ERROR_LOGIC) &&
                 ZARR_CHECK(zstd_libzstd_stream_put(&open->stream, elements, meets * chunk.element_bytes) == 0L,
                            &open->stream, error, ENGINE_ERROR_RESOURCE);
        }
        else
        {
            zarr_shard_box_copied(&chunk, tile_low, tile_high, low, high, elements, open->raw);
        }
        open->held += meets;
        if (!ok || (open->held != inside))
        {
            continue;
        }
        // the chunk is whole, and so it goes, and the last open chunk takes its place in the table
        ok = (open->frame != EMBED_NULL)
                 ? zarr_shard_frame_given(writer, member, open->frame, zstd_libzstd_stream_ended(&open->stream), error)
                 : zarr_shard_chunk_given(writer, member, &chunk, open->raw, error);
        zarr_shard_open_released(open);
        writer->opened -= 1ULL;
        *open = writer->open[writer->opened];
    }
    writer->tile += 1ULL;
    // the image ends with its last tile, and each of its chunks is then whole
    if (ok && (writer->tile == grid->tiles))
    {
        ok = ZARR_CHECK(writer->opened == 0ULL, &writer->opened, error, ENGINE_ERROR_LOGIC);
        zarr_shard_image_next(writer);
    }
    return ok ? 0L : (long)ZARR_ERROR;
}

void zarr_shard_released(ZarrShardWriter *writer)
{
    for (unsigned long long at = 0ULL; (writer != EMBED_NULL) && (at < writer->opened); at += 1ULL)
    {
        zarr_shard_open_released(&writer->open[at]);
    }
    if (writer != EMBED_NULL)
    {
        platform_cell_released(writer->open, platform_place_g_program_owner);
        platform_cell_released(writer->crystals, platform_place_g_program_owner);
        writer->open = EMBED_NULL;
        writer->open_most = 0ULL;
        writer->opened = 0ULL;
        writer->crystals = EMBED_NULL;
        writer->crystal_count = 0ULL;
    }
}

long long zarr_shard_ended(ZarrShardWriter *writer, EngineError *error)
{
    if ((writer == EMBED_NULL) || (error == EMBED_NULL) || (writer->side == EMBED_NULL))
    {
        return ZARR_ERROR;
    }
    const EngineSideBytes *const side = writer->side;
    unsigned long long chunks = 0ULL;
    int ok = 1;
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        const unsigned char *const bytes = &side->bytes[side->byte_start[member]];
        const unsigned long long count = side->byte_start[member + 1ULL] - side->byte_start[member];
        const int whole = side->pixel_stored[member] == 0ULL;
        chunks += whole ? 0ULL : 1ULL;
        ok = !whole ||
             (ZARR_CHECK((count == side->member_bytes[member]) && (zip_crc32(bytes, count) == side->member_crc[member]),
                         &side->member_crc[member], error, ENGINE_ERROR_LOGIC) &&
              ((writer->sink == EMBED_NULL) || writer->sink(writer->context, member, bytes, count)));
        writer->bytes += (ok && whole) ? count : 0ULL;
    }
    // each chunk names an image, and an image the shard lacks leaves its chunks unwritten
    ok = ok && ZARR_CHECK(chunks == writer->chunks, &writer->chunks, error, ENGINE_ERROR_LOGIC);
    return ok ? (long long)writer->bytes : ZARR_ERROR;
}
