// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// zstd_libzstd.c: a zstd frame written as libzstd writes it, byte for byte
//
// A file's zstd data comes back byte for byte only where the writer makes the same choices as the one that wrote it.
// RFC 8878 leaves those choices open. This writer therefore follows libzstd (zstd_compress.c, clevels.h, zstd_fast.c,
// zstd_double_fast.c, zstd_lazy.c and zstd_preSplit.c, Meta Platforms, BSD license) step for step. It takes the
// level's parameters from libzstd's tables and fits them to the input's size. It keeps the hash tables of the fast and
// the double-fast search, their steps, their repeat offsets and the blocks of 128 KiB. Each block goes compressed, raw
// or as one repeated byte by libzstd's tests, and zstd_libzstd_entropy.c codes its literals and sequences.
//
// The lazy strategies, greedy, lazy, lazy2 and btlazy2, take levels 4 to 15 by the input's size. Greedy, lazy and
// lazy2 search rows of places with a salted tag past a window of 16 KiB, and a chain of places otherwise. Btlazy2
// searches a binary tree of the places of each key. A new context of libzstd takes the same salt.
//
// Releases 1.5.2 to 1.5.6 write the same frames, and the recipe's release 0 names them. Release 1.5.7 differs in two
// ways. Its double-fast search takes a match at the lowest index of the window too. It takes a long match a byte on
// only where it is longer than the short match. Each full block after the first can also split before the search, by
// the counts of its bytes. The fast search and the lazy searches are the same in each release.
//
// The input is whole at the call. A zarr or numcodecs writer gives ZSTD_compress one chunk at a time, in the same way,
// and so does a parquet writer. Each chunk of libtiff goes to a stream that never knows its size. That frame names no
// size, takes the row of the largest inputs, and codes each block of 128 KiB as it fills.
//
// A level that libzstd searches by an optimal parse, btopt and past it, has no writer here yet, and its request is an
// error
#include "platform/platform.h"
#include "memoria_operor/memoria_operor.h"
#include "codecs/zstd/zstd_internal.h"

// libzstd's levels: the most, the default that level 0 names, and the least
#define ZSTD_LIBZSTD_LEVEL_MAX 22
#define ZSTD_LIBZSTD_LEVEL_DEFAULT 3
#define ZSTD_LIBZSTD_LEVEL_MIN (-131072)
// the index of the first byte of the input (ZSTD_WINDOW_START_INDEX): an index of 0 in a hash table is empty
#define ZSTD_LIBZSTD_START 2u
// libzstd corrects its indexes past 3.5 GiB, which this writer does not, and so it takes no longer input
#define ZSTD_LIBZSTD_INPUT_MAX ((3ULL << 29u) + (1ULL << 31u) - (unsigned long long)ZSTD_LIBZSTD_START)
// the bytes a hash reads, and the step of the search's skip, 2 to the power 8. The fast search counts its skip in pairs
// of places, and so its step grows at half the count
#define ZSTD_LIBZSTD_HASH_READ 8ULL
#define ZSTD_LIBZSTD_STEP_GROWTH 256ULL
#define ZSTD_LIBZSTD_FAST_GROWTH 128ULL
// the block that the 1.5.7 split can cut (zstd_preSplit.c), a full block of 128 KiB. The split cuts a block after the
// first only where the frame saved this many bytes. The split reads chunks of 8 KiB, or 512 bytes at the block's
// borders
#define ZSTD_LIBZSTD_SPLIT_BLOCK (128ULL * 1024ULL)
#define ZSTD_LIBZSTD_SPLIT_SAVINGS 3LL
#define ZSTD_LIBZSTD_SPLIT_CHUNK 8192ULL
#define ZSTD_LIBZSTD_SPLIT_SEGMENT 512ULL
// The split of a double-fast block counts each 43rd byte of a chunk. The split of a fast block counts each byte of a
// border. Those counts have a slot for each byte's value. The splits of the other strategies count more places by keys
// of 2 bytes, in 1024 slots at most. The threshold is 14 sixteenths of the product of two counts. It is 3 sixteenths
// more at the first chunk, and 1 less at each chunk after it
#define ZSTD_LIBZSTD_SPLIT_SLOTS 256u
#define ZSTD_LIBZSTD_SPLIT_KEYS 1024u
#define ZSTD_LIBZSTD_SPLIT_SAMPLE 43u
#define ZSTD_LIBZSTD_SPLIT_RATE 16ULL
#define ZSTD_LIBZSTD_SPLIT_BASE 14ULL
#define ZSTD_LIBZSTD_SPLIT_PENALTY 3ULL
// a block shorter than this goes raw untried. A compressed block shorter than the other takes a test for one byte
#define ZSTD_LIBZSTD_BLOCK_LEAST 7ULL
#define ZSTD_LIBZSTD_RLE_MAX 25ULL
// the room of one block's coded bytes: its literals raw, and its sequences at their longest
#define ZSTD_LIBZSTD_BLOCK_ROOM ((3ULL * ZSTD_BLOCK_MAXIMUM) + 1024ULL)
// libzstd's sizes: the least window, the bits of the window a resize starts at, and the least source bits
#define ZSTD_LIBZSTD_WINDOW_LOG_MIN 10u
#define ZSTD_LIBZSTD_WINDOW_RESIZE (1ULL << 30u)
#define ZSTD_LIBZSTD_HASH_LOG_MIN 6u
// the strategies of the lazy search, greedy, lazy and lazy2, and the strategy from which libzstd's cycle of a chain is
// one bit shorter
#define ZSTD_LIBZSTD_GREEDY 3u
#define ZSTD_LIBZSTD_LAZY2 5u
#define ZSTD_LIBZSTD_BTLAZY2 6u
// The lazy search steps over bytes that match nothing faster each 256 bytes past the anchor (kSearchStrength). Past a
// step of 8 it puts only the places it searches in its tables (kLazySkippingStep)
#define ZSTD_LIBZSTD_SEARCH_STRENGTH 8u
#define ZSTD_LIBZSTD_SKIPPING_STEP 8ULL
// The lazy search finds a match of 4 bytes at least, and its search of 4 to 6 bytes takes each other least match. An
// offset it has not found is libzstd's 999999999
#define ZSTD_LIBZSTD_SEARCH_LEAST 4u
#define ZSTD_LIBZSTD_SEARCH_MOST 6u
#define ZSTD_LIBZSTD_SEARCH_NONE 999999999u
// the mark of a place of the tree search that is not yet sorted (ZSTD_DUBT_UNSORTED_MARK)
#define ZSTD_LIBZSTD_UNSORTED 1u
// The rows of the row search: a tag of 8 bits for each place, then rows of 16 to 64 places by the search bits. The
// search ends 8 places more before the block's end, for libzstd's cache of hashes (ZSTD_ROW_HASH_CACHE_SIZE)
#define ZSTD_LIBZSTD_TAG_BITS 8u
#define ZSTD_LIBZSTD_TAG_MASK 0xFFu
#define ZSTD_LIBZSTD_ROW_LOG_MIN 4u
#define ZSTD_LIBZSTD_ROW_LOG_MAX 6u
#define ZSTD_LIBZSTD_ROW_CACHE 8ULL
// The row search uses a window of more than 2 to the power 14. A long match of more than 384 places puts only some of
// them in the rows: the first 96 and the last 32
#define ZSTD_LIBZSTD_ROW_WINDOW_LOG 14u
#define ZSTD_LIBZSTD_ROW_SKIP 384u
#define ZSTD_LIBZSTD_ROW_FIRST 96u
#define ZSTD_LIBZSTD_ROW_LAST 32u
// Before each block, libzstd moves the next place to put in the tables to 192 before the block at most. It does this
// only where that place is more than 384 before the block
#define ZSTD_LIBZSTD_UPDATE_GAP 384u
#define ZSTD_LIBZSTD_UPDATE_KEEP 192u
// the multiplier of ZSTD_bitmix (XXH3_rrmxmx), which mixes the salt of the row search's hash
#define ZSTD_LIBZSTD_MIX 0x9FB21C651E98DF25ULL
// the repeat offsets a frame starts from
#define ZSTD_LIBZSTD_REPEAT_ONE 1u
#define ZSTD_LIBZSTD_REPEAT_TWO 4u
#define ZSTD_LIBZSTD_REPEAT_THREE 8u

// libzstd's ZSTD_defaultCParameters (clevels.h), for inputs past 256 KiB, to 256 KiB, to 128 KiB and to 16 KiB. A row
// holds the window, chain and hash bits of a level, its search bits, least match, target length and strategy
static const unsigned short zstd_libzstd_levels[4][ZSTD_LIBZSTD_LEVEL_MAX + 1][7] = {
    {{19u, 12u, 13u, 1u, 6u, 1u, 1u},   {19u, 13u, 14u, 1u, 7u, 0u, 1u},   {20u, 15u, 16u, 1u, 6u, 0u, 1u},
     {21u, 16u, 17u, 1u, 5u, 0u, 2u},   {21u, 18u, 18u, 1u, 5u, 0u, 2u},   {21u, 18u, 19u, 3u, 5u, 2u, 3u},
     {21u, 18u, 19u, 3u, 5u, 4u, 4u},   {21u, 19u, 20u, 4u, 5u, 8u, 4u},   {21u, 19u, 20u, 4u, 5u, 16u, 5u},
     {22u, 20u, 21u, 4u, 5u, 16u, 5u},  {22u, 21u, 22u, 5u, 5u, 16u, 5u},  {22u, 21u, 22u, 6u, 5u, 16u, 5u},
     {22u, 22u, 23u, 6u, 5u, 32u, 5u},  {22u, 22u, 22u, 4u, 5u, 32u, 6u},  {22u, 22u, 23u, 5u, 5u, 32u, 6u},
     {22u, 23u, 23u, 6u, 5u, 32u, 6u},  {22u, 22u, 22u, 5u, 5u, 48u, 7u},  {23u, 23u, 22u, 5u, 4u, 64u, 7u},
     {23u, 23u, 22u, 6u, 3u, 64u, 8u},  {23u, 24u, 22u, 7u, 3u, 256u, 9u}, {25u, 25u, 23u, 7u, 3u, 256u, 9u},
     {26u, 26u, 24u, 7u, 3u, 512u, 9u}, {27u, 27u, 25u, 9u, 3u, 999u, 9u}},
    {{18u, 12u, 13u, 1u, 5u, 1u, 1u},    {18u, 13u, 14u, 1u, 6u, 0u, 1u},   {18u, 14u, 14u, 1u, 5u, 0u, 2u},
     {18u, 16u, 16u, 1u, 4u, 0u, 2u},    {18u, 16u, 17u, 3u, 5u, 2u, 3u},   {18u, 17u, 18u, 5u, 5u, 2u, 3u},
     {18u, 18u, 19u, 3u, 5u, 4u, 4u},    {18u, 18u, 19u, 4u, 4u, 4u, 4u},   {18u, 18u, 19u, 4u, 4u, 8u, 5u},
     {18u, 18u, 19u, 5u, 4u, 8u, 5u},    {18u, 18u, 19u, 6u, 4u, 8u, 5u},   {18u, 18u, 19u, 5u, 4u, 12u, 6u},
     {18u, 19u, 19u, 7u, 4u, 12u, 6u},   {18u, 18u, 19u, 4u, 4u, 16u, 7u},  {18u, 18u, 19u, 4u, 3u, 32u, 7u},
     {18u, 18u, 19u, 6u, 3u, 128u, 7u},  {18u, 19u, 19u, 6u, 3u, 128u, 8u}, {18u, 19u, 19u, 8u, 3u, 256u, 8u},
     {18u, 19u, 19u, 6u, 3u, 128u, 9u},  {18u, 19u, 19u, 8u, 3u, 256u, 9u}, {18u, 19u, 19u, 10u, 3u, 512u, 9u},
     {18u, 19u, 19u, 12u, 3u, 512u, 9u}, {18u, 19u, 19u, 13u, 3u, 999u, 9u}},
    {{17u, 12u, 12u, 1u, 5u, 1u, 1u},    {17u, 12u, 13u, 1u, 6u, 0u, 1u},   {17u, 13u, 15u, 1u, 5u, 0u, 1u},
     {17u, 15u, 16u, 2u, 5u, 0u, 2u},    {17u, 17u, 17u, 2u, 4u, 0u, 2u},   {17u, 16u, 17u, 3u, 4u, 2u, 3u},
     {17u, 16u, 17u, 3u, 4u, 4u, 4u},    {17u, 16u, 17u, 3u, 4u, 8u, 5u},   {17u, 16u, 17u, 4u, 4u, 8u, 5u},
     {17u, 16u, 17u, 5u, 4u, 8u, 5u},    {17u, 16u, 17u, 6u, 4u, 8u, 5u},   {17u, 17u, 17u, 5u, 4u, 8u, 6u},
     {17u, 18u, 17u, 7u, 4u, 12u, 6u},   {17u, 18u, 17u, 3u, 4u, 12u, 7u},  {17u, 18u, 17u, 4u, 3u, 32u, 7u},
     {17u, 18u, 17u, 6u, 3u, 256u, 7u},  {17u, 18u, 17u, 6u, 3u, 128u, 8u}, {17u, 18u, 17u, 8u, 3u, 256u, 8u},
     {17u, 18u, 17u, 10u, 3u, 512u, 8u}, {17u, 18u, 17u, 5u, 3u, 256u, 9u}, {17u, 18u, 17u, 7u, 3u, 512u, 9u},
     {17u, 18u, 17u, 9u, 3u, 512u, 9u},  {17u, 18u, 17u, 11u, 3u, 999u, 9u}},
    {{14u, 12u, 13u, 1u, 5u, 1u, 1u},   {14u, 14u, 15u, 1u, 5u, 0u, 1u},   {14u, 14u, 15u, 1u, 4u, 0u, 1u},
     {14u, 14u, 15u, 2u, 4u, 0u, 2u},   {14u, 14u, 14u, 4u, 4u, 2u, 3u},   {14u, 14u, 14u, 3u, 4u, 4u, 4u},
     {14u, 14u, 14u, 4u, 4u, 8u, 5u},   {14u, 14u, 14u, 6u, 4u, 8u, 5u},   {14u, 14u, 14u, 8u, 4u, 8u, 5u},
     {14u, 15u, 14u, 5u, 4u, 8u, 6u},   {14u, 15u, 14u, 9u, 4u, 8u, 6u},   {14u, 15u, 14u, 3u, 4u, 12u, 7u},
     {14u, 15u, 14u, 4u, 3u, 24u, 7u},  {14u, 15u, 14u, 5u, 3u, 32u, 8u},  {14u, 15u, 15u, 6u, 3u, 64u, 8u},
     {14u, 15u, 15u, 7u, 3u, 256u, 8u}, {14u, 15u, 15u, 5u, 3u, 48u, 9u},  {14u, 15u, 15u, 6u, 3u, 128u, 9u},
     {14u, 15u, 15u, 7u, 3u, 256u, 9u}, {14u, 15u, 15u, 8u, 3u, 256u, 9u}, {14u, 15u, 15u, 8u, 3u, 512u, 9u},
     {14u, 15u, 15u, 9u, 3u, 512u, 9u}, {14u, 15u, 15u, 10u, 3u, 999u, 9u}}};

