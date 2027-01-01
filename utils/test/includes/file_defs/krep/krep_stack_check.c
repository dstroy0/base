// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// krep_stack_check.c: a shard as a stack of parts, on files of the disk. The proofs are in arto
// (theory/noise_catalog/NoiseCatalog/Stack.lean), and these rows hold the C to them. One crystal file holds the size
// check of its head.
//
//     krep_stack_check <folder> [<parts of the timed shard>]
#include "codecs/crc/crc.h"
#include "file_defs/krep/disk/krep_disk.h"
#include "file_defs/krep/krep.h"
#include "file_defs/krep/krep_store.h"
#include "file_defs/ksg/ksg.h"
#include "file_defs/ksh/ksh.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

#define CHECK_PATH 1024u
#define CHECK_PARTS 64u
#define CHECK_BODY 4096u
#define CHECK_HEAD 24ULL

static unsigned int s_passed;
static unsigned int s_failed;
static unsigned char s_body[CHECK_BODY];
static unsigned char s_file[1u << 18u];
static unsigned char s_back[1u << 18u];

// 1 while the checks write shards that can hold files of their parent, else 0
static int s_files;

// the kinds of part of the shards that the checks write now
static unsigned int check_kinds(void)
{
    return s_files ? KSH_PART_FILE : KSH_PART_CHANGE;
}

static void check(const char *what, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, passed ? "  pass  " : "  FAIL  ");
    mmgr_line_put(out, what);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

static EngineError check_error(void)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = sizeof(error), .val = 0);
    return error;
}

// the body of part `number`: its bytes and its count follow from the number
static unsigned long long check_body(unsigned int number)
{
    const unsigned long long count = 1ULL + ((number * 37ULL) % 300ULL);
    for (unsigned long long at = 0ULL; at < count; at += 1ULL)
    {
        s_body[at] = (unsigned char)((at * 7ULL) + number);
    }
    return count;
}

static int check_pushed(const char *path, unsigned int number)
{
    EngineError error = check_error();
    const KrepShardPart part = {1ULL + (number % check_kinds()), s_body, check_body(number), 0ULL};
    return krep_shard_appended(path, &part, &error);
}

static int check_begun(const char *path, unsigned int parts)
{
    EngineError error = check_error();
    int ok = krep_shard_begun(path, 1u, s_files, &error);
    for (unsigned int part = 0u; ok && (part < parts); part += 1u)
    {
        ok = check_pushed(path, part);
    }
    return ok && krep_shard_ended(path, 1, &error);
}

static unsigned long long check_size(const char *path)
{
    unsigned long long size = 0ULL;
    return platform_file_size(path, &size) ? size : 0ULL;
}

static int check_read(const char *path, unsigned char *out, unsigned long long count)
{
    unsigned long long got = 0ULL;
    return platform_file_read_at(path, 0ULL, out, count, &got) && (got == count);
}

// 1 where the walk of the shard gives `parts` parts, each with its kind and its bytes, and ends at `end` in `state`
static int check_walk(const char *path, unsigned int parts, unsigned long long end, KrepShardState state)
{
    static KrepShardPart found[CHECK_PARTS + 1u];
    EngineError error = check_error();
    unsigned int parent = 0u;
    unsigned long long count = 0ULL;
    KrepShardEnd stopped;
    int ok = krep_shard_walked(path, &parent, found, CHECK_PARTS + 1u, &count, &stopped, &error) && (parent == 1u) &&
             (stopped.files == s_files) && (count == parts) && (stopped.at == end) &&
             (stopped.size == check_size(path)) && (stopped.state == state);
    for (unsigned int part = 0u; ok && (part < parts); part += 1u)
    {
        const unsigned long long bytes = check_body(part);
        ok = (found[part].kind == (1ULL + (part % check_kinds()))) && (found[part].count == bytes) &&
             krep_shard_part_read(path, &found[part], s_back, &error) &&
             (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_back, .other = s_body, .bytes = bytes) == 0);
    }
    return ok;
}

static int check_strict(const char *path)
{
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    return krep_shard_indexed(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &error);
}

