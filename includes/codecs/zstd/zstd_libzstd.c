// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// zstd_libzstd.c: a zstd frame written as libzstd writes it, byte for byte
//
// A file's zstd data comes back byte for byte only where the writer makes the same choices as the one that wrote it.
// RFC 8878 leaves those choices open. This writer therefore follows libzstd (zstd_compress.c, clevels.h, zstd_fast.c,
// zstd_double_fast.c, zstd_lazy.c, zstd_opt.c and zstd_preSplit.c, Meta Platforms, BSD license) step for step. It takes
// the level's parameters from libzstd's tables and fits them to the input's size. It keeps the hash tables of the fast
// and the double-fast search, their steps, their repeat offsets and the blocks of 128 KiB. Each block goes compressed,
// raw or as one repeated byte by libzstd's tests, and zstd_libzstd_entropy.c codes its literals and sequences.
//
// The lazy strategies, greedy, lazy, lazy2 and btlazy2, take levels 4 to 15 by the input's size. Greedy, lazy and
// lazy2 search rows of places with a salted tag past a window of 16 KiB, and a chain of places otherwise. Btlazy2
// searches a binary tree of the places of each key. A new context of libzstd takes the same salt.
//
// The optimal parse, btopt, btultra and btultra2, takes the levels past the lazy strategies. It finds the matches of
// each place in a binary tree, and it prices them by the counts of the blocks before. Btultra and btultra2 also try
// each depth of the Huffman table of the literals. Btultra2 parses the first block twice. Where the window holds 128
// KiB, the parsed block can split into parts, and each part goes as a block of its own.
//
// Releases 1.4.5, 1.5.2 and 1.5.4 to 1.5.7 write frames of their own. The recipe's release 0 names 1.5.6, 1 names
// 1.5.7, 2 names 1.5.5, 3 names 1.5.4, 4 names 1.5.2 and 5 names 1.4.5. Below btopt, 1.5.5 and 1.5.6 write the same
// frames. From btopt up, 1.5.2, 1.5.4 and 1.5.5 parse by sequences, a match and the literals before it. Releases 1.5.6
// and 1.5.7 parse by stretches, a match and the literals after it.
//
// Release 1.5.4 differs from 1.5.5 in its lazy searches. Its row search takes no salt, and it keeps the head of each
// row apart from the tags. It has no lazy skip. Its split reads the literals' length of a sequence in 16 bits.
//
// Release 1.5.2 differs from 1.5.4 in each strategy. Its fast search writes the place a byte on after the match grows.
// Its fast, double-fast and lazy searches keep one offset out of the window. Its lazy search tries no repeat offset
// where it holds a repeat of the first offset.
//
// The optimal parse of 1.5.2 takes fixed prices up to a first block of 1 KiB. There, each byte counts 1 at least, and
// a literal can cost less than a bit. Its literals take no table below 64 bytes, and btultra tries one depth of the
// table only.
//
// Release 1.4.5 takes a table of levels of its own. Its lazy search has no rows, and its chain never reaches the
// window's lowest index. Its parse and its repeat offsets follow 1.5.2. Its Huffman tables and its tables
// of states differ, as zstd_libzstd_entropy.c states. Of 1.4.5, the writer gives the greedy, lazy and lazy2 searches,
// and refuses each other strategy.
//
// Release 1.5.7 differs from 1.5.6 in two more ways. Its double-fast search takes a match at the lowest index of the
// window too. It takes a long match a byte on only where it is longer than the short match. Each full block after the
// first can also split before the search, by the counts of its bytes.
//
// The input is whole at the call. A zarr or numcodecs writer gives ZSTD_compress one chunk at a time, in the same way,
// and so does a parquet writer. Each chunk of libtiff goes to a stream that never knows its size. That frame names no
// size, takes the row of the largest inputs, and codes each block of 128 KiB as it fills.
//
// Long distance matches join the optimal parse where the window takes 2 to the power 27. That is level 22 on a stream
// of unknown size, or on an input past 64 MiB. A search of its own finds them in each block, and the parse weighs each
// of them with the matches of its tree.
//
// The writer refuses two paths of libzstd, and their requests are errors. A stream of unknown size past its window
// and one block starts its buffer again. The first parse of btultra2 near the largest input moves the indexes on
#include "platform/platform.h"
#include "memoria_operor/memoria_operor.h"
#include "codecs/zstd/zstd_libzstd.h"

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
// The split of a parsed block, which btopt and the strategies past it take where the window holds 128 KiB. A part of
// fewer sequences than this does not split again. The splits stop at 196, and a block of 128 KiB halves 8 times at
// most before its parts take fewer sequences
#define ZSTD_LIBZSTD_SPLIT_WINDOW 17u
// the least window bits at which libzstd adds long distance matches to the optimal parse
#define ZSTD_LIBZSTD_LDM_WINDOW 27u
// The long distance search (zstd_ldm.c). Its key is its least match, 64 bytes. From btultra, 1.5.7 halves it.
//
// A gear hash of the bytes cuts the input about once in 2 to the power of the rate. The search takes 64 cuts at a time
// (LDM_BATCH_SIZE). A bucket of its table holds 2 to the power of the bucket bits of entries. 1.5.7 takes its rate and
// its bucket bits from the strategy
#define ZSTD_LIBZSTD_LDM_LEAST 64u
#define ZSTD_LIBZSTD_LDM_BATCH 64u
#define ZSTD_LIBZSTD_LDM_RATE 7u
#define ZSTD_LIBZSTD_LDM_BUCKET 3u
#define ZSTD_LIBZSTD_LDM_BUCKET_157 4u
#define ZSTD_LIBZSTD_LDM_BUCKET_MAX 8u
#define ZSTD_LIBZSTD_HASH_LOG_MAX 30u
// the place of the parse's long match where it has none (UINT_MAX)
#define ZSTD_LIBZSTD_LDM_NONE 0xFFFFFFFFu
#define ZSTD_LIBZSTD_SPLIT_SEQUENCES 300ULL
#define ZSTD_LIBZSTD_SPLITS_MAX 196u
#define ZSTD_LIBZSTD_SPLIT_DEPTH 8u
// MINMATCH: the least match of a sequence, which its match length takes off
#define ZSTD_LIBZSTD_MATCH_LEAST 3ULL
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
// the strategies of the optimal parse: btopt, then btultra2, which parses the first block twice
#define ZSTD_LIBZSTD_BTOPT 7u
#define ZSTD_LIBZSTD_BTULTRA2 9u
// The optimal parse (zstd_opt.c) weighs 4096 places past its start at most, and its table holds 3 more. A price
// counts 256ths of a bit. No path takes the price 2 to the power 30. A block of 8 bytes or fewer takes fixed prices
#define ZSTD_LIBZSTD_OPT_NUM 4096u
#define ZSTD_LIBZSTD_OPT_SIZE (ZSTD_LIBZSTD_OPT_NUM + 3u)
#define ZSTD_LIBZSTD_BIT_ACCURACY 8u
#define ZSTD_LIBZSTD_BIT_COST (1u << ZSTD_LIBZSTD_BIT_ACCURACY)
#define ZSTD_LIBZSTD_PRICE_MAX (1 << 30)
// ZSTD_PREDEF_THRESHOLD: the largest first block that takes fixed prices, from 1.5.4, then in 1.5.2
#define ZSTD_LIBZSTD_PREDEFINED_MOST 8ULL
#define ZSTD_LIBZSTD_PREDEFINED_MOST_152 1024ULL
// each literal of a sequence adds 2 to its count (ZSTD_LITFREQ_ADD)
#define ZSTD_LIBZSTD_LITERAL_ADD 2u
// The parse with a least match of 3 keeps a hash of 3 bytes, of 17 bits at most. A match that it finds is nearer than
// 2 to the power 18
#define ZSTD_LIBZSTD_HASH3_LOG_MAX 17u
#define ZSTD_LIBZSTD_HASH3_PRIME 506832829u
#define ZSTD_LIBZSTD_HASH3_REACH (1u << 18u)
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
// the bytes from the head of a row of 1.5.4 to its first tag (ZSTD_ROW_HASH_TAG_OFFSET)
#define ZSTD_LIBZSTD_TAG_OFFSET 16ULL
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

