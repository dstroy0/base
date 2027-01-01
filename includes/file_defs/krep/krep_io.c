// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// krep_io.c: words, limbs, the head, the seal and the parent's construction set
#include "../kcr/kcr_codec.h"
#include "base/error_frame/error_note.h"
#include "base/whole_file/whole_file.h"
#include "cellularum_laboro/cellularum_laboro.h"
#include "formats/side_cells.h"
#include "krep_internal.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

// The shard in its write. One shard is in its write at a time. `writing` is 1 while `file` holds a new shard beside its
// place, with its seal where the store seals it. A resumed shard is in its place already, and it takes its pushes
// there. Its path is in `file` alone, and `file` has no handle then.
//
// `place` is the bytes of the shard so far, where its next part starts. `open` is 1 from the begin of the shard to its
// end, or to its first failed put. A failed put can leave some of its bytes, and `place` then counts too few
typedef struct
{
    WholeFile file;
    int writing;
    unsigned long long place;
    int open;
    int resumed;              // 1 while a resumed shard holds its lock.
    long long lock;           // the lock of a resumed shard.
    unsigned long long kept;  // the bytes of a resumed shard that the storage device has.
    unsigned long long kinds; // the last kind of part that the shard holds.
} KrepShardCtx;

static KrepShardCtx s_krep_shard;

// `count` bytes at `bytes` after the shard's bytes before, through the writer that holds it
static int krep_shard_put(const void *bytes, unsigned long long count)
{
    const int put = (s_krep_shard.writing != 0) ? whole_file_put(&s_krep_shard.file, (const char *)bytes, count)
                                                : ((s_krep_shard.resumed != 0) &&
                                                   (platform_file_appended(s_krep_shard.file.path, bytes, count) != 0));
    s_krep_shard.place += (put != 0) ? count : 0ULL;
    s_krep_shard.open = s_krep_shard.open && (put != 0);
    return put;
}

int krep_bytes_write(VerbaLinea *line, const void *bytes, embed_word count)
{
    return (mmgr_line_put_n(line, (const char *)bytes, count) == count) ? 1 : 0;
}

int krep_bytes_read(KrepFileRead *read, void *to, embed_word count)
{
    if ((read->at > read->size) || ((read->size - read->at) < (unsigned long long)count))
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = to, .src = read->bytes + read->at, .bytes = count);
    read->at += (unsigned long long)count;
    return 1;
}

// A k-file holds its words and limbs low byte first. A little-endian host holds them so in memory, and it writes or
// reads them all in one copy. A big-endian host puts each through MMgr endian
int krep_words_write(VerbaLinea *line, const unsigned long long *words, embed_word count)
{
    if (EMBED_BIG_ENDIAN == 0)
    {
        return krep_bytes_write(line, words, count * EMBED_SIZEOF(unsigned long long));
    }
    for (embed_word at = 0u; at < count; at += 1u)
    {
        embed_u8 bytes[8];
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes, .val = words[at], .width = MMGR_ENDIAN_64);
        if (krep_bytes_write(line, bytes, 8u) == 0)
        {
            return 0;
        }
    }
    return 1;
}

int krep_words_read(KrepFileRead *read, unsigned long long *words, embed_word count)
{
    if (EMBED_BIG_ENDIAN == 0)
    {
        return krep_bytes_read(read, words, count * EMBED_SIZEOF(unsigned long long));
    }
    for (embed_word word = 0u; word < count; word += 1u)
    {
        embed_u8 bytes[8];
        if (krep_bytes_read(read, bytes, 8u) == 0)
        {
            return 0;
        }
        words[word] = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = bytes, .width = MMGR_ENDIAN_64);
    }
    return 1;
}

int krep_limbs_write(VerbaLinea *line, const unsigned int *limbs, embed_word count)
{
    if (EMBED_BIG_ENDIAN == 0)
    {
        return krep_bytes_write(line, limbs, count * EMBED_SIZEOF(unsigned int));
    }
    for (embed_word at = 0u; at < count; at += 1u)
    {
        embed_u8 bytes[4];
        (void)EMBED_CALL(parva_extremitas.wr, EndianCfg, .dst = bytes, .val = limbs[at], .width = MMGR_ENDIAN_32);
        if (krep_bytes_write(line, bytes, 4u) == 0)
        {
            return 0;
        }
    }
    return 1;
}

int krep_limbs_read(KrepFileRead *read, unsigned int *limbs, embed_word count)
{
    if (EMBED_BIG_ENDIAN == 0)
    {
        return krep_bytes_read(read, limbs, count * EMBED_SIZEOF(unsigned int));
    }
    for (embed_word limb = 0u; limb < count; limb += 1u)
    {
        embed_u8 bytes[4];
        if (krep_bytes_read(read, bytes, 4u) == 0)
        {
            return 0;
        }
        // a read of 4 bytes is below 2^32 and fits an unsigned int
        limbs[limb] = (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = bytes, .width = MMGR_ENDIAN_32);
    }
    return 1;
}

// the head of the type `type` with the number `number` of its layout
static int krep_head_numbered(VerbaLinea *line, const char *type, unsigned int number)
{
    return (number != 0u) && krep_bytes_write(line, KREP_MAGIC, 8u) && krep_bytes_write(line, type, 4u) &&
           (krep_limbs_write(line, &number, 1u) != 0);
}

int krep_head_write(VerbaLinea *line, const char *type)
{
    return krep_head_numbered(line, type, KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(type)));
}

// The head at the place of the read, taken apart. `*word` takes the limb of its type, and `*number` the number of its
// layout. 1 where the bytes hold the magic and both, else 0
static int krep_head_found(KrepFileRead *read, unsigned int *word, unsigned int *number)
{
    unsigned char magic[8];
    unsigned char named[4] = {0u, 0u, 0u, 0u};
    const int parsed = krep_bytes_read(read, magic, 8u) &&
                       (EMBED_CALL(memor.cmp, MemoriaCfg, .src = magic, .other = KREP_MAGIC, .bytes = 8u) == 0) &&
                       krep_bytes_read(read, named, 4u) && (krep_limbs_read(read, number, 1u) != 0);
    // a read of 4 bytes is below 2^32 and fits an unsigned int
    *word = (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = named, .width = MMGR_ENDIAN_32);
    return parsed;
}

int krep_head_read(KrepFileRead *read, const char *type)
{
    unsigned int word = 0u;
    unsigned int number = 0u;
    const unsigned int wanted = KREP_TYPE_WORD_OF(type);
    return krep_head_found(read, &word, &number) && (word == wanted) && (number >= KREP_LAYOUT_LEAST(wanted)) &&
           (number <= KREP_LAYOUT_MOST(wanted));
}

int krep_head_checked(KrepFileRead *read, const char *type, EngineError *error)
{
    return KREP_CHECK(krep_head_read(read, type) != 0, read, error, ENGINE_ERROR_LOGIC);
}

int krep_layout_said(const char *path, VerbaLinea *line)
{
    KrepFileRead read;
    unsigned int word = 0u;
    unsigned int number = 0u;
    // A store that keeps its files on the disk reads the head alone, as a shard can be larger than the pool. One that
    // keeps them whole gives the file
    unsigned char head[KREP_HEAD_BYTES];
    int there = 0;
    if (krep_store_whole() != 0)
    {
        there = krep_file_taken(&read, path);
    }
    else
    {
        unsigned long long got = 0ULL;
        there = krep_store_read_at(path, 0ULL, head, EMBED_SIZEOF(head), &got);
        read = (KrepFileRead){head, got, 0ULL, KREP_READ_STORE, EMBED_NULL};
    }
    const int parsed = (there != 0) && krep_head_found(&read, &word, &number) && (KREP_LAYOUT_WRITTEN(word) != 0u);
    krep_file_given(&read);
    if (parsed == 0)
    {
        return 0;
    }
    const unsigned int written = KREP_LAYOUT_WRITTEN(word);
    const unsigned int most = KREP_LAYOUT_MOST(word);
    const char *const name = KREP_LAYOUT_NAME(word);
    if ((number >= written) && (number <= most))
    {
        mmgr_line_put(line, "a damaged ");
        mmgr_line_put(line, name);
    }
    else if (number > most)
    {
        mmgr_line_put(line, "a ");
        mmgr_line_put(line, name);
        mmgr_line_put(line, " of a later version than this reader");
    }
    else if (number < KREP_LAYOUT_LEAST(word))
    {
        mmgr_line_put(line, "a ");
        mmgr_line_put(line, name);
        mmgr_line_put(line, " in a layout that this reader does not know");
    }
    else
    {
        mmgr_line_put(line, "a ");
        mmgr_line_put(line, name);
        mmgr_line_put(line, " of version ");
        mmgr_line_decimal(line, (unsigned long long)number, 1u);
        mmgr_line_put(line, " in a layout that this reader does not know, or a damaged one");
    }
    // the number of the file and the numbers that this reader takes
    const unsigned int least = KREP_LAYOUT_LEAST(word);
    mmgr_line_put(line, " (its head holds ");
    mmgr_line_decimal(line, (unsigned long long)number, 1u);
    mmgr_line_put(line, ", and this reader takes ");
    mmgr_line_decimal(line, (unsigned long long)least, 1u);
    if (most != least)
    {
        mmgr_line_put(line, " to ");
        mmgr_line_decimal(line, (unsigned long long)most, 1u);
    }
    mmgr_line_put(line, ")");
    return 1;
}