static void check_pushes(const char *path)
{
    int walked = 1;
    int kept = 1;
    unsigned long long before = 0ULL;
    for (unsigned int parts = 1u; walked && (parts <= CHECK_PARTS); parts += 1u)
    {
        walked = check_begun(path, parts) && check_strict(path);
        const unsigned long long size = check_size(path);
        walked = walked && check_walk(path, parts, size, KREP_SHARD_WHOLE) && check_read(path, s_back + 0, size);
        // the shard of one part less is the start of this one
        kept = kept && ((parts == 1u) ||
                        (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_back, .other = s_file, .bytes = before) == 0));
        (void)check_read(path, s_file, size);
        before = size;
    }
    check("1 to 64 parts of each kind read back in their order", walked);
    check("a push changes no byte before it", kept);
}

// a shard of 5 parts cut at each byte of its last push, and at each byte of its head
static void check_torn(const char *path, const char *cut)
{
    (void)check_begun(path, 4u);
    const unsigned long long four = check_size(path);
    (void)check_begun(path, 5u);
    const unsigned long long five = check_size(path);
    (void)check_read(path, s_file, five);
    int whole = 1;
    int refused = 1;
    for (unsigned long long size = four; size < five; size += 1ULL)
    {
        whole = whole && platform_file_written(cut, s_file, size) &&
                check_walk(cut, 4u, four, (size == four) ? KREP_SHARD_WHOLE : KREP_SHARD_TORN);
        refused = refused && ((size == four) || !check_strict(cut));
    }
    check("a push that stopped at any byte leaves the 4 parts before it, and is no damage", whole);
    check("the strict index refuses each of these shards", refused);
    int headless = 1;
    for (unsigned long long size = 0ULL; size < CHECK_HEAD; size += 1ULL)
    {
        EngineError error = check_error();
        unsigned long long count = 0ULL;
        KrepShardEnd end;
        headless = headless && platform_file_written(cut, s_file, size) &&
                   !krep_shard_walked(cut, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error);
    }
    check("a shard cut in its head is no shard", headless);
    int damaged = 1;
    for (unsigned long long byte = CHECK_HEAD; byte < five; byte += 1ULL)
    {
        s_file[byte] ^= 0x41u;
        int ok = platform_file_written(cut, s_file, five);
        s_file[byte] ^= 0x41u;
        static KrepShardPart found[8];
        EngineError error = check_error();
        unsigned long long count = 0ULL;
        KrepShardEnd end;
        ok = ok && krep_shard_walked(cut, EMBED_NULL, found, 8ULL, &count, &end, &error) && (count <= 5ULL);
        // A byte of a body leaves the tags alone, and the seal of the part finds it. A byte of a tag ends the walk as
        // damage, and so no writer cuts the parts after it
        damaged = damaged && ok && (end.state == ((count == 5ULL) ? KREP_SHARD_WHOLE : KREP_SHARD_DAMAGED)) &&
                  ((count == 5ULL) == (end.at == five));
    }
    check("each changed byte of a tag is damage and no stopped push, with whole parts after it too", damaged);
}

// A push whose body holds a part that names the place where its own bytes lie, cut right after that part
static void check_forged(const char *path, const char *cut)
{
    (void)check_begun(path, 3u);
    const unsigned long long three = check_size(path);
    (void)check_read(path, s_file, three);
    unsigned long long at = three;
    const unsigned long long inner = at + KSH_TAG_BYTES;
    unsigned long long outer_words[KSH_TAG_WORDS] = {KSH_PART_CHANGE, 200ULL, at, 0ULL};
    unsigned long long inner_words[KSH_TAG_WORDS] = {KSH_PART_CONSTRUCTION, 8ULL, inner, 0ULL};
    outer_words[3] = crc_words(CRC_TABLE, outer_words, 3ULL);
    inner_words[3] = crc_words(CRC_TABLE, inner_words, 3ULL);
    for (unsigned int copy = 0u; copy < 3u; copy += 1u)
    {
        const unsigned long long *const words = (copy == 0u) ? outer_words : inner_words;
        for (unsigned int byte = 0u; byte < KSH_TAG_BYTES; byte += 1u)
        {
            s_file[at] = (unsigned char)(words[byte / 8u] >> (8u * (byte % 8u)));
            at += 1ULL;
        }
        for (unsigned int byte = 0u; (copy == 1u) && (byte < 8u); byte += 1u)
        {
            s_file[at] = 0xEEu;
            at += 1ULL;
        }
    }
    check("the walk takes no part that lies inside a push that stopped",
          platform_file_written(cut, s_file, at) && check_walk(cut, 3u, three, KREP_SHARD_TORN));
}

