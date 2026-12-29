# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# zstd_libzstd_vectors.py: the frames that libzstd itself writes, for zstd_libzstd_check to match byte for byte.
#
#     python3 -I zstd_libzstd_vectors.py <folder> <libzstd.so | compression.zstd> <a text file>
#
# The script writes each input to <folder>/in_<n> and every frame to <folder>/frames.bin. A record there holds the
# index of the input in 4 bytes and the level in 4. Then it holds the checksum flag, and a byte of 1 where the writer
# keeps the path of libzstd that writes the frame. A byte gives the release: 0 for 1.5.6, 1 for 1.5.7, 2 for 1.5.5,
# 3 for 1.5.4 and 4 for 1.5.2.
# Then a byte of 1 marks a stream of unknown size. The frame's bytes in 8 follow, then the frame.
#
# Every number is least byte first. libzstd takes the input whole in one call. A zarr writer gives a chunk in the
# same way, and a parquet writer gives a page. Each input but the empty one also goes through a stream that never
# knows its size, as libtiff writes each chunk.
#
# The expected frames come from outside this tree: the libzstd at <libzstd.so>, or the compression.zstd of this
# python. Releases 1.5.2 to 1.5.7 each write frames of their own at some levels. The script refuses any other release.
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
# The window bits of each level in the table of the largest inputs, which a stream of unknown size takes
WINDOW_LOGS = (19, 19, 20, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 22, 23, 23, 23, 25, 26, 27)
# The window bits of every level in each of the three tables of smaller inputs
TABLE_WINDOWS = (None, 18, 17, 14)
LEVEL_DEFAULT = 3
BTOPT = 7
# the least window bits at which libzstd adds long distance matches to the optimal parse, which the writer refuses
LDM_WINDOW = 27
BLOCK = 128 * 1024


def row_of(level):
    return LEVEL_DEFAULT if level == 0 else max(level, 0)


def table_of(size):
    # ZSTD_getCParams_internal: the table by the input's size, and the row by the level
    return (size <= 256 * 1024) + (size <= 128 * 1024) + (size <= 16 * 1024)


def window_of(level, size):
    # ZSTD_adjustCParams_internal: the window no larger than the input needs, and 2 to the power 10 at least
    table = table_of(size)
    window = WINDOW_LOGS[row_of(level)] if table == 0 else TABLE_WINDOWS[table]
    source = 6 if size < 64 else (size - 1).bit_length()
    return max(min(window, source), 10)


def sized_written(level, size):
    return STRATEGIES[table_of(size)][row_of(level)] < BTOPT or window_of(level, size) < LDM_WINDOW


def unsized_written(level, size):
    # A stream of unknown size takes the table of the largest inputs. Past its window and one block, its buffer starts
    # again from its first byte, and the writer refuses that input
    strategy = STRATEGIES[0][row_of(level)]
    window = WINDOW_LOGS[row_of(level)]
    return size <= (1 << window) + BLOCK and (strategy < BTOPT or window < LDM_WINDOW)


