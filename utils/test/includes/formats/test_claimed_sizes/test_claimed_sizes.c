// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_claimed_sizes.c: the sizes, counts and offsets that a file names, at the largest values that they can hold.
//
// Each file lies in memory, and the tools of the reader read it from there. Each file is a good one first. Then each
// of its numbers takes each claim in turn. A reader refuses the file, or it reads inside the room that it has.
#include "codecs/inflate/inflate.h"
#include "codecs/zip/zip.h"
#include "codecs/zstd/zstd.h"
#include "endian/endian.h"
#include "formats/dicom/dicom.h"
#include "formats/fits/fits.h"
#include "formats/nifti/nifti.h"
#include "formats/npy/npy.h"
#include "formats/nrrd/nrrd.h"
#include "formats/tiff/tiff.h"
#include "formats/zarr/zarr.h"
#include "utils/test/support/suite.h"

// the bytes of a made file at max, the room of a read, and the bytes past it that must stay
#define FILE_BYTES 262144u
#define ROOM_BYTES 64u
#define GUARD_BYTES 64u
#define GUARD_BYTE 0xA5u

static unsigned char s_file[FILE_BYTES];
static unsigned char s_good[FILE_BYTES];
static unsigned long long s_file_bytes;
static unsigned int s_decoded;
static EngineIngestTools s_tools;
static unsigned char s_out[ROOM_BYTES + GUARD_BYTES];
static EngineError s_error;

// the largest values of 64 bits, with those around the end of a signed count and of 32 bits
static const unsigned long long s_claims[] = {~0ULL,         ~0ULL - 1ULL,         ~0ULL - 8ULL,
                                              1ULL << 63u,   (1ULL << 63u) - 1ULL, 1ULL << 61u,
                                              0xFFFFFFFFULL, 0xFFFFFFFEULL,        0ULL};
#define CLAIMS (EMBED_SIZEOF(s_claims) / EMBED_SIZEOF(s_claims[0]))
// the first claims, each past every size that a file has
#define CLAIMS_PAST 5u

static long long file_read(const EngineFileRange *range)
{
    if ((range->offset > s_file_bytes) || (range->bytes > (s_file_bytes - range->offset)))
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = range->out, .src = s_file + range->offset,
               .bytes = (embed_word)range->bytes);
    return (long long)range->bytes;
}

static long long file_size(const char *path)
{
    (void)path;
    return (long long)s_file_bytes;
}

// the decoder of a member. It counts each call
static long long member_decoded(const EngineBytesRequest *request)
{
    s_decoded += 1u;
    return (request->out_capacity <= FILE_BYTES) ? inflate_raw_decode(request) : ENGINE_BYTES_ERROR;
}

void setUp(void)
{
    cli_unity_begun();
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_tools, .bytes = EMBED_SIZEOF(s_tools), .val = 0);
    s_tools.decode[ENGINE_CODEC_DEFLATE] = member_decoded;
    s_tools.read = file_read;
    s_tools.size = file_size;
    s_decoded = 0u;
    s_file_bytes = 0ULL;
}

void tearDown(void)
{
    zip_resident_release();
}

static void error_cleared(void)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_error, .bytes = EMBED_SIZEOF(s_error), .val = 0);
}

static void put(unsigned long long value, unsigned int bytes)
{
    for (unsigned int place = 0u; place < bytes; place += 1u)
    {
        s_file[s_file_bytes] = (place < 8u) ? (unsigned char)((value >> (8u * place)) & 0xFFULL) : 0u;
        s_file_bytes += 1ULL;
    }
}

static void put_text(const char *text, unsigned int bytes)
{
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_file + s_file_bytes, .src = text, .bytes = bytes);
    s_file_bytes += bytes;
}

static void put_line(const char *text)
{
    // Explicit cast narrows the length of a short text of this file
    put_text(text, (unsigned int)EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = text, .cap = FILE_BYTES));
}

static void put_decimal(unsigned long long value)
{
    char digits[32];
    VerbaLinea line = mmgr_line_over(digits, EMBED_SIZEOF(digits));
    mmgr_line_decimal(&line, value, 1u);
    put_text(digits, (unsigned int)mmgr_line_finish(&line));
}

typedef long (*Describe)(const EngineDescribeRequest *request);
typedef long long (*Read)(const EngineArrayRead *request);

