// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_edits.c: the edits of a text (edits.c) and the completion items (completions.c).
//
// One case makes texts from a seed, with characters of one byte to four. It cuts each text at its characters, and it
// counts the line and the column of each cut itself. The edits between the cuts go in out of order, and the result
// must be the text that the case joins.
#include "platform/owners.h"
#include "text/edits.h"
#include "utils/test/support/suite.h"

#define TEXT_ROOM 4096u
#define CUTS 9u

static char s_out[TEXT_ROOM];
static char s_text[TEXT_ROOM];
static char s_expected[TEXT_ROOM];
static TextEdit s_many[TEXT_EDITS + 1u];
static Completions s_items;
static unsigned int s_seed;

void setUp(void)
{
    cli_unity_begun();
    s_seed = 20u;
}

void tearDown(void)
{
}

// a number below `bound`, next in the series of the seed
static unsigned int drawn(unsigned int bound)
{
    s_seed = (s_seed * 1103515245u) + 12345u;
    return (s_seed >> 16u) % bound;
}

static TextEdit edit_of(unsigned int line, unsigned int col, unsigned int to_line, unsigned int to_col,
                        const char *text)
{
    const TextEdit edit = {{line, col}, {to_line, to_col}, text, CLI_UNITY_LENGTH(text)};
    return edit;
}

static void assert_applied(const char *text, const TextEdit *edits, unsigned int count, const char *expected)
{
    VerbaLinea out = {s_out, EMBED_SIZEOF(s_out), 0ULL};
    TEST_ASSERT_TRUE(EMBED_CALL(edits_out.text_apply, EditsOutCfg, .out = &out, .size = CLI_UNITY_LENGTH(text),
                                .text = text, .edits = edits, .count = count));
    CLI_TEST_ASSERT_TEXT(expected, s_out, out.at);
}

void test_an_edit_is_written_with_its_places_and_its_text(void)
{
    const TextEdit edit = edit_of(1u, 2u, 3u, 40u, "a\"b\n");
    VerbaLinea out = {s_out, EMBED_SIZEOF(s_out), 0ULL};
    EMBED_CALL(text_edits.text_edit_write, EditsCfg, .out = &out, .edit = &edit);
    CLI_TEST_ASSERT_TEXT("{\"from\":{\"line\":1,\"col\":2},\"to\":{\"line\":3,\"col\":40},\"text\":\"a\\\"b\\n\"}",
                         s_out, out.at);
}

void test_a_column_counts_the_units_of_utf_16(void)
{
    // characters of one, two, three and four bytes, the last of two units
    static const char s_line[] = "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80z";
    static const unsigned long long s_bytes[8] = {0ULL, 1ULL, 3ULL, 6ULL, 10ULL, 10ULL, 11ULL, 11ULL};
    for (unsigned int col = 0u; col < 8u; col += 1u)
    {
        TEST_ASSERT_EQUAL_UINT64(s_bytes[col], EMBED_CALL(edits_line.text_byte_get, EditsLineCfg, .line = s_line,
                                                          .size = sizeof(s_line) - 1u, .col = col));
    }
    // a character that the line cuts ends with the line
    TEST_ASSERT_EQUAL_UINT64(
        8ULL, EMBED_CALL(edits_line.text_byte_get, EditsLineCfg, .line = s_line, .size = 8ULL, .col = 9u));
}

void test_edits_go_over_the_text_as_it_was(void)
{
    const TextEdit across[3] = {edit_of(1u, 1u, 2u, 1u, "-"), edit_of(0u, 0u, 0u, 0u, ">"),
                                edit_of(2u, 3u, 2u, 3u, "<")};
    assert_applied("one\ntwo\nsix", across, 3u, ">one\nt-ix<");
    const TextEdit same[3] = {edit_of(0u, 1u, 0u, 1u, "1"), edit_of(0u, 1u, 0u, 2u, "3"), edit_of(0u, 1u, 0u, 1u, "2")};
    assert_applied("abc", same, 3u, "a123c");
    const TextEdit lapped[2] = {edit_of(0u, 2u, 0u, 5u, "Y"), edit_of(0u, 1u, 0u, 4u, "X")};
    assert_applied("abcdef", lapped, 2u, "aXYf");
    assert_applied("abc", EMBED_NULL, 0u, "abc");
}

