// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// tiff_samples_check.c: a TIFF of more than one sample in a pixel reads with a c axis, and comes back byte for byte
// (tiff_read.c, tiff_bridge.c).
//
// The cases cover PlanarConfiguration 1, where a chunk holds the samples of each pixel side by side. They also cover
// PlanarConfiguration 2, where each sample has its own chunks. They cover strips, tiles with edge tiles, both byte
// orders, samples of 8 and 16 bits, and Predictor 2. Their chunks take no compression, Deflate as zlib 1.3.1 writes
// it, or PackBits. A read of part of the c axis gives those planes alone. A changed sample gives another file.
//
// The reader refuses YCbCr samples that YCbCrSubSampling thins. It also refuses BitsPerSample values that differ
// between the samples.
//
//     utils/test/includes/formats/tiff/tiff_samples_check.sh
#include "codecs/deflate/deflate.h"
#include "codecs/inflate/inflate.h"
#include "codecs/zip/zip.h"
#include "formats/tiff/tiff.h"
#include "platform/platform.h"
#include "memoria_operor/memoria_operor.h"

#define CHECK_FILE_BYTES 65536u
#define CHECK_CHUNKS_MAX 64u
// a tile of 8 by 8 of 4 samples of 2 bytes is 512 bytes, and a stream of them can grow past that
#define CHECK_CHUNK_BYTES 2048u
#define CHECK_ARRAY_BYTES 8192u
#define CHECK_WIDTH 21u
#define CHECK_HEIGHT 13u
#define CHECK_STRIP_ROWS 3u
// the values of one row of a chunk: 21 pixels of 4 samples at most
#define CHECK_ROW_VALUES 96u

typedef struct
{
    const char *name;
    unsigned int big_endian;
    unsigned int bits;
    unsigned int samples;
    unsigned int planar;
    unsigned int compression;
    unsigned int predictor;
    // a tile's side, or 0 for strips of CHECK_STRIP_ROWS rows
    unsigned int tile;
    unsigned int photometric;
    // 1: the last sample has another BitsPerSample. 2: YCbCr with no YCbCrSubSampling. The reader then refuses the file
    unsigned int refused;
} CheckCase;

static const CheckCase s_cases[] = {
    {"rgb8_strips", 0u, 8u, 3u, 1u, 1u, 1u, 0u, 2u, 0u},
    {"rgb8_tiles_be", 1u, 8u, 3u, 1u, 1u, 1u, 8u, 2u, 0u},
    {"rgb16_strips_be", 1u, 16u, 3u, 1u, 1u, 1u, 0u, 2u, 0u},
    {"rgb16_predictor2_be", 1u, 16u, 3u, 1u, 1u, 2u, 0u, 2u, 0u},
    {"rgb8_predictor2_deflate", 0u, 8u, 3u, 1u, 8u, 2u, 0u, 2u, 0u},
    {"rgb16_tiles_deflate", 0u, 16u, 3u, 1u, 8u, 1u, 8u, 2u, 0u},
    {"rgb8_packbits", 0u, 8u, 3u, 1u, 32773u, 1u, 0u, 2u, 0u},
    {"cmyk8_tiles_packbits_be", 1u, 8u, 4u, 1u, 32773u, 1u, 8u, 5u, 0u},
    {"rgb8_planar_strips", 0u, 8u, 3u, 2u, 1u, 1u, 0u, 2u, 0u},
    {"rgb16_planar_tiles_be", 1u, 16u, 3u, 2u, 1u, 1u, 8u, 2u, 0u},
    {"rgb16_planar_predictor2_deflate", 0u, 16u, 3u, 2u, 8u, 2u, 0u, 2u, 0u},
    {"cmyk8_planar_packbits", 0u, 8u, 4u, 2u, 32773u, 1u, 0u, 5u, 0u},
    {"bits_differ", 0u, 8u, 3u, 1u, 1u, 1u, 0u, 2u, 1u},
    {"ycbcr_thinned", 0u, 8u, 3u, 1u, 1u, 1u, 0u, 6u, 2u},
};

typedef struct
{
    unsigned int tag;
    unsigned int type;
    unsigned int count;
    unsigned long long value;
} CheckEntry;

static unsigned char s_file[CHECK_FILE_BYTES];
static unsigned long long s_at;
static unsigned int s_big;
static unsigned char s_out[CHECK_ARRAY_BYTES];
static unsigned char s_expected[CHECK_ARRAY_BYTES];
static unsigned char s_rebuilt[CHECK_FILE_BYTES];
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

