# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# pdf_page_files.py: PDF files of one feature each, and the page that pdfium draws of each, for pdf_page_check.
#
#     python3 -I pdf_page_files.py <folder>
#
# Each case is <folder>/<name>.pdf and <folder>/<name>.rgb. The second holds the pixels of page 1 at two pixels to the
# point, three bytes to a pixel. A line of cases.txt gives the name, the width and the height in pixels, and `damage`
# where the check also damages the file.
#
# pikepdf writes the files, reportlab gives the fonts, and pdfium draws the pages. Each comes from outside this tree.
import io
import os
import sys
import zlib

import numpy as np
import pikepdf
import pypdfium2
import reportlab
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.ttLib import TTFont
from pikepdf import Array, Dictionary, Name, Stream

folder = sys.argv[1]
os.makedirs(folder, exist_ok=True)
FONTS = os.path.join(os.path.dirname(reportlab.__file__), "fonts")
WIDTH, HEIGHT = 120, 90
lines = []


def drawn(path):
    page = pypdfium2.PdfDocument(path)[0]
    return page.render(scale=2, rev_byteorder=True, prefer_bgrx=False).to_numpy()[:, :, :3]


def saved(name, pdf, damage=False, like=None, **options):
    # `like` is a page of the same look without the feature, where pdfium has an answer of its own for the feature
    path = os.path.join(folder, name + ".pdf")
    if like is not None:
        like.save(path)
        pixels = drawn(path)
        os.remove(path)
    pdf.save(path, **options)
    pixels = pixels if like is not None else drawn(path)
    pixels.astype("u1").tofile(os.path.join(folder, name + ".rgb"))
    lines.append("%s %d %d%s" % (name, pixels.shape[1], pixels.shape[0], " damage" if damage else ""))


def made(content, resources=None, box=(0, 0, WIDTH, HEIGHT), **page):
    pdf = pikepdf.new()
    contents = content(pdf) if callable(content) else content
    streams = [Stream(pdf, one.encode("latin-1")) for one in (contents if isinstance(contents, list) else [contents])]
    held = resources(pdf) if callable(resources) else (resources or Dictionary())
    leaf = Dictionary(Type=Name.Page, MediaBox=Array(box), Resources=held,
                      Contents=pdf.make_indirect(streams[0]) if len(streams) == 1 else Array([pdf.make_indirect(one) for one in streams]))
    for key, value in page.items():
        leaf[Name("/" + key)] = value
    pdf.pages.append(pikepdf.Page(pdf.make_indirect(leaf)))
    return pdf


def case(name, content, resources=None, damage=False, save=None, like=None, **page):
    saved(name, made(content, resources, **page), damage, made(*like) if like is not None else None, **(save or {}))


# paths, their rules and their pens
STAR = "60 85 m 80 15 l 20 60 l 100 60 l 40 15 l h "
case("fill_nonzero", "0.8 0.1 0.2 rg " + STAR + "f", damage=True)
case("fill_even_odd", "0.1 0.3 0.8 rg " + STAR + "f*")
case("fill_curves", "0.2 0.6 0.2 rg 20 20 m 20 80 100 80 100 20 c 80 5 40 5 v 20 5 20 20 y h B")
case("fill_stroke", "0.9 0.8 0.1 rg 0 0 0.5 RG 3 w 25 20 70 50 re b " + STAR + "b*")
for cap in range(3):
    case("pen_cap%d" % cap, "10 w %d J 25 25 m 95 25 l S 25 65 m 60 45 l 95 65 l S" % cap)
for join in range(3):
    case("pen_join%d" % join, "10 w %d j 20 20 m 60 75 l 100 20 l S 2 M 20 10 m 60 30 l 100 10 l S" % join)
case("pen_dash", "4 w [12 6] 0 d 10 20 m 110 20 l S [10 4 2 4] 5 d 10 45 m 110 45 l S 1 J [0 8] 0 d 10 70 m 110 70 l S")
case("pen_thin", "0 w 10 10 m 110 80 l S 0.3 w 10 80 m 110 10 l S")
case("matrix", "q 0.866 0.5 -0.5 0.866 60 10 cm 0.3 0.5 0.7 rg 0 0 50 40 re f Q q 1 0 0.4 1 5 5 cm 0.7 0.3 0.1 rg 0 0 30 20 re f Q")
case("clip", "q 30 20 60 50 re W n 0.9 0.2 0.2 rg 0 0 120 45 re f q " + STAR + "W* n 0.1 0.2 0.9 rg 0 0 120 90 re f Q Q 0 0.5 0 rg 0 0 15 15 re f")
case("contents_of_two", ["0.5 0 0.5 rg 10 10 40 40 re", "f 0 0.5 0.5 rg 60 40 40 40 re f"])
case("rotated", "0.8 0.1 0.2 rg 10 10 40 20 re f 0 0 1 rg 70 60 40 20 re f", Rotate=90)
case("rotated_twice", "0.8 0.1 0.2 rg 10 10 40 20 re f", Rotate=180)
case("rotated_back", "0.8 0.1 0.2 rg 10 10 40 20 re f", Rotate=270)
case("cropped", "0.8 0.1 0.2 rg 10 10 60 40 re f", CropBox=Array([20, 15, 100, 75]))
case("box_away_from_0", "0.8 0.1 0.2 rg 110 210 60 40 re f", box=(100, 200, 220, 290))

