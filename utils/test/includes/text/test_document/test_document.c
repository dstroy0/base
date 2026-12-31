// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_document.c: the lines of a text as units of UTF-16, and find over them (document.c).
//
// One case makes small texts and queries from a seed. A plain search in the case compares each place of each line. The
// find of the sift and the find of the regular expressions must both give the matches of that search.
#include "platform/owners.h"
#include "text/document/document_lines.h"
#include "text/regexp/regexp.h"
#include "utils/test/support/suite.h"

#define UNITS 40000u
#define LINES 64u
#define OUT_BYTES (1u << 16u)

static unsigned short s_unit[UNITS];
static unsigned long long s_start[LINES];
static unsigned long long s_length[LINES];
static unsigned int s_begun[LINES];
static unsigned int s_ended[LINES];
static unsigned int s_regions[LINES];
static unsigned int s_runs[LINES];
static Lines s_lines;
static char s_out[OUT_BYTES];
static char s_expected[OUT_BYTES];
static char s_err_msg[512];
static char s_text[OUT_BYTES];
static unsigned int s_seed;

void setUp(void)
{
    cli_unity_begun();
    s_seed = 7u;
}

void tearDown(void)
{
}

static unsigned int drawn(unsigned int bound)
{
    s_seed = (s_seed * 1103515245u) + 12345u;
    return (s_seed >> 16u) % bound;
}

// the lines of `text` into s_lines, in room for `units` and `lines`
static void lines_of(const char *text, unsigned long long units, unsigned int lines)
{
    s_lines = (Lines){.unit = s_unit, .units_max = units, .start = s_start, .length = s_length, .lines_max = lines};
    EMBED_CALL(document_text_size.lines_get, DocumentTextSizeCfg, .text = text, .size = CLI_UNITY_LENGTH(text),
               .lines_out = &s_lines);
}

// find over s_lines into s_out: what the call gives. s_err_msg takes the reason
static int found(const char *query, int regex, int match_case, int word_text, unsigned long long max)
{
    const DocNeedle needle = {query, regex, match_case, word_text};
    VerbaLinea out = {s_out, EMBED_SIZEOF(s_out), 0ULL};
    VerbaLinea err_msg = {s_err_msg, EMBED_SIZEOF(s_err_msg), 0ULL};
    const int gave = EMBED_CALL(document_lines_out.find_in, DocumentLinesOutCfg, .lines = &s_lines, .out = &out,
                                .needle = &needle, .max = max, .err_msg = &err_msg);
    s_out[out.at] = '\0';
    s_err_msg[err_msg.at] = '\0';
    return gave;
}

static void assert_found(const char *expected, const char *query, int regex, int match_case, int word_text)
{
    TEST_ASSERT_TRUE_MESSAGE(found(query, regex, match_case, word_text, 1000ULL), s_err_msg);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, s_out, query);
}

void test_a_text_splits_at_each_newline(void)
{
    lines_of("one\r\ntwo\n\nx\xf0\x9f\x98\x80", UNITS, LINES);
    TEST_ASSERT_EQUAL_UINT(4u, s_lines.lines);
    static const unsigned long long s_lengths[4] = {3ULL, 3ULL, 0ULL, 3ULL};
    TEST_ASSERT_EQUAL_UINT64_ARRAY(s_lengths, s_length, 4u);
    TEST_ASSERT_EQUAL_HEX16(0xd83du, s_unit[s_start[3] + 1ULL]);
    TEST_ASSERT_EQUAL_HEX16(0xde00u, s_unit[s_start[3] + 2ULL]);
    TEST_ASSERT_EQUAL_INT(1, s_lines.crlf);
    TEST_ASSERT_EQUAL_INT(0, s_lines.full);
    const EditorShape shape = EMBED_CALL(document_lines_out.shape_get, DocumentLinesOutCfg, .lines = &s_lines);
    TEST_ASSERT_EQUAL_UINT64(4ULL, shape.lines);
    TEST_ASSERT_EQUAL_UINT64(9ULL, shape.units);
    lines_of("", UNITS, LINES);
    TEST_ASSERT_EQUAL_UINT(1u, s_lines.lines);
    TEST_ASSERT_EQUAL_INT(0, s_lines.crlf);
}

void test_a_text_past_the_room_is_full(void)
{
    lines_of("a\nb\nc", UNITS, 2u);
    TEST_ASSERT_EQUAL_INT(1, s_lines.full);
    TEST_ASSERT_EQUAL_UINT(2u, s_lines.lines);
    lines_of("ab\xf0\x9f\x98\x80", 3ULL, LINES);
    TEST_ASSERT_EQUAL_INT(1, s_lines.full);
    TEST_ASSERT_EQUAL_UINT64(2ULL, s_lines.used);
}

