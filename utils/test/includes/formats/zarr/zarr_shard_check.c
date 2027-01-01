// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// zarr_shard_check.c: a zarr store's construction set and its writer (zarr_shard.c). The check writes a store of two
// arrays and a few other files. It fills the construction set from the store, and writes the store back from its
// images.
//
// Array "a" is uint16 on c y x, 2 x 5 x 7, in chunks of 1 x 3 x 4 under zstd at level 3. Its edge chunks hold the fill
// value 9 past the array. Array "b" is big-endian uint16 on y x, 4 x 6, in raw chunks of 2 x 6. The store also holds a
// name past a's grid, a name of the wrong rank, and files outside the arrays. Those go whole.
//
// A changed sample, a stop before the last image, a damaged record, a short image and a chunk over two channels each
// give an error.
//
//     utils/test/includes/formats/zarr/zarr_shard_check.sh
#include "codecs/zip/zip.h"
#include "codecs/zstd/zstd_libzstd.h"
#include "endian/endian.h"
#include "formats/zarr/zarr.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

#define CHECK_MEMBERS 32u
#define CHECK_MEMBER_BYTES 4096u
#define CHECK_PATH 1024u

static unsigned int s_passed;
static unsigned int s_failed;

static void check_line(const char *name, const char *what, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, passed ? "  pass  " : "  FAIL  ");
    mmgr_line_put(out, name);
    mmgr_line_put(out, ": ");
    mmgr_line_put(out, what);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

// each member the writer gives, and how many times it gave it
typedef struct
{
    unsigned char bytes[CHECK_MEMBERS][CHECK_MEMBER_BYTES];
    unsigned long long count[CHECK_MEMBERS];
    unsigned int given[CHECK_MEMBERS];
} CheckSink;

static CheckSink s_sink;

static int check_sunk(void *context, unsigned long long member, const unsigned char *bytes, unsigned long long count)
{
    (void)context;
    if ((member >= CHECK_MEMBERS) || (count > CHECK_MEMBER_BYTES))
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_sink.bytes[member], .src = bytes, .bytes = (embed_word)count);
    s_sink.count[member] = count;
    s_sink.given[member] += 1u;
    return 1;
}

static void check_path(char *path, const char *root, const char *name)
{
    VerbaLinea line = mmgr_line_over(path, CHECK_PATH);
    mmgr_line_put(&line, root);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    (void)mmgr_line_finish(&line);
}

// the file `name` under `root`, its folders made
static int check_file(const char *root, const char *name, const unsigned char *bytes, unsigned long long count)
{
    char path[CHECK_PATH];
    check_path(path, root, name);
    char folder[CHECK_PATH];
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = folder, .src = path, .bytes = CHECK_PATH);
    unsigned long long last = 0ULL;
    for (unsigned long long at = 0ULL; folder[at] != '\0'; at += 1ULL)
    {
        last = (folder[at] == '/') ? at : last;
    }
    folder[last] = '\0';
    return platform_folders_made(folder, 0755u) && platform_file_written(path, bytes, count);
}

static int check_text(const char *root, const char *name, const char *text)
{
    unsigned long long count = 0ULL;
    while (text[count] != '\0')
    {
        count += 1ULL;
    }
    return check_file(root, name, (const unsigned char *)text, count);
}

// array a's sample at c y x, and array b's at y x
static unsigned int check_a(unsigned int c, unsigned int y, unsigned int x)
{
    return ((c * 1000u) + (y * 37u) + (x * 11u) + ((y * x) % 5u)) & 0xFFFFu;
}

static unsigned int check_b(unsigned int y, unsigned int x)
{
    return (0x1200u + (y * 0x101u) + (x * 3u)) & 0xFFFFu;
}

static ZarrLayout s_layout_a;
static ZarrLayout s_layout_b;
static ZarrShardArray s_arrays[2];

static void check_layouts(void)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_layout_a, .bytes = EMBED_SIZEOF(s_layout_a), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_layout_b, .bytes = EMBED_SIZEOF(s_layout_b), .val = 0);
    ZarrLayout *const a = &s_layout_a;
    a->format = ZARR_FORMAT_V3;
    a->extent.rank = 3u;
    a->extent.sizes[0] = 2ULL;
    a->extent.sizes[1] = 5ULL;
    a->extent.sizes[2] = 7ULL;
    a->extent.element_bytes = 2u;
    a->extent.axes[0] = 'c';
    a->extent.axes[1] = 'y';
    a->extent.axes[2] = 'x';
    a->chunk[0] = 1ULL;
    a->chunk[1] = 3ULL;
    a->chunk[2] = 4ULL;
    a->separator = '/';
    a->prefixed = 1u;
    a->chain.count = 1u;
    a->chain.codec[0] = ENGINE_CODEC_ZSTD;
    a->chain.zstd_level = 3;
    a->fill[0] = 9u;
    ZarrLayout *const b = &s_layout_b;
    b->format = ZARR_FORMAT_V3;
    b->extent.rank = 2u;
    b->extent.sizes[0] = 4ULL;
    b->extent.sizes[1] = 6ULL;
    b->extent.element_bytes = 2u;
    b->extent.axes[0] = 'y';
    b->extent.axes[1] = 'x';
    b->chunk[0] = 2ULL;
    b->chunk[1] = 6ULL;
    b->separator = '/';
    b->prefixed = 1u;
    b->big_endian = 1u;
    for (unsigned int axis = 0u; axis < ENGINE_ARRAY_RANK; axis += 1u)
    {
        a->order[axis] = axis;
        b->order[axis] = axis;
    }
    s_arrays[0].path = "a";
    s_arrays[0].layout = a;
    s_arrays[0].image = 0ULL;
    s_arrays[0].channel_axis = 0;
    s_arrays[1].path = "b";
    s_arrays[1].layout = b;
    s_arrays[1].image = 2ULL;
    s_arrays[1].channel_axis = -1;
}

// The store under `root`: a's 8 chunks coded at level 3, b's 2 raw chunks, and the other files. 1 where every file is
// on the disk
static int check_store(const char *root)
{
    int ok =
        check_text(root, "zarr.json", "{\"zarr_format\": 3, \"node_type\": \"group\"}\n") &&
        check_text(root, "notes.txt", "not a chunk\n") && check_text(root, "a/zarr.json", "{\"array\": \"a\"}\n") &&
        check_text(root, "b/zarr.json", "{\"array\": \"b\"}\n") &&
        check_text(root, "a/c/9/9/9", "a name past the grid\n") && check_text(root, "a/c/7/0", "a name of rank 2\n");
    unsigned char raw[64];
    unsigned char frame[256];
    char name[64];
    for (unsigned int c = 0u; ok && (c < 2u); c += 1u)
    {
        for (unsigned int cy = 0u; ok && (cy < 2u); cy += 1u)
        {
            for (unsigned int cx = 0u; ok && (cx < 2u); cx += 1u)
            {
                unsigned int at = 0u;
                for (unsigned int y = cy * 3u; y < (cy * 3u) + 3u; y += 1u)
                {
                    for (unsigned int x = cx * 4u; x < (cx * 4u) + 4u; x += 1u)
                    {
                        const unsigned int value = ((y < 5u) && (x < 7u)) ? check_a(c, y, x) : 9u;
                        raw[at] = (unsigned char)(value & 0xFFu);
                        raw[at + 1u] = (unsigned char)(value >> 8u);
                        at += 2u;
                    }
                }
                const ZstdLibzstdRequest request = {
                    raw, 24ULL, frame, EMBED_SIZEOF(frame), EMBED_NULL, 0ULL, {3, 0u, ZSTD_LIBZSTD_RELEASE_156, 0u}};
                const long long bytes = zstd_libzstd_encode(&request);
                VerbaLinea line = mmgr_line_over(name, EMBED_SIZEOF(name));
                mmgr_line_put(&line, "a/c/");
                mmgr_line_decimal(&line, c, 1u);
                mmgr_line_ch(&line, '/');
                mmgr_line_decimal(&line, cy, 1u);
                mmgr_line_ch(&line, '/');
                mmgr_line_decimal(&line, cx, 1u);
                (void)mmgr_line_finish(&line);
                ok = (bytes > 0LL) && check_file(root, name, frame, (unsigned long long)bytes);
            }
        }
    }
    for (unsigned int cy = 0u; ok && (cy < 2u); cy += 1u)
    {
        unsigned int at = 0u;
        for (unsigned int y = cy * 2u; y < (cy * 2u) + 2u; y += 1u)
        {
            for (unsigned int x = 0u; x < 6u; x += 1u)
            {
                raw[at] = (unsigned char)(check_b(y, x) >> 8u);
                raw[at + 1u] = (unsigned char)(check_b(y, x) & 0xFFu);
                at += 2u;
            }
        }
        ok = check_file(root, (cy == 0u) ? "b/c/0/0" : "b/c/1/0", raw, 24ULL);
    }
    return ok;
}

// image 0 and 1 are a's channels, and image 2 is b, each least byte first
static unsigned long long check_image(unsigned int image, unsigned char *out)
{
    unsigned long long at = 0ULL;
    const unsigned int rows = (image < 2u) ? 5u : 4u;
    const unsigned int columns = (image < 2u) ? 7u : 6u;
    for (unsigned int y = 0u; y < rows; y += 1u)
    {
        for (unsigned int x = 0u; x < columns; x += 1u)
        {
            const unsigned int value = (image < 2u) ? check_a(image, y, x) : check_b(y, x);
            out[at] = (unsigned char)(value & 0xFFu);
            out[at + 1ULL] = (unsigned char)(value >> 8u);
            at += 2ULL;
        }
    }
    return at;
}