// The made file through a reader: its describe, then a whole read into ROOM_BYTES. The bytes past the room must stay.
// The bytes of the read, or -1 where the reader refuses the file
static long long file_taken(Describe describe, Read read)
{
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_out, .bytes = EMBED_SIZEOF(s_out), .val = GUARD_BYTE);
    error_cleared();
    const EngineDescribeRequest asked = {"made", EMBED_NULL, &s_tools, &extent, &s_error};
    long long taken = -1LL;
    if (describe(&asked) == 0L)
    {
        const EngineArrayRead request = {"made",          EMBED_NULL, &s_tools,   &extent,    0ULL,
                                         extent.sizes[0], s_out,      ROOM_BYTES, EMBED_NULL, &s_error};
        taken = read(&request);
    }
    TEST_ASSERT_TRUE(taken <= (long long)ROOM_BYTES);
    for (unsigned int at = ROOM_BYTES; at < EMBED_SIZEOF(s_out); at += 1u)
    {
        TEST_ASSERT_EQUAL_HEX8(GUARD_BYTE, s_out[at]);
    }
    return taken;
}

// Each number of the made file, `width` bytes at `places`, with each claim in it. The file is good before
static void numbers_claimed(Describe describe, Read read, const unsigned int *places, unsigned int count,
                            unsigned int width, long long whole)
{
    TEST_ASSERT_EQUAL_INT64(whole, file_taken(describe, read));
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_good, .src = s_file, .bytes = (embed_word)s_file_bytes);
    for (unsigned int at = 0u; at < (count * CLAIMS); at += 1u)
    {
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = s_file + places[at / CLAIMS],
                         .val = s_claims[at % CLAIMS], .width = (mmgr_endian_width)width);
        (void)file_taken(describe, read);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_file, .src = s_good, .bytes = (embed_word)s_file_bytes);
    }
}

void test_nifti_numbers(void)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file, .bytes = 1024u, .val = 0);
    put(540ULL, 4u);
    put_text("n+2\0\r\n\032\n", 8u);
    put(2ULL, 2u);
    put(8ULL, 2u);
    const unsigned long long sizes[8] = {2ULL, 4ULL, 2ULL, 1ULL, 1ULL, 1ULL, 1ULL, 1ULL};
    for (unsigned int at = 0u; at < 8u; at += 1u)
    {
        put(sizes[at], 8u);
    }
    s_file_bytes = 168ULL;
    put(544ULL, 8u);
    s_file_bytes = 552ULL;
    static const unsigned int s_places[] = {16u, 24u, 32u, 168u};
    numbers_claimed(nifti_describe, nifti_read, s_places, 4u, 8u, 8LL);
}

// a BigTIFF page of 4 by 2 bytes in one strip. Each tag holds one number of 8 bytes
void test_tiff_numbers(void)
{
    static const unsigned int s_tags[9][2] = {{256u, 4u},   {257u, 2u}, {258u, 8u}, {259u, 1u}, {262u, 1u},
                                              {273u, 212u}, {277u, 1u}, {278u, 2u}, {279u, 8u}};
    unsigned int places[21];
    put_text("II", 2u);
    put(43ULL, 2u);
    put(8ULL, 2u);
    put(0ULL, 2u);
    put(16ULL, 8u);
    put(9ULL, 8u);
    places[0] = 8u;
    places[1] = 16u;
    unsigned int count = 2u;
    for (unsigned int tag = 0u; tag < 9u; tag += 1u)
    {
        put(s_tags[tag][0], 2u);
        put(16ULL, 2u);
        places[count] = (unsigned int)s_file_bytes;
        put(1ULL, 8u);
        places[count + 1u] = (unsigned int)s_file_bytes;
        put(s_tags[tag][1], 8u);
        count += 2u;
    }
    places[count] = (unsigned int)s_file_bytes;
    put(0ULL, 8u);
    TEST_ASSERT_EQUAL_UINT64(212ULL, s_file_bytes);
    put(0x0102030405060708ULL, 8u);
    numbers_claimed(tiff_describe, tiff_read, places, count + 1u, 8u, 8LL);
}

