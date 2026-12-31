// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// driver_link_check.c: a program of Linux opens a library of the system, and one with the static link opens none.
//
//     driver_link_check <static | loader>
//
// The math library of the system stands for a driver, as each Linux of the C library has it. A thread of the platform
// calls it too, since a driver needs the thread storage of the C library in each thread. Where the machine has the
// driver of the GPU, the check also moves bytes to the device and back.
#include "cellularum_laboro/cellularum_laboro.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

// the bytes that go to the device and back, and the times that each thread moves them
#define CHECK_BYTES 4096u
#define CHECK_ROUNDS 50u

typedef double (*CheckRoot)(double value);
typedef int (*CheckInit)(unsigned int flags);
typedef int (*CheckDevice)(int *device, int ordinal);
typedef int (*CheckContext)(void **context, unsigned int flags, int device);
typedef int (*CheckCurrent)(void *context);
typedef int (*CheckTaken)(unsigned long long *place, unsigned long long bytes);
typedef int (*CheckIn)(unsigned long long place, const void *bytes, unsigned long long count);
typedef int (*CheckOut)(void *bytes, unsigned long long place, unsigned long long count);

static unsigned int s_checks;
static unsigned int s_failed;

static void check(int passed, const char *name)
{
    s_checks += 1u;
    s_failed += passed ? 0u : 1u;
    if (!passed)
    {
        VerbaLinea *const out = platform_line_out();
        mmgr_line_put(out, "  FAIL  ");
        mmgr_line_put(out, name);
        mmgr_line_ch(out, '\n');
        platform_line_out_ended();
    }
}

// what a thread works on: the calls of the libraries, and its answer
typedef struct
{
    CheckRoot root;
    CheckCurrent current;
    CheckTaken taken;
    CheckIn in;
    CheckOut out;
    void *context;
    int whole;
} CheckWork;

// the call of the math library, and the bytes to the device and back where there is one
static void worked(void *context)
{
    CheckWork *const work = (CheckWork *)context;
    int whole = work->root(2.25) == 1.5;
    if (work->current != EMBED_NULL)
    {
        unsigned char sent[CHECK_BYTES];
        unsigned char back[CHECK_BYTES];
        unsigned long long place = 0ULL;
        whole = whole && (work->current(work->context) == 0) && (work->taken(&place, CHECK_BYTES) == 0);
        for (unsigned int round = 0u; whole && (round < CHECK_ROUNDS); round += 1u)
        {
            memor.set(&(MemoriaCfg){.dst = sent, .val = (unsigned char)(round + 1u), .bytes = CHECK_BYTES});
            memor.set(&(MemoriaCfg){.dst = back, .val = 0, .bytes = CHECK_BYTES});
            whole = (work->in(place, sent, CHECK_BYTES) == 0) && (work->out(back, place, CHECK_BYTES) == 0) &&
                    (memor.cmp(&(MemoriaCfg){.src = sent, .other = back, .bytes = CHECK_BYTES}) == 0);
        }
    }
    work->whole = whole;
}

// the calls of the driver at `driver` into `work`: 1, or 0 where the machine has no device
static int device_opened(void *driver, CheckWork *work)
{
    const CheckInit init = (CheckInit)platform_library_symbol(driver, "cuInit");
    const CheckDevice device_of = (CheckDevice)platform_library_symbol(driver, "cuDeviceGet");
    const CheckContext context_of = (CheckContext)platform_library_symbol(driver, "cuCtxCreate_v2");
    int device = 0;
    if ((init == EMBED_NULL) || (device_of == EMBED_NULL) || (context_of == EMBED_NULL) || (init(0u) != 0) ||
        (device_of(&device, 0) != 0) || (context_of(&work->context, 0u, device) != 0))
    {
        return 0;
    }
    work->current = (CheckCurrent)platform_library_symbol(driver, "cuCtxSetCurrent");
    work->taken = (CheckTaken)platform_library_symbol(driver, "cuMemAlloc_v2");
    work->in = (CheckIn)platform_library_symbol(driver, "cuMemcpyHtoD_v2");
    work->out = (CheckOut)platform_library_symbol(driver, "cuMemcpyDtoH_v2");
    return 1;
}

int program_main(int count, char **words)
{
    void *const library = platform_library_opened("libm.so.6");
    if ((count == 2) && (words[1][0] == 's'))
    {
        check(library == EMBED_NULL, "a static program opens no library");
        check(platform_library_opened("libcuda.so.1") == EMBED_NULL, "a static program opens no driver");
    }
    else
    {
        CheckWork work = {.whole = 0};
        check(library != EMBED_NULL, "the program opens a library of the system");
        check(platform_library_opened("libnone_of_this_name.so.1") == EMBED_NULL,
              "a library that is not there is none");
        work.root = (library != EMBED_NULL) ? (CheckRoot)platform_library_symbol(library, "sqrt") : EMBED_NULL;
        check(work.root != EMBED_NULL, "the library gives its call");
        void *const driver = platform_library_opened("libcuda.so.1");
        const int device = (driver != EMBED_NULL) && device_opened(driver, &work);
        VerbaLinea *const said = platform_line_out();
        mmgr_line_put(said,
                      device ? "  the GPU: its driver takes part\n" : "  the GPU: none here, and no check of it\n");
        platform_line_out_ended();
        if (work.root != EMBED_NULL)
        {
            worked(&work);
            check(work.whole, "the first thread calls it");
            work.whole = 0;
            PlatformWorker worker = {.running = 0};
            check(platform_worker_started(&worker, worked, &work) != 0, "a thread starts");
            platform_worker_joined(&worker);
            check(work.whole, "a thread of the platform calls it");
        }
    }
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  driver_link_check: ");
    mmgr_line_decimal(out, s_checks, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