// The same table of libzstd 1.4.5 (zstd_compress.c), in the same shape
static const unsigned short zstd_libzstd_levels_145[4][ZSTD_LIBZSTD_LEVEL_MAX + 1][7] = {
    {{19u, 12u, 13u, 1u, 6u, 1u, 1u},   {19u, 13u, 14u, 1u, 7u, 0u, 1u},   {20u, 15u, 16u, 1u, 6u, 0u, 1u},
     {21u, 16u, 17u, 1u, 5u, 0u, 2u},   {21u, 18u, 18u, 1u, 5u, 0u, 2u},   {21u, 18u, 19u, 2u, 5u, 2u, 3u},
     {21u, 19u, 19u, 3u, 5u, 4u, 3u},   {21u, 19u, 19u, 3u, 5u, 8u, 4u},   {21u, 19u, 19u, 3u, 5u, 16u, 5u},
     {21u, 19u, 20u, 4u, 5u, 16u, 5u},  {22u, 20u, 21u, 4u, 5u, 16u, 5u},  {22u, 21u, 22u, 4u, 5u, 16u, 5u},
     {22u, 21u, 22u, 5u, 5u, 16u, 5u},  {22u, 21u, 22u, 5u, 5u, 32u, 6u},  {22u, 22u, 23u, 5u, 5u, 32u, 6u},
     {22u, 23u, 23u, 6u, 5u, 32u, 6u},  {22u, 22u, 22u, 5u, 5u, 48u, 7u},  {23u, 23u, 22u, 5u, 4u, 64u, 7u},
     {23u, 23u, 22u, 6u, 3u, 64u, 8u},  {23u, 24u, 22u, 7u, 3u, 256u, 9u}, {25u, 25u, 23u, 7u, 3u, 256u, 9u},
     {26u, 26u, 24u, 7u, 3u, 512u, 9u}, {27u, 27u, 25u, 9u, 3u, 999u, 9u}},
    {{18u, 12u, 13u, 1u, 5u, 1u, 1u},    {18u, 13u, 14u, 1u, 6u, 0u, 1u},   {18u, 14u, 14u, 1u, 5u, 0u, 2u},
     {18u, 16u, 16u, 1u, 4u, 0u, 2u},    {18u, 16u, 17u, 2u, 5u, 2u, 3u},   {18u, 18u, 18u, 3u, 5u, 2u, 3u},
     {18u, 18u, 19u, 3u, 5u, 4u, 4u},    {18u, 18u, 19u, 4u, 4u, 4u, 4u},   {18u, 18u, 19u, 4u, 4u, 8u, 5u},
     {18u, 18u, 19u, 5u, 4u, 8u, 5u},    {18u, 18u, 19u, 6u, 4u, 8u, 5u},   {18u, 18u, 19u, 5u, 4u, 12u, 6u},
     {18u, 19u, 19u, 7u, 4u, 12u, 6u},   {18u, 18u, 19u, 4u, 4u, 16u, 7u},  {18u, 18u, 19u, 4u, 3u, 32u, 7u},
     {18u, 18u, 19u, 6u, 3u, 128u, 7u},  {18u, 19u, 19u, 6u, 3u, 128u, 8u}, {18u, 19u, 19u, 8u, 3u, 256u, 8u},
     {18u, 19u, 19u, 6u, 3u, 128u, 9u},  {18u, 19u, 19u, 8u, 3u, 256u, 9u}, {18u, 19u, 19u, 10u, 3u, 512u, 9u},
     {18u, 19u, 19u, 12u, 3u, 512u, 9u}, {18u, 19u, 19u, 13u, 3u, 999u, 9u}},
    {{17u, 12u, 12u, 1u, 5u, 1u, 1u},    {17u, 12u, 13u, 1u, 6u, 0u, 1u},   {17u, 13u, 15u, 1u, 5u, 0u, 1u},
     {17u, 15u, 16u, 2u, 5u, 0u, 2u},    {17u, 17u, 17u, 2u, 4u, 0u, 2u},   {17u, 16u, 17u, 3u, 4u, 2u, 3u},
     {17u, 17u, 17u, 3u, 4u, 4u, 4u},    {17u, 17u, 17u, 3u, 4u, 8u, 5u},   {17u, 17u, 17u, 4u, 4u, 8u, 5u},
     {17u, 17u, 17u, 5u, 4u, 8u, 5u},    {17u, 17u, 17u, 6u, 4u, 8u, 5u},   {17u, 17u, 17u, 5u, 4u, 8u, 6u},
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

// The counts of the optimal parse (optState_t), one table for each code, each with its sum. A base is the weight of a
// sum, and the price of a symbol is its base less the symbol's own weight. `level` is libzstd's optLevel: 0 for btopt
// with whole bits, 2 for btultra with fractions of a bit. `predefined` is 1 where the block takes fixed prices.
// `capped` is 1 where a literal costs a bit at least, as from 1.5.4
typedef struct
{
    unsigned int literals[ZSTD_HUFFMAN_WEIGHTS];
    unsigned int literal_lengths[ZSTD_LITERAL_LENGTH_SYMBOLS];
    unsigned int match_lengths[ZSTD_MATCH_LENGTH_SYMBOLS];
    unsigned int offsets[ZSTD_OFFSET_SYMBOLS];
    unsigned int literal_sum;
    unsigned int literal_length_sum;
    unsigned int match_length_sum;
    unsigned int offset_sum;
    unsigned int literal_base;
    unsigned int literal_length_base;
    unsigned int match_length_base;
    unsigned int offset_base;
    unsigned int level;
    unsigned int predefined;
    unsigned int capped;
} ZstdLibzstdPrices;

// A place of the optimal parse (ZSTD_optimal_t): the price of the path to it, and its stretch. A stretch is a match
// of `match_length` and `off_base`, then `literal_length` literals. `rep` holds the repeat offsets at the place
typedef struct
{
    int price;
    unsigned int off_base;
    unsigned int match_length;
    unsigned int literal_length;
    unsigned int rep[ZSTD_REPEATS];
} ZstdLibzstdStretch;

// A match that the search of the parse finds (ZSTD_match_t)
typedef struct
{
    unsigned int off_base;
    unsigned int length;
} ZstdLibzstdFound;

// An entry of the table of the long distance search (ldmEntry_t): the index of a key, and the high 32 bits of its hash
typedef struct
{
    unsigned int offset;
    unsigned int checksum;
} ZstdLibzstdLdmEntry;

// A match of the long distance search (rawSeq): the literals before it, its bytes and its offset
typedef struct
{
    unsigned int literal_length;
    unsigned int match_length;
    unsigned int offset;
} ZstdLibzstdLdmMatch;

// The state of one frame. It holds the parameters, the input, the two hash tables and the window. It also holds the
// sequences of the block, the two block states, and the output with the frame to match. `savings` is the input's
// bytes less the coded bytes of the blocks so far, which the 1.5.7 split weighs. `unsized` is 1 for a stream that
// never knew the input's size.
//
// The lazy search keeps a chain of the places of each key, or rows of places with a tag for each. `row` is 1 for
// the rows, and `salt` mixes their hash. `next_to_update` is the next place to put in the tables, and
// `lazy_skipping` is 1 while the search puts only the places it searches.
//
// The optimal parse keeps its counts in `prices`, and a table of its places and one of its matches. Where its least
// match is 3, `hash_small` is its hash of 3 bytes, of `hash3_log` bits.
//
// `ldm` is 1 where the long distance search gives the parse more matches (ldmState_t, ldmParams_t). Its key holds
// `ldm_least` bytes, and its hash cuts where the bits of `ldm_stop` are 0. Its table holds 2 to the power
// `ldm_hash_log` entries, in buckets of 2 to the power `ldm_bucket_log`. `ldm_buckets` holds the next entry of each
// bucket.
//
// `ldm_low` is the least index it reaches. `ldm_matches` holds the `ldm_count` long matches of the block, `ldm_room`
// at most. The parse reads them from match `ldm_at`, `ldm_into` bytes on (ZSTD_optLdm_t). The match it tries runs from
// place `ldm_start` up to `ldm_end` of the block, at offset `ldm_offset`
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
    unsigned int hash3_log;
    unsigned int ldm;
    unsigned int ldm_least;
    unsigned int ldm_hash_log;
    unsigned int ldm_bucket_log;
    unsigned long long ldm_stop;
    unsigned int ldm_low;
    ZstdLibzstdLdmEntry *ldm_table;
    unsigned char *ldm_buckets;
    ZstdLibzstdLdmMatch *ldm_matches;
    unsigned int ldm_count;
    unsigned int ldm_room;
    unsigned int ldm_at;
    unsigned int ldm_into;
    unsigned int ldm_start;
    unsigned int ldm_end;
    unsigned int ldm_offset;
    ZstdLibzstdPrices prices;
    ZstdLibzstdStretch *stretches;
    ZstdLibzstdFound *found;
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

// 1 where the frame's release is 1.5.2 or 1.4.5, which share the lazy parse and its repeat offsets
static int zstd_libzstd_before_154(const ZstdLibzstdFrame *f)
{
    return (f->release == ZSTD_LIBZSTD_RELEASE_152) || (f->release == ZSTD_LIBZSTD_RELEASE_145);
}

// 1 where the frame's release is 1.5.4, 1.5.2 or 1.4.5. These take no salt in a row and no lazy skip. 1.5.4 and 1.5.2
// share the rows, the optimal parse and the split of 1.5.4. Release 1.4.5 has no rows, and the writer refuses its
// optimal parse
static int zstd_libzstd_before_155(const ZstdLibzstdFrame *f)
{
    return (f->release == ZSTD_LIBZSTD_RELEASE_154) || zstd_libzstd_before_154(f);
}

// The repeat offsets that a search of fast, double fast or lazy leaves in `rep`. The search keeps an offset that starts
// out of the window, and takes it back where it finds none in its place. From 1.5.4, an offset that comes
// back in moves the saved one down a place. 1.5.2 and 1.4.5 keep one saved offset, the second where the first is not
// out
static void zstd_libzstd_repeats_kept(const ZstdLibzstdFrame *f, unsigned int *rep, unsigned int offset_1,
                                      unsigned int offset_2, unsigned int saved_1, unsigned int saved_2)
{
    unsigned int first = saved_1;
    unsigned int second = ((saved_1 != 0u) && (offset_1 != 0u)) ? saved_1 : saved_2;
    if (zstd_libzstd_before_154(f))
    {
        first = (saved_1 != 0u) ? saved_1 : saved_2;
        second = first;
    }
    rep[0] = (offset_1 != 0u) ? offset_1 : first;
    rep[1] = (offset_2 != 0u) ? offset_2 : second;
}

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
    zstd_libzstd_repeats_kept(f, rep, offset_1, offset_2, saved_1, saved_2);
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
        // 1 where the place a byte on waits for the end of the match, as in 1.5.2
        unsigned int late = 0u;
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
                // libzstd writes the place a byte on back only while that place stays inside the match. From 1.5.4
                // the step tells that before the match grows. 1.5.2 tests the end of the match after it grows
                if ((step <= 4ULL) && (f->release != ZSTD_LIBZSTD_RELEASE_152))
                {
                    table[hash1] = (unsigned int)ip1 + ZSTD_LIBZSTD_START;
                }
                late = (f->release == ZSTD_LIBZSTD_RELEASE_152) ? 1u : 0u;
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
        if ((late != 0u) && (ip1 < ip0))
        {
            table[hash1] = (unsigned int)ip1 + ZSTD_LIBZSTD_START;
        }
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
    zstd_libzstd_repeats_kept(f, rep, offset_1, offset_2, saved_1, saved_2);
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
// bits of them at most. The answer is its bytes, or 3 where the search finds none. `*off_base` takes its offset. The
// chain of 1.4.5 ends at the floor, and so it never takes the window's lowest index
static unsigned long long zstd_libzstd_chain_best(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                                  unsigned int *off_base)
{
    const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
    const unsigned int floor =
        zstd_libzstd_search_floor(f, current) + ((f->release == ZSTD_LIBZSTD_RELEASE_145) ? 1u : 0u);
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

// 1 where the head of each row sits apart from its tags, as in the rows of 2-byte cells of 1.5.4. Each place of
// the row then holds a tag. From 1.5.5, place 0 of the row holds the head
static int zstd_libzstd_row_apart(const ZstdLibzstdFrame *f)
{
    return zstd_libzstd_before_155(f);
}

// The head byte of the row at `row` in the tags. A row of 1.5.4 takes 2 bytes for each entry
static unsigned char *zstd_libzstd_row_head(const ZstdLibzstdFrame *f, unsigned long long row)
{
    return zstd_libzstd_row_apart(f) ? &f->tags[2ULL * row] : &f->tags[row];
}

// The tags of the row at `row`: in 1.5.4, 16 bytes after its head, as ZSTD_ROW_HASH_TAG_OFFSET puts them
static unsigned char *zstd_libzstd_row_tags(const ZstdLibzstdFrame *f, unsigned long long row)
{
    return zstd_libzstd_row_apart(f) ? &f->tags[(2ULL * row) + ZSTD_LIBZSTD_TAG_OFFSET] : &f->tags[row];
}

// ZSTD_row_nextIndex: the next place of a row, back from its head. From 1.5.5 it steps past place 0, which holds the
// head
static unsigned int zstd_libzstd_row_next(const ZstdLibzstdFrame *f, unsigned char *head, unsigned int mask)
{
    unsigned int next = ((unsigned int)head[0] - 1u) & mask;
    next += ((next == 0u) && !zstd_libzstd_row_apart(f)) ? mask : 0u;
    head[0] = (unsigned char)next;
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
        const unsigned int place = zstd_libzstd_row_next(f, zstd_libzstd_row_head(f, row), mask);
        zstd_libzstd_row_tags(f, row)[place] = (unsigned char)(hash & ZSTD_LIBZSTD_TAG_MASK);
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
    unsigned char *const head_byte = zstd_libzstd_row_head(f, row);
    unsigned char *const tag_row = zstd_libzstd_row_tags(f, row);
    const unsigned int head = head_byte[0] & mask;
    const unsigned int apart = zstd_libzstd_row_apart(f) ? 1u : 0u;
    unsigned int found[1u << ZSTD_LIBZSTD_ROW_LOG_MAX];
    unsigned int count = 0u;
    unsigned int attempts = 1u << capped;
    // each place of the row from the head is a step of the search, from the latest place to the earliest
    for (unsigned int step = 0u; (step < entries) && (attempts > 0u); step += 1u)
    {
        const unsigned int place = (head + step) & mask;
        if ((tag_row[place] != tag) || ((place == 0u) && (apart == 0u)))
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
    const unsigned int place = zstd_libzstd_row_next(f, head_byte, mask);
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
// `search_bonus`. 1 where the match of the search wins, and the search must step again. 1.5.2 and 1.4.5 try no repeat
// offset where the match they hold is a repeat of the first offset
static int zstd_libzstd_lazy_step(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                  unsigned int offset_1, ZstdLibzstdMatch *held, long long repeat_weight,
                                  long long repeat_bonus, long long search_bonus)
{
    const unsigned char *const in = f->in;
    const unsigned int repeat_tried =
        (!zstd_libzstd_before_154(f) || (held->off_base != ZSTD_LIBZSTD_REPEAT_ONE)) ? 1u : 0u;
    if ((repeat_tried != 0u) && zstd_libzstd_repeat_four(in, ip, offset_1))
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
                // the lazy skip begins in 1.5.5
                f->lazy_skipping = ((step > ZSTD_LIBZSTD_SKIPPING_STEP) && !zstd_libzstd_before_155(f)) ? 1u : 0u;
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
    zstd_libzstd_repeats_kept(f, rep, offset_1, offset_2, saved_1, saved_2);
    return end - anchor;
}

// ZSTD_bitWeight and ZSTD_fracWeight: the cost of a count `stat` in 256ths of a bit. Level 0 takes whole bits. Level 2
// adds a fraction between two whole bits
static unsigned int zstd_libzstd_weight(unsigned int stat, unsigned int level)
{
    const unsigned int value = stat + 1u;
    const unsigned int high = zstd_high_bit(value);
    if (level == 0u)
    {
        return high * ZSTD_LIBZSTD_BIT_COST;
    }
    return (high * ZSTD_LIBZSTD_BIT_COST) + ((value << ZSTD_LIBZSTD_BIT_ACCURACY) >> high);
}

// ZSTD_PREDEF_THRESHOLD of the frame's release
static unsigned long long zstd_libzstd_predefined_most(const ZstdLibzstdFrame *f)
{
    return (f->release == ZSTD_LIBZSTD_RELEASE_152) ? ZSTD_LIBZSTD_PREDEFINED_MOST_152 : ZSTD_LIBZSTD_PREDEFINED_MOST;
}

// ZSTD_setBasePrices
static void zstd_libzstd_prices_based(ZstdLibzstdPrices *p)
{
    p->literal_base = zstd_libzstd_weight(p->literal_sum, p->level);
    p->literal_length_base = zstd_libzstd_weight(p->literal_length_sum, p->level);
    p->match_length_base = zstd_libzstd_weight(p->match_length_sum, p->level);
    p->offset_base = zstd_libzstd_weight(p->offset_sum, p->level);
}

// ZSTD_downscaleStats: each of the `count` counts of `table` shifted down by `shift`. A count keeps 1 at least where
// `least` is 1, and where it is not 0. The answer is the sum of the counts
static unsigned int zstd_libzstd_scaled_down(unsigned int *table, unsigned int count, unsigned int shift,
                                             unsigned int least)
{
    unsigned int sum = 0u;
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        const unsigned int floor = ((least != 0u) || (table[at] != 0u)) ? 1u : 0u;
        table[at] = floor + (table[at] >> shift);
        sum += table[at];
    }
    return sum;
}

// ZSTD_scaleStats: the counts shifted down where their sum is 2 to the power `log_target` times 2 or more. The answer
// is the sum of the counts
static unsigned int zstd_libzstd_scaled(unsigned int *table, unsigned int count, unsigned int log_target)
{
    unsigned int sum = 0u;
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        sum += table[at];
    }
    const unsigned int factor = sum >> log_target;
    if (factor <= 1u)
    {
        return sum;
    }
    return zstd_libzstd_scaled_down(table, count, zstd_high_bit(factor), 1u);
}

// ZSTD_rescaleFreqs with no dictionary: the counts of the block from `start` of `size` bytes. The first block counts
// its own bytes for the literals, and takes libzstd's base counts for the lengths and the offsets. Each later block
// takes the counts of the blocks before it, scaled down
static void zstd_libzstd_prices_begun(ZstdLibzstdFrame *f, unsigned long long start, unsigned long long size)
{
    static const unsigned int literal_lengths[ZSTD_LITERAL_LENGTH_SYMBOLS] = {
        4u, 2u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u,
        1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u};
    static const unsigned int offsets[ZSTD_OFFSET_SYMBOLS] = {6u, 2u, 1u, 1u, 2u, 3u, 4u, 4u, 4u, 3u, 2u,
                                                              1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u,
                                                              1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u};
    ZstdLibzstdPrices *const p = &f->prices;
    const unsigned int early = (f->release == ZSTD_LIBZSTD_RELEASE_152) ? 1u : 0u;
    p->predefined = 0u;
    p->capped = (early != 0u) ? 0u : 1u;
    if (p->literal_length_sum == 0u)
    {
        p->predefined = (size <= zstd_libzstd_predefined_most(f)) ? 1u : 0u;
        EMBED_CALL(memor.set, MemoriaCfg, .dst = p->literals, .bytes = EMBED_SIZEOF(p->literals), .val = 0);
        // HIST_count_simple: each byte of the block is a step of the count
        for (unsigned long long at = start; at < (start + size); at += 1ULL)
        {
            p->literals[f->in[at]] += 1u;
        }
        // 1.5.2 keeps 1 at least for each byte, and from 1.5.4 a byte that does not occur keeps 0
        p->literal_sum = zstd_libzstd_scaled_down(p->literals, ZSTD_HUFFMAN_WEIGHTS, 8u, early);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = p->literal_lengths, .src = literal_lengths,
                   .bytes = EMBED_SIZEOF(literal_lengths));
        p->literal_length_sum = 0u;
        for (unsigned int at = 0u; at < ZSTD_LITERAL_LENGTH_SYMBOLS; at += 1u)
        {
            p->literal_length_sum += literal_lengths[at];
        }
        for (unsigned int at = 0u; at < ZSTD_MATCH_LENGTH_SYMBOLS; at += 1u)
        {
            p->match_lengths[at] = 1u;
        }
        p->match_length_sum = ZSTD_MATCH_LENGTH_SYMBOLS;
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = p->offsets, .src = offsets, .bytes = EMBED_SIZEOF(offsets));
        p->offset_sum = 0u;
        for (unsigned int at = 0u; at < ZSTD_OFFSET_SYMBOLS; at += 1u)
        {
            p->offset_sum += offsets[at];
        }
    }
    else
    {
        p->literal_sum = zstd_libzstd_scaled(p->literals, ZSTD_HUFFMAN_WEIGHTS, 12u);
        p->literal_length_sum = zstd_libzstd_scaled(p->literal_lengths, ZSTD_LITERAL_LENGTH_SYMBOLS, 11u);
        p->match_length_sum = zstd_libzstd_scaled(p->match_lengths, ZSTD_MATCH_LENGTH_SYMBOLS, 11u);
        p->offset_sum = zstd_libzstd_scaled(p->offsets, ZSTD_OFFSET_SYMBOLS, 11u);
    }
    zstd_libzstd_prices_based(p);
}

// ZSTD_rawLiteralsCost of the one literal `byte`. Fixed prices take 6 bits for it
static int zstd_libzstd_literal_price(const ZstdLibzstdPrices *p, unsigned char byte)
{
    if (p->predefined != 0u)
    {
        // Explicit cast takes the cost of 6 bits, which int holds
        return (int)(6u * ZSTD_LIBZSTD_BIT_COST);
    }
    const unsigned int most = p->literal_base - ((p->capped != 0u) ? ZSTD_LIBZSTD_BIT_COST : 0u);
    const unsigned int weight = zstd_libzstd_weight(p->literals[byte], p->level);
    // Explicit cast takes a price below 2 to the power 16, which int holds
    return (int)(p->literal_base - ((weight > most) ? most : weight));
}

// ZSTD_litLengthPrice. A length of a full block has no code, and it costs a bit more than the length before it
static int zstd_libzstd_literal_length_price(const ZstdLibzstdPrices *p, unsigned int length)
{
    if (p->predefined != 0u)
    {
        // Explicit cast takes a weight below 2 to the power 16, which int holds
        return (int)zstd_libzstd_weight(length, p->level);
    }
    if ((unsigned long long)length == ZSTD_BLOCK_MAXIMUM)
    {
        // Explicit cast takes the cost of a bit, 256, which int holds
        return (int)ZSTD_LIBZSTD_BIT_COST + zstd_libzstd_literal_length_price(p, length - 1u);
    }
    const unsigned int code = zstd_libzstd_literal_code(length);
    // Explicit cast takes a price below 2 to the power 16, which int holds
    return (int)((zstd_literal_length_extra[code] * ZSTD_LIBZSTD_BIT_COST) + p->literal_length_base -
                 zstd_libzstd_weight(p->literal_lengths[code], p->level));
}

// LL_INCPRICE: the price of `length` literals less the price of one literal fewer
static int zstd_libzstd_literal_length_step(const ZstdLibzstdPrices *p, unsigned int length)
{
    return zstd_libzstd_literal_length_price(p, length) - zstd_libzstd_literal_length_price(p, length - 1u);
}

// ZSTD_getMatchPrice: the price of the offset and the length of a match. Level 0 costs a far offset more, as that
// slows the decoder. Each match costs a fifth of a bit more, so that the parse takes fewer of them
static int zstd_libzstd_match_price(const ZstdLibzstdPrices *p, unsigned int off_base, unsigned int length)
{
    const unsigned int offset_code = zstd_high_bit(off_base);
    const unsigned int match_base = length - 3u;
    if (p->predefined != 0u)
    {
        // Explicit cast takes a price below 2 to the power 16, which int holds
        return (int)(zstd_libzstd_weight(match_base, p->level) + ((16u + offset_code) * ZSTD_LIBZSTD_BIT_COST));
    }
    unsigned int price = (offset_code * ZSTD_LIBZSTD_BIT_COST) +
                         (p->offset_base - zstd_libzstd_weight(p->offsets[offset_code], p->level));
    if ((p->level < 2u) && (offset_code >= 20u))
    {
        price += (offset_code - 19u) * 2u * ZSTD_LIBZSTD_BIT_COST;
    }
    const unsigned int match_code = zstd_libzstd_match_code(match_base);
    price += (zstd_match_length_extra[match_code] * ZSTD_LIBZSTD_BIT_COST) +
             (p->match_length_base - zstd_libzstd_weight(p->match_lengths[match_code], p->level));
    // Explicit cast takes a price below 2 to the power 16, which int holds
    return (int)(price + (ZSTD_LIBZSTD_BIT_COST / 5u));
}

// ZSTD_updateStats: the counts of a sequence of `literal_length` literals from `anchor`, then its match
static void zstd_libzstd_prices_counted(ZstdLibzstdFrame *f, unsigned int literal_length, unsigned long long anchor,
                                        unsigned int off_base, unsigned int match_length)
{
    ZstdLibzstdPrices *const p = &f->prices;
    for (unsigned int at = 0u; at < literal_length; at += 1u)
    {
        p->literals[f->in[anchor + at]] += ZSTD_LIBZSTD_LITERAL_ADD;
    }
    p->literal_sum += literal_length * ZSTD_LIBZSTD_LITERAL_ADD;
    p->literal_lengths[zstd_libzstd_literal_code(literal_length)] += 1u;
    p->literal_length_sum += 1u;
    p->offsets[zstd_high_bit(off_base)] += 1u;
    p->offset_sum += 1u;
    p->match_lengths[zstd_libzstd_match_code(match_length - 3u)] += 1u;
    p->match_length_sum += 1u;
}

// ZSTD_updateRep: the repeat offsets `rep` after a match of `off_base`. `ll0` is 1 where no literal comes before the
// match, and then each repeat code names the offset one place on
static void zstd_libzstd_repeats_moved(unsigned int *rep, unsigned int off_base, unsigned int ll0)
{
    if (off_base > ZSTD_REPEATS)
    {
        rep[2] = rep[1];
        rep[1] = rep[0];
        rep[0] = off_base - ZSTD_REPEATS;
        return;
    }
    const unsigned int code = off_base - 1u + ll0;
    if (code == 0u)
    {
        return;
    }
    const unsigned int offset = (code == ZSTD_REPEATS) ? (rep[0] - 1u) : rep[code];
    rep[2] = (code >= 2u) ? rep[1] : rep[2];
    rep[1] = rep[0];
    rep[0] = offset;
}

// ZSTD_hash3Ptr: the hash of 3 bytes, the top `bits` bits
static unsigned int zstd_libzstd_hash3(const unsigned char *at, unsigned int bits)
{
    const unsigned int word =
        (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = at, .width = MMGR_ENDIAN_32);
    return ((word << 8u) * ZSTD_LIBZSTD_HASH3_PRIME) >> (32u - bits);
}

// ZSTD_insertAndFindFirstIndexHash3: each place from `*next3` to `ip` put in the hash of 3 bytes. The answer is the
// latest place of the key at `ip`
static unsigned int zstd_libzstd_hash3_first(ZstdLibzstdFrame *f, unsigned int *next3, unsigned long long ip)
{
    const unsigned int target = (unsigned int)ip + ZSTD_LIBZSTD_START;
    for (unsigned int index = *next3; index < target; index += 1u)
    {
        f->hash_small[zstd_libzstd_hash3(&f->in[index - ZSTD_LIBZSTD_START], f->hash3_log)] = index;
    }
    *next3 = target;
    return f->hash_small[zstd_libzstd_hash3(&f->in[ip], f->hash3_log)];
}

// ZSTD_insertBt1: the place at index `current` sorted into the binary tree of its key, which the tree updates to
// `target`. The walk compares 2 to the power of the search bits candidates at most. The answer is the count of places
// to step on: past the longest match, less 8, or part of a match past 384 bytes
static unsigned int zstd_libzstd_tree_inserted(ZstdLibzstdFrame *f, unsigned int current, unsigned long long end,
                                               unsigned int target)
{
    const unsigned char *const in = f->in;
    const unsigned long long ip = current - ZSTD_LIBZSTD_START;
    const unsigned int key = zstd_libzstd_hash(&in[ip], f->hash_log, zstd_libzstd_search_match(f));
    const unsigned int mask = (1u << (f->chain_log - 1u)) - 1u;
    const unsigned int low = (mask >= current) ? 0u : (current - mask);
    const unsigned int floor = zstd_libzstd_lowest(f, target);
    unsigned int *const tree = f->chain;
    unsigned int index = f->hash_long[key];
    unsigned int dropped = 0u;
    unsigned int *smaller = &tree[2u * (current & mask)];
    unsigned int *larger = smaller + 1;
    unsigned int match_end = current + 9u;
    unsigned long long best = 8ULL;
    unsigned long long common_smaller = 0ULL;
    unsigned long long common_larger = 0ULL;
    f->hash_long[key] = current;
    for (unsigned int compares = 1u << f->search_log; (compares > 0u) && (index >= floor); compares -= 1u)
    {
        unsigned int *const next = &tree[2u * (index & mask)];
        const unsigned long long match = index - ZSTD_LIBZSTD_START;
        unsigned long long length = (common_smaller < common_larger) ? common_smaller : common_larger;
        length += zstd_libzstd_count(in, ip + length, match + length, end);
        if (length > best)
        {
            best = length;
            // Explicit cast takes a match of one block at most, which 32 bits hold
            match_end = (length > (match_end - index)) ? (index + (unsigned int)length) : match_end;
        }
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
    // Explicit cast takes a part of a match of one block at most, which 32 bits hold
    const unsigned int part =
        (best > 384ULL) ? (unsigned int)(((best - 384ULL) < 192ULL) ? (best - 384ULL) : 192ULL) : 0u;
    const unsigned int reach = match_end - (current + 8u);
    return (part > reach) ? part : reach;
}

// ZSTD_insertBtAndGetAllMatches with no dictionary: the matches at `ip`, each longer than the one before, into
// `f->found`. The repeat offsets go first, from `rep`, then the hash of 3 bytes, then the walk down the tree. `ll0` is
// 1 where no literal comes before the place, and a match must be `least` bytes at least. The answer is the count of
// matches. The walk puts `ip` in the tree
static unsigned int zstd_libzstd_matches_sorted(ZstdLibzstdFrame *f, unsigned int *next3, unsigned long long ip,
                                                unsigned long long end, const unsigned int *rep, unsigned int ll0,
                                                unsigned int least)
{
    const unsigned char *const in = f->in;
    ZstdLibzstdFound *const found = f->found;
    const unsigned int sufficient =
        (f->target_length < (ZSTD_LIBZSTD_OPT_NUM - 1u)) ? f->target_length : (ZSTD_LIBZSTD_OPT_NUM - 1u);
    const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
    const unsigned int floor = zstd_libzstd_lowest(f, current);
    unsigned int count = 0u;
    unsigned long long best = least - 1u;
    for (unsigned int code = ll0; code < (ZSTD_REPEATS + ll0); code += 1u)
    {
        const unsigned int offset = (code == ZSTD_REPEATS) ? (rep[0] - 1u) : rep[code];
        unsigned long long length = 0ULL;
        // an offset of 0 wraps past the test, as an offset outside the prefix does
        if (((offset - 1u) < (current - f->dict_limit)) && ((current - offset) >= floor) &&
            (EMBED_CALL(memor.cmp, MemoriaCfg, .src = &in[ip], .other = &in[ip - offset], .bytes = least) == 0))
        {
            length = zstd_libzstd_count(in, ip + least, ip + least - offset, end) + least;
        }
        if (length > best)
        {
            best = length;
            found[count].off_base = code - ll0 + 1u;
            // Explicit cast takes a match of one block at most, which 32 bits hold
            found[count].length = (unsigned int)length;
            count += 1u;
            if ((length > sufficient) || ((ip + length) == end))
            {
                return count;
            }
        }
    }
    if ((least == 3u) && (best < 3ULL))
    {
        const unsigned int index3 = zstd_libzstd_hash3_first(f, next3, ip);
        if ((index3 >= floor) && ((current - index3) < ZSTD_LIBZSTD_HASH3_REACH))
        {
            const unsigned long long length = zstd_libzstd_count(in, ip, index3 - ZSTD_LIBZSTD_START, end);
            if (length >= 3ULL)
            {
                best = length;
                found[0].off_base = (current - index3) + ZSTD_REPEATS;
                // Explicit cast takes a match of one block at most, which 32 bits hold
                found[0].length = (unsigned int)length;
                count = 1u;
                // the longest match there can be: the tree takes no place at `ip`
                if ((length > sufficient) || ((ip + length) == end))
                {
                    f->next_to_update = current + 1u;
                    return 1u;
                }
            }
        }
    }
    const unsigned int key = zstd_libzstd_hash(&in[ip], f->hash_log, zstd_libzstd_search_match(f));
    const unsigned int mask = (1u << (f->chain_log - 1u)) - 1u;
    const unsigned int low = (mask >= current) ? 0u : (current - mask);
    unsigned int *const tree = f->chain;
    unsigned int index = f->hash_long[key];
    unsigned int dropped = 0u;
    unsigned int *smaller = &tree[2u * (current & mask)];
    unsigned int *larger = smaller + 1;
    unsigned int match_end = current + 9u;
    unsigned long long common_smaller = 0ULL;
    unsigned long long common_larger = 0ULL;
    f->hash_long[key] = current;
    for (unsigned int compares = 1u << f->search_log; (compares > 0u) && (index >= floor); compares -= 1u)
    {
        unsigned int *const next = &tree[2u * (index & mask)];
        const unsigned long long match = index - ZSTD_LIBZSTD_START;
        unsigned long long length = (common_smaller < common_larger) ? common_smaller : common_larger;
        length += zstd_libzstd_count(in, ip + length, match + length, end);
        if (length > best)
        {
            // Explicit casts take a match of one block at most, which 32 bits hold
            match_end = (length > (match_end - index)) ? (index + (unsigned int)length) : match_end;
            best = length;
            found[count].off_base = (current - index) + ZSTD_REPEATS;
            found[count].length = (unsigned int)length;
            count += 1u;
            // a match past the table of the parse, or to the end of the block, ends the walk
            if ((length > ZSTD_LIBZSTD_OPT_NUM) || ((ip + length) == end))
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
    return count;
}

// ZSTD_btGetAllMatches: the matches at `ip`, after each place before it goes in the tree. A place that the tree
// skipped finds none
static unsigned int zstd_libzstd_matches_found(ZstdLibzstdFrame *f, unsigned int *next3, unsigned long long ip,
                                               unsigned long long end, const unsigned int *rep, unsigned int ll0,
                                               unsigned int least)
{
    const unsigned int current = (unsigned int)ip + ZSTD_LIBZSTD_START;
    if (current < f->next_to_update)
    {
        return 0u;
    }
    // ZSTD_updateTree_internal
    for (unsigned int index = f->next_to_update; index < current;)
    {
        index += zstd_libzstd_tree_inserted(f, index, end, current);
    }
    f->next_to_update = current;
    return zstd_libzstd_matches_sorted(f, next3, ip, end, rep, ll0, least);
}

// ZSTD_ldm_gearTab: the value that the gear hash of the long distance search adds for each byte
static const unsigned long long zstd_libzstd_gear[256] = {
    0xf5b8f72c5f77775cULL, 0x84935f266b7ac412ULL, 0xb647ada9ca730cccULL, 0xb065bb4b114fb1deULL, 0x34584e7e8c3a9fd0ULL,
    0x4e97e17c6ae26b05ULL, 0x3a03d743bc99a604ULL, 0xcecd042422c4044fULL, 0x76de76c58524259eULL, 0x9c8528f65badeacaULL,
    0x86563706e2097529ULL, 0x2902475fa375d889ULL, 0xafb32a9739a5ebe6ULL, 0xce2714da3883e639ULL, 0x21eaf821722e69eULL,
    0x37b628620b628ULL,    0x49a8d455d88caf5ULL,  0x8556d711e6958140ULL, 0x4f7ae74fc605c1fULL,  0x829f0c3468bd3a20ULL,
    0x4ffdc885c625179eULL, 0x8473de048a3daf1bULL, 0x51008822b05646b2ULL, 0x69d75d12b2d1cc5fULL, 0x8c9d4a19159154bcULL,
    0xc3cc10f4abbd4003ULL, 0xd06ddc1cecb97391ULL, 0xbe48e6e7ed80302eULL, 0x3481db31cee03547ULL, 0xacc3f67cdaa1d210ULL,
    0x65cb771d8c7f96ccULL, 0x8eb27177055723ddULL, 0xc789950d44cd94beULL, 0x934feadc3700b12bULL, 0x5e485f11edbdf182ULL,
    0x1e2e2a46fd64767aULL, 0x2969ca71d82efa7cULL, 0x9d46e9935ebbba2eULL, 0xe056b67e05e6822bULL, 0x94d73f55739d03a0ULL,
    0xcd7010bdb69b5a03ULL, 0x455ef9fcd79b82f4ULL, 0x869cb54a8749c161ULL, 0x38d1a4fa6185d225ULL, 0xb475166f94bbe9bbULL,
    0xa4143548720959f1ULL, 0x7aed4780ba6b26baULL, 0xd0ce264439e02312ULL, 0x84366d746078d508ULL, 0xa8ce973c72ed17beULL,
    0x21c323a29a430b01ULL, 0x9962d617e3af80eeULL, 0xab0ce91d9c8cf75bULL, 0x530e8ee6d19a4dbcULL, 0x2ef68c0cf53f5d72ULL,
    0xc03a681640a85506ULL, 0x496e4e9f9c310967ULL, 0x78580472b59b14a0ULL, 0x273824c23b388577ULL, 0x66bf923ad45cb553ULL,
    0x47ae1a5a2492ba86ULL, 0x35e304569e229659ULL, 0x4765182a46870b6fULL, 0x6cbab625e9099412ULL, 0xddac9a2e598522c1ULL,
    0x7172086e666624f2ULL, 0xdf5003ca503b7837ULL, 0x88c0c1db78563d09ULL, 0x58d51865acfc289dULL, 0x177671aec65224f1ULL,
    0xfb79d8a241e967d7ULL, 0x2be1e101cad9a49aULL, 0x6625682f6e29186bULL, 0x399553457ac06e50ULL, 0x35dffb4c23abb74ULL,
    0x429db2591f54aadeULL, 0xc52802a8037d1009ULL, 0x6acb27381f0b25f3ULL, 0xf45e2551ee4f823bULL, 0x8b0ea2d99580c2f7ULL,
    0x3bed519cbcb4e1e1ULL, 0xff452823dbb010aULL,  0x9d42ed614f3dd267ULL, 0x5b9313c06257c57bULL, 0xa114b8008b5e1442ULL,
    0xc1fe311c11c13d4bULL, 0x66e8763ea34c5568ULL, 0x8b982af1c262f05dULL, 0xee8876faaa75fbb7ULL, 0x8a62a4d0d172bb2aULL,
    0xc13d94a3b7449a97ULL, 0x6dbbba9dc15d037cULL, 0xc786101f1d92e0f1ULL, 0xd78681a907a0b79bULL, 0xf61aaf2962c9abb9ULL,
    0x2cfd16fcd3cb7ad9ULL, 0x868c5b6744624d21ULL, 0x25e650899c74ddd7ULL, 0xba042af4a7c37463ULL, 0x4eb1a539465a3ecaULL,
    0xbe09dbf03b05d5caULL, 0x774e5a362b5472baULL, 0x47a1221229d183cdULL, 0x504b0ca18ef5a2dfULL, 0xdffbdfbde2456eb9ULL,
    0x46cd2b2fbee34634ULL, 0xf2aef8fe819d98c3ULL, 0x357f5276d4599d61ULL, 0x24a5483879c453e3ULL, 0x88026889192b4b9ULL,
    0x28da96671782dbecULL, 0x4ef37c40588e9aaaULL, 0x8837b90651bc9fb3ULL, 0xc164f741d3f0e5d6ULL, 0xbc135a0a704b70baULL,
    0x69cd868f7622adaULL,  0xbc37ba89e0b9c0abULL, 0x47c14a01323552f6ULL, 0x4f00794bacee98bbULL, 0x7107de7d637a69d5ULL,
    0x88af793bb6f2255eULL, 0xf3c6466b8799b598ULL, 0xc288c616aa7f3b59ULL, 0x81ca63cf42fca3fdULL, 0x88d85ace36a2674bULL,
    0xd056bd3792389e7ULL,  0xe55c396c4e9dd32dULL, 0xbefb504571e6c0a6ULL, 0x96ab32115e91e8ccULL, 0xbf8acb18de8f38d1ULL,
    0x66dae58801672606ULL, 0x833b6017872317fbULL, 0xb87c16f2d1c92864ULL, 0xdb766a74e58b669cULL, 0x89659f85c61417beULL,
    0xc8daad856011ea0cULL, 0x76a4b565b6fe7eaeULL, 0xa469d085f6237312ULL, 0xaaf0365683a3e96cULL, 0x4dbb746f8424f7b8ULL,
    0x638755af4e4acc1ULL,  0x3d7807f5bde64486ULL, 0x17be6d8f5bbb7639ULL, 0x903f0cd44dc35dcULL,  0x67b672eafdf1196cULL,
    0xa676ff93ed4c82f1ULL, 0x521d1004c5053d9dULL, 0x37ba9ad09ccc9202ULL, 0x84e54d297aacfb51ULL, 0xa0b4b776a143445ULL,
    0x820d471e20b348eULL,  0x1874383cb83d46dcULL, 0x97edeec7a1efe11cULL, 0xb330e50b1bdc42aaULL, 0x1dd91955ce70e032ULL,
    0xa514cdb88f2939d5ULL, 0x2791233fd90db9d3ULL, 0x7b670a4cc50f7a9bULL, 0x77c07d2a05c6dfa5ULL, 0xe3778b6646d0a6faULL,
    0xb39c8eda47b56749ULL, 0x933ed448addbef28ULL, 0xaf846af6ab7d0bf4ULL, 0xe5af208eb666e49ULL,  0x5e6622f73534cd6aULL,
    0x297daeca42ef5b6eULL, 0x862daef3d35539a6ULL, 0xe68722498f8e1ea9ULL, 0x981c53093dc0d572ULL, 0xfa09b0bfbf86fbf5ULL,
    0x30b1e96166219f15ULL, 0x70e7d466bdc4fb83ULL, 0x5a66736e35f2a8e9ULL, 0xcddb59d2b7c1baefULL, 0xd6c7d247d26d8996ULL,
    0xea4e39eac8de1ba3ULL, 0x539c8bb19fa3aff2ULL, 0x9f90e4c5fd508d8ULL,  0xa34e5956fbaf3385ULL, 0x2e2f8e151d3ef375ULL,
    0x173691e9b83faec1ULL, 0xb85a8d56bf016379ULL, 0x8382381267408ae3ULL, 0xb90f901bbdc0096dULL, 0x7c6ad32933bcec65ULL,
    0x76bb5e2f2c8ad595ULL, 0x390f851a6cf46d28ULL, 0xc3e6064da1c2da72ULL, 0xc52a0c101cfa5389ULL, 0xd78eaf84a3fbc530ULL,
    0x3781b9e2288b997eULL, 0x73c2f6dea83d05c4ULL, 0x4228e364c5b5ed7ULL,  0x9d7a3edf0da43911ULL, 0x8edcfeda24686756ULL,
    0x5e7667a7b7a9b3a1ULL, 0x4c4f389fa143791dULL, 0xb08bc1023da7cddcULL, 0x7ab4be3ae529b1ccULL, 0x754e6132dbe74ff9ULL,
    0x71635442a839df45ULL, 0x2f6fb1643fbe52deULL, 0x961e0a42cf7a8177ULL, 0xf3b45d83d89ef2eaULL, 0xee3de4cf4a6e3e9bULL,
    0xcd6848542c3295e7ULL, 0xe4cee1664c78662fULL, 0x9947548b474c68c4ULL, 0x25d73777a5ed8b0bULL, 0xc915b1d636b7fcULL,
    0x21c2ba75d9b0d2daULL, 0x5f6b5dcf608a64a1ULL, 0xdcf333255ff9570cULL, 0x633b922418ced4eeULL, 0xc136dde0b004b34aULL,
    0x58cc83b05d4b2f5aULL, 0x5eb424dda28e42d2ULL, 0x62df47369739cd98ULL, 0xb4e0b42485e4ce17ULL, 0x16e1f0c1f9a8d1e7ULL,
    0x8ec3916707560ebfULL, 0x62ba6e2df2cc9db3ULL, 0xcbf9f4ff77d83a16ULL, 0x78d9d7d07d2bbcc4ULL, 0xef554ce1e02c41f4ULL,
    0x8d7581127eccf94dULL, 0xa9b53336cb3c8a05ULL, 0x38c42c0bf45c4f91ULL, 0x640893cdf4488863ULL, 0x80ec34bc575ea568ULL,
    0x39f324f5b48eaa40ULL, 0xe9d9ed1f8eff527fULL, 0x9224fc058cc5a214ULL, 0xbaba00b04cfe7741ULL, 0x309a9f120fcf52afULL,
    0xa558f3ec65626212ULL, 0x424bec8b7adabe2fULL, 0x41622513a6aea433ULL, 0xb88da2d5324ca798ULL, 0xd287733b245528a4ULL,
    0x9a44697e6d68aec3ULL, 0x7b1093be2f49bb28ULL, 0x50bbec632e3d8aadULL, 0x6cd90723e1ea8283ULL, 0x897b9e7431b02bf3ULL,
    0x219efdcb338a7047ULL, 0x3b0311f0a27c0656ULL, 0xdb17bf91c0db96e7ULL, 0x8cd4fd6b4e85a5b2ULL, 0xfab071054ba6409dULL,
    0x40d6fe831fa9dfd9ULL, 0xaf358debad7d791eULL, 0xeb8d0e25a65e3e58ULL, 0xbbcbd3df14e08580ULL, 0xcf751f27ecdab2bULL,
    0x2b4da14f2613d8f4ULL};

// ZSTD_ldm_insertEntry: `entry` into the bucket of `hash`, at the next place of the bucket, which then moves on
static void zstd_libzstd_ldm_put(ZstdLibzstdFrame *f, unsigned int hash, ZstdLibzstdLdmEntry entry)
{
    unsigned char *const next = &f->ldm_buckets[hash];
    const unsigned int place = *next;
    f->ldm_table[((unsigned long long)hash << f->ldm_bucket_log) + place] = entry;
    *next = (unsigned char)((place + 1u) & ((1u << f->ldm_bucket_log) - 1u));
}

// ZSTD_ldm_countBackwardsMatch: the bytes that match back from `at` and `match`, not past `anchor` or `floor`
static unsigned long long zstd_libzstd_ldm_back(const unsigned char *in, unsigned long long at,
                                                unsigned long long anchor, unsigned long long match,
                                                unsigned long long floor)
{
    unsigned long long length = 0ULL;
    while ((at > anchor) && (match > floor) && (in[at - 1ULL] == in[match - 1ULL]))
    {
        at -= 1ULL;
        match -= 1ULL;
        length += 1ULL;
    }
    return length;
}

// ZSTD_ldm_generateSequences with no dictionary: the long matches of the block from `start` of `size` bytes, into
// `ldm_matches`. A block of libzstd is one chunk of the search. The window first moves its floor up to the block's end
// less the window (ZSTD_window_enforceMaxDist).
//
// ZSTD_ldm_gear_reset writes no hash back, and so the hash goes on from its seed. Each cut of the hash names a key, the
// bytes before the cut. The search tries each entry of the key's bucket whose checksum is the key's. The longest match
// forward and back wins, where its forward part holds a key at least. Each key then goes into the table. A match that
// ends past the hashed bytes moves the hash to its end
static void zstd_libzstd_ldm_found(ZstdLibzstdFrame *f, unsigned long long start, unsigned long long size)
{
    const unsigned char *const in = f->in;
    const unsigned long long end = start + size;
    const unsigned long long reach = 1ULL << f->window_log;
    if ((end + ZSTD_LIBZSTD_START) > reach)
    {
        // Explicit cast takes an index below INPUT_MAX, which 32 bits hold
        const unsigned int low = (unsigned int)(end + ZSTD_LIBZSTD_START - reach);
        f->ldm_low = (low > f->ldm_low) ? low : f->ldm_low;
    }
    f->ldm_count = 0u;
    const unsigned int least = f->ldm_least;
    if (size < least)
    {
        return;
    }
    const unsigned long long floor = f->ldm_low - ZSTD_LIBZSTD_START;
    const unsigned long long limit = end - ZSTD_LIBZSTD_HASH_READ;
    const unsigned int entries = 1u << f->ldm_bucket_log;
    const unsigned long long hash_mask = (1ULL << (f->ldm_hash_log - f->ldm_bucket_log)) - 1ULL;
    unsigned long long rolling = 0xFFFFFFFFULL;
    unsigned long long anchor = start;
    unsigned long long ip = start + least;
    while (ip < limit)
    {
        // ZSTD_ldm_gear_feed: the cuts in the bytes from `ip`, 64 at most. Each byte is a step of the hash
        unsigned int cuts[ZSTD_LIBZSTD_LDM_BATCH];
        unsigned int cut_count = 0u;
        unsigned long long hashed = 0ULL;
        while (((ip + hashed) < limit) && (cut_count < ZSTD_LIBZSTD_LDM_BATCH))
        {
            rolling = (rolling << 1u) + zstd_libzstd_gear[in[ip + hashed]];
            hashed += 1ULL;
            if ((rolling & f->ldm_stop) == 0ULL)
            {
                // Explicit cast takes a count of the bytes of one block at most, which 32 bits hold
                cuts[cut_count] = (unsigned int)hashed;
                cut_count += 1u;
            }
        }
        for (unsigned int cut = 0u; cut < cut_count; cut += 1u)
        {
            const unsigned long long split = ip + cuts[cut] - least;
            const unsigned long long checked = zstd_xxh64(&in[split], least);
            // Explicit casts take the low bits of the hash under the table's mask, and its high 32 bits
            const unsigned int hash = (unsigned int)(checked & hash_mask);
            const ZstdLibzstdLdmEntry fresh = {(unsigned int)split + ZSTD_LIBZSTD_START,
                                               (unsigned int)(checked >> 32u)};
            if (split < anchor)
            {
                zstd_libzstd_ldm_put(f, hash, fresh);
                continue;
            }
            const ZstdLibzstdLdmEntry *const bucket = &f->ldm_table[(unsigned long long)hash << f->ldm_bucket_log];
            unsigned long long best = 0ULL;
            unsigned long long best_forward = 0ULL;
            unsigned long long best_back = 0ULL;
            unsigned int best_offset = 0u;
            for (unsigned int entry = 0u; entry < entries; entry += 1u)
            {
                if ((bucket[entry].checksum != fresh.checksum) || (bucket[entry].offset <= f->ldm_low))
                {
                    continue;
                }
                const unsigned long long match = bucket[entry].offset - ZSTD_LIBZSTD_START;
                const unsigned long long forward = zstd_libzstd_count(in, split, match, end);
                if (forward < least)
                {
                    continue;
                }
                const unsigned long long back = zstd_libzstd_ldm_back(in, split, anchor, match, floor);
                if ((forward + back) > best)
                {
                    best = forward + back;
                    best_forward = forward;
                    best_back = back;
                    best_offset = bucket[entry].offset;
                }
            }
            // libzstd gives an error where its store is full. Each match holds a key of the block at least. The store
            // holds the block's bytes over the key's bytes, and so it never fills
            if ((best == 0ULL) || (f->ldm_count == f->ldm_room))
            {
                zstd_libzstd_ldm_put(f, hash, fresh);
                continue;
            }
            ZstdLibzstdLdmMatch *const kept = &f->ldm_matches[f->ldm_count];
            // Explicit casts take counts of one block at most, which 32 bits hold
            kept->literal_length = (unsigned int)(split - best_back - anchor);
            kept->match_length = (unsigned int)best;
            kept->offset = fresh.offset - best_offset;
            f->ldm_count += 1u;
            zstd_libzstd_ldm_put(f, hash, fresh);
            anchor = split + best_forward;
            if (anchor > (ip + hashed))
            {
                ip = anchor - hashed;
                break;
            }
        }
        ip += hashed;
    }
}

// ZSTD_optLdm_skipRawSeqStoreBytes: the parse's cursor over the long matches, `count` bytes on
static void zstd_libzstd_ldm_skipped(ZstdLibzstdFrame *f, unsigned int count)
{
    unsigned int at = f->ldm_into + count;
    while ((at != 0u) && (f->ldm_at < f->ldm_count))
    {
        const unsigned int whole = f->ldm_matches[f->ldm_at].literal_length + f->ldm_matches[f->ldm_at].match_length;
        if (at < whole)
        {
            f->ldm_into = at;
            break;
        }
        at -= whole;
        f->ldm_at += 1u;
    }
    if ((at == 0u) || (f->ldm_at == f->ldm_count))
    {
        f->ldm_into = 0u;
    }
}

// ZSTD_opt_getNextMatchAndUpdateSeqStore: the next long match from `current`, with `remaining` bytes of the block
// left. A match that starts past the block gives none, and one that ends past it stops at the block's end
static void zstd_libzstd_ldm_next(ZstdLibzstdFrame *f, unsigned int current, unsigned int remaining)
{
    if (f->ldm_at >= f->ldm_count)
    {
        f->ldm_start = ZSTD_LIBZSTD_LDM_NONE;
        f->ldm_end = ZSTD_LIBZSTD_LDM_NONE;
        return;
    }
    const ZstdLibzstdLdmMatch next = f->ldm_matches[f->ldm_at];
    const unsigned int block_end = current + remaining;
    const unsigned int literals = (f->ldm_into < next.literal_length) ? (next.literal_length - f->ldm_into) : 0u;
    const unsigned int bytes =
        (literals == 0u) ? (next.match_length - (f->ldm_into - next.literal_length)) : next.match_length;
    if (literals >= remaining)
    {
        f->ldm_start = ZSTD_LIBZSTD_LDM_NONE;
        f->ldm_end = ZSTD_LIBZSTD_LDM_NONE;
        zstd_libzstd_ldm_skipped(f, remaining);
        return;
    }
    f->ldm_start = current + literals;
    f->ldm_end = f->ldm_start + bytes;
    f->ldm_offset = next.offset;
    if (f->ldm_end > block_end)
    {
        f->ldm_end = block_end;
        zstd_libzstd_ldm_skipped(f, block_end - current);
    }
    else
    {
        zstd_libzstd_ldm_skipped(f, literals + bytes);
    }
}

// The parse's cursor at the start of a block of `size` bytes (ZSTD_optLdm_t)
static void zstd_libzstd_ldm_begun(ZstdLibzstdFrame *f, unsigned int size)
{
    f->ldm_at = 0u;
    f->ldm_into = 0u;
    f->ldm_start = 0u;
    f->ldm_end = 0u;
    f->ldm_offset = 0u;
    zstd_libzstd_ldm_next(f, 0u, size);
}

// ZSTD_optLdm_processMatchCandidate, then ZSTD_optLdm_maybeAddMatch: the `count` matches of the parse at place
// `current` of the block, and the long match there where it holds `least` bytes. It goes last where it is longer than
// each match. Once the cursor passes the last long match, the parse takes none. The answer is the count of the matches
static unsigned int zstd_libzstd_ldm_added(ZstdLibzstdFrame *f, unsigned int count, unsigned int current,
                                           unsigned int remaining, unsigned int least)
{
    if (f->ldm_at >= f->ldm_count)
    {
        return count;
    }
    if (current >= f->ldm_end)
    {
        if (current > f->ldm_end)
        {
            zstd_libzstd_ldm_skipped(f, current - f->ldm_end);
        }
        zstd_libzstd_ldm_next(f, current, remaining);
    }
    if ((current < f->ldm_start) || (current >= f->ldm_end) || ((f->ldm_end - current) < least))
    {
        return count;
    }
    const unsigned int length = f->ldm_end - current;
    if ((count == 0u) || ((length > f->found[count - 1u].length) && (count < ZSTD_LIBZSTD_OPT_NUM)))
    {
        f->found[count].length = length;
        f->found[count].off_base = f->ldm_offset + ZSTD_REPEATS;
        return count + 1u;
    }
    return count;
}

// The matches of the parse at `ip` in the block from `start`: those of its tree, then the long match there. 1.5.7 holds
// the long match to the parse's least match, and each release before it to 3 bytes (MINMATCH)
static unsigned int zstd_libzstd_matches_taken(ZstdLibzstdFrame *f, unsigned long long start, unsigned int *next3,
                                               unsigned long long ip, unsigned long long end, const unsigned int *rep,
                                               unsigned int ll0, unsigned int least)
{
    const unsigned int count = zstd_libzstd_matches_found(f, next3, ip, end, rep, ll0, least);
    const unsigned int long_least = (f->release == ZSTD_LIBZSTD_RELEASE_157) ? least : 3u;
    // Explicit casts take places of one block at most, which 32 bits hold
    return zstd_libzstd_ldm_added(f, count, (unsigned int)(ip - start), (unsigned int)(end - ip), long_least);
}

// The prices of the first matches of a stretch of the parse at `ip`, from place 1 to the end of the longest. The
// places before the least match take no match. The answer is the last place
static unsigned int zstd_libzstd_optimal_first(ZstdLibzstdFrame *f, unsigned int count, unsigned int least)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdFound *const found = f->found;
    const ZstdLibzstdPrices *const p = &f->prices;
    unsigned int pos = 1u;
    for (; pos < least; pos += 1u)
    {
        opt[pos].price = ZSTD_LIBZSTD_PRICE_MAX;
        opt[pos].match_length = 0u;
        opt[pos].literal_length = opt[0].literal_length + pos;
    }
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        for (; pos <= found[at].length; pos += 1u)
        {
            opt[pos].match_length = pos;
            opt[pos].off_base = found[at].off_base;
            opt[pos].literal_length = 0u;
            opt[pos].price = opt[0].price + zstd_libzstd_match_price(p, found[at].off_base, pos) +
                             zstd_libzstd_literal_length_price(p, 0u);
        }
    }
    opt[pos].price = ZSTD_LIBZSTD_PRICE_MAX;
    return pos - 1u;
}

// The place `cur` takes one literal more where that costs no more than its own path. Where a match ended there, at
// level 2 the next place may take that match and one literal. Then a match that ends at `cur` moves the repeat
// offsets. The answer is the last place
static unsigned int zstd_libzstd_optimal_literal(ZstdLibzstdFrame *f, unsigned long long ip, unsigned long long end,
                                                 unsigned int cur, unsigned int last_pos)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdPrices *const p = &f->prices;
    const unsigned char *const in = f->in;
    const unsigned int literal_length = opt[cur - 1u].literal_length + 1u;
    const int price = opt[cur - 1u].price + zstd_libzstd_literal_price(p, in[ip + cur - 1u]) +
                      zstd_libzstd_literal_length_step(p, literal_length);
    if (price <= opt[cur].price)
    {
        const ZstdLibzstdStretch previous = opt[cur];
        opt[cur] = opt[cur - 1u];
        opt[cur].literal_length = literal_length;
        opt[cur].price = price;
        if ((p->level >= 1u) && (previous.literal_length == 0u) && (zstd_libzstd_literal_length_step(p, 1u) < 0) &&
            ((ip + cur) < end))
        {
            const int next_literal = zstd_libzstd_literal_price(p, in[ip + cur]);
            const int with_one = previous.price + next_literal + zstd_libzstd_literal_length_step(p, 1u);
            const int with_more = price + next_literal + zstd_libzstd_literal_length_step(p, literal_length + 1u);
            if ((with_one < with_more) && (with_one < opt[cur + 1u].price))
            {
                const unsigned int before = cur - previous.match_length;
                opt[cur + 1u] = previous;
                EMBED_CALL(memor.cpy, MemoriaCfg, .dst = opt[cur + 1u].rep, .src = opt[before].rep,
                           .bytes = EMBED_SIZEOF(opt[before].rep));
                zstd_libzstd_repeats_moved(opt[cur + 1u].rep, previous.off_base,
                                           (opt[before].literal_length == 0u) ? 1u : 0u);
                opt[cur + 1u].literal_length = 1u;
                opt[cur + 1u].price = with_one;
                last_pos = (last_pos < (cur + 1u)) ? (cur + 1u) : last_pos;
            }
        }
    }
    if (opt[cur].literal_length == 0u)
    {
        const unsigned int before = cur - opt[cur].match_length;
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = opt[cur].rep, .src = opt[before].rep,
                   .bytes = EMBED_SIZEOF(opt[before].rep));
        zstd_libzstd_repeats_moved(opt[cur].rep, opt[cur].off_base, (opt[before].literal_length == 0u) ? 1u : 0u);
    }
    return last_pos;
}

