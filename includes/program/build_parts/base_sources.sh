# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# base_sources.sh: sourced by the build of a program. It holds the list of the sources of base, which use export alone.
# BASE_TOP is the folder that holds the includes of base, wherever the program keeps it.
BASE_TOP="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"

# every source of base that a program links, into BASE_SOURCES. The program links those of export beside them
base_sources_found() {
    local includes="$BASE_TOP/includes" source
    BASE_SOURCES=()
    # The calls into the system come from the folders of the platform, a file for each system. Other parts link those of
    # the probe, of the coverage, of the run and of the device
    while IFS= read -r source; do
        BASE_SOURCES+=("$source")
    done < <(find "$includes/graphics" "$includes/network" "$includes/platform" "$includes/program" "$includes/text" \
                  "$includes/file_defs/qry/writer" "$includes/codecs/zstd" "$includes/formats/pdf" -name '*.c' -not -name '*_probe.c' \
                  -not -name '*_mmio_read.c' -not -name '*_driver_events.c' -not -name '*_gcov.c' -not -name platform_device_defaults.c -not -path '*/regexp/platform/*' | sort)
    BASE_SOURCES+=("$includes/file_defs/qry/qry_read.c" "$includes/file_defs/qry/qry_writer_files.c" "$includes/file_defs/ksg/ksg_seal.c")
    # X25519 and Ed25519 are for the keys of the ssh of the remote link, and ChaCha20 and Poly1305 for its cipher
    BASE_SOURCES+=("$includes/codecs/ed25519/ed25519.c" "$includes/codecs/sha512/sha512.c" "$includes/codecs/chacha20/chacha20.c")
    # the context coder of the crystal format and its tower on the host
    BASE_SOURCES+=("$includes/codecs/kcr"/kcr_*.c "$includes/codecs/kcr/compression_context.c" "$includes/codecs/tower/tower_host.c")
    BASE_SOURCES+=("$includes/base/exact_types/integers"/exact_integer_{decimal,hash,line}.c "$includes/base/exact_types/bounds/exact_bounds.c"
                   "$includes/base/exact_types/decimal/exact_decimal.c")
}