# colors
case("color_gray", "0.2 g 5 5 50 80 re f 0.7 g 65 5 50 80 re f 0.4 G 6 w 20 20 80 50 re S")
case("color_cmyk", "1 0 0 0 k 5 5 25 80 re f 0 1 0 0 k 35 5 25 80 re f 0 0 1 0 k 65 5 25 80 re f 0 0 0 1 k 95 5 20 80 re f 0.5 0.5 0 0.2 K 5 w 10 45 100 1 re S",
     like=("0 1 1 rg 5 5 25 80 re f 1 0 1 rg 35 5 25 80 re f 1 1 0 rg 65 5 25 80 re f 0 g 95 5 20 80 re f 0.4 0.4 0.8 RG 5 w 10 45 100 1 re S",))


def spaces(pdf):
    ramp = Dictionary(FunctionType=2, Domain=Array([0, 1]), C0=Array([1, 1, 1]), C1=Array([0.9, 0.1, 0.4]), N=1)
    second = Dictionary(FunctionType=2, Domain=Array([0, 1]), C0=Array([1, 1, 0]), C1=Array([0, 0.2, 0.6]), N=2)
    joined = Dictionary(FunctionType=3, Domain=Array([0, 1]), Functions=Array([ramp, second]), Bounds=Array([0.5]), Encode=Array([0, 1, 1, 0]))
    table = Stream(pdf, bytes((255, 255, 255, 200, 40, 10, 10, 90, 200, 0, 0, 0)), FunctionType=0, Domain=Array([0, 1]),
                   Range=Array([0, 1, 0, 1, 0, 1]), Size=Array([4]), BitsPerSample=8)
    mixed = Stream(pdf, b"{ 2 copy add 2 div 3 1 roll exch }", FunctionType=4, Domain=Array([0, 1, 0, 1]), Range=Array([0, 1, 0, 1, 0, 1]))
    return Dictionary(ColorSpace=Dictionary(
        CG=Array([Name.CalGray, Dictionary(WhitePoint=Array([0.9505, 1, 1.089]), Gamma=2.2)]),
        CR=Array([Name.CalRGB, Dictionary(WhitePoint=Array([0.9505, 1, 1.089]), Gamma=Array([2.2, 2.2, 2.2]),
                                          Matrix=Array([0.4124, 0.2126, 0.0193, 0.3576, 0.7152, 0.1192, 0.1805, 0.0722, 0.9505]))]),
        LA=Array([Name.Lab, Dictionary(WhitePoint=Array([0.9642, 1, 0.8249]), Range=Array([-100, 100, -100, 100]))]),
        IX=Array([Name.Indexed, Name.DeviceRGB, 3, pikepdf.String(b"\xff\x00\x00\x00\x90\x00\x00\x00\xff\xff\xc0\x00")]),
        SP=Array([Name.Separation, Name.Spot, Name.DeviceRGB, ramp]),
        SJ=Array([Name.Separation, Name.Joined, Name.DeviceRGB, joined]),
        ST=Array([Name.Separation, Name.Table, Name.DeviceRGB, table]),
        DN=Array([Name.DeviceN, Array([Name.One, Name.Two]), Name.DeviceRGB, mixed])))


case("color_cal", "/CG cs 0.5 sc 5 5 50 80 re f /CR cs 0.8 0.3 0.2 sc 65 5 50 80 re f", spaces)
case("color_lab", "/LA cs 60 50 20 sc 5 5 50 80 re f /LA CS 40 -40 30 SC 8 w 70 15 40 60 re S", spaces)
case("color_indexed", "/IX cs " + " ".join("%d sc %d 5 25 80 re f" % (at, 5 + 28 * at) for at in range(4)), spaces)
case("color_separation", "".join("/%s cs %.2f scn %d %d 10 25 re f " % (space, at / 9.0, 5 + 11 * at, 5 + 28 * row)
                                 for row, space in enumerate(("SP", "SJ", "ST")) for at in range(10)), spaces)