// The prices of the matches at place `cur` of the stretch at `ip`, each length from the longest down. A place past
// the last one before takes the match, and so does one where the match costs less. Level 0 stops at the first match
// that costs no less. The answer is the last place
static unsigned int zstd_libzstd_optimal_matched(ZstdLibzstdFrame *f, unsigned int count, unsigned int cur,
                                                 unsigned int last_pos, unsigned int least)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdFound *const found = f->found;
    const ZstdLibzstdPrices *const p = &f->prices;
    const int base_price = opt[cur].price + zstd_libzstd_literal_length_price(p, 0u);
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        const unsigned int first = (at > 0u) ? (found[at - 1u].length + 1u) : least;
        for (unsigned int length = found[at].length; length >= first; length -= 1u)
        {
            const unsigned int pos = cur + length;
            const int price = base_price + zstd_libzstd_match_price(p, found[at].off_base, length);
            if ((pos > last_pos) || (price < opt[pos].price))
            {
                // each empty place before the match takes the price of no path, and no match ends there
                while (last_pos < pos)
                {
                    last_pos += 1u;
                    opt[last_pos].price = ZSTD_LIBZSTD_PRICE_MAX;
                    opt[last_pos].literal_length = 1u;
                }
                opt[pos].match_length = length;
                opt[pos].off_base = found[at].off_base;
                opt[pos].literal_length = 0u;
                opt[pos].price = price;
            }
            else if (p->level == 0u)
            {
                break;
            }
        }
    }
    opt[last_pos + 1u].price = ZSTD_LIBZSTD_PRICE_MAX;
    return last_pos;
}

