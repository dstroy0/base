// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// hdf5_read_check.c: each HDF5 file of libhdf5 reads to the samples that went into it, and comes back byte for byte
// (hdf5_read.c, hdf5_bridge.c).
//
// hdf5_read_files.py writes each case outside this tree. The check reads the whole dataset, then its middle rows alone,
// and writes the file again from the samples. A file that the reader does not take gives an error.
//
// The run `damage` changes each byte of a small file in turn, and cuts the file at each length. The reader must come
// back from every one with an error or with samples, and it must still read the file as it was.
//
//     hdf5_read_check cases <folder> <name> <member or -> <bridge, read or refuse> ...
//     hdf5_read_check damage <folder> <name> ...
#include "codecs/blosc/blosc.h"
#include "codecs/inflate/inflate.h"
#include "codecs/lz4/lz4.h"
#include "codecs/zstd/zstd.h"
#include "endian/endian.h"
#include "fault_calls.h"
#include "formats/hdf5/hdf5.h"
#include "formats/side_cells.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

#include "cellularum_laboro/cellularum_laboro.h"

// the places of a record that change in a walk, at most
#define CHECK_RECORD_PLACES 128u

static unsigned int s_passed;
static unsigned int s_failed;

static void check_line(const char *name, const char *what, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    if (!passed)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "  FAIL  ");
        mmgr_line_put(out, name);
        mmgr_line_put(out, ": ");
        mmgr_line_put(out, what);
        mmgr_line_ch(out, '\n');
        platform_line_out_ended();
    }
}

// The file that the reads take their bytes from: a cell of the check, which a damaged run changes in place
static unsigned char *s_file;
static unsigned long long s_file_bytes;

static long long check_read(const EngineFileRange *range)
{
    if (fault_read_comes() || (range->offset > s_file_bytes) || (range->bytes > (s_file_bytes - range->offset)))
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = range->out, .src = s_file + range->offset,
               .bytes = (embed_word)range->bytes);
    return (long long)range->bytes;
}

static long long check_size(const char *path)
{
    (void)path;
    return fault_read_comes() ? -1LL : (long long)s_file_bytes;
}

// a chunk of Blosc, whose streams go to the decoders of the tree
static long long check_blosc(const EngineBytesRequest *request)
{
    static const EngineBytesDecode s_streams[ENGINE_CODECS] = {[ENGINE_CODEC_ZSTD] = zstd_decode,
                                                               [ENGINE_CODEC_ZLIB] = inflate_zlib_decode,
                                                               [ENGINE_CODEC_LZ4] = lz4_block_decode,
                                                               [ENGINE_CODEC_BLOSCLZ] = blosclz_decode};
    const BloscDecodeRequest blosc = {*request, s_streams};
    return blosc_decode(&blosc);
}

static const EngineIngestTools s_tools = {.decode = {[ENGINE_CODEC_ZSTD] = zstd_decode,
                                                     [ENGINE_CODEC_ZLIB] = inflate_zlib_decode,
                                                     [ENGINE_CODEC_LZ4] = lz4_block_decode,
                                                     [ENGINE_CODEC_BLOSC] = check_blosc},
                                          .read = check_read,
                                          .size = check_size};

// the file at <folder>/<name><suffix> into a cell that the caller gives back, or EMBED_NULL
static unsigned char *check_file(const char *folder, const char *name, const char *suffix, unsigned long long *bytes)
{
    char path[512];
    VerbaLinea line = mmgr_line_over(path, EMBED_SIZEOF(path));
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    mmgr_line_put(&line, suffix);
    (void)mmgr_line_finish(&line);
    *bytes = 0ULL;
    if (!platform_file_size(path, bytes))
    {
        return EMBED_NULL;
    }
    // The bytes last past this call until the caller gives them back. No call below the caller holds that life: the
    // persistent tier
    unsigned char *const cell =
        (unsigned char *)platform_cell_taken(*bytes + 1ULL, platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    unsigned long long got = 0ULL;
    if ((cell == EMBED_NULL) || !platform_file_read_at(path, 0ULL, cell, *bytes, &got) || (got != *bytes))
    {
        platform_cell_released(cell, platform_place_g_program_owner);
        return EMBED_NULL;
    }
    return cell;
}

static int check_same(const unsigned char *one, const unsigned char *other, unsigned long long bytes)
{
    return EMBED_CALL(memor.cmp, MemoriaCfg, .src = one, .other = other, .bytes = (embed_word)bytes) == 0;
}

// The whole dataset into `out`, which has room for `room` bytes, and its side. The answer is the read's
static long long check_whole(const char *member, EngineArrayExtent *extent, unsigned char *out, unsigned long long room,
                             EngineSideBytes *side, EngineError *error)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = extent, .bytes = EMBED_SIZEOF(*extent), .val = 0);
    const EngineDescribeRequest describe = {"case", member, &s_tools, extent, error};
    if (hdf5_describe(&describe) != 0L)
    {
        return -1LL;
    }
    const EngineArrayRead read = {"case", member, &s_tools, extent, 0ULL, extent->sizes[0], out, room, side, error};
    return hdf5_read(&read);
}