int krep_refusal_said(const EngineError *error, const char *path, VerbaLinea *line)
{
    return (error->module == ENGINE_MODULE_KREP) && (error->type == ENGINE_ERROR_LOGIC) && krep_layout_said(path, line);
}

int krep_file_begun(KrepFileWrite *write, unsigned long long bytes)
{
    write->bytes = bytes;
    write->cell = (char *)platform_cell_taken(bytes + 1ULL, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    if (write->cell == EMBED_NULL)
    {
        return 0;
    }
    // a k-file is at max the memory of the process, which an embed_word counts
    write->line = mmgr_line_over(write->cell, (embed_word)(bytes + 1ULL));
    return 1;
}

int krep_file_ended(KrepFileWrite *write, const char *path, int whole)
{
    const int filed = whole && (write->cell != EMBED_NULL) && mmgr_line_ok(&write->line) &&
                      ((unsigned long long)write->line.at == write->bytes) &&
                      (krep_store_written(path, write->cell, write->bytes) != 0);
    platform_cell_released(write->cell, platform_place_g_program_owner);
    write->cell = EMBED_NULL;
    return filed;
}

int krep_file_taken(KrepFileRead *read, const char *path)
{
    read->at = 0ULL;
    read->size = 0ULL;
    read->cell = EMBED_NULL;
    return krep_store_taken(path, read);
}

void krep_file_given(KrepFileRead *read)
{
    if ((read->mapped == KREP_READ_MAPPED) && (read->bytes != EMBED_NULL))
    {
        platform_file_unmapped(read->bytes, read->size);
    }
    // the cell of a read past the cache goes back through the pointer that the pool gave
    platform_cell_released(read->cell, platform_place_g_program_owner);
    read->cell = EMBED_NULL;
    read->bytes = EMBED_NULL;
}

int krep_folder_synced(const char *path)
{
    const embed_word length = EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR);
    const char *const slash =
        EMBED_CALL(cellul.chr_last, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR, .byte = '/');
    const char *const back =
        EMBED_CALL(cellul.chr_last, CatenaFinitaCfg, .src = path, .cap = PLATFORM_TEXT_TO_TERMINATOR, .byte = '\\');
    const char *const cut = ((back != EMBED_NULL) && ((slash == EMBED_NULL) || (back > slash))) ? back : slash;
    char folder[WHOLE_FILE_PATH_MAX_LEN];
    if ((cut == EMBED_NULL) || (length >= EMBED_SIZEOF(folder)))
    {
        // a path with no separator names a file of the folder that the process runs in
        return (cut == EMBED_NULL) && (platform_folder_synced(".") != 0);
    }
    // the cut lies inside the path, and its place is thus not negative. A cut at the start names the root
    const embed_word bytes = (cut == path) ? 1u : (embed_word)(cut - path);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = folder, .src = path, .bytes = bytes);
    folder[bytes] = '\0';
    return platform_folder_synced(folder);
}

// A shard in its write ended, and its file, with its seal, in its place or away. The end of a begin that failed goes
// here too. 1 where the shard is in its place on the device
static int krep_shard_closed(int whole)
{
    s_krep_shard.writing = 0;
    return whole_file_ended(&s_krep_shard.file, whole) && krep_folder_synced(s_krep_shard.file.path);
}

unsigned long long krep_lanes(const unsigned long long extent[4])
{
    unsigned long long lanes = 1ULL;
    for (unsigned int axis = 0u; axis < 4u; axis += 1u)
    {
        if ((extent[axis] == 0ULL) || (extent[axis] > (1ULL << 40u)) || (lanes > ((1ULL << 40u) / extent[axis])))
        {
            return 0ULL;
        }
        lanes *= extent[axis];
    }
    return lanes;
}

static unsigned long long krep_member_words(unsigned long long leaves)
{
    return (leaves != 0ULL) ? ((6ULL * leaves) + 2ULL) : 0ULL;
}

// A coded part goes behind its length, 7 bits a byte, the low bits first. The construction set's members go as the
// code of a run of bytes (kcr_bytes.c)
#define KREP_LENGTH_BYTES 10u

// the bytes of `value` as a length
static unsigned long long krep_length_bytes(unsigned long long value)
{
    unsigned long long bytes = 1ULL;
    for (unsigned long long rest = value >> 7u; rest != 0ULL; rest >>= 7u)
    {
        bytes += 1ULL;
    }
    return bytes;
}

// `value` as a length on the line. 1, or 0 where the put fails
static int krep_length_put(VerbaLinea *line, unsigned long long value)
{
    unsigned char head[KREP_LENGTH_BYTES];
    unsigned long long at = 0ULL;
    for (unsigned long long rest = value; at < KREP_LENGTH_BYTES; rest >>= 7u)
    {
        head[at] = (unsigned char)((rest & 0x7FULL) | ((rest >= 0x80ULL) ? 0x80ULL : 0ULL));
        at += 1ULL;
        if (rest < 0x80ULL)
        {
            break;
        }
    }
    return krep_bytes_write(line, head, (embed_word)at) != 0;
}

// One number from the read's place into `value`, 7 bits a byte. 1, or 0 where it runs past the file or past
// KREP_LENGTH_BYTES. A number has one form alone, the one that krep_length_put writes. A last byte of 0 after another
// byte adds nothing, and the tenth byte holds bit 63 alone. The read refuses every other form
static int krep_number_read(KrepFileRead *read, unsigned long long *value)
{
    unsigned long long number = 0ULL;
    int ended = 0;
    int least = 0;
    for (unsigned int part = 0u; (part < KREP_LENGTH_BYTES) && !ended && (read->at < read->size); part += 1u)
    {
        const unsigned char byte = read->bytes[read->at];
        read->at += 1ULL;
        number |= (unsigned long long)(byte & 0x7Fu) << (7u * part);
        ended = (byte & 0x80u) == 0u;
        least = ((part == 0u) || (byte != 0u)) && (((part + 1u) < KREP_LENGTH_BYTES) || (byte <= 1u));
    }
    *value = number;
    return ended && least;
}

// one length from the read's place into `value`: 1, or 0 where it does not read or the bytes it counts pass the file
static int krep_length_read(KrepFileRead *read, unsigned long long *value)
{
    return krep_number_read(read, value) && (*value <= krep_remaining(read));
}

// The words of a head, each as a number of 7 bits a byte. A head's words are mostly small, and so its numbers take few
// bytes. These calls put them, read them and count their bytes
static int krep_numbers_put(VerbaLinea *line, const unsigned long long *numbers, embed_word count)
{
    int ok = 1;
    for (embed_word at = 0u; ok && (at < count); at += 1u)
    {
        ok = krep_length_put(line, numbers[at]);
    }
    return ok;
}

static int krep_numbers_read(KrepFileRead *read, unsigned long long *numbers, embed_word count)
{
    int ok = 1;
    for (embed_word at = 0u; ok && (at < count); at += 1u)
    {
        ok = krep_number_read(read, &numbers[at]);
    }
    return ok;
}

static unsigned long long krep_numbers_bytes(const unsigned long long *numbers, embed_word count)
{
    unsigned long long bytes = 0ULL;
    for (embed_word at = 0u; at < count; at += 1u)
    {
        bytes += krep_length_bytes(numbers[at]);
    }
    return bytes;
}

void krep_crystal_words(const EngineStream *stream, unsigned long long head[KREP_CRYSTAL_HEAD_WORDS])
{
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &head[KREP_HEAD_EXTENT], .src = stream->extent,
               .bytes = 4u * EMBED_SIZEOF(unsigned long long));
    head[KREP_HEAD_BITS] = stream->bits;
    head[KREP_HEAD_LANE_OFFSET] = stream->lane_offset;
    head[KREP_HEAD_LEAVES] = stream->leaves;
    head[KREP_HEAD_PARENT] = stream->parent.format;
    head[KREP_HEAD_PARENT_ELEMENT] = stream->parent.element;
    head[KREP_HEAD_PARENT_AXES] = stream->parent.axes;
    head[KREP_HEAD_PARENT_CHANNELS] = stream->parent.channels;
    head[KREP_HEAD_PARENT_CHANNEL] = stream->parent.channel;
    head[KREP_HEAD_BASIS] = stream->basis;
    head[KREP_HEAD_RANKS] = stream->ranks;
    head[KREP_HEAD_RANK_BITS] = stream->rank_bits;
}