// The shortest path of the stretch at `ip` into the sequences, from its last match `last` back to its start. The
// match starts at place `cur`. `rep` takes the repeat offsets at the end of the path. The answer is the new anchor
static unsigned long long zstd_libzstd_optimal_stored(ZstdLibzstdFrame *f, unsigned int *rep, ZstdLibzstdStretch last,
                                                      unsigned int cur, unsigned long long anchor)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    if (last.literal_length == 0u)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = rep, .src = opt[cur].rep, .bytes = EMBED_SIZEOF(last.rep));
        zstd_libzstd_repeats_moved(rep, last.off_base, (opt[cur].literal_length == 0u) ? 1u : 0u);
    }
    else
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = rep, .src = last.rep, .bytes = EMBED_SIZEOF(last.rep));
        cur -= last.literal_length;
    }
    // The path goes into the table back from place `cur` + 2, over the places that it read. Each stretch becomes a
    // sequence: the literals before a match, then the match. The literals after the last match stay for the next
    // stretch
    const unsigned int store_end = cur + 2u;
    unsigned int store_start = store_end;
    unsigned int stretch_pos = cur;
    opt[store_end] = last;
    ZstdLibzstdStretch next = opt[stretch_pos];
    opt[store_start].literal_length = next.literal_length;
    while (next.match_length != 0u)
    {
        store_start -= 1u;
        opt[store_start] = next;
        stretch_pos -= next.literal_length + next.match_length;
        next = opt[stretch_pos];
        opt[store_start].literal_length = next.literal_length;
    }
    for (unsigned int at = store_start; at <= store_end; at += 1u)
    {
        const ZstdLibzstdStretch one = opt[at];
        zstd_libzstd_prices_counted(f, one.literal_length, anchor, one.off_base, one.match_length);
        zstd_libzstd_stored(f, one.literal_length, anchor, one.off_base, one.match_length);
        anchor += (unsigned long long)one.literal_length + one.match_length;
    }
    zstd_libzstd_prices_based(&f->prices);
    return anchor;
}