static void check_side_release(EngineSideBytes *side)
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

// The writer over `side` given images 0 to `images` less 1, with image `changed` given one sample off, and
// `short_image` given a byte short. The answer of the end, or -1 where an image failed
static long long check_written(const EngineSideBytes *side, unsigned int images, unsigned int changed,
                               unsigned int short_image)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_sink, .bytes = EMBED_SIZEOF(s_sink), .val = 0);
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    ZarrShardWriter writer;
    if (zarr_shard_begun(&writer, side, check_sunk, EMBED_NULL, EMBED_NULL, &error) != 0L)
    {
        return -1LL;
    }
    unsigned char image[256];
    for (unsigned int at = 0u; at < images; at += 1u)
    {
        unsigned long long bytes = check_image(at, image);
        image[6] ^= (at == changed) ? 1u : 0u;
        bytes -= (at == short_image) ? 1ULL : 0ULL;
        if (zarr_shard_image(&writer, image, bytes, &error) != 0L)
        {
            zarr_shard_released(&writer);
            return -1LL;
        }
    }
    const long long ended = zarr_shard_ended(&writer, &error);
    zarr_shard_released(&writer);
    return ended;
}

// 1 where each member the writer gave once is its file's bytes, and each member came
static int check_given(const char *root, const EngineSideBytes *side)
{
    int ok = side->leaves <= CHECK_MEMBERS;
    static unsigned char file[CHECK_MEMBER_BYTES];
    for (unsigned long long member = 0ULL; ok && (member < side->leaves); member += 1ULL)
    {
        char name[CHECK_PATH];
        const unsigned long long length = side->name_start[member + 1ULL] - side->name_start[member];
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = name, .src = side->names + side->name_start[member],
                   .bytes = (embed_word)length);
        name[length] = '\0';
        char path[CHECK_PATH];
        check_path(path, root, name);
        unsigned long long bytes = 0ULL;
        ok = (s_sink.given[member] == 1u) && platform_file_read(path, file, EMBED_SIZEOF(file), &bytes) &&
             (bytes == s_sink.count[member]) &&
             (EMBED_CALL(memor.cmp, MemoriaCfg, .src = file, .other = s_sink.bytes[member],
                         .bytes = (embed_word)bytes) == 0);
    }
    return ok;
}

// the member whose name is `name`, or the leaves where none is
static unsigned long long check_member(const EngineSideBytes *side, const char *name)
{
    for (unsigned long long member = 0ULL; member < side->leaves; member += 1ULL)
    {
        const unsigned long long length = side->name_start[member + 1ULL] - side->name_start[member];
        unsigned long long same = 0ULL;
        while ((same < length) && (name[same] == side->names[side->name_start[member] + same]))
        {
            same += 1ULL;
        }
        if ((same == length) && (name[length] == '\0'))
        {
            return member;
        }
    }
    return side->leaves;
}

static int check_sorted(const EngineSideBytes *side)
{
    int ok = 1;
    for (unsigned long long member = 1ULL; ok && (member < side->leaves); member += 1ULL)
    {
        const unsigned char *const one = (const unsigned char *)side->names + side->name_start[member - 1ULL];
        const unsigned char *const other = (const unsigned char *)side->names + side->name_start[member];
        const unsigned long long one_length = side->name_start[member] - side->name_start[member - 1ULL];
        const unsigned long long other_length = side->name_start[member + 1ULL] - side->name_start[member];
        unsigned long long at = 0ULL;
        while ((at < one_length) && (at < other_length) && (one[at] == other[at]))
        {
            at += 1ULL;
        }
        ok = (at < one_length) ? ((at < other_length) && (one[at] < other[at])) : (one_length < other_length);
    }
    return ok;
}

