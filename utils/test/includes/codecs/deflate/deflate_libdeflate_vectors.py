# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# deflate_libdeflate_vectors.py: the streams that libdeflate 1.0 to 1.26 write, for deflate_libdeflate_check to match
# byte for byte.
#
#     python3 -I deflate_libdeflate_vectors.py <folder> <a text file> <release>=<libdeflate.so> ...
#
# The script writes each input to <folder>/in_<n> and every stream to <folder>/streams.bin. A record there holds the
# input's index in 4 bytes, then the level and the release in a byte each. The release is 0 for 1.7 and 1.8, 1 for
# 1.0 to 1.6, 2 for 1.19 to 1.26, and 3 for 1.9 to 1.18. At levels 10 to 12 it is 4 for 1.16, and 5 for 1.17 and
# 1.18. A byte of 1 then marks a raw stream of libdeflate_deflate_compress, and a byte of 0 a zlib stream of
# libdeflate_zlib_compress. The stream's bytes follow in 8, then the stream. Every number is least byte first.
# libdeflate takes the input whole in one call, as libtiff gives it a chunk.
#
# The expected streams come from the shared libraries that the call names, outside this tree. A library exports no
# release, and so the call names the release of each one. The script refuses any other release.
import ctypes
import os
import random
import struct
import sys

RELEASES = {"1.0": 1, "1.1": 1, "1.2": 1, "1.3": 1, "1.4": 1, "1.5": 1, "1.6": 1, "1.7": 0, "1.8": 0}
RELEASES.update({"1.%d" % minor: 2 for minor in range(19, 27)})
RELEASES.update({"1.%d" % minor: 3 for minor in range(9, 19)})
# At levels 10 to 12, 1.16 is release 4, and 1.17 and 1.18 are release 5. Below level 10 they are release 3
OPTIMAL_RELEASES = {"1.16": 4, "1.17": 5, "1.18": 5}
LEVELS = range(1, 13)


def writer_release(release, level):
    return OPTIMAL_RELEASES.get(release, RELEASES[release]) if level >= 10 else RELEASES[release]

folder, text_path = sys.argv[1], sys.argv[2]
libraries = []
for word in sys.argv[3:]:
    release, _, path = word.partition("=")
    if release not in RELEASES or not path:
        print("  FAIL: %s names no release from 1.0 to 1.26" % word)
        sys.exit(3)
    libraries.append((release, path))
if not libraries:
    print("  FAIL: the call names no libdeflate")
    sys.exit(3)

os.makedirs(folder, exist_ok=True)
rng = random.Random(1951)
text = open(text_path, "rb").read()

# Rows of 16-bit samples of a smooth field and noise, each a Predictor 2 difference, as an image chunk holds them
rows = []
for y in range(128):
    row = [1000 + ((x * 7 + y * 3) % 97) * 3 + rng.getrandbits(4) for x in range(512)]
    rows.append(struct.pack("<512H", *([row[0]] + [(row[x] - row[x - 1]) & 0xFFFF for x in range(1, 512)])))
block = bytes(rng.getrandbits(8) for _ in range(32760))
pattern = b"abcabdabcabe"
# Each size from 0 to 60 bytes, past every size below which a release stores its input
inputs = [(pattern * 6)[:size] for size in range(61)]
inputs += [
    bytes(100000),
    bytes(rng.getrandbits(8) for _ in range(5000)),
    # random bytes past two windows of 32 KiB, so that the window slides and the blocks go stored
    bytes(rng.getrandbits(8) for _ in range(150000)),
    text,
    text * 4,
    b"".join(rows),
    # few symbols in long runs: long chains and matches of 258
    b"".join(bytes([rng.choice(b"ab")]) * (1 + rng.getrandbits(8)) for _ in range(1500)),
    # a repeat at the edge of a window of 32 KiB
    block + block[:5000] + bytes(rng.getrandbits(8) for _ in range(40000)) + block[:3000],
    # text, then noise, then image rows: the statistics change, and the blocks split. It passes a block of 300000
    text * 2 + bytes(rng.getrandbits(8) for _ in range(60000)) + b"".join(rows) + text * 2,
]


def de_bruijn(symbols, order):
    # each string of `order` symbols once, as the standard construction of Lyndon words gives them
    sequence, word = [], [0] * (order + 1)

    def step(at, period):
        if at > order:
            if order % period == 0:
                sequence.extend(word[1:period + 1])
            return
        word[at] = word[at - period]
        step(at + 1, period)
        for symbol in range(word[at - period] + 1, symbols):
            word[at] = symbol
            step(at + 1, at)

    step(1, 1)
    return bytes(b"abcdefgh"[symbol] for symbol in sequence)


# 400 bytes of 8 letters, with no 3 bytes twice: a block of no match, whose code of offsets has no symbol
inputs.append(de_bruijn(8, 3)[:400])
# 2000 words of 4 bytes in a random order: matches of 4 bytes, past 50000 in a block. 3000 bytes of 8 letters come
# first, and so the first 4096 bytes and the first 2048 give other least match lengths
words = [bytes(rng.getrandbits(8) for _ in range(4)) for _ in range(2000)]
inputs.append(bytes(rng.choice(b"abcdefgh") for _ in range(3000)) +
              b"".join(rng.choice(words) for _ in range(70000)))
# a run of 302,000 bytes. From 1.19 on, one block takes it whole, since less than 305,000 bytes are left
inputs.append(bytes(302000))


def compressed(lib, function, bound, level, data):
    compressor = lib.libdeflate_alloc_compressor(level)
    if not compressor:
        print("  FAIL: libdeflate_alloc_compressor(%d) gave no compressor" % level)
        sys.exit(3)
    room = bound(compressor, len(data))
    out = ctypes.create_string_buffer(room)
    written = function(compressor, data, len(data), out, room)
    lib.libdeflate_free_compressor(compressor)
    if written == 0:
        print("  FAIL: libdeflate wrote no stream at level %d for %d bytes" % (level, len(data)))
        sys.exit(3)
    return out.raw[:written]


with open(os.path.join(folder, "streams.bin"), "wb") as streams:
    for index, data in enumerate(inputs):
        with open(os.path.join(folder, "in_%d" % index), "wb") as f:
            f.write(data)
    for release, path in libraries:
        lib = ctypes.CDLL(path)
        lib.libdeflate_alloc_compressor.restype = ctypes.c_void_p
        lib.libdeflate_alloc_compressor.argtypes = [ctypes.c_int]
        lib.libdeflate_free_compressor.argtypes = [ctypes.c_void_p]
        for name in ("zlib", "deflate"):
            function = getattr(lib, "libdeflate_%s_compress" % name)
            function.restype = ctypes.c_size_t
            function.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
            bound = getattr(lib, "libdeflate_%s_compress_bound" % name)
            bound.restype = ctypes.c_size_t
            bound.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
        for raw, name in ((0, "zlib"), (1, "deflate")):
            function = getattr(lib, "libdeflate_%s_compress" % name)
            bound = getattr(lib, "libdeflate_%s_compress_bound" % name)
            for index, data in enumerate(inputs):
                for level in LEVELS:
                    stream = compressed(lib, function, bound, level, data)
                    streams.write(
                        struct.pack("<IBBBBQ", index, level, writer_release(release, level), raw, 0, len(stream)))
                    streams.write(stream)
print("  vectors: %d inputs, %d libraries, a zlib and a raw stream at each level" % (len(inputs), len(libraries)))
