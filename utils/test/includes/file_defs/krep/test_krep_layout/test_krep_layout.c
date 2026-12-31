// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_krep_layout.c: the bytes of each k-file that krep writes, held fixed, and the numbers of layout that its readers
// take. The sources:
// deps/base/includes/file_defs/krep/krep_io.c
// deps/base/includes/file_defs/krep/krep_sections.c
//
// Each case writes a k-file from invented input and compares its bytes, and the bytes of its seal, with the bytes in
// test_krep_layout_bytes.h. A second case for each type writes the fixed bytes to a file and reads them back to that
// input. A change of a layout changes these bytes, and the number in the head of its type must then change too. The
// files of test_krep_layout_one.h hold 1 in the head, in the layout of today, and each of them reads back too.
#include "utils/test/support/suite.h"
#include "codecs/crc/crc.h"
#include "endian/endian.h"
#include "file_defs/krep/krep.h"
#include "file_defs/ksh/ksh.h"
#include "test_krep_layout_bytes.h"
#include "test_krep_layout_one.h"

// The limbs of the invented stream of the crystal: 200 bits in 7 limbs
#define LAYOUT_LIMBS 7u

// The parts of the invented construction set: two members
#define LAYOUT_LEAVES 2u

// The place of the number of the layout in the head of a k-file (krep_head.h)
#define LAYOUT_NUMBER_AT 12u

static char s_root[PATH_MAX_LEN];

// The suite empties its folder once. Each file of a case then stays after the run, for a reader to compare
void setUp(void)
{
    static int s_made;
    cli_unity_begun();
    if (s_made == 0)
    {
        cli_unity_folder("krep_layout", s_root);
        s_made = 1;
    }
}

void tearDown(void)
{
}

// The path of `name` in the folder of the suite into `path`, of PATH_MAX_LEN bytes
static void layout_path(const char *name, char *path)
{
    EMBED_CALL(root_internal.full, JupyterRootCtx, .root = s_root, .relative = name, .joined = path);
}

// An error record with no error in it
static EngineError layout_error(void)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    return error;
}

// The file at `path` must hold the `count` bytes of `bytes` and no other byte
static void layout_same(const char *path, const unsigned char *bytes, unsigned long long count)
{
    unsigned long long size = 0ULL;
    const unsigned char *const mapped = (const unsigned char *)platform_file_mapped(path, &size);
    TEST_ASSERT_NOT_NULL_MESSAGE(mapped, path);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(count, size, path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, EMBED_CALL(memor.cmp, MemoriaCfg, .src = mapped, .other = bytes, .bytes = count),
                                  path);
    platform_file_unmapped(mapped, size);
}

// The `count` bytes of `bytes` written as the file at `path`
static void layout_placed(const char *path, const unsigned char *bytes, unsigned long long count)
{
    TEST_ASSERT_TRUE_MESSAGE(platform_file_written(path, bytes, count), path);
}

// The `count` bytes of `bytes` with `number` in the place of the number of the head, written as the file at `path`
static void layout_numbered(const char *path, const unsigned char *bytes, unsigned long long count,
                            unsigned int number)
{
    static unsigned char s_bytes[1024];
    TEST_ASSERT_TRUE(count <= EMBED_SIZEOF(s_bytes));
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_bytes, .src = bytes, .bytes = count);
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = s_bytes + LAYOUT_NUMBER_AT, .val = number,
                     .width = MMGR_ENDIAN_32);
    layout_placed(path, s_bytes, count);
}

// The limbs of the invented stream. The bits after the 200th are 0
static void layout_limbs(unsigned int limbs[LAYOUT_LIMBS])
{
    for (unsigned int at = 0u; at < LAYOUT_LIMBS; at += 1u)
    {
        limbs[at] = 0x9E3779B9u * (at + 1u);
    }
    limbs[LAYOUT_LIMBS - 1u] &= 0xFFu;
}