static void check_refusals(const char *path)
{
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    KrepShardEnd end;
    const KrepShardPart none = {0ULL, s_body, 1ULL, 0ULL};
    const KrepShardPart past = {KSH_PART_LAST + 1ULL, s_body, 1ULL, 0ULL};
    const KrepShardPart empty = {KSH_PART_CRYSTAL, s_body, 0ULL, 0ULL};
    KrepShardPart one[1];
    check("a part of no kind, of an unknown kind or of no byte is refused",
          krep_shard_begun(path, 1u, s_files, &error) && !krep_shard_appended(path, &none, &error) &&
              !krep_shard_appended(path, &past, &error) && !krep_shard_appended(path, &empty, &error));
    check("a shard of no part walks to its head, and the strict index refuses it",
          krep_shard_ended(path, 1, &error) && check_walk(path, 0u, CHECK_HEAD, KREP_SHARD_WHOLE) &&
              !check_strict(path));
    check("a room smaller than the parts is refused",
          check_begun(path, 2u) && !krep_shard_walked(path, EMBED_NULL, one, 1ULL, &count, &end, &error) &&
              (count == 2ULL));
    check("a walk needs its path, its count and its end",
          !krep_shard_walked(EMBED_NULL, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error) &&
              !krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, EMBED_NULL, &end, &error) &&
              !krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, EMBED_NULL, &error) &&
              !krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, EMBED_NULL));
}

static int check_resumed(const char *path, unsigned int parts);

// 1 where the walk takes the shard at `path` with `number` in its head and `format` after it, in the place of its own
static int check_paired(const char *path, const char *cut, unsigned int number, unsigned int format)
{
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    KrepShardEnd end;
    const unsigned long long size = check_size(path);
    int ok = check_read(path, s_file, size);
    s_file[12] = (unsigned char)number;
    s_file[16] = (unsigned char)format;
    ok = ok && platform_file_written(cut, s_file, size);
    return ok && krep_shard_walked(cut, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error) && (count == 3ULL) &&
           (end.state == KREP_SHARD_WHOLE);
}

// The two kinds of shard: what each one's head holds, and the part that one of them alone takes
static void check_formats(const char *path, const char *cut)
{
    EngineError error = check_error();
    const KrepShardPart file = {KSH_PART_FILE, s_body, 9ULL, 0ULL};
    s_files = 0;
    check("a shard with no files has the written number and the format of the parts",
          check_begun(path, 3u) && check_read(path, s_back, CHECK_HEAD) &&
              (s_back[12] == KREP_LAYOUT_WRITTEN(KREP_TYPE_WORD_OF(KREP_TYPE_SHARD))) &&
              (s_back[16] == KSH_FORMAT_PARTS));
    check("its number goes with its format alone",
          check_paired(path, cut, 2u, 7u) && check_paired(path, cut, 1u, 7u) && !check_paired(path, cut, 2u, 8u) &&
              !check_paired(path, cut, 1u, 8u) && !check_paired(path, cut, 3u, 7u));
    check("it takes no file of its parent", krep_shard_begun(path, 1u, 0, &error) &&
                                                !krep_shard_appended(path, &file, &error) &&
                                                !krep_shard_ended(path, 0, &error));
    // a file under the other format is damage, as a reader of that format knows no such part
    s_files = 1;
    int ok = check_begun(path, 3u) && check_resumed(path, 3u) && krep_shard_appended(path, &file, &error) &&
             krep_shard_ended(path, 1, &error);
    const unsigned long long size = check_size(path);
    ok = ok && check_read(path, s_file, size) && (s_file[12] == KSH_LAYOUT_FILES) && (s_file[16] == KSH_FORMAT_FILES);
    check("a shard with files has a number and a format of its own, and a resume keeps both", ok);
    unsigned long long count = 0ULL;
    KrepShardEnd end;
    ok = krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error) && (count == 4ULL) && end.files;
    s_file[12] = 2u;
    s_file[16] = KSH_FORMAT_PARTS;
    ok = ok && platform_file_written(cut, s_file, size) &&
         krep_shard_walked(cut, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error) && (count == 3ULL) && !end.files &&
         (end.state == KREP_SHARD_DAMAGED);
    check("the same file part under the format of the parts is damage", ok);
    ok = check_begun(path, 3u);
    check("the number of a shard with files goes with its format alone", ok && check_paired(path, cut, 3u, 8u) &&
                                                                             !check_paired(path, cut, 4u, 8u) &&
                                                                             !check_paired(path, cut, 3u, 9u));
    s_files = 0;
}

