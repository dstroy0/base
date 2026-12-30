// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// deflate_libdeflate_check.c: deflate_libdeflate_encode writes the streams of libdeflate 1.0 to 1.8 and 1.19 to 1.26
// byte for byte (deflate_libdeflate.c).
//
// The expected streams come from libdeflate itself, which deflate_libdeflate_vectors.py runs outside this tree, and
// none is in this source. Each input goes through every level, as a zlib stream and as a raw stream. The inputs take
// each size from 0 to 60 bytes, past every size below which a release stores its input. Others are a long run, random
// bytes past two windows, text, and image rows under Predictor 2. Then come long runs of two bytes, a repeat at the
// edge of a window, and a mix whose blocks split. Last come 400 bytes with no 3 bytes twice, words of 4 bytes in a
// random order, and a run of 302,000 bytes.
//
// deflate_libdeflate_found finds a recipe that writes each zlib stream again. A stream to match gives its bytes where
// it matches, and also where bytes follow it. A changed byte, a cut stream and a stream past the room for it each give
// their result. Settings out of range give an error.
//
//     utils/test/includes/codecs/deflate/deflate_libdeflate_check.sh <release>=<libdeflate.so> ...
#include "codecs/deflate/deflate.h"
#include "platform/platform.h"
#include "memoria_operor/memoria_operor.h"

#define CHECK_INPUTS_MAX 80u
// a record's head in streams.bin: the input's index, the level, the release, the raw flag, a pad and the stream's
// bytes
#define CHECK_RECORD_HEAD 16ULL
// the input of the stream checks past the vectors: the text, after the 61 short inputs and 3 others
#define CHECK_TEXT_INPUT 64u

static unsigned int s_passed;
static unsigned int s_failed;

static void check_line(const char *what, unsigned long long number, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, passed ? "  pass  " : "  FAIL  ");
    mmgr_line_put(out, what);
    mmgr_line_put(out, " ");
    mmgr_line_decimal(out, number, 1u);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

