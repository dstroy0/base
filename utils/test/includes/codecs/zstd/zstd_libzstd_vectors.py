# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# zstd_libzstd_vectors.py: the frames that libzstd itself writes, for zstd_libzstd_check to match byte for byte.
#
#     python3 -I zstd_libzstd_vectors.py <folder> <libzstd.so | compression.zstd> <a text file>
#
# The script writes each input to <folder>/in_<n> and every frame to <folder>/frames.bin. A record there holds the
# index of the input in 4 bytes and the level in 4. Then it holds the checksum flag, and a byte of 1 where libzstd
# searches that level by fast, double-fast, greedy, lazy, lazy2 or btlazy2. A byte gives the release, 0 for 1.5.2 to
# 1.5.6 and 1 for 1.5.7, and a byte of 0 follows it. The frame's bytes in 8 follow, then the frame.
#
# Every number is least byte first. libzstd takes the input whole in one call. A zarr writer gives a chunk in the
# same way, and a parquet writer gives a page.
#
# The expected frames come from outside this tree: the libzstd at <libzstd.so>, or the compression.zstd of this
# python. Releases 1.5.2 to 1.5.6 write the same frames at these levels, and 1.5.7 writes others. The script refuses
# any other release.
import ctypes
import os
import random
import struct
import sys

folder, source, text_path = sys.argv[1], sys.argv[2], sys.argv[3]

# The strategy of each level of clevels.h, from the base row for the levels below 0 to level 22, in four tables. The
# tables take inputs past 256 KiB, to 256 KiB, to 128 KiB and to 16 KiB. 1 is fast, 2 double-fast, 3 greedy, 4 lazy,
# 5 lazy2, and 6 to 9 the searches by a binary tree
STRATEGIES = ((1, 1, 1, 2, 2, 3, 4, 4, 5, 5, 5, 5, 5, 6, 6, 6, 7, 7, 8, 9, 9, 9, 9),
              (1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 5, 6, 6, 7, 7, 7, 8, 8, 9, 9, 9, 9, 9),
              (1, 1, 1, 2, 2, 3, 4, 5, 5, 5, 5, 6, 6, 7, 7, 7, 8, 8, 8, 9, 9, 9, 9),
              (1, 1, 1, 2, 3, 4, 5, 5, 5, 6, 6, 7, 7, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9))
LEVEL_DEFAULT = 3
# the last strategy that the writer has a search for: btlazy2
STRATEGY_WRITTEN = 6


def strategy_of(level, size):
    # ZSTD_getCParams_internal: the table by the input's size, and the row by the level
    table = (size <= 256 * 1024) + (size <= 128 * 1024) + (size <= 16 * 1024)
    row = LEVEL_DEFAULT if level == 0 else max(level, 0)
    return STRATEGIES[table][row]


if source == "compression.zstd":
    import compression.zstd as zstd

    version = zstd.zstd_version_info[0] * 10000 + zstd.zstd_version_info[1] * 100 + zstd.zstd_version_info[2]

    def frame_of(data, level, checksum):
        options = {zstd.CompressionParameter.compression_level: level,
                   zstd.CompressionParameter.checksum_flag: checksum}
        return zstd.compress(data, options=options)
