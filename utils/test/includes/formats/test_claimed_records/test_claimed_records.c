// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_claimed_records.c: the sizes, counts and offsets of the records in a k-file, at the largest values that they can
// hold.
//
// A record is a good one first, and its writer gives the file again. Then each of its numbers takes each claim in turn.
// The writer refuses the record, or it writes inside the room that it has. A reader of a k-file does so too.
#include "codecs/crc/crc.h"
#include "codecs/deflate/deflate.h"
#include "codecs/zip/zip.h"
#include "endian/endian.h"
#include "file_defs/kcr/kcr_codec.h"
#include "file_defs/krep/krep.h"
#include "formats/hdf5/hdf5.h"
#include "formats/parquet/parquet.h"
#include "formats/splice/splice.h"
#include "formats/tiff/tiff.h"
#include "utils/test/support/suite.h"

#define RECORD_BYTES 512u
#define ROOM_BYTES 64u
#define GUARD_BYTES 64u
#define GUARD_BYTE 0xA5u

static unsigned char s_file[RECORD_BYTES];
static unsigned long long s_file_bytes;
static unsigned char s_record[RECORD_BYTES];
static unsigned long long s_record_bytes;
static unsigned char s_out[ROOM_BYTES + GUARD_BYTES];
static unsigned char s_pixels[16];
static EngineError s_error;
static char s_root[PATH_MAX_LEN];

static const unsigned long long s_claims[] = {
    ~0ULL,       ~0ULL - 1ULL, ~0ULL - 8ULL,  ~0ULL - 128ULL, 1ULL << 63u, (1ULL << 63u) - 1ULL,
    1ULL << 61u, 1ULL << 60u,  0xFFFFFFFFULL, 255ULL,         0ULL};
#define CLAIMS (EMBED_SIZEOF(s_claims) / EMBED_SIZEOF(s_claims[0]))

// the cells of a side of one leaf, with no pool under them
static unsigned long long s_pixel_at[2];
static unsigned long long s_pixel_stored[2];
static unsigned long long s_byte_start[2];
static unsigned long long s_name_start[2];
static unsigned long long s_member_crc[2];
static unsigned long long s_member_bytes[2];

void setUp(void)
{
    static int s_made;
    cli_unity_begun();
    if (s_made == 0)
    {
        cli_unity_folder("claimed_records", s_root);
        s_made = 1;
    }
    s_record_bytes = 0ULL;
    for (unsigned int at = 0u; at < EMBED_SIZEOF(s_pixels); at += 1u)
    {
        s_pixels[at] = (unsigned char)(at + 1u);
    }
}

void tearDown(void)
{
}

static void error_cleared(void)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_error, .bytes = EMBED_SIZEOF(s_error), .val = 0);
}

static void put_byte(unsigned int byte)
{
    s_record[s_record_bytes] = (unsigned char)byte;
    s_record_bytes += 1ULL;
}

static void put_word(unsigned long long word)
{
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = s_record + s_record_bytes, .val = word,
                     .width = MMGR_ENDIAN_64);
    s_record_bytes += 8ULL;
}

// a number of a record of parquet, 7 bits a byte, the low bits first
static void put_number(unsigned long long number)
{
    unsigned long long left = number;
    while (left >= 0x80ULL)
    {
        put_byte((unsigned int)((left & 0x7FULL) | 0x80ULL));
        left >>= 7u;
    }
    put_byte((unsigned int)left);
}

// the side of one leaf over the record, for a file of `whole` bytes
static EngineSideBytes side_made(unsigned long long stored, unsigned long long whole)
{
    s_pixel_at[0] = 0ULL;
    s_pixel_stored[0] = stored;
    s_byte_start[0] = 0ULL;
    s_byte_start[1] = s_record_bytes;
    s_member_bytes[0] = whole;
    const EngineSideBytes side = {1ULL,       s_pixel_at,   s_byte_start,   s_record,       s_name_start,
                                  EMBED_NULL, s_member_crc, s_member_bytes, s_pixel_stored, 0ULL};
    return side;
}