// The whole file at `path` in a cell of one byte more, so that an empty file has a cell too
static unsigned char *check_file(const char *path, unsigned long long *bytes)
{
    *bytes = 0ULL;
    if (!platform_file_size(path, bytes))
    {
        return EMBED_NULL;
    }
    // The bytes last past this call until program_main gives them back. No call below the caller holds that life: the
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

static unsigned long long check_word(const unsigned char *bytes, unsigned int count)
{
    unsigned long long value = 0ULL;
    for (unsigned int place = count; place > 0u; place -= 1u)
    {
        value = (value << 8u) | bytes[place - 1u];
    }
    return value;
}

static long long check_encode(const unsigned char *in, unsigned long long in_bytes, unsigned char *out,
                              unsigned long long capacity, const unsigned char *against,
                              unsigned long long against_bytes, DeflateLibdeflateRecipe recipe, unsigned int raw)
{
    const DeflateLibdeflateRequest request = {in, in_bytes, out, capacity, against, against_bytes, recipe};
    return (raw != 0u) ? deflate_libdeflate_raw_encode(&request) : deflate_libdeflate_encode(&request);
}

// 1 where the `bytes` at `left` and at `right` are the same
static unsigned int check_same(const unsigned char *left, const unsigned char *right, unsigned long long bytes)
{
    return EMBED_CALL(memor.cmp, MemoriaCfg, .src = left, .other = right, .bytes = (embed_word)bytes) == 0;
}

// 1 where deflate_libdeflate_found gives a recipe for the zlib stream, and that recipe writes the stream again
static unsigned int check_found(const unsigned char *in, unsigned long long in_bytes, const unsigned char *stream,
                                unsigned long long stream_bytes)
{
    DeflateLibdeflateRecipe recipe = {0u, 0u};
    if (deflate_libdeflate_found(in, in_bytes, stream, stream_bytes, &recipe) != 1)
    {
        return 0u;
    }
    const long long written = check_encode(in, in_bytes, EMBED_NULL, 0ULL, stream, stream_bytes, recipe, 0u);
    return (written >= 0LL) && ((unsigned long long)written == stream_bytes);
}

static void check_differs(unsigned int index, const unsigned char *head, const char *what)
{
    VerbaLinea *const line = platform_line_out();
    mmgr_line_put(line, "  ");
    mmgr_line_put(line, what);
    mmgr_line_put(line, ": input ");
    mmgr_line_decimal(line, index, 1u);
    mmgr_line_put(line, " at level ");
    mmgr_line_decimal(line, head[4], 1u);
    mmgr_line_put(line, ", release ");
    mmgr_line_decimal(line, head[5], 1u);
    mmgr_line_put(line, (head[6] != 0u) ? ", raw\n" : ", zlib\n");
    platform_line_out_ended();
}

// Every stream of streams.bin written again, and each input's count of streams that match. The file holds far more
// than the pool, and so the check reads one record at a time into `expected`
static void check_vectors(const unsigned char *const *inputs, const unsigned long long *input_bytes,
                          unsigned int input_count, const char *streams_path, unsigned char *out,
                          unsigned char *expected, unsigned long long capacity)
{
    unsigned long long matched[CHECK_INPUTS_MAX];
    unsigned long long found[CHECK_INPUTS_MAX];
    unsigned long long total[CHECK_INPUTS_MAX];
    unsigned long long zlib_total[CHECK_INPUTS_MAX];
    EMBED_CALL(memor.set, MemoriaCfg, .dst = matched, .bytes = EMBED_SIZEOF(matched), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = found, .bytes = EMBED_SIZEOF(found), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = total, .bytes = EMBED_SIZEOF(total), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = zlib_total, .bytes = EMBED_SIZEOF(zlib_total), .val = 0);
    unsigned long long streams_bytes = 0ULL;
    unsigned int whole = platform_file_size(streams_path, &streams_bytes) ? 1u : 0u;
    unsigned long long at = 0ULL;
    while (whole && (at < streams_bytes))
    {
        unsigned char head[CHECK_RECORD_HEAD] = {0};
        unsigned long long got = 0ULL;
        whole = ((streams_bytes - at) >= CHECK_RECORD_HEAD) &&
                platform_file_read_at(streams_path, at, head, CHECK_RECORD_HEAD, &got) && (got == CHECK_RECORD_HEAD);
        const unsigned long long length = whole ? check_word(&head[8], 8u) : 0ULL;
        // Explicit cast keeps the 4 bytes of the index
        const unsigned int index = (unsigned int)check_word(head, 4u);
        whole = whole && (length <= (streams_bytes - at - CHECK_RECORD_HEAD)) && (index < input_count) &&
                (length <= capacity) &&
                platform_file_read_at(streams_path, at + CHECK_RECORD_HEAD, expected, length, &got) && (got == length);
        if (!whole)
        {
            break;
        }
        const DeflateLibdeflateRecipe recipe = {head[4], head[5]};
        const unsigned int raw = head[6];
        const long long written =
            check_encode(inputs[index], input_bytes[index], out, capacity, EMBED_NULL, 0ULL, recipe, raw);
        const unsigned int same =
            (written >= 0LL) && ((unsigned long long)written == length) && check_same(out, expected, length);
        matched[index] += same ? 1ULL : 0ULL;
        total[index] += 1ULL;
        if (!same)
        {
            check_differs(index, head, "differs");
        }
        if (raw == 0u)
        {
            const unsigned int recipe_found = check_found(inputs[index], input_bytes[index], expected, length);
            found[index] += recipe_found ? 1ULL : 0ULL;
            zlib_total[index] += 1ULL;
            if (!recipe_found)
            {
                check_differs(index, head, "no recipe found");
            }
        }
        at += CHECK_RECORD_HEAD + length;
    }
    check_line("streams.bin reads to its end, every record whole: bytes", streams_bytes,
               whole && (at == streams_bytes));
    for (unsigned int index = 0u; index < input_count; index += 1u)
    {
        check_line("every stream of libdeflate written again byte for byte, input", index,
                   (total[index] != 0ULL) && (matched[index] == total[index]));
        check_line("a recipe found for every zlib stream of libdeflate, input", index,
                   (zlib_total[index] != 0ULL) && (found[index] == zlib_total[index]));
    }
}

// The stream to match, against the text at level 12: whole, with bytes after it, changed, cut, and past the room
// given
static void check_against(const unsigned char *text, unsigned long long text_bytes, unsigned char *out,
                          unsigned long long capacity, unsigned char *copy)
{
    const DeflateLibdeflateRecipe most = {DEFLATE_LIBDEFLATE_LEVEL_MOST, DEFLATE_LIBDEFLATE_RELEASE_1_7};
    const long long length = check_encode(text, text_bytes, out, capacity, EMBED_NULL, 0ULL, most, 0u);
    if ((length < 8LL) || (((unsigned long long)length + 3ULL) > capacity))
    {
        // Explicit cast shows an error of -1 as a large count, which the line marks as failed
        check_line("the text writes a stream to match: bytes", (unsigned long long)length, 0);
        return;
    }
    // Explicit cast keeps a count of 8 or more
    const unsigned long long bytes = (unsigned long long)length;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = copy, .src = out, .bytes = bytes);
    copy[bytes] = 0xA5u;
    copy[bytes + 1ULL] = 0x5Au;
    copy[bytes + 2ULL] = 0x00u;
    check_line("a stream that matches, with no output, gives its bytes:", bytes,
               check_encode(text, text_bytes, EMBED_NULL, 0ULL, copy, bytes, most, 0u) == length);
    check_line("a stream that matches with bytes after it gives its own bytes:", bytes,
               check_encode(text, text_bytes, EMBED_NULL, 0ULL, copy, bytes + 3ULL, most, 0u) == length);
    check_line("a stream cut by a byte differs: bytes", bytes - 1ULL,
               check_encode(text, text_bytes, EMBED_NULL, 0ULL, copy, bytes - 1ULL, most, 0u) == DEFLATE_ZLIB_DIFFERS);
    const unsigned long long places[3] = {2ULL, bytes / 2ULL, bytes - 1ULL};
    for (unsigned int place = 0u; place < 3u; place += 1u)
    {
        copy[places[place]] ^= 0x01u;
        check_line("a stream with a changed byte differs, at", places[place],
                   check_encode(text, text_bytes, EMBED_NULL, 0ULL, copy, bytes, most, 0u) == DEFLATE_ZLIB_DIFFERS);
        copy[places[place]] ^= 0x01u;
    }
    const DeflateLibdeflateRecipe fast = {DEFLATE_LIBDEFLATE_LEVEL_LEAST, DEFLATE_LIBDEFLATE_RELEASE_1_7};
    check_line("another level's stream differs from level 12's: bytes", bytes,
               check_encode(text, text_bytes, EMBED_NULL, 0ULL, copy, bytes, fast, 0u) == DEFLATE_ZLIB_DIFFERS);
    check_line("a stream past its room is an error: room", bytes - 1ULL,
               check_encode(text, text_bytes, out, bytes - 1ULL, EMBED_NULL, 0ULL, most, 0u) == ENGINE_BYTES_ERROR);
    check_line("a stream that just fits its room gives its bytes: room", bytes,
               check_encode(text, text_bytes, out, bytes, EMBED_NULL, 0ULL, most, 0u) == length);
    copy[bytes - 1ULL] ^= 0x01u;
    DeflateLibdeflateRecipe recipe = {0u, 0u};
    check_line("a changed stream has no recipe: bytes", bytes,
               deflate_libdeflate_found(text, text_bytes, copy, bytes, &recipe) == 0);
}

