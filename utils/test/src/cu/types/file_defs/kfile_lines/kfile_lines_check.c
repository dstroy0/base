// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// kfile_lines_check.c: the lines of a k-file checked against kfile_lines.h. Each case gives the lines that a file must
// hold, with each who code written out.
//
// The cases read a file on the disk, an empty file, and a file that does not exist. They add, replace and let go lines,
// and try each edit that the file refuses. They walk the lines forward, back, and after an edit.
//
// The cases of a who read the who in force, put lines by a who, and write a file again. Other cases find the block of
// another language, cut a text into its lines, and fill a table. After the run, a file reads and takes no edit.
//
//     kfile_lines_check <folder>          in a query run (qry_run.sh), the folder within the top of the tree
//     kfile_lines_check <folder> alone    after that run ended
#include "file_defs/kfile_lines/kfile_lines.h"
#include "file_defs/klang/klang.h"
#include "platform/owners.h"
#include "platform/platform.h"

#include "cellularum_laboro/cellularum_laboro.h"
#include "memoria_operor/memoria_operor.h"
#include "verba_scribo/verba_scribo.h"

// the lines of the file that the walks read, more than two windows of a walk
#define CHECK_WALK_LINES 3000u

#define CHECK_LINES(...)                                                                                               \
    (const char *const[]){__VA_ARGS__}, (unsigned int)(sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *))

// three whos, and the who line of each
static const Who s_a = {1u, 2u, 3u, 4ULL};
static const Who s_b = {5u, 6u, 7u, 8ULL};
static const Who s_c = {9u, 10u, 11u, 12ULL};
#define WHO_A "who 00010002000300000000000000000004"
#define WHO_B "who 00050006000700000000000000000008"
#define WHO_C "who 0009000a000b0000000000000000000c"

static unsigned int s_checks = 0u;
static unsigned int s_failed = 0u;

static char s_path[PLATFORM_PATH_BYTES];
static unsigned char s_bytes[1u << 16u];
static char s_long[KFILE_LINE_BYTES + 1u];
static KfileLines s_file;
static KfileLinesWalk s_walk;

static void check_that(int passed, const char *what)
{
    s_checks += 1u;
    if (passed == 0)
    {
        s_failed += 1u;
        VerbaLinea *const output_line = platform_line_out();
        mmgr_line_put(output_line, "  FAILED: ");
        mmgr_line_put(output_line, what);
        mmgr_line_ch(output_line, '\n');
        platform_line_out_ended();
    }
}

static embed_word length_of(const char *text)
{
    return EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = text, .cap = PLATFORM_TEXT_TO_TERMINATOR);
}

static int same_text(const char *one, const char *other)
{
    return (one != EMBED_NULL) && EMBED_CALL(cellul.eq, CatenaFinitaCfg, .src = one, .cap = PLATFORM_TEXT_TO_TERMINATOR,
                                             .other = other, .ci = EMBED_FALSE);
}

// the path of the file `leaf` in `folder`, into s_path
static const char *path_of(const char *folder, const char *leaf)
{
    VerbaLinea line = mmgr_line_over(s_path, EMBED_SIZEOF(s_path));
    mmgr_line_put(&line, folder);
    mmgr_line_put(&line, "/kfile_lines_check_");
    mmgr_line_put(&line, leaf);
    (void)mmgr_line_finish(&line);
    return s_path;
}

// 1 where `file` holds exactly the `count` lines at `lines`
static int holds(KfileLines *file, const char *const *lines, unsigned int count)
{
    int same = file->lines == count;
    for (unsigned int at = 0u; same && (at < count); at += 1u)
    {
        same = same_text(kfile_lines_line(file, &s_walk, at), lines[at]);
    }
    kfile_lines_walk_end(&s_walk);
    return same;
}

// s_file made again, and the `count` lines at `lines` put in it
static int made(const char *const *lines, unsigned int count)
{
    kfile_lines_free(&s_file);
    return kfile_lines_replaced(&s_file, 0u, 0u, lines, count);
}