typedef long long (*MemberWrite)(const EngineSideBytes *side, unsigned long long leaf, const unsigned char *pixels,
                                 unsigned long long pixel_bytes, unsigned char *out, unsigned long long capacity,
                                 EngineError *error);

// the file of the side written into ROOM_BYTES. The bytes past the room must stay
static long long member_written(MemberWrite write, const EngineSideBytes *side, unsigned long long pixel_bytes)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_out, .bytes = EMBED_SIZEOF(s_out), .val = GUARD_BYTE);
    error_cleared();
    const long long written = write(side, 0ULL, s_pixels, pixel_bytes, s_out, ROOM_BYTES, &s_error);
    TEST_ASSERT_TRUE(written <= (long long)ROOM_BYTES);
    for (unsigned int at = ROOM_BYTES; at < EMBED_SIZEOF(s_out); at += 1u)
    {
        TEST_ASSERT_EQUAL_HEX8(GUARD_BYTE, s_out[at]);
    }
    return written;
}

// Each of the first `words` words of the record with each claim in it. Then two words change at once, and their sum
// stays. The record is good before and after
static void words_claimed(MemberWrite write, const EngineSideBytes *side, unsigned long long pixel_bytes,
                          unsigned int words)
{
    const long long whole = (long long)side->member_bytes[0];
    unsigned char *const bytes = side->bytes;
    TEST_ASSERT_EQUAL_INT64(whole, member_written(write, side, pixel_bytes));
    for (unsigned int word = 0u; word < words; word += 1u)
    {
        const unsigned long long good =
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = bytes + (8u * word), .width = MMGR_ENDIAN_64);
        for (unsigned int claim = 0u; claim < CLAIMS; claim += 1u)
        {
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes + (8u * word), .val = s_claims[claim],
                             .width = MMGR_ENDIAN_64);
            (void)member_written(write, side, pixel_bytes);
        }
        for (unsigned int other = 0u; other < words; other += 1u)
        {
            const unsigned long long beside =
                EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = bytes + (8u * other), .width = MMGR_ENDIAN_64);
            // the two words change by the same amount, up and down, and their sum stays
            for (unsigned int step = 1u; (other != word) && (step <= 64u); step *= 4u)
            {
                (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes + (8u * word), .val = good + step,
                                 .width = MMGR_ENDIAN_64);
                (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes + (8u * other), .val = beside - step,
                                 .width = MMGR_ENDIAN_64);
                (void)member_written(write, side, pixel_bytes);
            }
            (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes + (8u * other), .val = beside,
                             .width = MMGR_ENDIAN_64);
        }
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes + (8u * word), .val = good,
                         .width = MMGR_ENDIAN_64);
    }
    TEST_ASSERT_EQUAL_INT64(whole, member_written(write, side, pixel_bytes));
}

static long long file_read(const EngineFileRange *range)
{
    if ((range->offset > s_file_bytes) || (range->bytes > (s_file_bytes - range->offset)))
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = range->out, .src = s_file + range->offset,
               .bytes = (embed_word)range->bytes);
    return (long long)range->bytes;
}