// The records of 65 raw chunks, each a column of the 2 rows and 65 columns of one array. A tile is one row, and so the
// first tile opens every chunk. The writer's table once had 64 entries, and it cleared the entry past them
#define CHECK_COLUMNS_OPEN 65u
#define CHECK_RECORD_WORDS 17u
static void check_open(void)
{
    static unsigned long long pixel_at[CHECK_COLUMNS_OPEN];
    static unsigned long long pixel_stored[CHECK_COLUMNS_OPEN];
    static unsigned long long byte_start[CHECK_COLUMNS_OPEN + 1u];
    static unsigned long long name_start[CHECK_COLUMNS_OPEN + 1u];
    static unsigned long long member_crc[CHECK_COLUMNS_OPEN];
    static unsigned long long member_bytes[CHECK_COLUMNS_OPEN];
    static unsigned char bytes[CHECK_COLUMNS_OPEN * CHECK_RECORD_WORDS * 8u];
    static char names[1];
    static const unsigned char row[CHECK_COLUMNS_OPEN * 2u];
    for (unsigned int column = 0u; column < CHECK_COLUMNS_OPEN; column += 1u)
    {
        // The kind, level, checksum, order, image, element, fill, rank and c axis come first. Each axis then gives its
        // size, its chunk, the chunk's first place and its tile
        const unsigned long long words[CHECK_RECORD_WORDS] = {ZARR_SHARD_RAW,
                                                              0ULL,
                                                              (ZARR_SHARD_VERSION << ZARR_SHARD_VERSION_AT),
                                                              0ULL,
                                                              0ULL,
                                                              2ULL,
                                                              0ULL,
                                                              2ULL,
                                                              2ULL,
                                                              2ULL,
                                                              2ULL,
                                                              0ULL,
                                                              1ULL,
                                                              CHECK_COLUMNS_OPEN,
                                                              1ULL,
                                                              column,
                                                              CHECK_COLUMNS_OPEN};
        for (unsigned int at = 0u; at < (CHECK_RECORD_WORDS * 8u); at += 1u)
        {
            bytes[(column * CHECK_RECORD_WORDS * 8u) + at] =
                (unsigned char)((words[at / 8u] >> (8u * (at % 8u))) & 0xFFULL);
        }
        pixel_stored[column] = 2ULL;
        member_bytes[column] = 4ULL;
        member_crc[column] = zip_crc32(row, 4ULL);
        byte_start[column + 1u] = (column + 1ULL) * CHECK_RECORD_WORDS * 8ULL;
    }
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    side.leaves = CHECK_COLUMNS_OPEN;
    side.pixel_at = pixel_at;
    side.pixel_stored = pixel_stored;
    side.byte_start = byte_start;
    side.bytes = bytes;
    side.name_start = name_start;
    side.names = names;
    side.member_crc = member_crc;
    side.member_bytes = member_bytes;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    static struct
    {
        ZarrShardWriter writer;
        unsigned char after[256];
    } held;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &held, .bytes = EMBED_SIZEOF(held), .val = 0xCC);
    const int begun = zarr_shard_begun(&held.writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L;
    const int tiled = begun && (zarr_shard_tiles(&held.writer) == 2ULL);
    const int first = tiled && (zarr_shard_tile(&held.writer, row, EMBED_SIZEOF(row), &error) == 0L);
    const int all = first && (held.writer.opened == CHECK_COLUMNS_OPEN);
    const int ended = first && (zarr_shard_tile(&held.writer, row, EMBED_SIZEOF(row), &error) == 0L) &&
                      (zarr_shard_ended(&held.writer, &error) == (4LL * CHECK_COLUMNS_OPEN));
    unsigned int kept = 1u;
    for (unsigned int at = 0u; at < EMBED_SIZEOF(held.after); at += 1u)
    {
        kept &= (held.after[at] == 0xCCu) ? 1u : 0u;
    }
    check_line("open", "a tile over 65 chunks opens them all, and the next ends them", all && ended && (kept != 0u));
    zarr_shard_released(&held.writer);
    const ZarrShardHeld count = zarr_shard_open_held(&side);
    check_line("open", "the count for the budget gives the 65 chunks, their bytes and the tile",
               (count.chunks == CHECK_COLUMNS_OPEN) && (count.bytes == (5ULL * CHECK_COLUMNS_OPEN)) &&
                   (count.tile_elements == CHECK_COLUMNS_OPEN) && (count.element_bytes == 2ULL));

    // the last chunk's record then names an element of 4 bytes, where the grid of the image has 2. The other 64 fit
    // the table, and so the record alone gives the error
    pixel_stored[0] = 0ULL;
    member_bytes[0] = byte_start[1];
    bytes[((CHECK_COLUMNS_OPEN - 1u) * CHECK_RECORD_WORDS * 8u) + 40u] = 4u;
    const int again = zarr_shard_begun(&held.writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L;
    const long other = again && (zarr_shard_tiles(&held.writer) == 2ULL)
                           ? zarr_shard_tile(&held.writer, row, EMBED_SIZEOF(row), &error)
                           : 0L;
    check_line("open", "a chunk of another element than its image's gives an error", other != 0L);
    zarr_shard_released(&held.writer);
    bytes[((CHECK_COLUMNS_OPEN - 1u) * CHECK_RECORD_WORDS * 8u) + 40u] = 2u;
    member_bytes[CHECK_COLUMNS_OPEN - 1u] = ~0ULL;
    check_line("open", "a chunk of the largest word of bytes gives an error as the writer begins",
               zarr_shard_begun(&held.writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) != 0L);
    zarr_shard_released(&held.writer);

    // every record then names the first chunk of a grid of 13, each of 5 columns: 65 chunks where the grid has 13
    for (unsigned int column = 0u; column < CHECK_COLUMNS_OPEN; column += 1u)
    {
        bytes[(column * CHECK_RECORD_WORDS * 8u) + 112u] = 5u;
        bytes[(column * CHECK_RECORD_WORDS * 8u) + 120u] = 0u;
        pixel_stored[column] = 10ULL;
        member_bytes[column] = 20ULL;
    }
    const int doubled = (zarr_shard_begun(&held.writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
                        (zarr_shard_tiles(&held.writer) == 2ULL);
    const long past = doubled ? zarr_shard_tile(&held.writer, row, EMBED_SIZEOF(row), &error) : 0L;
    check_line("open", "more chunks than the grid has give an error at the table's end",
               (past != 0L) && (held.writer.open_most == 13ULL) && (held.writer.opened == 13ULL));
    zarr_shard_released(&held.writer);
}

// 1 where the writer gives each tile of the full grid that a chunk of the side meets, in the order of the grid. Each
// tile must go. The walk of the full grid here takes no part of the writer's own table
static int check_grid_walked(ZarrShardWriter *writer, const EngineSideBytes *side, const unsigned long long *size,
                             const unsigned long long *chunk, const unsigned long long *tile,
                             const unsigned long long (*start)[3], const unsigned char *zeros, EngineError *error)
{
    const unsigned long long tiles = zarr_shard_tiles(writer);
    unsigned long long next = 0ULL;
    int ok = tiles == zarr_shard_crystals(writer);
    unsigned long long low[3];
    for (low[0] = 0ULL; low[0] < size[0]; low[0] += tile[0])
    {
        for (low[1] = 0ULL; low[1] < size[1]; low[1] += tile[1])
        {
            for (low[2] = 0ULL; low[2] < size[2]; low[2] += tile[2])
            {
                int met = 0;
                for (unsigned long long member = 0ULL; member < side->leaves; member += 1ULL)
                {
                    int meets = 1;
                    for (unsigned int axis = 0u; axis < 3u; axis += 1u)
                    {
                        meets = meets && (start[member][axis] < (low[axis] + tile[axis])) &&
                                (low[axis] < (start[member][axis] + chunk[axis]));
                    }
                    met = met || meets;
                }
                if (!met || !ok)
                {
                    continue;
                }
                unsigned long long tile_low[ENGINE_ARRAY_RANK];
                unsigned long long tile_high[ENGINE_ARRAY_RANK];
                unsigned long long count = 1ULL;
                zarr_shard_tile_box(writer, 0ULL, tile_low, tile_high);
                ok = next < tiles;
                for (unsigned int axis = 0u; axis < 3u; axis += 1u)
                {
                    const unsigned long long end =
                        ((low[axis] + tile[axis]) < size[axis]) ? (low[axis] + tile[axis]) : size[axis];
                    ok = ok && (tile_low[axis] == low[axis]) && (tile_high[axis] == end);
                    count *= end - low[axis];
                }
                ok = ok && (zarr_shard_tile(writer, zeros, count, error) == 0L);
                next += 1ULL;
            }
        }
    }
    return ok && (next == tiles);
}

// Every grid of three axes with 1 to 4 places on each, every chunk size up to 4 and every tile up to the axis. The
// chunks are raw and of zeros, a byte an element. Each grid must go through its table to its end, with every chunk and
// with some of them left out
#define CHECK_GRID_MOST 4u
#define CHECK_GRID_CHUNKS 64u
#define CHECK_GRID_WORDS 21u
static void check_grids(void)
{
    static unsigned long long pixel_at[CHECK_GRID_CHUNKS];
    static unsigned long long pixel_stored[CHECK_GRID_CHUNKS];
    static unsigned long long byte_start[CHECK_GRID_CHUNKS + 1u];
    static unsigned long long name_start[CHECK_GRID_CHUNKS + 1u];
    static unsigned long long member_crc[CHECK_GRID_CHUNKS];
    static unsigned long long member_bytes[CHECK_GRID_CHUNKS];
    static unsigned char bytes[CHECK_GRID_CHUNKS * CHECK_GRID_WORDS * 8u];
    static char names[1];
    static const unsigned char zeros[CHECK_GRID_CHUNKS];
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    side.pixel_at = pixel_at;
    side.pixel_stored = pixel_stored;
    side.byte_start = byte_start;
    side.bytes = bytes;
    side.name_start = name_start;
    side.names = names;
    side.member_crc = member_crc;
    side.member_bytes = member_bytes;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    unsigned long long grids = 0ULL;
    unsigned long long whole = 0ULL;
    unsigned long long sparse = 0ULL;
    static unsigned long long start[CHECK_GRID_CHUNKS][3];
    // a case is a digit for each axis's size, chunk and tile, and the cases whose tile passes the size drop out
    for (unsigned long long at = 0ULL; at < (1ULL << 18u); at += 1ULL)
    {
        unsigned long long size[3];
        unsigned long long chunk[3];
        unsigned long long tile[3];
        unsigned long long across[3];
        int kept = 1;
        for (unsigned int axis = 0u; axis < 3u; axis += 1u)
        {
            const unsigned long long digits = at >> (6u * axis);
            size[axis] = (digits & 3ULL) + 1ULL;
            chunk[axis] = ((digits >> 2u) & 3ULL) + 1ULL;
            tile[axis] = ((digits >> 4u) & 3ULL) + 1ULL;
            across[axis] = (size[axis] + chunk[axis] - 1ULL) / chunk[axis];
            kept = kept && (tile[axis] <= size[axis]);
        }
        if (!kept)
        {
            continue;
        }
        const unsigned long long elements = chunk[0] * chunk[1] * chunk[2];
        side.leaves = across[0] * across[1] * across[2];
        for (unsigned long long member = 0ULL; member < side.leaves; member += 1ULL)
        {
            const unsigned long long place[3] = {member / (across[1] * across[2]), (member / across[2]) % across[1],
                                                 member % across[2]};
            unsigned long long words[CHECK_GRID_WORDS] = {
                ZARR_SHARD_RAW, 0ULL, (ZARR_SHARD_VERSION << ZARR_SHARD_VERSION_AT), 0ULL, 0ULL, 1ULL, 0ULL,
                3ULL,           3ULL};
            for (unsigned int axis = 0u; axis < 3u; axis += 1u)
            {
                words[9u + (4u * axis)] = size[axis];
                words[10u + (4u * axis)] = chunk[axis];
                words[11u + (4u * axis)] = place[axis] * chunk[axis];
                words[12u + (4u * axis)] = tile[axis];
            }
            for (unsigned int byte = 0u; byte < (CHECK_GRID_WORDS * 8u); byte += 1u)
            {
                bytes[(member * CHECK_GRID_WORDS * 8u) + byte] =
                    (unsigned char)((words[byte / 8u] >> (8u * (byte % 8u))) & 0xFFULL);
            }
            pixel_stored[member] = elements;
            member_bytes[member] = elements;
            member_crc[member] = zip_crc32(zeros, elements);
            byte_start[member + 1ULL] = (member + 1ULL) * CHECK_GRID_WORDS * 8ULL;
        }
        ZarrShardWriter writer;
        int ok = zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L;
        const unsigned long long tiles = ok ? zarr_shard_tiles(&writer) : 0ULL;
        for (unsigned long long next = 0ULL; ok && (next < tiles); next += 1ULL)
        {
            unsigned long long low[ENGINE_ARRAY_RANK];
            unsigned long long high[ENGINE_ARRAY_RANK];
            zarr_shard_tile_box(&writer, 0ULL, low, high);
            const unsigned long long count = (high[0] - low[0]) * (high[1] - low[1]) * (high[2] - low[2]);
            ok = zarr_shard_tile(&writer, zeros, count, &error) == 0L;
        }
        ok = ok && (tiles != 0ULL) && (zarr_shard_ended(&writer, &error) == (long long)(side.leaves * elements));
        zarr_shard_released(&writer);
        grids += 1ULL;
        whole += ok ? 1ULL : 0ULL;
        // the chunks that a bit of the case's own word keeps move to the front, and one stays where none does
        unsigned long long bits = (at + 1ULL) * 0x9E3779B97F4A7C15ULL;
        bits ^= bits >> 29u;
        const unsigned long long full = side.leaves;
        side.leaves = 0ULL;
        for (unsigned long long member = 0ULL; member < full; member += 1ULL)
        {
            if ((((bits >> member) & 1ULL) == 0ULL) && ((side.leaves != 0ULL) || ((member + 1ULL) < full)))
            {
                continue;
            }
            EMBED_CALL(memor.move_down, MemoriaCfg, .dst = &bytes[side.leaves * CHECK_GRID_WORDS * 8u],
                       .src = &bytes[member * CHECK_GRID_WORDS * 8u], .bytes = CHECK_GRID_WORDS * 8u);
            start[side.leaves][0] = (member / (across[1] * across[2])) * chunk[0];
            start[side.leaves][1] = ((member / across[2]) % across[1]) * chunk[1];
            start[side.leaves][2] = (member % across[2]) * chunk[2];
            side.leaves += 1ULL;
        }
        ok = (zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
             check_grid_walked(&writer, &side, size, chunk, tile, (const unsigned long long (*)[3])start, zeros,
                               &error) &&
             (zarr_shard_ended(&writer, &error) == (long long)(side.leaves * elements));
        zarr_shard_released(&writer);
        sparse += ok ? 1ULL : 0ULL;
    }
    check_line("grids", "each of 64,000 small grids goes through a table of its own size",
               (grids == 64000ULL) && (whole == grids));
    check_line("grids", "each of them with chunks left out has the tiles that its chunks meet, in order, and no other",
               sparse == grids);
}

// An N5 dataset of 2 rows and 9 columns in 3 raw blocks. The key of a block names the column first, and no two of its
// places are equal but in the first block
static void check_n5(const char *root)
{
    ZarrLayout layout;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &layout, .bytes = EMBED_SIZEOF(layout), .val = 0);
    layout.format = ZARR_FORMAT_N5;
    layout.extent.rank = 2u;
    layout.extent.sizes[0] = 2ULL;
    layout.extent.sizes[1] = 9ULL;
    layout.extent.element_bytes = 1u;
    layout.extent.axes[0] = 'y';
    layout.extent.axes[1] = 'x';
    layout.chunk[0] = 2ULL;
    layout.chunk[1] = 3ULL;
    layout.separator = '/';
    layout.order[1] = 1u;
    const ZarrShardArray array = {"s0", &layout, 0ULL, -1, {0ULL}};
    static const char *const names[3] = {"s0/0/0", "s0/1/0", "s0/2/0"};
    unsigned char image[18];
    int ok = 1;
    for (unsigned int block = 0u; block < 3u; block += 1u)
    {
        // the header holds the mode, the count of axes, then the extents of x and y, each big-endian
        unsigned char file[18] = {0u, 0u, 0u, 2u, 0u, 0u, 0u, 3u, 0u, 0u, 0u, 2u};
        for (unsigned int at = 0u; at < 6u; at += 1u)
        {
            const unsigned int place = ((at / 3u) * 9u) + (block * 3u) + (at % 3u);
            image[place] = (unsigned char)((place * 13u) + 1u);
            file[12u + at] = image[place];
        }
        ok = ok && check_file(root, names[block], file, EMBED_SIZEOF(file));
    }
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const ZarrShardRequest request = {root, &array, 1u, &side, &error};
    ok = ok && (zarr_shard_side(&request) == 0L) && (side.leaves == 3ULL);
    int recorded = ok;
    for (unsigned long long member = 0ULL; ok && (member < side.leaves); member += 1ULL)
    {
        recorded = recorded && (side.pixel_stored[member] == 6ULL);
    }
    check_line("n5", "each block takes a record, one whose places differ too", recorded);
    ZarrShardWriter writer;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &writer, .bytes = EMBED_SIZEOF(writer), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_sink, .bytes = EMBED_SIZEOF(s_sink), .val = 0);
    ok = ok && (zarr_shard_begun(&writer, &side, check_sunk, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
         (zarr_shard_image(&writer, image, EMBED_SIZEOF(image), &error) == 0L) &&
         (zarr_shard_ended(&writer, &error) == 54LL);
    check_line("n5", "the image writes each block back as its file holds it", ok && check_given(root, &side));
    zarr_shard_released(&writer);
    check_side_release(&side);
}

#define CHECK_RELEASE_ROWS 32u
#define CHECK_RELEASE_COLUMNS 64u
#define CHECK_RELEASE_BYTES (CHECK_RELEASE_ROWS * CHECK_RELEASE_COLUMNS)

// The layout of the store of check_release: one zstd chunk at `level`, in zarr v3, or in N5 where `n5` is 1
static ZarrLayout check_release_layout(int level, unsigned int checksum, int n5)
{
    ZarrLayout layout;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &layout, .bytes = EMBED_SIZEOF(layout), .val = 0);
    layout.format = n5 ? ZARR_FORMAT_N5 : ZARR_FORMAT_V3;
    layout.extent.rank = 2u;
    layout.extent.sizes[0] = CHECK_RELEASE_ROWS;
    layout.extent.sizes[1] = CHECK_RELEASE_COLUMNS;
    layout.extent.element_bytes = 1u;
    layout.extent.axes[0] = 'y';
    layout.extent.axes[1] = 'x';
    layout.chunk[0] = CHECK_RELEASE_ROWS;
    layout.chunk[1] = CHECK_RELEASE_COLUMNS;
    layout.separator = '/';
    layout.prefixed = n5 ? 0u : 1u;
    layout.chain.count = 1u;
    layout.chain.codec[0] = ENGINE_CODEC_ZSTD;
    layout.chain.zstd_level = level;
    layout.chain.zstd_checksum = checksum;
    layout.order[1] = 1u;
    return layout;
}

// A store of one zstd chunk that the release `release` wrote at `level`, with a checksum or none, compared with what
// its shard writes back. The record must name a release that writes the frame, and the image must give the file again.
// `*apart` counts the frames that the first release does not write. The store is of zarr v3, or an N5 dataset where
// `n5` is 1, whose block has a header before its frame. Its image goes whole, or as two tiles where `tiles` is 2
static int check_release(const char *root, const unsigned char *image, int level, unsigned int checksum,
                         unsigned int release, int n5, unsigned int tiles, unsigned int *apart)
{
    static unsigned char s_frame[CHECK_MEMBER_BYTES];
    static unsigned char s_other[CHECK_MEMBER_BYTES];
    ZstdLibzstdRequest encode = {image, CHECK_RELEASE_BYTES,           s_frame, EMBED_SIZEOF(s_frame), EMBED_NULL,
                                 0ULL,  {level, checksum, release, 0u}};
    const long long size = zstd_libzstd_encode(&encode);
    if (size < 0LL)
    {
        // the writer has some searches of 1.4.5 alone, and refuses its other levels
        return release == ZSTD_LIBZSTD_RELEASE_145;
    }
    encode.out = s_other;
    encode.recipe.release = ZSTD_LIBZSTD_RELEASE_156;
    const int same =
        (zstd_libzstd_encode(&encode) == size) &&
        (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_frame, .other = s_other, .bytes = (embed_word)size) == 0);
    *apart += same ? 0u : 1u;
    const ZarrLayout layout = check_release_layout(level, checksum, n5);
    ZarrShardArray array = {"r", &layout, 0ULL, -1, {0ULL}};
    array.tile[0] = (tiles == 2u) ? (CHECK_RELEASE_ROWS / 2u) : 0ULL;
    array.tile[1] = (tiles == 2u) ? CHECK_RELEASE_COLUMNS : 0ULL;
    // the header of the block holds the mode, the count of axes, then the extents of x and y, each big-endian
    static unsigned char s_file[CHECK_MEMBER_BYTES + 12u];
    static const unsigned char head[12] = {
        0u, 0u, 0u, 2u, 0u, 0u, 0u, CHECK_RELEASE_COLUMNS, 0u, 0u, 0u, CHECK_RELEASE_ROWS};
    const unsigned long long before = n5 ? EMBED_SIZEOF(head) : 0ULL;
    const unsigned long long file_bytes = before + (unsigned long long)size;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_file, .src = head, .bytes = (embed_word)before);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &s_file[before], .src = s_frame, .bytes = (embed_word)size);
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const ZarrShardRequest request = {root, &array, 1u, &side, &error};
    int ok = check_file(root, n5 ? "r/0/0" : "r/c/0/0", s_file, file_bytes) && (zarr_shard_side(&request) == 0L) &&
             (side.leaves == 1ULL) && (side.pixel_stored[0] == CHECK_RELEASE_BYTES);
    ZarrShardWriter writer;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &writer, .bytes = EMBED_SIZEOF(writer), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_sink, .bytes = EMBED_SIZEOF(s_sink), .val = 0);
    ok = ok && (zarr_shard_begun(&writer, &side, check_sunk, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
         (zarr_shard_crystals(&writer) == tiles);
    const unsigned long long part = CHECK_RELEASE_BYTES / tiles;
    for (unsigned int tile = 0u; ok && (tile < tiles); tile += 1u)
    {
        ok = ((tiles == 1u) ? zarr_shard_image(&writer, image, part, &error)
                            : zarr_shard_tile(&writer, &image[tile * part], part, &error)) == 0L;
    }
    ok = ok && (zarr_shard_ended(&writer, &error) == (long long)file_bytes) && check_given(root, &side);
    zarr_shard_released(&writer);
    check_side_release(&side);
    return ok;
}

// The elements of each store below: 2 chunks of 16 rows and 64 columns, a byte an element
#define CHECK_HALF_BYTES (CHECK_RELEASE_BYTES / 2u)
#define CHECK_WHOLE_FILE (CHECK_HALF_BYTES + 64u)

// A store whose chunks go whole, and what the fetch of its files does. 1 in `exchanged` gives each of two files for the
// other. Where `changed` is a place inside a file, the fetch changes a bit of the byte there
typedef struct
{
    const char *root;
    const EngineSideBytes *side;
    unsigned int exchanged;
    unsigned long long changed;
} CheckFiles;

// the fetch of a shard's file, from the store that the shard is of
static int check_fetched(void *context, unsigned long long member, unsigned long long number, unsigned char *into,
                         unsigned long long count)
{
    const CheckFiles *const files = (const CheckFiles *)context;
    const unsigned long long wanted = (files->exchanged != 0u) ? (1ULL - number) : number;
    ZarrShardFile file;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &file, .bytes = EMBED_SIZEOF(file), .val = 0);
    int found = 0;
    while (!found && zarr_shard_file_next(files->side, files->root, &file))
    {
        found = file.number == wanted;
    }
    unsigned long long got = 0ULL;
    const int read = found && ((files->exchanged != 0u) || (file.member == member)) &&
                     platform_file_read(file.path, into, count, &got) && (got == count);
    if (read && (files->changed < count))
    {
        into[files->changed] ^= 1u;
    }
    return read;
}