// the base of a crystal file, and of a shard's first crystal
static const unsigned long long krep_no_base[KREP_CRYSTAL_HEAD_WORDS] = {0ULL};

// The mask of `head` against `base` (kcr.h). The bits word goes in every head, as it is the code's own length. A
// shard's crystals can then code at once, each against a base that no code has to finish first
static unsigned long long krep_head_mask(const unsigned long long head[KREP_CRYSTAL_HEAD_WORDS],
                                         const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS])
{
    unsigned long long head_mask = 1ULL << KREP_HEAD_BITS;
    for (unsigned int word = 0u; word < KREP_CRYSTAL_HEAD_WORDS; word += 1u)
    {
        head_mask |= (head[word] != base[word]) ? (1ULL << word) : 0ULL;
    }
    return head_mask;
}

static unsigned long long krep_head_bytes(const unsigned long long head[KREP_CRYSTAL_HEAD_WORDS],
                                          const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS])
{
    const unsigned long long head_mask = krep_head_mask(head, base);
    unsigned long long bytes = krep_length_bytes(head_mask);
    for (unsigned int word = 0u; word < KREP_CRYSTAL_HEAD_WORDS; word += 1u)
    {
        bytes += ((head_mask >> word) & 1ULL) ? krep_length_bytes(head[word]) : 0ULL;
    }
    return bytes;
}

static int krep_head_put(VerbaLinea *line, const unsigned long long head[KREP_CRYSTAL_HEAD_WORDS],
                         const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS])
{
    const unsigned long long head_mask = krep_head_mask(head, base);
    int ok = krep_length_put(line, head_mask);
    for (unsigned int word = 0u; ok && (word < KREP_CRYSTAL_HEAD_WORDS); word += 1u)
    {
        ok = ((head_mask >> word) & 1ULL) ? krep_length_put(line, head[word]) : 1;
    }
    return ok;
}

// The head from the read's place against `base`. 1, or 0 where it does not read, or its mask is not the one that
// krep_head_put writes. Such a mask names a word past the head, leaves out the bits, or names a word that the base
// gives already
static int krep_head_parsed(KrepFileRead *read, const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS],
                            unsigned long long head[KREP_CRYSTAL_HEAD_WORDS])
{
    unsigned long long head_mask = 0ULL;
    int ok = krep_number_read(read, &head_mask) && ((head_mask >> KREP_CRYSTAL_HEAD_WORDS) == 0ULL) &&
             (((head_mask >> KREP_HEAD_BITS) & 1ULL) != 0ULL);
    for (unsigned int word = 0u; ok && (word < KREP_CRYSTAL_HEAD_WORDS); word += 1u)
    {
        head[word] = base[word];
        ok = ((head_mask >> word) & 1ULL) ? krep_number_read(read, &head[word]) : 1;
    }
    return ok && (head_mask == krep_head_mask(head, base));
}

// A crystal file opens with the k-file's head and holds all four roots. A shard's crystal has neither, as the shard
// holds its head and the construction set gives the other two roots
unsigned int krep_crystal_roots(const unsigned long long *base)
{
    return (base == EMBED_NULL) ? ENGINE_SEAL_ROOTS : KREP_CRYSTAL_SHARD_ROOTS;
}

unsigned long long krep_crystal_bytes(const EngineStream *stream, const unsigned long long *base)
{
    unsigned long long head[KREP_CRYSTAL_HEAD_WORDS];
    krep_crystal_words(stream, head);
    return ((base == EMBED_NULL) ? KREP_HEAD_BYTES : 0ULL) +
           krep_head_bytes(head, (base == EMBED_NULL) ? krep_no_base : base) +
           (ENGINE_SIGNUM_BYTES * krep_crystal_roots(base)) + (4ULL * ((stream->bits + 31ULL) / 32ULL));
}

// The crystal holds the first `roots` roots of the seal and no node below them. A node is a signum, which looks random
// to every coder, and the decoded lanes and the stream give each node again. The file's seal beside it (ksg.h) names a
// place that differs
static int krep_seal_write(VerbaLinea *crystal, const EngineSeal *seal, unsigned int roots, EngineError *error)
{
    return KREP_IO(krep_bytes_write(crystal, seal->roots, EMBED_SIZEOF(EngineSignum) * roots) != 0, seal->roots, error);
}

// the lane nodes of `extent`: its rows, its planes, its volumes and one for the lanes, as the seal counts them. 0 for
// an empty extent, or for one past 2^42 lanes
static unsigned long long krep_lane_nodes(const unsigned long long extent[4])
{
    unsigned long long lanes = 1ULL;
    for (unsigned int axis = 0u; axis < 4u; axis += 1u)
    {
        if ((extent[axis] == 0ULL) || (extent[axis] > (1ULL << 42u)) || (lanes > ((1ULL << 42u) / extent[axis])))
        {
            return 0ULL;
        }
        lanes *= extent[axis];
    }
    const unsigned long long volumes = extent[0];
    const unsigned long long planes = volumes * extent[1];
    const unsigned long long rows = planes * extent[2];
    return rows + planes + volumes + 1ULL;
}

int krep_seal_read(KrepFileRead *crystal, const unsigned long long head[KREP_CRYSTAL_HEAD_WORDS], unsigned int roots,
                   EngineSeal *seal, EngineError *error)
{
    // The extent gives the count of the lane nodes, and the bits give the chunks. The bits fit the bytes left, and the
    // head's extent is below 2^42 lanes. Thus a check that makes the nodes again asks the pool for cells of a count
    // that the file bounds
    const unsigned long long bits = head[KREP_HEAD_BITS];
    const unsigned long long nodes = krep_lane_nodes(&head[KREP_HEAD_EXTENT]);
    if (!KREP_CHECK((nodes != 0ULL) && ((bits / 8ULL) <= krep_remaining(crystal)), head, error, ENGINE_ERROR_LOGIC))
    {
        return 0;
    }
    seal->lane_count = nodes;
    seal->chunk_count = (bits + KREP_CRYSTAL_CHUNK_BITS - 1ULL) / KREP_CRYSTAL_CHUNK_BITS;
    return KREP_CHECK(roots <= ENGINE_SEAL_ROOTS, seal, error, ENGINE_ERROR_REQUEST) &&
           KREP_IO(krep_bytes_read(crystal, seal->roots, EMBED_SIZEOF(EngineSignum) * roots) != 0, seal->roots, error);
}

int krep_crystal_put(VerbaLinea *crystal, const EngineStream *stream, const EngineSeal *seal,
                     const unsigned long long *base, EngineError *error)
{
    unsigned long long head[KREP_CRYSTAL_HEAD_WORDS];
    krep_crystal_words(stream, head);
    const embed_word limbs = (embed_word)((stream->bits + 31ULL) / 32ULL);
    // The chunks of the stream start at the bits that KREP_CRYSTAL_CHUNK_BITS sets, and the file holds no offset. The
    // reader counts the chunks and the lane nodes again, and so the seal must hold those counts
    return KREP_CHECK(
               (seal->chunk_count == stream->chunks) &&
                   (stream->chunks == ((stream->bits + KREP_CRYSTAL_CHUNK_BITS - 1ULL) / KREP_CRYSTAL_CHUNK_BITS)) &&
                   (seal->lane_count == krep_lane_nodes(stream->extent)),
               seal, error, ENGINE_ERROR_REQUEST) &&
           ((base != EMBED_NULL) || KREP_IO(krep_head_write(crystal, KREP_TYPE_CRYSTAL) != 0, crystal, error)) &&
           KREP_IO(krep_head_put(crystal, head, (base == EMBED_NULL) ? krep_no_base : base) != 0, head, error) &&
           krep_seal_write(crystal, seal, krep_crystal_roots(base), error) &&
           KREP_IO(krep_limbs_write(crystal, stream->stream, limbs) != 0, stream->stream, error);
}

