// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// json_text.h: the calls that read and write JSON as text with no tree, and their tables
//
// json_quoting.c writes a string from its pieces, json_number.c writes a number, and json_compact.c reads and writes a
// value again. The records of each call are in json_tree_calls.h
#ifndef JSON_TEXT_H
#define JSON_TEXT_H
#include "text/json_tree/json_tree_calls.h"
#include "embed_dispatch_layout.h"

// the string opened in `out`, and `line` made a line over `piece`, sized for `piece_size`. Every byte of the line goes
// into the string, escaped as json_tree_json_quoted_lossy escapes it (json_quoting.c)
void json_tree_json_quoting_begin(const JsonTreeOutCfg *args);
// what `line` contains passed on, and the string closed
void json_tree_json_quoting_end(const JsonTreeOutCfg *args);
// `value` written as serde_json writes a 64-bit float: the fewest digits that read back as it, `100000.0`, `-0.62`,
// `1e-7`, `1.5e300`, and `null` where it is not finite (json_number.c)
void json_tree_json_double(const JsonTreeOutValueCfg *args);
// `size` bytes of JSON written again into `out` as serde_json writes the Value that it reads them as, on one line, with
// no tree made. 1, or 0 with nothing written where serde_json reads them as no Value (json_compact.c)
int json_tree_json_compact(const JsonTreeTextCfg *args);
// where the JSON value at `at` of `size` bytes of `text`, past the spaces before it, ends: past it, or `at` where no
// whole value is there (json_compact.c)
unsigned long long json_tree_json_value_end(const JsonTreeTextSizeCfg *args);
// whether `size` bytes are UTF-8 whole, as Rust's str reads them (json_compact.c)
int json_tree_utf8_valid(const JsonTreeSizeCfg *args);

typedef struct
{
    void (*json_quoting_begin)(const JsonTreeOutCfg *args);
    void (*json_quoting_end)(const JsonTreeOutCfg *args);
} JsonTreeOutNs;
EMBED_TABLE_LAYOUT(JsonTreeOutNs, json_quoting_begin, json_quoting_end);
EMBED_TABLE_STORAGE JsonTreeOutNs json_tree_out EMBED_UNUSED = {
    .json_quoting_begin = json_tree_json_quoting_begin,
    .json_quoting_end = json_tree_json_quoting_end,
};

typedef struct
{
    void (*json_double)(const JsonTreeOutValueCfg *args);
} JsonTreeOutValueNs;
EMBED_TABLE_LAYOUT(JsonTreeOutValueNs, json_double);
EMBED_TABLE_STORAGE JsonTreeOutValueNs json_tree_out_value EMBED_UNUSED = {
    .json_double = json_tree_json_double,
};

typedef struct
{
    int (*json_compact)(const JsonTreeTextCfg *args);
} JsonTreeCompactNs;
EMBED_TABLE_LAYOUT(JsonTreeCompactNs, json_compact);
EMBED_TABLE_STORAGE JsonTreeCompactNs json_tree_compact EMBED_UNUSED = {
    .json_compact = json_tree_json_compact,
};

typedef struct
{
    unsigned long long (*json_value_end)(const JsonTreeTextSizeCfg *args);
} JsonTreeTextSizeNs;
EMBED_TABLE_LAYOUT(JsonTreeTextSizeNs, json_value_end);
EMBED_TABLE_STORAGE JsonTreeTextSizeNs json_tree_text_size EMBED_UNUSED = {
    .json_value_end = json_tree_json_value_end,
};

typedef struct
{
    int (*utf8_valid)(const JsonTreeSizeCfg *args);
} JsonTreeSizeNs;
EMBED_TABLE_LAYOUT(JsonTreeSizeNs, utf8_valid);
EMBED_TABLE_STORAGE JsonTreeSizeNs json_tree_size EMBED_UNUSED = {
    .utf8_valid = json_tree_utf8_valid,
};

#endif