// ZSTD_compressBlock_opt_generic with no dictionary: the sequences of the block from `start` of `size` bytes, its
// repeat offsets in `rep`. From each place with a match, the parse weighs the prices of the paths to each place past
// it. A match past the target length, or past the table, ends the stretch. The shortest path to its end becomes
// sequences. The answer is the literals the block ends with
static unsigned long long zstd_libzstd_optimal(ZstdLibzstdFrame *f, unsigned int *rep, unsigned long long start,
                                               unsigned long long size)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdFound *const found = f->found;
    const ZstdLibzstdPrices *const p = &f->prices;
    const unsigned long long end = start + size;
    const unsigned int sufficient =
        (f->target_length < (ZSTD_LIBZSTD_OPT_NUM - 1u)) ? f->target_length : (ZSTD_LIBZSTD_OPT_NUM - 1u);
    const unsigned int least = (f->min_match == 3u) ? 3u : 4u;
    const unsigned long long prefix = f->dict_limit - ZSTD_LIBZSTD_START;
    unsigned int next3 = f->next_to_update;
    unsigned long long anchor = start;
    unsigned long long ip = start + ((start == prefix) ? 1ULL : 0ULL);
    ZstdLibzstdStretch last;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &last, .bytes = EMBED_SIZEOF(last), .val = 0);
    zstd_libzstd_prices_begun(f, start, size);
    // Explicit cast takes the bytes of one block at most, which 32 bits hold
    zstd_libzstd_ldm_begun(f, (unsigned int)size);
    // the last match starts 8 bytes before the end of the block at most
    while ((ip + 8ULL) < end)
    {
        // Explicit cast takes literals of one block at most, which 32 bits hold
        const unsigned int literal_length = (unsigned int)(ip - anchor);
        const unsigned int count =
            zstd_libzstd_matches_taken(f, start, &next3, ip, end, rep, (literal_length == 0u) ? 1u : 0u, least);
        if (count == 0u)
        {
            ip += 1ULL;
            continue;
        }
        opt[0].match_length = 0u;
        opt[0].literal_length = literal_length;
        opt[0].price = zstd_libzstd_literal_length_price(p, literal_length);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = opt[0].rep, .src = rep, .bytes = EMBED_SIZEOF(opt[0].rep));
        unsigned int cur = 0u;
        unsigned int last_pos = 0u;
        unsigned int ended = 0u;
        if (found[count - 1u].length > sufficient)
        {
            last.literal_length = 0u;
            last.match_length = found[count - 1u].length;
            last.off_base = found[count - 1u].off_base;
            last_pos = last.match_length;
            ended = 1u;
        }
        else
        {
            last_pos = zstd_libzstd_optimal_first(f, count, least);
        }
        for (cur = (ended != 0u) ? 0u : 1u; (ended == 0u) && (cur <= last_pos); cur += 1u)
        {
            const unsigned long long inr = ip + cur;
            last_pos = zstd_libzstd_optimal_literal(f, ip, end, cur, last_pos);
            if ((inr + 8ULL) > end)
            {
                continue;
            }
            if (cur == last_pos)
            {
                break;
            }
            // Level 0 skips a place whose next place costs no more than half a bit past it. Explicit cast takes half
            // the cost of a bit, which int holds
            if ((p->level == 0u) && (opt[cur + 1u].price <= (opt[cur].price + (int)(ZSTD_LIBZSTD_BIT_COST / 2u))))
            {
                continue;
            }
            const unsigned int more = zstd_libzstd_matches_taken(f, start, &next3, inr, end, opt[cur].rep,
                                                                 (opt[cur].literal_length == 0u) ? 1u : 0u, least);
            if (more == 0u)
            {
                continue;
            }
            const unsigned int longest = found[more - 1u].length;
            if ((longest > sufficient) || ((cur + longest) >= ZSTD_LIBZSTD_OPT_NUM) || ((inr + longest) >= end))
            {
                last.match_length = longest;
                last.off_base = found[more - 1u].off_base;
                last.literal_length = 0u;
                last_pos = cur + longest;
                ended = 1u;
                break;
            }
            last_pos = zstd_libzstd_optimal_matched(f, more, cur, last_pos, least);
        }
        if (ended == 0u)
        {
            last = opt[last_pos];
            cur = last_pos - last.match_length;
        }
        // all matches became literals: the parse goes on past them
        if (last.match_length == 0u)
        {
            ip += last_pos;
            continue;
        }
        anchor = zstd_libzstd_optimal_stored(f, rep, last, cur, anchor);
        ip = anchor;
    }
    return end - anchor;
}