void test_a_place_past_a_line_or_past_the_text_is_its_end(void)
{
    const TextEdit past_line[1] = {edit_of(0u, 99u, 0u, 99u, "!")};
    assert_applied("one\r\ntwo\n", past_line, 1u, "one!\r\ntwo\n");
    assert_applied("one", past_line, 1u, "one!");
    const TextEdit past_text[2] = {edit_of(9u, 0u, 9u, 4u, "!"), edit_of(8u, 3u, 8u, 3u, "?")};
    assert_applied("one\ntwo", past_text, 2u, "one\ntwo!?");
    const TextEdit last[1] = {edit_of(1u, 0u, 1u, 0u, "x")};
    assert_applied("one\n", last, 1u, "one\nx");
    assert_applied("", past_line, 1u, "!");
}

// 1 where `byte` starts a character
static int starts(char byte)
{
    return ((unsigned char)byte & 0xc0u) != 0x80u;
}

void test_edits_from_a_seed_give_the_text_joined_by_hand(void)
{
    static const char *const s_characters[6] = {"a", "\n", "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "z"};
    static const char *const s_puts[4] = {"", "+", "new\nline", "\xc3\xa9"};
    for (unsigned int turn = 0u; turn < 400u; turn += 1u)
    {
        VerbaLinea text = {s_text, EMBED_SIZEOF(s_text), 0ULL};
        const unsigned int characters = drawn(60u);
        for (unsigned int each = 0u; each < characters; each += 1u)
        {
            mmgr_line_put(&text, s_characters[drawn(6u)]);
        }
        (void)mmgr_line_finish(&text);
        // The places of the cuts in the order of the text, each with the line and the column that the walk counts
        TextPosition place[CUTS + 1u];
        unsigned long long byte[CUTS + 1u];
        unsigned int cuts = 0u;
        TextPosition here = {0u, 0u};
        for (unsigned long long at = 0ULL; at <= text.at; at += 1ULL)
        {
            if ((at == text.at) || starts(s_text[at]))
            {
                if ((cuts < CUTS) && (drawn(4u) == 0u))
                {
                    place[cuts] = here;
                    byte[cuts] = at;
                    cuts += 1u;
                }
                const int four = (at < text.at) && ((unsigned char)s_text[at] >= 0xf0u);
                here.col += four ? 2u : 1u;
                here = ((at < text.at) && (s_text[at] == '\n')) ? (TextPosition){here.line + 1u, 0u} : here;
            }
        }
        TextEdit edits[CUTS];
        const unsigned int count = cuts / 2u;
        VerbaLinea expected = {s_expected, EMBED_SIZEOF(s_expected), 0ULL};
        unsigned long long cursor = 0ULL;
        for (unsigned int each = 0u; each < count; each += 1u)
        {
            const char *const put = s_puts[drawn(4u)];
            edits[each] = (TextEdit){place[2u * each], place[(2u * each) + 1u], put, CLI_UNITY_LENGTH(put)};
            mmgr_line_put_n(&expected, s_text + cursor, byte[2u * each] - cursor);
            mmgr_line_put(&expected, put);
            cursor = byte[(2u * each) + 1u];
        }
        mmgr_line_put_n(&expected, s_text + cursor, text.at - cursor);
        (void)mmgr_line_finish(&expected);
        for (unsigned int each = count; each > 1u; each -= 1u)
        {
            const unsigned int other = drawn(each);
            const TextEdit moved = edits[each - 1u];
            edits[each - 1u] = edits[other];
            edits[other] = moved;
        }
        assert_applied(s_text, edits, count, s_expected);
    }
}

void test_too_many_edits_or_a_full_pool_write_nothing(void)
{
    const TextEdit one = edit_of(0u, 0u, 0u, 0u, "x");
    for (unsigned int each = 0u; each <= TEXT_EDITS; each += 1u)
    {
        s_many[each] = one;
    }
    VerbaLinea out = {s_out, EMBED_SIZEOF(s_out), 0ULL};
    TEST_ASSERT_FALSE(EMBED_CALL(edits_out.text_apply, EditsOutCfg, .out = &out, .size = 3ULL, .text = "abc",
                                 .edits = s_many, .count = TEXT_EDITS + 1u));
    cli_unity_pool_filled(g_checks_owner);
    const int applied = EMBED_CALL(edits_out.text_apply, EditsOutCfg, .out = &out, .size = 3ULL, .text = "abc",
                                   .edits = s_many, .count = 1u);
    cli_unity_pool_emptied();
    TEST_ASSERT_FALSE(applied);
    TEST_ASSERT_EQUAL_UINT64(0ULL, out.at);
}

// ---- the completion items ----

static int item_put(const char *label, unsigned long long label_size, const char *detail, const char *insert)
{
    return EMBED_CALL(edits_items.completion_append, EditsItemsCfg, .items = &s_items, .label = label,
                      .label_size = label_size, .type = "function", .detail = detail,
                      .detail_size = CLI_UNITY_LENGTH(detail), .insert = insert,
                      .insert_size = CLI_UNITY_LENGTH(insert), .snippet = 1);
}

void test_items_hold_their_texts_and_the_first_of_each_label_stays(void)
{
    EMBED_CALL(edits_items.completions_begin, EditsItemsCfg, .items = &s_items);
    TEST_ASSERT_TRUE(item_put("open", 4ULL, "first", "open($1)"));
    TEST_ASSERT_TRUE(item_put("close", 5ULL, "", "close"));
    TEST_ASSERT_TRUE(item_put("opened", 4ULL, "second", "open"));
    TEST_ASSERT_TRUE(item_put("opened", 6ULL, "third", "opened"));
    TEST_ASSERT_EQUAL_UINT(4u, s_items.count);
    TEST_ASSERT_EQUAL_STRING("open", s_items.text + s_items.item[2].label_at);
    EMBED_CALL(edits_items.completions_unique, EditsItemsCfg, .items = &s_items);
    TEST_ASSERT_EQUAL_UINT(3u, s_items.count);
    TEST_ASSERT_EQUAL_STRING("first", s_items.text + s_items.item[0].detail_at);
    TEST_ASSERT_EQUAL_STRING("open($1)", s_items.text + s_items.item[0].insert_at);
    TEST_ASSERT_EQUAL_STRING("function", s_items.item[0].type);
    TEST_ASSERT_EQUAL_INT(1, s_items.item[0].snippet);
    TEST_ASSERT_EQUAL_STRING("close", s_items.text + s_items.item[1].label_at);
    TEST_ASSERT_EQUAL_STRING("opened", s_items.text + s_items.item[2].label_at);
    TEST_ASSERT_EQUAL_INT(0, s_items.full);
}

void test_items_past_the_count_or_past_the_room_do_not_fit(void)
{
    EMBED_CALL(edits_items.completions_begin, EditsItemsCfg, .items = &s_items);
    for (unsigned int each = 0u; each < COMPLETIONS_MAX; each += 1u)
    {
        TEST_ASSERT_TRUE(item_put("one", 3ULL, "", ""));
    }
    TEST_ASSERT_FALSE(item_put("one", 3ULL, "", ""));
    TEST_ASSERT_EQUAL_INT(1, s_items.full);
    TEST_ASSERT_EQUAL_UINT(COMPLETIONS_MAX, s_items.count);

    // a label that takes the whole room leaves none for the end of its other texts, and the room stays as it was
    static char s_wide[COMPLETIONS_TEXT];
    EMBED_CALL(edits_items.completions_begin, EditsItemsCfg, .items = &s_items);
    TEST_ASSERT_EQUAL_INT(0, s_items.full);
    TEST_ASSERT_FALSE(item_put(s_wide, COMPLETIONS_TEXT - 1ULL, "", ""));
    TEST_ASSERT_FALSE(item_put(s_wide, COMPLETIONS_TEXT, "", ""));
    TEST_ASSERT_EQUAL_INT(1, s_items.full);
    TEST_ASSERT_EQUAL_UINT(0u, s_items.used);
    TEST_ASSERT_TRUE(item_put(s_wide, COMPLETIONS_TEXT - 3ULL, "", ""));
    TEST_ASSERT_EQUAL_UINT(COMPLETIONS_TEXT, s_items.used);
}