// The image of 2048 bytes written over the side of `files`, whole or as `tiles` tiles, with `count` files in the shard.
// 1 where each file of the store comes back
static int check_whole_written(const CheckFiles *files, unsigned long long count, const unsigned char *image,
                               unsigned int tiles)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    ZarrShardWriter writer;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &writer, .bytes = EMBED_SIZEOF(writer), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_sink, .bytes = EMBED_SIZEOF(s_sink), .val = 0);
    // the fetch reads its context alone, and the cast takes the const off for the type of the call
    const ZarrShardFiles given = {check_fetched, (void *)files, count};
    int ok = zarr_shard_begun(&writer, files->side, check_sunk, EMBED_NULL, &given, &error) == 0L;
    const unsigned long long part = CHECK_RELEASE_BYTES / tiles;
    for (unsigned int tile = 0u; ok && (tile < tiles); tile += 1u)
    {
        ok = ((tiles == 1u) ? zarr_shard_image(&writer, image, part, &error)
                            : zarr_shard_tile(&writer, &image[tile * part], part, &error)) == 0L;
    }
    ok = ok && (zarr_shard_ended(&writer, &error) >= 0LL) && check_given(files->root, files->side);
    zarr_shard_released(&writer);
    return ok;
}

// The layout of 2 chunks of 16 rows and 64 columns under the codec `codec`
static ZarrLayout check_whole_layout(EngineCodec codec, int n5)
{
    ZarrLayout layout = check_release_layout(3, 0u, n5);
    layout.chunk[0] = CHECK_RELEASE_ROWS / 2u;
    layout.chain.codec[0] = codec;
    layout.chain.count = (codec == ENGINE_CODEC_RAW) ? 0u : 1u;
    return layout;
}