// A shard that ended takes no part more, and neither does one whose folder is not there
static void check_closed(const char *path, const char *folder)
{
    char gone[CHECK_PATH];
    VerbaLinea line = mmgr_line_over(gone, sizeof(gone));
    mmgr_line_put(&line, folder);
    mmgr_line_put(&line, "/no_folder/stack.ksh");
    (void)mmgr_line_finish(&line);
    EngineError error = check_error();
    check("a shard that ended takes no part more", check_begun(path, 2u) && !check_pushed(path, 2u));
    // the file at the place stays whole until the end of a new shard, and an end that is not whole leaves it there
    const unsigned long long two = check_size(path);
    int kept = krep_shard_begun(path, 1u, s_files, &error) && check_pushed(path, 0u) &&
               check_walk(path, 2u, two, KREP_SHARD_WHOLE);
    kept = kept && !krep_shard_ended(path, 0, &error) && check_walk(path, 2u, two, KREP_SHARD_WHOLE);
    check("a new shard leaves the file at its place alone until its end", kept);
    // The system refuses to write from an address that the process does not have, and the push thus fails in its middle
    const KrepShardPart nowhere = {KSH_PART_CRYSTAL, (const unsigned char *)(embed_address)16u, 100ULL, 0ULL};
    unsigned long long count = 0ULL;
    int stopped = krep_shard_begun(path, 1u, s_files, &error) && !krep_shard_appended(path, &nowhere, &error);
    stopped = stopped && !krep_shard_resumed(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &error);
    stopped = stopped && !krep_shard_ended(path, 1, &error) && check_walk(path, 2u, two, KREP_SHARD_WHOLE);
    stopped = stopped && krep_shard_resumed(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &error) && (count == 2ULL);
    check("a new shard whose push failed holds its place in the write until its end",
          stopped && krep_shard_ended(path, 1, &error) && check_walk(path, 2u, two, KREP_SHARD_WHOLE));
    check("a shard whose write failed takes no part and has no end", !krep_shard_begun(gone, 1u, s_files, &error) &&
                                                                         !check_pushed(gone, 0u) &&
                                                                         !krep_shard_ended(gone, 1, &error));
}

// the shard at `path` opened for more parts, with `parts` parts in it now
static int check_resumed(const char *path, unsigned int parts)
{
    static KrepShardPart found[CHECK_PARTS + 1u];
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    unsigned int parent = 0u;
    return krep_shard_resumed(path, &parent, found, CHECK_PARTS + 1u, &count, &error) && (count == parts) &&
           (parent == 1u);
}

// 1 where the file at `path` has `size` bytes, the first ones of s_file
static int check_same(const char *path, unsigned long long size)
{
    return (check_size(path) == size) && check_read(path, s_back, size) &&
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = s_back, .other = s_file, .bytes = size) == 0);
}

