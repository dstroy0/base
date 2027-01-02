// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// parquet_shard_check.c: the shard of a parquet file against the file. For each file that parquet_shard_files.py
// wrote, the check builds the construction set and reads each leaf whole, as a shard's member. The writer then codes
// the file again from the set and the leaves, and the file must come back byte for byte.
//
// A file whose name ends in _refused must have no construction set. Lanes with one byte changed must fail the
// writer's check of its CRC-32.
//
//     parquet_shard_check <folder> <name>...
#include "../../../../../includes/codecs/snappy/snappy.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "codecs/zstd/zstd.h"
#include "fault_calls.h"
#include "formats/parquet/parquet_internal.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

#define CHECK_PATH_BYTES 1024u
// the places of a file or of a construction set that change in a walk, at most
#define CHECK_PLACES 160u
// the path of no file. A reader keeps the last file that it opened, and a call on this path puts that file out
#define CHECK_GONE "-"

static unsigned int s_passed;
static unsigned int s_failed;

// 1 while a walk runs, whose refusals are no failure of the check
static int s_walks;
// The file that the reads take their bytes from while a walk runs, and its count of bytes
static unsigned char *s_file;
static unsigned long long s_file_bytes;

static void check_line(const char *name, const char *what, int passed)
{
    if (s_walks)
    {
        return;
    }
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

static long long check_read(const EngineFileRange *range)
{
    unsigned long long got = 0ULL;
    if (s_walks)
    {
        if (fault_read_comes() || (range->path[0] == '-') || (range->offset > s_file_bytes) ||
            (range->bytes > (s_file_bytes - range->offset)))
        {
            return -1LL;
        }
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = range->out, .src = s_file + range->offset,
                   .bytes = (embed_word)range->bytes);
        return (long long)range->bytes;
    }
    return platform_file_read_at(range->path, range->offset, range->out, range->bytes, &got) ? (long long)got : -1LL;
}

static long long check_size(const char *path)
{
    unsigned long long bytes = 0ULL;
    if (s_walks)
    {
        return ((path[0] == '-') || fault_read_comes()) ? -1LL : (long long)s_file_bytes;
    }
    return platform_file_size(path, &bytes) ? (long long)bytes : -1LL;
}

// an uncompressed body, its bytes as they are
static long long check_raw(const EngineBytesRequest *request)
{
    if (request->in_bytes > request->out_capacity)
    {
        return ENGINE_BYTES_ERROR;
    }
    if (request->in_bytes != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = request->out, .src = request->in,
                   .bytes = (embed_word)request->in_bytes);
    }
    return (long long)request->in_bytes;
}

static EngineIngestTools s_tools;

// the file that the writer gives back, a cell at the file's bytes
typedef struct
{
    unsigned char *bytes;
    unsigned long long count;
    unsigned long long written;
} CheckFile;

static int check_sink(void *context, unsigned long long at, const unsigned char *bytes, unsigned long long count)
{
    CheckFile *const file = (CheckFile *)context;
    if ((at > file->count) || (count > (file->count - at)))
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = file->bytes + at, .src = bytes, .bytes = (embed_word)count);
    file->written += count;
    return 1;
}

static void check_number(const char *name, const char *what, unsigned long long value, const char *after)
{
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "        ");
    mmgr_line_put(out, name);
    mmgr_line_put(out, ": ");
    mmgr_line_put(out, what);
    mmgr_line_decimal(out, value, 1u);
    mmgr_line_put(out, after);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

