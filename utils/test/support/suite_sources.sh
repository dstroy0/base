# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# suite_sources.sh: sourced by the build of the suites' library (suite_library.sh of export). It adds the sources of base
# that the suites test and that the list of a program (base_sources.sh) does not have.
SOURCES+=("$TOP/includes/base/exact_types/integers/exact_record/exact_record.c"
          "$TOP/includes/base/exact_types/integerfloats/edouble/edouble_record.c")
