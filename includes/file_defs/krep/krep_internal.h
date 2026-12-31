// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// What the krep_*.c pieces share: its includes, types and the functions one piece calls in another
#ifndef KREP_INTERNAL_H
#define KREP_INTERNAL_H

#include "platform/platform.h"
#include "krep.h"
#include "krep_store.h"

#include "../../codecs/crc/crc.h"
#include "../kcr/tower_level.h"
#include "endian/endian.h"

#define KREP_CHECK(condition_, evacaddr_, error_, type_)                                                               \
    engine_error_check((condition_), (type_), ENGINE_MODULE_KREP, (unsigned int)__LINE__, (const void *)(evacaddr_),   \
                       (error_))

#define KREP_IO(condition_, evacaddr_, error_)                                                                         \
    engine_io_check((condition_), ENGINE_MODULE_KREP, (unsigned int)__LINE__, (const void *)(evacaddr_), (error_))

_Static_assert(KREP_HEAD_RANK_BITS + 1 == KREP_CRYSTAL_HEAD_WORDS, "the crystal's head words end at its rank bits");

// the mask of a head holds a bit for each word in one length of at most 3 bytes
_Static_assert(KREP_CRYSTAL_HEAD_WORDS <= 21u, "a head's mask fits 21 bits");

_Static_assert(EMBED_SIZEOF(EngineSignum) == ENGINE_SIGNUM_BYTES, "a signum is its 32 bytes and nothing more");

unsigned long long krep_lanes(const unsigned long long extent[4]);

// The bytes of a read file that the read has not reached. A count from the head bounds a cell only where these hold
// what it counts
unsigned long long krep_remaining(const KrepFileRead *crystal);

int krep_seal_read(KrepFileRead *crystal, const unsigned long long head[KREP_CRYSTAL_HEAD_WORDS], unsigned int roots,
                   EngineSeal *seal, EngineError *error);

// the roots that a crystal holds: all four in a crystal file, where `base` is EMBED_NULL, else KREP_CRYSTAL_SHARD_ROOTS
unsigned int krep_crystal_roots(const unsigned long long *base);

// The crystal's head from the read's place into `stream` and `head`. `base` is EMBED_NULL for a crystal file, which
// opens with the k-file's head, and the shard's base for a crystal of a shard (kcr.h)
int krep_crystal_head_from(const void *subject, KrepFileRead *crystal, const unsigned long long *base,
                           EngineStream *stream, unsigned long long head[KREP_CRYSTAL_HEAD_WORDS], EngineError *error);

// the most bytes of a path that a write beside its place takes, with the end of the text
#define KREP_BESIDE_PATH_BYTES 4096u

// A k-file in its write beside its place, with no seal:
//   - the handle of the file beside the place, -1 where no file is open.
//   - the place of the file, and the place of its write: the place with a dot, the id of the process and
//     KREP_BESIDE_SUFFIX after it.
typedef struct
{
    long long file;
    char path[KREP_BESIDE_PATH_BYTES];
    char part[KREP_BESIDE_PATH_BYTES];
} KrepBeside;

// The end of the name of a k-file in its write, after a dot and the id of the process. Two processes that write one
// place thus have a file each, and the last move gives the place its file whole. A run that stops leaves its file. No
// read takes it as a k-file
#define KREP_BESIDE_SUFFIX ".writing"

// The write of the file `path` begun beside its place. The result is 1, or 0 where the path does not fit or the system
// does not make the file
int krep_beside_begun(KrepBeside *beside, const char *path);

// `count` bytes at `bytes` written after those before: 1, or 0 where they did not go
int krep_beside_put(KrepBeside *beside, const void *bytes, unsigned long long count);

// The write ended. Where `whole` is 1, the file goes to the storage device, then into its place, and the names of
// its folder go to the device too. Else the file beside the place goes away. The result is 1 where the file is in its
// place on the device, else 0. Where only the sync of the folder failed, the new file is in its place, and a loss of
// power can take its name away
int krep_beside_ended(KrepBeside *beside, int whole);

#endif