case("color_device_n", "".join("/DN cs %.2f %.2f scn %d %d 18 18 re f " % (x / 5.0, y / 3.0, 5 + 18 * x, 5 + 20 * y)
                               for x in range(6) for y in range(4)), spaces)

# a program for each word of the calculator, its answer as a gray
WORDS = {
    "abs": "0.5 sub abs", "add": "0.2 add", "atan": "0.7 atan 360 div", "ceiling": "4 mul ceiling 5 div", "cos": "90 mul cos",
    "cvi": "7 mul cvi 7 div", "cvr": "cvr", "div": "3 div", "exp": "2 exp", "floor": "4 mul floor 4 div", "idiv": "9 mul cvi 2 idiv 5 div",
    "ln": "1 add ln", "log": "9 mul 1 add log", "mod": "9 mul cvi 4 mod 4 div", "mul": "0.6 mul", "neg": "neg 1 add",
    "round": "4 mul round 4 div", "sin": "90 mul sin", "sqrt": "sqrt", "sub": "1 exch sub", "truncate": "4 mul truncate 4 div",
    "and": "8 mul cvi 5 and 8 div", "or": "8 mul cvi 5 or 14 div", "xor": "8 mul cvi 5 xor 14 div", "bitshift": "4 mul cvi 1 bitshift 9 div",
    "bitshift_down": "8 mul cvi -1 bitshift 5 div", "eq": "0.5 eq { 0.9 } { 0.2 } ifelse", "ne": "0.5 ne { 0.9 } { 0.2 } ifelse",
    "gt": "0.5 gt { 0.9 } { 0.2 } ifelse", "ge": "0.5 ge { 0.9 } { 0.2 } ifelse", "lt": "0.5 lt { 0.9 } { 0.2 } ifelse",
    "le": "0.5 le { 0.9 } { 0.2 } ifelse", "if": "dup 0.5 gt { pop 0.1 } if", "not": "0.5 gt not { 0.9 } { 0.2 } ifelse",
    "true": "pop true { 0.8 } { 0.1 } ifelse", "false": "pop false { 0.8 } { 0.1 } ifelse", "copy": "0.5 2 copy add 3 1 roll pop pop",
    "dup": "dup mul", "exch": "0.3 exch sub abs", "index": "0.4 1 index mul exch pop", "pop": "0.6 pop", "roll": "0.2 0.9 3 1 roll pop pop",
}


def programs(pdf):
    made_spaces = Dictionary()
    for at, program in enumerate(WORDS.values()):
        made_spaces[Name("/W%d" % at)] = Array([Name.Separation, Name("/N%d" % at), Name.DeviceGray, Stream(
            pdf, ("{ %s }" % program).encode(), FunctionType=4, Domain=Array([0, 1]), Range=Array([0, 1]))])
    return Dictionary(ColorSpace=made_spaces)


case("program_words", "".join("/W%d cs %.3f scn %d %d 14 5 re f " % (at, step / 6.0, 4 + 16 * step, 1 + 2 * at)
                              for at in range(len(WORDS)) for step in range(7)), programs)


# shadings and patterns
def ramp(pdf):
    return Dictionary(FunctionType=2, Domain=Array([0, 1]), C0=Array([1, 0.9, 0.1]), C1=Array([0.1, 0.1, 0.7]), N=1)


def shading(kind, **more):
    return lambda pdf: Dictionary(Shading=Dictionary(S=Dictionary(ShadingType=kind, ColorSpace=Name.DeviceRGB, Function=ramp(pdf), **more)))


case("shading_axial", "/S sh", shading(2, Coords=Array([20, 20, 100, 70])))
case("shading_axial_extended", "/S sh", shading(2, Coords=Array([40, 20, 80, 50]), Extend=Array([True, True])))
case("shading_axial_box", "/S sh", shading(2, Coords=Array([20, 45, 100, 45]), BBox=Array([30, 20, 90, 70])))
case("shading_radial", "/S sh", shading(3, Coords=Array([60, 45, 5, 60, 45, 40])))
case("shading_radial_apart", "/S sh", shading(3, Coords=Array([35, 45, 8, 80, 45, 25]), Extend=Array([True, True])))


def field(pdf):
    program = Stream(pdf, b"{ 90 mul sin exch 90 mul cos 1 index 1 index mul }", FunctionType=4, Domain=Array([0, 1, 0, 1]), Range=Array([0, 1, 0, 1, 0, 1]))
    return Dictionary(Shading=Dictionary(S=Dictionary(ShadingType=1, ColorSpace=Name.DeviceRGB, Function=program, Matrix=Array([100, 0, 0, 70, 10, 10]))))