// The repeat offsets and the entropy tables a block leaves (ZSTD_compressedBlockState_t)
typedef struct
{
    unsigned int rep[ZSTD_REPEATS];
    ZstdLibzstdEntropy entropy;
} ZstdLibzstdBlockState;

// The state of one frame. It holds the parameters, the input, the two hash tables and the window. It also holds the
// sequences of the block, the two block states, and the output with the frame to match. `savings` is the input's
// bytes less the coded bytes of the blocks so far, which the 1.5.7 split weighs. `unsized` is 1 for a stream that
// never knew the input's size.
//
// The lazy search keeps a chain of the places of each key, or rows of places with a tag for each. `row` is 1 for
// the rows, and `salt` mixes their hash. `next_to_update` is the next place to put in the tables, and
// `lazy_skipping` is 1 while the search puts only the places it searches
typedef struct
{
    const unsigned char *in;
    unsigned long long in_bytes;
    unsigned int release;
    unsigned int unsized;
    unsigned int window_log;
    unsigned int chain_log;
    unsigned int hash_log;
    unsigned int search_log;
    unsigned int min_match;
    unsigned int target_length;
    unsigned int strategy;
    unsigned long long block_size;
    long long savings;
    unsigned int *hash_long;
    unsigned int *hash_small;
    unsigned int *chain;
    unsigned char *tags;
    unsigned int row;
    unsigned int row_log;
    unsigned long long salt;
    unsigned int next_to_update;
    unsigned int lazy_skipping;
    unsigned int dict_limit;
    ZstdLibzstdSequence *sequences;
    unsigned long long sequence_count;
    unsigned long long sequence_room;
    unsigned char *literals;
    unsigned long long literal_count;
    unsigned char *codes;
    unsigned char *block;
    ZstdLibzstdBlockState *previous;
    ZstdLibzstdBlockState *next;
    unsigned int first_block;
    unsigned char *out;
    unsigned long long out_capacity;
    const unsigned char *against;
    unsigned long long against_bytes;
    unsigned long long written;
    unsigned int differs;
    unsigned int overflow;
} ZstdLibzstdFrame;

// `bytes` after the frame's bytes before them: into `out` where there is one, and against the frame to match
static void zstd_libzstd_emitted(ZstdLibzstdFrame *f, const unsigned char *bytes, unsigned long long count)
{
    if ((count == 0ULL) || (f->differs != 0u))
    {
        return;
    }
    if ((f->against != EMBED_NULL) &&
        ((f->written > f->against_bytes) || ((f->against_bytes - f->written) < count) ||
         (EMBED_CALL(memor.cmp, MemoriaCfg, .src = &f->against[f->written], .other = bytes, .bytes = count) != 0)))
    {
        f->differs = 1u;
        return;
    }
    if (f->out != EMBED_NULL)
    {
        if ((f->written > f->out_capacity) || ((f->out_capacity - f->written) < count))
        {
            f->overflow = 1u;
        }
        else
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &f->out[f->written], .src = bytes, .bytes = count);
        }
    }
    f->written += count;
}

// `value` as `count` bytes, the low byte first, after the frame's bytes
static void zstd_libzstd_emitted_word(ZstdLibzstdFrame *f, unsigned long long value, unsigned int count)
{
    unsigned char bytes[8];
    (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes, .val = value, .width = (mmgr_endian_width)count);
    zstd_libzstd_emitted(f, bytes, count);
}

// ZSTD_hashPtrSalted: the least match's bytes, 4 to 8, times libzstd's prime and mixed with `salt`, the top `bits`
// bits. A hash of 4 bytes mixes only the low 32 bits of the salt
static unsigned int zstd_libzstd_hash_salted(const unsigned char *at, unsigned int bits, unsigned int match,
                                             unsigned long long salt)
{
    if (match == 4u)
    {
        const unsigned int word =
            (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_32);
        // Explicit cast takes the low 32 bits of the salt, as ZSTD_hash4PtrS takes them
        return ((word * 2654435761u) ^ (unsigned int)salt) >> (32u - bits);
    }
    static const unsigned long long primes[4] = {889523592379ULL, 227718039650203ULL, 58295818150454627ULL,
                                                 0xCF1BBCDCB7A56463ULL};
    const unsigned long long word = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_64);
    return (unsigned int)((((word << (64u - (8u * match))) * primes[match - 5u]) ^ salt) >> (64u - bits));
}

// ZSTD_hashPtr: the hash with no salt
static unsigned int zstd_libzstd_hash(const unsigned char *at, unsigned int bits, unsigned int match)
{
    return zstd_libzstd_hash_salted(at, bits, match, 0ULL);
}

// ZSTD_count: the bytes at `a` that equal those at `b`, up to `limit`
static unsigned long long zstd_libzstd_count(const unsigned char *in, unsigned long long a, unsigned long long b,
                                             unsigned long long limit)
{
    const unsigned long long start = a;
    while (((a + 8ULL) <= limit) &&
           (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[a], .width = MMGR_ENDIAN_64) ==
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[b], .width = MMGR_ENDIAN_64)))
    {
        a += 8ULL;
        b += 8ULL;
    }
    while ((a < limit) && (in[a] == in[b]))
    {
        a += 1ULL;
        b += 1ULL;
    }
    return a - start;
}

// ZSTD_getLowestPrefixIndex: the least index a match may reach, the window back from `current`
static unsigned int zstd_libzstd_lowest(const ZstdLibzstdFrame *f, unsigned int current)
{
    const unsigned int distance = 1u << f->window_log;
    return ((current - f->dict_limit) > distance) ? (current - distance) : f->dict_limit;
}

// ZSTD_storeSeq: a sequence of `literal_length` literals from `anchor`, then a match of `match_length`
static void zstd_libzstd_stored(ZstdLibzstdFrame *f, unsigned long long literal_length, unsigned long long anchor,
                                unsigned int off_base, unsigned long long match_length)
{
    if (literal_length != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &f->literals[f->literal_count], .src = &f->in[anchor],
                   .bytes = literal_length);
    }
    f->literal_count += literal_length;
    ZstdLibzstdSequence *const one = &f->sequences[f->sequence_count];
    one->literal_length = (unsigned int)literal_length;
    one->match_base = (unsigned int)(match_length - 3ULL);
    one->off_base = off_base;
    f->sequence_count += 1ULL;
}

// 1 where the index `index` of a hash table names a byte the search may match. 1.5.7 takes the window's lowest index
// too (ZSTD_selectAddr), and 1.5.6 takes only the indexes above it
static int zstd_libzstd_reached(const ZstdLibzstdFrame *f, unsigned int index, unsigned int prefix_index)
{
    return (index > prefix_index) || ((f->release == ZSTD_LIBZSTD_RELEASE_157) && (index == prefix_index));
}

// The match of 1.5.7's _search_next_long: the short match at `ip` from `index_small`, or the long match a byte on from
// `index_long_1` where that is longer. Then the match grows back toward the anchor. `*ip`, `*length` and `*offset`
// take the match
static void zstd_libzstd_next_long(const ZstdLibzstdFrame *f, unsigned long long *ip, unsigned long long ip1,
                                   unsigned int index_small, unsigned int index_long_1, unsigned int prefix_index,
                                   unsigned long long anchor, unsigned long long end, unsigned long long *length,
                                   unsigned int *offset)
{
    const unsigned char *const in = f->in;
    const unsigned long long prefix = prefix_index - ZSTD_LIBZSTD_START;
    unsigned long long candidate = index_small - ZSTD_LIBZSTD_START;
    *length = zstd_libzstd_count(in, *ip + 4ULL, candidate + 4ULL, end) + 4ULL;
    *offset = (unsigned int)(*ip - candidate);
    if (index_long_1 > prefix_index)
    {
        const unsigned long long far = index_long_1 - ZSTD_LIBZSTD_START;
        if (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[far], .width = MMGR_ENDIAN_64) ==
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip1], .width = MMGR_ENDIAN_64))
        {
            const unsigned long long long_length = zstd_libzstd_count(in, ip1 + 8ULL, far + 8ULL, end) + 8ULL;
            if (long_length > *length)
            {
                *ip = ip1;
                *length = long_length;
                *offset = (unsigned int)(ip1 - far);
                candidate = far;
            }
        }
    }
    while ((*ip > anchor) && (candidate > prefix) && (in[*ip - 1ULL] == in[candidate - 1ULL]))
    {
        *ip -= 1ULL;
        candidate -= 1ULL;
        *length += 1ULL;
    }
}

