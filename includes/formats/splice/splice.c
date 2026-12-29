// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// splice.c: the side bytes of a file whose samples lie in one run, and the file written again from them (splice.h)
//
// A leaf's side bytes are a record of SPLICE_RECORD_WORDS words, each 8 bytes and low byte first. The file's bytes
// before the run and after it follow the record. Where the run is Deflate, the member's bytes before the samples and
// after them follow last. The side takes its shape from fits_side_taken (fits.c). The write takes the shape of
// dicom_member_write (dicom_read.c): the bytes before the run, the run, and the bytes after it
#include "splice.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "codecs/deflate/deflate.h"
#include "codecs/zip/zip.h"
#include "embed_types.h"
#include "endian/endian.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

#define SPLICE_CHECK(condition_, evacaddr_, error_, type_)                                                             \
    engine_error_check((condition_), (type_), ENGINE_MODULE_SPLICE, (unsigned int)__LINE__, (const void *)(evacaddr_), \
                       (error_))

// The words of a leaf's record. They are its flags, its element's bytes, the file's bytes kept and the run's place.
// Then come the member's bytes before and after the samples, zlib's settings, the rank, and a size for each axis
#define SPLICE_WORD_FLAGS 0u
#define SPLICE_WORD_ELEMENT 1u
#define SPLICE_WORD_KEPT 2u
#define SPLICE_WORD_RUN_AT 3u
#define SPLICE_WORD_BEFORE 4u
#define SPLICE_WORD_AFTER 5u
#define SPLICE_WORD_RECIPE 6u
#define SPLICE_WORD_RANK 7u
#define SPLICE_WORD_SIZES 8u
#define SPLICE_RECORD_WORDS (SPLICE_WORD_SIZES + ENGINE_ARRAY_RANK)
#define SPLICE_RECORD_BYTES (8ULL * SPLICE_RECORD_WORDS)

#define SPLICE_FLAG_SWAPPED 1ULL
#define SPLICE_FLAG_FORTRAN 2ULL
#define SPLICE_FLAG_DEFLATE 4ULL

// the bytes of the file that one read of the run's CRC-32 takes at most
#define SPLICE_CRC_BLOCK 16777216ULL

// the bytes of a gzip header that the parse reads at most: its fixed part, a full extra field, and room for its names
#define SPLICE_GZIP_HEAD 1048576ULL

static void splice_word_put(unsigned char *record, unsigned int word, unsigned long long value)
{
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = record + (8u * word), .val = value,
                     .width = MMGR_ENDIAN_64);
}

static unsigned long long splice_word(const unsigned char *record, unsigned int word)
{
    return EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = record + (8u * word), .width = MMGR_ENDIAN_64);
}

static int splice_fetched(const EngineIngestTools *tools, const char *path, unsigned long long offset,
                          unsigned long long bytes, unsigned char *out)
{
    if (bytes == 0ULL)
    {
        return 1;
    }
    const EngineFileRange range = {path, offset, bytes, out};
    const long long got = tools->read(&range);
    return (got >= 0LL) && ((unsigned long long)got == bytes);
}

// The product of the extent's sizes and its element's bytes, or 0 where it passes 63 bits
static unsigned long long splice_samples_bytes(const EngineArrayExtent *extent)
{
    unsigned long long product = extent->element_bytes;
    for (unsigned int axis = 0u; (product != 0ULL) && (axis < extent->rank); axis += 1u)
    {
        const unsigned long long size = extent->sizes[axis];
        product = ((size != 0ULL) && (product <= (0x7FFFFFFFFFFFFFFFULL / size))) ? (product * size) : 0ULL;
    }
    return product;
}

void splice_side_release(EngineSideBytes *side)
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

