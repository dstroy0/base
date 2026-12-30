// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// zstd_libzstd.h: the writer of zstd frames as libzstd writes them (zstd_libzstd.c, zstd_libzstd_entropy.c). The
// reader and the plain writer are in zstd.h
#ifndef ZSTD_LIBZSTD_H
#define ZSTD_LIBZSTD_H
#include "codecs/zstd/zstd.h"
#include "codecs/zstd/zstd_internal.h"

// the result of zstd_libzstd_encode where the frame it writes is not the one it must match
#define ZSTD_LIBZSTD_DIFFERS (-2LL)
// The releases of libzstd whose frames the writer gives: 1.5.6, 1.5.7, 1.5.5, 1.5.4, 1.5.2 and 1.4.5. Below btopt,
// 1.5.5 and 1.5.6 write the same frames. From btopt up, the parse of 1.5.5 differs from the parse of 1.5.6.
//
// The lazy searches of 1.5.4 differ from those of 1.5.5. 1.5.2 differs from 1.5.4 at each strategy. No release 1.5.3
// exists. 1.4.5 differs from 1.5.2 in its levels and its Huffman tables, and the writer gives its greedy, lazy and
// lazy2 searches only
#define ZSTD_LIBZSTD_RELEASE_156 0u
#define ZSTD_LIBZSTD_RELEASE_157 1u
#define ZSTD_LIBZSTD_RELEASE_155 2u
#define ZSTD_LIBZSTD_RELEASE_154 3u
#define ZSTD_LIBZSTD_RELEASE_152 4u
#define ZSTD_LIBZSTD_RELEASE_145 5u
#define ZSTD_LIBZSTD_RELEASES 6u
// The settings of libzstd that a frame records: the level, 0 for libzstd's default, and 1 where a checksum ends
// the frame. The release names the libzstd that wrote the frame. `unsized` is 0 for
// ZSTD_compress, which takes the input whole. It is 1 for a stream that never knew the input's size, as libtiff
// writes through ZSTD_compressStream and ZSTD_endStream. A file's frame comes back byte for byte only from the
// settings that wrote it
typedef struct
{
    int level;
    unsigned int checksum;
    unsigned int release;
    unsigned int unsized;
} ZstdLibzstdRecipe;
// The bytes `in` as one zstd frame into `out`, as libzstd writes them under `recipe`.
// `against`, where not EMBED_NULL, holds the frame the writer must give, and bytes past it may follow. The writer
// then stops at the first block that differs, and `out` may be EMBED_NULL
typedef struct
{
    const unsigned char *in;
    unsigned long long in_bytes;
    unsigned char *out;
    unsigned long long out_capacity;
    const unsigned char *against;
    unsigned long long against_bytes;
    ZstdLibzstdRecipe recipe;
} ZstdLibzstdRequest;
// The bytes of the frame, or ZSTD_LIBZSTD_DIFFERS where it is not the start of `against`. ENGINE_BYTES_ERROR marks
// a request out of range, a level whose search has no writer here, no memory, or a frame past `out_capacity`
// (zstd_libzstd.c)
long long zstd_libzstd_encode(const ZstdLibzstdRequest *request);

// A frame of `in_bytes` bytes as zstd_libzstd_encode writes it, coded as its bytes come a piece at a time. The
// stream holds the window of the search and one block more, and never the input whole. The frame goes to `out`
typedef struct
{
    void *state;
} ZstdLibzstdStream;

// The stream begun for an input of `in_bytes` bytes under `recipe`. A recipe with a checksum has no stream, since
// the checksum covers the input whole, and an unsized recipe has none either. 0, or -1 for a request out of range
// or no room in the pool
long zstd_libzstd_stream_begun(ZstdLibzstdStream *stream, unsigned long long in_bytes, ZstdLibzstdRecipe recipe,
                               unsigned char *out, unsigned long long out_capacity);

// The next `count` bytes of the input, coded as far as whole blocks reach. 0, or -1 where the input passes
// `in_bytes`
long zstd_libzstd_stream_put(ZstdLibzstdStream *stream, const unsigned char *bytes, unsigned long long count);

// The frame's end after the last byte of the input. The answer is the frame's bytes, or ENGINE_BYTES_ERROR where
// the input fell short or the frame passed `out_capacity`. The stream's cells go back
long long zstd_libzstd_stream_ended(ZstdLibzstdStream *stream);

// The stream's cells back to the pool, ended or not
void zstd_libzstd_stream_released(ZstdLibzstdStream *stream);

// The bytes of the cells that a stream of `in_bytes` bytes at `level` takes, and the window of its frame
unsigned long long zstd_libzstd_stream_held(unsigned long long in_bytes, int level);
unsigned long long zstd_libzstd_window(unsigned long long in_bytes, int level);