// ZSTD_compressBlock_doubleFast_noDict_generic: the sequences of the block from `start` of `size` bytes, its repeat
// offsets in `rep`. A long hash of 8 bytes and a short one of the least match each name the latest place of a key.
// The search tries the repeat offset, then the long match, then the short one with a long one a byte on. It steps
// faster through bytes that match nothing. The answer is the literals the block ends with
static unsigned long long zstd_libzstd_dfast(ZstdLibzstdFrame *f, unsigned int *rep, unsigned long long start,
                                             unsigned long long size)
{
    const unsigned char *const in = f->in;
    unsigned int *const hash_long = f->hash_long;
    unsigned int *const hash_small = f->hash_small;
    const unsigned int bits_long = f->hash_log;
    const unsigned int bits_small = f->chain_log;
    const unsigned int match = f->min_match;
    const unsigned long long end = start + size;
    const unsigned int prefix_index = zstd_libzstd_lowest(f, (unsigned int)end + ZSTD_LIBZSTD_START);
    const unsigned long long prefix = prefix_index - ZSTD_LIBZSTD_START;
    unsigned long long anchor = start;
    unsigned int offset_1 = rep[0];
    unsigned int offset_2 = rep[1];
    unsigned int saved_1 = 0u;
    unsigned int saved_2 = 0u;
    unsigned long long ip = start + ((start == prefix) ? 1ULL : 0ULL);
    {
        const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
        const unsigned int max_rep = current - zstd_libzstd_lowest(f, current);
        if (offset_2 > max_rep)
        {
            saved_2 = offset_2;
            offset_2 = 0u;
        }
        if (offset_1 > max_rep)
        {
            saved_1 = offset_1;
            offset_1 = 0u;
        }
    }
    while ((ip + 1ULL + ZSTD_LIBZSTD_HASH_READ) <= end)
    {
        unsigned long long step = 1ULL;
        unsigned long long next_step = ip + ZSTD_LIBZSTD_STEP_GROWTH;
        unsigned long long ip1 = ip + step;
        unsigned long long length = 0ULL;
        unsigned int offset = 0u;
        unsigned int current = 0u;
        unsigned int stored_rep = 0u;
        unsigned int found = 0u;
        unsigned int long_0 = zstd_libzstd_hash(&in[ip], bits_long, 8u);
        unsigned int index_long_0 = hash_long[long_0];
        unsigned int long_1 = 0u;
        unsigned int index_long_1 = 0u;
        unsigned int index_small = 0u;
        do
        {
            const unsigned int small = zstd_libzstd_hash(&in[ip], bits_small, match);
            index_small = hash_small[small];
            current = (unsigned int)ip + ZSTD_LIBZSTD_START;
            hash_long[long_0] = current;
            hash_small[small] = current;
            if ((offset_1 > 0u) &&
                (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip + 1ULL - offset_1],
                            .width = MMGR_ENDIAN_32) ==
                 EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip + 1ULL], .width = MMGR_ENDIAN_32)))
            {
                length = zstd_libzstd_count(in, ip + 5ULL, ip + 5ULL - offset_1, end) + 4ULL;
                ip += 1ULL;
                stored_rep = 1u;
            }
            if (stored_rep == 0u)
            {
                long_1 = zstd_libzstd_hash(&in[ip1], bits_long, 8u);
            }
            if ((stored_rep == 0u) && zstd_libzstd_reached(f, index_long_0, prefix_index))
            {
                unsigned long long candidate = index_long_0 - ZSTD_LIBZSTD_START;
                if (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[candidate], .width = MMGR_ENDIAN_64) ==
                    EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip], .width = MMGR_ENDIAN_64))
                {
                    length = zstd_libzstd_count(in, ip + 8ULL, candidate + 8ULL, end) + 8ULL;
                    offset = (unsigned int)(ip - candidate);
                    while ((ip > anchor) && (candidate > prefix) && (in[ip - 1ULL] == in[candidate - 1ULL]))
                    {
                        ip -= 1ULL;
                        candidate -= 1ULL;
                        length += 1ULL;
                    }
                    found = 1u;
                }
            }
            if ((stored_rep == 0u) && (found == 0u))
            {
                index_long_1 = hash_long[long_1];
            }
            if ((stored_rep == 0u) && (found == 0u) && zstd_libzstd_reached(f, index_small, prefix_index))
            {
                const unsigned long long candidate = index_small - ZSTD_LIBZSTD_START;
                if (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[candidate], .width = MMGR_ENDIAN_32) ==
                    EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip], .width = MMGR_ENDIAN_32))
                {
                    found = 2u;
                }
            }
            if ((stored_rep == 0u) && (found == 0u))
            {
                if (ip1 >= next_step)
                {
                    step += 1ULL;
                    next_step += ZSTD_LIBZSTD_STEP_GROWTH;
                }
                ip = ip1;
                ip1 += step;
                long_0 = long_1;
                index_long_0 = index_long_1;
            }
        } while ((stored_rep == 0u) && (found == 0u) && ((ip1 + ZSTD_LIBZSTD_HASH_READ) <= end));
        if ((stored_rep == 0u) && (found == 0u))
        {
            break;
        }
        if (stored_rep != 0u)
        {
            zstd_libzstd_stored(f, ip - anchor, anchor, ZSTD_LIBZSTD_REPEAT_ONE, length);
        }
        else
        {
            if ((found == 2u) && (f->release == ZSTD_LIBZSTD_RELEASE_157))
            {
                zstd_libzstd_next_long(f, &ip, ip1, index_small, index_long_1, prefix_index, anchor, end, &length,
                                       &offset);
            }
            else if (found == 2u)
            {
                // _search_next_long of 1.5.6: a long match a byte on wins over the short one here
                unsigned int long_next = 0u;
                if (index_long_1 > prefix_index)
                {
                    unsigned long long candidate = index_long_1 - ZSTD_LIBZSTD_START;
                    if (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[candidate], .width = MMGR_ENDIAN_64) ==
                        EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip1], .width = MMGR_ENDIAN_64))
                    {
                        ip = ip1;
                        length = zstd_libzstd_count(in, ip + 8ULL, candidate + 8ULL, end) + 8ULL;
                        offset = (unsigned int)(ip - candidate);
                        while ((ip > anchor) && (candidate > prefix) && (in[ip - 1ULL] == in[candidate - 1ULL]))
                        {
                            ip -= 1ULL;
                            candidate -= 1ULL;
                            length += 1ULL;
                        }
                        long_next = 1u;
                    }
                }
                if (long_next == 0u)
                {
                    unsigned long long candidate = index_small - ZSTD_LIBZSTD_START;
                    length = zstd_libzstd_count(in, ip + 4ULL, candidate + 4ULL, end) + 4ULL;
                    offset = (unsigned int)(ip - candidate);
                    while ((ip > anchor) && (candidate > prefix) && (in[ip - 1ULL] == in[candidate - 1ULL]))
                    {
                        ip -= 1ULL;
                        candidate -= 1ULL;
                        length += 1ULL;
                    }
                }
            }
            offset_2 = offset_1;
            offset_1 = offset;
            // libzstd writes the long hash a byte on back only while that place stays inside the match
            if (step < 4ULL)
            {
                hash_long[long_1] = (unsigned int)ip1 + ZSTD_LIBZSTD_START;
            }
            zstd_libzstd_stored(f, ip - anchor, anchor, offset + ZSTD_REPEATS, length);
        }
        ip += length;
        anchor = ip;
        if ((ip + ZSTD_LIBZSTD_HASH_READ) <= end)
        {
            const unsigned int insert = current + 2u;
            const unsigned long long insert_at = insert - ZSTD_LIBZSTD_START;
            hash_long[zstd_libzstd_hash(&in[insert_at], bits_long, 8u)] = insert;
            hash_long[zstd_libzstd_hash(&in[ip - 2ULL], bits_long, 8u)] =
                (unsigned int)(ip - 2ULL) + ZSTD_LIBZSTD_START;
            hash_small[zstd_libzstd_hash(&in[insert_at], bits_small, match)] = insert;
            hash_small[zstd_libzstd_hash(&in[ip - 1ULL], bits_small, match)] =
                (unsigned int)(ip - 1ULL) + ZSTD_LIBZSTD_START;
            while (((ip + ZSTD_LIBZSTD_HASH_READ) <= end) && (offset_2 > 0u) &&
                   (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip], .width = MMGR_ENDIAN_32) ==
                    EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip - offset_2], .width = MMGR_ENDIAN_32)))
            {
                const unsigned long long repeat = zstd_libzstd_count(in, ip + 4ULL, ip + 4ULL - offset_2, end) + 4ULL;
                const unsigned int held = offset_2;
                offset_2 = offset_1;
                offset_1 = held;
                hash_small[zstd_libzstd_hash(&in[ip], bits_small, match)] = (unsigned int)ip + ZSTD_LIBZSTD_START;
                hash_long[zstd_libzstd_hash(&in[ip], bits_long, 8u)] = (unsigned int)ip + ZSTD_LIBZSTD_START;
                zstd_libzstd_stored(f, 0ULL, anchor, ZSTD_LIBZSTD_REPEAT_ONE, repeat);
                ip += repeat;
                anchor = ip;
            }
        }
    }
    // an offset that started out of the window and came back in moves the saved one down a place
    saved_2 = ((saved_1 != 0u) && (offset_1 != 0u)) ? saved_1 : saved_2;
    rep[0] = (offset_1 != 0u) ? offset_1 : saved_1;
    rep[1] = (offset_2 != 0u) ? offset_2 : saved_2;
    return end - anchor;
}

// ZSTD_match4Found: 1 where the index `index` is in reach and its 4 bytes equal those at `ip`
static int zstd_libzstd_four(const unsigned char *in, unsigned long long ip, unsigned int index,
                             unsigned int prefix_index)
{
    return (index >= prefix_index) &&
           (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[index - ZSTD_LIBZSTD_START],
                       .width = MMGR_ENDIAN_32) ==
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip], .width = MMGR_ENDIAN_32));
}

// ZSTD_compressBlock_fast_noDict_generic: the sequences of the block from `start` of `size` bytes, its repeat offsets
// in `rep`. One hash of the least match names the latest place of a key. The search tests two places a step apart and
// the repeat offset at the second, then moves on by the step. The step grows by 1 each 128 places. The answer is the
// literals the block ends with
static unsigned long long zstd_libzstd_fast(ZstdLibzstdFrame *f, unsigned int *rep, unsigned long long start,
                                            unsigned long long size)
{
    const unsigned char *const in = f->in;
    unsigned int *const table = f->hash_long;
    const unsigned int bits = f->hash_log;
    // libzstd has a search for a least match of 4 to 7, and the search for 4 takes each other least match
    const unsigned int match = ((f->min_match >= 5u) && (f->min_match <= 7u)) ? f->min_match : 4u;
    const unsigned long long step_size = f->target_length + ((f->target_length == 0u) ? 1ULL : 0ULL) + 1ULL;
    const unsigned long long end = start + size;
    const unsigned long long limit = (size > ZSTD_LIBZSTD_HASH_READ) ? (end - ZSTD_LIBZSTD_HASH_READ) : start;
    const unsigned int prefix_index = zstd_libzstd_lowest(f, (unsigned int)end + ZSTD_LIBZSTD_START);
    const unsigned long long prefix = prefix_index - ZSTD_LIBZSTD_START;
    unsigned long long anchor = start;
    unsigned long long ip0 = start + ((start == prefix) ? 1ULL : 0ULL);
    unsigned int offset_1 = rep[0];
    unsigned int offset_2 = rep[1];
    unsigned int saved_1 = 0u;
    unsigned int saved_2 = 0u;
    {
        const unsigned int current = (unsigned int)ip0 + ZSTD_LIBZSTD_START;
        const unsigned int max_rep = current - zstd_libzstd_lowest(f, current);
        if (offset_2 > max_rep)
        {
            saved_2 = offset_2;
            offset_2 = 0u;
        }
        if (offset_1 > max_rep)
        {
            saved_1 = offset_1;
            offset_1 = 0u;
        }
    }
    for (;;)
    {
        unsigned long long step = step_size;
        unsigned long long next_step = ip0 + ZSTD_LIBZSTD_FAST_GROWTH;
        unsigned long long ip1 = ip0 + 1ULL;
        unsigned long long ip2 = ip0 + step;
        unsigned long long ip3 = ip2 + 1ULL;
        if (ip3 >= limit)
        {
            break;
        }
        unsigned int hash0 = zstd_libzstd_hash(&in[ip0], bits, match);
        unsigned int hash1 = zstd_libzstd_hash(&in[ip1], bits, match);
        unsigned int match_index = table[hash0];
        unsigned int current0 = 0u;
        unsigned long long match0 = 0ULL;
        unsigned long long length = 0ULL;
        unsigned int off_base = 0u;
        // 1 where the repeat offset matches, 2 where the hash names a match
        unsigned int found = 0u;
        do
        {
            current0 = (unsigned int)ip0 + ZSTD_LIBZSTD_START;
            table[hash0] = current0;
            if ((offset_1 > 0u) &&
                (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip2], .width = MMGR_ENDIAN_32) ==
                 EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip2 - offset_1], .width = MMGR_ENDIAN_32)))
            {
                ip0 = ip2;
                match0 = ip0 - offset_1;
                length = (in[ip0 - 1ULL] == in[match0 - 1ULL]) ? 1ULL : 0ULL;
                ip0 -= length;
                match0 -= length;
                off_base = ZSTD_LIBZSTD_REPEAT_ONE;
                length += 4ULL;
                table[hash1] = (unsigned int)ip1 + ZSTD_LIBZSTD_START;
                found = 1u;
                break;
            }
            if (zstd_libzstd_four(in, ip0, match_index, prefix_index))
            {
                table[hash1] = (unsigned int)ip1 + ZSTD_LIBZSTD_START;
                found = 2u;
                break;
            }
            match_index = table[hash1];
            hash0 = hash1;
            hash1 = zstd_libzstd_hash(&in[ip2], bits, match);
            ip0 = ip1;
            ip1 = ip2;
            ip2 = ip3;
            current0 = (unsigned int)ip0 + ZSTD_LIBZSTD_START;
            table[hash0] = current0;
            if (zstd_libzstd_four(in, ip0, match_index, prefix_index))
            {
                // libzstd writes the place a byte on back only while that place stays inside the match
                if (step <= 4ULL)
                {
                    table[hash1] = (unsigned int)ip1 + ZSTD_LIBZSTD_START;
                }
                found = 2u;
                break;
            }
            match_index = table[hash1];
            hash0 = hash1;
            hash1 = zstd_libzstd_hash(&in[ip2], bits, match);
            ip0 = ip1;
            ip1 = ip2;
            ip2 = ip0 + step;
            ip3 = ip1 + step;
            if (ip2 >= next_step)
            {
                step += 1ULL;
                next_step += ZSTD_LIBZSTD_FAST_GROWTH;
            }
        } while (ip3 < limit);
        if (found == 0u)
        {
            break;
        }
        if (found == 2u)
        {
            match0 = match_index - ZSTD_LIBZSTD_START;
            offset_2 = offset_1;
            offset_1 = (unsigned int)(ip0 - match0);
            off_base = offset_1 + ZSTD_REPEATS;
            length = 4ULL;
            while ((ip0 > anchor) && (match0 > prefix) && (in[ip0 - 1ULL] == in[match0 - 1ULL]))
            {
                ip0 -= 1ULL;
                match0 -= 1ULL;
                length += 1ULL;
            }
        }
        length += zstd_libzstd_count(in, ip0 + length, match0 + length, end);
        zstd_libzstd_stored(f, ip0 - anchor, anchor, off_base, length);
        ip0 += length;
        anchor = ip0;
        if (ip0 <= limit)
        {
            const unsigned int insert = current0 + 2u;
            table[zstd_libzstd_hash(&in[insert - ZSTD_LIBZSTD_START], bits, match)] = insert;
            table[zstd_libzstd_hash(&in[ip0 - 2ULL], bits, match)] = (unsigned int)(ip0 - 2ULL) + ZSTD_LIBZSTD_START;
            while ((offset_2 > 0u) && (ip0 <= limit) &&
                   (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip0], .width = MMGR_ENDIAN_32) ==
                    EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip0 - offset_2], .width = MMGR_ENDIAN_32)))
            {
                const unsigned long long repeat = zstd_libzstd_count(in, ip0 + 4ULL, ip0 + 4ULL - offset_2, end) + 4ULL;
                const unsigned int held = offset_2;
                offset_2 = offset_1;
                offset_1 = held;
                table[zstd_libzstd_hash(&in[ip0], bits, match)] = (unsigned int)ip0 + ZSTD_LIBZSTD_START;
                zstd_libzstd_stored(f, 0ULL, anchor, ZSTD_LIBZSTD_REPEAT_ONE, repeat);
                ip0 += repeat;
                anchor = ip0;
            }
        }
    }
    // an offset that started out of the window and came back in moves the saved one down a place
    saved_2 = ((saved_1 != 0u) && (offset_1 != 0u)) ? saved_1 : saved_2;
    rep[0] = (offset_1 != 0u) ? offset_1 : saved_1;
    rep[1] = (offset_2 != 0u) ? offset_2 : saved_2;
    return end - anchor;
}

