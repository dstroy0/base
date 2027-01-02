// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// fault_calls.c: a call of the platform that fails on request (fault_calls.h). The linker gives each name of the
// platform that fault_calls.sh lists to the __wrap_ call here, and the platform's own call is the __real_ one. Each
// call here answers as the header of the platform says that a failed one does
#include "fault_calls.h"

#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

// The state of the faults. `kinds` are those of the call that fails, 0 where none does, and `left` the calls before it.
// `failed` is 1 once it came. `cells` counts the cells that the program holds
typedef struct
{
    unsigned int kinds;
    unsigned long long left;
    int failed;
    unsigned long long cells;
    void *large;
} FaultState;

static FaultState s_fault;

// 1 where this call of `kind` fails
static int fault_comes(unsigned int kind)
{
    if ((s_fault.kinds & kind) == 0u)
    {
        return 0;
    }
    if (s_fault.left != 0ULL)
    {
        s_fault.left -= 1ULL;
        return 0;
    }
    s_fault.kinds = 0u;
    s_fault.failed = 1;
    return 1;
}

void *__real_platform_cell_taken(unsigned long long bytes, unsigned int place, int ephemeral);
void *__real_platform_cell_cleared(unsigned long long count, unsigned long long size, unsigned int place,
                                   int ephemeral);
void *__real_platform_cell_grown(void *cell, unsigned long long held, unsigned long long bytes, unsigned int place,
                                 int ephemeral);
void __real_platform_cell_released(void *cell, unsigned int place);

void *__wrap_platform_cell_taken(unsigned long long bytes, unsigned int place, int ephemeral)
{
    void *const cell = fault_comes(FAULT_MEMORY) ? EMBED_NULL : __real_platform_cell_taken(bytes, place, ephemeral);
    s_fault.cells += (cell != EMBED_NULL) ? 1ULL : 0ULL;
    s_fault.large = ((cell != EMBED_NULL) && (bytes >= FAULT_LARGE_BYTES)) ? cell : s_fault.large;
    return cell;
}

void *__wrap_platform_cell_cleared(unsigned long long count, unsigned long long size, unsigned int place, int ephemeral)
{
    void *const cell =
        fault_comes(FAULT_MEMORY) ? EMBED_NULL : __real_platform_cell_cleared(count, size, place, ephemeral);
    s_fault.cells += (cell != EMBED_NULL) ? 1ULL : 0ULL;
    return cell;
}

void *__wrap_platform_cell_grown(void *cell, unsigned long long held, unsigned long long bytes, unsigned int place,
                                 int ephemeral)
{
    void *const grown =
        fault_comes(FAULT_MEMORY) ? EMBED_NULL : __real_platform_cell_grown(cell, held, bytes, place, ephemeral);
    // the old cell goes back as the new one comes, and a growth from no cell takes one more
    s_fault.cells += ((cell == EMBED_NULL) && (grown != EMBED_NULL)) ? 1ULL : 0ULL;
    return grown;
}

void __wrap_platform_cell_released(void *cell, unsigned int place)
{
    s_fault.cells -= (cell != EMBED_NULL) ? 1ULL : 0ULL;
    s_fault.large = (cell == s_fault.large) ? EMBED_NULL : s_fault.large;
    __real_platform_cell_released(cell, place);
}

int __real_platform_file_size(const char *path, unsigned long long *bytes);
int __real_platform_file_read(const char *path, void *out, unsigned long long capacity, unsigned long long *bytes);
int __real_platform_file_read_at(const char *path, unsigned long long from, void *out, unsigned long long count,
                                 unsigned long long *got);
unsigned long long __real_platform_file_sized_read(const char *path, void *out, unsigned long long capacity);
int __real_platform_folder_listed(const char *path, PlatformFolderEntry each, void *context);

int __wrap_platform_file_size(const char *path, unsigned long long *bytes)
{
    return fault_comes(FAULT_READ) ? 0 : __real_platform_file_size(path, bytes);
}

int __wrap_platform_file_read(const char *path, void *out, unsigned long long capacity, unsigned long long *bytes)
{
    return fault_comes(FAULT_READ) ? 0 : __real_platform_file_read(path, out, capacity, bytes);
}

int __wrap_platform_file_read_at(const char *path, unsigned long long from, void *out, unsigned long long count,
                                 unsigned long long *got)
{
    return fault_comes(FAULT_READ) ? 0 : __real_platform_file_read_at(path, from, out, count, got);
}

unsigned long long __wrap_platform_file_sized_read(const char *path, void *out, unsigned long long capacity)
{
    return fault_comes(FAULT_READ) ? PLATFORM_UNREAD : __real_platform_file_sized_read(path, out, capacity);
}

int __wrap_platform_folder_listed(const char *path, PlatformFolderEntry each, void *context)
{
    return fault_comes(FAULT_READ) ? 0 : __real_platform_folder_listed(path, each, context);
}

