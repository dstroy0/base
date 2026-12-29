# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# parquet_shard_files.py: the parquet files that pyarrow writes, for parquet_shard_check to write again byte for byte.
#
#     python -I parquet_shard_files.py <folder>
#
# Each file goes to <folder>/<name>.parquet. A name that ends in _refused names a file whose pages no codec here
# writes again, and the check must find no construction set for it. Every other file must come back byte for byte.
import os
import random
import sys

import pyarrow
import pyarrow.parquet as parquet

folder = sys.argv[1]
os.makedirs(folder, exist_ok=True)
rng = random.Random(1996)
rows = 5000


def nullable(values, share):
    return [None if rng.random() < share else value for value in values]


words = ["alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta"]
base = pyarrow.table(
    {
        "count": pyarrow.array(nullable([rng.randrange(-50, 50) for _ in range(rows)], 0.1), pyarrow.int64()),
        "level": pyarrow.array([rng.randrange(0, 7) for _ in range(rows)], pyarrow.int32()),
        "mass": pyarrow.array(nullable([1000.0 + rng.random() for _ in range(rows)], 0.05), pyarrow.float64()),
        "weight": pyarrow.array([rng.random() for _ in range(rows)], pyarrow.float32()),
        "word": pyarrow.array(nullable([rng.choice(words) for _ in range(rows)], 0.2), pyarrow.string()),
        "note": pyarrow.array(["n%d-%d" % (row, rng.randrange(1000)) for row in range(rows)], pyarrow.string()),
    }
)
required = pyarrow.table(
    {
        "id": pyarrow.array(range(rows), pyarrow.int64()),
        "code": pyarrow.array([rng.randrange(0, 3) for _ in range(rows)], pyarrow.int32()),
    },
    schema=pyarrow.schema([pyarrow.field("id", pyarrow.int64(), False), pyarrow.field("code", pyarrow.int32(), False)]),
)
lists = pyarrow.table(
    {
        "peaks": pyarrow.array(
            nullable([[rng.randrange(0, 9) for _ in range(rng.randrange(0, 6))] for _ in range(rows)], 0.1),
            pyarrow.list_(pyarrow.int64()),
        ),
        "tags": pyarrow.array(
            [[rng.choice(words) for _ in range(rng.randrange(0, 4))] for _ in range(rows)], pyarrow.list_(pyarrow.string())
        ),
    }
)
large = pyarrow.table(
    {
        "intensity": pyarrow.array([rng.random() * 1e6 for _ in range(300000)], pyarrow.float64()),
        "scan": pyarrow.array([index // 7 for index in range(300000)], pyarrow.int64()),
    }
)
# a dictionary in the order of its categories, with a category that no row holds
categories = pyarrow.DictionaryArray.from_arrays(
    pyarrow.array([rng.randrange(1, 4) for _ in range(rows)], pyarrow.int32()),
    pyarrow.array(["unused", "omega", "alpha", "mu"]),
)
categorical = pyarrow.table({"kind": categories})
nulls = pyarrow.table({"empty": pyarrow.array([None] * 300, pyarrow.int64()), "full": pyarrow.array(range(300))})

files = [
    ("snappy", base, {}),
    ("plain", base, {"compression": "none"}),
    ("no_dictionary", base, {"use_dictionary": False}),
    ("v2", base, {"data_page_version": "2.0"}),
    ("v2_plain", base, {"data_page_version": "2.0", "compression": "none"}),
    ("row_groups", base, {"row_group_size": 1700, "data_page_size": 2048}),
    ("fallback", base, {"dictionary_pagesize_limit": 2048}),
    ("required", required, {}),
    ("lists", lists, {}),
    ("large", large, {}),
    ("categorical", categorical, {}),
    ("nulls", nulls, {}),
    ("page_index", base, {"write_page_index": True}),
    # The zstd of pyarrow is libzstd 1.5.7, at level 1 where none is named, a fast search, and at level 3 a
    # double-fast search
    ("zstd_level3", base, {"compression": "zstd", "compression_level": 3}),
    ("zstd", base, {"compression": "zstd"}),
    ("zstd_large", large, {"compression": "zstd"}),
    ("zstd_negative", base, {"compression": "zstd", "compression_level": -3}),
    # no codec here writes Brotli
    ("brotli_refused", base, {"compression": "brotli"}),
]
for name, table, options in files:
    parquet.write_table(table, os.path.join(folder, name + ".parquet"), **options)
print("  %d files from pyarrow %s" % (len(files), pyarrow.__version__))