// The prices of the first matches of the parse of 1.5.5 at `ip`, each place a sequence of the literals before `ip` and
// one match. The places before the least match take no price. The answer is the last place
static unsigned int zstd_libzstd_sequences_first(ZstdLibzstdFrame *f, unsigned int count, unsigned int least)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdFound *const found = f->found;
    const ZstdLibzstdPrices *const p = &f->prices;
    const int literals_price = opt[0].price + zstd_libzstd_literal_length_price(p, 0u);
    unsigned int pos = 1u;
    for (; pos < least; pos += 1u)
    {
        opt[pos].price = ZSTD_LIBZSTD_PRICE_MAX;
    }
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        for (; pos <= found[at].length; pos += 1u)
        {
            opt[pos].match_length = pos;
            opt[pos].off_base = found[at].off_base;
            opt[pos].literal_length = opt[0].literal_length;
            opt[pos].price = literals_price + zstd_libzstd_match_price(p, found[at].off_base, pos);
        }
    }
    return pos - 1u;
}

// The place `cur` of the parse of 1.5.5 takes one literal more where that costs no more than its own sequence. Then
// it takes its repeat offsets: after its match, or as the place before it
static void zstd_libzstd_sequences_literal(ZstdLibzstdFrame *f, unsigned long long ip, unsigned int cur)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdPrices *const p = &f->prices;
    const unsigned int literal_length = (opt[cur - 1u].match_length == 0u) ? (opt[cur - 1u].literal_length + 1u) : 1u;
    const int price = opt[cur - 1u].price + zstd_libzstd_literal_price(p, f->in[ip + cur - 1u]) +
                      zstd_libzstd_literal_length_step(p, literal_length);
    if (price <= opt[cur].price)
    {
        opt[cur].match_length = 0u;
        opt[cur].off_base = 0u;
        opt[cur].literal_length = literal_length;
        opt[cur].price = price;
    }
    const unsigned int before = cur - ((opt[cur].match_length != 0u) ? opt[cur].match_length : 1u);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = opt[cur].rep, .src = opt[before].rep, .bytes = EMBED_SIZEOF(opt[cur].rep));
    if (opt[cur].match_length != 0u)
    {
        zstd_libzstd_repeats_moved(opt[cur].rep, opt[cur].off_base, (opt[cur].literal_length == 0u) ? 1u : 0u);
    }
}

// The prices of the matches at place `cur` of the parse of 1.5.5, after `literals` literals. Each length goes from
// the longest down, as in zstd_libzstd_optimal_matched. The answer is the last place
static unsigned int zstd_libzstd_sequences_matched(ZstdLibzstdFrame *f, unsigned int count, unsigned int cur,
                                                   unsigned int last_pos, unsigned int least, unsigned int literals)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdFound *const found = f->found;
    const ZstdLibzstdPrices *const p = &f->prices;
    const int base_price = opt[cur].price + zstd_libzstd_literal_length_price(p, 0u);
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        const unsigned int first = (at > 0u) ? (found[at - 1u].length + 1u) : least;
        for (unsigned int length = found[at].length; length >= first; length -= 1u)
        {
            const unsigned int pos = cur + length;
            const int price = base_price + zstd_libzstd_match_price(p, found[at].off_base, length);
            if ((pos > last_pos) || (price < opt[pos].price))
            {
                while (last_pos < pos)
                {
                    opt[last_pos + 1u].price = ZSTD_LIBZSTD_PRICE_MAX;
                    last_pos += 1u;
                }
                opt[pos].match_length = length;
                opt[pos].off_base = found[at].off_base;
                opt[pos].literal_length = literals;
                opt[pos].price = price;
            }
            else if (p->level == 0u)
            {
                break;
            }
        }
    }
    return last_pos;
}

// The shortest path of the parse of 1.5.5 into the sequences, from its last sequence `last` back to place 0. The last
// sequence starts at place `cur`, and it can hold literals alone. `rep` takes the repeat offsets at its end. `*ip`
// takes the next place to parse. The answer is the new anchor
static unsigned long long zstd_libzstd_sequences_stored(ZstdLibzstdFrame *f, unsigned int *rep, ZstdLibzstdStretch last,
                                                        unsigned int cur, unsigned long long anchor,
                                                        unsigned long long *ip)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = rep, .src = opt[cur].rep, .bytes = EMBED_SIZEOF(last.rep));
    if (last.match_length != 0u)
    {
        zstd_libzstd_repeats_moved(rep, last.off_base, (last.literal_length == 0u) ? 1u : 0u);
    }
    // the path goes into the table back from place `cur` + 1, over the places that it read
    const unsigned int store_end = cur + 1u;
    unsigned int store_start = store_end;
    unsigned int sequence_pos = cur;
    opt[store_end] = last;
    while (sequence_pos > 0u)
    {
        const unsigned int back = opt[sequence_pos].literal_length + opt[sequence_pos].match_length;
        store_start -= 1u;
        opt[store_start] = opt[sequence_pos];
        sequence_pos = (sequence_pos > back) ? (sequence_pos - back) : 0u;
    }
    for (unsigned int at = store_start; at <= store_end; at += 1u)
    {
        const ZstdLibzstdStretch one = opt[at];
        // literals alone end the path: the next parse starts past them, and the anchor stays
        if (one.match_length == 0u)
        {
            *ip = anchor + one.literal_length;
            continue;
        }
        zstd_libzstd_prices_counted(f, one.literal_length, anchor, one.off_base, one.match_length);
        zstd_libzstd_stored(f, one.literal_length, anchor, one.off_base, one.match_length);
        anchor += (unsigned long long)one.literal_length + one.match_length;
        *ip = anchor;
    }
    zstd_libzstd_prices_based(&f->prices);
    return anchor;
}

// ZSTD_compressBlock_opt_generic of 1.5.5 with no dictionary. Each place holds a sequence, the literals
// before a match and then the match, or literals alone. The parse ends a stretch only at a match past the target
// length or past the table. The answer is the literals the block ends with
static unsigned long long zstd_libzstd_sequences_parsed(ZstdLibzstdFrame *f, unsigned int *rep,
                                                        unsigned long long start, unsigned long long size)
{
    ZstdLibzstdStretch *const opt = f->stretches;
    const ZstdLibzstdFound *const found = f->found;
    const ZstdLibzstdPrices *const p = &f->prices;
    const unsigned long long end = start + size;
    const unsigned int sufficient =
        (f->target_length < (ZSTD_LIBZSTD_OPT_NUM - 1u)) ? f->target_length : (ZSTD_LIBZSTD_OPT_NUM - 1u);
    const unsigned int least = (f->min_match == 3u) ? 3u : 4u;
    const unsigned long long prefix = f->dict_limit - ZSTD_LIBZSTD_START;
    unsigned int next3 = f->next_to_update;
    unsigned long long anchor = start;
    unsigned long long ip = start + ((start == prefix) ? 1ULL : 0ULL);
    ZstdLibzstdStretch last;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &last, .bytes = EMBED_SIZEOF(last), .val = 0);
    zstd_libzstd_prices_begun(f, start, size);
    // Explicit cast takes the bytes of one block at most, which 32 bits hold
    zstd_libzstd_ldm_begun(f, (unsigned int)size);
    while ((ip + 8ULL) < end)
    {
        // Explicit cast takes literals of one block at most, which 32 bits hold
        const unsigned int literal_length = (unsigned int)(ip - anchor);
        const unsigned int count =
            zstd_libzstd_matches_taken(f, start, &next3, ip, end, rep, (literal_length == 0u) ? 1u : 0u, least);
        if (count == 0u)
        {
            ip += 1ULL;
            continue;
        }
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = opt[0].rep, .src = rep, .bytes = EMBED_SIZEOF(opt[0].rep));
        opt[0].match_length = 0u;
        opt[0].literal_length = literal_length;
        opt[0].price = zstd_libzstd_literal_length_price(p, literal_length);
        unsigned int cur = 0u;
        unsigned int last_pos = 0u;
        unsigned int ended = 0u;
        if (found[count - 1u].length > sufficient)
        {
            last.literal_length = literal_length;
            last.match_length = found[count - 1u].length;
            last.off_base = found[count - 1u].off_base;
            ended = 1u;
        }
        else
        {
            last_pos = zstd_libzstd_sequences_first(f, count, least);
        }
        for (cur = (ended != 0u) ? 0u : 1u; (ended == 0u) && (cur <= last_pos); cur += 1u)
        {
            const unsigned long long inr = ip + cur;
            zstd_libzstd_sequences_literal(f, ip, cur);
            if ((inr + 8ULL) > end)
            {
                continue;
            }
            if (cur == last_pos)
            {
                break;
            }
            // Level 0 skips a place whose next place costs no more than half a bit past it. Explicit cast takes half
            // the cost of a bit, which int holds
            if ((p->level == 0u) && (opt[cur + 1u].price <= (opt[cur].price + (int)(ZSTD_LIBZSTD_BIT_COST / 2u))))
            {
                continue;
            }
            const unsigned int literals = (opt[cur].match_length == 0u) ? opt[cur].literal_length : 0u;
            const unsigned int more = zstd_libzstd_matches_taken(f, start, &next3, inr, end, opt[cur].rep,
                                                                 (opt[cur].match_length != 0u) ? 1u : 0u, least);
            if (more == 0u)
            {
                continue;
            }
            const unsigned int longest = found[more - 1u].length;
            if ((longest > sufficient) || ((cur + longest) >= ZSTD_LIBZSTD_OPT_NUM))
            {
                last.match_length = longest;
                last.off_base = found[more - 1u].off_base;
                last.literal_length = literals;
                // The last sequence starts where its literals start. Where they start before `ip`, the place wraps
                // past 0, and the sequence starts at place 0
                cur -= (opt[cur].match_length == 0u) ? opt[cur].literal_length : 0u;
                cur = (cur > ZSTD_LIBZSTD_OPT_NUM) ? 0u : cur;
                ended = 1u;
                break;
            }
            last_pos = zstd_libzstd_sequences_matched(f, more, cur, last_pos, least, literals);
        }
        if (ended == 0u)
        {
            last = opt[last_pos];
            const unsigned int total = last.literal_length + last.match_length;
            cur = (last_pos > total) ? (last_pos - total) : 0u;
        }
        anchor = zstd_libzstd_sequences_stored(f, rep, last, cur, anchor, &ip);
    }
    return end - anchor;
}

// The optimal parse of the frame's release: by stretches from 1.5.6, and by sequences in 1.5.4 and 1.5.5
static unsigned long long zstd_libzstd_parsed(ZstdLibzstdFrame *f, unsigned int *rep, unsigned long long start,
                                              unsigned long long size)
{
    if ((f->release == ZSTD_LIBZSTD_RELEASE_155) || zstd_libzstd_before_155(f))
    {
        return zstd_libzstd_sequences_parsed(f, rep, start, size);
    }
    return zstd_libzstd_optimal(f, rep, start, size);
}