// The side of a file of 8 samples in 2 rows, behind a head of 4 bytes and before a tail of 4. The samples lie in the
// file as they are, or in a stream of Deflate where `packed`
static void splice_claimed(unsigned int fortran, int packed)
{
    static const EngineArrayExtent s_extent = {2u, {2ULL, 4ULL}, {'y', 'x'}, 1u, ENGINE_ELEMENT_UNSIGNED};
    EngineIngestTools tools;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &tools, .bytes = EMBED_SIZEOF(tools), .val = 0);
    tools.read = file_read;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file, .bytes = EMBED_SIZEOF(s_file), .val = 7);
    unsigned long long run_bytes = 8ULL;
    // the member of the stream: 2 bytes, the samples, and 1 byte after them
    unsigned char member[11] = {9u, 9u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u};
    if (packed)
    {
        const DeflateZlibRequest request = {member, 11ULL, s_file + 4u, 64ULL, EMBED_NULL, 0ULL, {6u, 8u, 15u, 0u}};
        const long long made = deflate_zlib_raw_encode(&request);
        TEST_ASSERT_TRUE(made > 0LL);
        run_bytes = (unsigned long long)made;
    }
    s_file_bytes = 4ULL + run_bytes + 4ULL;
    const SpliceSource source = {&tools,
                                 "made",
                                 s_file_bytes,
                                 4ULL,
                                 run_bytes,
                                 packed ? member : EMBED_NULL,
                                 packed ? 11ULL : 0ULL,
                                 packed ? 2ULL : 0ULL,
                                 0u,
                                 fortran,
                                 &s_extent};
    EngineSideBytes side;
    error_cleared();
    TEST_ASSERT_TRUE(splice_side_taken(&source, &side, &s_error));
    TEST_ASSERT_EQUAL_UINT64(1ULL, side.leaves);
    words_claimed(splice_member_write, &side, 8ULL, 16u);
    splice_side_release(&side);
}

void test_the_words_of_a_run(void)
{
    splice_claimed(0u, 0);
    splice_claimed(1u, 0);
}

void test_the_words_of_a_packed_run(void)
{
    splice_claimed(0u, 1);
    splice_claimed(1u, 1);
}

// The record of a dataset of 6 bytes in two chunks of 4, after 8 bytes of the file. The second chunk has 2 bytes
// outside the dataset
static void hdf5_made(void)
{
    static const unsigned long long s_words[16] = {1ULL, 1ULL, 0ULL, 0ULL, 0ULL, 2ULL,  8ULL, 16ULL,
                                                   4ULL, 6ULL, 8ULL, 4ULL, 0ULL, 12ULL, 4ULL, 7ULL};
    static const unsigned char s_parts[16] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 4u, 0u, 0u, 0u, 0u, 0u, 2u, 11u, 12u};
    for (unsigned int at = 0u; at < 16u; at += 1u)
    {
        put_word(s_words[at]);
    }
    put_word(0x0807060504030201ULL);
    for (unsigned int at = 0u; at < 16u; at += 1u)
    {
        put_byte(s_parts[at]);
    }
}

void test_the_words_of_chunks(void)
{
    hdf5_made();
    const EngineSideBytes side = side_made(HDF5_STORED_CHUNKS, 16ULL);
    words_claimed(hdf5_member_write, &side, 6ULL, 16u);
    // each byte of the parts at each of its ends
    for (unsigned int at = 136u; at < 152u; at += 1u)
    {
        const unsigned char good = s_record[at];
        s_record[at] = 0x7Fu;
        (void)member_written(hdf5_member_write, &side, 6ULL);
        s_record[at] = 0u;
        (void)member_written(hdf5_member_write, &side, 6ULL);
        s_record[at] = good;
    }
    TEST_ASSERT_EQUAL_INT64(16LL, member_written(hdf5_member_write, &side, 6ULL));
}

// the record of a grid of one chunk, with the head that TIFF_GRID_HEAD counts
void test_a_grid_of_no_real_file_is_refused(void)
{
    static const unsigned long long s_words[9] = {2ULL, 4ULL, 8ULL, 4ULL, 2ULL, 1ULL, 1ULL, 1ULL, 0ULL};
    static const unsigned long long s_wholes[] = {~0ULL, ~0ULL - 1ULL, 1ULL << 63u, (1ULL << 48u) + 1ULL};
    for (unsigned int at = 0u; at < 9u; at += 1u)
    {
        put_word(s_words[at]);
    }
    put_byte(TIFF_GRID_CRYSTAL);
    put_byte(0u);
    for (unsigned int at = 0u; at < 4u; at += 1u)
    {
        const EngineSideBytes side = side_made(TIFF_STORED_GRID | 74ULL, s_wholes[at]);
        TiffShardWriter writer;
        error_cleared();
        TEST_ASSERT_EQUAL_INT(-1, (int)tiff_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, EMBED_NULL, &s_error));
    }
}

