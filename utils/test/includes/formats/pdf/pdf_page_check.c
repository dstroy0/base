// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// pdf_page_check.c: each page that base draws from a PDF file (pdf_page.c) against the page that pdfium draws of it.
//
// pdf_page_files.py writes each case outside this tree: a file of one feature, and its pixels from pdfium. Two programs
// cover the edge of a shape by rules of their own. Thus the check compares the means of blocks of 8 by 8 pixels. The
// worst block and the mean over the page each have a bound.
//
// The run `damage` changes bytes of a small file in turn, and cuts the file at many lengths. The draw must come back
// from every one, and it must still draw the file as it was.
//
//     pdf_page_check cases <folder> <name> <width> <height> ...
//     pdf_page_check damage <folder> <name> <width> <height> ...
#include "formats/pdf/pdf.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"
#include "platform/platform_pool.h"

#include "cellularum_laboro/cellularum_laboro.h"

#define CHECK_BLOCK 8u
// the bounds of a page: the most that one block's mean may differ in one color, and the mean of all, of 255
#define CHECK_WORST 48u
#define CHECK_MEAN_TENTHS 40u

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

static unsigned int check_number(const char *text)
{
    unsigned int value = 0u;
    for (unsigned int at = 0u; (text[at] >= '0') && (text[at] <= '9'); at += 1u)
    {
        value = (value * 10u) + (unsigned int)(text[at] - '0');
    }
    return value;
}

// the difference of the means of the block at `left` and `top`, in the color that differs most
static unsigned int check_block(const Raster *raster, const unsigned char *expected, unsigned int left,
                                unsigned int top)
{
    long long sums[3] = {0LL, 0LL, 0LL};
    long long count = 0LL;
    for (unsigned int y = top; (y < (top + CHECK_BLOCK)) && (y < raster->height); y += 1u)
    {
        for (unsigned int x = left; (x < (left + CHECK_BLOCK)) && (x < raster->width); x += 1u)
        {
            const unsigned long long at = ((unsigned long long)y * raster->width) + x;
            const Color color = raster->pixels[at];
            sums[0] += (long long)RED_OF(color) - (long long)expected[3ULL * at];
            sums[1] += (long long)GREEN_OF(color) - (long long)expected[(3ULL * at) + 1ULL];
            sums[2] += (long long)BLUE_OF(color) - (long long)expected[(3ULL * at) + 2ULL];
            count += 1LL;
        }
    }
    unsigned int most = 0u;
    for (unsigned int part = 0u; part < 3u; part += 1u)
    {
        const long long sum = (sums[part] < 0LL) ? -sums[part] : sums[part];
        // the mean of differences of bytes is a byte
        most = ((unsigned int)(sum / count) > most) ? (unsigned int)(sum / count) : most;
    }
    return most;
}

static void check_page(const char *name, const Raster *raster, const unsigned char *expected)
{
    unsigned int worst = 0u;
    unsigned int worst_x = 0u;
    unsigned int worst_y = 0u;
    unsigned long long sum = 0ULL;
    unsigned long long blocks = 0ULL;
    for (unsigned int top = 0u; top < raster->height; top += CHECK_BLOCK)
    {
        for (unsigned int left = 0u; left < raster->width; left += CHECK_BLOCK)
        {
            const unsigned int one = check_block(raster, expected, left, top);
            worst_x = (one > worst) ? left : worst_x;
            worst_y = (one > worst) ? top : worst_y;
            worst = (one > worst) ? one : worst;
            sum += one;
            blocks += 1ULL;
        }
    }
    const unsigned int tenths = (unsigned int)((10ULL * sum) / blocks);
    const int near = (worst <= CHECK_WORST) && (tenths <= CHECK_MEAN_TENTHS);
    if (!near)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "  ");
        mmgr_line_put(out, name);
        mmgr_line_put(out, ": the worst block differs by ");
        mmgr_line_decimal(out, worst, 1u);
        mmgr_line_put(out, " at ");
        mmgr_line_decimal(out, worst_x, 1u);
        mmgr_line_ch(out, ' ');
        mmgr_line_decimal(out, worst_y, 1u);
        mmgr_line_put(out, ", the mean of all in tenths is ");
        mmgr_line_decimal(out, tenths, 1u);
        mmgr_line_ch(out, '\n');
        platform_line_out_ended();
    }
    check_line(name, "the page is near the one of pdfium", near);
}

// the page of base as <folder>/<name>.out, a word of 0xAARRGGBB for each pixel, for a look at a page that differs
static void check_kept(const char *folder, const char *name, const Raster *raster)
{
    char path[512];
    VerbaLinea line = mmgr_line_over(path, EMBED_SIZEOF(path));
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    mmgr_line_put(&line, ".out");
    (void)mmgr_line_finish(&line);
    (void)platform_file_written(path, raster->pixels,
                                (unsigned long long)raster->width * raster->height * EMBED_SIZEOF(Color));
}