int krep_crystal_write(const KrepCrystalRequest *request)
{
    if ((request == EMBED_NULL) || (request->error == EMBED_NULL))
    {
        return 0;
    }
    EngineError *const error = request->error;
    if (!KREP_CHECK((request->path != EMBED_NULL) && (request->stream != EMBED_NULL) && (request->seal != EMBED_NULL),
                    request, error, ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    KrepFileWrite write;
    const int begun = KREP_CHECK(krep_file_begun(&write, krep_crystal_bytes(request->stream, EMBED_NULL)) != 0, &write,
                                 error, ENGINE_ERROR_RESOURCE);
    const int ok = begun && krep_crystal_put(&write.line, request->stream, request->seal, EMBED_NULL, error);
    return begun && KREP_IO(krep_file_ended(&write, request->path, ok) != 0, request->path, error) && ok;
}

int krep_crystal_head_from(const void *subject, KrepFileRead *crystal, const unsigned long long *base,
                           EngineStream *stream, unsigned long long head[KREP_CRYSTAL_HEAD_WORDS], EngineError *error)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = head, .bytes = KREP_CRYSTAL_HEAD_WORDS * EMBED_SIZEOF(unsigned long long),
               .val = 0);
    const int ok =
        KREP_IO(crystal->bytes != EMBED_NULL, subject, error) &&
        ((base != EMBED_NULL) || krep_head_checked(crystal, KREP_TYPE_CRYSTAL, error)) &&
        KREP_IO(krep_head_parsed(crystal, (base == EMBED_NULL) ? krep_no_base : base, head) != 0, head, error);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = stream->extent, .src = &head[KREP_HEAD_EXTENT],
               .bytes = 4u * EMBED_SIZEOF(unsigned long long));
    stream->chunks = (head[KREP_HEAD_BITS] + KREP_CRYSTAL_CHUNK_BITS - 1ULL) / KREP_CRYSTAL_CHUNK_BITS;
    stream->bits = head[KREP_HEAD_BITS];
    stream->lane_offset = head[KREP_HEAD_LANE_OFFSET];
    stream->leaves = head[KREP_HEAD_LEAVES];
    stream->parent.format = head[KREP_HEAD_PARENT];
    stream->parent.element = head[KREP_HEAD_PARENT_ELEMENT];
    stream->parent.axes = head[KREP_HEAD_PARENT_AXES];
    stream->parent.channels = head[KREP_HEAD_PARENT_CHANNELS];
    stream->parent.channel = head[KREP_HEAD_PARENT_CHANNEL];
    stream->basis = head[KREP_HEAD_BASIS];
    stream->ranks = head[KREP_HEAD_RANKS];
    stream->rank_bits = head[KREP_HEAD_RANK_BITS];
    const unsigned long long lanes = ok ? krep_lanes(stream->extent) : 0ULL;
    // A rule outside tower_level.h's set gives no level, and bits 16 to 31 name nothing. A form outside kcr.h's set
    // names no stream. A crystal of no rule names no crystal, and a crystal of a rule takes the tower form alone
    const unsigned int rule = KREP_BASIS_RULE(stream->basis);
    const unsigned int form = KREP_BASIS_FORM(stream->basis);
    const int based =
        (rule <= TOWER_LEVEL_LAST) && (((stream->basis >> 16u) & 0xFFFFULL) == 0ULL) && (form <= KREP_FORM_LAST) &&
        ((rule != TOWER_LEVEL_NONE) ? (form == KREP_FORM_TOWER) : (KREP_BASIS_CRYSTAL(stream->basis) == 0ULL));
    // a bridge reads the parent's words to write its file. A head whose parent no bridge knows is thus broken
    const unsigned int element_bytes = KREP_PARENT_ELEMENT_BYTES(stream->parent.element);
    const int parented =
        (stream->parent.format != 0ULL) && (stream->parent.format <= KREP_PARENT_LAST) &&
        ((element_bytes == 1u) || (element_bytes == 2u) || (element_bytes == 4u) || (element_bytes == 8u)) &&
        (KREP_PARENT_ELEMENT_TYPE(stream->parent.element) <= 2u) && (stream->parent.channels != 0ULL) &&
        (stream->parent.channel < stream->parent.channels);
    return ok && KREP_CHECK((lanes != 0ULL) && (stream->chunks <= lanes) && (stream->bits <= (64ULL * lanes)) &&
                                parented && based && krep_ranks_held(stream),
                            head, error, ENGINE_ERROR_LOGIC);
}

int krep_ranks_held(const EngineStream *stream)
{
    // A stream of ranks codes an element of 4 or 8 bytes, with no basis. Its ranks' part ends within the stream, and
    // its table starts at the next limb. A head of no ranks holds no rank bits
    const unsigned int element_bytes = KREP_PARENT_ELEMENT_BYTES(stream->parent.element);
    const unsigned long long rank_limb_bits = 32ULL * ((stream->rank_bits + 31ULL) / 32ULL);
    return (stream->ranks == 0ULL) ? (stream->rank_bits == 0ULL)
                                   : ((stream->ranks <= KREP_RANKS_MOST) && (element_bytes >= 4u) &&
                                      (stream->basis == 0ULL) && (stream->rank_bits != 0ULL) &&
                                      (stream->rank_bits <= stream->bits) && (rank_limb_bits < stream->bits));
}

// the bytes of the file that a read has not reached; a read never passes the size
unsigned long long krep_remaining(const KrepFileRead *crystal)
{
    return (crystal->at <= crystal->size) ? (crystal->size - crystal->at) : 0ULL;
}

// 1 where the members' words, names and side bytes fit the bytes left. A size from the head bounds a cell only once the
// file holds it. Thus a broken head errors before it asks the pool for a cell of its size
static int krep_construction_fit(const KrepFileRead *read, const unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS])
{
    const unsigned long long left = krep_remaining(read);
    const unsigned long long leaves = head[KREP_CONSTRUCTION_LEAVES];
    // each leaf takes six words and the two starts take one more each: 8 (6 leaves + 2) bytes
    if ((leaves == 0ULL) || (leaves > ((left / 8ULL) / 6ULL)))
    {
        return 0;
    }
    const unsigned long long words = 8ULL * krep_member_words(leaves);
    const unsigned long long names = head[KREP_CONSTRUCTION_NAMES_BYTES];
    return (words <= left) && (names <= (left - words)) &&
           (head[KREP_CONSTRUCTION_SIDE_BYTES] == (left - words - names));
}

int krep_starts_rise(const unsigned long long *starts, unsigned long long leaves)
{
    int rises = 1;
    for (unsigned long long leaf = 0ULL; rises && (leaf < leaves); leaf += 1ULL)
    {
        rises = starts[leaf] <= starts[leaf + 1ULL];
    }
    return rises;
}

// 1 where each member says a size that a file can have. A writer of the member adds to that size and sums such sizes
static int krep_members_sized(const unsigned long long *bytes, unsigned long long leaves)
{
    int sized = 1;
    for (unsigned long long leaf = 0ULL; sized && (leaf < leaves); leaf += 1ULL)
    {
        sized = bytes[leaf] <= SIDE_MEMBER_BYTES_MOST;
    }
    return sized;
}

// the name of a member: its first byte and its length
typedef struct
{
    const char *text;
    embed_word length;
} KrepName;

// the order of two names by their bytes. The shorter one of two that begin alike goes first
static int krep_name_order(const void *left, const void *right)
{
    const KrepName *const one = (const KrepName *)left;
    const KrepName *const other = (const KrepName *)right;
    const embed_word shorter = (one->length < other->length) ? one->length : other->length;
    const embed_iword order =
        (shorter != 0u) ? EMBED_CALL(memor.cmp, MemoriaCfg, .src = one->text, .other = other->text, .bytes = shorter)
                        : 0;
    if (order != 0)
    {
        return (order < 0) ? -1 : 1;
    }
    return (one->length < other->length) ? -1 : ((one->length > other->length) ? 1 : 0);
}