// A file of parquet of 37 bytes: 4 bytes, one chunk of 25 and 8 bytes. The chunk is one page of two values of 4 bytes
#define PARQUET_WHOLE 37ULL
#define PARQUET_CHUNK 25ULL

static const unsigned char s_page[17] = {0x15u, 0x00u, 0x15u, 0x10u, 0x15u, 0x10u, 0x2Cu, 0x15u, 0x04u,
                                         0x15u, 0x00u, 0x15u, 0x06u, 0x15u, 0x06u, 0x00u, 0x00u};

static void parquet_page_put(unsigned long long present, unsigned long long indexed)
{
    put_number(1ULL);
    put_number(EMBED_SIZEOF(s_page));
    for (unsigned int at = 0u; at < EMBED_SIZEOF(s_page); at += 1u)
    {
        put_byte(s_page[at]);
    }
    put_number(0ULL);
    put_number(present);
    put_number(indexed);
    if (indexed != 0ULL)
    {
        put_number(1ULL);
        put_number(0ULL);
    }
    put_number(0ULL);
}

// The side of the file, with a second page where `more` is not 0. The answer is the bytes of the leaf's record
static unsigned long long parquet_made(unsigned long long present, unsigned long long indexed, unsigned long long more)
{
    s_record_bytes = 0ULL;
    static const unsigned long long s_leaf[8] = {1ULL, 4ULL, 0ULL, 0ULL, 1ULL, 4ULL, PARQUET_CHUNK, 0ULL};
    for (unsigned int at = 0u; at < 8u; at += 1u)
    {
        put_number(s_leaf[at]);
    }
    parquet_page_put(present, indexed);
    if (more != 0ULL)
    {
        parquet_page_put(more, indexed);
    }
    put_number(3ULL);
    put_number(0ULL);
    const unsigned long long stored = s_record_bytes;
    put_number(1ULL);
    put_number(4ULL);
    put_number(PARQUET_CHUNK);
    for (unsigned int at = 0u; at < 12u; at += 1u)
    {
        put_byte(at);
    }
    return stored;
}

// 1 where the writer takes the side and its one leaf
static int parquet_taken(unsigned long long stored)
{
    const EngineSideBytes side = side_made(stored, PARQUET_WHOLE);
    ParquetShardWriter writer;
    error_cleared();
    TEST_ASSERT_EQUAL_INT(0, (int)parquet_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, &s_error));
    const int taken = parquet_shard_leaf(&writer, s_pixels, 8ULL, &s_error) == 0L;
    parquet_shard_released(&writer);
    return taken;
}

void test_the_values_of_a_page_lie_in_its_lanes(void)
{
    TEST_ASSERT_TRUE(parquet_taken(parquet_made(2ULL, 0ULL, 0ULL)));
    for (unsigned int at = 0u; at < CLAIMS; at += 1u)
    {
        TEST_ASSERT_FALSE(parquet_taken(parquet_made(s_claims[at], 0ULL, 0ULL)));
        TEST_ASSERT_FALSE(parquet_taken(parquet_made(s_claims[at], 1ULL, 0ULL)));
        // two pages whose counts sum to 2 in 64 bits
        TEST_ASSERT_FALSE(parquet_taken(parquet_made(s_claims[at], 1ULL, 2ULL - s_claims[at])));
    }
}