static unsigned int check_drawn(const unsigned char *bytes, unsigned long long size, Raster *raster)
{
    return pdf_page(&(PdfCfg){.bytes = bytes, .size = size, .raster = raster, .owner = g_program_owner});
}

// the words that begin the object `number` of a file, into the text at `context`
static void check_begun(void *context, unsigned int number)
{
    VerbaLinea *const out = (VerbaLinea *)context;
    mmgr_line_decimal(out, number, 1u);
    mmgr_line_put(out, " 0 obj\n");
}

// the form that puts the page of the file into another file: its count of objects, then the same objects as text
static void check_form(const char *name, const unsigned char *bytes, unsigned long long size)
{
    unsigned int counted = 0u;
    unsigned int written = 0u;
    const unsigned long long room = (4ULL * size) + 65536ULL;
    char *const text =
        (char *)platform_cell_taken((embed_word)room, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    VerbaLinea out = mmgr_line_over(text, (embed_word)room);
    const unsigned int first = pdf_form(&(PdfCfg){
        .bytes = bytes, .size = size, .number = 10u, .first = 11u, .objects = &counted, .owner = g_program_owner});
    const unsigned int second = (text != EMBED_NULL) ? pdf_form(&(PdfCfg){.bytes = bytes,
                                                                          .size = size,
                                                                          .number = 10u,
                                                                          .first = 11u,
                                                                          .objects = &written,
                                                                          .out = &out,
                                                                          .begun = check_begun,
                                                                          .context = &out,
                                                                          .owner = g_program_owner})
                                                     : PDF_NO_CELL;
    check_line(name, "the page goes into a form of as many objects as the count says",
               (first == PDF_READ) && (second == PDF_READ) && (counted == written) && (out.at != 0u));
    platform_cell_released(text, platform_place_g_program_owner);
}

static void check_ran(const char *folder, const char *name, unsigned int width, unsigned int height, int damage)
{
    unsigned long long size = 0ULL;
    unsigned long long expected_bytes = 0ULL;
    unsigned char *const bytes = check_file(folder, name, ".pdf", &size);
    unsigned char *const expected = check_file(folder, name, ".rgb", &expected_bytes);
    Raster raster;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &raster, .bytes = EMBED_SIZEOF(raster), .val = 0);
    raster.width = width;
    raster.height = height;
    raster.pixels = (Color *)platform_cell_cleared((embed_word)width * height, EMBED_SIZEOF(Color),
                                                   platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const int ready = (bytes != EMBED_NULL) && (expected != EMBED_NULL) && (raster.pixels != EMBED_NULL) &&
                      (expected_bytes == (3ULL * width * height));
    check_line(name, "the file and its page are there", ready);
    if (ready && !damage)
    {
        PdfHead head = {0u, 0.0f, 0.0f};
        float sizes[2][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}};
        const unsigned int read = pdf_head(&(PdfCfg){
            .bytes = bytes, .size = size, .head = &head, .sizes = sizes, .sizes_most = 2u, .owner = g_program_owner});
        check_line(name, "the head gives the page's size",
                   (read == PDF_READ) && (head.pages >= 1u) && ((2.0f * head.width) == (float)width) &&
                       ((2.0f * head.height) == (float)height) && (sizes[0][0] == head.width) &&
                       (sizes[0][1] == head.height));
        check_line(name, "a page past the last is none",
                   pdf_head(&(PdfCfg){
                       .bytes = bytes, .size = size, .page = head.pages, .head = &head, .owner = g_program_owner}) ==
                       PDF_NO_PAGE);
        check_line(name, "the page draws", check_drawn(bytes, size, &raster) == PDF_READ);
        check_page(name, &raster, expected);
        check_kept(folder, name, &raster);
        check_form(name, bytes, size);
    }
    // a byte in 7 of a large file, and each byte of one below 4096
    const unsigned long long step = (size < 4096ULL) ? 1ULL : 7ULL;
    static const unsigned char s_changes[2] = {0x01u, 0x80u};
    for (unsigned long long at = 0ULL; ready && damage && (at < size); at += step)
    {
        for (unsigned int change = 0u; change < 2u; change += 1u)
        {
            bytes[at] ^= s_changes[change];
            (void)check_drawn(bytes, size, &raster);
            bytes[at] ^= s_changes[change];
        }
        (void)check_drawn(bytes, at, &raster);
    }
    if (ready && damage)
    {
        check_line(name, "the file as it was still draws", check_drawn(bytes, size, &raster) == PDF_READ);
        check_page(name, &raster, expected);
    }
    platform_cell_released(raster.pixels, platform_place_g_program_owner);
    platform_cell_released(expected, platform_place_g_program_owner);
    platform_cell_released(bytes, platform_place_g_program_owner);
}

int program_main(int count, char **words)
{
    const int damage = (count >= 3) && (words[1][0] == 'd');
    for (int at = 3; (at + 2) < count; at += 3)
    {
        check_ran(words[2], words[at], check_number(words[at + 1]), check_number(words[at + 2]), damage);
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  pdf_page_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return ((s_failed == 0u) && (s_passed != 0u)) ? 0 : 1;
}