// ZSTD_compressBlock_btultra2: the first block of a frame past ZSTD_PREDEF_THRESHOLD, parsed twice. The first parse
// only gives the counts. It keeps no sequence and no repeat offset, and its places leave the tables. Each later block,
// and each block of btopt and btultra, takes one parse
static unsigned long long zstd_libzstd_optimal_twice(ZstdLibzstdFrame *f, unsigned int *rep, unsigned long long start,
                                                     unsigned long long size)
{
    if ((f->prices.literal_length_sum == 0u) && ((start + ZSTD_LIBZSTD_START) == f->dict_limit) &&
        (size > zstd_libzstd_predefined_most(f)))
    {
        unsigned int sink[ZSTD_REPEATS] = {rep[0], rep[1], rep[2]};
        (void)zstd_libzstd_parsed(f, sink, start, size);
        f->sequence_count = 0ULL;
        f->literal_count = 0ULL;
        // libzstd moves the window past the first parse. Its places then fall below the window, as 0 does here
        EMBED_CALL(memor.set, MemoriaCfg, .dst = f->hash_long,
                   .bytes = (1ULL << f->hash_log) * EMBED_SIZEOF(unsigned int), .val = 0);
        if (f->hash3_log != 0u)
        {
            EMBED_CALL(memor.set, MemoriaCfg, .dst = f->hash_small,
                       .bytes = (1ULL << f->hash3_log) * EMBED_SIZEOF(unsigned int), .val = 0);
        }
        f->next_to_update = f->dict_limit;
    }
    return zstd_libzstd_parsed(f, rep, start, size);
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
    static const unsigned int levels[ZSTD_LIBZSTD_BTULTRA2 + 1u] = {0u, 0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u, 3u};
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

// ZSTD_buildSeqStore: the sequences and the literals of the block from `start`, and its repeat offsets at its end
static void zstd_libzstd_block_parsed(ZstdLibzstdFrame *f, unsigned long long start, unsigned long long size)
{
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
    // the long matches of the block, which each parse of the block then weighs
    if (f->ldm != 0u)
    {
        zstd_libzstd_ldm_found(f, start, size);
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
    else if (f->strategy < ZSTD_LIBZSTD_BTOPT)
    {
        last = zstd_libzstd_lazy(f, f->next->rep, start, size);
    }
    else if (f->strategy < ZSTD_LIBZSTD_BTULTRA2)
    {
        last = zstd_libzstd_parsed(f, f->next->rep, start, size);
    }
    else
    {
        last = zstd_libzstd_optimal_twice(f, f->next->rep, start, size);
    }
    if (last != 0ULL)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &f->literals[f->literal_count], .src = &f->in[start + size - last],
                   .bytes = last);
    }
    f->literal_count += last;
}

// The sequences of the block from sequence `first` up to sequence `end`, with the room of their codes
static ZstdLibzstdSequences zstd_libzstd_part_sequences(const ZstdLibzstdFrame *f, unsigned long long first,
                                                        unsigned long long end)
{
    const ZstdLibzstdSequences part = {f->sequences + first, end - first, f->codes + first,
                                       f->codes + f->sequence_room + first,
                                       f->codes + (2ULL * f->sequence_room) + first};
    return part;
}

// ZSTD_countSeqStoreLiteralsBytes: the literals of the block's sequences before sequence `index`
static unsigned long long zstd_libzstd_literals_before(const ZstdLibzstdFrame *f, unsigned long long index)
{
    unsigned long long count = 0ULL;
    for (unsigned long long n = 0ULL; n < index; n += 1ULL)
    {
        count += f->sequences[n].literal_length;
    }
    return count;
}

// ZSTD_deriveSeqStoreChunk: the literals of the sequences from `first` up to `end`. The part that ends the block also
// takes the literals after its last sequence. `*before` takes the literals before the part
static unsigned long long zstd_libzstd_part_literals(const ZstdLibzstdFrame *f, unsigned long long first,
                                                     unsigned long long end, unsigned long long *before)
{
    *before = zstd_libzstd_literals_before(f, first);
    if (end == f->sequence_count)
    {
        return f->literal_count - *before;
    }
    return zstd_libzstd_literals_before(f, end) - *before;
}

// ZSTD_entropyCompressSeqStore, then the end of ZSTD_compressBlock_internal: `count` literals and the sequences of
// `part` coded into `f->block`, for the `size` bytes of the input from `start`. The answer is the coded bytes. It is 1
// where they go as one repeated byte, 0 where they go raw, and -1 where libzstd gives an error. Coded bytes take the
// tables for the next block
static long long zstd_libzstd_part_coded(ZstdLibzstdFrame *f, const unsigned char *literals, unsigned long long count,
                                         const ZstdLibzstdSequences *part, unsigned long long start,
                                         unsigned long long size)
{
    ZstdWriter writer = {f->block, ZSTD_LIBZSTD_BLOCK_ROOM, 0ULL, 0ULL, 0u, 0};
    // From 1.5.2, a block of 20 literals or more to a sequence reads a sample of its literals first. 1.4.5 reads none
    const unsigned int suspect =
        ((f->release != ZSTD_LIBZSTD_RELEASE_145) && ((part->count == 0ULL) || ((count / part->count) >= 20ULL))) ? 1u
                                                                                                                  : 0u;
    // ZSTD_literalsCompressionIsDisabled: a fast search with a target length sends its literals raw
    const unsigned int raw = ((f->strategy == ZSTD_LIBZSTD_FAST) && (f->target_length > 0u)) ? 1u : 0u;
    (void)zstd_libzstd_literals_put(&writer, literals, count, &f->previous->entropy, &f->next->entropy, f->strategy,
                                    f->release, suspect, raw);
    const int coded = (writer.overflow != 0) ? 0
                                             : zstd_libzstd_sequences_put(&writer, part, &f->previous->entropy,
                                                                          &f->next->entropy, f->strategy, f->release);
    if (coded < 0)
    {
        return -1LL;
    }
    // the room is more than the bytes of the block. A block that overflows it saves nothing and goes raw. libzstd
    // also sends a block raw where its room runs short
    unsigned long long bytes = ((coded == 0) || (writer.overflow != 0)) ? 0ULL : writer.written;
    if ((bytes != 0ULL) && (bytes >= (size - zstd_libzstd_gain(size, f->strategy))))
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

// The `size` bytes of the input from `start` as one block with its header, the last where `last` is 1. `coded` is the
// answer of zstd_libzstd_part_coded, and the coded bytes wait in `f->block`. The answer is the bytes with the header
static unsigned long long zstd_libzstd_block_emitted(ZstdLibzstdFrame *f, unsigned long long start,
                                                     unsigned long long size, long long coded, unsigned int last)
{
    if (coded == 0LL)
    {
        zstd_libzstd_emitted_word(f, last + (size << 3u), 3u);
        zstd_libzstd_emitted(f, &f->in[start], size);
        return size + ZSTD_BLOCK_HEADER;
    }
    if (coded == 1LL)
    {
        zstd_libzstd_emitted_word(f, last + (1ULL << 1u) + (size << 3u), 3u);
        zstd_libzstd_emitted(f, &f->in[start], 1ULL);
        return 1ULL + ZSTD_BLOCK_HEADER;
    }
    // Explicit cast widens the coded bytes, which the tests above hold above 1
    const unsigned long long written = (unsigned long long)coded;
    zstd_libzstd_emitted_word(f, last + (2ULL << 1u) + (written << 3u), 3u);
    zstd_libzstd_emitted(f, f->block, written);
    return written + ZSTD_BLOCK_HEADER;
}

// The sequences that end each part of a block that libzstd splits, in order. The last is the count of the block's
// sequences. ZSTD_MAX_NB_BLOCK_SPLITS stops the search at 196 splits. Each search above the one that reaches it can
// add one more, and a block of 128 KiB has no more than 8 such searches
typedef struct
{
    unsigned long long at[ZSTD_LIBZSTD_SPLITS_MAX + ZSTD_LIBZSTD_SPLIT_DEPTH + 1u];
    unsigned int count;
} ZstdLibzstdSplits;

// The bytes that libzstd estimates for the sequences from `first` up to `end` as one block
static unsigned long long zstd_libzstd_part_estimated(const ZstdLibzstdFrame *f, unsigned long long first,
                                                      unsigned long long end)
{
    unsigned long long before = 0ULL;
    const unsigned long long count = zstd_libzstd_part_literals(f, first, end, &before);
    const ZstdLibzstdSequences part = zstd_libzstd_part_sequences(f, first, end);
    return zstd_libzstd_block_estimated(&f->literals[before], count, &part, &f->previous->entropy, f->strategy,
                                        f->release);
}

// ZSTD_deriveBlockSplitsHelper: the sequences from `first` up to `end` split in two halves. They split where the two
// halves take fewer bytes by their estimates than the whole. Each half then splits in turn, until a part has fewer
// than 300 sequences
static void zstd_libzstd_splits_derived(const ZstdLibzstdFrame *f, ZstdLibzstdSplits *splits, unsigned long long first,
                                        unsigned long long end)
{
    if (((end - first) < ZSTD_LIBZSTD_SPLIT_SEQUENCES) || (splits->count >= ZSTD_LIBZSTD_SPLITS_MAX))
    {
        return;
    }
    const unsigned long long middle = (first + end) / 2ULL;
    const unsigned long long whole = zstd_libzstd_part_estimated(f, first, end);
    const unsigned long long head = zstd_libzstd_part_estimated(f, first, middle);
    const unsigned long long tail = zstd_libzstd_part_estimated(f, middle, end);
    if ((whole == ZSTD_LIBZSTD_ESTIMATE_FAILED) || (head == ZSTD_LIBZSTD_ESTIMATE_FAILED) ||
        (tail == ZSTD_LIBZSTD_ESTIMATE_FAILED))
    {
        return;
    }
    if ((head + tail) < whole)
    {
        zstd_libzstd_splits_derived(f, splits, first, middle);
        splits->at[splits->count] = middle;
        splits->count += 1u;
        zstd_libzstd_splits_derived(f, splits, middle, end);
    }
}

// ZSTD_deriveBlockSplits: the splits of the parsed block. A block of 4 sequences or fewer takes none
static void zstd_libzstd_splits_found(const ZstdLibzstdFrame *f, ZstdLibzstdSplits *splits)
{
    splits->count = 0u;
    if (f->sequence_count <= 4ULL)
    {
        return;
    }
    const ZstdLibzstdSequences whole = zstd_libzstd_part_sequences(f, 0ULL, f->sequence_count);
    zstd_libzstd_codes_made(&whole);
    zstd_libzstd_splits_derived(f, splits, 0ULL, f->sequence_count);
    splits->at[splits->count] = f->sequence_count;
}

// ZSTD_countSeqStoreMatchBytes: the bytes of the matches of the sequences from `first` up to `end`
static unsigned long long zstd_libzstd_matches_between(const ZstdLibzstdFrame *f, unsigned long long first,
                                                       unsigned long long end)
{
    unsigned long long bytes = 0ULL;
    for (unsigned long long n = first; n < end; n += 1ULL)
    {
        bytes += (unsigned long long)f->sequences[n].match_base + ZSTD_LIBZSTD_MATCH_LEAST;
    }
    return bytes;
}

// ZSTD_resolveRepcodeToRawOffset: the offset that the repeat code of `off_base` names in `rep`
static unsigned int zstd_libzstd_repeat_offset(const unsigned int *rep, unsigned int off_base, unsigned int ll0)
{
    const unsigned int code = off_base - 1u + ll0;
    return (code == ZSTD_REPEATS) ? (rep[0] - 1u) : rep[code];
}

// ZSTD_seqStore_resolveOffCodes: the repeat offsets of the decoder in `decoded`, and of the parse in `parsed`, moved
// over `count` sequences. A part that goes raw sets the decoder's offsets back, and so the two can differ. A repeat
// code that names another offset for the decoder then takes the parse's offset in full. 1.5.4 reads the literals'
// length in 16 bits there, where a length of 65536 counts as none
static void zstd_libzstd_offsets_resolved(const ZstdLibzstdFrame *f, ZstdLibzstdSequence *sequences,
                                          unsigned long long count, unsigned int *decoded, unsigned int *parsed)
{
    const unsigned int length_mask = zstd_libzstd_before_155(f) ? 0xFFFFu : 0xFFFFFFFFu;
    for (unsigned long long n = 0ULL; n < count; n += 1ULL)
    {
        ZstdLibzstdSequence *const one = &sequences[n];
        const unsigned int ll0 = ((one->literal_length & length_mask) == 0u) ? 1u : 0u;
        const unsigned int off_base = one->off_base;
        if (off_base <= ZSTD_REPEATS)
        {
            const unsigned int decoder_offset = zstd_libzstd_repeat_offset(decoded, off_base, ll0);
            const unsigned int parse_offset = zstd_libzstd_repeat_offset(parsed, off_base, ll0);
            if (decoder_offset != parse_offset)
            {
                one->off_base = parse_offset + ZSTD_REPEATS;
            }
        }
        zstd_libzstd_repeats_moved(decoded, one->off_base, ll0);
        zstd_libzstd_repeats_moved(parsed, off_base, ll0);
    }
}

// ZSTD_compressBlock_splitBlock_internal: each part of the parsed block from `start` as its own block with its header.
// The last part ends the frame where `last` is 1. The next block takes the decoder's repeat offsets. The answer is the
// bytes written, or 0 where libzstd gives an error
static unsigned long long zstd_libzstd_parts_put(ZstdLibzstdFrame *f, const ZstdLibzstdSplits *splits,
                                                 unsigned long long start, unsigned long long size, unsigned int last)
{
    unsigned int decoded[ZSTD_REPEATS];
    unsigned int parsed[ZSTD_REPEATS];
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = decoded, .src = f->previous->rep, .bytes = EMBED_SIZEOF(decoded));
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = parsed, .src = f->previous->rep, .bytes = EMBED_SIZEOF(parsed));
    unsigned long long written = 0ULL;
    unsigned long long used = 0ULL;
    unsigned long long first = 0ULL;
    for (unsigned int n = 0u; n <= splits->count; n += 1u)
    {
        const unsigned long long end = splits->at[n];
        const unsigned int final = (n == splits->count) ? 1u : 0u;
        unsigned long long before = 0ULL;
        const unsigned long long count = zstd_libzstd_part_literals(f, first, end, &before);
        // the last part takes the bytes of the block that the parts before it leave
        const unsigned long long bytes =
            (final != 0u) ? (size - used) : (count + zstd_libzstd_matches_between(f, first, end));
        unsigned int kept[ZSTD_REPEATS];
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = kept, .src = decoded, .bytes = EMBED_SIZEOF(kept));
        zstd_libzstd_offsets_resolved(f, &f->sequences[first], end - first, decoded, parsed);
        const ZstdLibzstdSequences part = zstd_libzstd_part_sequences(f, first, end);
        const long long coded = zstd_libzstd_part_coded(f, &f->literals[before], count, &part, start + used, bytes);
        if (coded < 0LL)
        {
            return 0ULL;
        }
        // the decoder reads no sequence of a raw part or of a part of one repeated byte
        if (coded <= 1LL)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = decoded, .src = kept, .bytes = EMBED_SIZEOF(kept));
        }
        written += zstd_libzstd_block_emitted(f, start + used, bytes, coded, (final != 0u) ? last : 0u);
        used += bytes;
        first = end;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = f->previous->rep, .src = decoded, .bytes = EMBED_SIZEOF(decoded));
    return written;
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
    unsigned long long written = 0ULL;
    // ZSTD_buildSeqStore sends a block of fewer bytes than this raw, with no parse
    if (size < ZSTD_LIBZSTD_BLOCK_LEAST)
    {
        written = zstd_libzstd_block_emitted(f, start, size, 0LL, last);
    }
    else
    {
        zstd_libzstd_block_parsed(f, start, size);
        ZstdLibzstdSplits splits;
        splits.count = 0u;
        if ((f->strategy >= ZSTD_LIBZSTD_BTOPT) && (f->window_log >= ZSTD_LIBZSTD_SPLIT_WINDOW))
        {
            zstd_libzstd_splits_found(f, &splits);
        }
        if (splits.count == 0u)
        {
            const ZstdLibzstdSequences whole = zstd_libzstd_part_sequences(f, 0ULL, f->sequence_count);
            const long long coded = zstd_libzstd_part_coded(f, f->literals, f->literal_count, &whole, start, size);
            if (coded < 0LL)
            {
                return 0;
            }
            written = zstd_libzstd_block_emitted(f, start, size, coded, last);
        }
        else
        {
            written = zstd_libzstd_parts_put(f, &splits, start, size, last);
            if (written == 0ULL)
            {
                return 0;
            }
        }
    }
    // Explicit casts take two counts of one block of 128 KiB at most as signed, which holds them
    f->savings += (long long)size - (long long)written;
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