case("shading_function", "/S sh", field)


def mesh(kind, body, **more):
    def held(pdf):
        return Dictionary(Shading=Dictionary(S=pdf.make_indirect(Stream(
            pdf, body, ShadingType=kind, ColorSpace=Name.DeviceRGB, BitsPerCoordinate=16, BitsPerComponent=8,
            Decode=Array([0, 120, 0, 90, 0, 1, 0, 1, 0, 1]), **more))))
    return held


def corner(x, y, color):
    return int(x / 120 * 65535).to_bytes(2, "big") + int(y / 90 * 65535).to_bytes(2, "big") + bytes(color)


free = b"".join(bytes([flag]) + corner(*rest) for flag, *rest in (
    (0, 10, 10, (255, 0, 0)), (0, 110, 10, (0, 255, 0)), (0, 60, 80, (0, 0, 255)), (1, 115, 80, (255, 255, 0))))
case("mesh_free", "/S sh", mesh(4, free, BitsPerFlag=8))
lattice = b"".join(corner(10 + 33 * x, 10 + 35 * y, (80 * x, 120 * y, 200 - 60 * x)) for y in range(3) for x in range(4))
case("mesh_lattice", "/S sh", mesh(5, lattice, VerticesPerRow=4))
edge = [(20, 15), (10, 35), (35, 55), (20, 75), (45, 85), (75, 65), (100, 75), (110, 55), (85, 35), (100, 15), (75, 5), (45, 25)]
place = lambda point: corner(point[0], point[1], ())
colors = bytes((255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0))
case("mesh_coons", "/S sh", mesh(6, b"\0" + b"".join(map(place, edge)) + colors, BitsPerFlag=8))
inner = [(45, 35), (45, 55), (75, 55), (75, 35)]
case("mesh_tensor", "/S sh", mesh(7, b"\0" + b"".join(map(place, edge + inner)) + colors, BitsPerFlag=8))


def tiles(pdf):
    colored = Stream(pdf, b"0.9 0.2 0.1 rg 0 0 5 5 re f 0.1 0.2 0.9 rg 5 5 5 5 re f", Type=Name.Pattern, PatternType=1, PaintType=1, TilingType=1,
                     BBox=Array([0, 0, 10, 10]), XStep=12, YStep=12, Resources=Dictionary())
    plain = Stream(pdf, b"1 1 4 4 re f", Type=Name.Pattern, PatternType=1, PaintType=2, TilingType=1, BBox=Array([0, 0, 6, 6]), XStep=6, YStep=6,
                   Matrix=Array([0.9, 0.3, -0.3, 0.9, 0, 0]), Resources=Dictionary())
    shade = Dictionary(PatternType=2, Shading=Dictionary(ShadingType=2, ColorSpace=Name.DeviceRGB, Coords=Array([0, 0, 120, 0]), Function=ramp(pdf)))
    return Dictionary(Pattern=Dictionary(C=pdf.make_indirect(colored), P=pdf.make_indirect(plain), S=shade),
                      ColorSpace=Dictionary(PC=Array([Name.Pattern, Name.DeviceRGB])))


case("pattern_colored", "/Pattern cs /C scn 10 10 100 70 re f", tiles)
case("pattern_plain", "/PC cs 0 0.5 0.3 /P scn 10 10 100 70 re f", tiles, like=(
    "10 10 100 70 re W n 0 0.5 0.3 rg 0.9 0.3 -0.3 0.9 0 0 cm " + "".join(
        "%d %d 4 4 re " % (6 * x + 1, 6 * y + 1) for x in range(-1, 26) for y in range(-7, 17)) + "f",))
case("pattern_shading", "/Pattern cs /S scn " + STAR + "f /Pattern CS /S SCN 6 w 5 5 110 80 re S", tiles)

# images: the depths, the filters, the masks and the images inside a page's words
grid = np.indices((16, 20))
photo = np.stack([(grid[0] * 15) % 256, (grid[1] * 12) % 256, ((grid[0] + grid[1]) * 7) % 256], axis=2).astype("u1")


def image(data, width, height, bits, space, **more):
    return lambda pdf: Dictionary(XObject=Dictionary(I=pdf.make_indirect(Stream(
        pdf, data, Type=Name.XObject, Subtype=Name.Image, Width=width, Height=height, BitsPerComponent=bits,
        **({"ColorSpace": space} if space is not None else {}), **more))))