static void put_word(unsigned char *bytes, unsigned long long value, unsigned int width)
{
    for (unsigned int place = 0u; place < width; place += 1u)
    {
        const unsigned int shift = s_big ? (8u * (width - 1u - place)) : (8u * place);
        bytes[place] = (unsigned char)((value >> shift) & 0xFFULL);
    }
}

// The sample `sample` of the pixel at (x, y). Each fourth row holds one value, which gives PackBits its runs. A step at
// column 11 differs for each sample
static unsigned int check_sample(const CheckCase *one, unsigned int sample, unsigned int x, unsigned int y)
{
    const unsigned int mask = (1u << one->bits) - 1u;
    const unsigned int column = ((y % 4u) == 0u) ? 0u : x;
    const unsigned int base = (one->bits == 8u) ? ((column * 5u) + (y * 3u) + (sample * 40u))
                                                : ((column * 997u) + (y * 1499u) + (sample * 20011u));
    const unsigned int step = (column >= 11u) ? ((sample + 1u) * 7u) : 0u;
    return (base + step) & mask;
}

// the bytes of a chunk that an edge leaves outside the image, a new value for each place
static unsigned int check_padding(const CheckCase *one, unsigned int sample, unsigned int x, unsigned int y)
{
    return ((sample * 3u) + (x * 17u) + (y * 29u) + 1u) & ((1u << one->bits) - 1u);
}

static unsigned int chunk_width(const CheckCase *one)
{
    return (one->tile != 0u) ? one->tile : CHECK_WIDTH;
}

static unsigned int chunk_height(const CheckCase *one)
{
    return (one->tile != 0u) ? one->tile : CHECK_STRIP_ROWS;
}

// The chunk at (across, down) of sample plane `plane` in its stored order, into `raw`. Its rows go in turn, each with
// the Predictor applied and each value in the file's byte order. `*row_bytes` takes the bytes of a row. Returns the
// rows
static unsigned int chunk_raw(const CheckCase *one, unsigned int plane, unsigned int across, unsigned int down,
                              unsigned char *raw, unsigned int *row_bytes)
{
    const unsigned int width = chunk_width(one);
    const unsigned int top = down * chunk_height(one);
    const unsigned int left = across * width;
    const unsigned int rows =
        ((one->tile == 0u) && ((top + chunk_height(one)) > CHECK_HEIGHT)) ? (CHECK_HEIGHT - top) : chunk_height(one);
    const unsigned int per_pixel = (one->planar == 1u) ? one->samples : 1u;
    const unsigned int element_bytes = one->bits / 8u;
    const unsigned int mask = (1u << one->bits) - 1u;
    *row_bytes = width * per_pixel * element_bytes;
    for (unsigned int row = 0u; row < rows; row += 1u)
    {
        unsigned int line[CHECK_ROW_VALUES];
        for (unsigned int column = 0u; column < width; column += 1u)
        {
            for (unsigned int place = 0u; place < per_pixel; place += 1u)
            {
                const unsigned int sample = (one->planar == 1u) ? place : plane;
                const unsigned int x = left + column;
                const unsigned int y = top + row;
                const unsigned int inside = (x < CHECK_WIDTH) && (y < CHECK_HEIGHT);
                line[(column * per_pixel) + place] =
                    inside ? check_sample(one, sample, x, y) : check_padding(one, sample, x, y);
            }
        }
        // Predictor 2: each sample less the same sample of the pixel before it
        for (unsigned int at = (width * per_pixel) - 1u; (one->predictor == 2u) && (at >= per_pixel); at -= 1u)
        {
            line[at] = (line[at] - line[at - per_pixel]) & mask;
        }
        for (unsigned int at = 0u; at < (width * per_pixel); at += 1u)
        {
            put_word(&raw[(row * *row_bytes) + (at * element_bytes)], line[at], element_bytes);
        }
    }
    return rows;
}