static void check_refusals(const unsigned char *text, unsigned long long text_bytes, unsigned char *out,
                           unsigned long long capacity)
{
    // the writer follows 1.19 at levels 2 to 9 alone
    const DeflateLibdeflateRecipe outside[6] = {
        {0u, DEFLATE_LIBDEFLATE_RELEASE_1_7},  {DEFLATE_LIBDEFLATE_LEVEL_MOST + 1u, DEFLATE_LIBDEFLATE_RELEASE_1_7},
        {6u, DEFLATE_LIBDEFLATE_RELEASES},     {6u, 4294967295u},
        {1u, DEFLATE_LIBDEFLATE_RELEASE_1_19}, {10u, DEFLATE_LIBDEFLATE_RELEASE_1_19}};
    for (unsigned int at = 0u; at < 6u; at += 1u)
    {
        check_line("settings out of range are an error, case", at,
                   check_encode(text, text_bytes, out, capacity, EMBED_NULL, 0ULL, outside[at], 0u) ==
                       ENGINE_BYTES_ERROR);
    }
    const DeflateLibdeflateRecipe usual = {7u, DEFLATE_LIBDEFLATE_RELEASE_1_7};
    check_line("no output and no stream to match is an error: bytes", text_bytes,
               check_encode(text, text_bytes, EMBED_NULL, 0ULL, EMBED_NULL, 0ULL, usual, 0u) == ENGINE_BYTES_ERROR);
    check_line("no input with bytes to read is an error: bytes", text_bytes,
               check_encode(EMBED_NULL, text_bytes, out, capacity, EMBED_NULL, 0ULL, usual, 0u) ==
                   ENGINE_BYTES_ERROR);
    check_line("no request is an error: bytes", 0ULL, deflate_libdeflate_encode(EMBED_NULL) == ENGINE_BYTES_ERROR);
    check_line("no recipe to fill finds none: bytes", text_bytes,
               deflate_libdeflate_found(text, text_bytes, out, capacity, EMBED_NULL) == 0);
}

