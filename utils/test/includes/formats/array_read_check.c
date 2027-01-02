// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// array_read_check.c: the readers of NPY, NIfTI and NRRD on the files of array_read_files.py.
//
//     array_read_check cases <folder> (<file> <reader> <member> <read | unread | refused> <type> <bytes> <axes>
//     <sizes>)... array_read_check damage <folder> (the same words)... array_read_check faults <folder> (the same
//     words)...
//
// In `cases`, the describe gives the extent of the case. The read gives the elements of <file>.raw, all of them and
// then the middle rows alone. A read into too little room fails, and so does a read with another extent. Where the
// reader keeps the side bytes of the file, the bridge writes the file again, byte for byte. A refused file gives no
// extent. An unread file gives its extent, and its read fails.
//
// In `damage`, each small file reads again with one byte changed, and with its end cut off. The reader can take such a
// file or refuse it. It writes no byte past the room that it has.
//
// In `faults`, each file reads again with one cell or one read of the disk refused, each in turn (fault_calls.h). The
// reader then refuses the file and gives back each cell that it took.
#include "cellularum_laboro/cellularum_laboro.h"
#include "codecs/inflate/inflate.h"
#include "fault_calls.h"
#include "formats/nifti/nifti.h"
#include "formats/npy/npy.h"
#include "formats/nrrd/nrrd.h"
#include "formats/splice/splice.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

// the words of one case, and the most bytes of a file or of its elements
#define CASE_WORDS 8
#define CHECK_BYTES 65536u
// the bytes past the room of a read that must stay as they were
#define CHECK_GUARD 64u
// a file of more bytes than this takes no part in the damage
#define CHECK_DAMAGE_BYTES 4096u

// a reader: its name, its describe and its read
typedef struct
{
    const char *name;
    long (*describe)(const EngineDescribeRequest *request);
    long long (*read)(const EngineArrayRead *request);
} CheckReader;

static const CheckReader s_readers[3] = {
    {"npy", npy_describe, npy_read}, {"nifti", nifti_describe, nifti_read}, {"nrrd", nrrd_describe, nrrd_read}};

// one case in its words, with its path and the extent that it must give
typedef struct
{
    const char *name;
    const char *member;
    const CheckReader *reader;
    int refused;
    int unread;
    char path[512];
    char raw_path[512];
    EngineArrayExtent extent;
} CheckCase;

static unsigned int s_passed;
static unsigned int s_failed;
static unsigned char s_file[CHECK_BYTES];
static unsigned char s_raw[CHECK_BYTES];
static unsigned char s_out[CHECK_BYTES + CHECK_GUARD];
static unsigned char s_rebuilt[CHECK_BYTES];
static EngineIngestTools s_tools;
// the file that the damage changes. A read of its path takes the bytes of s_file, `bytes` of them
static const char *s_damaged_path;
static unsigned long long s_damaged_bytes;

static void check_line(const char *name, const char *what, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    if (!passed)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "  FAIL  ");
        mmgr_line_put(out, name);
        mmgr_line_put(out, ": ");
        mmgr_line_put(out, what);
        mmgr_line_ch(out, '\n');
        platform_line_out_ended();
    }
}

static embed_word text_length(const char *text)
{
    return EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = text, .cap = 512u);
}

static int text_is(const char *text, const char *other)
{
    const embed_word length = text_length(text);
    return (length == text_length(other)) &&
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = text, .other = other, .bytes = length) == 0);
}

static int is_damaged(const char *path)
{
    return (s_damaged_path != EMBED_NULL) && text_is(path, s_damaged_path);
}

static long long check_read(const EngineFileRange *range)
{
    if (is_damaged(range->path))
    {
        if ((range->offset > s_damaged_bytes) || (range->bytes > (s_damaged_bytes - range->offset)))
        {
            return -1LL;
        }
        // Explicit cast takes bytes of the file, which CHECK_BYTES bounds
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = range->out, .src = s_file + range->offset,
                   .bytes = (embed_word)range->bytes);
        return (long long)range->bytes;
    }
    unsigned long long got = 0ULL;
    return platform_file_read_at(range->path, range->offset, range->out, range->bytes, &got) ? (long long)got : -1LL;
}

static long long check_size(const char *path)
{
    unsigned long long bytes = 0ULL;
    if (is_damaged(path))
    {
        return (long long)s_damaged_bytes;
    }
    return platform_file_size(path, &bytes) ? (long long)bytes : -1LL;
}