// 1 where the file at `path`, as the run stores it, holds the bytes of `text` and no other
static int stored(const char *path, const char *text)
{
    const unsigned char *blob = EMBED_NULL;
    unsigned long long size = 0ULL;
    return qry_member_file_blob(path, &blob, &size) && (size == length_of(text)) &&
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = blob, .other = text, .bytes = (embed_word)size) == 0);
}

static void check_read(const char *folder)
{
    check_that(kfile_lines_read(&s_file, path_of(folder, "none.txt")) && (s_file.lines == 0u) &&
                   (kfile_lines_line(&s_file, &s_walk, 0u) == EMBED_NULL),
               "a file that does not exist reads as no lines");

    const char *path = path_of(folder, "open.txt");
    check_that(platform_file_written(path, "one\n\nthree", 10ULL) && kfile_lines_read(&s_file, path) &&
                   holds(&s_file, CHECK_LINES("one", "", "three")),
               "a file whose last line has no newline reads as its lines, an empty one too");
    check_that((kfile_lines_write_by(&s_file, path, s_a) == 1) && stored(path, "one\n\nthree\n"),
               "a file written whole ends its last line");
    check_that(kfile_lines_line_add(&s_file, "four") && (kfile_lines_write_by(&s_file, path, s_a) == 1) &&
                   kfile_lines_read(&s_file, path) && holds(&s_file, CHECK_LINES("one", "", "three", "four")),
               "a second write of a file is the one that the run stores");

    path = path_of(folder, "empty.txt");
    check_that(platform_file_written(path, "", 0ULL) && kfile_lines_read(&s_file, path) && (s_file.lines == 0u) &&
                   kfile_lines_line_add(&s_file, "first") && holds(&s_file, CHECK_LINES("first")),
               "an empty file has no lines, and takes its first");

    path = path_of(folder, "returns.txt");
    check_that(platform_file_written(path, "one\r\ntwo\n", 9ULL) && kfile_lines_read(&s_file, path) &&
                   kfile_lines_line_add(&s_file, "three") && kfile_lines_write_by(&s_file, path, s_a) &&
                   stored(path, "one\ntwo\nthree\n"),
               "a file written whole ends each line in a newline alone, a line that ended in a return too");
    check_that(made(CHECK_LINES("line")) && !kfile_lines_write_by(&s_file, "/kfile_lines_check_outside.txt", s_a),
               "a file outside the tree is not written");
}

static void check_edits(void)
{
    check_that(made(CHECK_LINES("a", "b", "c")) && holds(&s_file, CHECK_LINES("a", "b", "c")),
               "a file that is not open takes lines");
    check_that(kfile_lines_replaced(&s_file, 1u, 2u, CHECK_LINES("x", "y")) &&
                   holds(&s_file, CHECK_LINES("a", "x", "y", "c")),
               "two lines go in the place of one");
    check_that(kfile_lines_line_replaced(&s_file, 3u, "z") && kfile_lines_line_drop(&s_file, 0u) &&
                   holds(&s_file, CHECK_LINES("x", "y", "z")),
               "a line is replaced, and a line is let go");
    check_that(!kfile_lines_replaced(&s_file, 2u, 1u, CHECK_LINES("n")) &&
                   !kfile_lines_replaced(&s_file, 0u, 4u, CHECK_LINES("n")) &&
                   !kfile_lines_line_replaced(&s_file, 3u, "n") && !kfile_lines_line_drop(&s_file, 3u) &&
                   holds(&s_file, CHECK_LINES("x", "y", "z")),
               "an edit outside the lines is refused, and the file stays as it was");
    check_that(!kfile_lines_line_add(&s_file, "two\nlines") && !kfile_lines_line_add(&s_file, s_long) &&
                   holds(&s_file, CHECK_LINES("x", "y", "z")),
               "a line that holds a newline is refused, and so is a line past the bound");
    check_that(kfile_lines_line_add(&s_file, &s_long[1]) &&
                   same_text(kfile_lines_line(&s_file, &s_walk, 3u), &s_long[1]),
               "a line at the bound goes in and reads back");
    kfile_lines_walk_end(&s_walk);
}