// ZSTD_resolveEnableLdm, then ZSTD_ldm_adjustParameters: the long distance search from btopt up, where the window
// takes 2 to the power 27. Up to 1.5.6, the table takes the window's bits less 7, the rate takes the rest, and a
// bucket holds 8 entries. 1.5.7 takes the rate from the strategy, the table from the window less the rate, and the
// bucket bits from the strategy, 4 to 8. It halves the key from btultra up.
//
// The gear hash cuts where the bits of its mask are 0. The mask holds the rate's bits at the top of the key's bits,
// 64 at most (ZSTD_ldm_gear_init)
static void zstd_libzstd_ldm_parameters(ZstdLibzstdFrame *f)
{
    f->ldm = ((f->strategy >= ZSTD_LIBZSTD_BTOPT) && (f->window_log >= ZSTD_LIBZSTD_LDM_WINDOW)) ? 1u : 0u;
    unsigned int rate = 0u;
    unsigned int hash_log = 0u;
    unsigned int bucket_log = ZSTD_LIBZSTD_LDM_BUCKET;
    f->ldm_least = ZSTD_LIBZSTD_LDM_LEAST;
    if (f->release == ZSTD_LIBZSTD_RELEASE_157)
    {
        rate = ZSTD_LIBZSTD_LDM_RATE - (f->strategy / 3u);
        hash_log = f->window_log - rate;
        hash_log = (hash_log < ZSTD_LIBZSTD_HASH_LOG_MIN) ? ZSTD_LIBZSTD_HASH_LOG_MIN : hash_log;
        hash_log = (hash_log > ZSTD_LIBZSTD_HASH_LOG_MAX) ? ZSTD_LIBZSTD_HASH_LOG_MAX : hash_log;
        f->ldm_least = (f->strategy >= ZSTD_LIBZSTD_BTULTRA) ? (ZSTD_LIBZSTD_LDM_LEAST / 2u) : ZSTD_LIBZSTD_LDM_LEAST;
        bucket_log = (f->strategy < ZSTD_LIBZSTD_LDM_BUCKET_157) ? ZSTD_LIBZSTD_LDM_BUCKET_157 : f->strategy;
        bucket_log = (bucket_log > ZSTD_LIBZSTD_LDM_BUCKET_MAX) ? ZSTD_LIBZSTD_LDM_BUCKET_MAX : bucket_log;
    }
    else
    {
        hash_log = f->window_log - ZSTD_LIBZSTD_LDM_RATE;
        hash_log = (hash_log < ZSTD_LIBZSTD_HASH_LOG_MIN) ? ZSTD_LIBZSTD_HASH_LOG_MIN : hash_log;
        rate = (f->window_log < hash_log) ? 0u : (f->window_log - hash_log);
    }
    f->ldm_hash_log = hash_log;
    f->ldm_bucket_log = (bucket_log < hash_log) ? bucket_log : hash_log;
    const unsigned int width = (f->ldm_least < 64u) ? f->ldm_least : 64u;
    const unsigned long long rate_mask = (1ULL << rate) - 1ULL;
    f->ldm_stop = ((rate > 0u) && (rate <= width)) ? (rate_mask << (width - rate)) : rate_mask;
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
    const unsigned short *const chosen = (f->release == ZSTD_LIBZSTD_RELEASE_145) ? zstd_libzstd_levels_145[table][row]
                                                                                  : zstd_libzstd_levels[table][row];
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
    // ZSTD_adjustCParams_internal: before 1.5.4, an input of exactly the resize's bytes keeps its window. From 1.5.4,
    // that input takes the resize too
    if ((size < ZSTD_LIBZSTD_WINDOW_RESIZE) || ((size == ZSTD_LIBZSTD_WINDOW_RESIZE) && !zstd_libzstd_before_154(f)))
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
    // otherwise. A row holds 2 to the power of the search bits, from 16 to 64. Release 1.4.5 has no rows
    f->row = ((f->strategy >= ZSTD_LIBZSTD_GREEDY) && (f->strategy <= ZSTD_LIBZSTD_LAZY2) &&
              (f->window_log > ZSTD_LIBZSTD_ROW_WINDOW_LOG) && (f->release != ZSTD_LIBZSTD_RELEASE_145))
                 ? 1u
                 : 0u;
    f->row_log = (f->search_log < ZSTD_LIBZSTD_ROW_LOG_MIN) ? ZSTD_LIBZSTD_ROW_LOG_MIN : f->search_log;
    f->row_log = (f->row_log > ZSTD_LIBZSTD_ROW_LOG_MAX) ? ZSTD_LIBZSTD_ROW_LOG_MAX : f->row_log;
    // ZSTD_reset_matchState: the optimal parse with a least match of 3 hashes 3 bytes too, in the window's bits up to
    // 17
    f->hash3_log = 0u;
    if ((f->strategy >= ZSTD_LIBZSTD_BTOPT) && (f->min_match == 3u))
    {
        f->hash3_log = (f->window_log < ZSTD_LIBZSTD_HASH3_LOG_MAX) ? f->window_log : ZSTD_LIBZSTD_HASH3_LOG_MAX;
    }
    f->prices.level = (f->strategy >= ZSTD_LIBZSTD_BTULTRA) ? 2u : 0u;
    const unsigned long long window = 1ULL << f->window_log;
    const unsigned long long fitted = (window < size) ? window : size;
    const unsigned long long block = (fitted == 0ULL) ? 1ULL : fitted;
    f->block_size = (block < ZSTD_BLOCK_MAXIMUM) ? block : ZSTD_BLOCK_MAXIMUM;
    zstd_libzstd_ldm_parameters(f);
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
    platform_cell_released(f->ldm_matches, platform_place_g_program_owner);
    platform_cell_released(f->ldm_buckets, platform_place_g_program_owner);
    platform_cell_released(f->ldm_table, platform_place_g_program_owner);
    platform_cell_released(f->found, platform_place_g_program_owner);
    platform_cell_released(f->stretches, platform_place_g_program_owner);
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

// The entries of the second hash of the double-fast search, or of the hash of 3 bytes of the optimal parse. Each other
// search takes a cell of one for it
static unsigned long long zstd_libzstd_smalls(const ZstdLibzstdFrame *f)
{
    if (f->strategy < ZSTD_LIBZSTD_GREEDY)
    {
        return 1ULL << f->chain_log;
    }
    return (f->hash3_log != 0u) ? (1ULL << f->hash3_log) : 1ULL;
}

// The places of the optimal parse, its table of places and its table of matches. Each other search takes one of each
static unsigned long long zstd_libzstd_stretch_count(const ZstdLibzstdFrame *f)
{
    return (f->strategy >= ZSTD_LIBZSTD_BTOPT) ? ZSTD_LIBZSTD_OPT_SIZE : 1ULL;
}

// ZSTD_maxNbSeq: the most sequences of a block. Each match takes 3 bytes at least where the least match is 3, and 4
// otherwise
static unsigned long long zstd_libzstd_sequence_room(const ZstdLibzstdFrame *f)
{
    return (f->block_size / ((f->min_match == 3u) ? 3ULL : 4ULL)) + 1ULL;
}

// The entries of the chain of the lazy search, or of the tree of btlazy2 and of the optimal parse, two for each place.
// The searches mask a place by the chain's bits, and no place passes the input's end. An input shorter than the chain
// thus reads no entry past two for each of its places. The row search and the fast searches take a cell of one
static unsigned long long zstd_libzstd_links(const ZstdLibzstdFrame *f)
{
    if ((f->strategy < ZSTD_LIBZSTD_GREEDY) || (f->row != 0u))
    {
        return 1ULL;
    }
    const unsigned long long reached = 2ULL * (ZSTD_LIBZSTD_START + f->in_bytes);
    return (reached < (1ULL << f->chain_log)) ? reached : (1ULL << f->chain_log);
}

// The tags of the row search, one for each entry of its hash, and two in 1.5.4. Each other search takes a cell of one
// for them
static unsigned long long zstd_libzstd_tag_count(const ZstdLibzstdFrame *f)
{
    const unsigned long long per_entry = zstd_libzstd_row_apart(f) ? 2ULL : 1ULL;
    return (f->row != 0u) ? (per_entry << f->hash_log) : 1ULL;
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
// block. Then the two block states, the first as ZSTD_reset_compressedBlockState leaves it. The lazy chain, the row
// tags and the tables of the optimal parse take a cell only where the search uses them. 0 where the pool has no room
static int zstd_libzstd_begun(ZstdLibzstdFrame *f)
{
    f->sequence_room = zstd_libzstd_sequence_room(f);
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
    f->stretches =
        (ZstdLibzstdStretch *)platform_cell_cleared(zstd_libzstd_stretch_count(f), EMBED_SIZEOF(ZstdLibzstdStretch),
                                                    platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    f->found = (ZstdLibzstdFound *)platform_cell_cleared(zstd_libzstd_stretch_count(f), EMBED_SIZEOF(ZstdLibzstdFound),
                                                         platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    if ((f->hash_long == EMBED_NULL) || (f->hash_small == EMBED_NULL) || (f->chain == EMBED_NULL) ||
        (f->tags == EMBED_NULL) || (f->sequences == EMBED_NULL) || (f->literals == EMBED_NULL) ||
        (f->codes == EMBED_NULL) || (f->block == EMBED_NULL) || (f->previous == EMBED_NULL) ||
        (f->next == EMBED_NULL) || (f->stretches == EMBED_NULL) || (f->found == EMBED_NULL))
    {
        return 0;
    }
    // ZSTD_ldm_getMaxNbSeq: the long matches of a block, one for each key's bytes of the block at most. The search
    // starts from the window's first index (ZSTD_window_init)
    f->ldm_room = (unsigned int)(f->block_size / f->ldm_least);
    f->ldm_low = ZSTD_LIBZSTD_START;
    if (f->ldm != 0u)
    {
        f->ldm_table =
            (ZstdLibzstdLdmEntry *)platform_cell_cleared(1ULL << f->ldm_hash_log, EMBED_SIZEOF(ZstdLibzstdLdmEntry),
                                                         platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
        f->ldm_buckets = (unsigned char *)platform_cell_cleared(
            1ULL << (f->ldm_hash_log - f->ldm_bucket_log), 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
        f->ldm_matches = (ZstdLibzstdLdmMatch *)platform_cell_taken(
            f->ldm_room * EMBED_SIZEOF(ZstdLibzstdLdmMatch), platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
        if ((f->ldm_table == EMBED_NULL) || (f->ldm_buckets == EMBED_NULL) || (f->ldm_matches == EMBED_NULL))
        {
            return 0;
        }
    }
    f->previous->rep[0] = ZSTD_LIBZSTD_REPEAT_ONE;
    f->previous->rep[1] = ZSTD_LIBZSTD_REPEAT_TWO;
    f->previous->rep[2] = ZSTD_LIBZSTD_REPEAT_THREE;
    f->dict_limit = ZSTD_LIBZSTD_START;
    f->next_to_update = ZSTD_LIBZSTD_START;
    // ZSTD_advanceHashSalt at the first reset of a new context, whose salt and gathered hashes are 0. The row search
    // of 1.5.4 takes no salt
    f->salt = zstd_libzstd_before_155(f) ? 0ULL : (zstd_libzstd_mixed(0ULL, 8ULL) ^ zstd_libzstd_mixed(0ULL, 4ULL));
    f->first_block = 1u;
    return 1;
}

// 1 where the frame takes a path of libzstd that this writer does not keep. A stream of unknown size buffers the
// window and one block. Past them its buffer starts again from its first byte, and its search then reads two segments.
// The first parse of btultra2 moves libzstd's indexes on by one block, and so their correction comes that much sooner.
// Of release 1.4.5, the writer keeps the greedy, lazy and lazy2 searches only
static int zstd_libzstd_refused(const ZstdLibzstdFrame *f)
{
    const int wrapped = (f->unsized != 0u) && (f->in_bytes > ((1ULL << f->window_log) + f->block_size));
    const int shifted =
        (f->strategy == ZSTD_LIBZSTD_BTULTRA2) && (f->in_bytes > (ZSTD_LIBZSTD_INPUT_MAX - ZSTD_BLOCK_MAXIMUM));
    const int unkept = (f->release == ZSTD_LIBZSTD_RELEASE_145) &&
                       ((f->strategy < ZSTD_LIBZSTD_GREEDY) || (f->strategy > ZSTD_LIBZSTD_LAZY2));
    return wrapped || shifted || unkept;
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
    if (zstd_libzstd_refused(&f))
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
    s->held = !zstd_libzstd_refused(f)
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
    const unsigned long long room = zstd_libzstd_sequence_room(&f);
    const unsigned long long tables =
        ((1ULL << f.hash_log) + zstd_libzstd_smalls(&f) + zstd_libzstd_links(&f)) * EMBED_SIZEOF(unsigned int);
    const unsigned long long parse =
        zstd_libzstd_stretch_count(&f) * (EMBED_SIZEOF(ZstdLibzstdStretch) + EMBED_SIZEOF(ZstdLibzstdFound));
    return EMBED_SIZEOF(ZstdLibzstdStreamState) + zstd_libzstd_stream_room(&f) + tables + zstd_libzstd_tag_count(&f) +
           (room * EMBED_SIZEOF(ZstdLibzstdSequence)) + f.block_size + (3ULL * room) + ZSTD_LIBZSTD_BLOCK_ROOM +
           (2ULL * EMBED_SIZEOF(ZstdLibzstdBlockState)) + parse;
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
