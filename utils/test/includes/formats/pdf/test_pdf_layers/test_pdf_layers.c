// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_pdf_layers.c: color spaces, functions and fonts of a PDF file that lie one inside the other.
//
// ISO 32000-1 rules out most of them, and the reader takes no layer that it rules out (8.6.6.3 to 8.6.6.5). A joined
// function can hold a joined function, with no limit to the layers (7.10.4). The reader gives its number at any depth.
#include "formats/pdf/pdf_internal.h"
#include "platform/platform_places.h"
#include "utils/test/support/suite.h"

#define TEXT_BYTES 4194304u
#define LAYERS 3000u
#define NESTED 20000u

static char s_text[TEXT_BYTES];
static VerbaLinea s_line;
static PdfDocument s_document;
static const PdfValue s_none = {EMBED_NULL, 0ULL, 0ULL};

void setUp(void)
{
    cli_unity_begun();
    s_line = mmgr_line_over(s_text, EMBED_SIZEOF(s_text));
    mmgr_line_put(&s_line, "%PDF-1.7\n");
}

void tearDown(void)
{
    pdf_closed(&s_document);
}

// the object `number` begun in the file
static void object_begun(unsigned int number)
{
    mmgr_line_decimal(&s_line, number, 1u);
    mmgr_line_put(&s_line, " 0 obj\n");
}

static void object_ended(void)
{
    mmgr_line_put(&s_line, "\nendobj\n");
}

static void object_put(unsigned int number, const char *text)
{
    object_begun(number);
    mmgr_line_put(&s_line, text);
    object_ended();
}

// The file opened, with the objects put so far and a page tree that counts one page
static void file_opened(void)
{
    object_put(1u, "<< /Type /Catalog /Pages 2 0 R >>");
    object_put(2u, "<< /Type /Pages /Kids [] /Count 1 >>");
    mmgr_line_put(&s_line, "trailer\n<< /Root 1 0 R >>\n%%EOF\n");
    TEST_ASSERT_TRUE(mmgr_line_ok(&s_line));
    // Explicit cast reads the text as the bytes of the file
    const PdfCfg asked = {.bytes = (const unsigned char *)s_text,
                          .size = s_line.at,
                          .owner = &mmgr_owner_table[platform_place_g_program_owner]};
    TEST_ASSERT_EQUAL_UINT(PDF_READ, pdf_opened(&s_document, &asked));
}

static PdfSpace space_of(unsigned int number)
{
    const PdfValue value = pdf_object(&s_document, number);
    TEST_ASSERT_NOT_NULL(value.bytes);
    return pdf_space(&s_document, s_none, value);
}

// the one number of the function `number` at `in`. The function must give `count` numbers
static float number_of(unsigned int number, float in, unsigned int count)
{
    float out[PDF_COMPONENTS] = {-1.0f};
    const PdfValue value = pdf_object(&s_document, number);
    TEST_ASSERT_NOT_NULL(value.bytes);
    TEST_ASSERT_EQUAL_UINT(count, pdf_function(&s_document, value, &in, 1u, out, PDF_COMPONENTS));
    return out[0];
}

// the function that gives its input
#define PLAIN "<< /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [1] /N 1 >>"

void test_a_table_of_colors_over_inks(void)
{
    object_put(3u, "[/Indexed [/Separation /Spot /DeviceRGB 4 0 R] 1 <00FF>]");
    object_put(4u, PLAIN);
    object_put(5u, "[/Separation /Spot [/ICCBased 6 0 R] 4 0 R]");
    object_put(6u, "<< /N 4 >>");
    object_put(7u, "[/Pattern /DeviceCMYK]");
    object_put(8u, "[/DeviceRGB]");
    object_put(9u, "[/Indexed [/Lab << /WhitePoint [1 1 1] >>] 0 <000000>]");
    file_opened();
    const PdfSpace table = space_of(3u);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_INDEXED, table.kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_TINT, table.base);
    TEST_ASSERT_EQUAL_UINT(1u, table.base_components);
    TEST_ASSERT_EQUAL_UINT(1u, table.high);
    const PdfSpace ink = space_of(5u);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_TINT, ink.kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_CMYK, ink.base);
    const PdfSpace pattern = space_of(7u);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_PATTERN, pattern.kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_CMYK, pdf_space(&s_document, s_none, pattern.function).kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_RGB, space_of(8u).kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_LAB, space_of(9u).base);
}

void test_a_space_that_the_standard_rules_out_ends(void)
{
    object_put(3u, "[/Indexed 3 0 R 1 <00FF>]");
    object_put(4u, "[/Separation /Spot 4 0 R 7 0 R]");
    object_put(5u, "[5 0 R]");
    object_put(6u, "[/Indexed [/Pattern] 1 <00FF>]");
    object_put(7u, PLAIN);
    file_opened();
    const PdfSpace table = space_of(3u);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_INDEXED, table.kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_GRAY, table.base);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_GRAY, space_of(4u).base);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_GRAY, space_of(5u).kind);
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_GRAY, space_of(6u).base);
}

