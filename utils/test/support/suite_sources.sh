# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# suite_sources.sh: sourced by the build of the suites' library (suite_library.sh of export). It adds the sources of base
# that the suites test and that the list of a program (base_sources.sh) does not have.
SUITE_BASE="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
SOURCES+=("$SUITE_BASE/includes/base/exact_types/integers/exact_record/exact_record.c"
          "$SUITE_BASE/includes/base/exact_types/integerfloats/edouble/edouble_record.c")
# The writers and readers of the k-files. They keep their files through the store of the query run, qry_krep_store.c,
# and so krep_disk.c stays out: its store has the same names
SOURCES+=("$SUITE_BASE/includes/file_defs/krep/krep_io.c" "$SUITE_BASE/includes/file_defs/krep/krep_sections.c")
# The readers of the formats and their writers, with the codecs that they read through
for folder in npy nifti nrrd dicom splice zarr tiff fits parquet hdf5; do
    SOURCES+=("$SUITE_BASE/includes/formats/$folder"/*.c)
done
for folder in zip ljpeg blosc snappy lz4 hcompress plio rice; do
    SOURCES+=("$SUITE_BASE/includes/codecs/$folder"/*.c)
done