// 1 where the line at `at` of the file of the walks is its own number
static int walked(unsigned int at)
{
    char number[24];
    VerbaLinea line = mmgr_line_over(number, EMBED_SIZEOF(number));
    mmgr_line_decimal(&line, at, 1u);
    (void)mmgr_line_finish(&line);
    return same_text(kfile_lines_line(&s_file, &s_walk, at), number);
}

static void check_walk(const char *folder)
{
    const char *const path = path_of(folder, "walk.txt");
    VerbaLinea text = mmgr_line_over((char *)s_bytes, EMBED_SIZEOF(s_bytes));
    for (unsigned int at = 0u; at < CHECK_WALK_LINES; at += 1u)
    {
        mmgr_line_decimal(&text, at, 1u);
        mmgr_line_ch(&text, '\n');
    }
    const embed_word size = mmgr_line_finish(&text);
    check_that((size != 0u) && platform_file_written(path, s_bytes, size) && kfile_lines_read(&s_file, path) &&
                   (s_file.lines == CHECK_WALK_LINES),
               "a file of more than two windows has its count of lines");
    int same = 1;
    for (unsigned int at = 0u; at < CHECK_WALK_LINES; at += 1u)
    {
        same = same && walked(at);
    }
    check_that(same, "a walk forward reads each line");
    for (unsigned int at = CHECK_WALK_LINES; at != 0u; at -= 1u)
    {
        same = same && walked(at - 1u);
    }
    check_that(same, "a walk back reads each line");
    check_that(walked(2500u) && walked(7u) && walked(2999u) &&
                   (kfile_lines_line(&s_file, &s_walk, CHECK_WALK_LINES) == EMBED_NULL),
               "a walk that jumps reads each line, and none past the last");
    check_that(walked(10u) && kfile_lines_line_drop(&s_file, 10u) &&
                   same_text(kfile_lines_line(&s_file, &s_walk, 10u), "11"),
               "a walk that an edit follows reads the line that is there then");
    kfile_lines_walk_end(&s_walk);
}

static void check_who_lines(void)
{
    Who who = {0u, 0u, 0u, 0ULL};
    int has_who = 1;
    check_that(kfile_lines_who_line("who -", &who, &has_who) && !has_who, "`who -` is a who line of no who");
    check_that(kfile_lines_who_line(WHO_C, &who, &has_who) && has_who && (who.source == 9u) && (who.line == 10u) &&
                   (who.program == 11u) && (who.time == 12ULL),
               "a who line gives its who");
    check_that(!kfile_lines_who_line(WHO_C "0", &who, &has_who) && !kfile_lines_who_line("who is it", &who, &has_who) &&
                   !kfile_lines_who_line("whole", &who, &has_who),
               "a line with a longer code, with no code, or with another word is no who line");

    check_that(made(CHECK_LINES("x", WHO_A, "y", "who -", "z")) && !kfile_lines_who_at(&s_file, 0u, &who) &&
                   !kfile_lines_who_at(&s_file, 1u, &who),
               "no who is in force before the first who line");
    check_that(kfile_lines_who_at(&s_file, 2u, &who) && (who.source == 1u) && (who.time == 4ULL) &&
                   kfile_lines_who_at(&s_file, 3u, &who) && !kfile_lines_who_at(&s_file, 4u, &who) &&
                   !kfile_lines_who_at(&s_file, 99u, &who),
               "a who line is in force up to the next one, and `who -` ends it");
}