// a shard opened again for pushes and pops, against the bytes of a shard that one write made
static void check_writes(const char *path, const char *cut)
{
    EngineError error = check_error();
    unsigned long long ends[10];
    int ok = 1;
    for (unsigned int parts = 0u; parts < 10u; parts += 1u)
    {
        ok = ok && check_begun(path, parts);
        ends[parts] = check_size(path);
    }
    ok = ok && check_read(path, s_file, ends[9]);
    check("a shard opened again takes parts, and its bytes are those of one write",
          ok && check_begun(path, 4u) && check_resumed(path, 4u) && check_pushed(path, 4u) && check_pushed(path, 5u) &&
              krep_shard_ended(path, 1, &error) && check_resumed(path, 6u) && check_pushed(path, 6u) &&
              krep_shard_synced(path, &error) && check_pushed(path, 7u) && check_pushed(path, 8u) &&
              krep_shard_ended(path, 1, &error) && check_same(path, ends[9]));
    int popped = check_resumed(path, 9u);
    for (unsigned int parts = 9u; popped && (parts > 0u); parts -= 1u)
    {
        popped = krep_shard_popped(path, &error) && check_same(path, ends[parts - 1u]);
    }
    check("each pop gives the bytes before the push, down to the head", popped);
    check("a shard of no part has nothing to pop", !krep_shard_popped(path, &error));
    check("a push after the pops starts at the head",
          check_pushed(path, 0u) && krep_shard_ended(path, 1, &error) && check_same(path, ends[1]));
    check("an end that is not whole keeps the bytes to the last sync",
          check_resumed(path, 1u) && check_pushed(path, 1u) && krep_shard_synced(path, &error) &&
              check_pushed(path, 2u) && check_pushed(path, 3u) && !krep_shard_ended(path, 0, &error) &&
              check_same(path, ends[2]));
    int torn = 1;
    for (unsigned long long size = ends[4]; torn && (size < ends[5]); size += 1ULL)
    {
        // each size takes a push, and one in 16 sends it to the storage device, since a sync waits for that device
        const int sent = (size % 16ULL) == 0ULL;
        torn = platform_file_written(cut, s_file, size) && check_resumed(cut, 4u) && check_same(cut, ends[4]) &&
               check_pushed(cut, 4u) && check_same(cut, ends[5]) && (krep_shard_ended(cut, sent, &error) == sent) &&
               check_same(cut, sent ? ends[5] : ends[4]);
    }
    check("a push that stopped at any byte goes, and the next push takes its place", torn);
    int damaged = 1;
    for (unsigned long long byte = 0ULL; byte < KSH_TAG_BYTES; byte += 1ULL)
    {
        s_file[ends[1] + byte] ^= 0x80u;
        damaged = damaged && platform_file_written(cut, s_file, ends[5]) && !check_resumed(cut, 1u) &&
                  check_same(cut, ends[5]) && !check_pushed(cut, 5u);
        s_file[ends[1] + byte] ^= 0x80u;
    }
    check("a damaged shard opens for no push, and it keeps each byte", damaged);
    long long lock = -1LL;
    const int held = platform_file_locked(path, &lock) && !check_resumed(path, 2u);
    platform_file_unlocked(lock);
    check("a shard that another writer holds opens for no push",
          held && check_resumed(path, 2u) && !check_resumed(path, 2u) && !platform_file_locked(path, &lock));
    check("the lock goes back at the end", krep_shard_ended(path, 1, &error) && platform_file_locked(path, &lock) &&
                                               !krep_shard_popped(path, &error) && !krep_shard_synced(path, &error));
    platform_file_unlocked(lock);
    // The resumed shard stays as it is through a begin of another, and the other file is not there after it
    (void)platform_file_removed(cut);
    int apart =
        check_resumed(path, 2u) && check_pushed(path, 2u) && krep_shard_synced(path, &error) && check_pushed(path, 3u);
    apart = apart && !krep_shard_begun(cut, 1u, s_files, &error) && (check_size(cut) == 0ULL) &&
            !platform_file_locked(path, &lock);
    apart = apart && !krep_shard_ended(path, 0, &error) && check_same(path, ends[3]) && check_begun(cut, 1u);
    check("no shard starts while a resumed one has no end", apart);
    int given = check_resumed(path, 3u) && check_pushed(path, 3u) && !krep_shard_ended(EMBED_NULL, 1, &error);
    given = given && platform_file_locked(path, &lock);
    platform_file_unlocked(lock);
    check("an end with no path keeps the bytes to the last sync and gives the lock back",
          given && check_same(path, ends[3]) && check_resumed(path, 3u) && krep_shard_popped(path, &error) &&
              !krep_shard_ended(path, 0, &error) && check_same(path, ends[2]));
    krep_disk_sealing(1);
    const int sealed = !check_resumed(path, 2u);
    krep_disk_sealing(0);
    check("a shard that the store seals opens for no push", sealed && check_same(path, ends[2]));
}

