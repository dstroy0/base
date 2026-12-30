// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// sift.c: every offset that a needle is at in a text. Two anchors, the rarest bytes of the needle in a sample of the
// text, refute a lane of starts at a time. The library's bounded compare proves each start that both leave. Any true
// start passes both anchors. Thus the choice of the anchors costs time alone, and a zero byte is a byte like any other
#include "sift.h"
#include "ascii_persona_bitorum/ascii_persona_bitorum.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "embed_lane.h"
#include "memoria_operor/memoria_operor.h"

// the blocks of the text that the sample counts, spread over it, and the bytes of each
#define SIFT_SAMPLE_BLOCKS 16ULL
#define SIFT_SAMPLE_BYTES 256ULL

// One byte of the needle that the search tests first. It has its place there, the bit that folds its case, and its
// value with that bit on. The bit is 0 where the search does not fold or the byte has no case. A letter alone has it,
// and thus no other byte of the text folds to the value
typedef struct
{
    unsigned long long place;
    unsigned char bit;
    unsigned char val;
} SiftAnchor;

typedef struct
{
    const SiftLengthCfg *cfg;
    unsigned int *count;
    unsigned long long place;
    unsigned long long at;
} SiftCtx;

typedef struct
{
    const SiftLengthCfg *cfg;
    unsigned long long at;
    unsigned long long place;
    unsigned long long bytes;
} SiftWordsCtx;

// A walk over the starts: the search, its two anchors, the count of the starts, and where the walk stops. `fold` tells
// whether an anchor has a case bit. The caller gives it as a constant, and the compiler makes a loop for each value
typedef struct
{
    const SiftLengthCfg *cfg;
    SiftAnchor one;
    SiftAnchor two;
    unsigned long long starts;
    unsigned long long *at;
    int fold;
} SiftWalkCtx;

// the anchor at `place` of the needle
EMBED_INLINE SiftAnchor sift_anchor_at(const SiftCtx *args)
{
    const unsigned char val = args->cfg->needle[args->place];
    const unsigned char lower = (unsigned char)(val | 0x20u);
    const int letter = args->cfg->fold && ascii.in(&(AsciiCfg){.type = MMGR_ASCII_LOWER, .byte = lower});
    return (SiftAnchor){args->place, letter ? 0x20u : 0u, letter ? lower : val};
}

// the bytes of a sample of the text counted by their values into `count`
EMBED_INLINE void sift_sampled(const SiftCtx *args)
{
    const unsigned long long length = args->cfg->length;
    const unsigned long long step = length / SIFT_SAMPLE_BLOCKS;
    const unsigned long long bytes = (step < SIFT_SAMPLE_BYTES) ? step : SIFT_SAMPLE_BYTES;
    for (unsigned long long block = 0ULL; block < SIFT_SAMPLE_BLOCKS; block += 1ULL)
    {
        const unsigned char *const from = args->cfg->text + (block * step);
        for (unsigned long long at = 0ULL; at < bytes; at += 1ULL)
        {
            args->count[from[at]] += 1u;
        }
    }
}

// how often the sample has the byte of the anchor at `place`, in both cases where it folds
EMBED_INLINE unsigned int sift_common(const SiftCtx *args)
{
    const SiftAnchor one = sift_anchor_at(args);
    return args->count[one.val] + ((one.bit != 0u) ? args->count[one.val ^ one.bit] : 0u);
}

// The rarest byte of the needle in the sample, at a place other than `place`. A place at the needle's length leaves
// none out. The first of equal ones wins
EMBED_INLINE SiftAnchor sift_rarest(const SiftCtx *args)
{
    const unsigned long long length = args->cfg->needle_length;
    unsigned long long best = ((args->place == 0ULL) && (length > 1ULL)) ? 1ULL : 0ULL;
    unsigned int least = EMBED_CALL(sift_common, SiftCtx, .cfg = args->cfg, .count = args->count, .place = best);
    for (unsigned long long at = best + 1ULL; at < length; at += 1ULL)
    {
        const unsigned int common =
            EMBED_CALL(sift_common, SiftCtx, .cfg = args->cfg, .count = args->count, .place = at);
        if ((common < least) && (at != args->place))
        {
            least = common;
            best = at;
        }
    }
    return EMBED_CALL(sift_anchor_at, SiftCtx, .cfg = args->cfg, .place = best);
}

// the bytes of a word, which the bounded compare of the library loads at a time
#define SIFT_WORD EMBED_SIZEOF(embed_word)

// Whether `bytes` bytes of the text at `at` and of the needle at `place` are the same. The caller gives whole words
// alone. The compare loads a part of a word whole, and at the end of the text that load goes past it
EMBED_INLINE int sift_words_same(const SiftWordsCtx *args)
{
    return cellul.diff(&(CatenaFinitaCfg){.src = (const char *)args->cfg->text + args->at + args->place,
                                          .other = (const char *)args->cfg->needle + args->place,
                                          .cap = args->bytes,
                                          .ci = args->cfg->fold ? EMBED_TRUE : EMBED_FALSE}) == args->bytes;
}

