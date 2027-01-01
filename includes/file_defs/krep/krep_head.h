// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// krep_head.h: the head every k-file opens with: KREP_MAGIC's eight bytes, the file's four-byte type, and the number of
// its layout as one 32-bit limb
#ifndef KREP_HEAD_H
#define KREP_HEAD_H

#define KREP_HEAD_BYTES 16u

// "KREP" and four zero bytes, the string's own end the last of them
#define KREP_MAGIC "KREP\0\0\0"

// The four bytes of a type as the 32-bit limb that the head holds, low byte first
#define KREP_TYPE_WORD(first_, second_, third_, fourth_)                                                               \
    ((unsigned int)(first_) | ((unsigned int)(second_) << 8u) | ((unsigned int)(third_) << 16u) |                      \
     ((unsigned int)(fourth_) << 24u))

// The limb of the type `type_`, a text of four bytes
#define KREP_TYPE_WORD_OF(type_)                                                                                       \
    KREP_TYPE_WORD((unsigned char)(type_)[0], (unsigned char)(type_)[1], (unsigned char)(type_)[2],                    \
                   (unsigned char)(type_)[3])

// The layouts of the k-files, a row for each type. A row holds the four bytes of the type and the number that a writer
// puts in the head. Then it holds the least and the most number that a reader takes, and the name of the file in a
// refusal.
//
// A reader takes each number from the least to the most. It reads each one up to the written number as the layout of
// today. A number past the written one is that of a file with parts that few files have, and its writer puts it there
// alone. The shard has one such number (KSH_LAYOUT_FILES in ksh.h).
//
// A change of the bytes that a writer puts in a file
// moves the written number of its type. A change of the stream of the coder does too. The least number moves only where
// the reader cannot read the layout of that number
#define KREP_LAYOUTS(row_, arg_)                                                                                       \
    row_(arg_, 'K', 'C', 'R', '\0', 2u, 1u, 2u, "crystal")                                                             \
        row_(arg_, 'K', 'C', 'S', '\0', 2u, 1u, 2u, "construction set")                                                \
            row_(arg_, 'K', 'S', 'H', '\0', 2u, 1u, 3u, "shard")                                                       \
                row_(arg_, 'K', 'N', 'F', '\0', 1u, 1u, 1u, "noise floor")                                             \
                    row_(arg_, 'B', 'A', 'P', 'X', 1u, 1u, 1u, "table of bodies")                                      \
                        row_(arg_, 'I', 'M', 'P', '\0', 1u, 1u, 1u, "key")                                             \
                            row_(arg_, 'K', 'Q', 'R', '\0', 1u, 1u, 1u, "query record")                                \
                                row_(arg_, 'K', 'S', 'G', '\0', 1u, 1u, 1u, "seal")                                    \
                                    row_(arg_, 'K', 'S', 'A', '\0', 1u, 1u, 1u, "list of approvals")                   \
                                        row_(arg_, 'K', 'S', 'K', '\0', 1u, 1u, 1u, "secret key")                      \
                                            row_(arg_, 'K', 'P', 'K', '\0', 1u, 1u, 1u, "public key")

#define KREP_LAYOUT_WRITTEN_ROW(word_, first_, second_, third_, fourth_, written_, least_, most_, name_)               \
    ((word_) == KREP_TYPE_WORD(first_, second_, third_, fourth_)) ? (written_):

#define KREP_LAYOUT_LEAST_ROW(word_, first_, second_, third_, fourth_, written_, least_, most_, name_)                 \
    ((word_) == KREP_TYPE_WORD(first_, second_, third_, fourth_)) ? (least_):

#define KREP_LAYOUT_MOST_ROW(word_, first_, second_, third_, fourth_, written_, least_, most_, name_)                  \
    ((word_) == KREP_TYPE_WORD(first_, second_, third_, fourth_)) ? (most_):

#define KREP_LAYOUT_NAME_ROW(word_, first_, second_, third_, fourth_, written_, least_, most_, name_)                  \
    ((word_) == KREP_TYPE_WORD(first_, second_, third_, fourth_)) ? (name_):

// The number that a writer puts in the head of the type of limb `word_`. 0 for a type with no row, and no reader takes
// 0
#define KREP_LAYOUT_WRITTEN(word_) (KREP_LAYOUTS(KREP_LAYOUT_WRITTEN_ROW, word_) 0u)

// The least number that a reader takes in the head of the type of limb `word_`. 1 for a type with no row
#define KREP_LAYOUT_LEAST(word_) (KREP_LAYOUTS(KREP_LAYOUT_LEAST_ROW, word_) 1u)

// The most number that a reader takes in the head of the type of limb `word_`. 0 for a type with no row
#define KREP_LAYOUT_MOST(word_) (KREP_LAYOUTS(KREP_LAYOUT_MOST_ROW, word_) 0u)

// The name in a refusal of a file of the type of limb `word_`. "k-file" for a type with no row
#define KREP_LAYOUT_NAME(word_) (KREP_LAYOUTS(KREP_LAYOUT_NAME_ROW, word_) "k-file")

#endif