void test_the_pieces_of_a_file_lie_inside_it(void)
{
    // each row: the place and the bytes of two pieces
    static const unsigned long long s_pieces[][4] = {{4ULL, ~0ULL, 3ULL, 5ULL},  {4ULL, ~0ULL - 4ULL, ~0ULL, 5ULL},
                                                     {4ULL, 34ULL, 38ULL, 0ULL}, {38ULL, 0ULL, 38ULL, 0ULL},
                                                     {4ULL, 8ULL, 11ULL, 8ULL},  {~0ULL, 1ULL, 0ULL, 8ULL}};
    for (unsigned int row = 0u; row < (EMBED_SIZEOF(s_pieces) / EMBED_SIZEOF(s_pieces[0])); row += 1u)
    {
        s_record_bytes = 0ULL;
        put_number(2ULL);
        unsigned long long held = 0ULL;
        for (unsigned int at = 0u; at < 4u; at += 1u)
        {
            put_number(s_pieces[row][at]);
            held += ((at % 2u) != 0u) ? s_pieces[row][at] : 0ULL;
        }
        // the record holds as many bytes past its table as the file has outside the pieces
        for (unsigned long long at = held; at < PARQUET_WHOLE; at += 1ULL)
        {
            put_byte(0u);
        }
        const EngineSideBytes side = side_made(0ULL, PARQUET_WHOLE);
        ParquetShardWriter writer;
        error_cleared();
        TEST_ASSERT_EQUAL_INT(-1, (int)parquet_shard_begun(&writer, &side, EMBED_NULL, EMBED_NULL, &s_error));
    }
    s_record_bytes = 0ULL;
    put_number(0ULL);
    const EngineSideBytes past = side_made(0ULL, ~0ULL);
    ParquetShardWriter writer;
    error_cleared();
    TEST_ASSERT_EQUAL_INT(-1, (int)parquet_shard_begun(&writer, &past, EMBED_NULL, EMBED_NULL, &s_error));
}

static void file_path(const char *name, char *path)
{
    EMBED_CALL(root_internal.full, JupyterRootCtx, .root = s_root, .relative = name, .joined = path);
}

// the bytes of the k-file at `path` into s_file
static void file_kept(const char *path)
{
    TEST_ASSERT_TRUE(platform_file_size(path, &s_file_bytes) && (s_file_bytes <= EMBED_SIZEOF(s_file)));
    TEST_ASSERT_TRUE(platform_file_read(path, s_file, s_file_bytes, &s_file_bytes));
}

// the k-file at `path` with `value` in the word at `place`
static void file_claimed(const char *path, unsigned int place, unsigned long long value)
{
    unsigned char bytes[RECORD_BYTES];
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = bytes, .src = s_file, .bytes = (embed_word)s_file_bytes);
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes + place, .val = value, .width = MMGR_ENDIAN_64);
    TEST_ASSERT_TRUE(platform_file_written(path, bytes, s_file_bytes));
}

void test_the_numbers_of_a_history(void)
{
    char path[PATH_MAX_LEN];
    file_path("history.k", path);
    unsigned long long cloud[1] = {5ULL};
    unsigned long long words[4] = {1ULL, 2ULL, 3ULL, 4ULL};
    EngineHistory history;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &history, .bytes = EMBED_SIZEOF(history), .val = 0);
    history.extent[0] = 2ULL;
    history.extent[1] = 1ULL;
    history.extent[2] = 2ULL;
    history.extent[3] = 2ULL;
    history.windows = 1ULL;
    history.cloud = cloud;
    history.history = words;
    history.cloud_crc = crc_words(CRC_TABLE, cloud, 1u);
    history.payload_crc = crc_words(CRC_TABLE, words, 4u);
    error_cleared();
    TEST_ASSERT_TRUE(krep_history_write(path, &history, &s_error));
    file_kept(path);
    EngineHistory back;
    TEST_ASSERT_TRUE(krep_history_read(path, &back, 1u, &s_error));
    krep_history_release(&back);
    for (unsigned int at = 0u; at < (6u * CLAIMS); at += 1u)
    {
        file_claimed(path, 16u + (8u * (at / CLAIMS)), s_claims[at % CLAIMS]);
        error_cleared();
        const int read = krep_history_read(path, &back, 1u, &s_error);
        TEST_ASSERT_FALSE(read);
    }
}