// 1 where no two members have one name, else 0 with the name in a note and the error set. A rebuild writes a file for
// each name, and the second file of a name would take the place of the first. A member with no name gives no file of
// its own, and any count of members can have none
static int krep_names_differ(const EngineSideBytes *side, EngineError *error)
{
    const embed_word leaves = (embed_word)side->leaves;
    if (leaves < 2u)
    {
        return 1;
    }
    // the names in their order and the merge end with this call: cells of the temporary tier
    KrepName *const names = (KrepName *)platform_cell_cleared(leaves, EMBED_SIZEOF(KrepName),
                                                              platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    KrepName *const merged = (KrepName *)platform_cell_cleared(leaves, EMBED_SIZEOF(KrepName),
                                                               platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    int ok = KREP_CHECK((names != EMBED_NULL) && (merged != EMBED_NULL), &names, error, ENGINE_ERROR_RESOURCE);
    for (embed_word leaf = 0u; ok && (leaf < leaves); leaf += 1u)
    {
        names[leaf].text = side->names + side->name_start[leaf];
        names[leaf].length = (embed_word)(side->name_start[leaf + 1u] - side->name_start[leaf]);
    }
    ok = ok && KREP_CHECK(EMBED_CALL(memor.sort, MemoriaCfg, .dst = names, .scratch = merged, .count = leaves,
                                     .bytes = EMBED_SIZEOF(KrepName), .order = krep_name_order),
                          names, error, ENGINE_ERROR_LOGIC);
    for (embed_word leaf = 1u; ok && (leaf < leaves); leaf += 1u)
    {
        if ((names[leaf].length != 0u) && (krep_name_order(&names[leaf - 1u], &names[leaf]) == 0))
        {
            EngineNote engine_note;
            engine_note_begun(&engine_note);
            mmgr_line_put(&engine_note.line, "krep: two members have the name ");
            mmgr_line_put_max(&engine_note.line, names[leaf].text, names[leaf].length);
            mmgr_line_ch(&engine_note.line, '\n');
            engine_note_written(&engine_note);
            ok = KREP_CHECK(0, &names[leaf], error, ENGINE_ERROR_LOGIC);
        }
    }
    platform_cell_released(merged, platform_place_g_program_owner);
    platform_cell_released(names, platform_place_g_program_owner);
    return ok;
}

static int krep_members_read(KrepFileRead *read, const unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS],
                             EngineSideBytes *side, EngineError *error)
{
    const embed_word leaves = (embed_word)head[KREP_CONSTRUCTION_LEAVES];
    const unsigned long long names = head[KREP_CONSTRUCTION_NAMES_BYTES];
    const unsigned long long bytes = head[KREP_CONSTRUCTION_SIDE_BYTES];
    side->leaves = head[KREP_CONSTRUCTION_LEAVES];
    // The side is a local of the ingest, which gives it back before its call returns. It outlasts this call, and so it
    // is on the persistent tier
    side->pixel_at = (unsigned long long *)platform_cell_cleared(
        leaves + 1u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->pixel_stored = (unsigned long long *)platform_cell_cleared(
        leaves + 1u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->byte_start = (unsigned long long *)platform_cell_cleared(
        leaves + 1u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->name_start = (unsigned long long *)platform_cell_cleared(
        leaves + 1u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_crc = (unsigned long long *)platform_cell_cleared(
        leaves + 1u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->member_bytes = (unsigned long long *)platform_cell_cleared(
        leaves + 1u, EMBED_SIZEOF(unsigned long long), platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->names =
        (char *)platform_cell_taken((embed_word)names + 1u, platform_place_g_program_owner, PLATFORM_TIER_PERSISTENT);
    side->bytes = (unsigned char *)platform_cell_taken((embed_word)bytes + 1u, platform_place_g_program_owner,
                                                       PLATFORM_TIER_PERSISTENT);
    return KREP_CHECK((side->pixel_at != EMBED_NULL) && (side->pixel_stored != EMBED_NULL) &&
                          (side->byte_start != EMBED_NULL) && (side->name_start != EMBED_NULL) &&
                          (side->member_crc != EMBED_NULL) && (side->member_bytes != EMBED_NULL) &&
                          (side->names != EMBED_NULL) && (side->bytes != EMBED_NULL),
                      side, error, ENGINE_ERROR_RESOURCE) &&
           KREP_IO(krep_words_read(read, side->pixel_at, leaves) != 0, side->pixel_at, error) &&
           KREP_IO(krep_words_read(read, side->pixel_stored, leaves) != 0, side->pixel_stored, error) &&
           KREP_IO(krep_words_read(read, side->byte_start, leaves + 1u) != 0, side->byte_start, error) &&
           KREP_IO(krep_words_read(read, side->name_start, leaves + 1u) != 0, side->name_start, error) &&
           KREP_CHECK((side->byte_start[leaves] == bytes) && (side->name_start[leaves] == names) &&
                          krep_starts_rise(side->byte_start, side->leaves) &&
                          krep_starts_rise(side->name_start, side->leaves),
                      side, error, ENGINE_ERROR_LOGIC) &&
           KREP_IO(krep_words_read(read, side->member_crc, leaves) != 0, side->member_crc, error) &&
           KREP_IO(krep_words_read(read, side->member_bytes, leaves) != 0, side->member_bytes, error) &&
           KREP_CHECK(krep_members_sized(side->member_bytes, side->leaves), side->member_bytes, error,
                      ENGINE_ERROR_LOGIC) &&
           KREP_IO(krep_bytes_read(read, side->names, (embed_word)names) != 0, side->names, error) &&
           krep_names_differ(side, error) &&
           KREP_IO(krep_bytes_read(read, side->bytes, (embed_word)bytes) != 0, side->bytes, error);
}

int krep_construction_path(char *out, embed_word capacity, const char *crystal)
{
    embed_word length = 0u;
    while (crystal[length] != '\0')
    {
        length += 1u;
    }
    const char *const crystal_suffix = ".kcr";
    int suffixed = length >= 4u;
    for (embed_word at = 0u; suffixed && (at < 4u); at += 1u)
    {
        suffixed = crystal[length - 4u + at] == crystal_suffix[at];
    }
    const embed_word stem = suffixed ? (length - 4u) : length;
    if ((stem + 5u) > capacity)
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = crystal, .bytes = stem);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &out[stem], .src = KREP_CONSTRUCTION_SUFFIX, .bytes = 5u);
    return 1;
}

// the bytes of the set's members before their code: the tables, the names and the side bytes
static unsigned long long krep_members_raw(const EngineSideBytes *side)
{
    const unsigned long long leaves = side->leaves;
    return (8ULL * krep_member_words(leaves)) + side->name_start[leaves] + side->byte_start[leaves];
}

// The members as they go before their code, put on the line: the tables, the names and the side bytes
static int krep_members_put(VerbaLinea *out, const EngineSideBytes *side, EngineError *error)
{
    const embed_word leaves = (embed_word)side->leaves;
    return KREP_IO(krep_words_write(out, side->pixel_at, leaves) != 0, side->pixel_at, error) &&
           KREP_IO(krep_words_write(out, side->pixel_stored, leaves) != 0, side->pixel_stored, error) &&
           KREP_IO(krep_words_write(out, side->byte_start, leaves + 1u) != 0, side->byte_start, error) &&
           KREP_IO(krep_words_write(out, side->name_start, leaves + 1u) != 0, side->name_start, error) &&
           KREP_IO(krep_words_write(out, side->member_crc, leaves) != 0, side->member_crc, error) &&
           KREP_IO(krep_words_write(out, side->member_bytes, leaves) != 0, side->member_bytes, error) &&
           KREP_IO(krep_bytes_write(out, side->names, (embed_word)side->name_start[leaves]) != 0, side->names, error) &&
           KREP_IO(krep_bytes_write(out, side->bytes, (embed_word)side->byte_start[leaves]) != 0, side->bytes, error);
}

// The code of the members into a temporary cell, `*code`, which the caller gives back. The members lie in a cell
// above it until the code ends. The answer is the code's length, or ~0 with the error set
static unsigned long long krep_members_coded(const EngineSideBytes *side, unsigned char **code, EngineError *error)
{
    const unsigned long long raw = krep_members_raw(side);
    const unsigned long long bound = kcr_bytes_bound(raw);
    *code = (unsigned char *)platform_cell_taken((embed_word)bound, platform_place_g_program_owner,
                                                 PLATFORM_TIER_TEMPORARY);
    unsigned char *const laid = (*code != EMBED_NULL)
                                    ? (unsigned char *)platform_cell_taken(
                                          (embed_word)raw + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY)
                                    : EMBED_NULL;
    VerbaLinea line = mmgr_line_over((char *)laid, (embed_word)raw + 1u);
    int ok = KREP_CHECK(laid != EMBED_NULL, &laid, error, ENGINE_ERROR_RESOURCE) && krep_names_differ(side, error) &&
             krep_members_put(&line, side, error) &&
             KREP_CHECK(mmgr_line_ok(&line) && ((unsigned long long)line.at == raw), &line, error, ENGINE_ERROR_LOGIC);
    const unsigned long long length = ok ? kcr_bytes_encode(laid, raw, *code, bound) : ~0ULL;
    ok = ok && KREP_CHECK(length <= bound, code, error, ENGINE_ERROR_RESOURCE);
    platform_cell_released(laid, platform_place_g_program_owner);
    return ok ? length : ~0ULL;
}

// the head of the parent's construction set: its kind, its leaves, its side bytes and its names' bytes
static void krep_construction_head(const EngineSideBytes *side, unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS])
{
    const embed_word leaves = (embed_word)side->leaves;
    head[KREP_CONSTRUCTION_KIND] = KREP_CONSTRUCTION_PARENT;
    head[KREP_CONSTRUCTION_LEAVES] = side->leaves;
    head[KREP_CONSTRUCTION_SIDE_BYTES] = side->byte_start[leaves];
    head[KREP_CONSTRUCTION_NAMES_BYTES] = side->name_start[leaves];
}

// the bytes of the set's k-file head and its own head's numbers
static unsigned long long krep_construction_head_bytes(const EngineSideBytes *side)
{
    unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS];
    krep_construction_head(side, head);
    return KREP_HEAD_BYTES + krep_numbers_bytes(head, KREP_CONSTRUCTION_HEAD_WORDS);
}

unsigned long long krep_construction_held(const EngineSideBytes *side)
{
    return (side->leaves != 0ULL) ? (krep_construction_head_bytes(side) + krep_members_raw(side)) : 0ULL;
}

unsigned long long krep_construction_bytes(const EngineSideBytes *side)
{
    if (side->leaves == 0ULL)
    {
        return 0ULL;
    }
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    unsigned char *code = EMBED_NULL;
    const unsigned long long length = krep_members_coded(side, &code, &error);
    platform_cell_released(code, platform_place_g_program_owner);
    return (length != ~0ULL) ? (krep_construction_head_bytes(side) + krep_length_bytes(length) + length) : 0ULL;
}

int krep_construction_put(VerbaLinea *out, const EngineSideBytes *side, EngineError *error)
{
    unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS];
    krep_construction_head(side, head);
    unsigned char *code = EMBED_NULL;
    const unsigned long long length = krep_members_coded(side, &code, error);
    const int ok = (length != ~0ULL) && KREP_IO(krep_head_write(out, KREP_TYPE_CONSTRUCTION_SET) != 0, out, error) &&
                   KREP_IO(krep_numbers_put(out, head, KREP_CONSTRUCTION_HEAD_WORDS) != 0, head, error) &&
                   KREP_IO(krep_length_put(out, length) != 0, out, error) &&
                   KREP_IO(krep_bytes_write(out, code, (embed_word)length) != 0, code, error);
    platform_cell_released(code, platform_place_g_program_owner);
    return ok;
}

int krep_construction_write(const char *path, const EngineSideBytes *side, EngineError *error)
{
    if (error == EMBED_NULL)
    {
        return 0;
    }
    if (!KREP_CHECK((path != EMBED_NULL) && (side != EMBED_NULL) && (side->leaves != 0ULL), &side, error,
                    ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    KrepFileWrite write;
    const int begun =
        KREP_CHECK(krep_file_begun(&write, krep_construction_bytes(side)) != 0, &write, error, ENGINE_ERROR_RESOURCE);
    const int ok = begun && krep_construction_put(&write.line, side, error);
    return begun && KREP_IO(krep_file_ended(&write, path, ok) != 0, path, error) && ok;
}

int krep_construction_counted(const KrepFileRead *read, unsigned long long *leaves, EngineError *error)
{
    // a copy of the read takes the head, and so the parse after it starts at the set's first byte
    KrepFileRead peek = *read;
    unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS] = {0ULL, 0ULL, 0ULL, 0ULL};
    const int ok = KREP_IO(peek.bytes != EMBED_NULL, read, error) &&
                   krep_head_checked(&peek, KREP_TYPE_CONSTRUCTION_SET, error) &&
                   KREP_IO(krep_numbers_read(&peek, head, KREP_CONSTRUCTION_HEAD_WORDS) != 0, head, error) &&
                   KREP_CHECK((head[KREP_CONSTRUCTION_KIND] == KREP_CONSTRUCTION_PARENT) &&
                                  (head[KREP_CONSTRUCTION_LEAVES] != 0ULL),
                              head, error, ENGINE_ERROR_LOGIC);
    *leaves = ok ? head[KREP_CONSTRUCTION_LEAVES] : 0ULL;
    return ok;
}

// The members of the set from their code at the read's place, behind its length. The code fills one temporary cell
// of the members' bytes, which the head counts, and the members then read from that cell. 1, or 0 with the error set
static int krep_members_decoded(KrepFileRead *read, const unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS],
                                EngineSideBytes *side, EngineError *error)
{
    const unsigned long long leaves = head[KREP_CONSTRUCTION_LEAVES];
    const unsigned long long names = head[KREP_CONSTRUCTION_NAMES_BYTES];
    const unsigned long long bytes = head[KREP_CONSTRUCTION_SIDE_BYTES];
    unsigned long long length = 0ULL;
    // each count stays below 2^48, and their sum then fits a word
    const int counted = (leaves != 0ULL) && (leaves < (1ULL << 40u)) && (names < (1ULL << 48u)) &&
                        (bytes < (1ULL << 48u)) && krep_length_read(read, &length) &&
                        ((read->at + length) == read->size);
    if (!KREP_CHECK(counted, head, error, ENGINE_ERROR_LOGIC))
    {
        return 0;
    }
    const unsigned long long raw = (8ULL * krep_member_words(leaves)) + names + bytes;
    unsigned char *const laid = (unsigned char *)platform_cell_taken(
        (embed_word)raw + 1u, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    KrepFileRead members = {laid, raw, 0ULL, 0, EMBED_NULL};
    const int ok =
        KREP_CHECK(laid != EMBED_NULL, &laid, error, ENGINE_ERROR_RESOURCE) &&
        KREP_CHECK(kcr_bytes_decode(&read->bytes[read->at], length, laid, raw) != 0, read, error, ENGINE_ERROR_LOGIC) &&
        KREP_CHECK(krep_construction_fit(&members, head), head, error, ENGINE_ERROR_LOGIC) &&
        krep_members_read(&members, head, side, error) &&
        KREP_CHECK(members.at == members.size, &members, error, ENGINE_ERROR_LOGIC);
    read->at += length;
    platform_cell_released(laid, platform_place_g_program_owner);
    return ok;
}

int krep_construction_parse(KrepFileRead *read, unsigned long long leaves, EngineSideBytes *side, EngineError *error)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    unsigned long long head[KREP_CONSTRUCTION_HEAD_WORDS] = {0ULL, 0ULL, 0ULL, 0ULL};
    const int ok = KREP_IO(read->bytes != EMBED_NULL, read, error) &&
                   krep_head_checked(read, KREP_TYPE_CONSTRUCTION_SET, error) &&
                   KREP_IO(krep_numbers_read(read, head, KREP_CONSTRUCTION_HEAD_WORDS) != 0, head, error) &&
                   KREP_CHECK((head[KREP_CONSTRUCTION_KIND] == KREP_CONSTRUCTION_PARENT) &&
                                  (head[KREP_CONSTRUCTION_LEAVES] == leaves),
                              head, error, ENGINE_ERROR_LOGIC) &&
                   krep_members_decoded(read, head, side, error) &&
                   KREP_CHECK(read->at == read->size, read, error, ENGINE_ERROR_LOGIC);
    if (ok == 0)
    {
        krep_side_release(side);
    }
    return ok;
}

int krep_construction_read(const char *path, unsigned long long leaves, EngineSideBytes *side, EngineError *error)
{
    if (error == EMBED_NULL)
    {
        return 0;
    }
    if (!KREP_CHECK((path != EMBED_NULL) && (side != EMBED_NULL), &side, error, ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = side, .bytes = EMBED_SIZEOF(*side), .val = 0);
    KrepFileRead read;
    const int ok =
        KREP_IO(krep_file_taken(&read, path) != 0, path, error) && krep_construction_parse(&read, leaves, side, error);
    krep_file_given(&read);
    return ok;
}

// the last kind of part that a shard holds, where `files` is 1 for one that can hold files of its parent
static unsigned long long krep_shard_kinds(int files)
{
    return (files != 0) ? KSH_PART_FILE : KSH_PART_CHANGE;
}

int krep_shard_begun(const char *path, unsigned int parent, int files, EngineError *error)
{
    if ((error == EMBED_NULL) ||
        !KREP_CHECK((path != EMBED_NULL) && (parent != 0u) && (parent <= (unsigned int)KREP_PARENT_LAST), &path, error,
                    ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    // A shard goes to the disk a part at a time, each part after the last, and so it holds one part in memory. A run
    // keeps each of its files whole, and so it holds no shard yet
    // The head's bytes, then one byte for the terminator. Each write of the line stores that terminator after its
    // bytes, and so the line's room holds it
    unsigned char head[KREP_HEAD_BYTES + (4u * KSH_HEAD_LIMBS) + 1u];
    VerbaLinea line = mmgr_line_over((char *)head, EMBED_SIZEOF(head));
    const unsigned int limbs[KSH_HEAD_LIMBS] = {(files != 0) ? KSH_FORMAT_FILES : KSH_FORMAT_PARTS, parent};
    const unsigned int number =
        (files != 0) ? KSH_LAYOUT_FILES : KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_SHARD));
    // a resumed shard holds its lock and its kept bytes until krep_shard_ended, and no other shard starts before that
    if (!KREP_CHECK(krep_store_whole() == 0, path, error, ENGINE_ERROR_REQUEST) ||
        !KREP_CHECK(s_krep_shard.resumed == 0, path, error, ENGINE_ERROR_REQUEST) ||
        !KREP_IO(krep_head_numbered(&line, KREP_TYPE_SHARD, number) != 0, &line, error) ||
        !KREP_IO(krep_limbs_write(&line, limbs, KSH_HEAD_LIMBS) != 0, &line, error))
    {
        return 0;
    }
    // a shard that a write before it left open goes away whole, and this one starts on its own writer
    if (s_krep_shard.writing != 0)
    {
        (void)krep_shard_closed(0);
    }
    s_krep_shard.writing = whole_file_begun_as(
        &s_krep_shard.file, path, EMBED_NULL, krep_store_sealed(path) ? WHOLE_FILE_SEAL_BY_TYPE : WHOLE_FILE_SEAL_NONE);
    if (s_krep_shard.writing == 0)
    {
        (void)krep_shard_closed(0);
    }
    s_krep_shard.place = 0ULL;
    s_krep_shard.kinds = krep_shard_kinds(files);
    s_krep_shard.open = 1;
    return KREP_IO(s_krep_shard.writing != 0, path, error) &&
           KREP_IO(krep_shard_put(head, EMBED_SIZEOF(head) - 1u) != 0, path, error);
}

// the CRC-64 of the words of a tag before its last, which holds it
static unsigned long long krep_shard_tag_crc(const unsigned long long words[KSH_TAG_WORDS])
{
    return crc_words(CRC_TABLE, words, KSH_TAG_WORDS - 1u);
}

// the tag of a part after the bytes before it
static int krep_shard_tagged(const char *path, const unsigned long long words[KSH_TAG_WORDS], EngineError *error)
{
    // the tag's words, then one byte for the terminator that each write of the line stores
    unsigned char tag[KSH_TAG_BYTES + 1u];
    VerbaLinea line = mmgr_line_over((char *)tag, EMBED_SIZEOF(tag));
    return KREP_IO(krep_words_write(&line, words, KSH_TAG_WORDS) != 0, &line, error) &&
           KREP_IO(krep_shard_put(tag, line.at) != 0, path, error);
}

int krep_shard_appended(const char *path, const KrepShardPart *part, EngineError *error)
{
    if (!KREP_CHECK((path != EMBED_NULL) && (part != EMBED_NULL) && (part->kind != 0ULL) &&
                        (part->kind <= KSH_PART_LAST) && (part->bytes != EMBED_NULL) && (part->count != 0ULL),
                    &part, error, ENGINE_ERROR_REQUEST) ||
        !KREP_CHECK((s_krep_shard.open != 0) && (part->kind <= s_krep_shard.kinds), path, error, ENGINE_ERROR_LOGIC))
    {
        return 0;
    }
    unsigned long long words[KSH_TAG_WORDS] = {part->kind, part->count, s_krep_shard.place, 0ULL};
    words[KSH_TAG_WORDS - 1u] = krep_shard_tag_crc(words);
    return krep_shard_tagged(path, words, error) &&
           KREP_IO(krep_shard_put(part->bytes, part->count) != 0, path, error) && krep_shard_tagged(path, words, error);
}

// A resumed shard ended: its pushes sent to the storage device where `ok` is 1, and cut off otherwise. The lock goes
// back after both. 1, or 0 with the error set
static int krep_shard_given(int ok, EngineError *error)
{
    const char *const path = s_krep_shard.file.path;
    const int sent = ok && krep_shard_synced(path, error);
    if (sent == 0)
    {
        (void)platform_file_cut(path, s_krep_shard.kept);
    }
    platform_file_unlocked(s_krep_shard.lock);
    s_krep_shard.resumed = 0;
    return sent;
}

int krep_shard_ended(const char *path, int whole, EngineError *error)
{
    int ok = KREP_CHECK(path != EMBED_NULL, &path, error, ENGINE_ERROR_REQUEST) && (whole != 0) &&
             KREP_CHECK(s_krep_shard.open != 0, path, error, ENGINE_ERROR_LOGIC);
    // A resumed shard holds its lock until here, a failed push or a null path included. Any other shard goes
    // to the device and into its place now, with its seal where it has one. A shard that is not whole goes away
    if (s_krep_shard.resumed != 0)
    {
        ok = krep_shard_given(ok, error);
    }
    else
    {
        ok = KREP_IO((s_krep_shard.writing != 0) && (krep_shard_closed(ok) != 0), path, error) && ok;
    }
    s_krep_shard.open = 0;
    return ok;
}

int krep_shard_synced(const char *path, EngineError *error)
{
    const int ok = KREP_CHECK((path != EMBED_NULL) && (s_krep_shard.open != 0) && (s_krep_shard.resumed != 0), &path,
                              error, ENGINE_ERROR_REQUEST) &&
                   KREP_IO(platform_file_synced(path) != 0, path, error);
    s_krep_shard.kept = ok ? s_krep_shard.place : s_krep_shard.kept;
    return ok;
}

// The words of two tags that lie together: the last tag of one part and the first tag of the next
#define KREP_SHARD_PAIR_WORDS (2u * KSH_TAG_WORDS)

// The tag at `at` of the shard `file`, `size` bytes long, and the tag right after it, in one read into `words`. The
// words of a tag that the file does not hold are 0, which is no part's kind. 1, or 0 where the disk does not give the
// bytes that the file holds
static int krep_shard_tags_read(PlatformFile *file, unsigned long long at, unsigned long long size,
                                unsigned long long words[KREP_SHARD_PAIR_WORDS])
{
    unsigned char tags[2u * KSH_TAG_BYTES];
    const unsigned long long whole = (size - at) / KSH_TAG_BYTES;
    // Explicit cast holds a count of 2 tags at most
    const embed_word held = (embed_word)((whole < 2ULL) ? whole : 2ULL);
    KrepFileRead read = {tags, held * KSH_TAG_BYTES, 0ULL, 0, EMBED_NULL};
    EMBED_CALL(memor.set, MemoriaCfg, .dst = words, .bytes = KREP_SHARD_PAIR_WORDS * EMBED_SIZEOF(*words), .val = 0);
    // Explicit cast gives the seek the place in its type, and a file's size fits it
    return (held == 0u) || ((platform_file_seek(file, (long long)at, PLATFORM_FILE_FROM_START) == 0) &&
                            (platform_file_read_items(tags, KSH_TAG_BYTES, held, file) == held) &&
                            (krep_words_read(&read, words, held * KSH_TAG_WORDS) != 0));
}

// 1 where `tag` is the first tag of a part at `at`: a kind up to `kinds`, a count of bytes, its own place, and their
// CRC
static int krep_shard_tag_whole(const unsigned long long tag[KSH_TAG_WORDS], unsigned long long at,
                                unsigned long long kinds)
{
    return (tag[0] != 0ULL) && (tag[0] <= kinds) && (tag[1] != 0ULL) && (tag[2] == at) &&
           (tag[KSH_TAG_WORDS - 1u] == krep_shard_tag_crc(tag));
}

// 1 where a part of `count` bytes and its two tags fit in the `left` bytes from its place to the end of the file
static int krep_shard_part_fits(unsigned long long count, unsigned long long left)
{
    return (left >= (2ULL * KSH_TAG_BYTES)) && (count <= (left - (2ULL * KSH_TAG_BYTES)));
}

// 1 where the head of a shard at `head` holds the number that goes with the format `format`. A shard that can hold
// files has KSH_LAYOUT_FILES, and every other shard a number up to the written one
static int krep_shard_format_held(const unsigned char *head, unsigned int format)
{
    const unsigned long long number =
        EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &head[KREP_HEAD_BYTES - 4u], .width = MMGR_ENDIAN_32);
    return (number == KSH_LAYOUT_FILES) ? (format == KSH_FORMAT_FILES) : (format == KSH_FORMAT_PARTS);
}

int krep_shard_walked(const char *path, unsigned int *parent, KrepShardPart *parts, unsigned long long capacity,
                      unsigned long long *count, KrepShardEnd *end, EngineError *error)
{
    if ((error == EMBED_NULL) || !KREP_CHECK((path != EMBED_NULL) && (count != EMBED_NULL) && (end != EMBED_NULL) &&
                                                 ((parts != EMBED_NULL) || (capacity == 0ULL)),
                                             &path, error, ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    *count = 0ULL;
    end->at = 0ULL;
    end->size = 0ULL;
    end->state = KREP_SHARD_DAMAGED;
    end->files = 0;
    // a run holds its files whole, and writes no shard (krep_shard_begun)
    unsigned char head[KREP_HEAD_BYTES + (4u * KSH_HEAD_LIMBS)];
    unsigned long long size = 0ULL;
    unsigned int limbs[KSH_HEAD_LIMBS] = {0u, 0u};
    KrepFileRead read = {head, EMBED_SIZEOF(head), 0ULL, 0, EMBED_NULL};
    int ok = KREP_CHECK(krep_store_whole() == 0, &path, error, ENGINE_ERROR_REQUEST) &&
             KREP_IO(platform_file_size(path, &size) != 0, path, error);
    // one handle reads the head and each tag
    PlatformFile *const file = ok ? platform_file_open(path, "rb") : EMBED_NULL;
    ok = ok && KREP_IO(file != EMBED_NULL, path, error) &&
         KREP_IO(platform_file_read_items(head, 1u, EMBED_SIZEOF(head), file) == EMBED_SIZEOF(head), path, error) &&
         krep_head_checked(&read, KREP_TYPE_SHARD, error) &&
         KREP_IO(krep_limbs_read(&read, limbs, KSH_HEAD_LIMBS) != 0, &read, error) &&
         KREP_CHECK(krep_shard_format_held(head, limbs[0]) && (limbs[1] != 0u) &&
                        (limbs[1] <= (unsigned int)KREP_PARENT_LAST),
                    limbs, error, ENGINE_ERROR_LOGIC);
    if (parent != EMBED_NULL)
    {
        *parent = ok ? limbs[1] : 0u;
    }
    end->files = (ok && (limbs[0] == KSH_FORMAT_FILES)) ? 1 : 0;
    const unsigned long long kinds = krep_shard_kinds(end->files);
    unsigned long long at = EMBED_SIZEOF(head);
    // the first tag of the part at `at`, and then the pair at the end of that part
    unsigned long long tag[KSH_TAG_WORDS] = {0ULL, 0ULL, 0ULL, 0ULL};
    unsigned long long pair[KREP_SHARD_PAIR_WORDS];
    ok = ok && KREP_IO(krep_shard_tags_read(file, at, size, pair) != 0, path, error);
    if (ok)
    {
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = tag, .src = pair, .bytes = EMBED_SIZEOF(tag));
    }
    int whole = ok;
    while (ok && whole && krep_shard_tag_whole(tag, at, kinds) && krep_shard_part_fits(tag[1], size - at))
    {
        const unsigned long long last = at + KSH_TAG_BYTES + tag[1];
        ok = KREP_IO(krep_shard_tags_read(file, last, size, pair) != 0, path, error);
        whole = ok && (EMBED_CALL(memor.cmp, MemoriaCfg, .src = pair, .other = tag, .bytes = EMBED_SIZEOF(tag)) == 0);
        if (whole)
        {
            if (*count < capacity)
            {
                parts[*count].kind = tag[0];
                parts[*count].bytes = EMBED_NULL;
                parts[*count].count = tag[1];
                parts[*count].at = at + KSH_TAG_BYTES;
            }
            *count += 1ULL;
            at = last + KSH_TAG_BYTES;
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = tag, .src = &pair[KSH_TAG_WORDS], .bytes = EMBED_SIZEOF(tag));
        }
    }
    if (file != EMBED_NULL)
    {
        (void)platform_file_close(file);
    }
    if (ok)
    {
        const unsigned long long left = size - at;
        // a push that stopped ends the file before its part does. Its first tag, where the file holds it, is whole
        const int torn =
            (left < KSH_TAG_BYTES) || (krep_shard_tag_whole(tag, at, kinds) && !krep_shard_part_fits(tag[1], left));
        end->at = at;
        end->size = size;
        end->state = (left == 0ULL) ? KREP_SHARD_WHOLE : (torn ? KREP_SHARD_TORN : KREP_SHARD_DAMAGED);
    }
    return ok && KREP_CHECK((parts == EMBED_NULL) || (*count <= capacity), &at, error, ENGINE_ERROR_LOGIC);
}

int krep_shard_indexed(const char *path, unsigned int *parent, KrepShardPart *parts, unsigned long long capacity,
                       unsigned long long *count, EngineError *error)
{
    KrepShardEnd end;
    return krep_shard_walked(path, parent, parts, capacity, count, &end, error) &&
           KREP_CHECK((*count != 0ULL) && (end.state == KREP_SHARD_WHOLE), count, error, ENGINE_ERROR_LOGIC);
}

int krep_shard_resumed(const char *path, unsigned int *parent, KrepShardPart *parts, unsigned long long capacity,
                       unsigned long long *count, EngineError *error)
{
    // One shard is in its write at a time. A new shard whose put failed is in its write until its end too, as it has a
    // file beside its place. A seal covers the whole file, and a push would change that file under it
    if ((error == EMBED_NULL) ||
        !KREP_CHECK((path != EMBED_NULL) && (count != EMBED_NULL) && (krep_store_whole() == 0) &&
                        (s_krep_shard.open == 0) && (s_krep_shard.writing == 0) && (s_krep_shard.resumed == 0),
                    &path, error, ENGINE_ERROR_REQUEST) ||
        !KREP_CHECK(krep_store_sealed(path) == 0, path, error, ENGINE_ERROR_REQUEST) ||
        !KREP_CHECK(EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = path, .cap = WHOLE_FILE_PATH_MAX_LEN) <
                        WHOLE_FILE_PATH_MAX_LEN,
                    path, error, ENGINE_ERROR_REQUEST) ||
        !KREP_IO(platform_file_locked(path, &s_krep_shard.lock) != 0, path, error))
    {
        return 0;
    }
    KrepShardEnd end;
    // the walk comes after the lock, and no other writer then moves the end that it finds
    int ok = krep_shard_walked(path, parent, parts, capacity, count, &end, error) &&
             KREP_CHECK(end.state != KREP_SHARD_DAMAGED, &end, error, ENGINE_ERROR_LOGIC);
    ok = ok && ((end.state == KREP_SHARD_WHOLE) || KREP_IO(platform_file_cut(path, end.at) != 0, path, error));
    if (ok == 0)
    {
        platform_file_unlocked(s_krep_shard.lock);
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_krep_shard.file.path, .src = path,
               .bytes = EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = path, .cap = WHOLE_FILE_PATH_MAX_LEN) + 1u);
    s_krep_shard.place = end.at;
    s_krep_shard.kept = end.at;
    s_krep_shard.kinds = krep_shard_kinds(end.files);
    s_krep_shard.open = 1;
    s_krep_shard.resumed = 1;
    return 1;
}