// 1 where the file `name` of the folder and its seal are there as `file` and `seal` say
static int check_pair(const char *folder, const char *name, int file, int seal)
{
    char path[CHECK_PATH];
    char beside[CHECK_PATH];
    unsigned long long size = 0ULL;
    VerbaLinea line = mmgr_line_over(path, sizeof(path));
    mmgr_line_put(&line, folder);
    mmgr_line_put(&line, name);
    (void)mmgr_line_finish(&line);
    line = mmgr_line_over(beside, sizeof(beside));
    mmgr_line_put(&line, path);
    mmgr_line_put(&line, KSG_SUFFIX);
    (void)mmgr_line_finish(&line);
    const int same = ((platform_file_size(path, &size) != 0) == (file != 0)) &&
                     ((platform_file_size(beside, &size) != 0) == (seal != 0));
    (void)platform_file_removed(path);
    (void)platform_file_removed(beside);
    return same;
}

// One writer makes each k-file, and the switch of the store and the type of the file say whether it gets a seal
static void check_seals(const char *folder)
{
    static const char *const names[3] = {"/sealed.ksh", "/sealed.kcr", "/plain.txt"};
    static const unsigned char bytes[5] = {1u, 2u, 3u, 4u, 5u};
    EngineError error = check_error();
    int holds[2] = {1, 1};
    for (int sealing = 0; sealing < 2; sealing += 1)
    {
        krep_disk_sealing(sealing);
        for (unsigned int at = 0u; at < 3u; at += 1u)
        {
            char path[CHECK_PATH];
            VerbaLinea line = mmgr_line_over(path, sizeof(path));
            mmgr_line_put(&line, folder);
            mmgr_line_put(&line, names[at]);
            (void)mmgr_line_finish(&line);
            const int typed = (at < 2u) ? 1 : 0;
            const int written = (at == 0u) ? check_begun(path, 3u) : krep_store_written(path, bytes, sizeof(bytes));
            holds[sealing] = holds[sealing] && written && check_pair(folder, names[at], 1, sealing && typed);
        }
    }
    check("with no seal asked for, a shard, a crystal and any other file get none", holds[0]);
    check("with a seal asked for, a shard and a crystal get one, and a file of another type none", holds[1]);
    // an end that is not whole leaves neither the shard nor its seal
    char path[CHECK_PATH];
    VerbaLinea line = mmgr_line_over(path, sizeof(path));
    mmgr_line_put(&line, folder);
    mmgr_line_put(&line, names[0]);
    (void)mmgr_line_finish(&line);
    const int left =
        krep_shard_begun(path, 1u, s_files, &error) && check_pushed(path, 0u) && !krep_shard_ended(path, 0, &error);
    krep_disk_sealing(0);
    check("a sealed shard whose end is not whole leaves no file and no seal",
          left && check_pair(folder, names[0], 0, 0));
}

// The path of `name` in `folder` with `end` after it, into `path`
static void check_named(char path[CHECK_PATH], const char *folder, const char *name, const char *end)
{
    VerbaLinea line = mmgr_line_over(path, CHECK_PATH);
    mmgr_line_put(&line, folder);
    mmgr_line_put(&line, name);
    mmgr_line_put(&line, end);
    (void)mmgr_line_finish(&line);
}