int splice_side_cells(const char *path, unsigned long long bytes, EngineSideBytes *side, EngineError *error)
{
    const char *const slash =
        EMBED_CALL(cellul.chr_last, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR, .byte = '/');
    const char *const back =
        EMBED_CALL(cellul.chr_last, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR, .byte = '\\');
    const char *const last = ((back != EMBED_NULL) && ((slash == EMBED_NULL) || (back > slash))) ? back : slash;
    const char *const name = (last != EMBED_NULL) ? (last + 1) : path;
    const unsigned long long name_length =
        EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = name, .cap = PLATFORM_TEXT_TO_TERMINATOR);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    // The side is a local of the ingest, which gives it back before its call returns. It outlasts this call, and so it
    // is on the persistent tier
    side->pixel_at = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->pixel_stored = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->byte_start = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->bytes = (unsigned char *)(((unsigned long long)(embed_word)bytes == bytes)
                                        ? platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                              PLATFORM_TIER_PERSISTENT)
                                        : EMBED_NULL);
    side->name_start = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->names = (char *)platform_cell_taken((embed_word)name_length + 1u, platform_place_g_program_owner,
                                              PLATFORM_TIER_PERSISTENT);
    side->member_crc = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_bytes = (unsigned long long *)platform_cell_cleared(
        2u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    if (!SPLICE_CHECK((side->pixel_at != EMBED_NULL) && (side->pixel_stored != EMBED_NULL) &&
                          (side->byte_start != EMBED_NULL) && (side->bytes != EMBED_NULL) &&
                          (side->name_start != EMBED_NULL) && (side->names != EMBED_NULL) &&
                          (side->member_crc != EMBED_NULL) && (side->member_bytes != EMBED_NULL),
                      side, error, ENGINE_ERROR_RESOURCE))
    {
        splice_side_release(side);
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = side->names, .src = name, .bytes = (embed_word)name_length);
    side->name_start[1] = name_length;
    side->byte_start[1] = bytes;
    side->leaves = 1ULL;
    return 1;
}

