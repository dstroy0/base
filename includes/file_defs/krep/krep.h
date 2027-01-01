// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
#ifndef KREP_H
#define KREP_H

#include "base/ingest/ingest.h"
#include "krep_sections.h"
#include "platform/platform.h"

#include "../kbo/kbo.h"
#include "../kcr/kcr.h"
#include "../kcs/kcs.h"
#include "../kip/kip.h"
#include "../knf/knf.h"
#include "../ksh/ksh.h"
#include "krep_head.h"

#ifdef __cplusplus
extern "C"
{
#endif

    // The write of a k-file: a cell of the temporary tier at the count of the file's bytes, and the line over it. The
    // caller counts the bytes of a k-file before the write, thus the cell does not grow
    typedef struct
    {
        char *cell;               // The cell of the file's bytes, EMBED_NULL before the begin and after the end.
        unsigned long long bytes; // The bytes of the file.
        VerbaLinea line;          // The line that the writes go through.
    } KrepFileWrite;

// The kinds of the bytes of a read of a k-file. The store holds them, or a map of the disk's file does. Or a cell of
// the pool holds a read past the cache of the system
#define KREP_READ_STORE 0
#define KREP_READ_MAPPED 1
#define KREP_READ_CELL 2

    // The read of a k-file: its bytes, their count, and the place of the next read. In a run, the bytes are as the run
    // stores them. With no run, the store's body maps the disk's file, or reads it past the cache into a cell
    typedef struct
    {
        const unsigned char *bytes; // The bytes of the file [BORROWS].
        unsigned long long size;    // The bytes at bytes.
        unsigned long long at;      // The place of the next read.
        int mapped;                 // KREP_READ_STORE, KREP_READ_MAPPED or KREP_READ_CELL.
        unsigned char *cell;        // The cell of a read past the cache [OWNS], or EMBED_NULL for any other read.
    } KrepFileRead;

    // The write of a k-file of `bytes` bytes begun. The result is 1, or 0 where the pool cannot meet its cell
    int krep_file_begun(KrepFileWrite *write, unsigned long long bytes);

    // The k-file written as the file at `path` through the program's store (krep_store_written). That is where `whole`
    // is 1 and the line holds the count of bytes. The cell goes back in each case. The result is 1 where the file went,
    // else 0
    int krep_file_ended(KrepFileWrite *write, const char *path, int whole);

    // The bytes of the k-file at `path` taken, the next read at the first. The result is 1, or 0 where the file is
    // neither the run's nor the disk's
    int krep_file_taken(KrepFileRead *read, const char *path);

    // the bytes of a k-file let go: the map of the disk's file ended, or the cell of the read given back
    void krep_file_given(KrepFileRead *read);

    // `count` bytes at `bytes` written after those before: 1, or 0 where they did not go
    int krep_bytes_write(VerbaLinea *line, const void *bytes, embed_word count);

    // `count` bytes of the file into `to`, the next read past them: 1, or 0 where the file ends before them
    int krep_bytes_read(KrepFileRead *read, void *to, embed_word count);

    // the head of a k-file of the type `type` written: 1, or 0 where it did not go
    int krep_head_write(VerbaLinea *line, const char *type);

    // The head of a k-file read. 1 where it is a k-file of the type `type` whose number of layout this reader takes
    // (krep_head.h), else 0
    int krep_head_read(KrepFileRead *read, const char *type);

    // The head read as krep_head_read reads it. A head that does not pass sets a fault of the form in `error`: type
    // ENGINE_ERROR_LOGIC of module ENGINE_MODULE_KREP. 1, or 0 with the error set
    int krep_head_checked(KrepFileRead *read, const char *type, EngineError *error);

    // The refusal of the k-file at `path`, named from its head alone, put on `line`. The name tells a later layout from
    // one that this reader does not know. It also tells a number below the written one from a damaged file. It ends
    // with the number of the file and the numbers that this reader takes. 1, or 0 with nothing put where the file holds
    // no k-file head of a type of krep_head.h
    int krep_layout_said(const char *path, VerbaLinea *line);

    // The refusal of the k-file at `path` as krep_layout_said names it, where `error` is a fault of the form that krep
    // set: type ENGINE_ERROR_LOGIC of module ENGINE_MODULE_KREP. A fault of the disk or of memory gets no name. 1, or 0
    // with nothing put
    int krep_refusal_said(const EngineError *error, const char *path, VerbaLinea *line);

    // `count` words, each its eight bytes from the lowest, written: 1, or 0 where they did not go
    int krep_words_write(VerbaLinea *line, const unsigned long long *words, embed_word count);

    // `count` words of the file, each its eight bytes from the lowest, into `words`: 1, or 0 where the file ends first
    int krep_words_read(KrepFileRead *read, unsigned long long *words, embed_word count);

    // `count` limbs, each its four bytes from the lowest, written: 1, or 0 where they did not go
    int krep_limbs_write(VerbaLinea *line, const unsigned int *limbs, embed_word count);

    // `count` limbs of the file, each its four bytes from the lowest, into `limbs`: 1, or 0 where the file ends first
    int krep_limbs_read(KrepFileRead *read, unsigned int *limbs, embed_word count);

    typedef struct
    {
        const char *path;
        EngineStream *stream;
        EngineSeal *seal;
        EngineError *error;
    } KrepCrystalRequest;

    // The head's words of `stream`, in kcr.h's order. The first crystal of a shard gives the base of the others
    void krep_crystal_words(const EngineStream *stream, unsigned long long head[KREP_CRYSTAL_HEAD_WORDS]);

    // The bytes of the crystal of `stream`. `base` is EMBED_NULL for a crystal file. For a crystal of a shard it is the
    // shard's base: all 0 for the first crystal, then the first crystal's words (kcr.h)
    unsigned long long krep_crystal_bytes(const EngineStream *stream, const unsigned long long *base);

    // 1 where the ranks of `stream` are a part that a crystal's head can hold. That is no ranks and no rank bits, or
    // ranks of an element of 4 or 8 bytes with no basis. Then the ranks' bits are not 0, and the table starts at the
    // next limb inside the stream. A coder keeps a stream of ranks only where this holds
    int krep_ranks_held(const EngineStream *stream);

    int krep_crystal_write(const KrepCrystalRequest *request);

    // The crystal file at the path of the request, into its stream and its seal. The call checks the layout and the
    // size of the file. It does not check the content: the seal holds the roots that the file names. The caller makes
    // the roots again from the stream and the decoded lanes, and compares them before it trusts either. 1, or 0 with
    // the error set
    int krep_crystal_read(const KrepCrystalRequest *request);

    // The crystal of `stream` and `seal` written through `line`. With `base` EMBED_NULL these are the bytes of a
    // crystal file. Otherwise they are a part of a shard against that base, with no k-file head and two roots. 1, or 0
    // with the error set
    int krep_crystal_put(VerbaLinea *line, const EngineStream *stream, const EngineSeal *seal,
                         const unsigned long long *base, EngineError *error);

    // The crystal in the bytes of `read` from its next read, which must end at the end of them. `base` is as
    // krep_crystal_put takes it. The call does not check the content, and the seal is the work of the caller, as after
    // krep_crystal_read. 1, or 0 with the error set and the stream and seal released
    int krep_crystal_parse(KrepFileRead *read, EngineStream *stream, EngineSeal *seal, const unsigned long long *base,
                           EngineError *error);

    // The head of the crystal file at `path` into `stream`, with no part of its stream, and its first root into `root`
    // where that is not EMBED_NULL. The call refuses a file whose size is not the one that its head gives. No seal
    // checks the head here, and only a read of the whole crystal with its seal does. 1, or 0 with the error set
    int krep_crystal_head(const char *path, EngineStream *stream, EngineSignum *root, EngineError *error);

    void krep_crystal_release(EngineStream *stream);

    // The path of the construction set beside the crystal at `crystal` into `out`. That is the crystal's path with
    // ".kcs" for ".kcr", or with ".kcs" after it where it has no ".kcr" (kcs.h). 1, or 0 where `capacity` holds too
    // few bytes
    int krep_construction_path(char *out, embed_word capacity, const char *crystal);

    // The bytes of the construction set in its file, its members coded (kcr_bytes.c). 0 where the set has no leaf or
    // the code fails
    unsigned long long krep_construction_bytes(const EngineSideBytes *side);

    // the bytes that the construction set holds in memory, its members before their code
    unsigned long long krep_construction_held(const EngineSideBytes *side);

    // The parent's construction set of `side` written at `path`: 1, or 0 with the error set. `side` has leaves
    int krep_construction_write(const char *path, const EngineSideBytes *side, EngineError *error);

    // The parent's construction set at `path` read into `side`, which the read clears first. It must hold `leaves`
    // members, as the crystal's head counts them. 1, or 0 with the error set and `side` released
    int krep_construction_read(const char *path, unsigned long long leaves, EngineSideBytes *side, EngineError *error);

    // The construction set of `side` written through `line`, as krep_construction_write puts it in its file
    int krep_construction_put(VerbaLinea *line, const EngineSideBytes *side, EngineError *error);

    // The count of leaves the construction set in the bytes of `read` holds, from its head. The read stays where it
    // was. A shard's set gives its own count this way, since a tiled image has more crystals than leaves
    int krep_construction_counted(const KrepFileRead *read, unsigned long long *leaves, EngineError *error);

    // The construction set in the bytes of `read`, as krep_construction_read reads its file
    int krep_construction_parse(KrepFileRead *read, unsigned long long leaves, EngineSideBytes *side,
                                EngineError *error);

    // One part of a shard: its kind (ksh.h) and its bytes, a whole crystal or construction set
    typedef struct
    {
        unsigned long long kind;
        const unsigned char *bytes; // [BORROWS] the caller's bytes on a write; EMBED_NULL on an index.
        unsigned long long count;
        unsigned long long at; // where the part's bytes start in the file, on an index.
    } KrepShardPart;

    // A shard begun at `path`: its head, its format and its parent's format (KrepParent), with no part yet. Where
    // `files` is 1, the shard can hold files of its parent, and it has the format and the number of such a shard
    // (ksh.h). The call refuses while a shard that krep_shard_resumed opened has no end. 1, or 0 with the error set
    int krep_shard_begun(const char *path, unsigned int parent, int files, EngineError *error);

    // `part` pushed after the parts before it: its tag, its bytes and its tag again (ksh.h). After a push that failed
    // the shard takes no part more. 1, or 0 with the error set
    int krep_shard_appended(const char *path, const KrepShardPart *part, EngineError *error);

    // The end of the shard's write. Where `whole` is 1, the shard goes to the storage device and then into its place,
    // with its seal where the store seals it. A shard that krep_shard_resumed opened is in its place, and its pushes go
    // to the device.
    //
    // Where `whole` is 0 or a push failed, a new shard goes away, and the file at the path stays as it was before
    // krep_shard_begun. A resumed shard keeps its bytes to its last sync. The caller thus removes no file at the path
    // after an answer of 0. 1, or 0 with the error set where `whole` was 1
    int krep_shard_ended(const char *path, int whole, EngineError *error);

    // The shard that is at `path` opened for more parts, with its lock taken. The parts and the parent come as
    // krep_shard_walked gives them. The call takes the bytes of a stopped push off. It refuses a damaged shard and
    // changes nothing in it. It also refuses a shard that another writer holds, and one that the store seals.
    // krep_shard_ended gives the lock back. 1, or 0 with the error set
    int krep_shard_resumed(const char *path, unsigned int *parent, KrepShardPart *parts, unsigned long long capacity,
                           unsigned long long *count, EngineError *error);

    // The parts that krep_shard_resumed and the pushes after it put, sent to the storage device. A writer syncs the
    // parts before it pushes the construction set that names them, and it syncs that set before it answers. 1, or 0
    // with the error set
    int krep_shard_synced(const char *path, EngineError *error);

    // The last part of a resumed shard taken off, with every byte before it as it was. The shard keeps its head. A pop
    // is final: the file loses the part at once, a part that a sync kept too, and no end gives it back.
    //
    // A writer that changes the construction set pushes the new one after the old one. It never pops the old one first,
    // as a stop before the new one would leave parts that no set names. 1, or 0 with the error set where the shard has
    // no part
    int krep_shard_popped(const char *path, EngineError *error);

    // The parts of the shard at `path`, found from its head and its tags alone, each read by its place in the file. A
    // reader then holds one part at a time and never the whole shard. `*count` takes the count of parts, and `parts`
    // takes up to `capacity` of them: EMBED_NULL and 0 count them alone. `*parent` takes the parent's format where
    // `parent` is not EMBED_NULL. The last part must end the file. 1, or 0 with the error set
    int krep_shard_indexed(const char *path, unsigned int *parent, KrepShardPart *parts, unsigned long long capacity,
                           unsigned long long *count, EngineError *error);

    // What a walk of a shard found after its last whole part. KREP_SHARD_WHOLE names the end of the file, and
    // KREP_SHARD_TORN a push that stopped. KREP_SHARD_DAMAGED names any other bytes, and whole parts can lie after them
    typedef enum
    {
        KREP_SHARD_WHOLE = 0,
        KREP_SHARD_TORN = 1,
        KREP_SHARD_DAMAGED = 2
    } KrepShardState;

    // Where a walk of a shard ended: the place after its last whole part, the size of the file, and what lies between
    typedef struct
    {
        unsigned long long at;
        unsigned long long size;
        KrepShardState state;
        // 1 where the head is that of a shard that can hold files of its parent
        int files;
    } KrepShardEnd;

    // The same parts of the shard at `path` up to the first place that holds no whole part, which `*end` takes. A
    // writer cuts the file at that place where the state is KREP_SHARD_TORN, and in no other state. A reader that needs
    // the whole shard calls krep_shard_indexed. 1, or 0 with the error set
    int krep_shard_walked(const char *path, unsigned int *parent, KrepShardPart *parts, unsigned long long capacity,
                          unsigned long long *count, KrepShardEnd *end, EngineError *error);

    // the bytes of `part`, from krep_shard_indexed, read into `out`, which has room for its count. 1, or 0 with the
    // error set
    int krep_shard_part_read(const char *path, const KrepShardPart *part, unsigned char *out, EngineError *error);

    // The head of the crystal `part` of the shard at `path` into `stream`: its extent, bits and parent. The call reads
    // the bytes of the head alone, against the shard's `base`. The stream holds no cell. 1, or 0 with the error set
    int krep_shard_part_head(const char *path, const KrepShardPart *part,
                             const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS], EngineStream *stream,
                             EngineError *error);

    // The base of the crystals of the shard at `path`, from the first crystal of its `count` parts. All 0 where the
    // shard has no crystal. A reader of one crystal past the first reads this before it. The first crystal itself goes
    // against a base of all 0 (kcr.h). 1, or 0 with the error set
    int krep_shard_base(const char *path, const KrepShardPart *parts, unsigned long long count,
                        unsigned long long base[KREP_CRYSTAL_HEAD_WORDS], EngineError *error);

    void krep_side_release(EngineSideBytes *side);

    void krep_seal_release(EngineSeal *seal);

    int krep_history_write(const char *path, const EngineHistory *history, EngineError *error);

    int krep_history_read(const char *path, EngineHistory *history, unsigned int payload, EngineError *error);

    void krep_history_release(EngineHistory *history);

    int krep_bodies_write(const char *path, const EngineBodyTable *table, EngineError *error);

    int krep_bodies_read(const char *path, EngineBodyTable *table, EngineError *error);

    void krep_bodies_release(EngineBodyTable *table);

    // a target's construction set as read (kcs.h)
    typedef struct
    {
        unsigned long long forms;
        unsigned long long name_words;
        unsigned long long crc;
        unsigned long long *words;
    } KrepFormTable;

    int krep_forms_write(const char *path, const KrepFormTable *table, EngineError *error);

    int krep_forms_read(const char *path, KrepFormTable *table, EngineError *error);

    void krep_forms_release(KrepFormTable *table);

#ifdef __cplusplus
}
#endif

#endif
