// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// snappy_check.c: snappy_compress against the streams that the Snappy of pyarrow writes (snappy_vectors.py), and the
// parse of each stream replayed back to it.
//
//     snappy_check <folder>
//
// One hash of snappy_compress must write every stream of <folder>/streams.bin byte for byte from its input. The
// decoder must give the input back from each stream. The parse's record, with the input, must give the stream back
// through the replay. A record with one form changed, a stream cut short and a stream of other decoded bytes must
// each fail.
#include "codecs/snappy/snappy.h"
#include "endian/endian.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

unsigned long long program_pool_bytes(int count, char **words)
{
    (void)count;
    (void)words;
    return 1ULL << 28;
}

#define CHECK_PATH 1024u
#define CHECK_INPUTS 64u
#define CHECK_INPUT_BYTES (1u << 18)
#define CHECK_STREAMS_BYTES (1u << 24)

typedef struct
{
    unsigned int passed;
    unsigned int failed;
    unsigned char inputs[CHECK_INPUTS][CHECK_INPUT_BYTES];
    unsigned long long input_bytes[CHECK_INPUTS];
    unsigned char streams[CHECK_STREAMS_BYTES];
    unsigned char out[CHECK_INPUT_BYTES * 2u];
    unsigned char plain[CHECK_INPUT_BYTES];
    unsigned char record[CHECK_INPUT_BYTES * 4u];
    unsigned long long hash_matches[SNAPPY_HASHES];
} CheckCtx;

static CheckCtx s_check;

static const char *const s_hash_names[SNAPPY_HASHES] = {"shifted", "masked", "crc", "masked_wide", "crc_wide"};

static void check_line(const char *what, unsigned long long index, int passed)
{
    s_check.passed += passed ? 1u : 0u;
    s_check.failed += passed ? 0u : 1u;
    if (passed)
    {
        return;
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  FAIL  input ");
    mmgr_line_decimal(out, index, 1u);
    mmgr_line_put(out, ": ");
    mmgr_line_put(out, what);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

static int check_same(const unsigned char *one, const unsigned char *other, unsigned long long count)
{
    return (count == 0ULL) ||
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = one, .other = other, .bytes = (embed_word)count) == 0);
}

// One stream against its input: each hash of the compressor, the decode, the parse and replay, and the failures
static void check_stream(unsigned long long index, const unsigned char *stream, unsigned long long stream_bytes)
{
    const unsigned char *const data = s_check.inputs[index];
    const unsigned long long data_bytes = s_check.input_bytes[index];
    for (unsigned int hash = 0u; hash < SNAPPY_HASHES; hash += 1u)
    {
        const SnappyCompressRequest compress = {data, data_bytes, hash, s_check.out, EMBED_SIZEOF(s_check.out)};
        const long long written = snappy_compress(&compress);
        const int same = (written == (long long)stream_bytes) && check_same(s_check.out, stream, stream_bytes);
        s_check.hash_matches[hash] += same ? 1ULL : 0ULL;
        if (same || (written < 0LL))
        {
            check_line("snappy_compress writes a stream", index, written >= 0LL);
            continue;
        }
        // a stream of another hash must still decode to the input
        const EngineBytesRequest own = {s_check.out, (unsigned long long)written, s_check.plain,
                                        EMBED_SIZEOF(s_check.plain)};
        check_line("the stream of each hash decodes to its input", index,
                   (snappy_decode(&own) == (long long)data_bytes) && check_same(s_check.plain, data, data_bytes));
    }
    const EngineBytesRequest decode = {stream, stream_bytes, s_check.plain, EMBED_SIZEOF(s_check.plain)};
    check_line("the stream decodes to its input", index,
               (snappy_decode(&decode) == (long long)data_bytes) && check_same(s_check.plain, data, data_bytes));
    const SnappyParseRequest parse = {stream, stream_bytes, data_bytes, s_check.record, EMBED_SIZEOF(s_check.record)};
    const long long recorded = snappy_parse(&parse);
    const SnappyParseRequest sized = {stream, stream_bytes, data_bytes, EMBED_NULL, 0ULL};
    check_line("the parse sizes its record", index, (recorded > 0LL) && (snappy_parse(&sized) == recorded));
    unsigned long long used = 0ULL;
    const SnappyReplayRequest replay = {data,  data_bytes,  s_check.record,           (unsigned long long)recorded,
                                        &used, s_check.out, EMBED_SIZEOF(s_check.out)};
    const long long replayed = (recorded > 0LL) ? snappy_replay(&replay) : -1LL;
    check_line("the replay writes the stream again", index,
               (replayed == (long long)stream_bytes) && check_same(s_check.out, stream, stream_bytes) &&
                   (used == (unsigned long long)recorded));
    // Where the length's bytes and the count of tokens each take one byte, the record's third byte starts the first
    // token. A literal in the tag moved to the 1-byte form gives a longer stream
    if ((recorded > 3LL) && (data_bytes > 0ULL) && (s_check.record[1] < 0x80u) && (s_check.record[2] < 0x80u))
    {
        const unsigned char first = s_check.record[2];
        s_check.record[2] = (unsigned char)(first ^ 1u);
        const long long changed = snappy_replay(&replay);
        check_line("a record with one form changed gives another stream", index,
                   (changed < 0LL) || (changed != (long long)stream_bytes) ||
                       !check_same(s_check.out, stream, stream_bytes));
        s_check.record[2] = first;
    }
    const SnappyParseRequest short_stream = {stream, stream_bytes - 1ULL, data_bytes, EMBED_NULL, 0ULL};
    check_line("a stream cut short has no parse", index, (stream_bytes < 2ULL) || (snappy_parse(&short_stream) < 0LL));
    const SnappyParseRequest wrong_size = {stream, stream_bytes, data_bytes + 1ULL, EMBED_NULL, 0ULL};
    check_line("a stream of other decoded bytes has no parse", index, snappy_parse(&wrong_size) < 0LL);
}