static void npy_made(const char *fortran, unsigned long long rows, unsigned long long columns)
{
    s_file_bytes = 0ULL;
    put_text("\x93NUMPY\x01\0", 8u);
    put(0ULL, 2u);
    put_line("{'descr': '|u1', 'fortran_order': ");
    put_line(fortran);
    put_line(", 'shape': (");
    put_decimal(rows);
    put_line(", ");
    put_decimal(columns);
    put_line("), }\n");
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = s_file + 8u, .val = s_file_bytes - 10ULL,
                     .width = MMGR_ENDIAN_16);
    put(0ULL, 8u);
}

void test_npy_numbers(void)
{
    static const char *const s_orders[2] = {"False", "True"};
    for (unsigned int order = 0u; order < 2u; order += 1u)
    {
        npy_made(s_orders[order], 4ULL, 2ULL);
        TEST_ASSERT_EQUAL_INT64(8LL, file_taken(npy_describe, npy_read));
        for (unsigned int at = 0u; at < CLAIMS; at += 1u)
        {
            npy_made(s_orders[order], s_claims[at], 2ULL);
            TEST_ASSERT_TRUE(file_taken(npy_describe, npy_read) <= 0LL);
            npy_made(s_orders[order], 4ULL, s_claims[at]);
            TEST_ASSERT_TRUE(file_taken(npy_describe, npy_read) <= 0LL);
            npy_made(s_orders[order], s_claims[at], s_claims[at]);
            TEST_ASSERT_TRUE(file_taken(npy_describe, npy_read) <= 0LL);
        }
    }
}

static void nrrd_made(unsigned long long columns, unsigned long long rows, unsigned long long skipped)
{
    s_file_bytes = 0ULL;
    put_line("NRRD0004\ntype: uint8\ndimension: 2\nsizes: ");
    put_decimal(columns);
    put_line(" ");
    put_decimal(rows);
    put_line("\nencoding: raw\nbyte skip: ");
    put_decimal(skipped);
    put_line("\n\n");
    put(0ULL, 8u);
}

void test_nrrd_numbers(void)
{
    nrrd_made(4ULL, 2ULL, 0ULL);
    TEST_ASSERT_EQUAL_INT64(8LL, file_taken(nrrd_describe, nrrd_read));
    for (unsigned int at = 0u; at < CLAIMS; at += 1u)
    {
        nrrd_made(s_claims[at], 2ULL, 0ULL);
        TEST_ASSERT_TRUE(file_taken(nrrd_describe, nrrd_read) <= 0LL);
        nrrd_made(4ULL, s_claims[at], 0ULL);
        TEST_ASSERT_TRUE(file_taken(nrrd_describe, nrrd_read) <= 0LL);
        if (s_claims[at] != 0ULL)
        {
            nrrd_made(4ULL, 2ULL, s_claims[at]);
            TEST_ASSERT_EQUAL_INT64(-1LL, file_taken(nrrd_describe, nrrd_read));
        }
    }
}

// one card of a FITS header: the name, then the value from the 11th column
static void card(const char *name, const char *value)
{
    const unsigned long long from = s_file_bytes;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file + from, .bytes = 80u, .val = ' ');
    put_line(name);
    s_file_bytes = from + 8ULL;
    if (value[0] != '\0')
    {
        put_line("= ");
        put_line(value);
    }
    s_file_bytes = from + 80ULL;
}

static void card_number(const char *name, unsigned long long value)
{
    char digits[32];
    VerbaLinea line = mmgr_line_over(digits, EMBED_SIZEOF(digits));
    mmgr_line_decimal(&line, value, 1u);
    (void)mmgr_line_finish(&line);
    card(name, digits);
}

// the header filled with spaces to the end of its block of 2880 bytes
static void header_ended(void)
{
    card("END", "");
    const unsigned long long fill = (2880ULL - (s_file_bytes % 2880ULL)) % 2880ULL;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file + s_file_bytes, .bytes = (embed_word)fill, .val = ' ');
    s_file_bytes += fill;
}

static void fits_made(unsigned long long columns, unsigned long long rows)
{
    s_file_bytes = 0ULL;
    card("SIMPLE", "T");
    card("BITPIX", "8");
    card("NAXIS", "2");
    card_number("NAXIS1", columns);
    card_number("NAXIS2", rows);
    header_ended();
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file + s_file_bytes, .bytes = 2880u, .val = 0);
    s_file_bytes += 2880ULL;
}

