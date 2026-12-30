// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// tiff_values_check.c: each TIFF of tifffile reads to the samples of tifffile, and comes back byte for byte
// (tiff_read.c, tiff_bridge.c).
//
// tiff_values_files.py writes each case outside this tree: a TIFF and the raw samples that its read must give. The
// cases cover samples of 64 bits, and floating-point samples under Predictor 3. A changed sample gives another file.
//
//     tiff_values_check <folder> <name> ...
#include "codecs/inflate/inflate.h"
#include "codecs/zip/zip.h"
#include "codecs/zstd/zstd.h"
#include "formats/tiff/tiff.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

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

static unsigned char *check_file(const char *path, unsigned long long *bytes)
{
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

static void check_path(char *path, unsigned long long room, const char *folder, const char *name, const char *suffix)
{
    VerbaLinea line = mmgr_line_over(path, room);
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    mmgr_line_put(&line, suffix);
    (void)mmgr_line_finish(&line);
}

// The read, the samples and the bridge of one case. The array and the rebuilt file are cells of the temporary tier,
// which the case gives back before it returns
static void check_case(const char *folder, const char *name)
{
    char path[512];
    char raw_path[512];
    check_path(path, EMBED_SIZEOF(path), folder, name, ".tif");
    check_path(raw_path, EMBED_SIZEOF(raw_path), folder, name, ".raw");
    unsigned long long file_bytes = 0ULL;
    unsigned long long raw_bytes = 0ULL;
    unsigned char *const file = check_file(path, &file_bytes);
    unsigned char *const raw = check_file(raw_path, &raw_bytes);
    unsigned char *const out =
        (unsigned char *)platform_cell_taken(raw_bytes + 1ULL, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const rebuilt = (unsigned char *)platform_cell_taken(
        file_bytes + 1ULL, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    check_line(name, "the file and its samples read",
               (file != EMBED_NULL) && (raw != EMBED_NULL) && (out != EMBED_NULL) && (rebuilt != EMBED_NULL));
    EngineIngestTools tools;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &tools, .bytes = EMBED_SIZEOF(tools), .val = 0);
    tools.read = check_read;
    tools.size = check_size;
    tools.decode[ENGINE_CODEC_ZLIB] = inflate_zlib_decode;
    tools.decode[ENGINE_CODEC_ZSTD] = zstd_decode;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    const EngineDescribeRequest describe = {path, EMBED_NULL, &tools, &extent, &error};
    const int described = (file != EMBED_NULL) && (raw != EMBED_NULL) && (out != EMBED_NULL) &&
                          (rebuilt != EMBED_NULL) && (tiff_describe(&describe) == 0L);
    check_line(name, "the describe takes the file", described);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    long long got = -1LL;
    if (described)
    {
        // the read takes the whole of the first axis, c where the pixel holds more than one sample, or else y
        const EngineArrayRead read = {path, EMBED_NULL, &tools, &extent, 0ULL, extent.sizes[0],
                                      out,  raw_bytes,  &side,  &error};
        got = tiff_read(&read);
        check_line(name, "the read gives the samples that tifffile gave",
                   (got == (long long)raw_bytes) &&
                       (EMBED_CALL(memor.cmp, MemoriaCfg, .src = out, .other = raw, .bytes = raw_bytes) == 0));
    }
    if ((got > 0LL) && (side.leaves == 1ULL))
    {
        const long long written =
            tiff_member_write(&side, 0ULL, out, (unsigned long long)got, rebuilt, file_bytes, &error);
        check_line(name, "the bridge writes the file back byte for byte",
                   (written == (long long)file_bytes) &&
                       (EMBED_CALL(memor.cmp, MemoriaCfg, .src = rebuilt, .other = file, .bytes = file_bytes) == 0));
        out[(unsigned long long)got - 1ULL] ^= 1u;
        const long long changed =
            tiff_member_write(&side, 0ULL, out, (unsigned long long)got, rebuilt, file_bytes, &error);
        check_line(name, "a changed sample gives another file",
                   (changed < 0LL) ||
                       (EMBED_CALL(memor.cmp, MemoriaCfg, .src = rebuilt, .other = file, .bytes = file_bytes) != 0));
    }
    else
    {
        check_line(name, "the read keeps the side bytes of one file", 0);
    }
    check_side_release(&side);
    platform_cell_released(rebuilt, platform_place_g_program_owner);
    platform_cell_released(out, platform_place_g_program_owner);
    platform_cell_released(raw, platform_place_g_program_owner);
    platform_cell_released(file, platform_place_g_program_owner);
}

int program_main(int count, char **words)
{
    if (count < 3)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "usage: tiff_values_check <folder> <name> ...\n");
        platform_line_out_ended();
        return 2;
    }
    for (int at = 2; at < count; at += 1)
    {
        check_case(words[1], words[at]);
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  tiff_values_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