// The invented stream over `limbs`: a volume of 1 x 1 x 2 x 8 lanes of two bytes in one chunk
static EngineStream layout_stream(const unsigned int *limbs)
{
    EngineStream stream;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &stream, .bytes = EMBED_SIZEOF(stream), .val = 0);
    stream.extent[0] = 1ULL;
    stream.extent[1] = 1ULL;
    stream.extent[2] = 2ULL;
    stream.extent[3] = 8ULL;
    stream.chunks = 1ULL;
    stream.bits = 200ULL;
    stream.stream = limbs;
    stream.parent = (EngineParent){.format = 1ULL, .element = KREP_PARENT_ELEMENT(2u, 0u), .channels = 1ULL};
    return stream;
}

// The invented seal: each root of bytes 0x5A, and the counts of the five lane nodes and the one chunk
static EngineSeal layout_seal(void)
{
    EngineSeal seal;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &seal, .bytes = EMBED_SIZEOF(seal), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = seal.roots, .bytes = EMBED_SIZEOF(seal.roots), .val = 0x5A);
    seal.lane_count = 5ULL;
    seal.chunk_count = 1ULL;
    return seal;
}

// The words and bytes of the invented construction set of two members, "a.raw" and "bc.raw"
static unsigned long long s_pixel_at[LAYOUT_LEAVES] = {0ULL, 8ULL};
static unsigned long long s_pixel_stored[LAYOUT_LEAVES] = {8ULL, 8ULL};
static unsigned long long s_byte_start[LAYOUT_LEAVES + 1u] = {0ULL, 3ULL, 5ULL};
static unsigned long long s_name_start[LAYOUT_LEAVES + 1u] = {0ULL, 5ULL, 11ULL};
static unsigned long long s_member_crc[LAYOUT_LEAVES] = {0x1234ABCDULL, 0x0F0F0F0FULL};
static unsigned long long s_member_bytes[LAYOUT_LEAVES] = {19ULL, 21ULL};
static char s_names[] = "a.rawbc.raw";
static unsigned char s_side[] = {'h', 'e', 'a', 'd', '!'};

static EngineSideBytes layout_side(void)
{
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    side.leaves = LAYOUT_LEAVES;
    side.pixel_at = s_pixel_at;
    side.pixel_stored = s_pixel_stored;
    side.byte_start = s_byte_start;
    side.name_start = s_name_start;
    side.member_crc = s_member_crc;
    side.member_bytes = s_member_bytes;
    side.names = s_names;
    side.bytes = s_side;
    return side;
}

void test_a_crystal_has_its_fixed_bytes(void)
{
    char path[PATH_MAX_LEN];
    char seal_path[PATH_MAX_LEN];
    layout_path("layout.kcr", path);
    layout_path("layout.kcr.ksg", seal_path);
    unsigned int limbs[LAYOUT_LIMBS];
    layout_limbs(limbs);
    EngineStream stream = layout_stream(limbs);
    EngineSeal seal = layout_seal();
    EngineError error = layout_error();
    const KrepCrystalRequest write = {path, &stream, &seal, &error};
    TEST_ASSERT_TRUE(krep_crystal_write(&write));
    layout_same(path, s_layout_crystal, EMBED_SIZEOF(s_layout_crystal));
    layout_same(seal_path, s_layout_crystal_seal, EMBED_SIZEOF(s_layout_crystal_seal));
}

// The `count` bytes of a crystal at `bytes`, written as the file `name`, must read back to the invented stream
static void layout_crystal_read_back(const char *name, const unsigned char *bytes, unsigned long long count)
{
    char path[PATH_MAX_LEN];
    layout_path(name, path);
    layout_placed(path, bytes, count);
    unsigned int limbs[LAYOUT_LIMBS];
    layout_limbs(limbs);
    EngineStream back;
    EngineSeal back_seal;
    EngineError error = layout_error();
    const KrepCrystalRequest read = {path, &back, &back_seal, &error};
    TEST_ASSERT_TRUE(krep_crystal_read(&read));
    TEST_ASSERT_EQUAL_UINT64(200ULL, back.bits);
    TEST_ASSERT_EQUAL_UINT64(8ULL, back.extent[3]);
    TEST_ASSERT_EQUAL_INT(0, EMBED_CALL(memor.cmp, MemoriaCfg, .src = back.stream, .other = limbs,
                                        .bytes = EMBED_SIZEOF(limbs)));
    const EngineSeal seal = layout_seal();
    TEST_ASSERT_EQUAL_INT(0, EMBED_CALL(memor.cmp, MemoriaCfg, .src = back_seal.roots, .other = seal.roots,
                                        .bytes = EMBED_SIZEOF(seal.roots)));
    krep_crystal_release(&back);
    krep_seal_release(&back_seal);
}