if source == "compression.zstd":
    import compression.zstd as zstd

    version = zstd.zstd_version_info[0] * 10000 + zstd.zstd_version_info[1] * 100 + zstd.zstd_version_info[2]

    def frame_of(data, level, checksum):
        options = {zstd.CompressionParameter.compression_level: level,
                   zstd.CompressionParameter.checksum_flag: checksum}
        return zstd.compress(data, options=options)

    def frame_streamed(data, level, checksum):
        # the input through ZSTD_compressStream2 with no size given, then the frame's end, as libtiff writes
        options = {zstd.CompressionParameter.compression_level: level,
                   zstd.CompressionParameter.checksum_flag: checksum}
        compressor = zstd.ZstdCompressor(options=options)
        frame = compressor.compress(data, mode=zstd.ZstdCompressor.CONTINUE)
        return frame + compressor.flush(mode=zstd.ZstdCompressor.FLUSH_FRAME)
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

    class Buffer(ctypes.Structure):
        # ZSTD_inBuffer and ZSTD_outBuffer share this layout
        _fields_ = [("data", ctypes.c_void_p), ("size", ctypes.c_size_t), ("pos", ctypes.c_size_t)]

    lib.ZSTD_compressStream2.restype = ctypes.c_size_t
    lib.ZSTD_compressStream2.argtypes = [ctypes.c_void_p, ctypes.POINTER(Buffer), ctypes.POINTER(Buffer), ctypes.c_int]
    ZSTD_E_CONTINUE = 0
    ZSTD_E_END = 2

    def frame_streamed(data, level, checksum):
        # the input through ZSTD_compressStream2 with no size given, then the frame's end, as libtiff writes
        room = lib.ZSTD_compressBound(len(data)) + 64
        out = ctypes.create_string_buffer(room)
        source_bytes = ctypes.create_string_buffer(data, len(data))
        context = lib.ZSTD_createCCtx()
        lib.ZSTD_CCtx_setParameter(context, ZSTD_C_COMPRESSION_LEVEL, level)
        lib.ZSTD_CCtx_setParameter(context, ZSTD_C_CHECKSUM_FLAG, checksum)
        source = Buffer(ctypes.cast(source_bytes, ctypes.c_void_p), len(data), 0)
        target = Buffer(ctypes.cast(out, ctypes.c_void_p), room, 0)
        left = lib.ZSTD_compressStream2(context, ctypes.byref(target), ctypes.byref(source), ZSTD_E_CONTINUE)
        empty = Buffer(None, 0, 0)
        while not lib.ZSTD_isError(left):
            left = lib.ZSTD_compressStream2(context, ctypes.byref(target), ctypes.byref(empty), ZSTD_E_END)
            if left == 0:
                break
        lib.ZSTD_freeCCtx(context)
        if lib.ZSTD_isError(left) or source.pos != len(data):
            print("  FAIL: libzstd's stream gave an error at level %d" % level)
            sys.exit(3)
        return out.raw[:target.pos]

if version == 10502:
    release = 4
elif version == 10504:
    release = 3
elif version == 10505:
    release = 2
elif version == 10506:
    release = 0
elif version == 10507:
    release = 1
else:
    print("  FAIL: %s is libzstd %d, and the vectors need 1.5.2, or 1.5.4 to 1.5.7" % (source, version))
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
    # inputs under 64 KiB, whose tables start the optimal parse at lower levels than the table of the largest inputs
    (text * 4)[:60000],
    diff_rows[:50000],
    raw_rows[:65536],
    bytes(50000),
    b"".join(bytes([rng.choice(b"abc")]) * (1 + rng.getrandbits(6)) for _ in range(1500)),
    rng.randbytes(3000) + rng.randbytes(20) * 900 + rng.randbytes(3000),
    bytes(rng.choice(b"ACGT") for _ in range(40000)),
]

levels = tuple(range(-1, 23))
count = 0
with open(os.path.join(folder, "frames.bin"), "wb") as frames:
    for index, data in enumerate(inputs):
        with open(os.path.join(folder, "in_%d" % index), "wb") as f:
            f.write(data)
        for level in levels:
            written = sized_written(level, len(data))
            for checksum in (0, 1):
                frame = frame_of(data, level, checksum) if written else b""
                frames.write(struct.pack("<IiBBBBQ", index, level, checksum, 1 if written else 0, release, 0,
                                         len(frame)))
                frames.write(frame)
                count += 1
                # An empty input gives a stream no call before its end, which then knows the size: no such frame
                if not data:
                    continue
                streamed = unsized_written(level, len(data))
                frame = frame_streamed(data, level, checksum) if streamed else b""
                frames.write(struct.pack("<IiBBBBQ", index, level, checksum, 1 if streamed else 0, release, 1,
                                         len(frame)))
                frames.write(frame)
                count += 1
print("  vectors: %d inputs, %d frames, libzstd %d" % (len(inputs), count, version))