// the file written again from its samples in `out`, and then from samples of which one changed
static void check_bridge(const char *name, const EngineSideBytes *side, unsigned char *out, unsigned long long bytes,
                         EngineError *error)
{
    unsigned char *const rebuilt = (unsigned char *)platform_cell_taken(
        (embed_word)s_file_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int held = (rebuilt != EMBED_NULL) && (side->leaves == 1ULL);
    check_line(name, "the read keeps the side bytes of one file", held);
    if (held)
    {
        const long long written = hdf5_member_write(side, 0ULL, out, bytes, rebuilt, s_file_bytes, error);
        check_line(name, "the bridge writes the file back byte for byte",
                   (written == (long long)s_file_bytes) && check_same(rebuilt, s_file, s_file_bytes));
        check_line(name, "a room too small for the file is an error",
                   hdf5_member_write(side, 0ULL, out, bytes, rebuilt, s_file_bytes - 1ULL, error) < 0LL);
        check_line(name, "samples of another size are an error",
                   hdf5_member_write(side, 0ULL, out, bytes - 1ULL, rebuilt, s_file_bytes, error) < 0LL);
        check_line(name, "a leaf past the side is an error",
                   hdf5_member_write(side, 1ULL, out, bytes, rebuilt, s_file_bytes, error) < 0LL);
        // A sample of a chunk that the file does not store has no byte there. Thus the change goes from place to place
        // until it meets a chunk that the file stores
        int differs = 0;
        for (unsigned long long part = 1ULL; !differs && (part < 16ULL); part += 1ULL)
        {
            const unsigned long long at = (bytes * part) / 16ULL;
            out[at] ^= 1u;
            const long long changed = hdf5_member_write(side, 0ULL, out, bytes, rebuilt, s_file_bytes, error);
            differs = (changed < 0LL) || !check_same(rebuilt, s_file, s_file_bytes);
            out[at] ^= 1u;
        }
        check_line(name, "a changed sample gives another file", differs);
    }
    platform_cell_released(rebuilt, platform_place_g_program_owner);
}

static void check_case(const char *folder, const char *name, const char *member, const char *outcome)
{
    unsigned long long raw_bytes = 0ULL;
    s_file = check_file(folder, name, ".h5", &s_file_bytes);
    unsigned char *const raw = check_file(folder, name, ".raw", &raw_bytes);
    unsigned char *const out = (unsigned char *)platform_cell_taken(
        (embed_word)raw_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int ready = (s_file != EMBED_NULL) && (raw != EMBED_NULL) && (out != EMBED_NULL);
    check_line(name, "the file and its samples are there", ready);
    if (ready)
    {
        const char *const asked = (member[0] == '-') ? EMBED_NULL : member;
        EngineArrayExtent extent;
        EngineSideBytes side;
        EngineError error;
        EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
        const long long got = check_whole(asked, &extent, out, raw_bytes, &side, &error);
        if (outcome[0] == 'r' && outcome[2] == 'f')
        {
            check_line(name, "the reader refuses the file", got < 0LL);
        }
        else
        {
            const int same = (got == (long long)raw_bytes) && check_same(out, raw, raw_bytes);
            check_line(name, "the read gives the samples that went in", same);
            // the middle rows alone, which end inside a chunk
            const unsigned long long row = (extent.sizes[0] != 0ULL) ? (raw_bytes / extent.sizes[0]) : 0ULL;
            const unsigned long long first = extent.sizes[0] / 3ULL;
            const unsigned long long end = (2ULL * extent.sizes[0] + 2ULL) / 3ULL;
            const EngineArrayRead rows = {"case", asked, &s_tools,  &extent,    first,
                                          end,    out,   raw_bytes, EMBED_NULL, &error};
            check_line(name, "the read of the middle rows gives them alone",
                       same && (hdf5_read(&rows) == (long long)((end - first) * row)) &&
                           check_same(out, raw + (first * row), (end - first) * row));
            const EngineArrayRead past = {"case", asked,     &s_tools,   &extent, first, extent.sizes[0] + 1ULL,
                                          out,    raw_bytes, EMBED_NULL, &error};
            check_line(name, "rows past the last are an error", hdf5_read(&past) < 0LL);
            const EngineArrayRead tight = {"case",          asked, &s_tools,         &extent,    0ULL,
                                           extent.sizes[0], out,   raw_bytes - 1ULL, EMBED_NULL, &error};
            check_line(name, "a room too small for the rows is an error", hdf5_read(&tight) < 0LL);
            extent.rank += 1u;
            const EngineArrayRead other = {"case",          asked, &s_tools,  &extent,    0ULL,
                                           extent.sizes[0], out,   raw_bytes, EMBED_NULL, &error};
            check_line(name, "an extent that is not the dataset's is an error", hdf5_read(&other) < 0LL);
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = raw, .bytes = (embed_word)raw_bytes);
            if (outcome[0] == 'b')
            {
                check_bridge(name, &side, out, raw_bytes, &error);
            }
        }
        side_cells_released(&side);
    }
    platform_cell_released(out, platform_place_g_program_owner);
    platform_cell_released(raw, platform_place_g_program_owner);
    platform_cell_released(s_file, platform_place_g_program_owner);
    s_file = EMBED_NULL;
}

// one read of the file as it is now: 1 where it came back with an error, or with no more bytes than the room
static int check_came_back(unsigned char *out, unsigned long long room)
{
    EngineArrayExtent extent;
    EngineSideBytes side;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    const long long got = check_whole(EMBED_NULL, &extent, out, room, &side, &error);
    side_cells_released(&side);
    return (got == -1LL) || ((got >= 0LL) && ((unsigned long long)got <= room));
}

static void check_damage(const char *folder, const char *name)
{
    unsigned long long raw_bytes = 0ULL;
    s_file = check_file(folder, name, ".h5", &s_file_bytes);
    unsigned char *const raw = check_file(folder, name, ".raw", &raw_bytes);
    unsigned char *const out = (unsigned char *)platform_cell_taken(
        (embed_word)raw_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int ready = (s_file != EMBED_NULL) && (raw != EMBED_NULL) && (out != EMBED_NULL);
    check_line(name, "the file and its samples are there", ready);
    if (ready)
    {
        static const unsigned char s_changes[4] = {0x01u, 0x02u, 0x80u, 0xFFu};
        int back = 1;
        for (unsigned long long at = 0ULL; back && (at < s_file_bytes); at += 1ULL)
        {
            for (unsigned int change = 0u; back && (change < 4u); change += 1u)
            {
                s_file[at] ^= s_changes[change];
                back = check_came_back(out, raw_bytes);
                s_file[at] ^= s_changes[change];
            }
        }
        check_line(name, "the reader comes back from each changed byte", back);
        // the largest values of 64 bits at each place: a size, a count or an address can lie at any of them
        static const unsigned long long s_claims[4] = {~0ULL, ~0ULL - 1ULL, 1ULL << 63u, (1ULL << 63u) - 1ULL};
        for (unsigned long long at = 0ULL; back && ((at + 8ULL) <= s_file_bytes); at += 1ULL)
        {
            unsigned char good[8];
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = good, .src = s_file + at, .bytes = 8u);
            for (unsigned int claim = 0u; back && (claim < 4u); claim += 1u)
            {
                (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = s_file + at, .val = s_claims[claim],
                                 .width = MMGR_ENDIAN_64);
                back = check_came_back(out, raw_bytes);
            }
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_file + at, .src = good, .bytes = 8u);
        }
        check_line(name, "the reader comes back from the largest number at each place", back);
        const unsigned long long whole = s_file_bytes;
        for (unsigned long long length = 0ULL; back && (length < whole); length += 1ULL)
        {
            s_file_bytes = length;
            back = check_came_back(out, raw_bytes);
        }
        s_file_bytes = whole;
        check_line(name, "the reader comes back from each cut", back);
        EngineArrayExtent extent;
        EngineSideBytes side;
        EngineError error;
        EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
        const long long got = check_whole(EMBED_NULL, &extent, out, raw_bytes, &side, &error);
        check_line(name, "the file as it was still reads",
                   (got == (long long)raw_bytes) && check_same(out, raw, raw_bytes));
        side_cells_released(&side);
    }
    platform_cell_released(out, platform_place_g_program_owner);
    platform_cell_released(raw, platform_place_g_program_owner);
    platform_cell_released(s_file, platform_place_g_program_owner);
    s_file = EMBED_NULL;
}

