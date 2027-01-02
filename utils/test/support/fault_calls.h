// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// fault_calls.h: a call of the platform that fails on request. A check walks an operation with it. The first call of
// the operation fails, then the second one, up to its last. Each time the operation must refuse, and it must give back
// every cell that it took.
//
// The linker puts the calls of this file before those of the platform (fault_calls.sh). A program that links without
// its words has no such calls, and a walk then runs the operation one time.
#ifndef FAULT_CALLS_H
#define FAULT_CALLS_H

#ifdef __cplusplus
extern "C"
{
#endif

// the kinds of call that can fail: a cell of the pool, a read of a file or a folder, and a write
#define FAULT_MEMORY 1u
#define FAULT_READ 2u
#define FAULT_WRITE 4u
#define FAULT_EVERY (FAULT_MEMORY | FAULT_READ | FAULT_WRITE)

// the results of an operation: its answer is right, it refused, or its answer is wrong
#define FAULT_RIGHT 1
#define FAULT_REFUSED 0
#define FAULT_WRONG (-1)

    // An operation with its context. It answers with one of the three results. It gives back the cells that it took
    typedef int (*FaultRun)(void *context);

    // What a walk found. `calls` counts the calls that it failed. `right` counts the runs that gave the right answer
    // after a call that failed, as an operation can do without a cell that only saves time. `wrong` counts the runs
    // with a wrong answer, and `lost` those that left a cell. `first` is the first call whose run was wrong or left a
    // cell
    typedef struct
    {
        unsigned long long calls;
        unsigned long long right;
        unsigned long long wrong;
        unsigned long long lost;
        unsigned long long first;
    } FaultWalk;

    // The call `at` from now, counted from 0 among the calls of `kinds`, fails, and every other one goes to the
    // platform
    void fault_armed(unsigned int kinds, unsigned long long at);

    // no call fails from now. 1 where the call of fault_armed came and failed, else 0
    int fault_disarmed(void);

    // 1 where this read of a check fails. A check that gives a reader its bytes from memory asks this at each read, and
    // the read then counts as one of the platform
    int fault_read_comes(void);

    // the cells that the program took and did not give back
    unsigned long long fault_cells(void);

// The last cell of FAULT_LARGE_BYTES or more that the program took and holds, or EMBED_NULL. A check gives back
// through it a cell that the code under test holds to the end of the process
#define FAULT_LARGE_BYTES (1ULL << 20u)
    void *fault_cell_large(void);

    // The operation run one time for each call of `kinds` that it makes, with that call failed, until a run makes no
    // call that fails. That last run must be right. An operation of many calls has its first ones, its last ones and a
    // part of the rest fail. 1 where each run refused or was right and left no cell
    int fault_walked(unsigned int kinds, FaultRun run, void *context, FaultWalk *walk);

    // The operation run on changed bytes. Each byte of the `count` bytes at `bytes` changes in turn by 3 values, and
    // then goes back. Past `most` places the changes lie an even step apart. `cut`, where not EMBED_NULL, takes the
    // count of bytes that the file has, and each shorter file gets a run too. A run may refuse or be right, and where
    // `strict` is 1 a wrong answer fails. 1 where no run was wrong so or left a cell
    int fault_altered(unsigned char *bytes, unsigned long long count, unsigned long long *cut, unsigned long long most,
                      int strict, FaultRun run, void *context, FaultWalk *walk);

#ifdef __cplusplus
}
#endif

#endif