else:
    lib = ctypes.CDLL(source)
    lib.ZSTD_versionNumber.restype = ctypes.c_uint
    version = lib.ZSTD_versionNumber()
    lib.ZSTD_compressBound.restype = ctypes.c_size_t
    lib.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
    lib.ZSTD_isError.restype = ctypes.c_uint
    lib.ZSTD_isError.argtypes = [ctypes.c_size_t]
    lib.ZSTD_createCCtx.restype = ctypes.c_void_p
    lib.ZSTD_freeCCtx.argtypes = [ctypes.c_void_p]
    lib.ZSTD_CCtx_setParameter.restype = ctypes.c_size_t
    lib.ZSTD_CCtx_setParameter.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
    lib.ZSTD_compress2.restype = ctypes.c_size_t
    lib.ZSTD_compress2.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p,
                                   ctypes.c_size_t]
    lib.ZSTD_compress.restype = ctypes.c_size_t
    lib.ZSTD_compress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_int]
    ZSTD_C_COMPRESSION_LEVEL = 100
    ZSTD_C_CHECKSUM_FLAG = 201

    def frame_of(data, level, checksum):
        room = lib.ZSTD_compressBound(len(data))
        out = ctypes.create_string_buffer(room)
        context = lib.ZSTD_createCCtx()
        lib.ZSTD_CCtx_setParameter(context, ZSTD_C_COMPRESSION_LEVEL, level)
        lib.ZSTD_CCtx_setParameter(context, ZSTD_C_CHECKSUM_FLAG, checksum)
        size = lib.ZSTD_compress2(context, out, room, data, len(data))
        lib.ZSTD_freeCCtx(context)
        if lib.ZSTD_isError(size):
            print("  FAIL: libzstd gave an error at level %d" % level)
            sys.exit(3)
        frame = out.raw[:size]
        if checksum == 0:
            # the simple call writes the same frame, which the check takes as ZSTD_compress's
            simple = ctypes.create_string_buffer(room)
            simple_size = lib.ZSTD_compress(simple, room, data, len(data), level)
            if simple.raw[:simple_size] != frame:
                print("  FAIL: ZSTD_compress and ZSTD_compress2 differ at level %d" % level)
                sys.exit(3)
        return frame

if 10502 <= version <= 10506:
    release = 0
elif version == 10507:
    release = 1
else:
    print("  FAIL: %s is libzstd %d, and the vectors need 1.5.2 to 1.5.7" % (source, version))
    sys.exit(3)

os.makedirs(folder, exist_ok=True)
rng = random.Random(8878)
text = open(text_path, "rb").read()

# Rows of 16-bit samples of a smooth field and noise, as a microscope's chunk holds them, raw and as Predictor 2
# differences
field = [[1000 + ((x * 7 + y * 3) % 97) * 3 + rng.getrandbits(4) for x in range(610)] for y in range(480)]
raw_rows = b"".join(struct.pack("<610H", *row) for row in field)
diff_rows = b"".join(struct.pack("<610H", *([row[0]] + [(row[x] - row[x - 1]) & 0xFFFF for x in range(1, 610)]))
                     for row in field[:128])
far = rng.randbytes(65536)
inputs = [
    b"",
    b"a",
    b"abcdef",
    b"abcdefgh" * 2,
    # one byte: a single compressed block, then blocks of one repeated byte
    bytes(100000),
    bytes(300000),
    rng.randbytes(5000),
    # random bytes over two blocks, which go raw
    rng.randbytes(150000),
    text,
    text * 4,
    diff_rows,
    raw_rows,
    # few symbols in long runs: long matches and repeat offsets
    b"".join(bytes([rng.choice(b"ab")]) * (1 + rng.getrandbits(8)) for _ in range(1500)),
    # a repeat past the window of 2 MiB, which the search may not reach, and one inside it
    far + rng.randbytes(2200000) + far + rng.randbytes(1000) + far[:30000],
    text[:1000],
    text[:20000] if len(text) >= 20000 else (text * 20)[:20000],
    (text * 8)[:200000],
    # text, then image rows from byte 200000 inside the second full block, then text: 1.5.7 cuts that block near there
    (text * 8)[:200000] + raw_rows[:100000] + (text * 8)[:100000],
]

levels = tuple(range(-1, 17))
count = 0
with open(os.path.join(folder, "frames.bin"), "wb") as frames:
    for index, data in enumerate(inputs):
        with open(os.path.join(folder, "in_%d" % index), "wb") as f:
            f.write(data)
        for level in levels:
            written = strategy_of(level, len(data)) <= STRATEGY_WRITTEN
            for checksum in (0, 1):
                frame = frame_of(data, level, checksum) if written else b""
                frames.write(struct.pack("<IiBBBBQ", index, level, checksum, 1 if written else 0, release, 0,
                                         len(frame)))
                frames.write(frame)
                count += 1
print("  vectors: %d inputs, %d frames, libzstd %d" % (len(inputs), count, version))
