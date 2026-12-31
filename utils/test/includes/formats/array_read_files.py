# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
"""array_read_files.py: the NPY, NIfTI and NRRD files of array_read_check, and the elements that each holds.

    python array_read_files.py <folder>

numpy, nibabel and pynrrd write the files, and each comes from outside this tree. The elements go into <file>.raw in C
order, the low byte first. cases.txt holds a line of eight words for each case:

    <file> <npy | nifti | nrrd> <member or -> <read | unread | refused> <u | i | f> <bytes of an element> <axes> <sizes>

The axes are a letter for each axis, or "." for an axis with no letter. A file that no writer makes, such as one with a
broken header, comes from the bytes of a good one.
"""
import gzip
import io
import os
import sys
import zipfile

import nibabel
import nrrd
import numpy as np

folder = sys.argv[1]
draw = np.random.default_rng(20260101)
cases = []


def drawn(kind, shape):
    """Elements of the type `kind` that fill every byte, with no NaN among the floats."""
    kind = np.dtype(kind)
    if kind.kind == "f":
        return (draw.standard_normal(shape) * 1000).astype(kind)
    if kind.kind == "b":
        return draw.integers(0, 2, shape).astype(kind)
    return np.frombuffer(draw.bytes(int(np.prod(shape)) * kind.itemsize), kind).reshape(shape)