// A write with no seal over a file that has one. The old seal goes away once the new file is whole, and before the new
// file goes into its place. A stop between the two thus leaves the old file with no seal
static void check_unsealed(const char *folder)
{
    static const unsigned char bytes[9] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u};
    EngineError error = check_error();
    char path[CHECK_PATH];
    char seal[CHECK_PATH];
    check_named(path, folder, "/again.kcr", "");
    check_named(seal, folder, "/again.kcr", KSG_SUFFIX);
    krep_disk_sealing(1);
    int ok = krep_store_written(path, bytes, 5ULL) && (check_size(path) == 5ULL) && (check_size(seal) != 0ULL);
    krep_disk_sealing(0);
    ok = ok && krep_store_written(path, bytes, 9ULL) && (check_size(path) == 9ULL);
    check("a crystal written with no seal over a sealed one leaves no seal", ok && (check_size(seal) == 0ULL));

    check_named(path, folder, "/again.ksh", "");
    check_named(seal, folder, "/again.ksh", KSG_SUFFIX);
    krep_disk_sealing(1);
    ok = check_begun(path, 2u) && (check_size(seal) != 0ULL);
    const unsigned long long before = check_size(path);
    const unsigned long long sealed = check_size(seal);
    krep_disk_sealing(0);
    ok = ok && krep_shard_begun(path, 1u, s_files, &error) && check_pushed(path, 0u) &&
         !krep_shard_ended(path, 0, &error);
    check("a write with no seal that does not end whole leaves the old shard and its seal",
          ok && (check_size(path) == before) && (check_size(seal) == sealed));
    error = check_error();
    check("a shard written with no seal over a sealed one leaves no seal",
          check_begun(path, 3u) && (check_size(path) != 0ULL) && (check_size(seal) == 0ULL));

    // a type that takes no seal has no seal of its own, whatever file has that name
    check_named(path, folder, "/again.txt", "");
    check_named(seal, folder, "/again.txt", KSG_SUFFIX);
    check("a file of another type leaves the file that has the name of a seal beside it",
          platform_file_written(seal, bytes, 4ULL) && krep_store_written(path, bytes, 9ULL) &&
              (check_size(seal) == 4ULL));

    // a folder that holds a file has the name of the seal, and no call takes it away as a file
    char within[CHECK_PATH];
    check_named(path, folder, "/stuck.kcr", "");
    check_named(seal, folder, "/stuck.kcr", KSG_SUFFIX);
    check_named(within, folder, "/stuck.kcr", KSG_SUFFIX "/file");
    ok = platform_file_written(path, bytes, 5ULL) && platform_folders_made(seal, 0755u) &&
         platform_file_written(within, bytes, 1ULL);
    check("a write with no seal whose old seal stays is a failure, and the old file stays",
          ok && !krep_store_written(path, bytes, 9ULL) && (check_size(path) == 5ULL) && (check_size(within) == 1ULL));

    // a folder that holds a file has the name of the crystal, and no file moves into its place
    check_named(path, folder, "/held.kcr", "");
    check_named(seal, folder, "/held.kcr", KSG_SUFFIX);
    check_named(within, folder, "/held.kcr", "/file");
    ok = platform_folders_made(path, 0755u) && platform_file_written(within, bytes, 1ULL) &&
         platform_file_written(seal, bytes, 4ULL);
    check("a write with no seal whose move fails is a failure, and what was there stays with no seal",
          ok && !krep_store_written(path, bytes, 9ULL) && (check_size(within) == 1ULL) && (check_size(seal) == 0ULL));
}

// the time of one walk of the shard at `path`, in microseconds
static void check_timed(const char *path, const char *what)
{
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    KrepShardEnd end;
    const unsigned long long begun = platform_clock_ns();
    const int ok = krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error);
    const unsigned long long took = platform_clock_ns() - begun;
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, ok ? "  time  " : "  FAIL  ");
    mmgr_line_put(out, what);
    mmgr_line_put(out, ": ");
    mmgr_line_decimal(out, count, 1u);
    mmgr_line_put(out, " parts, ");
    mmgr_line_decimal(out, end.at, 1u);
    mmgr_line_put(out, " bytes, ");
    mmgr_line_decimal(out, took / 1000ULL, 1u);
    mmgr_line_put(out, " us\n");
    platform_line_out_ended();
}