def predicted(rows, colors, kind):
    # PNG's row filter `kind` on rows of bytes
    out = b""
    above = np.zeros(rows.shape[1], "i4")
    for row in rows.astype("i4"):
        left = np.concatenate([np.zeros(colors, "i4"), row[:-colors]])
        corner_of = np.concatenate([np.zeros(colors, "i4"), above[:-colors]])
        guess = left + above - corner_of
        near = np.where((abs(guess - left) <= abs(guess - above)) & (abs(guess - left) <= abs(guess - corner_of)), left,
                        np.where(abs(guess - above) <= abs(guess - corner_of), above, corner_of))
        out += bytes([kind]) + ((row - [0 * row, left, above, (left + above) // 2, near][kind]) % 256).astype("u1").tobytes()
        above = row
    return out


SHOWN = "q 100 0 0 75 10 8 cm /I Do Q"
flat = photo.reshape(16, 60)
case("image_rgb", SHOWN, image(photo.tobytes(), 20, 16, 8, Name.DeviceRGB))
case("image_flate", SHOWN, image(zlib.compress(photo.tobytes()), 20, 16, 8, Name.DeviceRGB, Filter=Name.FlateDecode), damage=True)
for kind in range(5):
    case("image_png%d" % kind, SHOWN, image(zlib.compress(predicted(flat, 3, kind)), 20, 16, 8, Name.DeviceRGB, Filter=Name.FlateDecode,
                                             DecodeParms=Dictionary(Predictor=15, Colors=3, Columns=20)))
steps = np.concatenate([photo[:, :1], (photo[:, 1:].astype("i4") - photo[:, :-1]) % 256], axis=1).astype("u1")
case("image_tiff2", SHOWN, image(zlib.compress(steps.tobytes()), 20, 16, 8, Name.DeviceRGB, Filter=Name.FlateDecode,
                                 DecodeParms=Dictionary(Predictor=2, Colors=3, Columns=20)))
case("image_hex", SHOWN, image(photo.tobytes().hex().encode() + b">", 20, 16, 8, Name.DeviceRGB, Filter=Name.ASCIIHexDecode))


def ascii85(data):
    import base64
    return base64.a85encode(data) + b"~>"


case("image_a85_flate", SHOWN, image(ascii85(zlib.compress(photo.tobytes())), 20, 16, 8, Name.DeviceRGB,
                                     Filter=Array([Name.ASCII85Decode, Name.FlateDecode])))
runs = b"".join(bytes([257 - 10, value % 256]) + bytes([1, value, 255 - value]) for value in range(0, 250, 10)) + b"\x80"
case("image_runs", SHOWN, image(runs, 20, 15, 8, Name.DeviceGray, Filter=Name.RunLengthDecode))


def lzw(data):
    table = {bytes([at]): at for at in range(256)}
    bits, held, out, count, width, word = 0, 0, bytearray(), 258, 9, b""

    def put(code):
        nonlocal bits, held
        bits = (bits << width) | code
        held += width
        while held >= 8:
            out.append((bits >> (held - 8)) & 255)
            held -= 8

    put(256)
    for at in range(len(data)):
        longer = word + data[at:at + 1]
        if longer in table:
            word = longer
            continue
        put(table[word])
        table[longer] = count
        count += 1
        width = 9 if count < 512 else (10 if count < 1024 else (11 if count < 2048 else 12))
        word = data[at:at + 1]
    put(table[word])
    put(257)
    if held:
        out.append((bits << (8 - held)) & 255)
    return bytes(out)


case("image_lzw", SHOWN, image(lzw(photo.tobytes()), 20, 16, 8, Name.DeviceRGB, Filter=Name.LZWDecode))
for bits in (1, 2, 4):
    packed = np.packbits(np.unpackbits((grid[1:2, :, :].reshape(16, 20) % (1 << bits)).astype("u1")[:, :, None], axis=2)[:, :, 8 - bits:].reshape(16, -1), axis=1)
    case("image_gray%d" % bits, SHOWN, image(packed.tobytes(), 20, 16, bits, Name.DeviceGray))
case("image_gray16", SHOWN, image((grid[0] * 4000).astype(">u2").tobytes(), 20, 16, 16, Name.DeviceGray))
inks = np.concatenate([photo, photo[:, :, :1] // 4], axis=2).astype("f8") / 255
case("image_cmyk", SHOWN, image((inks * 255).round().astype("u1").tobytes(), 20, 16, 8, Name.DeviceCMYK), like=(SHOWN, image(
    ((1 - inks[:, :, :3]) * (1 - inks[:, :, 3:]) * 255).round().astype("u1").tobytes(), 20, 16, 8, Name.DeviceRGB)))
case("image_indexed", SHOWN, image((grid[1] % 4).astype("u1").tobytes(), 20, 16, 8,
                                   Array([Name.Indexed, Name.DeviceRGB, 3, pikepdf.String(b"\xff\x00\x00\x00\x90\x00\x00\x00\xff\xff\xc0\x00")])))
case("image_decode", SHOWN, image(photo.tobytes(), 20, 16, 8, Name.DeviceRGB, Decode=Array([1, 0, 1, 0, 1, 0])))
stencil = np.packbits((grid[0] + grid[1]) % 3 == 0, axis=1).tobytes()
case("image_stencil", "0.8 0.1 0.3 rg " + SHOWN, image(stencil, 20, 16, 1, None, ImageMask=True))
case("image_color_key", "0.5 0.9 0.5 rg 0 0 120 90 re f " + SHOWN, image(photo.tobytes(), 20, 16, 8, Name.DeviceRGB, Mask=Array([0, 120, 0, 120, 0, 255])))


def jpeg(mode, **options):
    from PIL import Image
    out = io.BytesIO()
    Image.fromarray(photo.repeat(2, 0).repeat(2, 1)).convert(mode).save(out, "JPEG", quality=92, **options)
    return out.getvalue()


case("image_jpeg", SHOWN, image(jpeg("RGB"), 40, 32, 8, Name.DeviceRGB, Filter=Name.DCTDecode))
case("image_jpeg_gray", SHOWN, image(jpeg("L"), 40, 32, 8, Name.DeviceGray, Filter=Name.DCTDecode))
case("image_jpeg_progressive", SHOWN, image(jpeg("RGB", progressive=True), 40, 32, 8, Name.DeviceRGB, Filter=Name.DCTDecode))


def soft(pdf):
    mask = Stream(pdf, (grid[1] * 13).astype("u1").tobytes(), Type=Name.XObject, Subtype=Name.Image, Width=20, Height=16, BitsPerComponent=8,
                  ColorSpace=Name.DeviceGray)
    return image(photo.tobytes(), 20, 16, 8, Name.DeviceRGB, SMask=pdf.make_indirect(mask))(pdf)


def stencilled(pdf):
    mask = Stream(pdf, stencil, Type=Name.XObject, Subtype=Name.Image, Width=20, Height=16, BitsPerComponent=1, ImageMask=True)
    return image(photo.tobytes(), 20, 16, 8, Name.DeviceRGB, Mask=pdf.make_indirect(mask))(pdf)


case("image_soft_mask", "0.2 0.2 0.8 rg 0 0 120 45 re f " + SHOWN, soft)
case("image_stencil_mask", "0.2 0.2 0.8 rg 0 0 120 45 re f " + SHOWN, stencilled)
inline = photo[:4, :4].tobytes().hex()
case("image_inline", "q 80 0 0 60 20 15 cm BI /W 4 /H 4 /BPC 8 /CS /RGB /F /AHx ID %s> EI Q" % inline)
case("image_inline_mask", "0.6 0.2 0.1 rg q 80 0 0 60 20 15 cm BI /W 8 /H 4 /IM true /D [1 0] /F /AHx ID AA55AA55> EI Q")


# forms, states and blends
def states(pdf):
    held = Dictionary(ExtGState=Dictionary(A=Dictionary(ca=0.5, CA=0.4), L=Dictionary(LW=8, LC=1, LJ=1, ML=3, D=Array([Array([12, 9]), 0]))))
    for mode in ("Normal", "Multiply", "Screen", "Darken", "Lighten", "HardLight", "Difference", "Overlay"):
        held.ExtGState[Name("/" + mode)] = Dictionary(BM=Name("/" + mode))
    form = Stream(pdf, b"0.9 0.5 0.1 rg 0 0 30 20 re f 0 0 0.4 RG 2 w 0 0 30 20 re S", Type=Name.XObject, Subtype=Name.Form, BBox=Array([0, 0, 25, 25]),
                  Matrix=Array([1, 0.2, 0, 1, 0, 0]), Resources=Dictionary())
    held.XObject = Dictionary(F=pdf.make_indirect(form))
    return held


case("state_alpha", "0.8 0.1 0.1 rg 10 10 60 60 re f /A gs 0.1 0.1 0.8 rg 40 25 60 55 re f 10 w 0 0.6 0 RG 20 45 m 100 45 l S", states)
case("state_line", "/L gs 0.2 0.2 0.2 RG 20 20 m 100 20 l 100 70 l S", states)
for mode in ("Multiply", "Screen", "Darken", "Lighten", "HardLight", "Difference", "Overlay"):
    case("blend_" + mode.lower(), "0.8 0.5 0.2 rg 10 10 70 70 re f /%s gs 0.3 0.6 0.7 rg 40 5 70 60 re f" % mode, states)
case("form", "q 1 0 0 1 10 10 cm /F Do Q q 2 0 0 2 45 30 cm /F Do Q", states)

# fonts: TrueType, Type 1, CFF, Type 3 and the composite ones
VERA = open(os.path.join(FONTS, "Vera.ttf"), "rb").read()
TEXT = "BT /F 22 Tf 8 55 Td (Hagfiy) Tj 0 -30 Td (3&8 Qx) Tj ET"
vera = TTFont(io.BytesIO(VERA))
metrics = vera["hmtx"].metrics
names = vera.getBestCmap()


def widths(scale=1000 / 2048):
    return Array([int(metrics[names.get(code, ".notdef")][0] * scale) for code in range(32, 127)])


def descriptor(pdf, key, data, flags=32, **more):
    return pdf.make_indirect(Dictionary(Type=Name.FontDescriptor, FontName=Name.Vera, Flags=flags, FontBBox=Array([-200, -300, 1300, 1000]), ItalicAngle=0,
                                        Ascent=900, Descent=-200, CapHeight=700, StemV=80, **{key: pdf.make_indirect(Stream(pdf, data, **more))}))


def simple(subtype, key, data, encoding=Name.WinAnsiEncoding, flags=32, **more):
    def held(pdf):
        font = Dictionary(Type=Name.Font, Subtype=subtype, BaseFont=Name.Vera, FirstChar=32, LastChar=126, Widths=widths(),
                          FontDescriptor=descriptor(pdf, key, data, flags, **more))
        if encoding is not None:
            font.Encoding = encoding
        return Dictionary(Font=Dictionary(F=pdf.make_indirect(font)))
    return held


case("font_truetype", TEXT, simple(Name.TrueType, "FontFile2", VERA, Length1=len(VERA)))
case("font_truetype_mac", TEXT, simple(Name.TrueType, "FontFile2", VERA, Name.MacRomanEncoding, Length1=len(VERA)))
case("font_differences", TEXT, simple(Name.TrueType, "FontFile2", VERA, Dictionary(Type=Name.Encoding, BaseEncoding=Name.WinAnsiEncoding, Differences=Array(
    [72, Name.Omega, 97, Name.eacute, Name.germandbls, 51, Name.fi])), Length1=len(VERA)))

builder = FontBuilder(2048, isTTF=False)
order = [".notdef"] + [names[code] for code in range(32, 127)]
builder.setupGlyphOrder(order)
builder.setupCharacterMap({code: names[code] for code in range(32, 127)})
glyphs = vera.getGlyphSet()
strings = {}
for glyph in order:
    pen = T2CharStringPen(metrics[glyph][0], glyphs)
    glyphs[glyph].draw(pen)
    strings[glyph] = pen.getCharString()
builder.setupCFF("Vera", {"FullName": "Vera"}, strings, {})
builder.setupHorizontalMetrics({glyph: metrics[glyph] for glyph in order})
builder.setupHorizontalHeader(ascent=1900, descent=-480)
builder.setupNameTable({"familyName": "Vera", "styleName": "Regular"})
builder.setupOS2()
builder.setupPost()
whole = io.BytesIO()
builder.save(whole)
CFF = builder.font.getTableData("CFF ")
case("font_cff", TEXT, simple(Name.Type1, "FontFile3", CFF, Subtype=Name.Type1C))
case("font_opentype", TEXT, simple(Name.Type1, "FontFile3", whole.getvalue(), Subtype=Name.OpenType))

with open(os.path.join(FONTS, "DarkGardenMK.pfb"), "rb") as given:
    pfb = given.read()
parts, at = [], 0
while pfb[at + 1] != 3:
    size = int.from_bytes(pfb[at + 2:at + 6], "little")
    parts.append(pfb[at + 6:at + 6 + size])
    at += 6 + size
case("font_type1", TEXT.replace("3&8 Qx", "Quartz"), simple(Name.Type1, "FontFile", b"".join(parts), None, 4, Length1=len(parts[0]), Length2=len(parts[1]), Length3=len(parts[2])))


def type3(pdf):
    square = pdf.make_indirect(Stream(pdf, b"800 0 0 0 750 750 d1 0 0 750 750 re f"))
    colored = pdf.make_indirect(Stream(pdf, b"800 0 d0 0.9 0.3 0.1 rg 0 0 m 375 750 l 750 0 l f"))
    font = Dictionary(Type=Name.Font, Subtype=Name.Type3, FontBBox=Array([0, 0, 750, 750]), FontMatrix=Array([0.001, 0, 0, 0.001, 0, 0]),
                      CharProcs=Dictionary(sq=square, tr=colored), Encoding=Dictionary(Type=Name.Encoding, Differences=Array([97, Name.sq, Name.tr])),
                      FirstChar=97, LastChar=98, Widths=Array([800, 800]), Resources=Dictionary())
    return Dictionary(Font=Dictionary(F=pdf.make_indirect(font)))


case("font_type3", "0.1 0.3 0.7 rg BT /F 30 Tf 10 30 Td (abab) Tj ET", type3)


def composite(subtype, key, data, map_of=None, encoding=Name("/Identity-H"), **more):
    def held(pdf):
        below = Dictionary(Type=Name.Font, Subtype=subtype, BaseFont=Name.Vera, CIDSystemInfo=Dictionary(Registry="Adobe", Ordering="Identity", Supplement=0),
                           DW=600, W=Array([20, Array([900, 800, 700]), 40, 60, 650]), FontDescriptor=descriptor(pdf, key, data, 4, **more))
        if map_of is not None:
            below.CIDToGIDMap = map_of(pdf)
        font = Dictionary(Type=Name.Font, Subtype=Name.Type0, BaseFont=Name.Vera, DescendantFonts=Array([pdf.make_indirect(below)]),
                          Encoding=encoding(pdf) if callable(encoding) and not isinstance(encoding, Name) else encoding)
        return Dictionary(Font=Dictionary(F=pdf.make_indirect(font)))
    return held


WIDE = "BT /F 22 Tf 8 40 Td <0014001500280029002A003B> Tj ET"
case("font_cid_truetype", WIDE, composite(Name.CIDFontType2, "FontFile2", VERA, lambda pdf: Name.Identity, Length1=len(VERA)))
case("font_cid_map", WIDE, composite(Name.CIDFontType2, "FontFile2", VERA, lambda pdf: pdf.make_indirect(
    Stream(pdf, b"".join(int(at + 3).to_bytes(2, "big") for at in range(80)))), Length1=len(VERA)))
case("font_cid_cff", WIDE, composite(Name.CIDFontType0, "FontFile3", CFF, Subtype=Name.CIDFontType0C))
CMAP = b"""/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /Vera def /CMapType 1 def
1 begincodespacerange <00> <FF> endcodespacerange
1 begincidrange <41> <5A> 36 endcidrange 2 begincidchar <61> 68 <62> 69 endcidchar endcmap end end"""
case("font_cid_cmap", "BT /F 22 Tf 8 40 Td (ABabZ) Tj ET", composite(Name.CIDFontType2, "FontFile2", VERA, lambda pdf: Name.Identity, lambda pdf: pdf.make_indirect(
    Stream(pdf, CMAP, Type=Name.CMap, CMapName=Name.Vera)), Length1=len(VERA)))
words = simple(Name.TrueType, "FontFile2", VERA, Length1=len(VERA))
case("text_spacing", "BT /F 12 Tf 3 Tc 8 70 Td (ab cd) Tj 0 Tc 10 Tw 0 -16 Td (ab cd) Tj 0 Tw 60 Tz 0 -16 Td (narrow) Tj 100 Tz 14 TL T* [(A) 300 (V) -500 (A)] TJ (x) ' 2 1 (y) \" ET", words)
case("text_matrix", "BT /F 14 Tf 0.9 0.4 -0.4 0.9 20 20 Tm (turned) Tj 6 Ts (up) Tj ET", words)
for mode in range(8):
    case("text_mode%d" % mode, "0.8 0.2 0.1 rg 0 0 0.6 RG 1 w q BT /F 40 Tf %d Tr 10 30 Td (Rg) Tj ET 0.2 0.7 0.3 rg 0 0 120 45 re f Q" % mode, words)

# the shapes of a file
plain = "0.8 0.1 0.2 rg 10 10 40 20 re f 0 0 1 rg 70 60 40 20 re f"
case("file_object_streams", plain, save={"object_stream_mode": pikepdf.ObjectStreamMode.generate}, damage=True)
case("file_linear", plain, save={"linearize": True})
case("file_version_1_3", plain, save={"object_stream_mode": pikepdf.ObjectStreamMode.disable, "force_version": "1.3"})

# a page tree of two levels, whose leaves take their box from above
tree = pikepdf.new()
for at in range(5):
    tree.pages.append(pikepdf.Page(tree.make_indirect(Dictionary(
        Type=Name.Page, MediaBox=Array([0, 0, WIDTH, HEIGHT]), Resources=Dictionary(),
        Contents=tree.make_indirect(Stream(tree, ("0.%d 0.2 0.5 rg 20 20 80 50 re f" % (at + 1)).encode()))))))
saved("file_five_pages", tree)

with open(os.path.join(folder, "cases.txt"), "w", encoding="ascii", newline="\n") as out:
    out.write("\n".join(lines) + "\n")