// One row of `bytes` as PackBits into `out`: a run of 3 or more of one byte as a repeat, and the rest as literals.
// Returns the bytes it wrote
static unsigned int put_packbits(const unsigned char *bytes, unsigned int count, unsigned char *out)
{
    unsigned int put = 0u;
    unsigned int at = 0u;
    while (at < count)
    {
        unsigned int run = 1u;
        while (((at + run) < count) && (run < 128u) && (bytes[at + run] == bytes[at]))
        {
            run += 1u;
        }
        if (run >= 3u)
        {
            out[put] = (unsigned char)(257u - run);
            out[put + 1u] = bytes[at];
            put += 2u;
            at += run;
            continue;
        }
        unsigned int literal = 0u;
        while (((at + literal) < count) && (literal < 128u))
        {
            const unsigned int from = at + literal;
            const unsigned int repeats =
                ((from + 2u) < count) && (bytes[from] == bytes[from + 1u]) && (bytes[from] == bytes[from + 2u]);
            if (repeats)
            {
                break;
            }
            literal += 1u;
        }
        out[put] = (unsigned char)(literal - 1u);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[put + 1u], .src = &bytes[at], .bytes = literal);
        put += 1u + literal;
        at += literal;
    }
    return put;
}

// The chunk at (across, down) of plane `plane` into the file at s_at, under the case's compression. Returns its bytes
static unsigned long long put_chunk(const CheckCase *one, unsigned int plane, unsigned int across, unsigned int down)
{
    unsigned char raw[CHECK_CHUNK_BYTES];
    unsigned int row_bytes = 0u;
    const unsigned int rows = chunk_raw(one, plane, across, down, raw, &row_bytes);
    const unsigned long long data = (unsigned long long)rows * row_bytes;
    unsigned char *const target = &s_file[s_at];
    if (one->compression == 8u)
    {
        const DeflateZlibRecipe recipe = {6u, 8u, 15u, DEFLATE_ZLIB_DEFAULT};
        const DeflateZlibRequest request = {raw, data, target, CHECK_CHUNK_BYTES, EMBED_NULL, 0ULL, recipe};
        const long long written = deflate_zlib_encode(&request);
        return (written > 0LL) ? (unsigned long long)written : 0ULL;
    }
    if (one->compression == 32773u)
    {
        unsigned long long put = 0ULL;
        for (unsigned int row = 0u; row < rows; row += 1u)
        {
            put += put_packbits(&raw[row * row_bytes], row_bytes, &target[put]);
        }
        return put;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = target, .src = raw, .bytes = data);
    return data;
}

static unsigned int check_type_bytes(unsigned int type)
{
    return (type == 3u) ? 2u : 4u;
}

// An IFD of the entries, sorted by tag, at s_at. A value too wide for the entry sits where `value` names. Returns
// where the IFD's next offset sits
static unsigned long long put_ifd(const CheckEntry *entries, unsigned int count, unsigned long long *ifd_at)
{
    *ifd_at = s_at;
    put_word(&s_file[s_at], count, 2u);
    unsigned long long entry = s_at + 2ULL;
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        put_word(&s_file[entry], entries[at].tag, 2u);
        put_word(&s_file[entry + 2ULL], entries[at].type, 2u);
        put_word(&s_file[entry + 4ULL], entries[at].count, 4u);
        put_word(&s_file[entry + 8ULL], 0ULL, 4u);
        const unsigned int wide = (entries[at].count * check_type_bytes(entries[at].type)) > 4u;
        put_word(&s_file[entry + 8ULL], entries[at].value, wide ? 4u : check_type_bytes(entries[at].type));
        entry += 12ULL;
    }
    put_word(&s_file[entry], 0ULL, 4u);
    s_at = entry + 4ULL;
    return entry;
}