// the number at `*text`, which then moves past it and past one comma
static unsigned long long number_taken(const char **text)
{
    unsigned long long value = 0ULL;
    while ((**text >= '0') && (**text <= '9'))
    {
        value = (value * 10ULL) + (unsigned long long)(**text - '0');
        *text += 1;
    }
    *text += (**text == ',') ? 1 : 0;
    return value;
}

// the case of the words at `words`: 1, or 0 where they name no reader or too long a path
static int case_read(const char *folder, char **words, CheckCase *one)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = one, .bytes = EMBED_SIZEOF(*one), .val = 0);
    one->name = words[0];
    one->member = text_is(words[2], "-") ? EMBED_NULL : words[2];
    one->refused = text_is(words[3], "refused");
    one->unread = text_is(words[3], "unread");
    for (unsigned int at = 0u; at < 3u; at += 1u)
    {
        one->reader = text_is(words[1], s_readers[at].name) ? &s_readers[at] : one->reader;
    }
    VerbaLinea line = mmgr_line_over(one->path, EMBED_SIZEOF(one->path));
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, one->name);
    (void)mmgr_line_finish(&line);
    VerbaLinea raw = mmgr_line_over(one->raw_path, EMBED_SIZEOF(one->raw_path));
    mmgr_line_put(&raw, one->path);
    mmgr_line_put(&raw, (one->member != EMBED_NULL) ? "." : "");
    mmgr_line_put(&raw, (one->member != EMBED_NULL) ? one->member : "");
    mmgr_line_put(&raw, ".raw");
    (void)mmgr_line_finish(&raw);
    const char *bytes = words[5];
    const char *sizes = words[7];
    // Explicit cast takes the bytes of an element, 8 at most
    one->extent.element_bytes = (unsigned int)number_taken(&bytes);
    one->extent.element_type = (words[4][0] == 'f')   ? ENGINE_ELEMENT_FLOAT
                               : (words[4][0] == 'i') ? ENGINE_ELEMENT_SIGNED
                                                      : ENGINE_ELEMENT_UNSIGNED;
    for (const char *axis = words[6]; (*axis != '\0') && (one->extent.rank < ENGINE_ARRAY_RANK); axis += 1)
    {
        one->extent.axes[one->extent.rank] = (*axis == '.') ? '\0' : *axis;
        one->extent.sizes[one->extent.rank] = number_taken(&sizes);
        one->extent.rank += 1u;
    }
    return one->reader != EMBED_NULL;
}

static int extent_is(const EngineArrayExtent *found, const EngineArrayExtent *wanted)
{
    int same = (found->rank == wanted->rank) && (found->element_bytes == wanted->element_bytes) &&
               (found->element_type == wanted->element_type);
    for (unsigned int axis = 0u; same && (axis < wanted->rank); axis += 1u)
    {
        same = (found->sizes[axis] == wanted->sizes[axis]) && (found->axes[axis] == wanted->axes[axis]);
    }
    return same;
}

// the read of the rows from `first` to `end` of the case into s_out, which has room for `room` bytes
static long long case_rows(const CheckCase *one, const EngineArrayExtent *extent, unsigned long long first,
                           unsigned long long end, unsigned long long room, EngineSideBytes *side)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    const EngineArrayRead read = {one->path, one->member, &s_tools, extent, first, end, s_out, room, side, &error};
    return one->reader->read(&read);
}

static int same_bytes(const unsigned char *left, const unsigned char *right, unsigned long long bytes)
{
    // Explicit cast takes a count that CHECK_BYTES bounds
    return (bytes == 0ULL) ||
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = left, .other = right, .bytes = (embed_word)bytes) == 0);
}