// The CRC-32 of the file's run of raw samples, read a block at a time into a cell of the temporary tier
static int splice_run_crc(const SpliceSource *source, unsigned long long crc_before, unsigned long long *crc,
                          EngineError *error)
{
    const unsigned long long block = (source->run_bytes < SPLICE_CRC_BLOCK) ? source->run_bytes : SPLICE_CRC_BLOCK;
    unsigned char *const cell = (unsigned char *)platform_cell_taken(
        (embed_word)block + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = SPLICE_CHECK(cell != EMBED_NULL, &cell, error, ENGINE_ERROR_RESOURCE);
    unsigned long long running = crc_before;
    for (unsigned long long at = 0ULL; ok && (at < source->run_bytes); at += block)
    {
        const unsigned long long bytes = ((source->run_bytes - at) < block) ? (source->run_bytes - at) : block;
        ok = SPLICE_CHECK(splice_fetched(source->tools, source->path, source->run_at + at, bytes, cell), source->path,
                          error, ENGINE_ERROR_REQUEST);
        running = ok ? zip_crc32_continue(running, cell, bytes) : running;
    }
    platform_cell_released(cell, platform_place_g_program_owner);
    *crc = running;
    return ok;
}

int splice_side_taken(const SpliceSource *source, EngineSideBytes *side, EngineError *error)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    const EngineArrayExtent *const extent = source->extent;
    const unsigned long long samples_bytes = splice_samples_bytes(extent);
    const int deflated = (source->inflated != EMBED_NULL);
    const unsigned long long before = deflated ? source->samples_at : 0ULL;
    int ok = SPLICE_CHECK((extent->rank != 0u) && (extent->rank <= ENGINE_ARRAY_RANK) && (samples_bytes != 0ULL) &&
                              (source->run_at <= source->file_bytes) &&
                              (source->run_bytes <= (source->file_bytes - source->run_at)) &&
                              (deflated ? ((source->samples_at <= source->inflated_bytes) &&
                                           (samples_bytes <= (source->inflated_bytes - source->samples_at)))
                                        : (source->run_bytes == samples_bytes)),
                          source, error, ENGINE_ERROR_REQUEST);
    if (!ok)
    {
        return 0;
    }
    // the writer turns an element of 1, 2, 4 or 8 bytes. Any other element leaves the side empty, and the file has no
    // bridge
    const unsigned long long element = extent->element_bytes;
    if ((element != 1ULL) && (element != 2ULL) && (element != 4ULL) && (element != 8ULL))
    {
        return 1;
    }
    const unsigned long long after = deflated ? (source->inflated_bytes - source->samples_at - samples_bytes) : 0ULL;
    // The whole run of Deflate: the search compares each setting's stream with it, and its CRC-32 counts it
    unsigned char *const run =
        deflated ? (unsigned char *)platform_cell_taken((embed_word)source->run_bytes + 1u,
                                                        platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                 : EMBED_NULL;
    ok = !deflated || (SPLICE_CHECK(run != EMBED_NULL, &run, error, ENGINE_ERROR_RESOURCE) &&
                       SPLICE_CHECK(splice_fetched(source->tools, source->path, source->run_at, source->run_bytes, run),
                                    source->path, error, ENGINE_ERROR_REQUEST));
    DeflateZlibRecipe recipe = {0u, 0u, 0u, 0u};
    const int written_again = ok && (!deflated || deflate_zlib_raw_found(source->inflated, source->inflated_bytes, run,
                                                                         source->run_bytes, &recipe));
    if (!ok || !written_again)
    {
        // a stream that no setting writes again leaves the side empty, and the file has no bridge
        platform_cell_released(run, platform_place_g_program_owner);
        return ok;
    }
    const unsigned long long kept = source->file_bytes - source->run_bytes;
    const unsigned long long bytes = SPLICE_RECORD_BYTES + kept + before + after;
    ok = splice_side_cells(source->path, bytes, side, error);
    unsigned char *const record = ok ? side->bytes : EMBED_NULL;
    unsigned char *const head = ok ? (side->bytes + SPLICE_RECORD_BYTES) : EMBED_NULL;
    const unsigned long long tail_at = source->run_at + source->run_bytes;
    ok = ok && SPLICE_CHECK(splice_fetched(source->tools, source->path, 0ULL, source->run_at, head) &&
                                splice_fetched(source->tools, source->path, tail_at, source->file_bytes - tail_at,
                                               head + source->run_at),
                            source->path, error, ENGINE_ERROR_REQUEST);
    unsigned long long crc = ok ? zip_crc32_continue(0ULL, head, source->run_at) : 0ULL;
    if (ok && deflated)
    {
        crc = zip_crc32_continue(crc, run, source->run_bytes);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = head + kept, .src = source->inflated, .bytes = (embed_word)before);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = head + kept + before,
                   .src = source->inflated + source->samples_at + samples_bytes, .bytes = (embed_word)after);
    }
    ok = ok && (deflated || splice_run_crc(source, crc, &crc, error));
    platform_cell_released(run, platform_place_g_program_owner);
    if (!ok)
    {
        splice_side_release(side);
        return 0;
    }
    crc = zip_crc32_continue(crc, head + source->run_at, source->file_bytes - tail_at);
    const unsigned long long flags = ((source->swapped != 0u) ? SPLICE_FLAG_SWAPPED : 0ULL) |
                                     ((source->fortran != 0u) ? SPLICE_FLAG_FORTRAN : 0ULL) |
                                     (deflated ? SPLICE_FLAG_DEFLATE : 0ULL);
    const unsigned long long settings =
        (unsigned long long)recipe.level | ((unsigned long long)recipe.memory_level << 8u) |
        ((unsigned long long)recipe.window_bits << 16u) | ((unsigned long long)recipe.strategy << 24u);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = record, .bytes = (embed_word)SPLICE_RECORD_BYTES, .val = 0);
    splice_word_put(record, SPLICE_WORD_FLAGS, flags);
    splice_word_put(record, SPLICE_WORD_ELEMENT, extent->element_bytes);
    splice_word_put(record, SPLICE_WORD_KEPT, kept);
    splice_word_put(record, SPLICE_WORD_RUN_AT, source->run_at);
    splice_word_put(record, SPLICE_WORD_BEFORE, before);
    splice_word_put(record, SPLICE_WORD_AFTER, after);
    splice_word_put(record, SPLICE_WORD_RECIPE, settings);
    splice_word_put(record, SPLICE_WORD_RANK, extent->rank);
    for (unsigned int axis = 0u; axis < extent->rank; axis += 1u)
    {
        splice_word_put(record, SPLICE_WORD_SIZES + axis, extent->sizes[axis]);
    }
    side->pixel_at[0] = source->run_at;
    side->pixel_stored[0] = flags;
    side->member_bytes[0] = source->file_bytes;
    side->member_crc[0] = crc;
    return 1;
}