// the whole file: its header, the chunks, their offsets and byte counts, the BitsPerSample values, and the IFD
static void put_file(const CheckCase *one)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file, .bytes = EMBED_SIZEOF(s_file), .val = 0);
    s_big = one->big_endian;
    s_file[0] = one->big_endian ? 'M' : 'I';
    s_file[1] = s_file[0];
    put_word(&s_file[2], 42ULL, 2u);
    s_at = 8ULL;
    const unsigned int across = (CHECK_WIDTH + chunk_width(one) - 1u) / chunk_width(one);
    const unsigned int down = (CHECK_HEIGHT + chunk_height(one) - 1u) / chunk_height(one);
    const unsigned int planes = (one->planar == 2u) ? one->samples : 1u;
    const unsigned int chunks = planes * across * down;
    unsigned long long offsets[CHECK_CHUNKS_MAX];
    unsigned long long counts[CHECK_CHUNKS_MAX];
    for (unsigned int chunk = 0u; chunk < chunks; chunk += 1u)
    {
        const unsigned int in_plane = chunk % (across * down);
        offsets[chunk] = s_at;
        counts[chunk] = put_chunk(one, chunk / (across * down), in_plane % across, in_plane / across);
        s_at += counts[chunk];
        s_at += s_at & 1ULL;
    }
    const unsigned long long offsets_at = s_at;
    for (unsigned int chunk = 0u; chunk < chunks; chunk += 1u)
    {
        put_word(&s_file[offsets_at + (4ULL * chunk)], offsets[chunk], 4u);
        put_word(&s_file[offsets_at + (4ULL * (chunks + chunk))], counts[chunk], 4u);
    }
    s_at = offsets_at + (8ULL * chunks);
    const unsigned long long bits_at = s_at;
    for (unsigned int sample = 0u; sample < one->samples; sample += 1u)
    {
        const unsigned int last = (sample + 1u) == one->samples;
        put_word(&s_file[bits_at + (2ULL * sample)], ((one->refused == 1u) && last) ? 16u : one->bits, 2u);
    }
    s_at = bits_at + (2ULL * one->samples);
    s_at += s_at & 1ULL;
    const unsigned long long offsets_value = (chunks == 1u) ? offsets[0] : offsets_at;
    const unsigned long long counts_value = (chunks == 1u) ? counts[0] : (offsets_at + (4ULL * chunks));
    CheckEntry entries[16];
    unsigned int count = 0u;
    entries[count++] = (CheckEntry){256u, 3u, 1u, CHECK_WIDTH};
    entries[count++] = (CheckEntry){257u, 3u, 1u, CHECK_HEIGHT};
    entries[count++] = (CheckEntry){258u, 3u, one->samples, bits_at};
    entries[count++] = (CheckEntry){259u, 3u, 1u, one->compression};
    entries[count++] = (CheckEntry){262u, 3u, 1u, one->photometric};
    if (one->tile == 0u)
    {
        entries[count++] = (CheckEntry){273u, 4u, chunks, offsets_value};
    }
    entries[count++] = (CheckEntry){277u, 3u, 1u, one->samples};
    if (one->tile == 0u)
    {
        entries[count++] = (CheckEntry){278u, 3u, 1u, CHECK_STRIP_ROWS};
        entries[count++] = (CheckEntry){279u, 4u, chunks, counts_value};
    }
    entries[count++] = (CheckEntry){284u, 3u, 1u, one->planar};
    if (one->predictor != 1u)
    {
        entries[count++] = (CheckEntry){317u, 3u, 1u, one->predictor};
    }
    if (one->tile != 0u)
    {
        entries[count++] = (CheckEntry){322u, 3u, 1u, one->tile};
        entries[count++] = (CheckEntry){323u, 3u, 1u, one->tile};
        entries[count++] = (CheckEntry){324u, 4u, chunks, offsets_value};
        entries[count++] = (CheckEntry){325u, 4u, chunks, counts_value};
    }
    unsigned long long ifd = 0ULL;
    (void)put_ifd(entries, count, &ifd);
    put_word(&s_file[4], ifd, 4u);
}

// The array that the read must give: each sample a plane of rows, in the order of the samples, low byte first.
// Returns its bytes
static unsigned long long put_expected(const CheckCase *one)
{
    const unsigned int element_bytes = one->bits / 8u;
    unsigned long long at = 0ULL;
    for (unsigned int sample = 0u; sample < one->samples; sample += 1u)
    {
        for (unsigned int y = 0u; y < CHECK_HEIGHT; y += 1u)
        {
            for (unsigned int x = 0u; x < CHECK_WIDTH; x += 1u)
            {
                const unsigned int value = check_sample(one, sample, x, y);
                s_expected[at] = (unsigned char)(value & 0xFFu);
                if (element_bytes == 2u)
                {
                    s_expected[at + 1ULL] = (unsigned char)(value >> 8u);
                }
                at += element_bytes;
            }
        }
    }
    return at;
}

static long long check_read(const EngineFileRange *range)
{
    unsigned long long got = 0ULL;
    return platform_file_read_at(range->path, range->offset, range->out, range->bytes, &got) ? (long long)got : -1LL;
}

static long long check_size(const char *path)
{
    unsigned long long bytes = 0ULL;
    return platform_file_size(path, &bytes) ? (long long)bytes : -1LL;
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
}