// A stored block of `count` bytes begun at `file`: its last-block bit, its length, then the complement of the length
// (RFC 1951, 3.2.4). The bytes of its head
static unsigned long long check_stored_begun(unsigned char *file, unsigned int last, unsigned int count)
{
    file[0] = (unsigned char)last;
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[1], .val = count, .width = MMGR_ENDIAN_16);
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[3], .val = count ^ 0xFFFFu, .width = MMGR_ENDIAN_16);
    return 5ULL;
}

// A chunk of `codec` over the 1024 bytes at `raw` into `file`. It decodes, and no coder here writes it. Its bytes
static unsigned long long check_whole_file(EngineCodec codec, const unsigned char *raw, unsigned char *file)
{
    static const unsigned char zstd[5] = {0x28u, 0xB5u, 0x2Fu, 0xFDu, 0xE0u};
    // a gzip member with no name and no time, and the header of a zlib stream
    static const unsigned char gzip[10] = {0x1Fu, 0x8Bu, 8u, 0u, 0u, 0u, 0u, 0u, 0u, 0xFFu};
    static const unsigned char zlib[2] = {0x78u, 0x01u};
    // version 2 of Blosc, and its codec LZ4 with blocks that do not split
    static const unsigned char blosc[4] = {2u, 1u, 0x30u, 1u};
    unsigned long long at = 0ULL;
    if (codec == ENGINE_CODEC_ZSTD)
    {
        // the frame names its content in 8 bytes, and its last block is raw (RFC 8878, 3.1.1.2)
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = file, .src = zstd, .bytes = EMBED_SIZEOF(zstd));
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[5], .val = CHECK_HALF_BYTES,
                         .width = MMGR_ENDIAN_64);
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[13], .val = (CHECK_HALF_BYTES << 3u) | 1u,
                         .width = MMGR_ENDIAN_24);
        at = 16ULL;
    }
    else if (codec == ENGINE_CODEC_BLOSC)
    {
        // one block, whose stream is raw and starts a byte past the table of the starts
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = file, .src = blosc, .bytes = EMBED_SIZEOF(blosc));
        const unsigned int words[4] = {CHECK_HALF_BYTES, CHECK_HALF_BYTES, CHECK_HALF_BYTES + 25u, 21u};
        for (unsigned int word = 0u; word < 4u; word += 1u)
        {
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[4u + (4u * word)], .val = words[word],
                             .width = MMGR_ENDIAN_32);
        }
        file[20] = 0u;
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[21], .val = CHECK_HALF_BYTES,
                         .width = MMGR_ENDIAN_32);
        at = 25ULL;
    }
    else
    {
        // a stored block of no byte comes first, and zlib writes one only where a program flushes its stream
        const int member = codec == ENGINE_CODEC_GZIP;
        at = member ? EMBED_SIZEOF(gzip) : EMBED_SIZEOF(zlib);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = file, .src = member ? gzip : zlib, .bytes = (embed_word)at);
        at += check_stored_begun(&file[at], 0u, 0u);
        at += check_stored_begun(&file[at], 1u, CHECK_HALF_BYTES);
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &file[at], .src = raw, .bytes = CHECK_HALF_BYTES);
    at += CHECK_HALF_BYTES;
    if (codec == ENGINE_CODEC_GZIP)
    {
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[at], .val = zip_crc32(raw, CHECK_HALF_BYTES),
                         .width = MMGR_ENDIAN_32);
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file[at + 4ULL], .val = CHECK_HALF_BYTES,
                         .width = MMGR_ENDIAN_32);
        at += 8ULL;
    }
    else if (codec == ENGINE_CODEC_ZLIB)
    {
        // the Adler-32 of the content ends the stream (RFC 1950, Section 8.2)
        unsigned int low = 1u;
        unsigned int high = 0u;
        for (unsigned int byte = 0u; byte < CHECK_HALF_BYTES; byte += 1u)
        {
            low = (low + raw[byte]) % 65521u;
            high = (high + low) % 65521u;
        }
        (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = &file[at], .val = (high << 16u) | low,
                         .width = MMGR_ENDIAN_32);
        at += 4ULL;
    }
    return at;
}

// the side of the store at `root`, whose one array is `array`: 1, or 0 where the scan refuses it
static int check_whole_side(const char *root, const ZarrShardArray *array, EngineSideBytes *side)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    const ZarrShardRequest request = {root, array, 1u, side, &error};
    return zarr_shard_side(&request) == 0L;
}

// A store of two whole chunks of `codec`, packed and written back: its image whole, and as two and four tiles
static int check_whole_codec(const char *root, EngineCodec codec, int n5, const unsigned char *image)
{
    static unsigned char s_file[CHECK_WHOLE_FILE + 12u];
    static const unsigned char head[12] = {
        0u, 0u, 0u, 2u, 0u, 0u, 0u, CHECK_RELEASE_COLUMNS, 0u, 0u, 0u, CHECK_RELEASE_ROWS / 2u};
    static const char *const names[2][2] = {{"r/c/0/0", "r/c/1/0"}, {"r/0/0", "r/0/1"}};
    const unsigned long long before = n5 ? EMBED_SIZEOF(head) : 0ULL;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_file, .src = head, .bytes = (embed_word)before);
    int ok = 1;
    for (unsigned int half = 0u; half < 2u; half += 1u)
    {
        const unsigned long long size = check_whole_file(codec, &image[half * CHECK_HALF_BYTES], &s_file[before]);
        ok = ok && check_file(root, names[n5 ? 1 : 0][half], s_file, before + size);
    }
    const ZarrLayout layout = check_whole_layout(codec, n5);
    for (unsigned int tiles = 1u; tiles <= 4u; tiles *= 2u)
    {
        ZarrShardArray array = {"r", &layout, 0ULL, -1, {0ULL}};
        array.tile[0] = (tiles > 1u) ? (CHECK_RELEASE_ROWS / tiles) : 0ULL;
        array.tile[1] = (tiles > 1u) ? CHECK_RELEASE_COLUMNS : 0ULL;
        EngineSideBytes side;
        ok = check_whole_side(root, &array, &side) && ok;
        const CheckFiles files = {root, &side, 0u, ~0ULL};
        ok = ok && (zarr_shard_files(&side) == 2ULL) && check_whole_written(&files, 2ULL, image, tiles);
        check_side_release(&side);
    }
    return ok;
}

// 1 where the writer refuses the side with `value` in word `word` of its first record, and takes it again after
static int check_word_refused(const CheckFiles *files, const unsigned char *image, unsigned long long word,
                              unsigned long long value)
{
    unsigned char *const at = &files->side->bytes[8ULL * word];
    const unsigned long long own = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_64);
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = at, .val = value, .width = MMGR_ENDIAN_64);
    const int refused = (own != value) && !check_whole_written(files, 2ULL, image, 1u);
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = at, .val = own, .width = MMGR_ENDIAN_64);
    return refused && check_whole_written(files, 2ULL, image, 1u);
}