void test_the_lines_of_a_colored_text_start_with_no_color(void)
{
    s_lines = (Lines){.unit = s_unit,
                      .units_max = UNITS,
                      .start = s_start,
                      .length = s_length,
                      .lines_max = LINES,
                      .begun = s_begun,
                      .ended = s_ended,
                      .regions = s_regions,
                      .runs = s_runs};
    s_regions[1] = 5u;
    EMBED_CALL(document_text_size.lines_get, DocumentTextSizeCfg, .text = "a\nb", .size = 3ULL, .lines_out = &s_lines);
    TEST_ASSERT_EQUAL_HEX32(DOC_UNCOLORED, s_begun[1]);
    TEST_ASSERT_EQUAL_HEX32(DOC_UNCOLORED, s_ended[1]);
    TEST_ASSERT_EQUAL_UINT(0u, s_regions[1]);
    TEST_ASSERT_EQUAL_HEX32(DOC_NO_RUNS, s_runs[1]);
}

void test_units_are_written_with_a_mark_for_a_surrogate_alone(void)
{
    // a pair, then a high one alone, a low one alone, and a high one at the end
    static const unsigned short s_units[8] = {'a', '"', 0xd83du, 0xde00u, 0xd800u, 'b', 0xdc00u, 0xd83du};
    VerbaLinea out = {s_out, EMBED_SIZEOF(s_out), 0ULL};
    EMBED_CALL(document_units_count.units_write, DocumentUnitsCountCfg, .units = s_units, .count = 8ULL, .out = &out);
    CLI_TEST_ASSERT_TEXT("\"a\\\"\xf0\x9f\x98\x80\xef\xbf\xbd"
                         "b\xef\xbf\xbd\xef\xbf\xbd\"",
                         s_out, out.at);
    out.at = 0ULL;
    EMBED_CALL(document_units_count.units_utf8, DocumentUnitsCountCfg, .units = s_units, .count = 8ULL, .out = &out);
    CLI_TEST_ASSERT_TEXT("a\"\xf0\x9f\x98\x80\xef\xbf\xbd"
                         "b\xef\xbf\xbd\xef\xbf\xbd",
                         s_out, out.at);
}

void test_find_gives_each_match_with_its_line_and_its_columns(void)
{
    lines_of("The cat.\nconcat Cat\n\xf0\x9f\x98\x80 cat", UNITS, LINES);
    assert_found("[[0,4,7],[1,3,6],[2,3,6]]", "cat", 0, 1, 0);
    assert_found("[[0,4,7],[1,3,6],[1,7,10],[2,3,6]]", "CAT", 0, 0, 0);
    assert_found("[[0,4,7],[1,7,10],[2,3,6]]", "cat", 0, 0, 1);
    assert_found("[[2,0,2]]", "\xf0\x9f\x98\x80", 0, 1, 0);
    assert_found("[[0,4,8]]", "cat.", 0, 1, 0);
    assert_found("[]", "", 0, 1, 0);
    assert_found("[]", "t\nc", 0, 1, 0);
    assert_found("[[0,4,7],[1,0,6],[1,7,10],[2,3,6]]", "[a-z]*c?at", 1, 0, 0);
    assert_found("[[0,0,3]]", "^t.e", 1, 0, 0);
    assert_found("[]", "x*", 1, 1, 0);
}

void test_find_without_case_folds_the_long_s_and_the_kelvin_sign(void)
{
    lines_of("\xc5\xbf"
             "ay 5 \xe2\x84\xaa S\n\xc3\x89t\xc3\xa9",
             UNITS, LINES);
    assert_found("[[0,0,1],[0,8,9]]", "s", 0, 0, 0);
    assert_found("[[0,6,7]]", "K", 0, 0, 0);
    assert_found("[[1,0,3]]", "\xc3\xa9T\xc3\x89", 0, 0, 0);
}

void test_whole_words_read_the_characters_outside_ascii(void)
{
    lines_of("\xc3\xa9"
             "at at \xc2\xb7"
             "at at$ _at",
             UNITS, LINES);
    // an accented character is of a word, and a middle dot is not
    assert_found("[[0,4,6],[0,8,10]]", "at", 0, 1, 1);
    assert_found("[[0,4,6],[0,8,10]]", "a.", 1, 1, 1);
}

void test_a_search_stops_after_the_line_that_reaches_its_max(void)
{
    lines_of("a a\na a a\na", UNITS, LINES);
    TEST_ASSERT_TRUE(found("a", 0, 1, 0, 3ULL));
    TEST_ASSERT_EQUAL_STRING("[[0,0,1],[0,2,3],[1,0,1],[1,2,3],[1,4,5]]", s_out);
    TEST_ASSERT_TRUE(found("a", 1, 1, 0, 3ULL));
    TEST_ASSERT_EQUAL_STRING("[[0,0,1],[0,2,3],[1,0,1],[1,2,3],[1,4,5]]", s_out);
}

