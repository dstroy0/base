# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# suite_sources.sh: sourced by suite_library.sh of export, with TOP set. It holds what base adds to the library of its
# suites.
#
# ORIOR_COVERAGE=1 gives the library of Linux the counters of clang's --coverage. A program there links no C library,
# and linux_gcov.c is the runtime of the counters. That file has no counters of its own, since it writes them. The deps
# have none, because their own scans measure them. Each line keeps its own count at -O0, and an object that gcov reads
# has no LTO.
if [[ -n "${ORIOR_COVERAGE:-}" ]] && [ "$(uname -s)" = Linux ]; then
    LTO_WORDS=()
    MMGR_LIBRARY_WORDS+=(-O0 --coverage -fprofile-update=atomic
        "-fprofile-exclude-files=.*/deps/.*;.*/linux_gcov\\.c")
    SOURCES+=("$TOP/includes/platform/posix/linux/linux_gcov.c")
fi