static void check_put(void)
{
    check_that(made(CHECK_LINES(WHO_A, "a1", "a2")) &&
                   (kfile_lines_put_by(&s_file, 2u, CHECK_LINES("new"), (Who){1u, 2u, 3u, 99ULL}) == 1u) &&
                   holds(&s_file, CHECK_LINES(WHO_A, "a1", "new", "a2")),
               "a put by the who in force, at another time, adds no who line");
    check_that(made(CHECK_LINES(WHO_A, "a1", "a2")) &&
                   (kfile_lines_put_by(&s_file, 2u, CHECK_LINES("n1", "n2"), s_b) == 4u) &&
                   holds(&s_file, CHECK_LINES(WHO_A, "a1", WHO_B, "n1", "n2", WHO_A, "a2")),
               "a put by another who names it, and then the who that was in force");
    check_that((kfile_lines_put_by(&s_file, 99u, CHECK_LINES("last"), s_c) == 2u) &&
                   holds(&s_file, CHECK_LINES(WHO_A, "a1", WHO_B, "n1", "n2", WHO_A, "a2", WHO_C, "last")),
               "a put past the last line goes after it, with no who line at the end");
    check_that(made(CHECK_LINES("p", "q")) && (kfile_lines_put_by(&s_file, 1u, CHECK_LINES("new"), s_a) == 3u) &&
                   holds(&s_file, CHECK_LINES("p", WHO_A, "new", "who -", "q")),
               "a put between lines of no who ends its who after it");
    check_that(made(CHECK_LINES("p", WHO_A, "q")) && (kfile_lines_put_by(&s_file, 1u, CHECK_LINES("new"), s_b) == 2u) &&
                   holds(&s_file, CHECK_LINES("p", WHO_B, "new", WHO_A, "q")),
               "a put before a who line needs no other after it");
    static const Who others[3] = {{8u, 2u, 3u, 4ULL}, {1u, 8u, 3u, 4ULL}, {1u, 2u, 8u, 4ULL}};
    int named = 1;
    for (unsigned int each = 0u; each < 3u; each += 1u)
    {
        named = named && made(CHECK_LINES(WHO_A, "a")) &&
                (kfile_lines_put_by(&s_file, 2u, CHECK_LINES("new"), others[each]) == 2u);
    }
    check_that(named, "a who of another source, another line or another program is another who");
    check_that((kfile_lines_put_by(&s_file, 0u, CHECK_LINES("two\nlines"), s_b) == 0u) && (s_file.lines == 4u),
               "a put of a line that is refused puts nothing");
}

static void check_tidied(void)
{
    check_that(made(CHECK_LINES(WHO_A, WHO_B, "x", WHO_B, "y", WHO_A)) && kfile_lines_who_tidied(&s_file) &&
                   holds(&s_file, CHECK_LINES(WHO_B, "x", "y")),
               "a who line over no line goes, and so does one that names the who in force");
    check_that(made(CHECK_LINES("n", WHO_A, "x", "who -", "y")) && kfile_lines_who_tidied(&s_file) &&
                   holds(&s_file, CHECK_LINES("n", WHO_A, "x", "who -", "y")),
               "a file whose who lines all say something stays as it was");
}

