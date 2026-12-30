// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_precept_value.c: the word that a tree of precepts gives, includes/compute/transpiler/transpiler_precept_value/
// transpiler_precept_value_calls.h, against words worked out by hand
#include "compute/transpiler/transpiler_precept_value/transpiler_precept_value_calls.h"
#include "utils/test/support/suite.h"

void setUp(void)
{
    cli_unity_begun();
}

void tearDown(void)
{
}

typedef struct
{
    unsigned char precept;
    unsigned int left;
    unsigned int right;
    unsigned int expected;
} PreceptRow;

void test_each_precept_gives_its_word(void)
{
    static const PreceptRow s_rows[] = {
        {PRECEPT_NOP, 0x80000001u, 3u, 0x80000001u},
        {PRECEPT_NOT, 0x0F0F0F0Fu, 0u, 0xF0F0F0F0u},
        {PRECEPT_BITAND, 0xFF00FF00u, 0x0FF00FF0u, 0x0F000F00u},
        {PRECEPT_BITOR, 0xFF00FF00u, 0x0FF00FF0u, 0xFFF0FFF0u},
        {PRECEPT_BITXOR, 0xFF00FF00u, 0x0FF00FF0u, 0xF0F0F0F0u},
        {PRECEPT_NAND, 0xFF00FF00u, 0x0FF00FF0u, 0xF0FFF0FFu},
        {PRECEPT_NOR, 0xFF00FF00u, 0x0FF00FF0u, 0x000F000Fu},
        {PRECEPT_MOV, 7u, 9u, 7u},
        {PRECEPT_SHL, 0x80000001u, 4u, 0x00000010u},
        {PRECEPT_SHL, 0x80000001u, 32u, 0x80000001u},
        {PRECEPT_SHR, 0x80000001u, 4u, 0x08000000u},
        {PRECEPT_SHR, 0x80000001u, 0u, 0x80000001u},
        {PRECEPT_ASR, 0x80000001u, 4u, 0xF8000000u},
        {PRECEPT_ASR, 0x40000000u, 4u, 0x04000000u},
        {PRECEPT_ASR, 0x80000001u, 32u, 0x80000001u},
        {PRECEPT_ROL, 0x80000001u, 4u, 0x00000018u},
        {PRECEPT_ROL, 0x80000001u, 0u, 0x80000001u},
        {PRECEPT_ROR, 0x80000001u, 4u, 0x18000000u},
        {PRECEPT_ROR, 0x80000001u, 0u, 0x80000001u},
        {PRECEPT_ADD, 0xFFFFFFFFu, 2u, 1u},
        {PRECEPT_SUB, 1u, 2u, 0xFFFFFFFFu},
        {PRECEPT_MUL, 0x10001u, 0x10001u, 0x20001u},
    };
    for (unsigned int at = 0u; at < (sizeof(s_rows) / sizeof(s_rows[0])); at += 1u)
    {
        const PreceptNode node = {s_rows[at].precept, PRECEPT_LEFT, PRECEPT_RIGHT};
        const PreceptCase given = {{s_rows[at].left, s_rows[at].right}, 2u};
        unsigned int answered = 0u;
        TEST_ASSERT_EQUAL_INT(1, precept_value(&node, 1u, &given, &answered));
        TEST_ASSERT_EQUAL_HEX32(s_rows[at].expected, answered);
    }
}

void test_a_precept_with_no_word_gives_none(void)
{
    static const unsigned char s_none[3] = {PRECEPT_ERR, PRECEPT_BRA, PRECEPT_JCC};
    const PreceptCase given = {{1u, 2u}, 2u};
    for (unsigned int at = 0u; at < 3u; at += 1u)
    {
        const PreceptNode node = {s_none[at], PRECEPT_LEFT, PRECEPT_RIGHT};
        unsigned int answered = 5u;
        TEST_ASSERT_EQUAL_INT(0, precept_value(&node, 1u, &given, &answered));
        TEST_ASSERT_EQUAL_UINT32(5u, answered);
        TEST_ASSERT_EQUAL_UINT32(0u, precept_applied(s_none[at], 1u, 2u));
    }
}

void test_a_tree_reads_its_children_and_its_leaves(void)
{
    // ((left + right) xor ones) and zeroes under a bitor, and an operand past those given reads as 0
    static const PreceptNode s_tree[4] = {{PRECEPT_ADD, PRECEPT_LEFT, PRECEPT_RIGHT},
                                          {PRECEPT_BITXOR, 0u, PRECEPT_ONES},
                                          {PRECEPT_BITOR, 1u, PRECEPT_ZERO},
                                          {PRECEPT_ADD, 2u, PRECEPT_ARG_AT(5u)}};
    const PreceptCase given = {{40u, 2u}, 2u};
    unsigned int answered = 0u;
    TEST_ASSERT_EQUAL_INT(1, precept_value(s_tree, 4u, &given, &answered));
    TEST_ASSERT_EQUAL_HEX32(~42u, answered);
    const PreceptNode alone = {PRECEPT_NOT, PRECEPT_LEFT, PRECEPT_NONE};
    TEST_ASSERT_EQUAL_INT(1, precept_value(&alone, 1u, &given, &answered));
    TEST_ASSERT_EQUAL_HEX32(~40u, answered);
}

void test_a_tree_of_no_node_or_too_many_or_a_child_past_its_parent_is_refused(void)
{
    static PreceptNode s_many[PRECEPT_NODES + 1u];
    const PreceptCase given = {{1u}, 1u};
    unsigned int answered = 0u;
    TEST_ASSERT_EQUAL_INT(0, precept_value(s_many, 0u, &given, &answered));
    TEST_ASSERT_EQUAL_INT(0, precept_value(s_many, PRECEPT_NODES + 1u, &given, &answered));
    const PreceptNode own = {PRECEPT_ADD, PRECEPT_LEFT, 0u};
    TEST_ASSERT_EQUAL_INT(0, precept_value(&own, 1u, &given, &answered));
}
