// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// zarr_read_check.c: the reader of a zarr store (zarr_read.c) on stores of raw chunks that the check holds in memory.
//
// Each sample of a store is the sum of its places by a weight for each axis. Thus the check computes each sample that a
// read must give. The reads take the whole array, a range of its rows, and a box. The layouts are v2 and a sharded v3,
// with chunks past the edge and with a chunk that is absent.
//
// A store can claim sizes whose product passes 2^64. A read of every row of it is an error, and it writes no byte.
// A box of the same store reads. The same holds for a chunk and for a shard whose claimed shape passes 2^64.
//
//     utils/test/includes/formats/zarr/zarr_read_check.sh
#include "cellularum_laboro/cellularum_laboro.h"
#include "endian/endian.h"
#include "formats/zarr/zarr.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

static unsigned int s_passed;
static unsigned int s_failed;

static void check_line(const char *what, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    if (!passed)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "  FAIL  ");
        mmgr_line_put(out, what);
        mmgr_line_ch(out, '\n');
        platform_line_out_ended();
    }
}

// a file of the store
typedef struct
{
    const char *path;
    unsigned char bytes[256];
    unsigned long long count;
} CheckFile;

#define CHECK_FILES 16u

static CheckFile s_files[CHECK_FILES];
static unsigned int s_file_count;

static const CheckFile *check_found(const char *path)
{
    for (unsigned int at = 0u; at < s_file_count; at += 1u)
    {
        if (EMBED_CALL(cellul.eq, CatenaFinitaCfg, .src = s_files[at].path, .cap = PLATFORM_TEXT_TO_TERMINATOR,
                       .other = path, .ci = EMBED_FALSE))
        {
            return &s_files[at];
        }
    }
    return EMBED_NULL;
}

static long long check_size(const char *path)
{
    const CheckFile *const file = check_found(path);
    return (file != EMBED_NULL) ? (long long)file->count : -1LL;
}

static long long check_read(const EngineFileRange *range)
{
    const CheckFile *const file = check_found(range->path);
    if ((file == EMBED_NULL) || (range->offset > file->count) || (range->bytes > (file->count - range->offset)))
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = range->out, .src = file->bytes + range->offset,
               .bytes = (embed_word)range->bytes);
    return (long long)range->bytes;
}

static const EngineIngestTools s_tools = {.read = check_read, .size = check_size};

#define CHECK_OUT 512u
#define CHECK_MARK 0xA5u

// the room of a read, with bytes past it that no read may write
static unsigned char s_out[CHECK_OUT + 64u];

static long long check_ran(const ZarrLayout *layout, unsigned long long first, unsigned long long end,
                           const unsigned long long *low, const unsigned long long *high, unsigned long long room)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_out, .bytes = EMBED_SIZEOF(s_out), .val = CHECK_MARK);
    const ZarrReadRequest request = {"store", layout, &s_tools, first, end, s_out, room, low, high};
    return zarr_read(&request);
}

// 1 where every byte of the room from `from` on is as it was before the read
static int check_untouched(unsigned long long from)
{
    int same = 1;
    for (unsigned long long at = from; same && (at < EMBED_SIZEOF(s_out)); at += 1ULL)
    {
        same = s_out[at] == CHECK_MARK;
    }
    return same;
}

static unsigned int check_sample(unsigned long long y, unsigned long long x)
{
    return (unsigned int)((y * 10ULL) + x);
}

// the uint16 samples of the box, in the array's order. The chunk at 1.1 is absent, and its samples are `fill`
static int check_box(unsigned long long y0, unsigned long long y1, unsigned long long x0, unsigned long long x1,
                     unsigned int fill)
{
    int same = 1;
    unsigned long long at = 0ULL;
    for (unsigned long long y = y0; y < y1; y += 1ULL)
    {
        for (unsigned long long x = x0; x < x1; x += 1ULL)
        {
            const int gone = (y >= 2ULL) && (y < 4ULL) && (x >= 3ULL);
            const unsigned int expected = gone ? fill : check_sample(y, x);
            same = same && (((unsigned int)s_out[at] | ((unsigned int)s_out[at + 1ULL] << 8u)) == expected);
            at += 2ULL;
        }
    }
    return same && check_untouched(at);
}