PlatformFile *__real_platform_file_open(const char *path, const char *mode);
int __real_platform_file_seek(PlatformFile *file, long long offset, int whence);
long long __real_platform_file_tell(const PlatformFile *file);
embed_word __real_platform_file_read_items(void *out, embed_word size, embed_word count, PlatformFile *file);
embed_word __real_platform_file_write_items(const void *bytes, embed_word size, embed_word count, PlatformFile *file);
int __real_platform_file_close(PlatformFile *file);

PlatformFile *__wrap_platform_file_open(const char *path, const char *mode)
{
    return fault_comes((mode[0] == 'r') ? FAULT_READ : FAULT_WRITE) ? EMBED_NULL
                                                                    : __real_platform_file_open(path, mode);
}

int __wrap_platform_file_seek(PlatformFile *file, long long offset, int whence)
{
    return fault_comes(FAULT_READ) ? -1 : __real_platform_file_seek(file, offset, whence);
}

long long __wrap_platform_file_tell(const PlatformFile *file)
{
    return fault_comes(FAULT_READ) ? -1LL : __real_platform_file_tell(file);
}

embed_word __wrap_platform_file_read_items(void *out, embed_word size, embed_word count, PlatformFile *file)
{
    return fault_comes(FAULT_READ) ? 0u : __real_platform_file_read_items(out, size, count, file);
}

embed_word __wrap_platform_file_write_items(const void *bytes, embed_word size, embed_word count, PlatformFile *file)
{
    return fault_comes(FAULT_WRITE) ? 0u : __real_platform_file_write_items(bytes, size, count, file);
}

int __wrap_platform_file_close(PlatformFile *file)
{
    // the file closes in each case, as platform_file_closed does
    const int closed = __real_platform_file_close(file);
    return fault_comes(FAULT_WRITE) ? PLATFORM_FILE_END : closed;
}

int __real_platform_file_written(const char *path, const void *data, unsigned long long count);
int __real_platform_file_written_at(const char *path, unsigned long long at, const void *data,
                                    unsigned long long count);
int __real_platform_file_appended(const char *path, const void *data, unsigned long long count);
int __real_platform_file_put(long long file, const unsigned char *bytes, unsigned long long size);
int __real_platform_file_durable(long long file);
int __real_platform_file_synced(const char *path);
int __real_platform_folder_synced(const char *path);
int __real_platform_file_cut(const char *path, unsigned long long bytes);
int __real_platform_file_relocated(const char *from, const char *to);
int __real_platform_folder_made(const char *path);
long long __real_platform_file_made(const char *path);
int __real_platform_file_closed(long long file);

int __wrap_platform_file_written(const char *path, const void *data, unsigned long long count)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_written(path, data, count);
}

int __wrap_platform_file_written_at(const char *path, unsigned long long at, const void *data, unsigned long long count)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_written_at(path, at, data, count);
}

int __wrap_platform_file_appended(const char *path, const void *data, unsigned long long count)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_appended(path, data, count);
}

int __wrap_platform_file_put(long long file, const unsigned char *bytes, unsigned long long size)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_put(file, bytes, size);
}

int __wrap_platform_file_durable(long long file)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_durable(file);
}

int __wrap_platform_file_synced(const char *path)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_synced(path);
}

int __wrap_platform_folder_synced(const char *path)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_folder_synced(path);
}

int __wrap_platform_file_cut(const char *path, unsigned long long bytes)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_file_cut(path, bytes);
}

int __wrap_platform_file_relocated(const char *from, const char *to)
{
    return fault_comes(FAULT_WRITE) ? PLATFORM_MOVE_FAILED : __real_platform_file_relocated(from, to);
}

int __wrap_platform_folder_made(const char *path)
{
    return fault_comes(FAULT_WRITE) ? 0 : __real_platform_folder_made(path);
}

long long __wrap_platform_file_made(const char *path)
{
    return fault_comes(FAULT_WRITE) ? -1LL : __real_platform_file_made(path);
}

int __wrap_platform_file_closed(long long file)
{
    // the file closes in each case, as a handle that stays open would be a fault of this call
    const int closed = __real_platform_file_closed(file);
    return fault_comes(FAULT_WRITE) ? 0 : closed;
}

void fault_armed(unsigned int kinds, unsigned long long at)
{
    s_fault.kinds = kinds;
    s_fault.left = at;
    s_fault.failed = 0;
}

int fault_disarmed(void)
{
    s_fault.kinds = 0u;
    return s_fault.failed;
}

int fault_read_comes(void)
{
    return fault_comes(FAULT_READ);
}

void *fault_cell_large(void)
{
    return s_fault.large;
}

unsigned long long fault_cells(void)
{
    return s_fault.cells;
}