// The lanes of each leaf, read whole, handed to the writer in the schema's order. `damaged` changes one byte of the
// first leaf of more than one element. A leaf of one element can hold no value, and its byte is then a pad. The
// file's bytes from the writer, or -1
static long long check_written(const char *path, const char *name, const EngineSideBytes *side,
                               const ParquetFooter *footer, CheckFile *file, int damaged)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    ParquetShardWriter writer;
    file->written = 0ULL;
    if (parquet_shard_begun(&writer, side, &check_sink, file, &error) != 0L)
    {
        check_line(name, "the writer begins over the construction set", 0);
        return -1LL;
    }
    int ok = 1;
    int pending = damaged;
    for (unsigned int leaf = 0u; ok && (leaf < footer->leaf_count); leaf += 1u)
    {
        EngineArrayExtent extent;
        const EngineDescribeRequest describe = {path, footer->leaf[leaf].path, &s_tools, &extent, &error};
        ok = parquet_describe(&describe) == 0L;
        const unsigned long long bytes = ok ? ((unsigned long long)extent.element_bytes * extent.sizes[0]) : 0ULL;
        // the lanes end with this leaf: the temporary tier
        unsigned char *const lanes =
            ok ? (unsigned char *)platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                      PLATFORM_TIER_TEMPORARY)
               : EMBED_NULL;
        const EngineArrayRead read = {
            path, footer->leaf[leaf].path, &s_tools, &extent, 0ULL, extent.sizes[0], lanes, bytes, EMBED_NULL, &error};
        ok = (lanes != EMBED_NULL) && (parquet_read(&read) == (long long)bytes);
        if (!ok)
        {
            check_line(name, footer->leaf[leaf].path, 0);
        }
        if (ok && pending && (extent.sizes[0] > 1ULL))
        {
            lanes[0] ^= 0x01u;
            pending = 0;
        }
        ok = ok && (parquet_shard_leaf(&writer, lanes, bytes, &error) == 0L);
        platform_cell_released(lanes, platform_place_g_program_owner);
    }
    const long long ended = ok ? parquet_shard_ended(&writer, &error) : -1LL;
    parquet_shard_released(&writer);
    return ended;
}

static void check_side_released(EngineSideBytes *side)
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

// One file of the walks: its path, its bytes as they are, its footer and the room of the writer. `side` is the
// construction set that the walk over a set changes
typedef struct
{
    const char *path;
    const unsigned char *original;
    unsigned long long count;
    ParquetFooter *footer;
    CheckFile *file;
    EngineSideBytes *side;
} CheckRun;

// the writer over `side`, its leaves read from the file, against the bytes of the file
static int check_side_run(const CheckRun *one, const EngineSideBytes *side)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    if (!parquet_footer_read(&s_tools, one->path, one->footer, &error))
    {
        return FAULT_REFUSED;
    }
    if (check_written(one->path, "walk", side, one->footer, one->file, 0) < 0LL)
    {
        return FAULT_REFUSED;
    }
    return (EMBED_CALL(memor.cmp, MemoriaCfg, .src = one->file->bytes, .other = one->original,
                       .bytes = (embed_word)one->count) == 0)
               ? FAULT_RIGHT
               : FAULT_WRONG;
}

// the file that the reader keeps open, put out by a call on a path of no file
static void check_resident_out(void)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    const EngineDescribeRequest gone = {CHECK_GONE, CHECK_GONE, &s_tools, &extent, &error};
    (void)parquet_describe(&gone);
}

// the construction set of the file as it is now, and the writer over it
static int check_run(void *context)
{
    const CheckRun *const one = (const CheckRun *)context;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const ParquetShardRequest request = {one->path, &s_tools, &side, &error};
    int result = FAULT_REFUSED;
    if (parquet_shard_side(&request) == 0L)
    {
        result = check_side_run(one, &side);
    }
    check_side_released(&side);
    check_resident_out();
    return result;
}

// the writer over the construction set as it is now
static int check_set_run(void *context)
{
    const CheckRun *const one = (const CheckRun *)context;
    const int result = check_side_run(one, one->side);
    check_resident_out();
    return result;
}

// The walks of one file. Each cell and each read fails in turn. Then each byte of the file changes in turn, and each
// byte of its construction set
static void check_walks(const char *name, CheckRun *one)
{
    FaultWalk walk;
    unsigned char *const bytes = s_file;
    s_walks = 1;
    check_resident_out();
    const int faults = fault_walked(FAULT_EVERY, check_run, one, &walk) && (walk.calls != 0ULL);
    const int files = fault_altered(bytes, one->count, &s_file_bytes, CHECK_PLACES, 0, check_run, one, &walk);
    // the writer checks each page against its CRC-32. Thus a changed set never gives another file
    const int sets = fault_altered(one->side->bytes, one->side->byte_start[one->side->leaves], EMBED_NULL, CHECK_PLACES,
                                   1, check_set_run, one, &walk);
    s_walks = 0;
    check_line(name, "each cell and each read that fails gives a refusal and leaves no cell", faults);
    check_line(name, "a changed file is refused or comes back, and leaves no cell", files);
    check_line(name, "a changed construction set gives no other file", sets);
}