void test_fits_numbers(void)
{
    fits_made(4ULL, 2ULL);
    TEST_ASSERT_EQUAL_INT64(8LL, file_taken(fits_describe, fits_read));
    for (unsigned int at = 0u; at < CLAIMS_PAST; at += 1u)
    {
        fits_made(s_claims[at], 2ULL);
        TEST_ASSERT_EQUAL_INT64(-1LL, file_taken(fits_describe, fits_read));
        fits_made(4ULL, s_claims[at]);
        TEST_ASSERT_EQUAL_INT64(-1LL, file_taken(fits_describe, fits_read));
        fits_made(s_claims[at], s_claims[at]);
        TEST_ASSERT_EQUAL_INT64(-1LL, file_taken(fits_describe, fits_read));
    }
}

// a tile-compressed image of 4 by 1 bytes, its one tile raw. `form` is the form of its column of descriptors
static void fits_tiled_made(const char *form, unsigned long long row_bytes)
{
    s_file_bytes = 0ULL;
    card("SIMPLE", "T");
    card("BITPIX", "8");
    card("NAXIS", "0");
    header_ended();
    card("XTENSION", "'BINTABLE'");
    card("BITPIX", "8");
    card("NAXIS", "2");
    card_number("NAXIS1", row_bytes);
    card("NAXIS2", "1");
    card("PCOUNT", "4");
    card("GCOUNT", "1");
    card("TFIELDS", "1");
    card("TTYPE1", "'COMPRESSED_DATA'");
    card("TFORM1", form);
    card("ZIMAGE", "T");
    card("ZBITPIX", "8");
    card("ZNAXIS", "2");
    card("ZNAXIS1", "4");
    card("ZNAXIS2", "1");
    card("ZCMPTYPE", "'NOCOMPRESS'");
    header_ended();
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file + s_file_bytes, .bytes = 2880u, .val = 0);
    s_file[s_file_bytes + 3ULL] = 4u;
    s_file_bytes += 2880ULL;
}

void test_a_fits_column_with_no_descriptor_gives_no_tiled_image(void)
{
    EngineArrayExtent extent;
    fits_tiled_made("'1PB(4)'", 8ULL);
    TEST_ASSERT_EQUAL_INT64(4LL, file_taken(fits_describe, fits_read));
    fits_tiled_made("'0PB(4)'", 0ULL);
    error_cleared();
    const EngineDescribeRequest request = {"made", EMBED_NULL, &s_tools, &extent, &s_error};
    // the unit is a table of no bytes a row, and no image of 4 by 1
    TEST_ASSERT_EQUAL_INT(0, (int)fits_describe(&request));
    TEST_ASSERT_FALSE((extent.sizes[0] == 1ULL) && (extent.sizes[1] == 4ULL));
}

// The directory of a zip with one member `name` of the method 8, which holds no data. The member claims `unpacked` and
// `packed` bytes in the fields of 64 bits (APPNOTE 4.5.3)
static void zip_made(const char *name, unsigned int name_bytes, unsigned long long unpacked, unsigned long long packed)
{
    s_file_bytes = 0ULL;
    put(0x04034B50ULL, 4u);
    put(20ULL, 2u);
    put(0ULL, 2u);
    put(8ULL, 2u);
    put(0ULL, 16u);
    put(name_bytes, 2u);
    put(0ULL, 2u);
    put_text(name, name_bytes);
    const unsigned long long directory = s_file_bytes;
    put(0x02014B50ULL, 4u);
    put(45ULL, 2u);
    put(45ULL, 2u);
    put(0ULL, 2u);
    put(8ULL, 2u);
    put(0ULL, 8u);
    put(0xFFFFFFFFULL, 4u);
    put(0xFFFFFFFFULL, 4u);
    put(name_bytes, 2u);
    put(20ULL, 2u);
    put(0ULL, 14u);
    put_text(name, name_bytes);
    put(1ULL, 2u);
    put(16ULL, 2u);
    put(unpacked, 8u);
    put(packed, 8u);
    const unsigned long long directory_bytes = s_file_bytes - directory;
    put(0x06054B50ULL, 4u);
    put(0ULL, 4u);
    put(1ULL, 2u);
    put(1ULL, 2u);
    put(directory_bytes, 4u);
    put(directory, 4u);
    put(0ULL, 2u);
}