int program_main(int count, char **words)
{
    if ((count < 3) || ((unsigned int)(count - 2) > CHECK_INPUTS_MAX))
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "usage: deflate_libdeflate_check <streams.bin> <in_0> <in_1> ...\n");
        platform_line_out_ended();
        return 2;
    }
    // Explicit cast keeps a count from 1 to CHECK_INPUTS_MAX
    const unsigned int input_count = (unsigned int)(count - 2);
    const unsigned char *inputs[CHECK_INPUTS_MAX];
    unsigned long long input_bytes[CHECK_INPUTS_MAX];
    unsigned long long largest = 0ULL;
    unsigned int read = 1u;
    for (unsigned int index = 0u; index < input_count; index += 1u)
    {
        inputs[index] = check_file(words[index + 2u], &input_bytes[index]);
        read &= (inputs[index] != EMBED_NULL) ? 1u : 0u;
        largest = (input_bytes[index] > largest) ? input_bytes[index] : largest;
    }
    // a stored block costs 5 bytes in 65535, and the stream's header and trailer 6
    const unsigned long long capacity = largest + (largest / 8ULL) + 1024ULL;
    unsigned char *const out =
        (unsigned char *)platform_cell_taken(capacity, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    unsigned char *const copy =
        (unsigned char *)platform_cell_taken(capacity, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    check_line("the inputs read: inputs", input_count, read && (out != EMBED_NULL) && (copy != EMBED_NULL));
    if (read && (out != EMBED_NULL) && (copy != EMBED_NULL) && (input_count > CHECK_TEXT_INPUT))
    {
        check_vectors(inputs, input_bytes, input_count, words[1], out, copy, capacity);
        check_against(inputs[CHECK_TEXT_INPUT], input_bytes[CHECK_TEXT_INPUT], out, capacity, copy);
        check_refusals(inputs[CHECK_TEXT_INPUT], input_bytes[CHECK_TEXT_INPUT], out, capacity);
    }
    platform_cell_released(copy, platform_place_g_program_owner);
    platform_cell_released(out, platform_place_g_program_owner);
    for (unsigned int index = 0u; index < input_count; index += 1u)
    {
        // Explicit cast gives back the cell that check_file took, which the checks read as constant
        platform_cell_released((void *)(embed_word)inputs[index], platform_place_g_program_owner);
    }
    VerbaLinea *const line = platform_line_out();
    mmgr_line_put(line, "  deflate_libdeflate_check: ");
    mmgr_line_decimal(line, s_passed + s_failed, 1u);
    mmgr_line_put(line, " checks, ");
    mmgr_line_decimal(line, s_failed, 1u);
    mmgr_line_put(line, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