// The words of the first record of `files`, a whole chunk's. The writer refuses each word that no whole chunk has
static void check_whole_words(const CheckFiles *files, const unsigned char *image)
{
    // a record has 9 words and 4 for each of its 2 axes, and a whole chunk's own 6 words follow at word 17
    const unsigned long long two = ZARR_SHARD_VERSION_WHOLE << ZARR_SHARD_VERSION_AT;
    check_line("whole", "its record with version 1 is refused",
               check_word_refused(files, image, 2ULL, ZARR_SHARD_VERSION << ZARR_SHARD_VERSION_AT));
    int kinds = 1;
    for (unsigned long long kind = 0ULL; kind <= 6ULL; kind += 1ULL)
    {
        kinds = kinds && ((kind == ZARR_SHARD_WHOLE) || check_word_refused(files, image, 0ULL, kind));
    }
    check_line("whole", "each other kind with version 2 is refused", kinds);
    check_line("whole", "a level, a checksum, a release and the bits of N5 are refused",
               check_word_refused(files, image, 1ULL, 3ULL) && check_word_refused(files, image, 2ULL, two | 1ULL) &&
                   check_word_refused(files, image, 2ULL, two | 2ULL) &&
                   check_word_refused(files, image, 2ULL, two | ZARR_SHARD_FLAG_N5) &&
                   check_word_refused(files, image, 2ULL, two | ZARR_SHARD_FLAG_N5_WHOLE));
    check_line("whole", "a number of another file and one past the files are refused",
               check_word_refused(files, image, 17ULL, 1ULL) && check_word_refused(files, image, 17ULL, 2ULL));
    int signum = 1;
    for (unsigned long long word = 18ULL; word < 22ULL; word += 1ULL)
    {
        signum = signum && check_word_refused(files, image, word, 7ULL);
    }
    check_line("whole", "each word of the signum is checked", signum);
    check_line("whole", "a kind to decode by that is not the file's is refused",
               check_word_refused(files, image, 22ULL, 0ULL) && check_word_refused(files, image, 22ULL, 1ULL) &&
                   check_word_refused(files, image, 22ULL, 3ULL) && check_word_refused(files, image, 22ULL, 4ULL) &&
                   check_word_refused(files, image, 22ULL, 5ULL) &&
                   check_word_refused(files, image, 22ULL, ZARR_SHARD_ZSTD | ZARR_SHARD_FLAG_N5) &&
                   check_word_refused(files, image, 22ULL, ZARR_SHARD_ZSTD | ZARR_SHARD_FLAG_N5_WHOLE));
}

// What the writer refuses of the store that check_whole_codec left at `root`. It refuses a record that no whole chunk
// has, and a count of files that is not the shard's. It also refuses a file that is not the record's
static void check_whole_refused(const char *root, unsigned char *image)
{
    const ZarrLayout layout = check_whole_layout(ENGINE_CODEC_ZSTD, 0);
    const ZarrShardArray array = {"r", &layout, 0ULL, -1, {0ULL}};
    EngineSideBytes side;
    const int sided = check_whole_side(root, &array, &side) && (zarr_shard_files(&side) == 2ULL);
    check_line("whole", "the scan of the store names two files", sided);
    if (!sided)
    {
        return;
    }
    CheckFiles files = {root, &side, 0u, ~0ULL};
    check_whole_words(&files, image);
    // the second record is the last of the side, and its end moves by a word
    const unsigned long long end = side.byte_start[2];
    side.byte_start[2] = end - 8ULL;
    int lengths = !check_whole_written(&files, 2ULL, image, 1u);
    side.byte_start[2] = end;
    // the first record takes the first word of the second one, which then starts a word late
    const unsigned long long middle = side.byte_start[1];
    side.byte_start[1] = middle + 8ULL;
    lengths = lengths && !check_whole_written(&files, 2ULL, image, 1u);
    side.byte_start[1] = middle;
    check_line("whole", "a record a word short and one a word long are refused", lengths);
    check_line("whole", "a shard with a file less or a file more is refused",
               !check_whole_written(&files, 0ULL, image, 1u) && !check_whole_written(&files, 1ULL, image, 1u) &&
                   !check_whole_written(&files, 3ULL, image, 1u));
    files.exchanged = 1u;
    const int exchanged = !check_whole_written(&files, 2ULL, image, 1u) && (s_sink.given[0] == 0u);
    files.exchanged = 0u;
    check_line("whole", "two files in each other's place are refused, and neither goes out", exchanged);
    int changed = 1;
    for (files.changed = 0ULL; files.changed < (CHECK_HALF_BYTES + 16ULL); files.changed += 61ULL)
    {
        changed = changed && !check_whole_written(&files, 2ULL, image, 1u) && (s_sink.given[0] == 0u);
    }
    files.changed = ~0ULL;
    check_line("whole", "a file with one bit changed is refused, and does not go out", changed);
    image[5] ^= 1u;
    const int other = !check_whole_written(&files, 2ULL, image, 1u) && (s_sink.given[0] == 0u);
    image[5] ^= 1u;
    check_line("whole", "an image that differs from its file by one bit is refused",
               other && check_whole_written(&files, 2ULL, image, 1u));
    // the elements that wait, the file and the content, each cell with its byte more
    const unsigned long long cells = (2ULL * (CHECK_HALF_BYTES + 1ULL)) + CHECK_HALF_BYTES + 16ULL + 1ULL;
    check_line("whole", "the writer's memory counts the elements, the file and the content",
               (zarr_shard_working(&side) == cells) && (zarr_shard_open_held(&side).bytes == 0ULL));
    check_side_release(&side);
}

// A store of two zstd chunks, one of 1.5.6 and one of 1.4.5. Neither release writes the chunk of the other. The second
// store has a chunk that does not decode
static void check_whole_mixed(const char *root, const unsigned char *image)
{
    static unsigned char s_file[CHECK_MEMBER_BYTES];
    ZarrLayout layout = check_whole_layout(ENGINE_CODEC_ZSTD, 0);
    layout.chain.zstd_level = 8;
    const ZarrShardArray array = {"r", &layout, 0ULL, -1, {0ULL}};
    static const unsigned int releases[2] = {ZSTD_LIBZSTD_RELEASE_156, ZSTD_LIBZSTD_RELEASE_145};
    int ok = 1;
    unsigned int alone = 0u;
    unsigned long long size = 0ULL;
    for (unsigned int half = 0u; half < 2u; half += 1u)
    {
        const unsigned char *const raw = &image[half * CHECK_HALF_BYTES];
        const ZstdLibzstdRequest encode = {raw,  CHECK_HALF_BYTES,           s_file, EMBED_SIZEOF(s_file), EMBED_NULL,
                                           0ULL, {8, 0u, releases[half], 0u}};
        const long long written = zstd_libzstd_encode(&encode);
        ok = ok && (written > 0LL);
        size = ok ? (unsigned long long)written : 0ULL;
        ok = ok && check_file(root, (half == 0u) ? "r/c/0/0" : "r/c/1/0", s_file, size);
        // the frame is of its own release alone where the other one does not write it
        const ZstdLibzstdRequest against = {
            raw, CHECK_HALF_BYTES, EMBED_NULL, 0ULL, s_file, size, {8, 0u, releases[1u - half], 0u}};
        alone += (zstd_libzstd_encode(&against) != written) ? 1u : 0u;
    }
    EngineSideBytes side;
    ok = check_whole_side(root, &array, &side) && ok;
    const CheckFiles files = {root, &side, 0u, ~0ULL};
    check_line("whole", "two releases in one array each write their own chunk, and no file goes whole",
               ok && (alone == 2u) && (zarr_shard_files(&side) == 0ULL) &&
                   check_whole_written(&files, 0ULL, image, 1u));
    check_side_release(&side);
    ok = ok && check_file(root, "r/c/1/0", s_file, size - 1ULL);
    check_line("whole", "a chunk that does not decode stops the scan", ok && !check_whole_side(root, &array, &side));
    check_side_release(&side);
}

// Big-endian elements of 2 bytes, 3 columns in chunks of 2. The second chunk has its last column past the array, and
// `past` is what its file holds there. 1 where the store comes back with `whole` files
static int check_whole_past(const char *root, unsigned int past, unsigned long long whole)
{
    ZarrLayout layout = check_whole_layout(ENGINE_CODEC_RAW, 0);
    layout.extent.sizes[0] = 2ULL;
    layout.extent.sizes[1] = 3ULL;
    layout.extent.element_bytes = 2u;
    layout.chunk[0] = 2ULL;
    layout.chunk[1] = 2ULL;
    layout.big_endian = 1u;
    layout.fill[0] = 0x34u;
    layout.fill[1] = 0x12u;
    const ZarrShardArray array = {"r", &layout, 0ULL, -1, {0ULL}};
    // the elements are 1 to 6 on 2 rows, and the file has the high byte of each first
    const unsigned char first[8] = {0u, 1u, 0u, 2u, 0u, 4u, 0u, 5u};
    const unsigned char second[8] = {0u,    3u,   (unsigned char)(past >> 8u), (unsigned char)(past & 0xFFu), 0u, 6u,
                                     0x12u, 0x34u};
    const unsigned char image[12] = {1u, 0u, 2u, 0u, 3u, 0u, 4u, 0u, 5u, 0u, 6u, 0u};
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    int ok = check_file(root, "r/c/0/0", first, EMBED_SIZEOF(first)) &&
             check_file(root, "r/c/0/1", second, EMBED_SIZEOF(second)) && check_whole_side(root, &array, &side) &&
             (zarr_shard_files(&side) == whole);
    CheckFiles files = {root, &side, 0u, ~0ULL};
    const ZarrShardFiles given = {check_fetched, &files, whole};
    ZarrShardWriter writer;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &writer, .bytes = EMBED_SIZEOF(writer), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_sink, .bytes = EMBED_SIZEOF(s_sink), .val = 0);
    ok = ok && (zarr_shard_begun(&writer, &side, check_sunk, EMBED_NULL, &given, &error) == 0L) &&
         (zarr_shard_image(&writer, image, EMBED_SIZEOF(image), &error) == 0L) &&
         (zarr_shard_ended(&writer, &error) == 16LL) && check_given(root, &side);
    zarr_shard_released(&writer);
    check_side_release(&side);
    return ok;
}