// The bytes of a key of the lazy search: the least match, from 4 to 6
static unsigned int zstd_libzstd_search_match(const ZstdLibzstdFrame *f)
{
    if (f->min_match < ZSTD_LIBZSTD_SEARCH_LEAST)
    {
        return ZSTD_LIBZSTD_SEARCH_LEAST;
    }
    return (f->min_match > ZSTD_LIBZSTD_SEARCH_MOST) ? ZSTD_LIBZSTD_SEARCH_MOST : f->min_match;
}

// The least index that the lazy search at index `current` may match, the window back from it (lowLimit)
static unsigned int zstd_libzstd_search_floor(const ZstdLibzstdFrame *f, unsigned int current)
{
    const unsigned int distance = 1u << f->window_log;
    return ((current - f->dict_limit) > distance) ? (current - distance) : f->dict_limit;
}

// The longest match at `ip` of the candidate at index `index`, where it is longer than `best`. The test of 4 bytes
// that end the longer match goes first. `*off_base` takes the offset of a longer match
static unsigned long long zstd_libzstd_search_tried(const ZstdLibzstdFrame *f, unsigned long long ip,
                                                    unsigned int index, unsigned long long end, unsigned long long best,
                                                    unsigned int *off_base)
{
    const unsigned char *const in = f->in;
    const unsigned long long match = index - ZSTD_LIBZSTD_START;
    if (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[match + best - 3ULL], .width = MMGR_ENDIAN_32) !=
        EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip + best - 3ULL], .width = MMGR_ENDIAN_32))
    {
        return best;
    }
    const unsigned long long length = zstd_libzstd_count(in, ip, match, end);
    if (length <= best)
    {
        return best;
    }
    // Explicit cast takes an offset inside the window, which 32 bits hold
    *off_base = ((unsigned int)ip + ZSTD_LIBZSTD_START - index) + ZSTD_REPEATS;
    return length;
}

// ZSTD_insertAndFindFirstIndex_internal: each place from `next_to_update` to `ip` put at the head of the chain of its
// key. While the search skips, only the first place goes in. The answer is the latest place of the key at `ip`
static unsigned int zstd_libzstd_chain_first(ZstdLibzstdFrame *f, unsigned long long ip)
{
    const unsigned int match = zstd_libzstd_search_match(f);
    const unsigned int mask = (1u << f->chain_log) - 1u;
    const unsigned int target = (unsigned int)ip + ZSTD_LIBZSTD_START;
    for (unsigned int index = f->next_to_update; index < target; index += 1u)
    {
        const unsigned int key = zstd_libzstd_hash(&f->in[index - ZSTD_LIBZSTD_START], f->hash_log, match);
        f->chain[index & mask] = f->hash_long[key];
        f->hash_long[key] = index;
        if (f->lazy_skipping != 0u)
        {
            break;
        }
    }
    f->next_to_update = target;
    return f->hash_long[zstd_libzstd_hash(&f->in[ip], f->hash_log, match)];
}

// ZSTD_HcFindBestMatch: the longest match at `ip` among the places of its key's chain, 2 to the power of the search
// bits of them at most. The answer is its bytes, or 3 where the search finds none. `*off_base` takes its offset
static unsigned long long zstd_libzstd_chain_best(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                                  unsigned int *off_base)
{
    const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
    const unsigned int floor = zstd_libzstd_search_floor(f, current);
    const unsigned int size = 1u << f->chain_log;
    const unsigned int least = (current > size) ? (current - size) : 0u;
    unsigned long long best = 3ULL;
    unsigned int index = zstd_libzstd_chain_first(f, ip);
    for (unsigned int attempts = 1u << f->search_log; (index >= floor) && (attempts > 0u); attempts -= 1u)
    {
        best = zstd_libzstd_search_tried(f, ip, index, end, best, off_base);
        // the longest match there can be ends the search, so that it reads no byte past the block
        if (((ip + best) == end) || (index <= least))
        {
            break;
        }
        index = f->chain[index & (size - 1u)];
    }
    return best;
}

// ZSTD_row_nextIndex: the next place of a row, back from its head and past place 0, which holds the head
static unsigned int zstd_libzstd_row_next(unsigned char *tag_row, unsigned int mask)
{
    unsigned int next = ((unsigned int)tag_row[0] - 1u) & mask;
    next += (next == 0u) ? mask : 0u;
    tag_row[0] = (unsigned char)next;
    return next;
}

// The salted hash of the row search at index `index`: the row in its high bits and the tag in its low 8
static unsigned int zstd_libzstd_row_hash(const ZstdLibzstdFrame *f, unsigned int index)
{
    return zstd_libzstd_hash_salted(&f->in[index - ZSTD_LIBZSTD_START],
                                    (f->hash_log - f->row_log) + ZSTD_LIBZSTD_TAG_BITS, zstd_libzstd_search_match(f),
                                    f->salt);
}

// ZSTD_row_update_internalImpl: each index from `from` to `to` goes to the next place of its row, with its tag.
// libzstd takes the hashes from a cache. The cache always holds the hash of each index that it gives
static void zstd_libzstd_row_put(ZstdLibzstdFrame *f, unsigned int from, unsigned int to)
{
    const unsigned int mask = (1u << f->row_log) - 1u;
    for (unsigned int index = from; index < to; index += 1u)
    {
        const unsigned int hash = zstd_libzstd_row_hash(f, index);
        const unsigned long long row = (unsigned long long)(hash >> ZSTD_LIBZSTD_TAG_BITS) << f->row_log;
        const unsigned int place = zstd_libzstd_row_next(&f->tags[row], mask);
        f->tags[row + place] = (unsigned char)(hash & ZSTD_LIBZSTD_TAG_MASK);
        f->hash_long[row + place] = index;
    }
}

// ZSTD_RowFindBestMatch: the longest match at `ip` among the places of its row whose tag is its own, from the latest.
// The search tries 2 to the power of the search bits of them at most, within the places of the row. The answer is its
// bytes, or 3 where the search finds none. `*off_base` takes its offset
static unsigned long long zstd_libzstd_row_best(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                                unsigned int *off_base)
{
    const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
    const unsigned int floor = zstd_libzstd_search_floor(f, current);
    const unsigned int entries = 1u << f->row_log;
    const unsigned int mask = entries - 1u;
    const unsigned int capped = (f->search_log < f->row_log) ? f->search_log : f->row_log;
    if (f->lazy_skipping == 0u)
    {
        // ZSTD_row_update_internal: after a long match, the first and the last places of it alone
        unsigned int index = f->next_to_update;
        if ((current - index) > ZSTD_LIBZSTD_ROW_SKIP)
        {
            zstd_libzstd_row_put(f, index, index + ZSTD_LIBZSTD_ROW_FIRST);
            index = current - ZSTD_LIBZSTD_ROW_LAST;
        }
        zstd_libzstd_row_put(f, index, current);
    }
    f->next_to_update = current;
    const unsigned int hash = zstd_libzstd_row_hash(f, current);
    const unsigned long long row = (unsigned long long)(hash >> ZSTD_LIBZSTD_TAG_BITS) << f->row_log;
    const unsigned char tag = (unsigned char)(hash & ZSTD_LIBZSTD_TAG_MASK);
    unsigned char *const tag_row = &f->tags[row];
    const unsigned int head = tag_row[0] & mask;
    unsigned int found[1u << ZSTD_LIBZSTD_ROW_LOG_MAX];
    unsigned int count = 0u;
    unsigned int attempts = 1u << capped;
    // each place of the row from the head is a step of the search, from the latest place to the earliest
    for (unsigned int step = 0u; (step < entries) && (attempts > 0u); step += 1u)
    {
        const unsigned int place = (head + step) & mask;
        if ((tag_row[place] != tag) || (place == 0u))
        {
            continue;
        }
        const unsigned int index = f->hash_long[row + place];
        if (index < floor)
        {
            break;
        }
        found[count] = index;
        count += 1u;
        attempts -= 1u;
    }
    const unsigned int place = zstd_libzstd_row_next(tag_row, mask);
    tag_row[place] = tag;
    f->hash_long[row + place] = current;
    f->next_to_update = current + 1u;
    unsigned long long best = 3ULL;
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        best = zstd_libzstd_search_tried(f, ip, found[at], end, best, off_base);
        if ((ip + best) == end)
        {
            break;
        }
    }
    return best;
}

// ZSTD_updateDUBT: each place from `next_to_update` to `target` put at the head of its key in the tree, unsorted. The
// tree holds two indexes for each place: the next candidate, and the mark of an unsorted place
static void zstd_libzstd_tree_put(ZstdLibzstdFrame *f, unsigned int target)
{
    const unsigned int match = zstd_libzstd_search_match(f);
    const unsigned int mask = (1u << (f->chain_log - 1u)) - 1u;
    for (unsigned int index = f->next_to_update; index < target; index += 1u)
    {
        const unsigned int key = zstd_libzstd_hash(&f->in[index - ZSTD_LIBZSTD_START], f->hash_log, match);
        f->chain[2u * (index & mask)] = f->hash_long[key];
        f->chain[(2u * (index & mask)) + 1u] = ZSTD_LIBZSTD_UNSORTED;
        f->hash_long[key] = index;
    }
    f->next_to_update = target;
}

// ZSTD_insertDUBT1: the unsorted place at index `current` sorted into the tree of its key. The walk compares
// `compares` candidates at most, and stops at the candidate `low` or below it
static void zstd_libzstd_tree_sorted(ZstdLibzstdFrame *f, unsigned int current, unsigned long long end,
                                     unsigned int compares, unsigned int low)
{
    const unsigned char *const in = f->in;
    const unsigned int mask = (1u << (f->chain_log - 1u)) - 1u;
    const unsigned long long ip = current - ZSTD_LIBZSTD_START;
    const unsigned int floor = zstd_libzstd_search_floor(f, current);
    unsigned int dropped = 0u;
    unsigned int *smaller = &f->chain[2u * (current & mask)];
    unsigned int *larger = smaller + 1;
    unsigned int index = *smaller;
    unsigned long long common_smaller = 0ULL;
    unsigned long long common_larger = 0ULL;
    for (; (compares > 0u) && (index > floor); compares -= 1u)
    {
        unsigned int *const next = &f->chain[2u * (index & mask)];
        const unsigned long long match = index - ZSTD_LIBZSTD_START;
        unsigned long long length = (common_smaller < common_larger) ? common_smaller : common_larger;
        length += zstd_libzstd_count(in, ip + length, match + length, end);
        // a match to the end of the block has no next byte to order it by
        if ((ip + length) == end)
        {
            break;
        }
        if (in[match + length] < in[ip + length])
        {
            *smaller = index;
            common_smaller = length;
            if (index <= low)
            {
                smaller = &dropped;
                break;
            }
            smaller = next + 1;
            index = next[1];
        }
        else
        {
            *larger = index;
            common_larger = length;
            if (index <= low)
            {
                larger = &dropped;
                break;
            }
            larger = next;
            index = next[0];
        }
    }
    *smaller = 0u;
    *larger = 0u;
}

