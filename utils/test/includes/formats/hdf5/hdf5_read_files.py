# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# hdf5_read_files.py: HDF5 files that libhdf5 itself writes, and the samples of each, for hdf5_read_check.
#
#     python3 -I hdf5_read_files.py <folder>
#
# Each case is <folder>/<name>.h5 and <folder>/<name>.raw. The raw file holds the samples in C order, each low byte
# first. A line of cases.txt gives the name, the member that the read asks for or "-", and what must come of it:
#
#   - `bridge`  the samples, and the file back from them byte for byte
#   - `read`    the samples, and no way back
#   - `refuse`  an error of the describe or of the read
#
# The line of a case whose small file the check also damages ends in `damage`. The files hold each layout and each
# index of chunks that libhdf5 writes, under the earliest format and under the latest. They come from the libhdf5 that
# h5py links, and the filters from hdf5plugin, both outside this tree.
import os
import sys

import h5py
import hdf5plugin
import numpy as np

folder = sys.argv[1]
os.makedirs(folder, exist_ok=True)
rng = np.random.default_rng(3141)
lines = []


def field(dtype, shape):
    # a smooth field with a little noise, and the type's extremes in its first places
    grid = np.indices(shape).sum(axis=0)
    smooth = 60 * np.sin(grid / 9.0) + 2 * grid + rng.integers(0, 4, size=shape)
    kind = np.dtype(dtype)
    if kind.kind == "f":
        data = (smooth / 7.0).astype(kind)
        data.flat[:3] = (np.finfo(kind).max, -0.0, np.inf)
        return data
    info = np.iinfo(kind)
    data = np.clip(smooth + (info.min + info.max) // 2, info.min, info.max).astype(kind)
    data.flat[:2] = (info.min, info.max)
    return data


def kept(name, member, samples, outcome, damage=False):
    np.ascontiguousarray(samples).astype(samples.dtype.newbyteorder("<")).tofile(os.path.join(folder, name + ".raw"))
    lines.append(" ".join([name, member, outcome] + (["damage"] if damage else [])))


def case(name, data, outcome="bridge", libver="earliest", damage=False, **options):
    with h5py.File(os.path.join(folder, name + ".h5"), "w", libver=libver) as file:
        file.create_dataset("data", data=data, **options)
    kept(name, "-", data, outcome, damage)


FORMATS = (("old", "earliest"), ("new", "latest"))
small = (9, 14)
for form, libver in FORMATS:
    # every element type, contiguous, in both byte orders
    for dtype in ("u1", "i1", "<u2", ">u2", "<i2", ">i2", "<u4", ">u4", "<i4", "<u8", ">i8", "<f2", ">f2", "<f4", ">f4", "<f8", ">f8"):
        kind = dtype.replace("<", "le_").replace(">", "be_")
        case("%s_flat_%s" % (form, kind), field(dtype, small), libver=libver, damage=dtype == "<u2")
    # the filters, alone and in a row, on whole chunks and on chunks past the edge
    filters = {
        "plain": {}, "gzip1": {"compression": "gzip", "compression_opts": 1}, "gzip6": {"compression": "gzip", "compression_opts": 6},
        "gzip9": {"compression": "gzip", "compression_opts": 9}, "shuffle": {"shuffle": True}, "fletcher": {"fletcher32": True},
        "shuffle_gzip": {"shuffle": True, "compression": "gzip", "compression_opts": 4},
        "shuffle_gzip_fletcher": {"shuffle": True, "compression": "gzip", "compression_opts": 4, "fletcher32": True},
        "lz4": dict(hdf5plugin.LZ4()), "lz4_blocks": dict(hdf5plugin.LZ4(nbytes=64)), "shuffle_lz4": dict(hdf5plugin.LZ4(), shuffle=True),
        "zstd": dict(hdf5plugin.Zstd(clevel=3)), "zstd_default": dict(hdf5plugin.Zstd()),
        "blosc_lz4": dict(hdf5plugin.Blosc(cname="lz4", clevel=5, shuffle=hdf5plugin.Blosc.SHUFFLE)),
        "blosc_zstd": dict(hdf5plugin.Blosc(cname="zstd", clevel=3, shuffle=hdf5plugin.Blosc.NOSHUFFLE)),
        "blosc_lz": dict(hdf5plugin.Blosc(cname="blosclz", clevel=5, shuffle=hdf5plugin.Blosc.BITSHUFFLE)),
    }
    for name, options in filters.items():
        for dtype in ("<u2", ">f4"):
            shape = (21, 34)
            kind = dtype.replace("<", "le_").replace(">", "be_")
            case("%s_%s_%s" % (form, name, kind), field(dtype, shape), libver=libver, chunks=(8, 16),
                 damage=(name in ("plain", "shuffle_gzip_fletcher")) and (dtype == "<u2"), **options)
    # The ranks from 2 to 8, and a rank that the reader does not take. It looks for no dataset of one axis on its own
    for rank in range(2, 9):
        case("%s_rank%d" % (form, rank), field("<u2", (3,) * rank if rank > 4 else (5, 4, 3, 6)[:rank]), libver=libver,
             chunks=(2,) * rank, compression="gzip")
    case("%s_rank9" % form, field("u1", (2,) * 9), "refuse", libver=libver)
    case("%s_rank1" % form, field("<u2", (40,)), "refuse", libver=libver)

# the indexes of chunks of the latest format
grown = field("<u2", (40, 24))
for name, maxshape, options in (
        ("single", None, {"chunks": (40, 24)}), ("single_gzip", None, {"chunks": (40, 24), "compression": "gzip"}),
        ("fixed", None, {"chunks": (8, 8)}), ("fixed_gzip", None, {"chunks": (8, 8), "compression": "gzip"}),
        ("fixed_pages", None, {"chunks": (1, 1)}),
        ("extensible", (None, 24), {"chunks": (4, 8)}), ("extensible_gzip", (None, 24), {"chunks": (4, 8), "compression": "gzip"}),
        ("extensible_columns", (40, None), {"chunks": (4, 8)}), ("extensible_many", (None, 24), {"chunks": (1, 1)}),
        ("tree2", (None, None), {"chunks": (4, 8)}), ("tree2_gzip", (None, None), {"chunks": (4, 8), "compression": "gzip"}),
        ("tree2_many", (None, None), {"chunks": (1, 1)})):
    case("index_" + name, grown, libver="latest", maxshape=maxshape, damage=name in ("fixed", "extensible_gzip", "tree2"), **options)
case("tree1_many", field("<u2", (60, 50)), chunks=(1, 2))


def low(name, data, outcome, prepared, damage=False, written=True, libver="latest"):
    # a dataset whose creation properties h5py names only in its low interface
    with h5py.File(os.path.join(folder, name + ".h5"), "w", libver=libver) as file:
        properties = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
        prepared(properties)
        made = h5py.h5d.create(file.id, b"data", h5py.h5t.py_create(data.dtype, logical=True), h5py.h5s.create_simple(data.shape), properties)
        if written:
            made.write(h5py.h5s.ALL, h5py.h5s.ALL, np.ascontiguousarray(data))
    kept(name, "-", data, outcome, damage)


def compact(properties):
    properties.set_layout(h5py.h5d.COMPACT)


def implicit(properties):
    properties.set_chunk((3, 7))
    properties.set_alloc_time(h5py.h5d.ALLOC_TIME_EARLY)


def filled(properties):
    properties.set_chunk((4, 5))
    properties.set_fill_value(np.array(513, dtype="<u2"))


def filled_flat(properties):
    properties.set_fill_value(np.array(513, dtype="<u2"))


for form, libver in FORMATS:
    low(form + "_compact", field("<u2", small), "bridge", compact, damage=True, libver=libver)
    low(form + "_compact_be", field(">u4", small), "bridge", compact, libver=libver)
    low(form + "_filled", np.full(small, 513, dtype="<u2"), "read", filled, written=False, libver=libver)
    low(form + "_filled_flat", np.full(small, 513, dtype="<u2"), "read", filled_flat, written=False, libver=libver)
low("index_implicit", field("<u2", small), "bridge", implicit, damage=True)

# a dataset with some of its chunks alone
part = np.full((24, 20), 7, dtype="<u2")
part[4:9, 3:12] = field("<u2", (5, 9))
for form, libver in FORMATS:
    with h5py.File(os.path.join(folder, form + "_part.h5"), "w", libver=libver) as file:
        made = file.create_dataset("data", shape=part.shape, dtype="<u2", chunks=(4, 5), fillvalue=7)
        made[4:9, 3:12] = part[4:9, 3:12]
    kept(form + "_part", "-", part, "bridge")

# groups, links and attributes: a member by its path, and more links than one node holds
for form, libver in FORMATS:
    first, second = field("<u2", (6, 5)), field("<f4", (4, 7))
    with h5py.File(os.path.join(folder, form + "_groups.h5"), "w", libver=libver) as file:
        file.create_dataset("a/b/first", data=first)
        file.create_dataset("a/second", data=second)
        file["line"] = np.arange(5, dtype="<u8")
        file["a"].attrs["note"] = "a group with a note"
    for member, samples in (("a/b/first", first), ("/a/second", second), ("line", np.arange(5, dtype="<u8"))):
        label = "%s_groups_%s" % (form, member.split("/")[-1])
        os.link(os.path.join(folder, form + "_groups.h5"), os.path.join(folder, label + ".h5"))
        kept(label, member, samples, "bridge")
    for label, member in (("two", "-"), ("missing", "a/none"), ("group", "a")):
        os.link(os.path.join(folder, form + "_groups.h5"), os.path.join(folder, "%s_groups_%s.h5" % (form, label)))
        kept("%s_groups_%s" % (form, label), member, first, "refuse")
    many = field("<u2", (5, 5))
    with h5py.File(os.path.join(folder, form + "_links.h5"), "w", libver=libver) as file:
        for at in range(300):
            file.create_group("group_%03d" % at)
        made = file.create_dataset("group_150/data", data=many)
        for at in range(40):
            made.attrs["note_%02d" % at] = "x" * 60
    kept(form + "_links", "group_150/data", many, "bridge")

# what the reader does not take
with h5py.File(os.path.join(folder, "scalar.h5"), "w") as file:
    file["data"] = 5
kept("scalar", "data", np.zeros((1, 1), "u1"), "refuse")
with h5py.File(os.path.join(folder, "text.h5"), "w") as file:
    file["data"] = np.array([[b"ab", b"cd"], [b"ef", b"gh"]])
kept("text", "-", np.zeros((1, 1), "u1"), "refuse")
with h5py.File(os.path.join(folder, "record.h5"), "w") as file:
    file["data"] = np.zeros((2, 2), dtype=[("x", "<u2"), ("y", "<f4")])
kept("record", "-", np.zeros((1, 1), "u1"), "refuse")
with h5py.File(os.path.join(folder, "lzf.h5"), "w") as file:
    file.create_dataset("data", data=field("<u2", (20, 20)), compression="lzf", chunks=(10, 10))
kept("lzf", "-", np.zeros((1, 1), "u1"), "refuse")
with h5py.File(os.path.join(folder, "empty.h5"), "w"):
    pass
kept("empty", "-", np.zeros((1, 1), "u1"), "refuse")
with open(os.path.join(folder, "other.h5"), "wb") as other:
    other.write(b"no HDF5 file at all" * 100)
kept("other", "-", np.zeros((1, 1), "u1"), "refuse")
# a user block before the superblock
block = field("<u2", small)
with h5py.File(os.path.join(folder, "user_block.h5"), "w", userblock_size=512) as file:
    file["data"] = block
kept("user_block", "-", block, "bridge")

with open(os.path.join(folder, "cases.txt"), "w", encoding="ascii", newline="\n") as out:
    out.write("\n".join(lines) + "\n")