int splice_gzip_run(const EngineIngestTools *tools, const char *path, unsigned long long member_at,
                    unsigned long long member_bytes, unsigned long long *run_at, unsigned long long *run_bytes)
{
    // the fixed header of 10 bytes and the trailer of 8 (RFC 1952, Section 2.3)
    if (member_bytes < 18ULL)
    {
        return 0;
    }
    const unsigned long long head_bytes = (member_bytes < SPLICE_GZIP_HEAD) ? member_bytes : SPLICE_GZIP_HEAD;
    // the header ends with this call: a cell of the temporary tier
    unsigned char *const head = (unsigned char *)platform_cell_taken(
        (embed_word)head_bytes, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = (head != EMBED_NULL) && splice_fetched(tools, path, member_at, head_bytes, head) && (head[0] == 0x1Fu) &&
             (head[1] == 0x8Bu) && (head[2] == 8u) && ((head[3] & 0xE0u) == 0u);
    const unsigned int flags = ok ? head[3] : 0u;
    unsigned long long at = 10ULL;
    if (ok && ((flags & 4u) != 0u))
    {
        // FEXTRA: two bytes of length, then that many bytes
        ok = (at + 2ULL) <= head_bytes;
        at +=
            ok ? (2ULL + EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = head + at, .width = MMGR_ENDIAN_16)) : 0ULL;
    }
    // FNAME and FCOMMENT: each a text that a zero ends
    for (unsigned int named = 0u; ok && (named < 2u); named += 1u)
    {
        if ((flags & ((named == 0u) ? 8u : 16u)) != 0u)
        {
            ok = at < head_bytes;
            const unsigned char *const ended =
                ok ? (const unsigned char *)EMBED_CALL(memor.chr, MemoriaCfg, .src = head + at, .val = 0,
                                                       .bytes = (embed_word)(head_bytes - at))
                   : EMBED_NULL;
            ok = ok && (ended != EMBED_NULL);
            at = ok ? ((unsigned long long)(ended - head) + 1ULL) : at;
        }
    }
    // FHCRC: two bytes of the header's CRC
    at += (ok && ((flags & 2u) != 0u)) ? 2ULL : 0ULL;
    platform_cell_released(head, platform_place_g_program_owner);
    ok = ok && ((at + 8ULL) <= member_bytes);
    *run_at = member_at + at;
    *run_bytes = ok ? (member_bytes - at - 8ULL) : 0ULL;
    return ok;
}

// The samples of the read, in C order and low byte first, put in the file's order and byte order at `to`
static void splice_samples_placed(const unsigned char *record, const unsigned char *pixels, unsigned long long bytes,
                                  unsigned char *to)
{
    const unsigned long long flags = splice_word(record, SPLICE_WORD_FLAGS);
    const unsigned long long element = splice_word(record, SPLICE_WORD_ELEMENT);
    if ((flags & SPLICE_FLAG_FORTRAN) == 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = to, .src = pixels, .bytes = (embed_word)bytes);
    }
    else
    {
        // The C order walks the last axis fastest, and the file's order the first. Each element goes to the place
        // whose stride of each axis is the product of the sizes before it
        const unsigned int rank = (unsigned int)splice_word(record, SPLICE_WORD_RANK);
        unsigned long long sizes[ENGINE_ARRAY_RANK];
        unsigned long long strides[ENGINE_ARRAY_RANK];
        unsigned long long index[ENGINE_ARRAY_RANK];
        unsigned long long stride = 1ULL;
        for (unsigned int axis = 0u; axis < rank; axis += 1u)
        {
            sizes[axis] = splice_word(record, SPLICE_WORD_SIZES + axis);
            strides[axis] = stride;
            index[axis] = 0ULL;
            stride *= sizes[axis];
        }
        unsigned long long place = 0ULL;
        for (unsigned long long from = 0ULL; from < bytes; from += element)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = to + (place * element), .src = pixels + from,
                       .bytes = (embed_word)element);
            for (unsigned int axis = rank; axis > 0u; axis -= 1u)
            {
                index[axis - 1u] += 1ULL;
                place += strides[axis - 1u];
                if (index[axis - 1u] < sizes[axis - 1u])
                {
                    break;
                }
                place -= index[axis - 1u] * strides[axis - 1u];
                index[axis - 1u] = 0ULL;
            }
        }
    }
    if (((flags & SPLICE_FLAG_SWAPPED) != 0ULL) && (element > 1ULL))
    {
        // Each element read low byte first and written high byte first: one step of the swap an element
        for (unsigned long long at = 0ULL; at < bytes; at += element)
        {
            const embed_u64 value =
                EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = to + at, .width = (mmgr_endian_width)element);
            (void)EMBED_CALL(magna_extremitas.wr, EndianCfg, .dst = to + at, .val = value,
                             .width = (mmgr_endian_width)element);
        }
    }
}