// ZSTD_DUBT_findBestMatch with no dictionary: first it sorts the unsorted candidates of the key at `ip`. Then the walk
// down the tree finds the longest match and puts `ip` in the tree. A longer match wins only where its gain beats the
// bits of its larger offset. The answer is its bytes, or 0 where the walk finds none. `*off_base` takes its offset
static unsigned long long zstd_libzstd_tree_best(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                                 unsigned int *off_base)
{
    const unsigned char *const in = f->in;
    const unsigned int key = zstd_libzstd_hash(&in[ip], f->hash_log, zstd_libzstd_search_match(f));
    const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
    const unsigned int floor = zstd_libzstd_search_floor(f, current);
    const unsigned int mask = (1u << (f->chain_log - 1u)) - 1u;
    const unsigned int low = (mask >= current) ? 0u : (current - mask);
    const unsigned int unsorted_limit = (low > floor) ? low : floor;
    unsigned int *const tree = f->chain;
    unsigned int compares = 1u << f->search_log;
    unsigned int candidates = compares;
    unsigned int previous = 0u;
    unsigned int index = f->hash_long[key];
    // the unsorted candidates take a chain back to the latest, through their marks
    while ((index > unsorted_limit) && (tree[(2u * (index & mask)) + 1u] == ZSTD_LIBZSTD_UNSORTED) && (candidates > 1u))
    {
        tree[(2u * (index & mask)) + 1u] = previous;
        previous = index;
        index = tree[2u * (index & mask)];
        candidates -= 1u;
    }
    if ((index > unsorted_limit) && (tree[(2u * (index & mask)) + 1u] == ZSTD_LIBZSTD_UNSORTED))
    {
        tree[2u * (index & mask)] = 0u;
        tree[(2u * (index & mask)) + 1u] = 0u;
    }
    for (index = previous; index != 0u; candidates += 1u)
    {
        const unsigned int next = tree[(2u * (index & mask)) + 1u];
        zstd_libzstd_tree_sorted(f, index, end, candidates, unsorted_limit);
        index = next;
    }
    unsigned long long common_smaller = 0ULL;
    unsigned long long common_larger = 0ULL;
    unsigned int dropped = 0u;
    unsigned int *smaller = &tree[2u * (current & mask)];
    unsigned int *larger = smaller + 1;
    unsigned int match_end = current + 9u;
    unsigned long long best = 0ULL;
    index = f->hash_long[key];
    f->hash_long[key] = current;
    for (; (compares > 0u) && (index > floor); compares -= 1u)
    {
        unsigned int *const next = &tree[2u * (index & mask)];
        const unsigned long long match = index - ZSTD_LIBZSTD_START;
        unsigned long long length = (common_smaller < common_larger) ? common_smaller : common_larger;
        length += zstd_libzstd_count(in, ip + length, match + length, end);
        if (length > best)
        {
            // Explicit casts take a match of one block at most as signed, which holds it
            match_end = (length > (match_end - index)) ? (index + (unsigned int)length) : match_end;
            const long long gain = 4LL * (long long)(length - best);
            const long long cost = (long long)zstd_high_bit(current - index + 1u) - (long long)zstd_high_bit(*off_base);
            if (gain > cost)
            {
                best = length;
                *off_base = (current - index) + ZSTD_REPEATS;
            }
            if ((ip + length) == end)
            {
                break;
            }
        }
        if (in[match + length] < in[ip + length])
        {
            *smaller = index;
            common_smaller = length;
            if (index <= low)
            {
                smaller = &dropped;
                break;
            }
            smaller = next + 1;
            index = next[1];
        }
        else
        {
            *larger = index;
            common_larger = length;
            if (index <= low)
            {
                larger = &dropped;
                break;
            }
            larger = next;
            index = next[0];
        }
    }
    *smaller = 0u;
    *larger = 0u;
    // the tables skip the places of a long match
    f->next_to_update = match_end - 8u;
    return best;
}

// ZSTD_searchMax for a block with no dictionary: the tree search, the row search or the chain search. The tree finds
// nothing at a place it skipped
static unsigned long long zstd_libzstd_search_best(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                                   unsigned int *off_base)
{
    if (f->strategy == ZSTD_LIBZSTD_BTLAZY2)
    {
        const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
        if (current < f->next_to_update)
        {
            return 0ULL;
        }
        zstd_libzstd_tree_put(f, current);
        return zstd_libzstd_tree_best(f, ip, end, off_base);
    }
    return (f->row != 0u) ? zstd_libzstd_row_best(f, ip, end, off_base) : zstd_libzstd_chain_best(f, ip, end, off_base);
}

// 1 where the repeat offset `offset` gives 4 bytes at `ip`
static int zstd_libzstd_repeat_four(const unsigned char *in, unsigned long long ip, unsigned int offset)
{
    return (offset > 0u) &&
           (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip - offset], .width = MMGR_ENDIAN_32) ==
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &in[ip], .width = MMGR_ENDIAN_32));
}

// The match of the lazy search, its start and its bytes and its offset as libzstd codes it
typedef struct
{
    unsigned long long start;
    unsigned long long length;
    unsigned int off_base;
} ZstdLibzstdMatch;

// One step of the lazy search past the match it holds, at `ip`. The repeat offset wins where it gains more, by
// `repeat_weight` per byte and `repeat_bonus`. A match of the search wins where it gains more, by 4 per byte and
// `search_bonus`. 1 where the match of the search wins, and the search must step again
static int zstd_libzstd_lazy_step(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                  unsigned int offset_1, ZstdLibzstdMatch *held, long long repeat_weight,
                                  long long repeat_bonus, long long search_bonus)
{
    const unsigned char *const in = f->in;
    if (zstd_libzstd_repeat_four(in, ip, offset_1))
    {
        // Explicit casts take a match of one block at most as signed, which holds it
        const long long repeat = (long long)zstd_libzstd_count(in, ip + 4ULL, ip + 4ULL - offset_1, end) + 4LL;
        const long long gain_repeat = repeat * repeat_weight;
        const long long gain_held =
            ((long long)held->length * repeat_weight) - (long long)zstd_high_bit(held->off_base) + repeat_bonus;
        if (gain_repeat > gain_held)
        {
            held->length = (unsigned long long)repeat;
            held->off_base = ZSTD_LIBZSTD_REPEAT_ONE;
            held->start = ip;
        }
    }
    unsigned int off_base = ZSTD_LIBZSTD_SEARCH_NONE;
    const unsigned long long length = zstd_libzstd_search_best(f, ip, end, &off_base);
    // Explicit casts take a match of one block at most as signed, which holds it
    const long long gain_search = ((long long)length * 4LL) - (long long)zstd_high_bit(off_base);
    const long long gain_held =
        ((long long)held->length * 4LL) - (long long)zstd_high_bit(held->off_base) + search_bonus;
    if ((length >= 4ULL) && (gain_search > gain_held))
    {
        held->length = length;
        held->off_base = off_base;
        held->start = ip;
        return 1;
    }
    return 0;
}

// ZSTD_compressBlock_lazy_generic with no dictionary: the sequences of the block from `start` of `size` bytes, its
// repeat offsets in `rep`. Greedy takes the first match it finds. Lazy tries the next place too, and lazy2 and
// btlazy2 the place after it, and each keeps the match that gains more. The search steps faster through bytes that
// match nothing. The answer is the literals the block ends with
static unsigned long long zstd_libzstd_lazy(ZstdLibzstdFrame *f, unsigned int *rep, unsigned long long start,
                                            unsigned long long size)
{
    const unsigned char *const in = f->in;
    const unsigned int depth = (f->strategy == ZSTD_LIBZSTD_BTLAZY2) ? 2u : (f->strategy - ZSTD_LIBZSTD_GREEDY);
    const unsigned long long end = start + size;
    const unsigned long long room = ZSTD_LIBZSTD_HASH_READ + ((f->row != 0u) ? ZSTD_LIBZSTD_ROW_CACHE : 0ULL);
    const unsigned long long limit = (size > room) ? (end - room) : start;
    const unsigned long long prefix = f->dict_limit - ZSTD_LIBZSTD_START;
    unsigned long long anchor = start;
    unsigned long long ip = start + ((start == prefix) ? 1ULL : 0ULL);
    unsigned int offset_1 = rep[0];
    unsigned int offset_2 = rep[1];
    unsigned int saved_1 = 0u;
    unsigned int saved_2 = 0u;
    {
        const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
        const unsigned int max_rep = current - zstd_libzstd_lowest(f, current);
        if (offset_2 > max_rep)
        {
            saved_2 = offset_2;
            offset_2 = 0u;
        }
        if (offset_1 > max_rep)
        {
            saved_1 = offset_1;
            offset_1 = 0u;
        }
    }
    f->lazy_skipping = 0u;
    while (ip < limit)
    {
        ZstdLibzstdMatch held = {ip + 1ULL, 0ULL, ZSTD_LIBZSTD_REPEAT_ONE};
        unsigned int repeat_first = 0u;
        if (zstd_libzstd_repeat_four(in, ip + 1ULL, offset_1))
        {
            held.length = zstd_libzstd_count(in, ip + 5ULL, ip + 5ULL - offset_1, end) + 4ULL;
            repeat_first = (depth == 0u) ? 1u : 0u;
        }
        if (repeat_first == 0u)
        {
            unsigned int off_base = ZSTD_LIBZSTD_SEARCH_NONE;
            const unsigned long long length = zstd_libzstd_search_best(f, ip, end, &off_base);
            if (length > held.length)
            {
                held.length = length;
                held.start = ip;
                held.off_base = off_base;
            }
            if (held.length < 4ULL)
            {
                const unsigned long long step = ((ip - anchor) >> ZSTD_LIBZSTD_SEARCH_STRENGTH) + 1ULL;
                ip += step;
                f->lazy_skipping = (step > ZSTD_LIBZSTD_SKIPPING_STEP) ? 1u : 0u;
                continue;
            }
            while ((depth >= 1u) && (ip < limit))
            {
                ip += 1ULL;
                if (zstd_libzstd_lazy_step(f, ip, end, offset_1, &held, 3LL, 1LL, 4LL))
                {
                    continue;
                }
                if ((depth == 2u) && (ip < limit))
                {
                    ip += 1ULL;
                    if (zstd_libzstd_lazy_step(f, ip, end, offset_1, &held, 4LL, 1LL, 7LL))
                    {
                        continue;
                    }
                }
                break;
            }
            if (held.off_base > ZSTD_REPEATS)
            {
                // the match grows back toward the anchor, inside the prefix
                const unsigned int offset = held.off_base - ZSTD_REPEATS;
                while ((held.start > anchor) && ((held.start - offset) > prefix) &&
                       (in[held.start - 1ULL] == in[held.start - offset - 1ULL]))
                {
                    held.start -= 1ULL;
                    held.length += 1ULL;
                }
                offset_2 = offset_1;
                offset_1 = offset;
            }
        }
        zstd_libzstd_stored(f, held.start - anchor, anchor, held.off_base, held.length);
        ip = held.start + held.length;
        anchor = ip;
        f->lazy_skipping = 0u;
        while ((ip <= limit) && zstd_libzstd_repeat_four(in, ip, offset_2))
        {
            const unsigned long long repeat = zstd_libzstd_count(in, ip + 4ULL, ip + 4ULL - offset_2, end) + 4ULL;
            const unsigned int swapped = offset_2;
            offset_2 = offset_1;
            offset_1 = swapped;
            zstd_libzstd_stored(f, 0ULL, anchor, ZSTD_LIBZSTD_REPEAT_ONE, repeat);
            ip += repeat;
            anchor = ip;
        }
    }
    // an offset that started out of the window and came back in moves the saved one down a place
    saved_2 = ((saved_1 != 0u) && (offset_1 != 0u)) ? saved_1 : saved_2;
    rep[0] = (offset_1 != 0u) ? offset_1 : saved_1;
    rep[1] = (offset_2 != 0u) ? offset_2 : saved_2;
    return end - anchor;
}

// fpDistance: the sum over the `slots` slots of |left[n] * right_count - right[n] * left_count|
static unsigned long long zstd_libzstd_split_distance(const unsigned int *left, unsigned long long left_count,
                                                      const unsigned int *right, unsigned long long right_count,
                                                      unsigned int slots)
{
    unsigned long long distance = 0ULL;
    for (unsigned int at = 0u; at < slots; at += 1u)
    {
        // Explicit cast takes each product as signed, as libzstd does: a count times a count of 128 KiB fits in 63 bits
        const long long gap =
            ((long long)left[at] * (long long)right_count) - ((long long)right[at] * (long long)left_count);
        distance += (unsigned long long)((gap < 0LL) ? -gap : gap);
    }
    return distance;
}

// compareFingerprints: 1 where the counts `fresh` differ from `past` by the threshold and `penalty` sixteenths more
static int zstd_libzstd_split_differs(const unsigned int *past, unsigned long long past_count,
                                      const unsigned int *fresh, unsigned long long fresh_count,
                                      unsigned long long penalty, unsigned int slots)
{
    const unsigned long long product = past_count * fresh_count;
    const unsigned long long threshold = (product * (ZSTD_LIBZSTD_SPLIT_BASE + penalty)) / ZSTD_LIBZSTD_SPLIT_RATE;
    return zstd_libzstd_split_distance(past, past_count, fresh, fresh_count, slots) >= threshold;
}