void test_the_fixed_bytes_of_a_crystal_read_back(void)
{
    layout_crystal_read_back("fixed.kcr", s_layout_crystal, EMBED_SIZEOF(s_layout_crystal));
}

void test_a_crystal_with_1_in_the_head_reads_back(void)
{
    layout_crystal_read_back("one.kcr", s_layout_crystal_one, EMBED_SIZEOF(s_layout_crystal_one));
}

void test_a_construction_set_has_its_fixed_bytes(void)
{
    char path[PATH_MAX_LEN];
    char seal_path[PATH_MAX_LEN];
    layout_path("layout.kcs", path);
    layout_path("layout.kcs.ksg", seal_path);
    const EngineSideBytes side = layout_side();
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_construction_write(path, &side, &error));
    layout_same(path, s_layout_set, EMBED_SIZEOF(s_layout_set));
    layout_same(seal_path, s_layout_set_seal, EMBED_SIZEOF(s_layout_set_seal));
}

// The `count` bytes of a construction set at `bytes`, written as the file `name`, must read back to the invented set
static void layout_set_read_back(const char *name, const unsigned char *bytes, unsigned long long count)
{
    char path[PATH_MAX_LEN];
    layout_path(name, path);
    layout_placed(path, bytes, count);
    EngineSideBytes back;
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_construction_read(path, LAYOUT_LEAVES, &back, &error));
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_pixel_at, back.pixel_at, LAYOUT_LEAVES);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_pixel_stored, back.pixel_stored, LAYOUT_LEAVES);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_byte_start, back.byte_start, LAYOUT_LEAVES + 1u);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_name_start, back.name_start, LAYOUT_LEAVES + 1u);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_member_crc, back.member_crc, LAYOUT_LEAVES);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_member_bytes, back.member_bytes, LAYOUT_LEAVES);
    TEST_ASSERT_EQUAL_MEMORY(s_names, back.names, 11u);
    TEST_ASSERT_EQUAL_MEMORY(s_side, back.bytes, EMBED_SIZEOF(s_side));
    krep_side_release(&back);
}

void test_the_fixed_bytes_of_a_construction_set_read_back(void)
{
    layout_set_read_back("fixed.kcs", s_layout_set, EMBED_SIZEOF(s_layout_set));
}

void test_a_construction_set_with_1_in_the_head_reads_back(void)
{
    layout_set_read_back("one.kcs", s_layout_set_one, EMBED_SIZEOF(s_layout_set_one));
}

// The words of the invented table of forms: three forms and two words of their names
static unsigned long long s_forms[5] = {3ULL, 1ULL, 4ULL, 0x6D726F66ULL, 0x73ULL};

static KrepFormTable layout_forms(void)
{
    KrepFormTable table = {3ULL, 2ULL, crc_words(CRC_TABLE, s_forms, 5u), s_forms};
    return table;
}

void test_a_table_of_forms_has_its_fixed_bytes(void)
{
    char path[PATH_MAX_LEN];
    char seal_path[PATH_MAX_LEN];
    layout_path("forms.kcs", path);
    layout_path("forms.kcs.ksg", seal_path);
    const KrepFormTable table = layout_forms();
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_forms_write(path, &table, &error));
    layout_same(path, s_layout_forms, EMBED_SIZEOF(s_layout_forms));
    layout_same(seal_path, s_layout_forms_seal, EMBED_SIZEOF(s_layout_forms_seal));
}