// One case of the walks: its dataset, its samples, and the cells that a run reads and writes into. `bridged` is 1 where
// the file comes back from its samples
typedef struct
{
    const char *member;
    const unsigned char *raw;
    unsigned long long raw_bytes;
    unsigned char *out;
    unsigned char *rebuilt;
    const EngineSideBytes *side;
    int bridged;
} CheckRun;

// the file written from the samples by `side`, against the file
static int check_rebuilt(const CheckRun *one, const EngineSideBytes *side)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    const long long written =
        hdf5_member_write(side, 0ULL, one->raw, one->raw_bytes, one->rebuilt, s_file_bytes, &error);
    if (written < 0LL)
    {
        return FAULT_REFUSED;
    }
    return ((written == (long long)s_file_bytes) && check_same(one->rebuilt, s_file, s_file_bytes)) ? FAULT_RIGHT
                                                                                                    : FAULT_WRONG;
}

// the read of a case with its side, and then its bridge
static int check_run(void *context)
{
    const CheckRun *const one = (const CheckRun *)context;
    EngineArrayExtent extent;
    EngineSideBytes side;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    const long long got = check_whole(one->member, &extent, one->out, one->raw_bytes, &side, &error);
    int result = FAULT_REFUSED;
    if (got >= 0LL)
    {
        result = ((got == (long long)one->raw_bytes) && check_same(one->out, one->raw, one->raw_bytes)) ? FAULT_RIGHT
                                                                                                        : FAULT_WRONG;
    }
    if ((result == FAULT_RIGHT) && one->bridged && (side.leaves != 0ULL))
    {
        result = check_rebuilt(one, &side);
    }
    side_cells_released(&side);
    return result;
}