static void check_chunk(CheckFile *file, unsigned long long y0, unsigned long long x0)
{
    for (unsigned long long y = 0ULL; y < 2ULL; y += 1ULL)
    {
        for (unsigned long long x = 0ULL; x < 3ULL; x += 1ULL)
        {
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file->bytes[file->count],
                             .val = check_sample(y0 + y, x0 + x), .width = MMGR_ENDIAN_16);
            file->count += 2ULL;
        }
    }
}

// uint16 on y x, 5 x 5, in chunks of 2 x 3. The chunk at 1.1 is absent, and its samples are the fill value 7
static ZarrLayout check_layout(void)
{
    ZarrLayout layout;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &layout, .bytes = EMBED_SIZEOF(layout), .val = 0);
    layout.format = ZARR_FORMAT_V2;
    layout.extent.rank = 2u;
    layout.extent.sizes[0] = 5ULL;
    layout.extent.sizes[1] = 5ULL;
    layout.extent.element_bytes = 2u;
    layout.chunk[0] = 2ULL;
    layout.chunk[1] = 3ULL;
    layout.separator = '.';
    layout.order[1] = 1u;
    layout.fill[0] = 7u;
    return layout;
}

static void check_reads(const ZarrLayout *layout)
{
    check_line("the whole array reads", (check_ran(layout, 0ULL, 5ULL, EMBED_NULL, EMBED_NULL, 50ULL) == 50LL) &&
                                            check_box(0ULL, 5ULL, 0ULL, 5ULL, 7u));
    check_line("rows 1 to 4 read", (check_ran(layout, 1ULL, 4ULL, EMBED_NULL, EMBED_NULL, 50ULL) == 30LL) &&
                                       check_box(1ULL, 4ULL, 0ULL, 5ULL, 7u));
    static const unsigned long long s_low[2] = {1ULL, 2ULL};
    static const unsigned long long s_high[2] = {5ULL, 4ULL};
    check_line("a box reads",
               (check_ran(layout, 0ULL, 0ULL, s_low, s_high, 16ULL) == 16LL) && check_box(1ULL, 5ULL, 2ULL, 4ULL, 7u));
    check_line("a room too small is an error, and no byte is written",
               (check_ran(layout, 0ULL, 5ULL, EMBED_NULL, EMBED_NULL, 49ULL) == ZARR_ERROR) && check_untouched(0ULL));
    check_line("rows past the last are an error",
               check_ran(layout, 0ULL, 6ULL, EMBED_NULL, EMBED_NULL, 512ULL) == ZARR_ERROR);
    check_line("no row is an error", check_ran(layout, 2ULL, 2ULL, EMBED_NULL, EMBED_NULL, 512ULL) == ZARR_ERROR);
}

static void check_plain(void)
{
    static const char *const s_paths[8] = {"store/0.0", "store/0.1", "store/1.0", "store/2.0", "store/2.1"};
    static const unsigned long long s_places[5][2] = {
        {0ULL, 0ULL}, {0ULL, 3ULL}, {2ULL, 0ULL}, {4ULL, 0ULL}, {4ULL, 3ULL}};
    s_file_count = 5u;
    for (unsigned int at = 0u; at < 5u; at += 1u)
    {
        s_files[at].path = s_paths[at];
        s_files[at].count = 0ULL;
        check_chunk(&s_files[at], s_places[at][0], s_places[at][1]);
    }
    const ZarrLayout layout = check_layout();
    check_reads(&layout);
    s_files[4].count -= 1ULL;
    check_line("a chunk cut short is an error",
               check_ran(&layout, 0ULL, 5ULL, EMBED_NULL, EMBED_NULL, 50ULL) == ZARR_ERROR);
    s_files[4].count += 1ULL;
}