// The `count` bytes of a table of forms at `bytes`, written as the file `name`, must read back to the invented table
static void layout_forms_read_back(const char *name, const unsigned char *bytes, unsigned long long count)
{
    char path[PATH_MAX_LEN];
    layout_path(name, path);
    layout_placed(path, bytes, count);
    KrepFormTable back;
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_forms_read(path, &back, &error));
    TEST_ASSERT_EQUAL_UINT64(3ULL, back.forms);
    TEST_ASSERT_EQUAL_UINT64(2ULL, back.name_words);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_forms, back.words, 5u);
    krep_forms_release(&back);
}

void test_the_fixed_bytes_of_a_table_of_forms_read_back(void)
{
    layout_forms_read_back("fixed_forms.kcs", s_layout_forms, EMBED_SIZEOF(s_layout_forms));
}

void test_a_table_of_forms_with_1_in_the_head_reads_back(void)
{
    layout_forms_read_back("one_forms.kcs", s_layout_forms_one, EMBED_SIZEOF(s_layout_forms_one));
}

// The extent of the invented noise floor: 3 frames, one window of 11, and 1 x 2 x 2 lanes
static unsigned long long s_cloud[1] = {0x0102030405060708ULL};
static unsigned long long s_history[4] = {11ULL, 22ULL, 33ULL, 44ULL};

static EngineHistory layout_history(void)
{
    EngineHistory history;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &history, .bytes = EMBED_SIZEOF(history), .val = 0);
    history.extent[0] = 3ULL;
    history.extent[1] = 1ULL;
    history.extent[2] = 2ULL;
    history.extent[3] = 2ULL;
    history.windows = 1ULL;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &history.sample, .bytes = EMBED_SIZEOF(history.sample), .val = 0x3C);
    history.cloud = s_cloud;
    history.history = s_history;
    history.cloud_crc = crc_words(CRC_TABLE, s_cloud, 1u);
    history.payload_crc = crc_words(CRC_TABLE, s_history, 4u);
    return history;
}

void test_a_noise_floor_has_its_fixed_bytes(void)
{
    char path[PATH_MAX_LEN];
    char seal_path[PATH_MAX_LEN];
    layout_path("layout.knf", path);
    layout_path("layout.knf.ksg", seal_path);
    const EngineHistory history = layout_history();
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_history_write(path, &history, &error));
    layout_same(path, s_layout_floor, EMBED_SIZEOF(s_layout_floor));
    layout_same(seal_path, s_layout_floor_seal, EMBED_SIZEOF(s_layout_floor_seal));
}

void test_the_fixed_bytes_of_a_noise_floor_read_back(void)
{
    char path[PATH_MAX_LEN];
    layout_path("fixed.knf", path);
    layout_placed(path, s_layout_floor, EMBED_SIZEOF(s_layout_floor));
    EngineHistory back;
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_history_read(path, &back, 1u, &error));
    TEST_ASSERT_EQUAL_UINT64(1ULL, back.windows);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_cloud, back.cloud, 1u);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_history, back.history, 4u);
    krep_history_release(&back);
}

// The invented table of bodies: 2 frames of 1 x 2 x 2 lanes, a body in each frame
static unsigned long long s_frame_start[3] = {0ULL, 1ULL, 2ULL};
static unsigned long long s_body_words[2u * ENGINE_BODY_WORDS];

static EngineBodyTable layout_bodies(void)
{
    for (unsigned int at = 0u; at < (2u * ENGINE_BODY_WORDS); at += 1u)
    {
        s_body_words[at] = (7ULL * at) + 1ULL;
    }
    EngineBodyTable table;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &table, .bytes = EMBED_SIZEOF(table), .val = 0);
    table.extent[0] = 2ULL;
    table.extent[1] = 1ULL;
    table.extent[2] = 2ULL;
    table.extent[3] = 2ULL;
    table.frames = 2ULL;
    table.bodies = 2ULL;
    table.frame_start = s_frame_start;
    table.words = s_body_words;
    table.crc = crc_words(CRC_TABLE, s_body_words, 2u * ENGINE_BODY_WORDS);
    return table;
}