// The chunks that no coder here writes again. Each goes into the shard as its file is, and comes back from there
static void check_whole(const char *folder)
{
    static const EngineCodec codecs[4] = {ENGINE_CODEC_ZSTD, ENGINE_CODEC_BLOSC, ENGINE_CODEC_ZLIB, ENGINE_CODEC_GZIP};
    static const char *const names[4] = {"zstd", "blosc", "zlib", "gzip"};
    static unsigned char s_image[CHECK_RELEASE_BYTES];
    unsigned int seed = 5u;
    for (unsigned int at = 0u; at < CHECK_RELEASE_BYTES; at += 1u)
    {
        seed = (seed * 1103515245u) + 12345u;
        const unsigned int back = 23u + ((at / 89u) * 7u);
        const int again = (at > back) && (((seed >> 16u) % 7u) != 0u);
        s_image[at] = again ? s_image[at - back] : (unsigned char)('a' + ((seed >> 20u) % 11u));
    }
    char stores[CHECK_PATH];
    char root[CHECK_PATH];
    check_path(stores, folder, "whole");
    for (unsigned int codec = 0u; codec < 4u; codec += 1u)
    {
        check_path(root, stores, names[codec]);
        check_line(names[codec], "a chunk that the coder does not write comes back from its file, whole and from tiles",
                   check_whole_codec(root, codecs[codec], 0, s_image));
        check_path(root, stores, "n5");
        check_line(names[codec], "the same chunk as an N5 block comes back with its header",
                   check_whole_codec(root, codecs[codec], 1, s_image));
    }
    check_path(root, stores, "zstd");
    check_whole_refused(root, s_image);
    check_path(root, stores, "mixed");
    check_whole_mixed(root, s_image);
    check_path(root, stores, "past");
    check_line("whole", "a chunk with the fill value past the array comes from its elements",
               check_whole_past(root, 0x1234u, 0ULL));
    check_line("whole", "one with another value there comes back from its file", check_whole_past(root, 0x3412u, 1ULL));
}

// The stores that each release of libzstd writes, at a level of each search
static void check_releases(const char *root, const char *n5_root)
{
    static const char *const names[ZSTD_LIBZSTD_RELEASES] = {"1.5.6", "1.5.7", "1.5.5", "1.5.4", "1.5.2", "1.4.5"};
    static const int levels[6] = {1, 3, 5, 8, 13, 17};
    static unsigned char s_image[CHECK_RELEASE_BYTES];
    unsigned int seed = 11u;
    for (unsigned int at = 0u; at < CHECK_RELEASE_BYTES; at += 1u)
    {
        // runs that come again at uneven distances, with a changed byte here and there
        seed = (seed * 1103515245u) + 12345u;
        const unsigned int back = 17u + ((at / 97u) * 13u);
        const int again = (at > back) && (((seed >> 16u) % 9u) != 0u);
        s_image[at] = again ? s_image[at - back] : (unsigned char)('a' + ((seed >> 20u) % 12u));
    }
    for (unsigned int release = 0u; release < ZSTD_LIBZSTD_RELEASES; release += 1u)
    {
        unsigned int apart = 0u;
        int ok = 1;
        int tiled = 1;
        int blocks = 1;
        for (unsigned int each = 0u; each < 12u; each += 1u)
        {
            ok = check_release(root, s_image, levels[each / 2u], each % 2u, release, 0, 1u, &apart) && ok;
            unsigned int again = 0u;
            tiled = check_release(root, s_image, levels[each / 2u], each % 2u, release, 0, 2u, &again) && tiled;
            blocks = check_release(n5_root, s_image, levels[each / 2u], each % 2u, release, 1, 1u, &again) && blocks;
            blocks = check_release(n5_root, s_image, levels[each / 2u], each % 2u, release, 1, 2u, &again) && blocks;
        }
        check_line(names[release], "a store that this release of libzstd wrote comes back", ok);
        check_line(names[release], "the same store comes back from two tiles", tiled);
        check_line(names[release], "an N5 block of it comes back with its header, whole and from two tiles", blocks);
        check_line(names[release], "the first release alone writes no frame of its own",
                   (apart == 0u) == (release == ZSTD_LIBZSTD_RELEASE_156));
    }
}

// One record of the sparse checks: a raw chunk of zeros, a byte an element, of one array with a c axis and two others
typedef struct
{
    unsigned long long image;
    unsigned long long size[3];
    unsigned long long chunk[3];
    unsigned long long start[3];
    unsigned long long tile[3];
} CheckChunk;

#define CHECK_SPARSE_MOST 6u
static unsigned long long s_sparse_at[CHECK_SPARSE_MOST];
static unsigned long long s_sparse_stored[CHECK_SPARSE_MOST];
static unsigned long long s_sparse_start[CHECK_SPARSE_MOST + 1u];
static unsigned long long s_sparse_name[CHECK_SPARSE_MOST + 1u];
static unsigned long long s_sparse_crc[CHECK_SPARSE_MOST];
static unsigned long long s_sparse_count[CHECK_SPARSE_MOST];
static unsigned char s_sparse_bytes[CHECK_SPARSE_MOST * CHECK_GRID_WORDS * 8u];
static char s_sparse_names[1];
static const unsigned char s_sparse_zeros[64];

// the side of the `count` chunks of `chunks`
static EngineSideBytes check_sparse_side(const CheckChunk *chunks, unsigned int count)
{
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    side.leaves = count;
    side.pixel_at = s_sparse_at;
    side.pixel_stored = s_sparse_stored;
    side.byte_start = s_sparse_start;
    side.bytes = s_sparse_bytes;
    side.name_start = s_sparse_name;
    side.names = s_sparse_names;
    side.member_crc = s_sparse_crc;
    side.member_bytes = s_sparse_count;
    for (unsigned int member = 0u; member < count; member += 1u)
    {
        const CheckChunk *const one = &chunks[member];
        unsigned long long words[CHECK_GRID_WORDS] = {
            ZARR_SHARD_RAW, 0ULL, (ZARR_SHARD_VERSION << ZARR_SHARD_VERSION_AT), 0ULL, one->image, 1ULL, 0ULL,
            3ULL,           0ULL};
        unsigned long long elements = 1ULL;
        for (unsigned int axis = 0u; axis < 3u; axis += 1u)
        {
            words[9u + (4u * axis)] = one->size[axis];
            words[10u + (4u * axis)] = one->chunk[axis];
            words[11u + (4u * axis)] = one->start[axis];
            words[12u + (4u * axis)] = one->tile[axis];
            elements *= one->chunk[axis];
        }
        for (unsigned int byte = 0u; byte < (CHECK_GRID_WORDS * 8u); byte += 1u)
        {
            s_sparse_bytes[(member * CHECK_GRID_WORDS * 8u) + byte] =
                (unsigned char)((words[byte / 8u] >> (8u * (byte % 8u))) & 0xFFULL);
        }
        s_sparse_stored[member] = elements;
        s_sparse_count[member] = elements;
        s_sparse_crc[member] = zip_crc32(s_sparse_zeros, elements);
        s_sparse_start[member + 1u] = (member + 1ULL) * CHECK_GRID_WORDS * 8ULL;
    }
    return side;
}

// 1 where the writer's next tile has its first places at `y` and `x` and `count` elements, and goes
static int check_sparse_tile(ZarrShardWriter *writer, unsigned long long y, unsigned long long x,
                             unsigned long long count, EngineError *error)
{
    unsigned long long low[ENGINE_ARRAY_RANK];
    unsigned long long high[ENGINE_ARRAY_RANK];
    int ok = zarr_shard_tiles(writer) != 0ULL;
    zarr_shard_tile_box(writer, 0ULL, low, high);
    ok = ok && (low[1] == y) && (low[2] == x) && (((high[1] - low[1]) * (high[2] - low[2])) == count);
    return ok && (zarr_shard_tile(writer, s_sparse_zeros, count, error) == 0L);
}