void test_a_query_that_does_not_read_gives_its_reason(void)
{
    lines_of("pq", UNITS, LINES);
    TEST_ASSERT_FALSE(found("(", 1, 1, 0, 9ULL));
    TEST_ASSERT_NOT_EQUAL('\0', s_err_msg[0]);
    TEST_ASSERT_EQUAL_STRING("", s_out);
    // an escaped p that names no property is a p without the flag `u`, and a search of whole words keeps the flag
    assert_found("[[0,0,2]]", "\\pq", 1, 1, 0);
    TEST_ASSERT_FALSE(found("\\pq", 1, 1, 1, 9ULL));
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_text, .bytes = 2u * REGEXP_CHARACTERS, .val = 'a');
    s_text[2u * REGEXP_CHARACTERS] = '\0';
    TEST_ASSERT_FALSE(found(s_text, 1, 1, 0, 9ULL));
    TEST_ASSERT_NOT_EQUAL('\0', s_err_msg[0]);
}

void test_a_full_pool_gives_no_match_and_a_reason(void)
{
    lines_of("cat", UNITS, LINES);
    for (int regex = 0; regex < 2; regex += 1)
    {
        cli_unity_pool_filled(g_checks_owner);
        const int gave = found("cat", regex, 1, 0, 9ULL);
        cli_unity_pool_emptied();
        TEST_ASSERT_FALSE(gave);
        TEST_ASSERT_NOT_EQUAL('\0', s_err_msg[0]);
        TEST_ASSERT_EQUAL_STRING("", s_out);
    }
}

static char lowered(char byte)
{
    return ((byte >= 'A') && (byte <= 'Z')) ? (char)(byte + ('a' - 'A')) : byte;
}

static int of_a_word(char byte)
{
    return ((lowered(byte) >= 'a') && (lowered(byte) <= 'z')) || ((byte >= '0') && (byte <= '9')) || (byte == '_') ||
           (byte == '$');
}

// The matches of the plain search of `query` over the `size` bytes of `text`, into s_expected
static void searched(const char *text, unsigned long long size, const char *query, int match_case, int word_text,
                     unsigned long long max)
{
    const unsigned long long length = CLI_UNITY_LENGTH(query);
    VerbaLinea out = {s_expected, EMBED_SIZEOF(s_expected), 0ULL};
    mmgr_line_ch(&out, '[');
    unsigned long long count = 0ULL;
    unsigned int line = 0u;
    for (unsigned long long start = 0ULL; (start <= size) && (count < max); line += 1u)
    {
        unsigned long long end = start;
        while ((end < size) && (text[end] != '\n'))
        {
            end += 1ULL;
        }
        for (unsigned long long at = start; (at + length) <= end;)
        {
            int same = 1;
            for (unsigned long long each = 0ULL; each < length; each += 1ULL)
            {
                same = same && (match_case ? (text[at + each] == query[each])
                                           : (lowered(text[at + each]) == lowered(query[each])));
            }
            const int whole = !word_text || (((at == start) || !of_a_word(text[at - 1ULL])) &&
                                             (((at + length) == end) || !of_a_word(text[at + length])));
            if (!same || !whole)
            {
                at += 1ULL;
                continue;
            }
            mmgr_line_put(&out, (count != 0ULL) ? ",[" : "[");
            mmgr_line_decimal(&out, line, 0u);
            mmgr_line_ch(&out, ',');
            mmgr_line_decimal(&out, at - start, 0u);
            mmgr_line_ch(&out, ',');
            mmgr_line_decimal(&out, (at - start) + length, 0u);
            mmgr_line_ch(&out, ']');
            count += 1ULL;
            at += length;
        }
        start = end + 1ULL;
    }
    mmgr_line_ch(&out, ']');
    (void)mmgr_line_finish(&out);
}

void test_both_finds_give_what_a_plain_search_gives(void)
{
    static const char s_alphabet[] = "aAbB1_$. \n";
    for (unsigned int turn = 0u; turn < 3000u; turn += 1u)
    {
        const unsigned int size = drawn(60u);
        for (unsigned int at = 0u; at < size; at += 1u)
        {
            s_text[at] = s_alphabet[drawn(sizeof(s_alphabet) - 1u)];
        }
        s_text[size] = '\0';
        char query[4];
        char pattern[8];
        const unsigned int length = 1u + drawn(3u);
        unsigned int written = 0u;
        for (unsigned int at = 0u; at < length; at += 1u)
        {
            // every character of the alphabet but the newline
            query[at] = s_alphabet[drawn(sizeof(s_alphabet) - 2u)];
            if ((query[at] == '$') || (query[at] == '.'))
            {
                pattern[written] = '\\';
                written += 1u;
            }
            pattern[written] = query[at];
            written += 1u;
        }
        query[length] = '\0';
        pattern[written] = '\0';
        const int match_case = (int)drawn(2u);
        const int word_text = (int)drawn(2u);
        const unsigned long long max = 1ULL + drawn(8u);
        searched(s_text, size, query, match_case, word_text, max);
        lines_of(s_text, UNITS, LINES);
        TEST_ASSERT_TRUE_MESSAGE(found(query, 0, match_case, word_text, max), s_err_msg);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(s_expected, s_out, query);
        TEST_ASSERT_TRUE_MESSAGE(found(pattern, 1, match_case, word_text, max), s_err_msg);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(s_expected, s_out, pattern);
    }
}