int krep_shard_popped(const char *path, EngineError *error)
{
    const unsigned long long head = KREP_HEAD_BYTES + (4ULL * KSH_HEAD_LIMBS);
    if (!KREP_CHECK((path != EMBED_NULL) && (s_krep_shard.open != 0) && (s_krep_shard.resumed != 0) &&
                        (s_krep_shard.place > head),
                    &path, error, ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    // The walk or a push put the last tag right before the place, and no other writer has the lock. The tag thus names
    // the part, and the place in it is where the part starts
    unsigned char bytes[KSH_TAG_BYTES];
    unsigned long long tag[KSH_TAG_WORDS] = {0ULL, 0ULL, 0ULL, 0ULL};
    unsigned long long got = 0ULL;
    KrepFileRead read = {bytes, KSH_TAG_BYTES, 0ULL, 0, EMBED_NULL};
    const unsigned long long last = s_krep_shard.place - KSH_TAG_BYTES;
    const int ok = KREP_IO((krep_store_read_at(path, last, bytes, KSH_TAG_BYTES, &got) != 0) && (got == KSH_TAG_BYTES),
                           path, error) &&
                   KREP_CHECK((krep_words_read(&read, tag, KSH_TAG_WORDS) != 0) && (tag[2] >= head) &&
                                  (tag[2] < last) && krep_shard_tag_whole(tag, tag[2], s_krep_shard.kinds) &&
                                  (tag[1] == (last - tag[2] - KSH_TAG_BYTES)),
                              tag, error, ENGINE_ERROR_LOGIC) &&
                   KREP_IO(platform_file_cut(path, tag[2]) != 0, path, error);
    if (ok)
    {
        s_krep_shard.place = tag[2];
        s_krep_shard.kept = (s_krep_shard.kept < tag[2]) ? s_krep_shard.kept : tag[2];
    }
    return ok;
}

int krep_shard_part_read(const char *path, const KrepShardPart *part, unsigned char *out, EngineError *error)
{
    unsigned long long got = 0ULL;
    return (error != EMBED_NULL) &&
           KREP_CHECK((path != EMBED_NULL) && (part != EMBED_NULL) && (out != EMBED_NULL), &part, error,
                      ENGINE_ERROR_REQUEST) &&
           KREP_IO((krep_store_read_at(path, part->at, out, part->count, &got) != 0) && (got == part->count), path,
                   error);
}

// The bytes of a shard crystal's head at most: its mask, then each word of the head, each one a length
#define KREP_SHARD_HEAD_BYTES ((KREP_CRYSTAL_HEAD_WORDS + 1u) * KREP_LENGTH_BYTES)

int krep_shard_part_head(const char *path, const KrepShardPart *part,
                         const unsigned long long base[KREP_CRYSTAL_HEAD_WORDS], EngineStream *stream,
                         EngineError *error)
{
    if ((error == EMBED_NULL) ||
        !KREP_CHECK((path != EMBED_NULL) && (part != EMBED_NULL) && (base != EMBED_NULL) && (stream != EMBED_NULL),
                    &part, error, ENGINE_ERROR_REQUEST))
    {
        return 0;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = stream, .bytes = EMBED_SIZEOF(*stream), .val = 0);
    unsigned char bytes[KREP_SHARD_HEAD_BYTES];
    unsigned long long head[KREP_CRYSTAL_HEAD_WORDS];
    const unsigned long long reach = (part->count < KREP_SHARD_HEAD_BYTES) ? part->count : KREP_SHARD_HEAD_BYTES;
    unsigned long long got = 0ULL;
    const int read =
        KREP_IO((krep_store_read_at(path, part->at, bytes, reach, &got) != 0) && (got == reach), path, error);
    KrepFileRead crystal = {bytes, got, 0ULL, 0, EMBED_NULL};
    return read && krep_crystal_head_from(path, &crystal, base, stream, head, error);
}