static void check_file(const char *folder, const char *name)
{
    char path[CHECK_PATH_BYTES];
    VerbaLinea line = mmgr_line_over(path, CHECK_PATH_BYTES);
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    mmgr_line_put(&line, ".parquet");
    (void)mmgr_line_finish(&line);
    const embed_word name_length =
        EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = name, .cap = PLATFORM_TEXT_TO_TERMINATOR);
    const int refused =
        (name_length >= 8u) && EMBED_CALL(cellul.eq, CatenaFinitaCfg, .src = name + name_length - 8u,
                                          .cap = PLATFORM_TEXT_TO_TERMINATOR, .other = "_refused", .ci = EMBED_FALSE);
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const ParquetShardRequest request = {path, &s_tools, &side, &error};
    const long built = parquet_shard_side(&request);
    if (refused)
    {
        check_line(name, "the file has no construction set", built != 0L);
        return;
    }
    check_line(name, "the construction set builds", built == 0L);
    if (built != 0L)
    {
        check_number(name, "the refusal's site ", error.site, "");
        return;
    }
    // the footer, the file and its copy end with this file: the temporary tier
    ParquetFooter *const footer = (ParquetFooter *)platform_cell_taken(
        EMBED_SIZEOF(ParquetFooter), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const unsigned long long bytes = side.member_bytes[0];
    unsigned char *const original = (unsigned char *)platform_cell_taken(
        (embed_word)bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    CheckFile file = {(unsigned char *)platform_cell_cleared((embed_word)bytes + 1u, 1u, platform_place_g_program_owner,
                                                             PLATFORM_TIER_TEMPORARY),
                      bytes, 0ULL};
    unsigned long long got = 0ULL;
    int ok = (footer != EMBED_NULL) && (original != EMBED_NULL) && (file.bytes != EMBED_NULL) &&
             parquet_footer_read(&s_tools, path, footer, &error) &&
             platform_file_read_at(path, 0ULL, original, bytes, &got) && (got == bytes);
    check_line(name, "the file and its footer read", ok);
    if (ok)
    {
        check_number(name, "file ", bytes, " bytes");
        check_number(name, "construction set ", side.byte_start[side.leaves], " bytes");
        const long long written = check_written(path, name, &side, footer, &file, 0);
        check_line(name, "the writer gives the file's bytes", (written == (long long)bytes) && (file.written == bytes));
        check_line(name, "the file comes back byte for byte",
                   (written == (long long)bytes) && (EMBED_CALL(memor.cmp, MemoriaCfg, .src = file.bytes,
                                                                .other = original, .bytes = (embed_word)bytes) == 0));
        check_line(name, "lanes with one byte changed fail the check",
                   check_written(path, name, &side, footer, &file, 1) < 0LL);
        // the walks read the file from a cell of their own, which they change in place
        s_file = (unsigned char *)platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                      PLATFORM_TIER_TEMPORARY);
        check_line(name, "the walks have room for the file", s_file != EMBED_NULL);
        if (s_file != EMBED_NULL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_file, .src = original, .bytes = (embed_word)bytes);
            s_file_bytes = bytes;
            CheckRun one = {path, original, bytes, footer, &file, &side};
            check_walks(name, &one);
        }
        platform_cell_released(s_file, platform_place_g_program_owner);
        s_file = EMBED_NULL;
    }
    platform_cell_released(file.bytes, platform_place_g_program_owner);
    platform_cell_released(original, platform_place_g_program_owner);
    platform_cell_released(footer, platform_place_g_program_owner);
    check_side_released(&side);
}

int program_main(int count, char **words)
{
    if (count < 3)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "usage: parquet_shard_check <folder> <name>...\n");
        platform_line_out_ended();
        return 2;
    }
    s_tools.read = check_read;
    s_tools.size = check_size;
    s_tools.decode[ENGINE_CODEC_RAW] = check_raw;
    s_tools.decode[ENGINE_CODEC_SNAPPY] = snappy_decode;
    s_tools.decode[ENGINE_CODEC_ZSTD] = zstd_decode;
    for (int word = 2; word < count; word += 1)
    {
        check_file(words[1], words[word]);
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  ");
    mmgr_line_decimal(out, s_passed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