static void check_written(void)
{
    const char *const *const held = (const char *const[]){"head", WHO_A, "a", "b", WHO_B, "c"};
    check_that(made(held, 6u) && kfile_lines_written_by(&s_file, 1u, CHECK_LINES("head", "a", "new", "c"), s_c) &&
                   holds(&s_file, CHECK_LINES("head", WHO_A, "a", WHO_C, "new", WHO_B, "c")),
               "a line that was in the file keeps its who, and a new one goes under the who that writes");
    check_that(made(held, 6u) && kfile_lines_written_by(&s_file, 1u, CHECK_LINES("head", "a", "b", "c"), s_c) &&
                   holds(&s_file, held, 6u),
               "a file written again as it was is the same lines");
    check_that(made(CHECK_LINES(WHO_A, "x", WHO_B, "x")) &&
                   kfile_lines_written_by(&s_file, 0u, CHECK_LINES("x", "x", "x"), s_c) &&
                   holds(&s_file, CHECK_LINES(WHO_A, "x", WHO_B, "x", WHO_C, "x")),
               "each line of one text is taken once, in the order of the file");
    check_that(made(CHECK_LINES("n", WHO_A, "a")) && kfile_lines_written_by(&s_file, 0u, CHECK_LINES("a", "n"), s_c) &&
                   holds(&s_file, CHECK_LINES(WHO_A, "a", "who -", "n")),
               "a line of no who after a line of a who ends that who");
    check_that(kfile_lines_written_by(&s_file, 0u, EMBED_NULL, 0u, s_c) && (s_file.lines == 0u),
               "a file written with no lines has none");
    check_that(kfile_lines_written_by(&s_file, 0u, CHECK_LINES("l"), s_c) && holds(&s_file, CHECK_LINES(WHO_C, "l")),
               "a file of no lines written with one has it under its who");
}

static void check_blocks(void)
{
    unsigned int first = 0u;
    unsigned int past = 0u;
    check_that(
        made(CHECK_LINES(")__ksc__", "__ksc__(", "in", "__ksc__(", "deep", ")__ksc__", ")__ksc__", "__krs__(", "u")) &&
            kfile_lines_block_lines(&s_file, "ksc", 0u, &first, &past) && (first == 2u) && (past == 6u),
        "a block ends at the closer of its own depth, and a closer before it opens counts for nothing");
    check_that(kfile_lines_block_lines(&s_file, "ksc", 2u, &first, &past) && (first == 4u) && (past == 5u),
               "a search from inside a block finds the block within");
    check_that(!kfile_lines_block_lines(&s_file, "krs", 0u, &first, &past) &&
                   !kfile_lines_block_lines(&s_file, "kqr", 0u, &first, &past) && (first == 4u) && (past == 5u),
               "a block that never closes is none, and so is one that never opens");
    check_that(!kfile_lines_block_lines(&s_file, "", 0u, &first, &past) &&
                   !kfile_lines_block_lines(&s_file, "abcdefghijklmnopqrstuvwxyzabcdef", 0u, &first, &past),
               "a language with no name, or with a name past its bound, has no block");
}

static void check_tables(void)
{
    char text[] = "a\nbb\n\nrest";
    const char **lines = EMBED_NULL;
    unsigned int count = 0u;
    check_that(kfile_lines_cut(text, sizeof(text) - 1u, &lines, &count) && (count == 3u) && same_text(lines[0], "a") &&
                   same_text(lines[1], "bb") && same_text(lines[2], ""),
               "a text is cut at each newline, and what has no newline is no line");
    platform_cell_released(lines, platform_place_g_program_owner);

    KfileLineTable table = {0};
    check_that(made(CHECK_LINES("a", "", "ccc")) && kfile_lines_table(&s_file, &table) && (table.lines == 3u) &&
                   same_text(table.line[0], "a") && same_text(table.line[1], "") && same_text(table.line[2], "ccc"),
               "a table of a file holds each line");
    check_that(kfile_line_table_taken(&table, 2u, 4u) && kfile_line_table_add(&table, "abc") &&
                   !kfile_line_table_add(&table, "abcd") && kfile_line_table_add(&table, "z") &&
                   !kfile_line_table_add(&table, "y") && (table.lines == 2u) && same_text(table.line[0], "abc") &&
                   same_text(table.line[1], "z"),
               "a table refuses a line past its record, and a line past its room");
    check_that(kfile_line_table_taken(&table, 0u, 4u) && (table.cell == EMBED_NULL) &&
                   !kfile_line_table_add(&table, "a") && kfile_line_table_taken(&table, 1u, 0u) &&
                   (table.cell == EMBED_NULL),
               "a table of no room takes no cell");
    kfile_lines_free(&s_file);
    check_that(kfile_lines_table(&s_file, &table) && (table.lines == 0u), "a table of a file of no lines is empty");
    kfile_line_table_free(&table);
}