// the bridge alone, from the side of the case as it is now
static int check_record_run(void *context)
{
    const CheckRun *const one = (const CheckRun *)context;
    return check_rebuilt(one, one->side);
}

// The walks of one case. Each cell and each read fails in turn. Then each byte of the side changes in turn, and the
// bridge refuses it or comes back
static void check_faults(const char *folder, const char *name, const char *member, const char *outcome)
{
    unsigned long long raw_bytes = 0ULL;
    if ((outcome[0] == 'r') && (outcome[2] == 'f'))
    {
        return;
    }
    s_file = check_file(folder, name, ".h5", &s_file_bytes);
    unsigned char *const raw = check_file(folder, name, ".raw", &raw_bytes);
    unsigned char *const out = (unsigned char *)platform_cell_taken(
        (embed_word)raw_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const rebuilt = (unsigned char *)platform_cell_taken(
        (embed_word)s_file_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int ready = (s_file != EMBED_NULL) && (raw != EMBED_NULL) && (out != EMBED_NULL) && (rebuilt != EMBED_NULL);
    check_line(name, "the file and its samples are there", ready);
    if (ready)
    {
        EngineArrayExtent extent;
        EngineSideBytes side;
        EngineError error;
        EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
        CheckRun one = {
            (member[0] == '-') ? EMBED_NULL : member, raw, raw_bytes, out, rebuilt, &side, outcome[0] == 'b'};
        FaultWalk walk;
        check_line(name, "each cell and each read that fails gives a refusal and leaves no cell",
                   fault_walked(FAULT_EVERY, check_run, &one, &walk) && (walk.calls != 0ULL));
        if (one.bridged && (check_whole(one.member, &extent, out, raw_bytes, &side, &error) >= 0LL))
        {
            check_line(name, "the bridge refuses a changed record or comes back from it",
                       fault_altered(side.bytes, side.byte_start[1], EMBED_NULL, CHECK_RECORD_PLACES, 0,
                                     check_record_run, &one, &walk));
            side_cells_released(&side);
        }
    }
    platform_cell_released(rebuilt, platform_place_g_program_owner);
    platform_cell_released(out, platform_place_g_program_owner);
    platform_cell_released(raw, platform_place_g_program_owner);
    platform_cell_released(s_file, platform_place_g_program_owner);
    s_file = EMBED_NULL;
}

int program_main(int count, char **words)
{
    const int faults = (count >= 3) && (words[1][0] == 'f');
    const int cases = faults || ((count >= 3) && (words[1][0] == 'c'));
    for (int at = 3; cases && ((at + 2) < count); at += 3)
    {
        if (faults)
        {
            check_faults(words[2], words[at], words[at + 1], words[at + 2]);
        }
        else
        {
            check_case(words[2], words[at], words[at + 1], words[at + 2]);
        }
    }
    for (int at = 3; !cases && (at < count); at += 1)
    {
        check_damage(words[2], words[at]);
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  hdf5_read_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return ((s_failed == 0u) && (s_passed != 0u)) ? 0 : 1;
}