long long splice_member_write(const EngineSideBytes *side, unsigned long long leaf, const unsigned char *pixels,
                              unsigned long long pixel_bytes, unsigned char *out, unsigned long long capacity,
                              EngineError *error)
{
    if (!SPLICE_CHECK((side != EMBED_NULL) && (out != EMBED_NULL) && (pixels != EMBED_NULL) && (leaf < side->leaves),
                      side, error, ENGINE_ERROR_REQUEST))
    {
        return -1LL;
    }
    const unsigned long long start = side->byte_start[leaf];
    const unsigned long long held = side->byte_start[leaf + 1ULL] - start;
    const unsigned char *const record = side->bytes + start;
    if (!SPLICE_CHECK(held >= SPLICE_RECORD_BYTES, side, error, ENGINE_ERROR_LOGIC))
    {
        return -1LL;
    }
    const unsigned long long flags = splice_word(record, SPLICE_WORD_FLAGS);
    const unsigned long long element = splice_word(record, SPLICE_WORD_ELEMENT);
    const unsigned long long kept = splice_word(record, SPLICE_WORD_KEPT);
    const unsigned long long run_at = splice_word(record, SPLICE_WORD_RUN_AT);
    const unsigned long long before = splice_word(record, SPLICE_WORD_BEFORE);
    const unsigned long long after = splice_word(record, SPLICE_WORD_AFTER);
    const unsigned long long rank = splice_word(record, SPLICE_WORD_RANK);
    const unsigned long long whole = side->member_bytes[leaf];
    const int deflated = (flags & SPLICE_FLAG_DEFLATE) != 0ULL;
    // the record must name an element of 1, 2, 4 or 8 bytes, a rank the record holds, and bytes that the side holds
    const int shaped = ((element == 1ULL) || (element == 2ULL) || (element == 4ULL) || (element == 8ULL)) &&
                       (rank != 0ULL) && (rank <= ENGINE_ARRAY_RANK) && (run_at <= kept) && (kept <= whole) &&
                       (held == (SPLICE_RECORD_BYTES + kept + before + after)) && (whole <= capacity) &&
                       ((pixel_bytes % element) == 0ULL) && (deflated || ((kept + pixel_bytes) == whole));
    if (!SPLICE_CHECK(shaped, record, error, ENGINE_ERROR_LOGIC))
    {
        return -1LL;
    }
    const unsigned char *const head = record + SPLICE_RECORD_BYTES;
    const unsigned long long run_bytes = whole - kept;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = head, .bytes = (embed_word)run_at);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out + run_at + run_bytes, .src = head + run_at,
               .bytes = (embed_word)(kept - run_at));
    if (!deflated)
    {
        splice_samples_placed(record, pixels, pixel_bytes, out + run_at);
        return (long long)whole;
    }
    // The member as the read inflated it: its bytes before the samples, the samples, and its bytes after. It ends with
    // this call: a cell of the temporary tier
    const unsigned long long member_bytes = before + pixel_bytes + after;
    unsigned char *const member = (unsigned char *)platform_cell_taken(
        (embed_word)member_bytes + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    if (!SPLICE_CHECK(member != EMBED_NULL, &member, error, ENGINE_ERROR_RESOURCE))
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = member, .src = head + kept, .bytes = (embed_word)before);
    splice_samples_placed(record, pixels, pixel_bytes, member + before);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = member + before + pixel_bytes, .src = head + kept + before,
               .bytes = (embed_word)after);
    const unsigned long long settings = splice_word(record, SPLICE_WORD_RECIPE);
    const DeflateZlibRequest request = {member,
                                        member_bytes,
                                        out + run_at,
                                        run_bytes,
                                        EMBED_NULL,
                                        0ULL,
                                        {(unsigned int)(settings & 0xFFULL), (unsigned int)((settings >> 8u) & 0xFFULL),
                                         (unsigned int)((settings >> 16u) & 0xFFULL),
                                         (unsigned int)((settings >> 24u) & 0xFFULL)}};
    const long long written = deflate_zlib_raw_encode(&request);
    platform_cell_released(member, platform_place_g_program_owner);
    return SPLICE_CHECK((written >= 0LL) && ((unsigned long long)written == run_bytes), &written, error,
                        ENGINE_ERROR_LOGIC)
               ? (long long)whole
               : -1LL;
}
