// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_table_draw.c: the draws of includes/text/table_draw.h against the twister of the C++ standard. The words expected
// come from outside this tree. One is the 10000th draw that the standard gives. The others come from the twister of
// Python, on a state of the seed sequence of the standard
#include "text/table_draw.h"
#include "utils/test/support/suite.h"

void setUp(void)
{
    cli_unity_begun();
}

void tearDown(void)
{
}

void test_the_first_draw_and_the_10000th_of_the_default_seed_are_the_standards(void)
{
    TableDraw draw;
    table_draw_seeded(&draw, 5489u);
    TEST_ASSERT_EQUAL_HEX32(0xd091bb5cu, table_draw_next(&draw));
    unsigned int last = 0u;
    for (unsigned int at = 1u; at < 10000u; at += 1u)
    {
        last = table_draw_next(&draw);
    }
    TEST_ASSERT_EQUAL_UINT32(4123659995u, last);
}

void test_a_seed_sequence_of_three_words_gives_the_standards_state(void)
{
    static const unsigned int s_seeds[3] = {1u, 2u, 3u};
    static const unsigned int s_expected[3] = {0x65f9fc3bu, 0x29f2d8bcu, 0x2580a78cu};
    TableDraw draw;
    table_draw_sequenced(&draw, s_seeds, 3u);
    for (unsigned int at = 0u; at < 3u; at += 1u)
    {
        TEST_ASSERT_EQUAL_HEX32(s_expected[at], table_draw_next(&draw));
    }
}

void test_a_seed_sequence_longer_than_the_state_reads_every_word_of_it(void)
{
    static unsigned int s_seeds[TABLE_DRAW_WORDS + 8u];
    TableDraw one;
    TableDraw other;
    for (unsigned int at = 0u; at < (TABLE_DRAW_WORDS + 8u); at += 1u)
    {
        s_seeds[at] = at;
    }
    table_draw_sequenced(&one, s_seeds, TABLE_DRAW_WORDS + 8u);
    s_seeds[TABLE_DRAW_WORDS + 7u] += 1u;
    table_draw_sequenced(&other, s_seeds, TABLE_DRAW_WORDS + 8u);
    TEST_ASSERT_NOT_EQUAL(table_draw_next(&one), table_draw_next(&other));
}

void test_a_draw_below_a_count_stays_below_it_and_reaches_each_place(void)
{
    TableDraw draw;
    table_draw_seeded(&draw, 7u);
    unsigned int seen[6] = {0u};
    for (unsigned int at = 0u; at < 600u; at += 1u)
    {
        const unsigned long long drawn = table_draw_below(&draw, 6ULL);
        TEST_ASSERT_TRUE(drawn < 6ULL);
        seen[drawn] += 1u;
    }
    for (unsigned int place = 0u; place < 6u; place += 1u)
    {
        TEST_ASSERT_TRUE(seen[place] > 0u);
    }
}

void test_a_draw_below_a_count_past_32_bits_takes_two_words(void)
{
    TableDraw draw;
    TableDraw words;
    table_draw_seeded(&draw, 5489u);
    table_draw_seeded(&words, 5489u);
    const unsigned long long high = table_draw_next(&words);
    const unsigned long long joined = (high << 32u) | table_draw_next(&words);
    const unsigned long long count = 1ULL << 40u;
    TEST_ASSERT_EQUAL_UINT64(joined % count, table_draw_below(&draw, count));
}
