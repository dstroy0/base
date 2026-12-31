# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# suite_sources.sh: sourced by suite_library.sh of export, with TOP set. It holds what base adds to the library of its
# suites.
#
# A coverage build has no LTO, in MMgr's objects too. The link of a suite with counters goes through the linker of the
# system, which does not read bitcode.
if [[ -n "${ORIOR_COVERAGE:-}" ]]; then
    LTO_WORDS=()
fi