// A crystal file of 16 invented lanes: the head and the whole read take it. With one byte less or one byte more, the
// head gives another size than the file has, and both calls refuse the file
static void check_crystal(const char *path)
{
    EngineError error = check_error();
    unsigned int limbs[7];
    for (unsigned int at = 0u; at < 7u; at += 1u)
    {
        limbs[at] = 0x9E3779B9u * (at + 1u);
    }
    // 200 bits end 8 bits into the last limb, and the bits after them are 0
    limbs[6] &= 0xFFu;
    EngineStream stream = {.extent = {1ULL, 1ULL, 2ULL, 8ULL}, .chunks = 1ULL, .bits = 200ULL, .stream = limbs};
    stream.parent = (EngineParent){.format = 1ULL, .element = KREP_PARENT_ELEMENT(2u, 0u), .channels = 1ULL};
    EngineSeal seal;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &seal, .bytes = sizeof(seal), .val = 0);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = seal.roots, .bytes = sizeof(seal.roots), .val = 0x5A);
    // the two rows, the plane, the volume and the lanes have a node each
    seal.lane_count = 5ULL;
    seal.chunk_count = 1ULL;
    const KrepCrystalRequest write = {path, &stream, &seal, &error};
    EngineStream back;
    EngineSignum root;
    const int written = krep_crystal_write(&write) && (check_size(path) == krep_crystal_bytes(&stream, EMBED_NULL));
    check("a crystal has the size that its head gives, and its head reads back",
          written && krep_crystal_head(path, &back, &root, &error) && (back.bits == 200ULL) &&
              (EMBED_CALL(memor.cmp, MemoriaCfg, .src = &root, .other = &seal.roots[0], .bytes = sizeof(root)) == 0));
    EngineSeal back_seal;
    const KrepCrystalRequest read = {path, &back, &back_seal, &error};
    const int whole = written && krep_crystal_read(&read);
    check("a crystal reads back whole", whole && (EMBED_CALL(memor.cmp, MemoriaCfg, .src = back.stream, .other = limbs,
                                                             .bytes = sizeof(limbs)) == 0));
    if (whole)
    {
        krep_crystal_release(&back);
        krep_seal_release(&back_seal);
    }
    const unsigned long long size = check_size(path);
    const int held = check_read(path, s_file, size);
    s_file[size] = 0u;
    for (unsigned int form = 0u; form < 2u; form += 1u)
    {
        EngineError other = check_error();
        const KrepCrystalRequest again = {path, &back, &back_seal, &other};
        const int filed = held && platform_file_written(path, s_file, (form == 0u) ? (size - 1ULL) : (size + 1ULL));
        const int head = krep_crystal_head(path, &back, &root, &other);
        other = check_error();
        check((form == 0u) ? "a crystal with a byte less is refused by its head and by its read"
                           : "a crystal with a byte more is refused by its head and by its read",
              filed && (head == 0) && (krep_crystal_read(&again) == 0) && (other.type != ENGINE_ERROR_NONE));
    }
}

int program_main(int argc, char **argv)
{
    if (argc < 2)
    {
        return 2;
    }
    char path[CHECK_PATH];
    char cut[CHECK_PATH];
    VerbaLinea line = mmgr_line_over(path, sizeof(path));
    mmgr_line_put(&line, argv[1]);
    mmgr_line_put(&line, "/stack.ksh");
    (void)mmgr_line_finish(&line);
    line = mmgr_line_over(cut, sizeof(cut));
    mmgr_line_put(&line, argv[1]);
    mmgr_line_put(&line, "/cut.ksh");
    (void)mmgr_line_finish(&line);
    if (argc == 3)
    {
        // a shard that another call made, whose pages the caller dropped from the cache of the system
        check_timed(argv[2], "one open");
        check_timed(argv[2], "the next open");
        return 0;
    }
    // the stack is one rule, for a shard with files and for one with none
    for (s_files = 0; s_files < 2; s_files += 1)
    {
        check_pushes(path);
        check_torn(path, cut);
        check_forged(path, cut);
        check_refusals(path);
        check_closed(path, argv[1]);
        check_writes(path, cut);
    }
    check_formats(path, cut);
    check_seals(argv[1]);
    check_unsealed(argv[1]);
    check_crystal(path);
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  krep_stack_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