// whether the needle is at `at`. The bytes after its whole words go as the last word of the needle, which the words
// before it overlap. A needle shorter than a word goes a byte at a time. No load leaves the text or the needle
EMBED_INLINE int sift_same(const SiftCtx *args)
{
    const SiftLengthCfg *const cfg = args->cfg;
    const unsigned long long length = cfg->needle_length;
    if (length >= SIFT_WORD)
    {
        const unsigned long long rest = length % SIFT_WORD;
        return EMBED_CALL(sift_words_same, SiftWordsCtx, .cfg = cfg, .at = args->at, .bytes = length - rest) &&
               ((rest == 0ULL) || EMBED_CALL(sift_words_same, SiftWordsCtx, .cfg = cfg, .at = args->at,
                                             .place = length - SIFT_WORD, .bytes = SIFT_WORD));
    }
    unsigned long long same = 0ULL;
    while (same < length)
    {
        const SiftAnchor one = EMBED_CALL(sift_anchor_at, SiftCtx, .cfg = cfg, .place = same);
        if ((cfg->text[args->at + same] | one.bit) != one.val)
        {
            return 0;
        }
        same += 1ULL;
    }
    return 1;
}

// the start `at` proven, and passed to the caller where the whole needle is there: 1, or 0 where it is not.
// It stays a call of its own: inline, its registers cost the loop over the lanes a quarter of its speed
static unsigned long long sift_proven(const SiftCtx *args)
{
    if (!sift_same(args))
    {
        return 0ULL;
    }
    EMBED_CALL(args->cfg->found, EachAtCfg, .context = args->cfg->context, .at = args->at);
    return 1ULL;
}

// The starts from the first, a lane at a time while a whole lane of them is there, and the count of the matches. The
// first start that no lane took goes into `at`. A walk that does not fold leaves the case bits out of its loop
EMBED_INLINE unsigned long long sift_lanes_walked(const SiftWalkCtx *args)
{
    const unsigned char *const first = args->cfg->text + args->one.place;
    const unsigned char *const second = args->cfg->text + args->two.place;
    const embed_lane first_val = EMBED_CALL(embed_lane_fill_byte, EmbedLaneFillByteCfg, args->one.val);
    const embed_lane second_val = EMBED_CALL(embed_lane_fill_byte, EmbedLaneFillByteCfg, args->two.val);
    const embed_lane first_bit = EMBED_CALL(embed_lane_fill_byte, EmbedLaneFillByteCfg, args->one.bit);
    const embed_lane second_bit = EMBED_CALL(embed_lane_fill_byte, EmbedLaneFillByteCfg, args->two.bit);
    const unsigned long long starts = args->starts;
    unsigned long long count = 0ULL;
    unsigned long long at = 0ULL;
    // a lane at the last start reads up to the last byte of the text, and no lane reads past it
    for (; (at + EMBED_LANE_BYTES) <= starts; at += EMBED_LANE_BYTES)
    {
        embed_lane one = EMBED_CALL(embed_lane_load, EmbedLaneLoadCfg, first + at);
        embed_lane two = EMBED_CALL(embed_lane_load, EmbedLaneLoadCfg, second + at);
        if (args->fold)
        {
            one = EMBED_CALL(embed_lane_or, EmbedLaneOrCfg, one, first_bit);
            two = EMBED_CALL(embed_lane_or, EmbedLaneOrCfg, two, second_bit);
        }
        // a byte of 0 for each start that both anchors leave
        const embed_lane differs =
            EMBED_CALL(embed_lane_or, EmbedLaneOrCfg, EMBED_CALL(embed_lane_xor, EmbedLaneXorCfg, one, first_val),
                       EMBED_CALL(embed_lane_xor, EmbedLaneXorCfg, two, second_val));
        // most lanes have none, and the test for one costs less than the mask
        if (EMBED_CALL(embed_lane_has_zero, EmbedLaneHasZeroCfg, differs))
        {
            embed_lane_mask left = EMBED_CALL(embed_lane_bytes_zero, EmbedLaneBytesZeroCfg, differs);
            while (left != 0u)
            {
                const unsigned int lane_at = EMBED_CALL(embed_lane_mask_first, EmbedLaneMaskFirstCfg, left);
                count += EMBED_CALL(sift_proven, SiftCtx, .cfg = args->cfg, .at = at + lane_at);
                // the lowest bit goes, and the starts go on in order
                left &= (embed_lane_mask)(left - 1u);
            }
        }
    }
    *args->at = at;
    return count;
}

unsigned long long sift_find_all(const SiftLengthCfg *args)
{
    if ((args->needle_length == 0ULL) || (args->needle_length > args->length))
    {
        return 0ULL;
    }
    // a start is any offset the whole needle fits at
    const unsigned long long starts = args->length - args->needle_length + 1ULL;
    unsigned long long count = 0ULL;
    unsigned long long at = 0ULL;
    if (starts >= EMBED_LANE_BYTES)
    {
        unsigned int sample[256];
        memor.set(&(MemoriaCfg){.dst = sample, .val = 0, .bytes = EMBED_SIZEOF(sample)});
        EMBED_CALL(sift_sampled, SiftCtx, .cfg = args, .count = sample);
        const SiftAnchor one =
            EMBED_CALL(sift_rarest, SiftCtx, .cfg = args, .count = sample, .place = args->needle_length);
        const SiftAnchor two = EMBED_CALL(sift_rarest, SiftCtx, .cfg = args, .count = sample, .place = one.place);
        count = ((one.bit | two.bit) != 0u) ? EMBED_CALL(sift_lanes_walked, SiftWalkCtx, .cfg = args, .one = one,
                                                         .two = two, .starts = starts, .at = &at, .fold = 1)
                                            : EMBED_CALL(sift_lanes_walked, SiftWalkCtx, .cfg = args, .one = one,
                                                         .two = two, .starts = starts, .at = &at, .fold = 0);
    }
    for (; at < starts; at += 1ULL)
    {
        count += EMBED_CALL(sift_proven, SiftCtx, .cfg = args, .at = at);
    }
    return count;
}