void test_a_table_of_bodies_has_its_fixed_bytes(void)
{
    char path[PATH_MAX_LEN];
    char seal_path[PATH_MAX_LEN];
    layout_path("layout.kbo", path);
    layout_path("layout.kbo.ksg", seal_path);
    const EngineBodyTable table = layout_bodies();
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_bodies_write(path, &table, &error));
    layout_same(path, s_layout_bodies, EMBED_SIZEOF(s_layout_bodies));
    layout_same(seal_path, s_layout_bodies_seal, EMBED_SIZEOF(s_layout_bodies_seal));
}

void test_the_fixed_bytes_of_a_table_of_bodies_read_back(void)
{
    char path[PATH_MAX_LEN];
    layout_path("fixed.kbo", path);
    layout_placed(path, s_layout_bodies, EMBED_SIZEOF(s_layout_bodies));
    const EngineBodyTable table = layout_bodies();
    EngineBodyTable back;
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_bodies_read(path, &back, &error));
    TEST_ASSERT_EQUAL_UINT64(2ULL, back.bodies);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_frame_start, back.frame_start, 3u);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(table.words, back.words, 2u * ENGINE_BODY_WORDS);
    krep_bodies_release(&back);
}

// The parts of the invented shard: the crystal against a base of 0, then the construction set
static unsigned char s_part_crystal[1024];
static unsigned char s_part_set[1024];

// The two parts of the invented shard into `parts`
static void layout_parts(KrepShardPart parts[2])
{
    unsigned int limbs[LAYOUT_LIMBS];
    layout_limbs(limbs);
    const EngineStream stream = layout_stream(limbs);
    const EngineSeal seal = layout_seal();
    const EngineSideBytes side = layout_side();
    const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS] = {0ULL};
    EngineError error = layout_error();
    VerbaLinea crystal = mmgr_line_over((char *)s_part_crystal, EMBED_SIZEOF(s_part_crystal));
    VerbaLinea set = mmgr_line_over((char *)s_part_set, EMBED_SIZEOF(s_part_set));
    TEST_ASSERT_TRUE(krep_crystal_put(&crystal, &stream, &seal, base, &error));
    TEST_ASSERT_TRUE(krep_construction_put(&set, &side, &error));
    parts[0] = (KrepShardPart){KSH_PART_CRYSTAL, s_part_crystal, crystal.at, 0ULL};
    parts[1] = (KrepShardPart){KSH_PART_CONSTRUCTION, s_part_set, set.at, 0ULL};
}

void test_a_shard_has_its_fixed_bytes(void)
{
    char path[PATH_MAX_LEN];
    char seal_path[PATH_MAX_LEN];
    layout_path("layout.ksh", path);
    layout_path("layout.ksh.ksg", seal_path);
    KrepShardPart parts[2];
    layout_parts(parts);
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_shard_begun(path, 1u, &error));
    TEST_ASSERT_TRUE(krep_shard_appended(path, &parts[0], &error));
    TEST_ASSERT_TRUE(krep_shard_appended(path, &parts[1], &error));
    TEST_ASSERT_TRUE(krep_shard_ended(path, 1, &error));
    layout_same(path, s_layout_shard, EMBED_SIZEOF(s_layout_shard));
    layout_same(seal_path, s_layout_shard_seal, EMBED_SIZEOF(s_layout_shard_seal));
}

