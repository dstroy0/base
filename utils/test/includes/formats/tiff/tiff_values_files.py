# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
# tiff_values_files.py: TIFFs that tifffile itself writes, and the samples of each, for tiff_values_check.
#
#     python3 -I tiff_values_files.py <folder>
#
# Each case is <folder>/<name>.tif and <folder>/<name>.raw. The raw file holds the samples that the read must give:
# each sample of a pixel as a plane of rows, low byte first. The file values.txt names each case on a line. The cases
# cover samples of 64 bits, and floating-point samples under Predictor 3. They come in strips, in tiles, in both byte
# orders, and with three samples in a pixel side by side and in planes. The chunks come from the imagecodecs that
# tifffile calls, outside this tree.
import os
import sys

import imagecodecs
import numpy as np
import tifffile

folder = sys.argv[1]
os.makedirs(folder, exist_ok=True)
rng = np.random.default_rng(3471)


def field(dtype, shape=(37, 53)):
    # a smooth field with a little noise, and the type's extremes in its first row
    rows, columns = np.meshgrid(np.arange(shape[0]), np.arange(shape[1]), indexing="ij")
    smooth = 300 * np.sin(columns / 9.0) * np.cos(rows / 7.0) + 4 * rows + rng.integers(0, 8, size=shape)
    if np.dtype(dtype).kind == "f":
        data = (smooth / 7.0).astype(dtype)
        data[0, :4] = (np.finfo(dtype).max, np.finfo(dtype).tiny, -0.0, np.inf)
        return data
    info = np.iinfo(dtype)
    data = np.clip(smooth + (info.min + info.max) // 2, info.min, info.max).astype(dtype)
    data[0, :2] = (info.min, info.max)
    return data


names = []


def case(name, data, planes, **options):
    # `planes` is the array as the read gives it: samples, then rows, then columns
    tifffile.imwrite(os.path.join(folder, name + ".tif"), data, **options)
    np.ascontiguousarray(planes).astype(planes.dtype.newbyteorder("<")).tofile(os.path.join(folder, name + ".raw"))
    names.append(name)


for dtype in (np.float16, np.float32, np.float64):
    kind = np.dtype(dtype).name
    data = field(dtype)
    case(kind + "_predictor3", data, data, rowsperstrip=8, compression="lzw", predictor=3)
    case(kind + "_predictor3_be", data, data, rowsperstrip=8, compression="lzw", predictor=3, byteorder=">")
    case(kind + "_predictor3_tiles", data, data, tile=(16, 32), compression="zstd", predictor=3)
    pixels = np.stack([data, data[::-1], -data], axis=-1)
    case(kind + "_predictor3_rgb", pixels, np.moveaxis(pixels, -1, 0), photometric="rgb", rowsperstrip=8,
         compression="lzw", predictor=3)
    planes = np.stack([data, data[::-1], -data])
    case(kind + "_predictor3_planes", planes, planes, photometric="minisblack", planarconfig="separate",
         rowsperstrip=8, compression="lzw", predictor=3)
for dtype in (np.uint64, np.int64, np.float64):
    kind = np.dtype(dtype).name
    data = field(dtype)
    case(kind + "_strips", data, data, rowsperstrip=8)
    case(kind + "_strips_be", data, data, rowsperstrip=8, byteorder=">")
    case(kind + "_zstd_tiles", data, data, tile=(16, 32), compression="zstd")
    if np.dtype(dtype).kind != "f":
        case(kind + "_predictor2", data, data, rowsperstrip=8, compression="lzw", predictor=2)
        case(kind + "_predictor2_be", data, data, rowsperstrip=8, compression="lzw", predictor=2, byteorder=">")

with open(os.path.join(folder, "values.txt"), "w", newline="\n") as listing:
    for name in names:
        listing.write(name + "\n")
print("  %d files from tifffile %s and imagecodecs %s" % (len(names), tifffile.__version__, imagecodecs.__version__))
