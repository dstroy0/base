// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// ksh.h: the shard's type and its head. A shard is a container. Its format word, first after the k-file's head, tells a
// flattened set of samples from a shard of a parent's crystals. Each reader refuses the other's format
#ifndef KSH_H
#define KSH_H

#define KREP_TYPE_SHARD "KSH\0"

// The flattened file's format word, first in its head. Format 3 records each sample's orders after its name, the
// smooth, the background and the comb, and a file of any other format errors on read.
#define FLATTEN_FORMAT 3u

#define FLATTEN_HEAD_LIMBS 5u

// A shard of one parent's crystals. A parent of many images keeps each image as a lattice of its own. A lift across
// two images of other scenes costs bytes and gains none. The shard holds a crystal for each image in the
// parent's order, then the parent's construction set.
//
// An image over the ingest's memory budget goes as a grid of square tiles, a crystal for each tile in row order. A
// tile of one value throughout has no crystal: the construction set's grid record holds its value (fits.h,
// tiff.h).
//
// The parts are a stack. A part is a tag, its bytes, and the same tag again. A tag has four words of 8 bytes, the low
// byte first. They are the part's kind, the count of its bytes, the place of the part in the file, and the CRC-64 of
// those three (crc.h). A push thus appends and changes no byte before it, and a pop takes the last part off. The shard
// has no end tag.
//
// A reader walks the tags from the head. A part can hold any bytes, a whole shard among them, and a push can stop at
// any byte. The walk takes each part whole, and it never reads a tag inside one. The place of a part tells it from a
// part of a shard inside it. arto holds the proofs (theory/noise_catalog/NoiseCatalog/Stack.lean).
//
// A push that stopped is not damage. It leaves fewer bytes than a tag, or a whole first tag whose part reaches past the
// end of the file. The CRC tells such a tag from one that the disk damaged. A writer takes the bytes of a stopped push
// off, and it takes nothing off a damaged shard.
//
// The head names the parent's format after the format word. A grid whose tiles are all constant has no crystal,
// and the head alone then tells the bridge which format to write.
//
// The seal of a crystal in a shard holds its sample root and its stream root alone (KREP_CRYSTAL_SHARD_ROOTS). The
// side root and the members root are the roots of the shard's one construction set. A reader computes them from that
// part before it checks the sample root, which seals them. Thus the shard holds no copy of them
#define KSH_FORMAT_PARTS 7u

// The format and the number in the k-file's head of a shard that can hold files of its parent (KSH_PART_FILE). Every
// other shard has KSH_FORMAT_PARTS and the written number of its type (krep_head.h). The two go together, and a reader
// refuses one of them with the other's. A reader that knows no file part thus names a later version, and no damage
#define KSH_FORMAT_FILES 8u
#define KSH_LAYOUT_FILES 3u

// the limbs of the head after the k-file's: the format word and the parent's format (KrepParent)
#define KSH_HEAD_LIMBS 2u

// The kinds of a shard's parts. The noise floor is the stochastic noise of the crystals. A change is one write to a
// file of the parent.
//
// A file is one file of the parent, its bytes as they are, where no coder here writes it again from the crystals. The
// files lie after the crystals and before the construction set, whose records name them by their order
#define KSH_PART_CRYSTAL 1u
#define KSH_PART_CONSTRUCTION 2u
#define KSH_PART_NOISE_FLOOR 3u
#define KSH_PART_CHANGE 4u
#define KSH_PART_FILE 5u
#define KSH_PART_LAST KSH_PART_FILE

// the words of a tag and its bytes: the part's kind, the count of its bytes, its place in the file, and their CRC-64
#define KSH_TAG_WORDS 4u
#define KSH_TAG_BYTES 32u

#endif