// The `count` bytes of a shard at `bytes`, written as the file `name`, must index to its two parts. The crystal part
// must equal the invented crystal, and the set part must read back to the invented set
static void layout_shard_read_back(const char *name, const unsigned char *bytes, unsigned long long count)
{
    char path[PATH_MAX_LEN];
    layout_path(name, path);
    layout_placed(path, bytes, count);
    KrepShardPart parts[2];
    layout_parts(parts);
    KrepShardPart back[2];
    unsigned int parent = 0u;
    unsigned long long parts_found = 0ULL;
    EngineError error = layout_error();
    TEST_ASSERT_TRUE(krep_shard_indexed(path, &parent, back, 2ULL, &parts_found, &error));
    TEST_ASSERT_EQUAL_UINT(1u, parent);
    TEST_ASSERT_EQUAL_UINT64(2ULL, parts_found);
    static unsigned char s_part[1024];
    TEST_ASSERT_EQUAL_UINT64(KSH_PART_CRYSTAL, back[0].kind);
    TEST_ASSERT_EQUAL_UINT64(parts[0].count, back[0].count);
    TEST_ASSERT_TRUE(krep_shard_part_read(path, &back[0], s_part, &error));
    TEST_ASSERT_EQUAL_MEMORY(parts[0].bytes, s_part, parts[0].count);
    TEST_ASSERT_EQUAL_UINT64(KSH_PART_CONSTRUCTION, back[1].kind);
    TEST_ASSERT_TRUE(back[1].count <= EMBED_SIZEOF(s_part));
    TEST_ASSERT_TRUE(krep_shard_part_read(path, &back[1], s_part, &error));
    KrepFileRead read = {s_part, back[1].count, 0ULL, 0, EMBED_NULL};
    EngineSideBytes side;
    TEST_ASSERT_TRUE(krep_construction_parse(&read, LAYOUT_LEAVES, &side, &error));
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_member_crc, side.member_crc, LAYOUT_LEAVES);
    TEST_ASSERT_EQUAL_MEMORY(s_side, side.bytes, EMBED_SIZEOF(s_side));
    krep_side_release(&side);
}

void test_the_fixed_bytes_of_a_shard_read_back(void)
{
    layout_shard_read_back("fixed.ksh", s_layout_shard, EMBED_SIZEOF(s_layout_shard));
}

void test_a_shard_with_1_in_the_head_reads_back(void)
{
    layout_shard_read_back("one.ksh", s_layout_shard_one, EMBED_SIZEOF(s_layout_shard_one));
}

void test_the_table_gives_each_type_its_numbers(void)
{
    TEST_ASSERT_EQUAL_UINT(2u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_CRYSTAL)));
    TEST_ASSERT_EQUAL_UINT(2u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_CONSTRUCTION_SET)));
    TEST_ASSERT_EQUAL_UINT(2u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_SHARD)));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_NOISE_FLOOR)));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_BODIES)));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_KEY)));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF("KQR\0")));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF("KSG\0")));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF("KSA\0")));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF("KSK\0")));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF("KPK\0")));
    TEST_ASSERT_EQUAL_UINT(1u, KREP_LAYOUT_LEAST(KREP_TYPE_WORD_OF(KREP_TYPE_CRYSTAL)));
    TEST_ASSERT_EQUAL_UINT(0u, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF("ZZZ\0")));
}

// The crystal of today with `number` in its head, as the file `name`: its read must fail with a fault of the form, and
// krep_refusal_said must name it as `said`
static void layout_crystal_refused(const char *name, unsigned int number, const char *said)
{
    char path[PATH_MAX_LEN];
    layout_path(name, path);
    layout_numbered(path, s_layout_crystal, EMBED_SIZEOF(s_layout_crystal), number);
    EngineStream back;
    EngineSeal back_seal;
    EngineError error = layout_error();
    const KrepCrystalRequest read = {path, &back, &back_seal, &error};
    TEST_ASSERT_FALSE(krep_crystal_read(&read));
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_LOGIC, error.type);
    TEST_ASSERT_EQUAL_INT(ENGINE_MODULE_KREP, error.module);
    char text[256];
    VerbaLinea line = mmgr_line_over(text, EMBED_SIZEOF(text));
    TEST_ASSERT_TRUE(krep_refusal_said(&error, path, &line));
    TEST_ASSERT_EQUAL_STRING(said, text);
}

void test_a_crystal_with_0_in_the_head_is_refused_as_a_layout_not_known(void)
{
    layout_crystal_refused("zero.kcr", 0u, "a crystal in a layout that this reader does not know (its head holds 0, and this reader takes 1 to 2)");
}

void test_a_crystal_with_3_in_the_head_is_refused_as_later_than_the_reader(void)
{
    layout_crystal_refused("three.kcr", 3u, "a crystal of a later version than this reader (its head holds 3, and this reader takes 1 to 2)");
}