// Stores whose arrays claim more places than a word counts. Their chunks alone give the crystals
static void check_sparse(void)
{
#define CHECK_FAR (~0ULL)
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    ZarrShardWriter writer;
    // the last chunk on each axis starts 3 places before the end, and its chunk of 4 passes the largest word
    static const CheckChunk far[3] = {
        {0ULL, {1ULL, CHECK_FAR, CHECK_FAR}, {1ULL, 4ULL, 4ULL}, {0ULL, CHECK_FAR - 3ULL, 0ULL}, {0ULL, 2ULL, 4ULL}},
        {0ULL, {1ULL, CHECK_FAR, CHECK_FAR}, {1ULL, 4ULL, 4ULL}, {0ULL, 0ULL, CHECK_FAR - 3ULL}, {0ULL, 2ULL, 4ULL}},
        {0ULL, {1ULL, CHECK_FAR, CHECK_FAR}, {1ULL, 4ULL, 4ULL}, {0ULL, 0ULL, 0ULL}, {0ULL, 2ULL, 4ULL}}};
    EngineSideBytes side = check_sparse_side(far, 3u);
    int ok = (zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
             (zarr_shard_crystals(&writer) == 6ULL) && (zarr_shard_tiles(&writer) == 6ULL);
    ok = ok && check_sparse_tile(&writer, 0ULL, 0ULL, 8ULL, &error) &&
         check_sparse_tile(&writer, 0ULL, CHECK_FAR - 3ULL, 6ULL, &error) &&
         check_sparse_tile(&writer, 2ULL, 0ULL, 8ULL, &error) &&
         check_sparse_tile(&writer, 2ULL, CHECK_FAR - 3ULL, 6ULL, &error) &&
         check_sparse_tile(&writer, CHECK_FAR - 3ULL, 0ULL, 8ULL, &error) &&
         check_sparse_tile(&writer, CHECK_FAR - 1ULL, 0ULL, 4ULL, &error);
    check_line("sparse", "three chunks at the ends of axes with 2^64 - 1 places take six tiles", ok);
    check_line("sparse", "past the last tile the writer has no tile, and its end is whole",
               ok && (zarr_shard_tiles(&writer) == 0ULL) && (zarr_shard_tiles_open(&writer) == 0ULL) &&
                   (zarr_shard_tile(&writer, s_sparse_zeros, 0ULL, &error) != 0L) &&
                   (zarr_shard_ended(&writer, &error) == 48LL));
    zarr_shard_released(&writer);

    // two channels of the most that a c axis claims have a chunk, one of them in tiles
    static const CheckChunk channels[2] = {
        {CHECK_FAR - 1ULL,
         {CHECK_FAR, 4ULL, 4ULL},
         {1ULL, 4ULL, 4ULL},
         {CHECK_FAR - 1ULL, 0ULL, 0ULL},
         {0ULL, 0ULL, 0ULL}},
        {5ULL, {CHECK_FAR, 4ULL, 4ULL}, {1ULL, 4ULL, 4ULL}, {5ULL, 0ULL, 0ULL}, {0ULL, 2ULL, 4ULL}}};
    side = check_sparse_side(channels, 2u);
    ok = (zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
         (zarr_shard_crystals(&writer) == 3ULL) && (writer.image == 5ULL) && (zarr_shard_tiles(&writer) == 2ULL) &&
         check_sparse_tile(&writer, 0ULL, 0ULL, 8ULL, &error) && check_sparse_tile(&writer, 2ULL, 0ULL, 8ULL, &error) &&
         (writer.image == (CHECK_FAR - 1ULL)) && (zarr_shard_tiles(&writer) == 0ULL) &&
         (zarr_shard_image(&writer, s_sparse_zeros, 16ULL, &error) == 0L);
    check_line("sparse", "two channels with a chunk go, and the claimed channels between them take no step", ok);
    check_line("sparse", "an image past the last gives an error",
               ok && (zarr_shard_image(&writer, s_sparse_zeros, 16ULL, &error) != 0L) &&
                   (zarr_shard_ended(&writer, &error) == 32LL));
    zarr_shard_released(&writer);

    // the record of each other version, the one before the first among them, and then the writer's own again
    int refused = 1;
    for (unsigned long long version = 0ULL; version < 0x10000ULL; version += (version < 4ULL) ? 1ULL : 0xFFFBULL)
    {
        side = check_sparse_side(&far[2], 1u);
        s_sparse_bytes[18] = (unsigned char)(version & 0xFFULL);
        s_sparse_bytes[19] = (unsigned char)(version >> 8u);
        const int begun = zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L;
        refused = refused && (begun == (version == ZARR_SHARD_VERSION));
        zarr_shard_released(&writer);
    }
    check_line("version", "a writer takes the records of its own version alone", refused);

    // two records of one image that name tiles of two sizes
    CheckChunk mixed[2] = {far[1], far[2]};
    mixed[0].tile[1] = 4ULL;
    side = check_sparse_side(mixed, 2u);
    ok = zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L;
    unsigned long long low[ENGINE_ARRAY_RANK];
    unsigned long long high[ENGINE_ARRAY_RANK];
    int gone = ok && (zarr_shard_tiles(&writer) != 0ULL);
    for (unsigned int step = 0u; gone && (step < 8u); step += 1u)
    {
        zarr_shard_tile_box(&writer, 0ULL, low, high);
        gone = zarr_shard_tile(&writer, s_sparse_zeros, (high[1] - low[1]) * (high[2] - low[2]), &error) == 0L;
    }
    check_line("sparse", "records of one image with tiles of two sizes give an error", ok && !gone);
    zarr_shard_released(&writer);

    // a store whose files hold no chunk
    s_sparse_stored[0] = 0ULL;
    side.leaves = 1ULL;
    s_sparse_count[0] = s_sparse_start[1];
    s_sparse_crc[0] = zip_crc32(s_sparse_bytes, s_sparse_start[1]);
    ok = (zarr_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &error) == 0L) &&
         (zarr_shard_crystals(&writer) == 0ULL) && (zarr_shard_tiles(&writer) == 0ULL) &&
         (zarr_shard_ended(&writer, &error) == (long long)s_sparse_start[1]);
    check_line("sparse", "a store with no chunk has no crystal, and its files go", ok);
    zarr_shard_released(&writer);
}

int program_main(int count, char **words)
{
    if (count != 2)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "usage: zarr_shard_check <folder>\n");
        platform_line_out_ended();
        return 2;
    }
    char root[CHECK_PATH];
    check_path(root, words[1], "store");
    check_layouts();
    check_line("store", "the store is written", check_store(root));
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    const ZarrShardRequest request = {root, s_arrays, 2u, &side, &error};
    const long filled = zarr_shard_side(&request);
    check_line("side", "the construction set fills", filled == 0L);
    check_line("side", "each of the 16 files is a member", side.leaves == 16ULL);
    check_line("side", "the members go in the order of their names' bytes", check_sorted(&side));
    unsigned long long chunks = 0ULL;
    unsigned long long total = 0ULL;
    for (unsigned long long member = 0ULL; member < side.leaves; member += 1ULL)
    {
        chunks += (side.pixel_stored[member] != 0ULL) ? 1ULL : 0ULL;
        total += side.member_bytes[member];
    }
    check_line("side", "the 10 chunks of a and b take records", chunks == 10ULL);
    const unsigned long long past = check_member(&side, "a/c/9/9/9");
    const unsigned long long rank = check_member(&side, "a/c/7/0");
    const unsigned long long notes = check_member(&side, "notes.txt");
    check_line("side", "a name past the grid, one of the wrong rank and a text go whole",
               (past < side.leaves) && (rank < side.leaves) && (notes < side.leaves) &&
                   (side.pixel_stored[past] == 0ULL) && (side.pixel_stored[rank] == 0ULL) &&
                   (side.pixel_stored[notes] == 0ULL) &&
                   ((side.byte_start[notes + 1ULL] - side.byte_start[notes]) == side.member_bytes[notes]));
    const unsigned long long edge = check_member(&side, "a/c/1/1/1");
    check_line("side", "a's edge chunk counts its whole chunk of 12 elements",
               (edge < side.leaves) && (side.pixel_stored[edge] == 12ULL));

    const long long written = check_written(&side, 3u, 99u, 99u);
    check_line("writer", "the three images write every member back, the bytes of all files",
               written == (long long)total);
    check_line("writer", "each member comes once, as its file holds it", check_given(root, &side));
    check_line("writer", "a changed sample gives an error", check_written(&side, 3u, 1u, 99u) < 0LL);
    check_line("writer", "a stop before the last image gives an error", check_written(&side, 2u, 99u, 99u) < 0LL);
    check_line("writer", "an image a byte short gives an error", check_written(&side, 3u, 99u, 0u) < 0LL);
    // a record whose rank names more axes than its bytes hold no longer reads
    const unsigned long long record = side.byte_start[edge];
    side.bytes[record + 56u] ^= 1u;
    check_line("writer", "a damaged record gives an error", check_written(&side, 3u, 99u, 99u) < 0LL);
    side.bytes[record + 56u] ^= 1u;
    check_line("writer", "the record mended writes the store again",
               check_written(&side, 3u, 99u, 99u) == (long long)total);
    check_side_release(&side);

    // a chunk over both channels is not the image of one crystal, and the side refuses the store
    s_layout_a.chunk[0] = 2ULL;
    EngineSideBytes wide;
    const ZarrShardRequest over = {root, s_arrays, 2u, &wide, &error};
    check_line("side", "a chunk over two channels gives an error", zarr_shard_side(&over) != 0L);
    check_side_release(&wide);
    check_open();
    char n5[CHECK_PATH];
    check_path(n5, words[1], "n5");
    check_n5(n5);
    char releases[CHECK_PATH];
    check_path(releases, words[1], "releases");
    char n5_releases[CHECK_PATH];
    check_path(n5_releases, words[1], "n5_releases");
    check_releases(releases, n5_releases);
    check_whole(words[1]);
    check_grids();
    check_sparse();

    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  zarr_shard_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