// The bridge of a whole read: where the reader kept the side bytes of the file, the file comes back from them
static void case_bridge(const CheckCase *one, unsigned long long bytes)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const long long got = case_rows(one, &one->extent, 0ULL, one->extent.sizes[0], CHECK_BYTES, &side);
    check_line(one->name, "the read with side bytes gives the same elements",
               (got == (long long)bytes) && same_bytes(s_out, s_raw, bytes));
    if ((got < 0LL) || (side.leaves == 0ULL))
    {
        return;
    }
    unsigned long long file_bytes = 0ULL;
    const int held = platform_file_size(one->path, &file_bytes) && (file_bytes <= CHECK_BYTES) &&
                     platform_file_read_at(one->path, 0ULL, s_file, file_bytes, &file_bytes) &&
                     (side.member_bytes[0] == file_bytes);
    const long long written = splice_member_write(&side, 0ULL, s_out, bytes, s_rebuilt, CHECK_BYTES, &error);
    check_line(one->name, "the bridge writes the file again",
               held && (written == (long long)file_bytes) && same_bytes(s_rebuilt, s_file, file_bytes));
    splice_side_release(&side);
}

static void case_checked(const CheckCase *one)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    const EngineDescribeRequest describe = {one->path, one->member, &s_tools, &extent, &error};
    const int described = one->reader->describe(&describe) == 0L;
    if (one->refused)
    {
        check_line(one->name, "the describe refuses it", !described);
        check_line(one->name, "the read refuses it",
                   case_rows(one, &one->extent, 0ULL, 1ULL, CHECK_BYTES, EMBED_NULL) < 0LL);
        return;
    }
    check_line(one->name, "the describe gives its axes, its sizes and its element",
               described && extent_is(&extent, &one->extent));
    if (one->unread)
    {
        check_line(one->name, "the read refuses it",
                   case_rows(one, &one->extent, 0ULL, one->extent.sizes[0], CHECK_BYTES, EMBED_NULL) < 0LL);
        return;
    }
    unsigned long long bytes = 0ULL;
    if (!platform_file_size(one->raw_path, &bytes) || (bytes > CHECK_BYTES) ||
        ((bytes != 0ULL) && !platform_file_read_at(one->raw_path, 0ULL, s_raw, bytes, &bytes)))
    {
        check_line(one->name, "its elements are there", 0);
        return;
    }
    const unsigned long long rows = one->extent.sizes[0];
    const unsigned long long row = (rows != 0ULL) ? (bytes / rows) : 0ULL;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_out, .bytes = EMBED_SIZEOF(s_out), .val = 0xCC);
    const long long whole = case_rows(one, &one->extent, 0ULL, rows, bytes, EMBED_NULL);
    check_line(one->name, "the read gives every element",
               (whole == (long long)bytes) && same_bytes(s_out, s_raw, bytes) && (s_out[bytes] == 0xCCu));
    if (rows > 2ULL)
    {
        const unsigned long long some = (rows - 2ULL) * row;
        const long long middle = case_rows(one, &one->extent, 1ULL, rows - 1ULL, CHECK_BYTES, EMBED_NULL);
        check_line(one->name, "the read gives the middle rows",
                   (middle == (long long)some) && same_bytes(s_out, s_raw + row, some));
    }
    if (bytes != 0ULL)
    {
        check_line(one->name, "a read into too little room fails",
                   case_rows(one, &one->extent, 0ULL, rows, bytes - 1ULL, EMBED_NULL) < 0LL);
    }
    check_line(one->name, "a read of rows past the last fails",
               case_rows(one, &one->extent, 0ULL, rows + 1ULL, CHECK_BYTES, EMBED_NULL) < 0LL);
    EngineArrayExtent other = one->extent;
    other.sizes[one->extent.rank - 1u] += 1ULL;
    check_line(one->name, "a read with another extent fails",
               case_rows(one, &other, 0ULL, rows, CHECK_BYTES, EMBED_NULL) < 0LL);
    case_bridge(one, bytes);
}

// a describe and a read of the damaged file: 1 where the read kept inside its room
static int damage_held(const CheckCase *one)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    const EngineDescribeRequest describe = {one->path, one->member, &s_tools, &extent, &error};
    if (one->reader->describe(&describe) != 0L)
    {
        return 1;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_out + CHECK_BYTES, .bytes = CHECK_GUARD, .val = 0xCC);
    const long long got = case_rows(one, &extent, 0ULL, extent.sizes[0], CHECK_BYTES, EMBED_NULL);
    unsigned int kept = 1u;
    for (unsigned int at = 0u; at < CHECK_GUARD; at += 1u)
    {
        kept &= (s_out[CHECK_BYTES + at] == 0xCCu) ? 1u : 0u;
    }
    return (kept != 0u) && (got <= (long long)CHECK_BYTES);
}