// A file whose second line is past the bound. Each call that must read that line gives its failure
static void check_long_line(const char *folder)
{
    const char *const path = path_of(folder, "long.txt");
    VerbaLinea text = mmgr_line_over((char *)s_bytes, EMBED_SIZEOF(s_bytes));
    mmgr_line_put(&text, "short\n");
    mmgr_line_put(&text, s_long);
    mmgr_line_put(&text, "\nshort\n");
    const embed_word size = mmgr_line_finish(&text);
    check_that((size != 0u) && platform_file_written(path, s_bytes, size) && kfile_lines_read(&s_file, path) &&
                   (s_file.lines == 3u) && (kfile_lines_line(&s_file, &s_walk, 1u) == EMBED_NULL) &&
                   same_text(kfile_lines_line(&s_file, &s_walk, 2u), "short"),
               "a line past the bound does not read, and the line after it does");
    kfile_lines_walk_end(&s_walk);
    Who who;
    unsigned int first = 0u;
    unsigned int past = 0u;
    KfileLineTable table = {0};
    check_that(
        !kfile_lines_who_at(&s_file, 2u, &who) && (kfile_lines_put_by(&s_file, 1u, CHECK_LINES("new"), s_a) == 0u) &&
            !kfile_lines_who_tidied(&s_file) && !kfile_lines_written_by(&s_file, 0u, CHECK_LINES("short"), s_a) &&
            !kfile_lines_table(&s_file, &table) && (table.cell == EMBED_NULL) &&
            !kfile_lines_block_lines(&s_file, "ksc", 0u, &first, &past) && (s_file.lines == 3u),
        "each call that needs that line fails, and the file stays as it was");
}

// The file open.txt as the run placed it, and what a file takes with no run
static void check_alone(const char *folder)
{
    const char *path = path_of(folder, "open.txt");
    check_that(kfile_lines_read(&s_file, path) && holds(&s_file, CHECK_LINES("one", "", "three", "four")),
               "the file that the run stored is in its place after the run");
    path = path_of(folder, "alone.txt");
    check_that(platform_file_written(path, "one\ntwo", 7ULL) && kfile_lines_read(&s_file, path) &&
                   holds(&s_file, CHECK_LINES("one", "two")),
               "with no run, a file whose last line has no newline reads as its lines");
    check_that(!kfile_lines_line_add(&s_file, "three") && !kfile_lines_write_by(&s_file, path, s_a) &&
                   holds(&s_file, CHECK_LINES("one", "two")),
               "and takes no edit and no write");
    KfileLineTable table = {0};
    kfile_lines_free(&s_file);
    check_that(!kfile_lines_line_add(&s_file, "one") && !kfile_lines_table(&s_file, &table),
               "with no run, a file that is not open takes no line and gives no table");
}

int program_main(int count, char **words)
{
    if (count < 2)
    {
        VerbaLinea *const output_line = platform_line_out();
        mmgr_line_put(output_line, "kfile_lines_check <folder> [alone]\n");
        platform_line_out_ended();
        return 2;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_long, .bytes = KFILE_LINE_BYTES, .val = 'l');
    if (count > 2)
    {
        check_alone(words[1]);
    }
    else
    {
        check_read(words[1]);
        check_edits();
        check_walk(words[1]);
        check_who_lines();
        check_put();
        check_tidied();
        check_written();
        check_blocks();
        check_tables();
        check_long_line(words[1]);
    }
    kfile_lines_free(&s_file);
    VerbaLinea *const output_line = platform_line_out();
    mmgr_line_put(output_line, "kfile_lines_check: ");
    mmgr_line_decimal(output_line, s_checks, 1u);
    mmgr_line_put(output_line, " checks, ");
    mmgr_line_decimal(output_line, s_failed, 1u);
    mmgr_line_put(output_line, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
