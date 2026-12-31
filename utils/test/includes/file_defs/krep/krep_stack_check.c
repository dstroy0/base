// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// krep_stack_check.c: a shard as a stack of parts, on files of the disk. The proofs are in arto
// (theory/noise_catalog/NoiseCatalog/Stack.lean), and these rows hold the C to them.
//
//     krep_stack_check <folder> [<parts of the timed shard>]
#include "file_defs/krep/krep.h"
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
    const KrepShardPart part = {1ULL + (number % KSH_PART_LAST), s_body, check_body(number), 0ULL};
    return krep_shard_appended(path, &part, &error);
}

static int check_begun(const char *path, unsigned int parts)
{
    EngineError error = check_error();
    int ok = krep_shard_begun(path, 1u, &error);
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

// 1 where the walk of the shard gives `parts` parts, each with its kind and its bytes, and ends at `end`
static int check_walk(const char *path, unsigned int parts, unsigned long long end)
{
    static KrepShardPart found[CHECK_PARTS + 1u];
    EngineError error = check_error();
    unsigned int parent = 0u;
    unsigned long long count = 0ULL;
    unsigned long long stopped = 0ULL;
    int ok = krep_shard_walked(path, &parent, found, CHECK_PARTS + 1u, &count, &stopped, &error) && (parent == 1u) &&
             (count == parts) && (stopped == end);
    for (unsigned int part = 0u; ok && (part < parts); part += 1u)
    {
        const unsigned long long bytes = check_body(part);
        ok = (found[part].kind == (1ULL + (part % KSH_PART_LAST))) && (found[part].count == bytes) &&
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
        walked = walked && check_walk(path, parts, size) && check_read(path, s_back + 0, size);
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
        whole = whole && platform_file_written(cut, s_file, size) && check_walk(cut, 4u, four);
        refused = refused && ((size == four) || !check_strict(cut));
    }
    check("a push that stopped at any byte leaves the 4 parts before it", whole);
    check("the strict index refuses each of these shards", refused);
    int headless = 1;
    for (unsigned long long size = 0ULL; size < CHECK_HEAD; size += 1ULL)
    {
        EngineError error = check_error();
        unsigned long long count = 0ULL;
        unsigned long long end = 0ULL;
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
        unsigned long long end = 0ULL;
        ok = ok && krep_shard_walked(cut, EMBED_NULL, found, 8ULL, &count, &end, &error) && (count <= 5ULL);
        // a byte of a body leaves the tags alone, and the seal of the part finds it. A byte of a tag ends the walk
        damaged = damaged && ok && ((count == 5ULL) == (end == five));
    }
    check("no changed byte makes the walk read past a part", damaged);
}

// A push whose body holds a part that names the place where its own bytes lie, cut right after that part
static void check_forged(const char *path, const char *cut)
{
    (void)check_begun(path, 3u);
    const unsigned long long three = check_size(path);
    (void)check_read(path, s_file, three);
    unsigned long long at = three;
    const unsigned long long inner = at + KSH_TAG_BYTES;
    const unsigned long long outer_words[3] = {KSH_PART_CHANGE, 100ULL, at};
    const unsigned long long inner_words[3] = {KSH_PART_CONSTRUCTION, 8ULL, inner};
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
          platform_file_written(cut, s_file, at) && check_walk(cut, 3u, three));
}

static void check_refusals(const char *path)
{
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    unsigned long long end = 0ULL;
    const KrepShardPart none = {0ULL, s_body, 1ULL, 0ULL};
    const KrepShardPart past = {KSH_PART_LAST + 1ULL, s_body, 1ULL, 0ULL};
    const KrepShardPart empty = {KSH_PART_CRYSTAL, s_body, 0ULL, 0ULL};
    KrepShardPart one[1];
    check("a part of no kind, of an unknown kind or of no byte is refused",
          krep_shard_begun(path, 1u, &error) && !krep_shard_appended(path, &none, &error) &&
              !krep_shard_appended(path, &past, &error) && !krep_shard_appended(path, &empty, &error));
    check("a shard of no part walks to its head, and the strict index refuses it",
          check_walk(path, 0u, CHECK_HEAD) && !check_strict(path));
    check("a room smaller than the parts is refused",
          check_begun(path, 2u) && !krep_shard_walked(path, EMBED_NULL, one, 1ULL, &count, &end, &error) &&
              (count == 2ULL));
    check("a walk needs its path, its count and its end",
          !krep_shard_walked(EMBED_NULL, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error) &&
              !krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, EMBED_NULL, &end, &error) &&
              !krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, EMBED_NULL, &error) &&
              !krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, EMBED_NULL));
}

// the time of one walk of the shard at `path`, in microseconds
static void check_timed(const char *path, const char *what)
{
    EngineError error = check_error();
    unsigned long long count = 0ULL;
    unsigned long long end = 0ULL;
    const unsigned long long begun = platform_clock_ns();
    const int ok = krep_shard_walked(path, EMBED_NULL, EMBED_NULL, 0ULL, &count, &end, &error);
    const unsigned long long took = platform_clock_ns() - begun;
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, ok ? "  time  " : "  FAIL  ");
    mmgr_line_put(out, what);
    mmgr_line_put(out, ": ");
    mmgr_line_decimal(out, count, 1u);
    mmgr_line_put(out, " parts, ");
    mmgr_line_decimal(out, end, 1u);
    mmgr_line_put(out, " bytes, ");
    mmgr_line_decimal(out, took / 1000ULL, 1u);
    mmgr_line_put(out, " us\n");
    platform_line_out_ended();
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
    check_pushes(path);
    check_torn(path, cut);
    check_forged(path, cut);
    check_refusals(path);
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  krep_stack_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