// 1 where the walk of the made zip gives its entry
static int entry_given(void)
{
    ZipArchive archive;
    ZipEntry entry;
    unsigned long long at = 0ULL;
    error_cleared();
    TEST_ASSERT_TRUE(zip_archive_open(&s_tools, "made", &archive, &s_error));
    const int given = zip_entry_next(&archive, &at, &entry, &s_error);
    zip_archive_release(&archive);
    return given;
}

void test_a_zip_entry_past_a_signed_count_is_refused(void)
{
    zip_made("a.npy", 5u, 8ULL, 8ULL);
    TEST_ASSERT_TRUE(entry_given());
    zip_made("a.npy", 5u, (1ULL << 63u) - 1ULL, (1ULL << 63u) - 1ULL);
    TEST_ASSERT_TRUE(entry_given());
    for (unsigned int at = 0u; at < 4u; at += 1u)
    {
        zip_made("a.npy", 5u, s_claims[at], 8ULL);
        TEST_ASSERT_FALSE(entry_given());
        zip_made("a.npy", 5u, 8ULL, s_claims[at]);
        TEST_ASSERT_FALSE(entry_given());
    }
}

void test_no_claim_of_a_member_reaches_the_decoder(void)
{
    for (unsigned int at = 0u; at < CLAIMS_PAST; at += 1u)
    {
        zip_made("a.npy", 5u, s_claims[at], 0ULL);
        TEST_ASSERT_EQUAL_INT64(-1LL, file_taken(npy_describe, npy_read));
        zip_made("s/a.dcm", 7u, s_claims[at], 0ULL);
        zip_resident_release();
        TEST_ASSERT_EQUAL_INT(0, dicom_zip_has_member(&s_tools, "made", "s"));
        zip_resident_release();
        EngineArrayExtent extent;
        error_cleared();
        const EngineDescribeRequest request = {"made", "s", &s_tools, &extent, &s_error};
        TEST_ASSERT_EQUAL_INT(-1, (int)dicom_describe(&request));
        TEST_ASSERT_EQUAL_UINT(0u, s_decoded);
        zip_resident_release();
    }
    zip_made("a.npy", 5u, 8ULL, 0ULL);
    TEST_ASSERT_EQUAL_INT64(-1LL, file_taken(npy_describe, npy_read));
    TEST_ASSERT_TRUE(s_decoded != 0u);
}

// an element of DICOM of the explicit form, with a value of 16 bits
static void element_short(unsigned int group, unsigned int element, unsigned int value)
{
    put(group, 2u);
    put(element, 2u);
    put_text("US", 2u);
    put(2ULL, 2u);
    put(value, 2u);
}

// a DICOM file of one pixel, with `depth` sequences of undefined length, one inside the other
static void dicom_made(unsigned int depth)
{
    s_file_bytes = 0ULL;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_file, .bytes = 128u, .val = 0);
    s_file_bytes = 128ULL;
    put_text("DICM", 4u);
    put(0x00100002ULL, 4u);
    put_text("UI", 2u);
    put(20ULL, 2u);
    put_text("1.2.840.10008.1.2.1\0", 20u);
    for (unsigned int at = 0u; at < depth; at += 1u)
    {
        put(0x11400008ULL, 4u);
        put_text("SQ", 2u);
        put(0ULL, 2u);
        put(0xFFFFFFFFULL, 4u);
        put(0xE000FFFEULL, 4u);
        put(0xFFFFFFFFULL, 4u);
    }
    for (unsigned int at = 0u; at < depth; at += 1u)
    {
        put(0xE00DFFFEULL, 4u);
        put(0ULL, 4u);
        put(0xE0DDFFFEULL, 4u);
        put(0ULL, 4u);
    }
    element_short(0x0028u, 0x0002u, 1u);
    element_short(0x0028u, 0x0010u, 1u);
    element_short(0x0028u, 0x0011u, 1u);
    element_short(0x0028u, 0x0100u, 8u);
    put(0x00107FE0ULL, 4u);
    put_text("OW", 2u);
    put(0ULL, 2u);
    put(2ULL, 4u);
    put(0x0707ULL, 2u);
}

// the made DICOM file through a path of its own, since the reader keeps the last file by its path
static int dicom_taken(const char *path)
{
    EngineArrayExtent extent;
    error_cleared();
    const EngineDescribeRequest request = {path, EMBED_NULL, &s_tools, &extent, &s_error};
    return dicom_describe(&request) == 0L;
}