static void check_path(char *path, const char *folder, const char *name, unsigned long long number, int numbered)
{
    VerbaLinea line = mmgr_line_over(path, CHECK_PATH);
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, name);
    if (numbered)
    {
        mmgr_line_decimal(&line, number, 1u);
    }
    (void)mmgr_line_finish(&line);
}

int program_main(int count, char **words)
{
    if (count != 2)
    {
        return 2;
    }
    char path[CHECK_PATH];
    unsigned int inputs = 0u;
    for (; inputs < CHECK_INPUTS; inputs += 1u)
    {
        check_path(path, words[1], "in_", inputs, 1);
        unsigned long long bytes = 0ULL;
        if (!platform_file_size(path, &bytes) ||
            !platform_file_read(path, s_check.inputs[inputs], CHECK_INPUT_BYTES, &s_check.input_bytes[inputs]))
        {
            break;
        }
    }
    check_path(path, words[1], "streams.bin", 0ULL, 0);
    unsigned long long total = 0ULL;
    const int read = platform_file_read(path, s_check.streams, EMBED_SIZEOF(s_check.streams), &total);
    check_line("the vectors read", 0ULL, read && (inputs != 0u) && (total != 0ULL));
    unsigned long long at = 0ULL;
    unsigned long long streams = 0ULL;
    while (read && ((total - at) >= 12ULL))
    {
        const unsigned long long index =
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = s_check.streams + at, .width = MMGR_ENDIAN_32);
        const unsigned long long bytes =
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = s_check.streams + at + 4u, .width = MMGR_ENDIAN_64);
        at += 12ULL;
        if ((index >= inputs) || (bytes > (total - at)))
        {
            check_line("a vector names its input and fits the file", index, 0);
            break;
        }
        check_stream(index, s_check.streams + at, bytes);
        at += bytes;
        streams += 1ULL;
    }
    // a copy whose offset is 0 is corrupt
    const unsigned char zero_offset[] = {0x08u, 0x00u, 'a', 0x01u, 0x00u};
    const SnappyParseRequest corrupt = {zero_offset, EMBED_SIZEOF(zero_offset), 8ULL, EMBED_NULL, 0ULL};
    check_line("an offset of 0 has no parse", 0ULL, snappy_parse(&corrupt) < 0LL);
    unsigned int matched = SNAPPY_HASHES;
    for (unsigned int hash = 0u; hash < SNAPPY_HASHES; hash += 1u)
    {
        matched = ((matched == SNAPPY_HASHES) && (s_check.hash_matches[hash] == streams)) ? hash : matched;
    }
    check_line("one hash writes every stream", 0ULL, (streams != 0ULL) && (matched != SNAPPY_HASHES));
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  snappy_check: ");
    mmgr_line_decimal(out, streams, 1u);
    mmgr_line_put(out, " streams, hash ");
    mmgr_line_put(out, (matched != SNAPPY_HASHES) ? s_hash_names[matched] : "none");
    for (unsigned int hash = 0u; hash < SNAPPY_HASHES; hash += 1u)
    {
        mmgr_line_put(out, (hash == 0u) ? " (" : ", ");
        mmgr_line_put(out, s_hash_names[hash]);
        mmgr_line_ch(out, ' ');
        mmgr_line_decimal(out, s_check.hash_matches[hash], 1u);
    }
    mmgr_line_put(out, "), ");
    mmgr_line_decimal(out, s_check.passed + s_check.failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_check.failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_check.failed == 0u) ? 0 : 1;
}