static void case_damaged(const CheckCase *one)
{
    unsigned long long bytes = 0ULL;
    if (one->refused || one->unread || !platform_file_size(one->path, &bytes) || (bytes > CHECK_DAMAGE_BYTES) ||
        !platform_file_read_at(one->path, 0ULL, s_file, bytes, &bytes))
    {
        return;
    }
    static const unsigned char s_changes[3] = {0x01u, 0x80u, 0xFFu};
    int held = 1;
    s_damaged_path = one->path;
    s_damaged_bytes = bytes;
    for (unsigned long long at = 0ULL; at < bytes; at += 1ULL)
    {
        const unsigned char change = s_changes[at % 3ULL];
        s_file[at] ^= change;
        held = damage_held(one) && held;
        s_file[at] ^= change;
    }
    for (unsigned long long cut = 0ULL; cut < bytes; cut += 1ULL + (bytes / 64ULL))
    {
        s_damaged_bytes = cut;
        held = damage_held(one) && held;
    }
    s_damaged_path = EMBED_NULL;
    check_line(one->name, "a damaged copy reads inside its room or is refused", held);
}

// The describe of a case, its read with side bytes and its bridge. The elements of the case are in s_raw, and the bytes
// of its file in s_file
static int case_run(void *context)
{
    const CheckCase *const one = (const CheckCase *)context;
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    EngineArrayExtent extent;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &extent, .bytes = EMBED_SIZEOF(extent), .val = 0);
    const EngineDescribeRequest describe = {one->path, one->member, &s_tools, &extent, &error};
    if (one->reader->describe(&describe) != 0L)
    {
        return FAULT_REFUSED;
    }
    EngineSideBytes side;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &side, .bytes = EMBED_SIZEOF(side), .val = 0);
    const long long got = case_rows(one, &extent, 0ULL, extent.sizes[0], CHECK_BYTES, &side);
    int result =
        (got < 0LL) ? FAULT_REFUSED : (same_bytes(s_out, s_raw, (unsigned long long)got) ? FAULT_RIGHT : FAULT_WRONG);
    if ((result == FAULT_RIGHT) && (side.leaves != 0ULL))
    {
        const long long written =
            splice_member_write(&side, 0ULL, s_out, (unsigned long long)got, s_rebuilt, CHECK_BYTES, &error);
        result = (written < 0LL)
                     ? FAULT_REFUSED
                     : (same_bytes(s_rebuilt, s_file, (unsigned long long)written) ? FAULT_RIGHT : FAULT_WRONG);
    }
    splice_side_release(&side);
    return result;
}

static void case_faults(CheckCase *one)
{
    unsigned long long bytes = 0ULL;
    if (one->refused || one->unread || !platform_file_read(one->path, s_file, CHECK_BYTES, &bytes) ||
        !platform_file_read(one->raw_path, s_raw, CHECK_BYTES, &bytes))
    {
        return;
    }
    FaultWalk walk;
    const int held = fault_walked(FAULT_EVERY, case_run, one, &walk);
    check_line(one->name, "each cell and each read that fails gives a refusal and leaves no cell", held);
    // a file with no byte reads nothing of its elements, and its describe alone has a read
    check_line(one->name, "the walk met a fault", walk.calls != 0ULL);
}

int program_main(int count, char **words)
{
    if ((count < (3 + CASE_WORDS)) || (((count - 3) % CASE_WORDS) != 0))
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "usage: array_read_check <cases | damage | faults> <folder> (<the 8 words of a case>)...\n");
        platform_line_out_ended();
        return 2;
    }
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &s_tools, .bytes = EMBED_SIZEOF(s_tools), .val = 0);
    s_tools.read = check_read;
    s_tools.size = check_size;
    s_tools.decode[ENGINE_CODEC_GZIP] = inflate_gzip_decode;
    s_tools.decode[ENGINE_CODEC_DEFLATE] = inflate_raw_decode;
    static CheckCase s_case;
    for (int at = 3; at < count; at += CASE_WORDS)
    {
        if (!case_read(words[2], words + at, &s_case))
        {
            check_line(words[at], "the case names a reader", 0);
        }
        else if (text_is(words[1], "damage"))
        {
            case_damaged(&s_case);
        }
        else if (text_is(words[1], "faults"))
        {
            case_faults(&s_case);
        }
        else
        {
            case_checked(&s_case);
        }
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  array_read_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