// The name of a refusal of the file `name` of the `count` bytes at `bytes`, from its head alone, must be `said`
static void layout_named(const char *name, const unsigned char *bytes, unsigned long long count, const char *said)
{
    char path[PATH_MAX_LEN];
    layout_path(name, path);
    layout_placed(path, bytes, count);
    char text[256];
    VerbaLinea line = mmgr_line_over(text, EMBED_SIZEOF(text));
    TEST_ASSERT_TRUE(krep_layout_said(path, &line));
    TEST_ASSERT_EQUAL_STRING(said, text);
}

void test_a_refusal_names_a_file_below_the_written_number_and_one_of_it(void)
{
    layout_named("named_one.kcr", s_layout_crystal_one, EMBED_SIZEOF(s_layout_crystal_one),
                 "a crystal of version 1 in a layout that this reader does not know, or a damaged one (its head holds "
                 "1, and this reader takes 1 to 2)");
    layout_named("named_two.kcr", s_layout_crystal, EMBED_SIZEOF(s_layout_crystal),
                 "a damaged crystal (its head holds 2, and this reader takes 1 to 2)");
    layout_named("named_one.kcs", s_layout_set_one, EMBED_SIZEOF(s_layout_set_one),
                 "a construction set of version 1 in a layout that this reader does not know, or a damaged one (its "
                 "head holds 1, and this reader takes 1 to 2)");
    layout_named("named_one.ksh", s_layout_shard_one, EMBED_SIZEOF(s_layout_shard_one),
                 "a shard of version 1 in a layout that this reader does not know, or a damaged one (its head holds 1, "
                 "and this reader takes 1 to 2)");
    layout_named("named.knf", s_layout_floor, EMBED_SIZEOF(s_layout_floor),
                 "a damaged noise floor (its head holds 1, and this reader takes 1)");
}

void test_a_file_with_no_head_gets_no_name(void)
{
    char path[PATH_MAX_LEN];
    layout_path("no_head.kcr", path);
    layout_placed(path, (const unsigned char *)"no head", 7ULL);
    char text[256] = "";
    VerbaLinea line = mmgr_line_over(text, EMBED_SIZEOF(text));
    TEST_ASSERT_FALSE(krep_layout_said(path, &line));
    TEST_ASSERT_EQUAL_UINT64(0ULL, line.at);
}

void test_a_fault_of_the_disk_gets_no_name(void)
{
    char path[PATH_MAX_LEN];
    layout_path("absent.kcr", path);
    EngineStream back;
    EngineSeal back_seal;
    EngineError error = layout_error();
    const KrepCrystalRequest read = {path, &back, &back_seal, &error};
    TEST_ASSERT_FALSE(krep_crystal_read(&read));
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_RESOURCE, error.type);
    char text[256] = "";
    VerbaLinea line = mmgr_line_over(text, EMBED_SIZEOF(text));
    TEST_ASSERT_FALSE(krep_refusal_said(&error, path, &line));
    TEST_ASSERT_EQUAL_UINT64(0ULL, line.at);
}

void test_a_fault_of_memory_gets_no_name(void)
{
    char path[PATH_MAX_LEN];
    layout_path("memory.kcr", path);
    layout_placed(path, s_layout_crystal, EMBED_SIZEOF(s_layout_crystal));
    EngineStream back;
    EngineSeal back_seal;
    EngineError error = layout_error();
    const KrepCrystalRequest read = {path, &back, &back_seal, &error};
    cli_unity_pool_filled(g_checks_owner);
    const int whole = krep_crystal_read(&read);
    cli_unity_pool_emptied();
    TEST_ASSERT_FALSE(whole);
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_RESOURCE, error.type);
    char text[256] = "";
    VerbaLinea line = mmgr_line_over(text, EMBED_SIZEOF(text));
    TEST_ASSERT_FALSE(krep_refusal_said(&error, path, &line));
    TEST_ASSERT_EQUAL_UINT64(0ULL, line.at);
}