// The same samples in shards of 4 x 6, with 2 x 2 chunks in each, and the index of a shard at its end
static void check_sharded(void)
{
    static const char *const s_paths[2] = {"store/c/0/0", "store/c/1/0"};
    s_file_count = 2u;
    for (unsigned int shard = 0u; shard < 2u; shard += 1u)
    {
        CheckFile *const file = &s_files[shard];
        file->path = s_paths[shard];
        file->count = 0ULL;
        unsigned long long index[8];
        for (unsigned int inner = 0u; inner < 4u; inner += 1u)
        {
            const unsigned long long y = (shard * 4ULL) + ((inner / 2u) * 2ULL);
            const unsigned long long x = (inner % 2u) * 3ULL;
            const int gone = ((shard == 0u) && (inner == 3u)) || ((shard == 1u) && (inner >= 2u));
            index[2u * inner] = gone ? ~0ULL : file->count;
            index[(2u * inner) + 1u] = gone ? ~0ULL : 12ULL;
            if (!gone)
            {
                check_chunk(file, y, x);
            }
        }
        for (unsigned int word = 0u; word < 8u; word += 1u)
        {
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = &file->bytes[file->count], .val = index[word],
                             .width = MMGR_ENDIAN_64);
            file->count += 8ULL;
        }
    }
    ZarrLayout layout = check_layout();
    layout.format = ZARR_FORMAT_V3;
    layout.separator = '/';
    layout.prefixed = 1u;
    layout.sharded = 1u;
    layout.inner[0] = 2ULL;
    layout.inner[1] = 3ULL;
    layout.chunk[0] = 4ULL;
    layout.chunk[1] = 6ULL;
    check_reads(&layout);
    // 2^61 entries of 16 bytes: the bytes of the index wrap to 0, which every file holds
    layout.chunk[0] = 2ULL << 31u;
    layout.chunk[1] = 3ULL << 30u;
    check_line("a shard that claims more entries than its file holds is an error",
               check_ran(&layout, 0ULL, 5ULL, EMBED_NULL, EMBED_NULL, 50ULL) == ZARR_ERROR);
}

static void check_claims(void)
{
    s_file_count = 1u;
    s_files[0].path = "store/0.0";
    s_files[0].count = 0ULL;
    check_chunk(&s_files[0], 0ULL, 0ULL);
    ZarrLayout layout = check_layout();
    // 2^31 x 2^32 samples of 2 bytes: the product of the sizes wraps to 0
    layout.extent.sizes[0] = 1ULL << 31u;
    layout.extent.sizes[1] = 1ULL << 32u;
    check_line("a store of 2^64 bytes does not read whole, and no byte is written",
               (check_ran(&layout, 0ULL, 1ULL << 31u, EMBED_NULL, EMBED_NULL, CHECK_OUT) == ZARR_ERROR) &&
                   check_untouched(0ULL));
    static const unsigned long long s_low[2] = {0ULL, 0ULL};
    static const unsigned long long s_high[2] = {2ULL, 3ULL};
    check_line("a box of the same store reads",
               (check_ran(&layout, 0ULL, 0ULL, s_low, s_high, 12ULL) == 12LL) && check_box(0ULL, 2ULL, 0ULL, 3ULL, 7u));
    layout.extent.sizes[0] = ~0ULL;
    static const unsigned long long s_far_low[2] = {~0ULL - 2ULL, 0ULL};
    static const unsigned long long s_far_high[2] = {~0ULL, 3ULL};
    check_line("an axis whose last chunk ends past 2^64 is an error",
               (check_ran(&layout, 0ULL, 0ULL, s_far_low, s_far_high, CHECK_OUT) == ZARR_ERROR) &&
                   check_untouched(0ULL));
    layout = check_layout();
    layout.chunk[0] = 1ULL << 31u;
    layout.chunk[1] = 1ULL << 32u;
    check_line("a chunk that claims 2^64 bytes is an error",
               (check_ran(&layout, 0ULL, 5ULL, EMBED_NULL, EMBED_NULL, 50ULL) == ZARR_ERROR) && check_untouched(0ULL));
}

int program_main(int count, char **words)
{
    (void)count;
    (void)words;
    check_plain();
    check_sharded();
    check_claims();
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  zarr_read_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