// sides of 2^20 each and 16 windows: the count of the words of the history is 2^64
void test_a_history_whose_count_passes_a_word(void)
{
    char path[PATH_MAX_LEN];
    file_path("history_past.k", path);
    static unsigned long long s_cloud[256];
    EngineHistory history;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &history, .bytes = EMBED_SIZEOF(history), .val = 0);
    history.extent[0] = 170ULL;
    history.extent[1] = 1ULL << 20u;
    history.extent[2] = 1ULL << 20u;
    history.extent[3] = 1ULL << 20u;
    history.windows = 16ULL;
    history.cloud = s_cloud;
    history.history = s_cloud;
    history.cloud_crc = crc_words(CRC_TABLE, s_cloud, 256u);
    history.payload_crc = crc_words(CRC_TABLE, s_cloud, 0u);
    error_cleared();
    TEST_ASSERT_TRUE(krep_history_write(path, &history, &s_error));
    EngineHistory back;
    TEST_ASSERT_FALSE(krep_history_read(path, &back, 1u, &s_error));
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_LOGIC, s_error.type);
}

void test_the_starts_of_the_frames_rise(void)
{
    char path[PATH_MAX_LEN];
    file_path("bodies.k", path);
    unsigned long long starts[3] = {0ULL, 1ULL, 1ULL};
    unsigned long long words[ENGINE_BODY_WORDS] = {0ULL};
    EngineBodyTable table;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &table, .bytes = EMBED_SIZEOF(table), .val = 0);
    table.extent[0] = 2ULL;
    table.extent[1] = 1ULL;
    table.extent[2] = 1ULL;
    table.extent[3] = 1ULL;
    table.frames = 2ULL;
    table.bodies = 1ULL;
    table.frame_start = starts;
    table.words = words;
    table.crc = crc_words(CRC_TABLE, words, ENGINE_BODY_WORDS);
    error_cleared();
    TEST_ASSERT_TRUE(krep_bodies_write(path, &table, &s_error));
    file_kept(path);
    EngineBodyTable back;
    TEST_ASSERT_TRUE(krep_bodies_read(path, &back, &s_error));
    krep_bodies_release(&back);
    // The frames as a side and as a count, the count of the bodies, and the starts of the two frames. The other sides
    // can be larger than the bodies need
    static const unsigned int s_places[5] = {16u, 48u, 56u, 72u, 80u};
    for (unsigned int at = 0u; at < (5u * (CLAIMS - 1u)); at += 1u)
    {
        file_claimed(path, s_places[at / (CLAIMS - 1u)], s_claims[at % (CLAIMS - 1u)]);
        error_cleared();
        const int read = krep_bodies_read(path, &back, &s_error);
        if (read)
        {
            krep_bodies_release(&back);
        }
        TEST_ASSERT_FALSE(read);
    }
}

void test_a_member_of_no_real_file_is_refused(void)
{
    char path[PATH_MAX_LEN];
    file_path("members.k", path);
    static char s_name[2] = "a";
    static const unsigned long long s_wholes[] = {~0ULL, ~0ULL - 1ULL, 1ULL << 63u, (1ULL << 48u) + 1ULL};
    put_byte(3u);
    s_name_start[1] = 1ULL;
    EngineSideBytes back;
    for (unsigned int at = 0u; at < 5u; at += 1u)
    {
        EngineSideBytes side = side_made(0ULL, (at < 4u) ? s_wholes[at] : (1ULL << 48u));
        side.names = s_name;
        error_cleared();
        TEST_ASSERT_TRUE(krep_construction_write(path, &side, &s_error));
        const int read = krep_construction_read(path, 1ULL, &back, &s_error);
        if (read)
        {
            krep_side_release(&back);
        }
        TEST_ASSERT_EQUAL_INT((at < 4u) ? 0 : 1, read);
    }
}

// the sides of three members with the names of `names`, of 2 bytes each at max, and one side byte for each
static EngineSideBytes members_made(const char *const names[3], char *text, unsigned long long starts[4])
{
    static unsigned long long s_words[4];
    static unsigned long long s_bytes_from[4] = {0ULL, 1ULL, 2ULL, 3ULL};
    static unsigned char s_bytes[3] = {1u, 2u, 3u};
    unsigned long long at = 0ULL;
    for (unsigned int member = 0u; member < 3u; member += 1u)
    {
        const embed_word length =
            EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = names[member], .cap = PLATFORM_TEXT_TO_TERMINATOR);
        starts[member] = at;
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = text + at, .src = names[member], .bytes = length);
        at += length;
    }
    starts[3] = at;
    const EngineSideBytes side = {3ULL, s_words, s_bytes_from, s_bytes, starts, text, s_words, s_words, s_words, 0ULL};
    return side;
}