// The rate and the bits of the counts of each level of ZSTD_splitBlock_byChunks. Double-fast takes level 0, and greedy
// and lazy take level 1. Lazy2 and btlazy2 take level 2, and the optimal strategies take level 3
static const unsigned int zstd_libzstd_split_rates[4] = {ZSTD_LIBZSTD_SPLIT_SAMPLE, 11u, 5u, 1u};
static const unsigned int zstd_libzstd_split_bits[4] = {8u, 9u, 10u, 10u};

// recordFingerprint at the rate and bits of `level`: each place of a chunk at the rate counted by its key. A key of 8
// bits is the place's byte. A key of more bits is the top bits of the place's 2 bytes times Knuth's 0x9E3779B9. The
// count of events is the places less one, over the rate, as libzstd takes it
static unsigned long long zstd_libzstd_split_sampled(unsigned int *counts, const unsigned char *chunk,
                                                     unsigned int level)
{
    const unsigned int bits = zstd_libzstd_split_bits[level];
    const unsigned long long rate = zstd_libzstd_split_rates[level];
    EMBED_CALL(memor.set, MemoriaCfg, .dst = counts, .bytes = (1ULL << bits) * EMBED_SIZEOF(unsigned int), .val = 0);
    const unsigned long long places = ZSTD_LIBZSTD_SPLIT_CHUNK - 1ULL;
    for (unsigned long long at = 0ULL; at < places; at += rate)
    {
        const unsigned int pair =
            (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &chunk[at], .width = MMGR_ENDIAN_16);
        counts[(bits == 8u) ? chunk[at] : ((pair * 0x9E3779B9u) >> (32u - bits))] += 1u;
    }
    return places / rate;
}

// HIST_add: each byte of a segment counted by its value
static void zstd_libzstd_split_counted(unsigned int *counts, const unsigned char *segment)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = counts, .bytes = ZSTD_LIBZSTD_SPLIT_SLOTS * EMBED_SIZEOF(unsigned int),
               .val = 0);
    for (unsigned long long at = 0ULL; at < ZSTD_LIBZSTD_SPLIT_SEGMENT; at += 1ULL)
    {
        counts[segment[at]] += 1u;
    }
}

// ZSTD_splitBlock_byChunks at `level`, the split of the strategies past fast. The block ends at the first chunk of 8
// KiB whose counts differ from those of all the chunks before it
static unsigned long long zstd_libzstd_split_chunks(const unsigned char *block, unsigned int level)
{
    const unsigned int slots = 1u << zstd_libzstd_split_bits[level];
    unsigned int past[ZSTD_LIBZSTD_SPLIT_KEYS];
    unsigned int fresh[ZSTD_LIBZSTD_SPLIT_KEYS];
    unsigned long long past_count = zstd_libzstd_split_sampled(past, block, level);
    unsigned long long penalty = ZSTD_LIBZSTD_SPLIT_PENALTY;
    for (unsigned long long at = ZSTD_LIBZSTD_SPLIT_CHUNK; at <= (ZSTD_LIBZSTD_SPLIT_BLOCK - ZSTD_LIBZSTD_SPLIT_CHUNK);
         at += ZSTD_LIBZSTD_SPLIT_CHUNK)
    {
        const unsigned long long fresh_count = zstd_libzstd_split_sampled(fresh, &block[at], level);
        if (zstd_libzstd_split_differs(past, past_count, fresh, fresh_count, penalty, slots))
        {
            return at;
        }
        for (unsigned int slot = 0u; slot < slots; slot += 1u)
        {
            past[slot] += fresh[slot];
        }
        past_count += fresh_count;
        penalty -= (penalty > 0ULL) ? 1ULL : 0ULL;
    }
    return ZSTD_LIBZSTD_SPLIT_BLOCK;
}

// ZSTD_splitBlock_fromBorders, the split of a fast block. It counts the bytes of the first and the last 512 of the
// block. Where they differ, the 512 at the middle go to the border nearer to them. Halfway between the borders, the
// block ends at 64 KiB. Near the first border it ends at 96 KiB, and near the last at 32 KiB
static unsigned long long zstd_libzstd_split_borders(const unsigned char *block)
{
    unsigned int first[ZSTD_LIBZSTD_SPLIT_SLOTS];
    unsigned int last[ZSTD_LIBZSTD_SPLIT_SLOTS];
    unsigned int middle[ZSTD_LIBZSTD_SPLIT_SLOTS];
    zstd_libzstd_split_counted(first, block);
    zstd_libzstd_split_counted(last, &block[ZSTD_LIBZSTD_SPLIT_BLOCK - ZSTD_LIBZSTD_SPLIT_SEGMENT]);
    if (!zstd_libzstd_split_differs(first, ZSTD_LIBZSTD_SPLIT_SEGMENT, last, ZSTD_LIBZSTD_SPLIT_SEGMENT, 0ULL,
                                    ZSTD_LIBZSTD_SPLIT_SLOTS))
    {
        return ZSTD_LIBZSTD_SPLIT_BLOCK;
    }
    zstd_libzstd_split_counted(middle, &block[(ZSTD_LIBZSTD_SPLIT_BLOCK - ZSTD_LIBZSTD_SPLIT_SEGMENT) / 2ULL]);
    const unsigned long long from_first = zstd_libzstd_split_distance(
        first, ZSTD_LIBZSTD_SPLIT_SEGMENT, middle, ZSTD_LIBZSTD_SPLIT_SEGMENT, ZSTD_LIBZSTD_SPLIT_SLOTS);
    const unsigned long long from_last = zstd_libzstd_split_distance(
        last, ZSTD_LIBZSTD_SPLIT_SEGMENT, middle, ZSTD_LIBZSTD_SPLIT_SEGMENT, ZSTD_LIBZSTD_SPLIT_SLOTS);
    const unsigned long long least = (ZSTD_LIBZSTD_SPLIT_SEGMENT * ZSTD_LIBZSTD_SPLIT_SEGMENT) / 3ULL;
    const unsigned long long gap = (from_first > from_last) ? (from_first - from_last) : (from_last - from_first);
    if (gap < least)
    {
        return ZSTD_LIBZSTD_SPLIT_BLOCK / 2ULL;
    }
    return (from_first > from_last) ? (ZSTD_LIBZSTD_SPLIT_BLOCK / 4ULL) : ((3ULL * ZSTD_LIBZSTD_SPLIT_BLOCK) / 4ULL);
}

// ZSTD_optimalBlockSize: the bytes of the block at `start`, `remaining` of the input left. 1.5.7 can cut a full block
// of 128 KiB once the frame saved 3 bytes. A block that is not full, and each block of 1.5.6, takes what fits. The
// split's level comes from the strategy, as libzstd's splitLevels gives it
static unsigned long long zstd_libzstd_block_sized(const ZstdLibzstdFrame *f, unsigned long long start,
                                                   unsigned long long remaining)
{
    static const unsigned int levels[ZSTD_LIBZSTD_BTLAZY2 + 1u] = {0u, 0u, 0u, 1u, 1u, 2u, 2u};
    const unsigned long long fits = (remaining < f->block_size) ? remaining : f->block_size;
    if ((f->release != ZSTD_LIBZSTD_RELEASE_157) || (remaining < ZSTD_LIBZSTD_SPLIT_BLOCK) ||
        (f->block_size < ZSTD_LIBZSTD_SPLIT_BLOCK) || (f->savings < ZSTD_LIBZSTD_SPLIT_SAVINGS))
    {
        return fits;
    }
    return (f->strategy == ZSTD_LIBZSTD_FAST) ? zstd_libzstd_split_borders(&f->in[start])
                                              : zstd_libzstd_split_chunks(&f->in[start], levels[f->strategy]);
}

// ZSTD_isRLE
static int zstd_libzstd_one_byte(const unsigned char *bytes, unsigned long long length)
{
    for (unsigned long long at = 1ULL; at < length; at += 1ULL)
    {
        if (bytes[at] != bytes[0])
        {
            return 0;
        }
    }
    return 1;
}

// ZSTD_compressBlock_internal: the block from `start` coded into `f->block`. The answer is its coded bytes, 1 where it
// goes as one repeated byte, 0 where it goes raw, or -1 where libzstd gives an error
static long long zstd_libzstd_block_coded(ZstdLibzstdFrame *f, unsigned long long start, unsigned long long size)
{
    if (size < ZSTD_LIBZSTD_BLOCK_LEAST)
    {
        return 0LL;
    }
    f->sequence_count = 0ULL;
    f->literal_count = 0ULL;
    // ZSTD_buildSeqStore: after a long match, the tables take 192 places before the block at most
    const unsigned int current = (unsigned int)start + ZSTD_LIBZSTD_START;
    if (current > (f->next_to_update + ZSTD_LIBZSTD_UPDATE_GAP))
    {
        const unsigned int behind = current - f->next_to_update - ZSTD_LIBZSTD_UPDATE_GAP;
        f->next_to_update = current - ((behind < ZSTD_LIBZSTD_UPDATE_KEEP) ? behind : ZSTD_LIBZSTD_UPDATE_KEEP);
    }
    for (unsigned int at = 0u; at < ZSTD_REPEATS; at += 1u)
    {
        f->next->rep[at] = f->previous->rep[at];
    }
    unsigned long long last = 0ULL;
    if (f->strategy == ZSTD_LIBZSTD_FAST)
    {
        last = zstd_libzstd_fast(f, f->next->rep, start, size);
    }
    else if (f->strategy == ZSTD_LIBZSTD_DFAST)
    {
        last = zstd_libzstd_dfast(f, f->next->rep, start, size);
    }
    else
    {
        last = zstd_libzstd_lazy(f, f->next->rep, start, size);
    }
    if (last != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &f->literals[f->literal_count], .src = &f->in[start + size - last],
                   .bytes = last);
    }
    f->literal_count += last;
    ZstdWriter writer = {f->block, ZSTD_LIBZSTD_BLOCK_ROOM, 0ULL, 0ULL, 0u, 0};
    const unsigned int suspect =
        ((f->sequence_count == 0ULL) || ((f->literal_count / f->sequence_count) >= 20ULL)) ? 1u : 0u;
    // ZSTD_literalsCompressionIsDisabled: a fast search with a target length sends its literals raw
    const unsigned int raw = ((f->strategy == ZSTD_LIBZSTD_FAST) && (f->target_length > 0u)) ? 1u : 0u;
    (void)zstd_libzstd_literals_put(&writer, f->literals, f->literal_count, &f->previous->entropy, &f->next->entropy,
                                    f->strategy, suspect, raw);
    const ZstdLibzstdSequences block = {f->sequences, f->sequence_count, f->codes, f->codes + f->sequence_room,
                                        f->codes + (2ULL * f->sequence_room)};
    const int coded = (writer.overflow != 0) ? 0
                                             : zstd_libzstd_sequences_put(&writer, &block, &f->previous->entropy,
                                                                          &f->next->entropy, f->strategy);
    if (coded < 0)
    {
        return -1LL;
    }
    // the room is more than the bytes of the block. A block that overflows it saves nothing and goes raw. libzstd
    // also sends a block raw where its room runs short
    unsigned long long bytes = ((coded == 0) || (writer.overflow != 0)) ? 0ULL : writer.written;
    if ((bytes != 0ULL) && (bytes >= (size - ((size >> 6u) + 2ULL))))
    {
        bytes = 0ULL;
    }
    // libzstd sends no first block as one repeated byte: zstd 1.4.3 and earlier read such a frame as corrupt
    if ((f->first_block == 0u) && (bytes < ZSTD_LIBZSTD_RLE_MAX) && zstd_libzstd_one_byte(&f->in[start], size))
    {
        bytes = 1ULL;
    }
    if (bytes > 1ULL)
    {
        ZstdLibzstdBlockState *const held = f->previous;
        f->previous = f->next;
        f->next = held;
    }
    return (long long)bytes;
}

