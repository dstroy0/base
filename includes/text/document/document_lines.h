// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// document_lines.h: the calls over the lines of a text, and their tables
//
// document.c splits a text into lines, and finds over them. diff.c gives the changes between two texts. The records of
// each call are in document.h
#ifndef DOCUMENT_LINES_H
#define DOCUMENT_LINES_H
#include "text/document/document.h"
#include "embed_dispatch_layout.h"

// the lines of a text, `size` bytes of UTF-8, split at each "\n", into `lines` (document.c)
void document_lines_get(const DocumentTextSizeCfg *args);
// the shape of the lines
EditorShape document_shape_get(const DocumentLinesOutCfg *args);
// the character at `at` of `count` UTF-16 units, with the units that it takes into `consumed`. The call reads a
// surrogate pair as one character, and an unpaired surrogate as U+FFFD, as from_utf16_lossy reads them
unsigned int document_unit_character(const DocumentUnitsCfg *args);
// the same units, written as a JSON string
void document_units_write(const DocumentUnitsCountCfg *args);
// the same units, written as UTF-8
void document_units_utf8(const DocumentUnitsCountCfg *args);
// the matches that find gives for lines, each `[line, from col, to col]`, written as a JSON array. The call searches
// lines until it finds `max`, and searches each line whole. The return is 1, or 0 with the reason where a pattern does
// not read or the cells cannot meet the search
int document_find_in(const DocumentLinesOutCfg *args);
// the same matches each passed to `each` with its line, from col and to col, once the search is whole
int document_find_each(const DocumentLinesCfg *args);
// the changes between the lines of `then` and the lines of `now`, each passed to `each` with `context` in order
// (diff.c). The call first sets aside the lines that the two share at their start and end. Then it runs the shortest
// edit of Myers on the rest. It reads each line as its hash, and checks it against the other where the hashes agree.
// The return is 1, or 0 where the edit takes too many rounds or the texts are too far apart. The
// same is true where the cells cannot meet the capacity of the edit
int diff_line_changes(const DocumentOutThenCfg *args);

typedef struct
{
    void (*lines_get)(const DocumentTextSizeCfg *args);
} DocumentTextSizeNs;
EMBED_TABLE_LAYOUT(DocumentTextSizeNs, lines_get);
EMBED_TABLE_STORAGE DocumentTextSizeNs document_text_size EMBED_UNUSED = {
    .lines_get = document_lines_get,
};

typedef struct
{
    EditorShape (*shape_get)(const DocumentLinesOutCfg *args);
    int (*find_in)(const DocumentLinesOutCfg *args);
} DocumentLinesOutNs;
EMBED_TABLE_LAYOUT(DocumentLinesOutNs, shape_get, find_in);
EMBED_TABLE_STORAGE DocumentLinesOutNs document_lines_out EMBED_UNUSED = {
    .shape_get = document_shape_get,
    .find_in = document_find_in,
};

typedef struct
{
    unsigned int (*unit_character)(const DocumentUnitsCfg *args);
} DocumentUnitsNs;
EMBED_TABLE_LAYOUT(DocumentUnitsNs, unit_character);
EMBED_TABLE_STORAGE DocumentUnitsNs document_units EMBED_UNUSED = {
    .unit_character = document_unit_character,
};

typedef struct
{
    void (*units_write)(const DocumentUnitsCountCfg *args);
    void (*units_utf8)(const DocumentUnitsCountCfg *args);
} DocumentUnitsCountNs;
EMBED_TABLE_LAYOUT(DocumentUnitsCountNs, units_write, units_utf8);
EMBED_TABLE_STORAGE DocumentUnitsCountNs document_units_count EMBED_UNUSED = {
    .units_write = document_units_write,
    .units_utf8 = document_units_utf8,
};

typedef struct
{
    int (*find_each)(const DocumentLinesCfg *args);
} DocumentLinesNs;
EMBED_TABLE_LAYOUT(DocumentLinesNs, find_each);
EMBED_TABLE_STORAGE DocumentLinesNs document_lines EMBED_UNUSED = {
    .find_each = document_find_each,
};

typedef struct
{
    int (*line_changes)(const DocumentOutThenCfg *args);
} DocumentOutThenNs;
EMBED_TABLE_LAYOUT(DocumentOutThenNs, line_changes);
EMBED_TABLE_STORAGE DocumentOutThenNs document_out_then EMBED_UNUSED = {
    .line_changes = diff_line_changes,
};

#endif
