// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// parse_numbers.h: the numbers of the record of a parse, 7 bits to a byte, the low bits first. The high bit of a byte
// says that another follows
#ifndef PARSE_NUMBERS_H
#define PARSE_NUMBERS_H

#include "embed_types.h"

// A walk that writes a record, or counts its bytes where `record` is EMBED_NULL
typedef struct
{
    unsigned char *record;
    unsigned long long capacity;
    unsigned long long written;
    int ok;
} ParseRecord;

static inline void parse_number_put(ParseRecord *record, unsigned long long value)
{
    do
    {
        const unsigned int low = (unsigned int)(value & 0x7FULL);
        value >>= 7u;
        const unsigned int byte = low | ((value != 0ULL) ? 0x80u : 0u);
        record->ok = record->ok && ((record->record == EMBED_NULL) || (record->written < record->capacity));
        if (record->ok && (record->record != EMBED_NULL))
        {
            record->record[record->written] = (unsigned char)byte;
        }
        record->written += 1ULL;
    } while (value != 0ULL);
}

// A walk that reads the numbers of a record
typedef struct
{
    const unsigned char *record;
    unsigned long long bytes;
    unsigned long long at;
    int ok;
} ParseNumbers;

// the next number of the record, or 0 with `ok` at 0 where the record ends inside it
static inline unsigned long long parse_number_get(ParseNumbers *numbers)
{
    unsigned long long value = 0ULL;
    unsigned int shift = 0u;
    unsigned int byte = 0x80u;
    while (numbers->ok && ((byte & 0x80u) != 0u))
    {
        // a number past 63 bits is no length
        numbers->ok = (numbers->at < numbers->bytes) && (shift < 63u);
        byte = numbers->ok ? numbers->record[numbers->at] : 0u;
        numbers->at += numbers->ok ? 1ULL : 0ULL;
        value |= (unsigned long long)(byte & 0x7Fu) << shift;
        shift += 7u;
    }
    return numbers->ok ? value : 0ULL;
}

#endif
