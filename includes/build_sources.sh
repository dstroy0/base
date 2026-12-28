#!/usr/bin/env bash
# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# build_sources.sh: a script sources it for the sources and the words of its program. The file exact_types.sh of base
# tells what each list is for.
#
#     source includes/build_sources.sh
if [ -z "${BASE_BUILD_TOP:-}" ]; then
    BASE_BUILD_TOP="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
    # the objects go into the build folder of base, or of the program that has it as a dep and names its own top
    SHARED_OBJECTS_TOP="${SHARED_OBJECTS_TOP:-$BASE_BUILD_TOP}"
    source "$BASE_BUILD_TOP/includes/base/exact_types/exact_types.sh"
fi