void test_dicom_sequences_have_a_most_depth(void)
{
    dicom_made(0u);
    TEST_ASSERT_TRUE(dicom_taken("none"));
    dicom_made(64u);
    TEST_ASSERT_TRUE(dicom_taken("most"));
    dicom_made(65u);
    TEST_ASSERT_FALSE(dicom_taken("past"));
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_REQUEST, s_error.type);
    dicom_made(7000u);
    TEST_ASSERT_FALSE(dicom_taken("far"));
    TEST_ASSERT_EQUAL_INT(ENGINE_ERROR_REQUEST, s_error.type);
}

// The one chunk of a zarr array of 8 bytes at `path`: a zstd frame of one raw block. Its head names `content` bytes, in
// 8 bytes (RFC 8878, 3.1.1.1)
static void zarr_chunk_made(const char *path, unsigned long long content)
{
    s_file_bytes = 0ULL;
    put(0xFD2FB528ULL, 4u);
    put(0xE0ULL, 1u);
    put(content, 8u);
    put((8ULL << 3u) | 1ULL, 3u);
    put(0x0807060504030201ULL, 8u);
    TEST_ASSERT_TRUE(platform_file_written(path, s_file, s_file_bytes));
}

// the box of the whole array through a cursor. The bytes past the room must stay
static long long zarr_chunk_taken(const char *root, int *open)
{
    static const unsigned long long s_low[1] = {0ULL};
    static const unsigned long long s_high[1] = {8ULL};
    ZarrLayout layout;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &layout, .bytes = EMBED_SIZEOF(layout), .val = 0);
    layout.format = ZARR_FORMAT_V2;
    layout.extent.rank = 1u;
    layout.extent.sizes[0] = 8ULL;
    layout.extent.element_bytes = 1u;
    layout.chunk[0] = 8ULL;
    layout.separator = '.';
    layout.chain.count = 1u;
    layout.chain.codec[0] = ENGINE_CODEC_ZSTD;
    s_tools.decode[ENGINE_CODEC_ZSTD] = zstd_decode;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_out, .bytes = EMBED_SIZEOF(s_out), .val = GUARD_BYTE);
    const ZarrReadRequest request = {root, &layout, &s_tools, 0ULL, 8ULL, s_out, 8ULL, s_low, s_high};
    static ZarrCursor s_cursor;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_cursor, .bytes = EMBED_SIZEOF(s_cursor), .val = 0);
    zarr_cursor_opened(&s_cursor, &request);
    *open = s_cursor.open;
    const long long taken = zarr_cursor_read(&s_cursor, &request);
    zarr_cursor_released(&s_cursor);
    for (unsigned int at = 8u; at < EMBED_SIZEOF(s_out); at += 1u)
    {
        TEST_ASSERT_EQUAL_HEX8(GUARD_BYTE, s_out[at]);
    }
    return taken;
}

void test_a_zstd_frame_of_no_real_content_opens_no_stream(void)
{
    // the most bytes of a block (RFC 8878, 3.1.1.2.4), which a stream adds to the content that a frame names
    static const unsigned long long s_block = 131072ULL;
    const unsigned long long contents[] = {~0ULL,       ~0ULL - 1ULL,        ~0ULL - s_block, ~0ULL - s_block + 1ULL,
                                           1ULL << 63u, (1ULL << 63u) - 1ULL};
    char root[PATH_MAX_LEN];
    char path[PATH_MAX_LEN];
    int open = 0;
    cli_unity_folder("claimed_sizes", root);
    EMBED_CALL(root_internal.full, JupyterRootCtx, .root = root, .relative = "0", .joined = path);
    zarr_chunk_made(path, 8ULL);
    TEST_ASSERT_EQUAL_INT64(8LL, zarr_chunk_taken(root, &open));
    TEST_ASSERT_TRUE(open);
    for (unsigned int at = 0u; at < (EMBED_SIZEOF(contents) / EMBED_SIZEOF(contents[0])); at += 1u)
    {
        zarr_chunk_made(path, contents[at]);
        TEST_ASSERT_EQUAL_INT64(ZARR_ERROR, zarr_chunk_taken(root, &open));
        TEST_ASSERT_FALSE(open);
    }
}