// the result `result` of a run put in the walk, for the run `at`, which began with `cells` cells
static void fault_counted(FaultWalk *walk, int result, unsigned long long at, unsigned long long cells)
{
    const int lost = s_fault.cells != cells;
    const int wrong = (result != FAULT_RIGHT) && (result != FAULT_REFUSED);
    walk->first = ((lost || wrong) && (walk->wrong == 0ULL) && (walk->lost == 0ULL)) ? at : walk->first;
    walk->wrong += wrong ? 1ULL : 0ULL;
    walk->lost += lost ? 1ULL : 0ULL;
    walk->right += (result == FAULT_RIGHT) ? 1ULL : 0ULL;
}

// a walk that failed in a line of the output: what it walked, its counts, and the first place that went wrong
static void fault_said(const char *what, const FaultWalk *walk)
{
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "        ");
    mmgr_line_put(out, what);
    mmgr_line_put(out, ": of ");
    mmgr_line_decimal(out, walk->calls, 1u);
    mmgr_line_put(out, " runs, ");
    mmgr_line_decimal(out, walk->wrong, 1u);
    mmgr_line_put(out, " gave a wrong answer and ");
    mmgr_line_decimal(out, walk->lost, 1u);
    mmgr_line_put(out, " left a cell, the first at ");
    mmgr_line_decimal(out, walk->first, 1u);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

// the calls of `kinds` that a run of the operation makes, and its result in `*result`
static unsigned long long fault_calls_of(unsigned int kinds, FaultRun run, void *context, int *result)
{
    fault_armed(kinds, ~0ULL);
    *result = run(context);
    const unsigned long long calls = ~0ULL - s_fault.left;
    (void)fault_disarmed();
    return calls;
}

// the calls at the start and at the end of an operation that each fail in turn, and the parts of the rest
#define FAULT_ENDS 96ULL
#define FAULT_PARTS 64ULL

int fault_walked(unsigned int kinds, FaultRun run, void *context, FaultWalk *walk)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = walk, .bytes = EMBED_SIZEOF(*walk), .val = 0);
    const unsigned long long cells = s_fault.cells;
    int result = FAULT_WRONG;
    const unsigned long long calls = fault_calls_of(kinds, run, context, &result);
    int ok = (result == FAULT_RIGHT) && (s_fault.cells == cells);
    const unsigned long long step =
        (calls > (2ULL * FAULT_ENDS)) ? (1ULL + ((calls - (2ULL * FAULT_ENDS)) / FAULT_PARTS)) : 1ULL;
    unsigned long long at = 0ULL;
    while (at < calls)
    {
        fault_armed(kinds, at);
        const int given = run(context);
        if (fault_disarmed())
        {
            walk->calls += 1ULL;
            fault_counted(walk, given, at, cells);
        }
        // the count of the cells that a run left does not count again for the next one
        s_fault.cells = cells;
        const int between = (at >= FAULT_ENDS) && ((at + step) < (calls - FAULT_ENDS));
        at += between ? step : 1ULL;
    }
    // the operation is right again after the last fault
    const int first = ok;
    ok = ok && (run(context) == FAULT_RIGHT) && (s_fault.cells == cells);
    if (!ok)
    {
        fault_said(first ? "the operation is not right after its faults" : "the operation is not right with no fault",
                   walk);
    }
    else if ((walk->wrong != 0ULL) || (walk->lost != 0ULL))
    {
        fault_said("calls that fail", walk);
    }
    return ok && (walk->wrong == 0ULL) && (walk->lost == 0ULL);
}

int fault_altered(unsigned char *bytes, unsigned long long count, unsigned long long *cut, unsigned long long most,
                  int strict, FaultRun run, void *context, FaultWalk *walk)
{
    static const unsigned char s_changes[3] = {0x01u, 0x80u, 0xFFu};
    EMBED_CALL(memor.set, MemoriaCfg, .dst = walk, .bytes = EMBED_SIZEOF(*walk), .val = 0);
    const unsigned long long cells = s_fault.cells;
    const unsigned long long step = (count > most) ? ((count + most - 1ULL) / most) : 1ULL;
    for (unsigned long long at = 0ULL; at < count; at += step)
    {
        for (unsigned int change = 0u; change < 3u; change += 1u)
        {
            const unsigned char own = bytes[at];
            bytes[at] = (unsigned char)(own ^ s_changes[change]);
            fault_counted(walk, run(context), at, cells);
            s_fault.cells = cells;
            bytes[at] = own;
            walk->calls += 1ULL;
        }
    }
    const int changed = (!strict || (walk->wrong == 0ULL)) && (walk->lost == 0ULL);
    if (!changed)
    {
        fault_said("changed bytes", walk);
    }
    for (unsigned long long end = 0ULL; (cut != EMBED_NULL) && (end < count); end += step)
    {
        *cut = end;
        fault_counted(walk, run(context), end, cells);
        s_fault.cells = cells;
        walk->calls += 1ULL;
    }
    if (cut != EMBED_NULL)
    {
        *cut = count;
    }
    const int held = (!strict || (walk->wrong == 0ULL)) && (walk->lost == 0ULL);
    if (changed && !held)
    {
        fault_said("shorter files", walk);
    }
    return held;
}
