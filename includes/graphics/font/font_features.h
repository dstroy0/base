// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// font_features.h: the features of GPOS and GSUB that a font keeps, read for a glyph or a pair of glyphs
// (font_features.c). The records of the font and of each call are in font.h
#ifndef FONT_FEATURES_H
#define FONT_FEATURES_H
#include "graphics/font/font.h"
#include "embed_dispatch_layout.h"

// The kern from the glyph `left` to the glyph `right` after it, in font units. Each lookup of the kern feature adds
// the kern of its first subtable that holds the pair. The kern is 0 where none holds it (font_features.c)
int font_kern(const FontPairCfg *args);
// The ligature of the liga feature that joins the `count` glyphs of `glyphs` whole, in their order. The first
// subtable that holds it gives it. The result is 0 where none holds it (font_features.c)
unsigned int font_ligature(const FontLigatureCfg *args);
// The glyphs that the ligature glyph `glyph` of the liga feature joins, in their order, into `parts_out` of
// `capacity`. The result is their count, 0 where no ligature of the feature is that glyph (font_features.c)
unsigned int font_ligature_parts(const FontPartsCfg *args);
// The old style figure of the onum feature for the glyph `glyph`. Each lookup of the feature changes the glyph that
// its first subtable covers. A glyph that no subtable covers stays as it is (font_features.c)
unsigned int font_oldstyle(const FontGlyphCfg *args);
// The small capital of the smcp feature for the glyph `glyph`, as font_oldstyle gives a figure (font_features.c)
unsigned int font_smallcap(const FontGlyphCfg *args);

typedef struct
{
    int (*kern)(const FontPairCfg *args);
} FontPairNs;
EMBED_TABLE_LAYOUT(FontPairNs, kern);
EMBED_TABLE_STORAGE FontPairNs font_pair EMBED_UNUSED = {
    .kern = font_kern,
};

typedef struct
{
    unsigned int (*ligature)(const FontLigatureCfg *args);
    unsigned int (*parts)(const FontPartsCfg *args);
} FontLigatureNs;
EMBED_TABLE_LAYOUT(FontLigatureNs, ligature, parts);
EMBED_TABLE_STORAGE FontLigatureNs font_join EMBED_UNUSED = {
    .ligature = font_ligature,
    .parts = font_ligature_parts,
};

typedef struct
{
    unsigned int (*oldstyle)(const FontGlyphCfg *args);
    unsigned int (*smallcap)(const FontGlyphCfg *args);
} FontFigureNs;
EMBED_TABLE_LAYOUT(FontFigureNs, oldstyle, smallcap);
EMBED_TABLE_STORAGE FontFigureNs font_figure EMBED_UNUSED = {
    .oldstyle = font_oldstyle,
    .smallcap = font_smallcap,
};

#endif