def put(name, data):
    path = os.path.join(folder, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as out:
        out.write(data)


def reads(name, reader, array, axes, member="-"):
    """A case whose read gives `array`, whose first axis is the slowest."""
    array = np.asarray(array)
    low = array.astype(array.dtype.newbyteorder("<"))
    put(name + ("" if member == "-" else "." + member) + ".raw", low.tobytes("C"))
    letter = {"b": "u", "u": "u", "i": "i", "f": "f"}[array.dtype.kind]
    cases.append((name, reader, member, "read", letter, array.dtype.itemsize, axes, ",".join(map(str, array.shape))))


def refused(name, reader, data=None, member="-"):
    if data is not None:
        put(name, data)
    cases.append((name, reader, member, "refused", "u", 1, ".", "1"))


# ---- npy ----

def npy(array, version=None):
    out = io.BytesIO()
    np.lib.format.write_array(out, array, version=version, allow_pickle=False)
    return out.getvalue()


def npy_headed(text, data=b"\0" * 64, version=1):
    """An NPY file whose dictionary is `text` as it stands."""
    text = text.encode("latin1")
    return b"\x93NUMPY" + bytes([version, 0]) + len(text).to_bytes(2 if version == 1 else 4, "little") + text + data


for kind in ("u1", "i1", "b1", "<u2", ">u2", "<i2", ">i2", "<u4", ">u4", "<i4", ">i4", "<u8", ">u8", "<i8", ">i8", "<f2", ">f2",
             "<f4", ">f4", "<f8", ">f8"):
    one = drawn(kind, (3, 4, 5))
    name = "npy_%s_%s" % ("big" if kind[0] == ">" else "low", np.dtype(kind).name)
    put(name + ".npy", npy(one))
    reads(name + ".npy", "npy", one, "...")
for shape in ((7,), (3, 4), (2, 3, 4, 5), (2, 1, 2, 1, 2, 1, 2, 2), (0, 3), (3, 0)):
    one = drawn("<i4", shape)
    for order in "CF":
        name = "npy_%s_%s.npy" % ("x".join(map(str, shape)), order)
        put(name, npy(np.array(one, order=order)))
        reads(name, "npy", one, "." * len(shape))
fortran = np.array(drawn(">f8", (6, 5, 4)), order="F")
put("npy_fortran_big.npy", npy(fortran))
reads("npy_fortran_big.npy", "npy", fortran, "...")
for version in ((2, 0), (3, 0)):
    one = drawn("<u2", (4, 6))
    put("npy_version%d.npy" % version[0], npy(one, version))
    reads("npy_version%d.npy" % version[0], "npy", one, "..")
one = drawn("<u2", (2, 3))
# the forms of a dictionary that Python also writes or wrote: other quotes, the L of a long, tabs and an open end
for name, text in (("quotes", '{"descr": "<u2", "fortran_order": False, "shape": (2, 3)}'),
                   ("long", "{'descr': '<u2', 'fortran_order': False, 'shape': (2L, 3L), }"),
                   ("spaces", " {\t'shape' : ( 2 , 3 , ) ,\r\n 'fortran_order' : False , 'descr' : '<u2' } \n")):
    put("npy_%s.npy" % name, npy_headed(text, one.tobytes()))
    reads("npy_%s.npy" % name, "npy", one, "..")
GOOD = "{'descr': '<u2', 'fortran_order': False, 'shape': (2, 3), }"
for name, text in (("complex", GOOD.replace("<u2", "<c8")), ("text", GOOD.replace("<u2", "|S4")), ("wide", GOOD.replace("<u2", "<f16")),
                   ("size9", GOOD.replace("<u2", "<u9")), ("size3", GOOD.replace("<u2", "<u3")), ("order", GOOD.replace("<u2", "|u2")),
                   ("float1", GOOD.replace("<u2", "|f1")), ("bool2", GOOD.replace("<u2", "<b2")),
                   ("fields", GOOD.replace("'<u2'", "[('a', '<u2')]")), ("scalar", GOOD.replace("(2, 3)", "()")),
                   ("ranks", GOOD.replace("(2, 3)", "(1, 1, 1, 1, 1, 1, 1, 1, 1)")), ("vast", GOOD.replace("(2, 3)", "(99999999999999999999,)")),
                   ("product", GOOD.replace("(2, 3)", "(4611686018427387904, 4)")), ("beyond", GOOD.replace("(2, 3)", "(2000, 3000)")),
                   ("negative", GOOD.replace("(2, 3)", "(-2, 3)")), ("nocomma", GOOD.replace("(2, 3)", "(2 3)")),
                   ("openshape", GOOD.replace("(2, 3), }", "(2, 3")), ("noshape", GOOD.replace("(2, 3)", "6")),
                   ("truth", GOOD.replace("False", "Maybe")), ("unknown", GOOD.replace("'shape'", "'other'")),
                   ("twice", GOOD.replace("'shape'", "'descr'")), ("missing", "{'descr': '<u2', 'shape': (2, 3)}"),
                   ("tail", GOOD + " x"), ("nobrace", GOOD[1:]), ("open", GOOD[:-1]), ("colon", GOOD.replace("'descr':", "'descr'")),
                   ("escape", GOOD.replace("'descr'", "'de\\\\scr'")), ("bare", GOOD.replace("'descr'", "descr")),
                   ("endquote", "{'descr"), ("between", GOOD.replace("'<u2',", "'<u2';")), ("empty", "")):
    refused("npy_bad_%s.npy" % name, "npy", npy_headed(text))
whole = npy(one)
refused("npy_bad_version.npy", "npy", whole[:6] + b"\4\0" + whole[8:])
refused("npy_bad_minor.npy", "npy", whole[:6] + b"\1\1" + whole[8:])
refused("npy_bad_short.npy", "npy", whole[:9])
refused("npy_bad_short2.npy", "npy", npy(one, (2, 0))[:11])
refused("npy_bad_header.npy", "npy", whole[:40])
refused("npy_bad_data.npy", "npy", whole[:-1])
refused("npy_bad_tiny.npy", "npy", whole[:3])
refused("npy_bad_magic.npy", "npy", b"XXXX" + whole[4:])
refused("npy_quotes.npy", "npy", None, "a")
refused("npy_not_there.npy", "npy")

first = drawn("<f4", (5, 6))
second = drawn(">i2", (3, 7))
np.savez(os.path.join(folder, "npz_one.npz"), alone=first)
reads("npz_one.npz", "npy", first, "..")
reads("npz_one.npz", "npy", first, "..", "alone")
np.savez(os.path.join(folder, "npz_two.npz"), a=first, b=second)
reads("npz_two.npz", "npy", second, "..", "b")
reads("npz_two.npz", "npy", first, "..", "a.npy")
refused("npz_two.npz", "npy")
refused("npz_two.npz", "npy", None, "c")
np.savez_compressed(os.path.join(folder, "npz_packed.npz"), a=first, b=np.array(second, order="F"))
reads("npz_packed.npz", "npy", first, "..", "a")
reads("npz_packed.npz", "npy", second, "..", "b")
with zipfile.ZipFile(os.path.join(folder, "npz_mixed.npz"), "w") as out:
    out.writestr("sub/", b"")
    out.writestr("sub/a.npy", npy(first))
    out.writestr("notes.txt", b"no array")
reads("npz_mixed.npz", "npy", first, "..", "sub/a")
refused("npz_mixed.npz", "npy")
refused("npz_mixed.npz", "npy", None, "notes.txt")
with zipfile.ZipFile(os.path.join(folder, "npz_bzip2.npz"), "w", zipfile.ZIP_BZIP2) as out:
    out.writestr("a.npy", npy(first))
refused("npz_bzip2.npz", "npy")
with zipfile.ZipFile(os.path.join(folder, "npz_empty.npz"), "w"):
    pass
refused("npz_empty.npz", "npy")

# ---- NIfTI ----

FORMS = {"one": (nibabel.Nifti1Header, nibabel.Nifti1Image, nibabel.Nifti1Pair),
         "two": (nibabel.Nifti2Header, nibabel.Nifti2Image, nibabel.Nifti2Pair)}
AXES = {1: "x", 2: "yx", 3: "zyx", 4: "tzyx", 5: ".tzyx", 7: "...tzyx"}


def nifti(array, form="one", order="<", pair=False, slope=None):
    """The bytes of a NIfTI file of `array`, whose first axis is x: one file, or a header and an image."""
    header = FORMS[form][0](endianness=order)
    header.set_data_dtype(array.dtype.newbyteorder(order))
    image = FORMS[form][2 if pair else 1](array, np.eye(4), header)
    image.header.set_slope_inter(*(slope if slope else (1, 0)))
    parts = {key: nibabel.FileHolder(fileobj=io.BytesIO()) for key in image.file_map}
    image.to_file_map(parts)
    return [parts[key].fileobj.getvalue() for key in (("header", "image") if pair else ("image",))]


def nifti_reads(name, array):
    reads(name, "nifti", np.asarray(array).transpose(), AXES[array.ndim])


for form in FORMS:
    for order in "<>":
        for kind in ("u1", "i1", "u2", "i2", "u4", "i4", "u8", "i8", "f4", "f8"):
            one = drawn(kind, (4, 3, 2))
            name = "nifti_%s_%s_%s.nii" % (form, "low" if order == "<" else "big", kind)
            put(name, nifti(one, form, order)[0])
            nifti_reads(name, one)
    for shape in ((6,), (5, 4), (3, 2, 2, 3), (2, 3, 2, 1, 2), (2, 1, 2, 1, 2, 1, 2)):
        one = drawn("i2", shape)
        name = "nifti_%s_%d.nii" % (form, len(shape))
        put(name, nifti(one, form)[0])
        nifti_reads(name, one)
    one = drawn("i2", (5, 4, 3))
    single = nifti(one, form)[0]
    put("nifti_%s_packed.nii.gz" % form, gzip.compress(single, 6, mtime=0))
    nifti_reads("nifti_%s_packed.nii.gz" % form, one)
    # the stored values of a scaled image are what the file holds, and the read gives those
    scaled = bytearray(single)
    if form == "one":
        scaled[112:116] = np.array([2.5], "<f4").tobytes()
    else:
        scaled[176:184] = np.array([2.5], "<f8").tobytes()
    put("nifti_%s_scaled.nii" % form, bytes(scaled))
    nifti_reads("nifti_%s_scaled.nii" % form, one)
    header, image = nifti(one, form, pair=True)
    for stem, head_end, image_end in (("pair", ".hdr", ".img"), ("PAIR", ".HDR", ".IMG"), ("pairgz", ".hdr.gz", ".img.gz"),
                                      ("pairhalf", ".hdr", ".img.gz")):
        for end, data in ((head_end, header), (image_end, image)):
            put("nifti_%s_%s%s" % (form, stem, end), gzip.compress(data, 6, mtime=0) if end.endswith("gz") else data)
            nifti_reads("nifti_%s_%s%s" % (form, stem, end), one)
    refused("nifti_%s_alone.hdr" % form, "nifti", header)
    refused("nifti_%s_nohead.img" % form, "nifti", image)
    put("nifti_%s_cut.img" % form, image[:-1])
    refused("nifti_%s_cut.hdr" % form, "nifti", header)
    # a header of one file beside an image names no pair
    put("nifti_%s_odd.hdr" % form, single)
    refused("nifti_%s_odd.img" % form, "nifti", image)
    wide = form == "two"
    rank_at, type_at, bits_at, place_at = (16, 12, 14, 168) if wide else (40, 70, 72, 108)
    step = 8 if wide else 2

    def changed(at, data):
        return single[:at] + data + single[at + len(data):]

    for name, data in (("rank0", changed(rank_at, bytes(step))), ("rank8", changed(rank_at, (8).to_bytes(step, "little"))),
                       ("size0", changed(rank_at + step, bytes(step))), ("sizeless", changed(rank_at + step, b"\xff" * step)),
                       ("vast", changed(rank_at + step, (b"\xff" * (step - 1) + b"\x7f") * 3)),
                       ("complex", changed(type_at, (32).to_bytes(2, "little"))), ("bits", changed(bits_at, (8).to_bytes(2, "little"))),
                       ("magic", changed(4 if wide else 344, b"no")), ("place", changed(place_at, bytes(8 if wide else 4))),
                       ("far", changed(place_at, (1 << 40).to_bytes(8, "little") if wide else np.array([1e9], "<f4").tobytes())),
                       ("signed", changed(place_at, b"\xff" * 8 if wide else np.array([-352], "<f4").tobytes())),
                       ("header", single[:347]), ("half", single[:400] if wide else single[:200]), ("tiny", b"\x5c"), ("data", single[:-1]),
                       ("length", changed(0, b"\1\2\3\4"))):
        refused("nifti_bad_%s_%s.nii" % (form, name), "nifti", data)
refused("nifti_bad_part.nii", "nifti", single[:0] + nifti(one)[0][:108] + np.array([352.5], "<f4").tobytes() + nifti(one)[0][112:])
packed = gzip.compress(nifti(one)[0], 6, mtime=0)
refused("nifti_bad_gzip.nii.gz", "nifti", packed[:40] + b"\xff\xff\xff\xff" + packed[44:])
refused("nifti_bad_trailer.nii.gz", "nifti", packed[:-4] + bytes(4))
refused("nifti_bad_stub.nii.gz", "nifti", packed[:12])
refused("nifti_one_3.nii", "nifti")
refused("nifti_one_2.nii", "nifti", None, "a")

# ---- NRRD ----

TYPES = {"u1": "uint8", "i1": "int8", "u2": "uint16", "i2": "int16", "u4": "uint32", "i4": "int32", "u8": "uint64", "i8": "int64",
         "f4": "float", "f8": "double"}


def nrrd_reads(name, array, axes):
    reads(name, "nrrd", np.asarray(array).transpose(), axes)


def nrrd_written(name, array, axes, header=None, **options):
    nrrd.write(os.path.join(folder, name), array, header or {}, **options)
    nrrd_reads(name, array, axes)


def nrrd_text(lines, data=b"", end="\n"):
    return end.join(["NRRD0005"] + lines + ["", ""]).encode("ascii") + data


for kind in TYPES:
    for order, word in (("<", "little"), (">", "big")):
        one = drawn(order + kind, (4, 3, 2))
        nrrd_written("nrrd_%s_%s.nrrd" % (word, kind), one, "...", {"encoding": "raw", "endian": word})
one = drawn("<i2", (5, 4, 3))
RAS = {"space": "right-anterior-superior", "space directions": np.eye(3), "space origin": np.zeros(3)}
nrrd_written("nrrd_gzip.nrrd", one, "...", {"encoding": "gzip"})
nrrd_written("nrrd_space.nrrd", one, "zyx", dict(RAS, encoding="raw"))
nrrd_written("nrrd_kinds.nrrd", one, "zyx", dict(RAS, encoding="raw", kinds=["domain", "domain", "domain"]))
nrrd_written("nrrd_time.nrrd", one, "tyx", {"encoding": "raw", "kinds": ["space", "space", "time"]})
nrrd_written("nrrd_vector.nrrd", one, "yx.", {"encoding": "raw", "kinds": ["vector", "space", "space"]})
nrrd_written("nrrd_detached.nhdr", one, "...", {"encoding": "raw"})
nrrd_written("nrrd_detached_gzip.nhdr", one, "...", {"encoding": "gzip"})
nrrd_written("nrrd_own_key.nrrd", one, "...", {"encoding": "raw", "patient": "none"})
SIZED = ["type: int16", "dimension: 3", "sizes: 5 4 3", "endian: little"]
RAW = SIZED + ["encoding: raw"]
low = one.tobytes("F")
# each name of a type in the definition of the format
for word, kind in (("signed char", "i1"), ("int8_t", "i1"), ("uchar", "u1"), ("unsigned char", "u1"), ("uint8_t", "u1"), ("short", "i2"),
                   ("short int", "i2"), ("signed short", "i2"), ("signed short int", "i2"), ("int16_t", "i2"), ("ushort", "u2"),
                   ("unsigned short", "u2"), ("unsigned short int", "u2"), ("uint16_t", "u2"), ("int", "i4"), ("signed int", "i4"),
                   ("int32_t", "i4"), ("uint", "u4"), ("unsigned int", "u4"), ("uint32_t", "u4"), ("longlong", "i8"), ("long long", "i8"),
                   ("long long int", "i8"), ("signed long long", "i8"), ("signed long long int", "i8"), ("int64_t", "i8"),
                   ("ulonglong", "u8"), ("unsigned long long", "u8"), ("unsigned long long int", "u8"), ("uint64_t", "u8")):
    some = drawn("<" + kind, (3, 2))
    name = "nrrd_type_%s.nrrd" % word.replace(" ", "_")
    put(name, nrrd_text(["type: " + word, "dimension: 2", "sizes: 3 2", "endian: little", "encoding: raw"], some.tobytes("F")))
    nrrd_reads(name, some, "..")
# each space in the definition of the format. A space with a time gives its axes no letter
for word, letters in (("RAS", "zyx"), ("left-anterior-superior", "zyx"), ("LAS", "zyx"), ("left-posterior-superior", "zyx"), ("LPS", "zyx"),
                      ("scanner-xyz", "zyx"), ("3D-right-handed", "zyx"), ("3D-left-handed", "zyx"), ("right-anterior-superior-time", "..."),
                      ("RAST", "..."), ("left-anterior-superior-time", "..."), ("LAST", "..."), ("left-posterior-superior-time", "..."),
                      ("LPST", "..."), ("scanner-xyz-time", "..."), ("3D-right-handed-time", "..."), ("3D-left-handed-time", "...")):
    name = "nrrd_space_%s.nrrd" % word
    put(name, nrrd_text(RAW + ["space: " + word, "space directions: (1,0,0) (0,1,0) (0,0,1)"], low))
    nrrd_reads(name, one, letters)
some_axes = ["space dimension: 2", "space directions: none (1,0) (0,1)"]
for name, data, axes in (
        ("crlf", nrrd_text(RAW, low, "\r\n"), "..."), ("comment", nrrd_text(["# a comment"] + RAW, low), "..."),
        ("lineskip", nrrd_text(RAW + ["line skip: 2"], b"one\ntwo\n" + low), "..."),
        ("byteskip", nrrd_text(RAW + ["byte skip: 7"], b"1234567" + low), "..."),
        ("bothskip", nrrd_text(RAW + ["lineskip: 1", "byteskip: 3"], b"one\n123" + low), "..."),
        ("endskip", nrrd_text(RAW + ["byte skip: -1"], b"any bytes" + low), "..."),
        ("longskip", nrrd_text(RAW + ["line skip: 1"], b"x" * 9000 + b"\n" + low), "..."),
        ("gzipskip", nrrd_text(SIZED + ["encoding: gz", "byte skip: 5"], gzip.compress(b"12345" + low, 9, mtime=0)), "..."),
        ("fields", nrrd_text(RAW + ["content: a", "number: 60", "spacings: 1 1 1", "thicknesses: 1 1 1", "axis mins: 0 0 0", "axis maxs: 1 1 1",
                                    "centers: cell cell cell", "labels: \"a\" \"b\" \"c\"", "units: \"m\" \"m\" \"m\"", "old min: 0",
                                    "old max: 1", "min: 0", "max: 1", "block size: 1", "sample units: m"], low), "..."),
        ("dimension", nrrd_text(RAW + some_axes, low), "yx."), ("key", nrrd_text(RAW + ["a:=b: c"], low), "...")):
    put("nrrd_%s.nrrd" % name, data)
    nrrd_reads("nrrd_%s.nrrd" % name, one, axes)
put("nrrd_list.raw0", low)
for name, lines, data in (
        ("bzip2", SIZED + ["encoding: bzip2"], low), ("text", SIZED + ["encoding: ascii"], low), ("encoding", SIZED + ["encoding: other"], low),
        ("type", ["type: block"] + RAW[1:], low), ("field", RAW + ["nothing: 1"], low), ("line", RAW + ["no colon"], low),
        ("rank0", RAW[:1] + ["dimension: 0"] + RAW[2:], low), ("rank9", RAW[:1] + ["dimension: 9"] + RAW[2:], low),
        ("twice", RAW + ["dimension: 3"], low), ("sizes", RAW[:2] + ["sizes: 5 4"] + RAW[3:], low), ("size0", RAW[:2] + ["sizes: 5 0 3"] + RAW[3:], low),
        ("sizeword", RAW[:2] + ["sizes: 5 x 3"] + RAW[3:], low), ("nosize", RAW[:2] + ["sizes:"] + RAW[3:], low),
        ("manysizes", RAW[:2] + ["sizes: 1 1 1 1 1 1 1 1 1"] + RAW[3:], low), ("vast", RAW[:2] + ["sizes: 99999999999999999999 4 3"] + RAW[3:], low),
        ("product", RAW[:2] + ["sizes: 4611686018427387904 4 3"] + RAW[3:], low), ("endian", RAW[:3] + ["endian: middle"] + RAW[4:], low),
        ("noendian", RAW[:3] + RAW[4:], low), ("notype", RAW[1:], low), ("noencoding", SIZED, low), ("space", RAW + ["space: other"], low),
        ("spaced", RAW + ["space dimension: 0"], low), ("kinds", RAW + ["kinds: space space"], low), ("nokinds", RAW + ["kinds:"], low),
        ("manykinds", RAW + ["kinds: a a a a a a a a a"], low), ("directions", RAW + ["space directions: 1 2 3"], low),
        ("nodirections", RAW + ["space directions:"], low), ("lineskip", RAW + ["line skip: 99"], low), ("lineword", RAW + ["line skip: x"], low),
        ("byteskip", RAW + ["byte skip: 9999"], low), ("byteword", RAW + ["byte skip: 1 2"], low), ("list", RAW + ["data file: LIST"], b""),
        ("pattern", RAW + ["data file: part%03d.raw 1 3 1"], b""), ("nofile", RAW + ["data file:"], b""),
        ("gone", RAW + ["data file: not_there.raw"], b""), ("data", RAW, low[:-1]), ("gzip", SIZED + ["encoding: gzip"], low),
        ("gziptail", SIZED + ["encoding: gzip"], gzip.compress(low, 9, mtime=0)[:-4] + bytes(4)),
        ("gzipend", SIZED + ["encoding: gzip", "byte skip: -1"], gzip.compress(low, 9, mtime=0)), ("gzipstub", SIZED + ["encoding: gzip"], b"\x1f\x8b")):
    refused("nrrd_bad_%s.nrrd" % name, "nrrd", nrrd_text(lines, data))
broken = bytearray(gzip.compress(low, 9, mtime=0))
broken[20:24] = b"\xff\xff\xff\xff"
put("nrrd_bad_stream.nrrd", nrrd_text(SIZED + ["encoding: gzip"], bytes(broken)))
cases.append(("nrrd_bad_stream.nrrd", "nrrd", "-", "unread", "i", 2, "...", "3,4,5"))
refused("nrrd_bad_magic.nrrd", "nrrd", nrrd_text(RAW, low).replace(b"NRRD0005", b"NRRD0009"))
refused("nrrd_bad_first.nrrd", "nrrd", b"another file of bytes\n\n")
refused("nrrd_bad_tiny.nrrd", "nrrd", b"NRRD")
refused("nrrd_bad_end.nrrd", "nrrd", "\n".join(["NRRD0005"] + RAW).encode("ascii"))
put("nrrd_beside.nhdr", nrrd_text(RAW + ["datafile: ./nrrd_list.raw0"]))
nrrd_reads("nrrd_beside.nhdr", one, "...")
put("nrrd_open.nhdr", "\n".join(["NRRD0004"] + RAW + ["data file: nrrd_list.raw0"]).encode("ascii"))
nrrd_reads("nrrd_open.nhdr", one, "...")
put("nrrd_absolute.nhdr", nrrd_text(RAW + ["data file: " + os.path.abspath(os.path.join(folder, "nrrd_list.raw0"))]))
nrrd_reads("nrrd_absolute.nhdr", one, "...")
refused("nrrd_key.nrrd", "nrrd", None, "a")

with open(os.path.join(folder, "cases.txt"), "w", encoding="ascii", newline="\n") as out:
    for case in cases:
        out.write(" ".join(map(str, case)) + "\n")