static void check_case(const CheckCase *one, const char *folder)
{
    put_file(one);
    char path[512];
    VerbaLinea line = mmgr_line_over(path, EMBED_SIZEOF(path));
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, one->name);
    mmgr_line_put(&line, ".tif");
    (void)mmgr_line_finish(&line);
    if (!platform_file_written(path, s_file, s_at))
    {
        check_line(one->name, "the file was not written", 0);
        return;
    }
    EngineIngestTools tools;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &tools, .bytes = EMBED_SIZEOF(tools), .val = 0);
    tools.read = check_read;
    tools.size = check_size;
    tools.decode[ENGINE_CODEC_ZLIB] = inflate_zlib_decode;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    const EngineDescribeRequest describe = {path, EMBED_NULL, &tools, &extent, &error};
    const long described = tiff_describe(&describe);
    if (one->refused != 0u)
    {
        check_line(one->name, "the describe refuses the file", described != 0L);
        return;
    }
    check_line(one->name, "the describe gives the axes c, y and x and their sizes",
               (described == 0L) && (extent.rank == 3u) && (extent.axes[0] == 'c') && (extent.axes[1] == 'y') &&
                   (extent.axes[2] == 'x') && (extent.sizes[0] == one->samples) && (extent.sizes[1] == CHECK_HEIGHT) &&
                   (extent.sizes[2] == CHECK_WIDTH) && (extent.element_bytes == (one->bits / 8u)));
    if (described != 0L)
    {
        return;
    }
    const unsigned long long expected = put_expected(one);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const EngineArrayRead read = {path,  EMBED_NULL,          &tools, &extent, 0ULL, extent.sizes[0],
                                  s_out, EMBED_SIZEOF(s_out), &side,  &error};
    const long long got = tiff_read(&read);
    check_line(one->name, "the read gives each sample as a plane",
               (got == (long long)expected) &&
                   (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_out, .other = s_expected, .bytes = expected) == 0));
    check_line(one->name, "the read fills side bytes of one leaf with the file's bytes and CRC-32",
               (side.leaves == 1ULL) && (side.member_bytes[0] == s_at) &&
                   (side.member_crc[0] == zip_crc32(s_file, s_at)));
    if ((side.leaves != 1ULL) || (got < 0LL))
    {
        check_side_release(&side);
        return;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_rebuilt, .bytes = EMBED_SIZEOF(s_rebuilt), .val = 0xCC);
    const long long written =
        tiff_member_write(&side, 0ULL, s_out, (unsigned long long)got, s_rebuilt, EMBED_SIZEOF(s_rebuilt), &error);
    check_line(one->name, "the bridge writes the file back byte for byte",
               (written == (long long)s_at) &&
                   (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_rebuilt, .other = s_file, .bytes = s_at) == 0));
    // a sample of the last plane one higher gives another file
    const unsigned long long changed_at = (unsigned long long)got - 1ULL;
    s_out[changed_at] ^= 1u;
    const long long changed =
        tiff_member_write(&side, 0ULL, s_out, (unsigned long long)got, s_rebuilt, EMBED_SIZEOF(s_rebuilt), &error);
    check_line(one->name, "a changed sample gives another file",
               (changed < 0LL) ||
                   (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_rebuilt, .other = s_file, .bytes = s_at) != 0));
    s_out[changed_at] ^= 1u;
    check_side_release(&side);
    // a read of the c axis from sample 1 on gives those planes, and keeps no side bytes
    const unsigned long long plane_bytes = expected / one->samples;
    EngineSideBytes part_side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &part_side, .bytes = EMBED_SIZEOF(part_side), .val = 0);
    const EngineArrayRead part = {path,  EMBED_NULL,          &tools,     &extent, 1ULL, extent.sizes[0],
                                  s_out, EMBED_SIZEOF(s_out), &part_side, &error};
    const long long part_got = tiff_read(&part);
    check_line(one->name, "a read of part of the c axis gives those planes",
               (part_got == (long long)(expected - plane_bytes)) && (part_side.leaves == 0ULL) &&
                   (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_out, .other = &s_expected[plane_bytes],
                               .bytes = expected - plane_bytes) == 0));
    check_side_release(&part_side);
}

int program_main(int count, char **words)
{
    if (count != 2)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "usage: tiff_samples_check <folder>\n");
        platform_line_out_ended();
        return 2;
    }
    for (unsigned int at = 0u; at < (EMBED_SIZEOF(s_cases) / EMBED_SIZEOF(s_cases[0])); at += 1u)
    {
        check_case(&s_cases[at], words[1]);
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  tiff_samples_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