// One pass of ZSTD_compress_frameChunk's loop: the block from `start` of `size` bytes with its header, the last where
// `last` is 1. The frame's savings take the block's bytes less the bytes it writes. 0 where libzstd gives an error
static int zstd_libzstd_block_put(ZstdLibzstdFrame *f, unsigned long long start, unsigned long long size,
                                  unsigned int last)
{
    // ZSTD_window_enforceMaxDist, which libzstd calls with the block's start
    const unsigned int distance = 1u << f->window_log;
    const unsigned int start_index = (unsigned int)start + ZSTD_LIBZSTD_START;
    if ((start_index > distance) && (f->dict_limit < (start_index - distance)))
    {
        f->dict_limit = start_index - distance;
    }
    // the tables take no place below the window
    f->next_to_update = (f->next_to_update < f->dict_limit) ? f->dict_limit : f->next_to_update;
    const long long coded = zstd_libzstd_block_coded(f, start, size);
    if (coded < 0LL)
    {
        return 0;
    }
    unsigned long long written = 0ULL;
    if (coded == 0LL)
    {
        zstd_libzstd_emitted_word(f, last + (size << 3u), 3u);
        zstd_libzstd_emitted(f, &f->in[start], size);
        written = size;
    }
    else if (coded == 1LL)
    {
        zstd_libzstd_emitted_word(f, last + (1ULL << 1u) + (size << 3u), 3u);
        zstd_libzstd_emitted(f, &f->in[start], 1ULL);
        written = 1ULL;
    }
    else
    {
        // Explicit cast widens the coded bytes, which the test above holds above 1
        written = (unsigned long long)coded;
        zstd_libzstd_emitted_word(f, last + (2ULL << 1u) + (written << 3u), 3u);
        zstd_libzstd_emitted(f, f->block, written);
    }
    // Explicit casts take two counts of one block of 128 KiB at most as signed, which holds them
    f->savings += (long long)size - (long long)(written + 3ULL);
    f->first_block = 0u;
    return 1;
}

// ZSTD_compress_frameChunk: every block of the chunk from `start` to `end`, each with its header. Its last block is
// the frame's last where `last` is 1. The savings start from the input's bytes before the chunk less the frame's bytes
// so far. ZSTD_compressContinue counts the frame's header in them only after the first chunk
static int zstd_libzstd_chunk(ZstdLibzstdFrame *f, unsigned long long start, unsigned long long end, unsigned int last)
{
    // Explicit casts take two counts of a few MiB at most as signed, which holds them
    f->savings = (start == 0ULL) ? 0LL : ((long long)start - (long long)f->written);
    while ((start < end) && (f->differs == 0u))
    {
        const unsigned long long remaining = end - start;
        const unsigned long long size = zstd_libzstd_block_sized(f, start, remaining);
        if (!zstd_libzstd_block_put(f, start, size, ((last != 0u) && (size == remaining)) ? 1u : 0u))
        {
            return 0;
        }
        start += size;
    }
    return 1;
}

// Every block of the input. ZSTD_compress takes the input as one chunk, the last. A stream of unknown size codes each
// full block of its buffer as a chunk that is not the last. The bytes left then go as the last chunk. A last chunk of
// no bytes ends the frame on an empty raw block, the last (ZSTD_writeEpilogue). 0 where libzstd gives an error
static int zstd_libzstd_blocks(ZstdLibzstdFrame *f)
{
    unsigned long long start = 0ULL;
    int whole = 1;
    while (whole && (f->unsized != 0u) && ((f->in_bytes - start) >= f->block_size) && (f->differs == 0u))
    {
        whole = zstd_libzstd_chunk(f, start, start + f->block_size, 0u);
        start += f->block_size;
    }
    whole = whole && zstd_libzstd_chunk(f, start, f->in_bytes, 1u);
    if (whole && (start == f->in_bytes))
    {
        zstd_libzstd_emitted_word(f, 1ULL, 3u);
    }
    return whole;
}

// ZSTD_getCParams_internal and ZSTD_adjustCParams_internal: the row of the level for the size of the input. The
// window shrinks to the input, and the hash and chain bits to the window. A stream of unknown size takes the row of
// the largest inputs, and nothing shrinks
static void zstd_libzstd_parameters(ZstdLibzstdFrame *f, int level)
{
    const unsigned long long size = (f->unsized != 0u) ? ~0ULL : f->in_bytes;
    const unsigned int table = ((size <= (256ULL * 1024ULL)) ? 1u : 0u) + ((size <= (128ULL * 1024ULL)) ? 1u : 0u) +
                               ((size <= (16ULL * 1024ULL)) ? 1u : 0u);
    int row = level;
    if (level == 0)
    {
        row = ZSTD_LIBZSTD_LEVEL_DEFAULT;
    }
    else if (level < 0)
    {
        row = 0;
    }
    else if (level > ZSTD_LIBZSTD_LEVEL_MAX)
    {
        row = ZSTD_LIBZSTD_LEVEL_MAX;
    }
    const unsigned short *const chosen = zstd_libzstd_levels[table][row];
    f->window_log = chosen[0];
    f->chain_log = chosen[1];
    f->hash_log = chosen[2];
    f->search_log = chosen[3];
    f->min_match = chosen[4];
    f->target_length = chosen[5];
    f->strategy = chosen[6];
    // ZSTD_getCParams_internal: a level below 0 is the target length of the fast search, and the row for 0 holds it
    if (level < 0)
    {
        // Explicit cast takes the level's size, which the request's floor holds to 131072 at most
        f->target_length = (unsigned int)(-level);
    }
    if (size <= ZSTD_LIBZSTD_WINDOW_RESIZE)
    {
        const unsigned int total = (unsigned int)size;
        const unsigned int source_log = (total < (1u << ZSTD_LIBZSTD_HASH_LOG_MIN))
                                            ? ZSTD_LIBZSTD_HASH_LOG_MIN
                                            : (zstd_high_bit((unsigned long long)(total - 1u)) + 1u);
        f->window_log = (f->window_log > source_log) ? source_log : f->window_log;
    }
    const unsigned int cycle_log = f->chain_log - ((f->strategy >= ZSTD_LIBZSTD_BTLAZY2) ? 1u : 0u);
    f->hash_log = (f->hash_log > (f->window_log + 1u)) ? (f->window_log + 1u) : f->hash_log;
    if (cycle_log > f->window_log)
    {
        f->chain_log -= cycle_log - f->window_log;
    }
    f->window_log = (f->window_log < ZSTD_LIBZSTD_WINDOW_LOG_MIN) ? ZSTD_LIBZSTD_WINDOW_LOG_MIN : f->window_log;
    // ZSTD_resolveRowMatchFinderMode: the lazy search takes rows past a window of 2 to the power 14, and a chain
    // otherwise. A row holds 2 to the power of the search bits, from 16 to 64
    f->row = ((f->strategy >= ZSTD_LIBZSTD_GREEDY) && (f->strategy <= ZSTD_LIBZSTD_LAZY2) &&
              (f->window_log > ZSTD_LIBZSTD_ROW_WINDOW_LOG))
                 ? 1u
                 : 0u;
    f->row_log = (f->search_log < ZSTD_LIBZSTD_ROW_LOG_MIN) ? ZSTD_LIBZSTD_ROW_LOG_MIN : f->search_log;
    f->row_log = (f->row_log > ZSTD_LIBZSTD_ROW_LOG_MAX) ? ZSTD_LIBZSTD_ROW_LOG_MAX : f->row_log;
    const unsigned long long window = 1ULL << f->window_log;
    const unsigned long long fitted = (window < size) ? window : size;
    const unsigned long long block = (fitted == 0ULL) ? 1ULL : fitted;
    f->block_size = (block < ZSTD_BLOCK_MAXIMUM) ? block : ZSTD_BLOCK_MAXIMUM;
}

// ZSTD_writeFrameHeader: the magic number, the descriptor, and the window where the frame is not one segment. Then
// the size of the content, in the fewest bytes that libzstd takes for it. A stream of unknown size writes the window
// and no size
static void zstd_libzstd_header(ZstdLibzstdFrame *f, unsigned int checksum)
{
    if (f->unsized != 0u)
    {
        zstd_libzstd_emitted_word(f, ZSTD_FRAME_MAGIC, 4u);
        zstd_libzstd_emitted_word(f, checksum << 2u, 1u);
        zstd_libzstd_emitted_word(f, (unsigned long long)(f->window_log - ZSTD_LIBZSTD_WINDOW_LOG_MIN) << 3u, 1u);
        return;
    }
    const unsigned long long size = f->in_bytes;
    const unsigned int single = ((1ULL << f->window_log) >= size) ? 1u : 0u;
    const unsigned int size_code =
        ((size >= 256ULL) ? 1u : 0u) + ((size >= (65536ULL + 256ULL)) ? 1u : 0u) + ((size >= 0xFFFFFFFFULL) ? 1u : 0u);
    zstd_libzstd_emitted_word(f, ZSTD_FRAME_MAGIC, 4u);
    zstd_libzstd_emitted_word(f, (checksum << 2u) + (single << 5u) + (size_code << 6u), 1u);
    if (single == 0u)
    {
        zstd_libzstd_emitted_word(f, (unsigned long long)(f->window_log - ZSTD_LIBZSTD_WINDOW_LOG_MIN) << 3u, 1u);
    }
    if (size_code == 0u)
    {
        if (single != 0u)
        {
            zstd_libzstd_emitted_word(f, size, 1u);
        }
    }
    else if (size_code == 1u)
    {
        zstd_libzstd_emitted_word(f, size - 256ULL, 2u);
    }
    else if (size_code == 2u)
    {
        zstd_libzstd_emitted_word(f, size, 4u);
    }
    else
    {
        zstd_libzstd_emitted_word(f, size, 8u);
    }
}

static void zstd_libzstd_released(ZstdLibzstdFrame *f)
{
    platform_cell_released(f->next, platform_place_g_program_owner);
    platform_cell_released(f->previous, platform_place_g_program_owner);
    platform_cell_released(f->block, platform_place_g_program_owner);
    platform_cell_released(f->codes, platform_place_g_program_owner);
    platform_cell_released(f->literals, platform_place_g_program_owner);
    platform_cell_released(f->sequences, platform_place_g_program_owner);
    platform_cell_released(f->tags, platform_place_g_program_owner);
    platform_cell_released(f->chain, platform_place_g_program_owner);
    platform_cell_released(f->hash_small, platform_place_g_program_owner);
    platform_cell_released(f->hash_long, platform_place_g_program_owner);
}

// The entries of the second hash of the double-fast search. Each other search takes a cell of one for it
static unsigned long long zstd_libzstd_smalls(const ZstdLibzstdFrame *f)
{
    return (f->strategy >= ZSTD_LIBZSTD_GREEDY) ? 1ULL : (1ULL << f->chain_log);
}

// The entries of the chain of the lazy search, or of the tree of btlazy2, two for each place. The row search and the
// fast searches take a cell of one for it
static unsigned long long zstd_libzstd_links(const ZstdLibzstdFrame *f)
{
    return ((f->strategy >= ZSTD_LIBZSTD_GREEDY) && (f->row == 0u)) ? (1ULL << f->chain_log) : 1ULL;
}

// The tags of the row search, one for each entry of its hash. Each other search takes a cell of one for them
static unsigned long long zstd_libzstd_tag_count(const ZstdLibzstdFrame *f)
{
    return (f->row != 0u) ? (1ULL << f->hash_log) : 1ULL;
}

// ZSTD_bitmix (XXH3_rrmxmx): the bits of `value` mixed, with `length` mixed in
static unsigned long long zstd_libzstd_mixed(unsigned long long value, unsigned long long length)
{
    value ^= ((value >> 49u) | (value << 15u)) ^ ((value >> 24u) | (value << 40u));
    value *= ZSTD_LIBZSTD_MIX;
    value ^= (value >> 35u) + length;
    value *= ZSTD_LIBZSTD_MIX;
    return value ^ (value >> 28u);
}

