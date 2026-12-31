// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// mount_write_check.c: a tree of two files in memory, served as a folder on Linux (platform_mount.h). The first word is the
// folder. With a second word, "write", the program takes writes. mount_write_check.py works on the folder from outside. The
// program prints the count of its syncs as the mount ends.
#include "memoria_operor/memoria_operor.h"
#include "platform/platform_mount.h"

#define CHECK_FILES 2u
#define CHECK_ROOM (1u << 23u)

static unsigned char s_bytes[CHECK_FILES][CHECK_ROOM];
static unsigned long long s_size[CHECK_FILES] = {100000ULL, 0ULL};
static unsigned long long s_synced;

static int check_opened(void *context, unsigned long long index)
{
    (void)context;
    return index < CHECK_FILES;
}

static long long check_read(void *context, unsigned long long index, unsigned long long at, unsigned char *out,
                            unsigned long long count)
{
    (void)context;
    if ((at + count) > s_size[index])
    {
        return -1LL;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out, .src = &s_bytes[index][at], .bytes = (embed_word)count);
    return (long long)count;
}

static int check_written(void *context, unsigned long long index, unsigned long long at, const unsigned char *bytes,
                         unsigned long long count)
{
    (void)context;
    if ((at > CHECK_ROOM) || (count > (CHECK_ROOM - at)))
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = &s_bytes[index][at], .src = bytes, .bytes = (embed_word)count);
    s_size[index] = ((at + count) > s_size[index]) ? (at + count) : s_size[index];
    return 1;
}

static int check_resized(void *context, unsigned long long index, unsigned long long bytes)
{
    (void)context;
    if (bytes > CHECK_ROOM)
    {
        return 0;
    }
    if (bytes < s_size[index])
    {
        EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_bytes[index][bytes], .bytes = (embed_word)(s_size[index] - bytes),
                   .val = 0);
    }
    s_size[index] = bytes;
    return 1;
}

static int check_synced(void *context, unsigned long long index)
{
    (void)context;
    (void)index;
    s_synced += 1ULL;
    return 1;
}

int program_main(int argc, char **argv)
{
    if (argc < 2)
    {
        return 2;
    }
    for (unsigned long long at = 0ULL; at < s_size[0]; at += 1ULL)
    {
        s_bytes[0][at] = (unsigned char)((at * 7ULL) + (at >> 8u));
    }
    static const PlatformMountFile files[CHECK_FILES] = {{"first.bin", 100000ULL}, {"inner/second.bin", 0ULL}};
    PlatformMount mount;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &mount, .bytes = EMBED_SIZEOF(mount), .val = 0);
    mount.files = files;
    mount.file_count = CHECK_FILES;
    mount.opened = check_opened;
    mount.read = check_read;
    if (argc > 2)
    {
        mount.written = check_written;
        mount.resized = check_resized;
        mount.synced = check_synced;
    }
    char why[512];
    VerbaLinea err_msg = mmgr_line_over(why, EMBED_SIZEOF(why));
    const int served = platform_mount_served(&mount, argv[1], &err_msg);
    (void)mmgr_line_finish(&err_msg);
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, served ? "synced " : "failed: ");
    if (served)
    {
        mmgr_line_decimal(out, s_synced, 1u);
    }
    else
    {
        mmgr_line_put(out, why);
    }
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
    return served ? 0 : 1;
}