// The constants of the writer of libzstd's frames (zstd_libzstd.c), with the names of libzstd 1.5.6. They are its
// strategies, the repeat modes of a table, the most bits of a literal's code, and the largest table of states
#define ZSTD_LIBZSTD_FAST 1u
#define ZSTD_LIBZSTD_DFAST 2u
#define ZSTD_LIBZSTD_LAZY 4u
#define ZSTD_LIBZSTD_BTULTRA 8u
#define ZSTD_LIBZSTD_REPEAT_NONE 0u
#define ZSTD_LIBZSTD_REPEAT_CHECK 1u
#define ZSTD_LIBZSTD_REPEAT_VALID 2u
#define ZSTD_LIBZSTD_HUFFMAN_LOG 11u
#define ZSTD_LIBZSTD_FSE_LOG_MAX 12u
#define ZSTD_LIBZSTD_FSE_SYMBOLS 64u

// A Huffman table of the literals, in the form of libzstd's HUF_CElt. It holds the code and the bits of each symbol,
// then the most bits of the table and its largest symbol
typedef struct
{
    unsigned short value[ZSTD_HUFFMAN_WEIGHTS];
    unsigned char bits[ZSTD_HUFFMAN_WEIGHTS];
    unsigned int table_log;
    unsigned int max_symbol;
} ZstdLibzstdHuffman;

// A table of the states of a code, in the form of libzstd's FSE_CTable. It holds the next state of each cell by symbol.
// Then it holds the offset of each symbol into those, and the bits that the symbol takes. For a block, libzstd builds
// no table of more than 9 bits, the most that its sequences take
typedef struct
{
    unsigned short states[ZSTD_FSE_CELLS];
    unsigned int delta_bits[ZSTD_LIBZSTD_FSE_SYMBOLS];
    int delta_state[ZSTD_LIBZSTD_FSE_SYMBOLS];
    unsigned int table_log;
    unsigned int max_symbol;
} ZstdLibzstdFse;

// What a block leaves for the next: the tables of its literals and its three codes, each with its repeat mode
typedef struct
{
    ZstdLibzstdHuffman huffman;
    ZstdLibzstdFse literal_lengths;
    ZstdLibzstdFse offsets;
    ZstdLibzstdFse match_lengths;
    unsigned int huffman_repeat;
    unsigned int literal_lengths_repeat;
    unsigned int offsets_repeat;
    unsigned int match_lengths_repeat;
} ZstdLibzstdEntropy;

// One sequence as libzstd's seqDef holds it: its literals, its match less 3, and its offset past the repeat codes
typedef struct
{
    unsigned int literal_length;
    unsigned int match_base;
    unsigned int off_base;
} ZstdLibzstdSequence;

// A block's sequences and the room for their codes, three bytes for each sequence
typedef struct
{
    const ZstdLibzstdSequence *sequences;
    unsigned long long count;
    unsigned char *literal_codes;
    unsigned char *offset_codes;
    unsigned char *match_codes;
} ZstdLibzstdSequences;

// `raw` is 1 where libzstd sends the literals with no table (ZSTD_literalsCompressionIsDisabled). `release` is the
// release of the recipe
int zstd_libzstd_literals_put(ZstdWriter *writer, const unsigned char *literals, unsigned long long count,
                              const ZstdLibzstdEntropy *previous, ZstdLibzstdEntropy *next, unsigned int strategy,
                              unsigned int release, unsigned int suspect, unsigned int raw);

int zstd_libzstd_sequences_put(ZstdWriter *writer, const ZstdLibzstdSequences *block,
                               const ZstdLibzstdEntropy *previous, ZstdLibzstdEntropy *next, unsigned int strategy,
                               unsigned int release);
// ZSTD_LLcode and ZSTD_MLcode: the code of a literal length, and the code of a match length less 3
unsigned int zstd_libzstd_literal_code(unsigned int length);
unsigned int zstd_libzstd_match_code(unsigned int base);
// ZSTD_minGain: the bytes that a section or a block of `size` bytes must save to go compressed. btultra and btultra2
// ask for more
unsigned long long zstd_libzstd_gain(unsigned long long size, unsigned int strategy);
// ZSTD_seqToCodes: the code of the literal length, the offset and the match length of each sequence of `block`
void zstd_libzstd_codes_made(const ZstdLibzstdSequences *block);
// the bytes of a block's header, and the answer of zstd_libzstd_block_estimated where libzstd gives an error
#define ZSTD_BLOCK_HEADER 3ULL
#define ZSTD_LIBZSTD_ESTIMATE_FAILED (~0ULL)
// ZSTD_buildEntropyStatisticsAndEstimateSubBlockSize: the bytes of a block of these literals and these sequences. The
// estimate takes the tables of `previous`, and the block's header. zstd_libzstd_codes_made makes its codes first
unsigned long long zstd_libzstd_block_estimated(const unsigned char *literals, unsigned long long literal_count,
                                                const ZstdLibzstdSequences *block, const ZstdLibzstdEntropy *previous,
                                                unsigned int strategy, unsigned int release);

#endif
