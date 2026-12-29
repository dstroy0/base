# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# snappy_vectors.py: the streams that the Snappy in pyarrow writes, for snappy_check to match byte for byte.
#
#     python -I snappy_vectors.py <folder> <a text file>
#
# The script writes each input to <folder>/in_<n> and every stream to <folder>/streams.bin. A record there holds the
# input's index in 4 bytes, then the stream's bytes in 8, then the stream. Every number is least byte first.
#
# The expected streams come from the Snappy that pyarrow links, outside this tree. Parquet files that pyarrow writes
# hold its streams, and so these are the streams that the Parquet bridge must write again.
import os
import random
import struct
import sys

import pyarrow

folder, text_path = sys.argv[1], sys.argv[2]
os.makedirs(folder, exist_ok=True)
rng = random.Random(1996)
text = open(text_path, "rb").read()
smooth = b"".join(struct.pack("<H", 1000 + ((x * 7) % 97) * 3 + rng.getrandbits(3)) for x in range(40000))
inputs = [
    b"",
    b"a",
    bytes(14),
    bytes(15),
    bytes(range(16)),
    bytes(range(17)),
    bytes(31),
    bytes(32),
    bytes(100000),
    bytes(rng.getrandbits(8) for _ in range(5000)),
    bytes(rng.getrandbits(8) for _ in range(200000)),
    text,
    # each side of a fragment of 65536 bytes, and of the tables of 256 and of 2^14 slots
    (text * 8)[:65535],
    (text * 8)[:65536],
    (text * 8)[:65537],
    (text * 8)[:255],
    (text * 8)[:256],
    (text * 8)[:257],
    (text * 8)[:16383],
    (text * 8)[:16385],
    (text * 8)[:32769],
    smooth,
    smooth[1::2] + smooth[0::2],
    bytes(rng.getrandbits(8) for _ in range(40000)) * 3,
    b"".join(bytes([rng.choice(b"ab")]) * (1 + rng.getrandbits(8)) for _ in range(1500)),
    b"".join(struct.pack("<q", rng.randrange(-5, 5)) for _ in range(20000)),
    b"".join(struct.pack("<d", rng.random()) for _ in range(9000)),
]

with open(os.path.join(folder, "streams.bin"), "wb") as streams:
    for index, data in enumerate(inputs):
        with open(os.path.join(folder, "in_%d" % index), "wb") as f:
            f.write(data)
        stream = pyarrow.compress(data, "snappy", asbytes=True)
        streams.write(struct.pack("<IQ", index, len(stream)) + stream)
print("  %d inputs from the Snappy of pyarrow %s" % (len(inputs), pyarrow.__version__))