// The cells of the frame: the hash tables, empty, and the room of the sequences, literals, codes and coded bytes of a
// block. Then the two block states, the first as ZSTD_reset_compressedBlockState leaves it. The chain of the lazy
// search and the tags of its rows take a cell only where the search uses them. 0 where the pool has no room
static int zstd_libzstd_begun(ZstdLibzstdFrame *f)
{
    f->sequence_room = (f->block_size / 4ULL) + 1ULL;
    // the frame's tables end with the encode that begins them: cells of the temporary tier
    f->hash_long = (unsigned int *)platform_cell_cleared(1ULL << f->hash_log, EMBED_SIZEOF(unsigned int),
                                                         platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->hash_small = (unsigned int *)platform_cell_cleared(zstd_libzstd_smalls(f), EMBED_SIZEOF(unsigned int),
                                                          platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->chain = (unsigned int *)platform_cell_cleared(zstd_libzstd_links(f), EMBED_SIZEOF(unsigned int),
                                                     platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->tags = (unsigned char *)platform_cell_cleared(zstd_libzstd_tag_count(f), 1u, platform_place_g_program_owner,
                                                     PLATFORM_TIER_TEMPORARY);
    f->sequences = (ZstdLibzstdSequence *)platform_cell_taken(f->sequence_room * EMBED_SIZEOF(ZstdLibzstdSequence),
                                                              platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->literals =
        (unsigned char *)platform_cell_taken(f->block_size, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->codes = (unsigned char *)platform_cell_taken(3ULL * f->sequence_room, platform_place_g_program_owner,
                                                    PLATFORM_TIER_TEMPORARY);
    f->block = (unsigned char *)platform_cell_taken(ZSTD_LIBZSTD_BLOCK_ROOM, platform_place_g_program_owner,
                                                    PLATFORM_TIER_TEMPORARY);
    f->previous = (ZstdLibzstdBlockState *)platform_cell_cleared(
        1u, EMBED_SIZEOF(ZstdLibzstdBlockState), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->next = (ZstdLibzstdBlockState *)platform_cell_cleared(1u, EMBED_SIZEOF(ZstdLibzstdBlockState),
                                                             platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    if ((f->hash_long == EMBED_NULL) || (f->hash_small == EMBED_NULL) || (f->chain == EMBED_NULL) ||
        (f->tags == EMBED_NULL) || (f->sequences == EMBED_NULL) || (f->literals == EMBED_NULL) ||
        (f->codes == EMBED_NULL) || (f->block == EMBED_NULL) || (f->previous == EMBED_NULL) || (f->next == EMBED_NULL))
    {
        return 0;
    }
    f->previous->rep[0] = ZSTD_LIBZSTD_REPEAT_ONE;
    f->previous->rep[1] = ZSTD_LIBZSTD_REPEAT_TWO;
    f->previous->rep[2] = ZSTD_LIBZSTD_REPEAT_THREE;
    f->dict_limit = ZSTD_LIBZSTD_START;
    f->next_to_update = ZSTD_LIBZSTD_START;
    // ZSTD_advanceHashSalt at the first reset of a new context, whose salt and gathered hashes are 0
    f->salt = zstd_libzstd_mixed(0ULL, 8ULL) ^ zstd_libzstd_mixed(0ULL, 4ULL);
    f->first_block = 1u;
    return 1;
}

long long zstd_libzstd_encode(const ZstdLibzstdRequest *request)
{
    if ((request == EMBED_NULL) || ((request->in == EMBED_NULL) && (request->in_bytes != 0ULL)) ||
        ((request->out == EMBED_NULL) && (request->against == EMBED_NULL)) ||
        (request->in_bytes > ZSTD_LIBZSTD_INPUT_MAX) || (request->recipe.level < ZSTD_LIBZSTD_LEVEL_MIN) ||
        (request->recipe.checksum > 1u) || (request->recipe.release >= ZSTD_LIBZSTD_RELEASES) ||
        (request->recipe.unsized > 1u))
    {
        return ENGINE_BYTES_ERROR;
    }
    ZstdLibzstdFrame f;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &f, .bytes = EMBED_SIZEOF(f), .val = 0);
    f.in = request->in;
    f.in_bytes = request->in_bytes;
    f.release = request->recipe.release;
    f.unsized = request->recipe.unsized;
    f.out = request->out;
    f.out_capacity = request->out_capacity;
    f.against = request->against;
    f.against_bytes = request->against_bytes;
    zstd_libzstd_parameters(&f, request->recipe.level);
    // A stream of unknown size buffers the window and one block. Past them its buffer starts again from its first
    // byte, and its search then reads two segments, which this writer does not keep
    const int wrapped = (f.unsized != 0u) && (f.in_bytes > ((1ULL << f.window_log) + f.block_size));
    if ((f.strategy > ZSTD_LIBZSTD_BTLAZY2) || wrapped)
    {
        return ENGINE_BYTES_ERROR;
    }
    if (!zstd_libzstd_begun(&f))
    {
        zstd_libzstd_released(&f);
        return ENGINE_BYTES_ERROR;
    }
    zstd_libzstd_header(&f, request->recipe.checksum);
    const int whole = zstd_libzstd_blocks(&f);
    if (whole && (request->recipe.checksum != 0u))
    {
        zstd_libzstd_emitted_word(&f, zstd_xxh64(f.in, f.in_bytes) & 0xFFFFFFFFULL, 4u);
    }
    zstd_libzstd_released(&f);
    if (f.differs != 0u)
    {
        return ZSTD_LIBZSTD_DIFFERS;
    }
    return (!whole || (f.overflow != 0u)) ? ENGINE_BYTES_ERROR : (long long)f.written;
}

// A frame coded a piece at a time. The frame's input is the window `held`, which holds the bytes of the input from
// `base`, `kept` of them. `next` is the place in the window of the next block to code, and `total` is the input's
// bytes in all. The frame's indexes count from the window's first byte, as the search keeps them for the input whole
typedef struct
{
    ZstdLibzstdFrame f;
    unsigned char *held;
    unsigned long long capacity;
    unsigned long long kept;
    unsigned long long base;
    unsigned long long next;
    unsigned long long total;
    int failed;
} ZstdLibzstdStreamState;

// The bytes of the stream's window. For the fast and the double-fast search, the window keeps the bytes that a block's
// search may reach. Eight blocks more take the input as it comes, and so the window moves once in eight blocks at
// most. The lazy searches keep the input whole, and so their window never moves and their tables keep each index
static unsigned long long zstd_libzstd_stream_room(const ZstdLibzstdFrame *f)
{
    if (f->strategy >= ZSTD_LIBZSTD_GREEDY)
    {
        return (f->in_bytes == 0ULL) ? 1ULL : f->in_bytes;
    }
    return (1ULL << f->window_log) + (8ULL * f->block_size);
}

// Every block whose bytes the window holds whole, coded as zstd_libzstd_blocks codes it
static void zstd_libzstd_stream_blocks(ZstdLibzstdStreamState *s)
{
    ZstdLibzstdFrame *const f = &s->f;
    while ((s->failed == 0) && ((s->base + s->next) < s->total))
    {
        const unsigned long long remaining = s->total - (s->base + s->next);
        // the split reads all of the block that fits before it cuts it
        const unsigned long long fits = (remaining < f->block_size) ? remaining : f->block_size;
        if ((s->kept - s->next) < fits)
        {
            return;
        }
        const unsigned long long size = zstd_libzstd_block_sized(f, s->next, remaining);
        if (!zstd_libzstd_block_put(f, s->next, size, (size == remaining) ? 1u : 0u))
        {
            s->failed = 1;
            return;
        }
        s->next += size;
    }
}

// The window moved down past the bytes below the floor of the search, `dict_limit`. Each index of the hash tables and
// the floor move down by the same count. Each test of the search between two indexes thus gives what it gave. An
// index below the bytes that move out names no byte the search may reach, and it goes to 0, the empty index
static void zstd_libzstd_stream_slid(ZstdLibzstdStreamState *s)
{
    ZstdLibzstdFrame *const f = &s->f;
    const unsigned int move = f->dict_limit - ZSTD_LIBZSTD_START;
    if (move == 0u)
    {
        return;
    }
    EMBED_CALL(memor.move_down, MemoriaCfg, .dst = s->held, .src = &s->held[move],
               .bytes = (embed_word)(s->kept - move));
    s->kept -= move;
    s->next -= move;
    s->base += move;
    f->dict_limit -= move;
    f->next_to_update = (f->next_to_update > move) ? (f->next_to_update - move) : ZSTD_LIBZSTD_START;
    const unsigned long long longs = 1ULL << f->hash_log;
    const unsigned long long smalls = 1ULL << f->chain_log;
    const unsigned int floor = move + ZSTD_LIBZSTD_START;
    for (unsigned long long at = 0ULL; at < longs; at += 1ULL)
    {
        f->hash_long[at] = (f->hash_long[at] >= floor) ? (f->hash_long[at] - move) : 0u;
    }
    for (unsigned long long at = 0ULL; at < smalls; at += 1ULL)
    {
        f->hash_small[at] = (f->hash_small[at] >= floor) ? (f->hash_small[at] - move) : 0u;
    }
}

long zstd_libzstd_stream_begun(ZstdLibzstdStream *stream, unsigned long long in_bytes, ZstdLibzstdRecipe recipe,
                               unsigned char *out, unsigned long long out_capacity)
{
    if ((stream == EMBED_NULL) || (out == EMBED_NULL) || (in_bytes > ZSTD_LIBZSTD_INPUT_MAX) ||
        (recipe.level < ZSTD_LIBZSTD_LEVEL_MIN) || (recipe.checksum != 0u) ||
        (recipe.release >= ZSTD_LIBZSTD_RELEASES) || (recipe.unsized != 0u))
    {
        return -1L;
    }
    stream->state = EMBED_NULL;
    // The state lasts past this call until zstd_libzstd_stream_released. No call below the caller holds that life: the
    // persistent tier
    ZstdLibzstdStreamState *const s = (ZstdLibzstdStreamState *)platform_cell_cleared(
        1u, EMBED_SIZEOF(ZstdLibzstdStreamState), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    if (s == EMBED_NULL)
    {
        return -1L;
    }
    stream->state = s;
    ZstdLibzstdFrame *const f = &s->f;
    f->in_bytes = in_bytes;
    f->release = recipe.release;
    f->out = out;
    f->out_capacity = out_capacity;
    zstd_libzstd_parameters(f, recipe.level);
    s->capacity = zstd_libzstd_stream_room(f);
    s->total = in_bytes;
    s->held = (f->strategy <= ZSTD_LIBZSTD_BTLAZY2)
                  ? (unsigned char *)platform_cell_taken((embed_word)s->capacity, platform_place_g_program_owner,
                                                         PLATFORM_TIER_PERSISTENT)
                  : EMBED_NULL;
    f->in = s->held;
    if ((s->held == EMBED_NULL) || !zstd_libzstd_begun(f))
    {
        zstd_libzstd_stream_released(stream);
        return -1L;
    }
    zstd_libzstd_header(f, 0u);
    return 0L;
}

long zstd_libzstd_stream_put(ZstdLibzstdStream *stream, const unsigned char *bytes, unsigned long long count)
{
    ZstdLibzstdStreamState *const s = (stream != EMBED_NULL) ? (ZstdLibzstdStreamState *)stream->state : EMBED_NULL;
    if ((s == EMBED_NULL) || (s->failed != 0) || ((bytes == EMBED_NULL) && (count != 0ULL)) ||
        (count > (s->total - (s->base + s->kept))))
    {
        return -1L;
    }
    unsigned long long done = 0ULL;
    while ((done < count) && (s->failed == 0))
    {
        if (s->kept == s->capacity)
        {
            zstd_libzstd_stream_slid(s);
        }
        const unsigned long long room = s->capacity - s->kept;
        if (room == 0ULL)
        {
            s->failed = 1;
            break;
        }
        const unsigned long long taken = ((count - done) < room) ? (count - done) : room;
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &s->held[s->kept], .src = &bytes[done], .bytes = (embed_word)taken);
        s->kept += taken;
        done += taken;
        zstd_libzstd_stream_blocks(s);
    }
    return (s->failed == 0) ? 0L : -1L;
}

long long zstd_libzstd_stream_ended(ZstdLibzstdStream *stream)
{
    ZstdLibzstdStreamState *const s = (stream != EMBED_NULL) ? (ZstdLibzstdStreamState *)stream->state : EMBED_NULL;
    if (s == EMBED_NULL)
    {
        return ENGINE_BYTES_ERROR;
    }
    zstd_libzstd_stream_blocks(s);
    const int whole = (s->failed == 0) && ((s->base + s->next) == s->total);
    if (whole && (s->total == 0ULL))
    {
        // ZSTD_writeEpilogue: an empty input ends on an empty raw block, the last
        zstd_libzstd_emitted_word(&s->f, 1ULL, 3u);
    }
    const long long written = (whole && (s->f.overflow == 0u)) ? (long long)s->f.written : ENGINE_BYTES_ERROR;
    zstd_libzstd_stream_released(stream);
    return written;
}

unsigned long long zstd_libzstd_window(unsigned long long in_bytes, int level)
{
    ZstdLibzstdFrame f;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &f, .bytes = EMBED_SIZEOF(f), .val = 0);
    f.in_bytes = in_bytes;
    zstd_libzstd_parameters(&f, level);
    return 1ULL << f.window_log;
}

unsigned long long zstd_libzstd_stream_held(unsigned long long in_bytes, int level)
{
    // the cells of zstd_libzstd_stream_begun and zstd_libzstd_begun, each at the size that they take
    ZstdLibzstdFrame f;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &f, .bytes = EMBED_SIZEOF(f), .val = 0);
    f.in_bytes = in_bytes;
    zstd_libzstd_parameters(&f, level);
    const unsigned long long room = (f.block_size / 4ULL) + 1ULL;
    const unsigned long long tables =
        ((1ULL << f.hash_log) + zstd_libzstd_smalls(&f) + zstd_libzstd_links(&f)) * EMBED_SIZEOF(unsigned int);
    return EMBED_SIZEOF(ZstdLibzstdStreamState) + zstd_libzstd_stream_room(&f) + tables + zstd_libzstd_tag_count(&f) +
           (room * EMBED_SIZEOF(ZstdLibzstdSequence)) + f.block_size + (3ULL * room) + ZSTD_LIBZSTD_BLOCK_ROOM +
           (2ULL * EMBED_SIZEOF(ZstdLibzstdBlockState));
}

void zstd_libzstd_stream_released(ZstdLibzstdStream *stream)
{
    ZstdLibzstdStreamState *const s = (stream != EMBED_NULL) ? (ZstdLibzstdStreamState *)stream->state : EMBED_NULL;
    if (s == EMBED_NULL)
    {
        return;
    }
    zstd_libzstd_released(&s->f);
    platform_cell_released(s->held, platform_place_g_program_owner);
    platform_cell_released(s, platform_place_g_program_owner);
    stream->state = EMBED_NULL;
}