void test_a_space_of_many_layers_ends(void)
{
    object_begun(3u);
    for (unsigned int layer = 0u; layer < 100000u; layer += 1u)
    {
        mmgr_line_ch(&s_line, '[');
    }
    for (unsigned int layer = 0u; layer < 100000u; layer += 1u)
    {
        mmgr_line_ch(&s_line, ']');
    }
    object_ended();
    file_opened();
    TEST_ASSERT_EQUAL_UINT(PDF_SPACE_GRAY, space_of(3u).kind);
}

void test_the_bounds_of_each_joined_function_hold(void)
{
    object_put(3u, PLAIN);
    object_put(4u, "<< /FunctionType 3 /Domain [0 1] /Functions [3 0 R 3 0 R] /Bounds [0.5] /Encode [0 1 1 0] >>");
    object_put(5u, "<< /FunctionType 3 /Domain [0 1] /Functions [4 0 R] /Bounds [] /Encode [1 0] >>");
    object_put(6u, "<< /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [1] /N 1 /Range [0.25 1] >>");
    object_put(7u, "<< /FunctionType 3 /Domain [0 1] /Range [0 0.5] /Functions [6 0 R] /Bounds [] /Encode [0 1] >>");
    file_opened();
    TEST_ASSERT_EQUAL_FLOAT(0.5f, number_of(4u, 0.25f, 1u));
    TEST_ASSERT_EQUAL_FLOAT(0.5f, number_of(4u, 0.75f, 1u));
    // 1 - 0.875 is 0.125, and the first part doubles it
    TEST_ASSERT_EQUAL_FLOAT(0.25f, number_of(5u, 0.875f, 1u));
    TEST_ASSERT_EQUAL_FLOAT(0.25f, number_of(7u, 0.0f, 1u));
    TEST_ASSERT_EQUAL_FLOAT(0.375f, number_of(7u, 0.375f, 1u));
    TEST_ASSERT_EQUAL_FLOAT(0.5f, number_of(7u, 1.0f, 1u));
}

// a joined function of one part in the bounds of its own, up to the part
static void joined_begun(void)
{
    mmgr_line_put(&s_line, "<< /FunctionType 3 /Domain [0 1] /Bounds [] /Encode [0 1] /Functions [");
}

void test_many_joined_functions_give_the_number(void)
{
    // each object joins the next one, and the last one gives its input
    for (unsigned int layer = 0u; layer < LAYERS; layer += 1u)
    {
        object_begun(3u + layer);
        joined_begun();
        mmgr_line_decimal(&s_line, 4u + layer, 1u);
        mmgr_line_put(&s_line, " 0 R] >>");
        object_ended();
    }
    object_put(3u + LAYERS, PLAIN);
    // the same in the text of one object, where a read of the whole text at each layer does not end in time
    object_begun(4u + LAYERS);
    for (unsigned int layer = 0u; layer < NESTED; layer += 1u)
    {
        joined_begun();
    }
    mmgr_line_put(&s_line, PLAIN);
    for (unsigned int layer = 0u; layer < NESTED; layer += 1u)
    {
        mmgr_line_put(&s_line, "] >>");
    }
    object_ended();
    file_opened();
    TEST_ASSERT_EQUAL_FLOAT(0.75f, number_of(3u, 0.75f, 1u));
    TEST_ASSERT_EQUAL_FLOAT(0.75f, number_of(4u + LAYERS, 0.75f, 1u));
}

void test_a_function_that_holds_itself_gives_no_number(void)
{
    object_put(3u, "<< /FunctionType 3 /Domain [0 1] /Bounds [] /Encode [0 1] /Functions [3 0 R] >>");
    object_put(4u, "<< /FunctionType 3 /Domain [0 1] /Bounds [] /Encode [0 1] /Functions [5 0 R] >>");
    object_put(5u, "<< /FunctionType 3 /Domain [0 1] /Bounds [0.5] /Encode [0 1 1 0] /Functions [6 0 R 4 0 R] >>");
    object_put(6u, "<< /FunctionType 3 /Domain [0 1] /Bounds [] /Encode [1 0] /Functions [5 0 R] >>");
    object_put(7u, "[7 0 R]");
    object_put(8u, "[9 0 R [9 0 R]]");
    object_put(9u, PLAIN);
    file_opened();
    (void)number_of(3u, 0.5f, 0u);
    (void)number_of(4u, 0.3f, 0u);
    (void)number_of(6u, 0.9f, 0u);
    (void)number_of(7u, 0.5f, 0u);
    // an array gives a number for each function before the entry that is none
    TEST_ASSERT_EQUAL_FLOAT(0.5f, number_of(8u, 0.5f, 1u));
}

void test_a_font_table_that_is_the_file_itself_is_no_font(void)
{
    unsigned char bytes[64] = {'O', 'T', 'T', 'O', 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 'C', 'F', 'F', ' '};
    PdfCff cff;
    file_opened();
    TEST_ASSERT_FALSE(pdf_cff_read(bytes, EMBED_SIZEOF(bytes), &cff));
    // a table past the end of the file
    bytes[23] = 64u;
    TEST_ASSERT_FALSE(pdf_cff_read(bytes, EMBED_SIZEOF(bytes), &cff));
    // a table of zeros is no font too
    bytes[23] = 32u;
    TEST_ASSERT_FALSE(pdf_cff_read(bytes, EMBED_SIZEOF(bytes), &cff));
}