void test_two_members_of_one_name_are_not_packed(void)
{
    static const char *const s_sets[7][3] = {{"a", "b", "c"}, {"b", "a", "ab"}, {"a", "", ""},    {"A", "a", ""},
                                             {"a", "b", "a"}, {"b", "b", ""},   {"c", "ab", "ab"}};
    char path[PATH_MAX_LEN];
    file_path("names.k", path);
    for (unsigned int set = 0u; set < 7u; set += 1u)
    {
        char text[8];
        unsigned long long starts[4];
        const EngineSideBytes side = members_made(s_sets[set], text, starts);
        error_cleared();
        // names that differ in a letter alone are two names, and any count of members can have none
        TEST_ASSERT_EQUAL_INT((set < 4u) ? 1 : 0, krep_construction_write(path, &side, &s_error));
        if (set < 4u)
        {
            EngineSideBytes back;
            TEST_ASSERT_TRUE(krep_construction_read(path, 3ULL, &back, &s_error));
            krep_side_release(&back);
        }
    }
}

void test_a_set_with_two_members_of_one_name_is_not_read(void)
{
    static const char *const s_names[3] = {"a", "b", "c"};
    // the bytes of the members before their names: pixel_at, pixel_stored, crc and bytes of 3, and two starts of 4
    static const unsigned long long s_names_at = 8ULL * 20ULL;
    char path[PATH_MAX_LEN];
    char text[8];
    unsigned long long starts[4];
    unsigned char raw[256];
    unsigned char code[512];
    file_path("names_read.k", path);
    const EngineSideBytes side = members_made(s_names, text, starts);
    error_cleared();
    TEST_ASSERT_TRUE(krep_construction_write(path, &side, &s_error));
    file_kept(path);
    const unsigned long long raw_bytes = s_names_at + 3ULL + 3ULL;
    const unsigned long long head = krep_construction_held(&side) - raw_bytes;
    // the length of the code takes one byte under 128, 7 bits a byte
    const unsigned long long length_bytes = (s_file[head] < 128u) ? 1ULL : 2ULL;
    const unsigned long long code_at = head + length_bytes;
    TEST_ASSERT_TRUE(kcr_bytes_decode(&s_file[code_at], s_file_bytes - code_at, raw, raw_bytes));
    TEST_ASSERT_EQUAL_CHAR('c', raw[s_names_at + 2ULL]);
    for (unsigned int again = 0u; again < 2u; again += 1u)
    {
        // the third name is as it was first, and then that of the first member
        raw[s_names_at + 2ULL] = (again == 0u) ? 'c' : 'a';
        const unsigned long long length = kcr_bytes_encode(raw, raw_bytes, code, EMBED_SIZEOF(code));
        TEST_ASSERT_TRUE(length < 16384ULL);
        unsigned long long at = head;
        if (length >= 128ULL)
        {
            s_file[at] = (unsigned char)((length & 0x7FULL) | 0x80ULL);
            at += 1ULL;
        }
        s_file[at] = (unsigned char)((length >= 128ULL) ? (length >> 7u) : length);
        at += 1ULL;
        TEST_ASSERT_TRUE((at + length) <= EMBED_SIZEOF(s_file));
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &s_file[at], .src = code, .bytes = (embed_word)length);
        TEST_ASSERT_TRUE(platform_file_written(path, s_file, at + length));
        EngineSideBytes back;
        error_cleared();
        const int read = krep_construction_read(path, 3ULL, &back, &s_error);
        if (read)
        {
            krep_side_release(&back);
        }
        TEST_ASSERT_EQUAL_INT((again == 0u) ? 1 : 0, read);
    }
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_LOGIC, s_error.type);
}
