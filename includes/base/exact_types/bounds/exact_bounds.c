// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// exact_bounds.c: the bounds of a fraction and of a root, and the order of two bounded values
#include "exact_bounds.h"

// the bits of the size of an exact integer, 0 for 0
static unsigned int bounds_bits(const OriorExactInteger *value)
{
    unsigned int limb = ORIOR_EXACT_LIMBS;
    while ((limb != 0u) && (value->limb[limb - 1u] == 0u))
    {
        limb -= 1u;
    }
    unsigned int bits = 0u;
    for (embed_u32 top = (limb != 0u) ? value->limb[limb - 1u] : 0u; top != 0u; top >>= 1u)
    {
        bits += 1u;
    }
    return (limb != 0u) ? (((limb - 1u) * 32u) + bits) : 0u;
}

// `value` plus 1 into `next`
static int bounds_next(const OriorExactInteger *value, OriorExactInteger *next)
{
    OriorExactInteger one;
    orior_exact_from_i64(1, &one);
    return orior_exact_add(value, &one, next) == ORIOR_EXACT_OK;
}

// The floor of `part` * 2^shift / `whole` for a whole other than 0, and 1 in `exact` where the division has no rest.
// 1, or 0 where a number passes the width
static int bounds_floor(const OriorExactInteger *part, const OriorExactInteger *whole, unsigned int shift,
                        OriorExactInteger *floor, int *exact)
{
    OriorExactInteger scaled = *part;
    OriorExactInteger rest;
    if ((orior_exact_shift_left(&scaled, shift) != ORIOR_EXACT_OK) ||
        (orior_exact_divide(&scaled, whole, floor, &rest) != ORIOR_EXACT_OK))
    {
        return 0;
    }
    *exact = rest.sign == 0;
    // The division rounds toward 0. A quotient below 0 with a rest is 1 above its floor
    if ((*exact == 0) && ((part->sign * whole->sign) < 0))
    {
        OriorExactInteger one;
        orior_exact_from_i64(1, &one);
        return orior_exact_subtract(floor, &one, floor) == ORIOR_EXACT_OK;
    }
    return 1;
}

// The integer root of a value at or above 0: the largest integer whose square is not above it. Newton's step starts at
// a power of two above the root, and it goes down until it goes no lower. 1, or 0 where a number passes the width
static int bounds_integer_root(const OriorExactInteger *value, OriorExactInteger *root)
{
    if (value->sign == 0)
    {
        orior_exact_zero(root);
        return 1;
    }
    OriorExactInteger two;
    OriorExactInteger guess;
    orior_exact_from_i64(2, &two);
    orior_exact_from_i64(1, &guess);
    int ok = orior_exact_shift_left(&guess, (bounds_bits(value) + 1u) / 2u) == ORIOR_EXACT_OK;
    int lower = ok;
    while (lower)
    {
        OriorExactInteger step;
        OriorExactInteger rest;
        ok = (orior_exact_divide(value, &guess, &step, &rest) == ORIOR_EXACT_OK) &&
             (orior_exact_add(&guess, &step, &step) == ORIOR_EXACT_OK) &&
             (orior_exact_divide(&step, &two, &step, &rest) == ORIOR_EXACT_OK);
        lower = ok && (orior_exact_compare(&step, &guess) < 0);
        guess = lower ? step : guess;
    }
    *root = guess;
    return ok;
}

ExactBoundsAnswer exact_bounds_fraction(const OriorExactInteger *part, const OriorExactInteger *whole,
                                        unsigned int bits, ExactBounds *bounds)
{
    if (whole->sign == 0)
    {
        return EXACT_BOUNDS_OUTSIDE;
    }
    ExactBounds made = {.bits = bits};
    int exact = 0;
    if (!bounds_floor(part, whole, bits, &made.lower, &exact))
    {
        return EXACT_BOUNDS_WIDE;
    }
    made.upper = made.lower;
    if ((exact == 0) && !bounds_next(&made.lower, &made.upper))
    {
        return EXACT_BOUNDS_WIDE;
    }
    *bounds = made;
    return EXACT_BOUNDS_MADE;
}

ExactBoundsAnswer exact_bounds_root(const OriorExactInteger *part, const OriorExactInteger *whole, unsigned int bits,
                                    ExactBounds *bounds)
{
    if ((whole->sign == 0) || ((part->sign * whole->sign) < 0))
    {
        return EXACT_BOUNDS_OUTSIDE;
    }
    // the fraction takes 4^bits, and a count of bits past the width does not double
    ExactBounds made = {.bits = bits};
    OriorExactInteger scaled;
    OriorExactInteger square;
    int exact = 0;
    if ((bits > ORIOR_EXACT_BITS) || !bounds_floor(part, whole, 2u * bits, &scaled, &exact) ||
        !bounds_integer_root(&scaled, &made.lower) ||
        (orior_exact_multiply(&made.lower, &made.lower, &square) != ORIOR_EXACT_OK))
    {
        return EXACT_BOUNDS_WIDE;
    }
    made.upper = made.lower;
    exact = exact && orior_exact_equal(&square, &scaled);
    if ((exact == 0) && !bounds_next(&made.lower, &made.upper))
    {
        return EXACT_BOUNDS_WIDE;
    }
    *bounds = made;
    return EXACT_BOUNDS_MADE;
}

ExactBoundsAnswer exact_bounds_order(const ExactBounds *left, const ExactBounds *right, ExactBoundsOrder *order)
{
    // the side with fewer bits goes up to the bits of the other, and both then have one scale
    ExactBounds one = *left;
    ExactBounds other = *right;
    ExactBounds *const low = (one.bits < other.bits) ? &one : &other;
    const unsigned int shift = (one.bits < other.bits) ? (other.bits - one.bits) : (one.bits - other.bits);
    if ((orior_exact_shift_left(&low->lower, shift) != ORIOR_EXACT_OK) ||
        (orior_exact_shift_left(&low->upper, shift) != ORIOR_EXACT_OK))
    {
        return EXACT_BOUNDS_WIDE;
    }
    const int exact = orior_exact_equal(&one.lower, &one.upper) && orior_exact_equal(&other.lower, &other.upper);
    if (orior_exact_compare(&one.upper, &other.lower) < 0)
    {
        *order = EXACT_BOUNDS_BELOW;
    }
    else if (orior_exact_compare(&one.lower, &other.upper) > 0)
    {
        *order = EXACT_BOUNDS_ABOVE;
    }
    else
    {
        // two exact values that are not apart are one value
        *order = exact ? EXACT_BOUNDS_EQUAL : EXACT_BOUNDS_UNSETTLED;
    }
    return EXACT_BOUNDS_MADE;
}
