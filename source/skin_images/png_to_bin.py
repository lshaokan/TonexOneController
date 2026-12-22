"""Convert skin PNGs into the binary format used by build_skins.py.

Usage: python png_to_bin.py ../../skins_png/emerald.png [more.png ...]

Writes LVGL v8 CF_TRUE_COLOR_ALPHA images (RGB565 + 8 bit alpha) into both
16bit/ and 16bitswapped/. Amp skins are 397 x 133 pixels, pedals 163 x 133.
Afterwards, run build_skins.py in each of those folders. Requires Pillow.
"""
import os
import struct
import sys

from PIL import Image

LV_IMG_CF_TRUE_COLOR_ALPHA = 5


def convert(path):
    image = Image.open(path).convert("RGBA")
    width, height = image.size
    header = struct.pack("<I", LV_IMG_CF_TRUE_COLOR_ALPHA | (width << 10) | (height << 21))
    normal = bytearray(header)
    swapped = bytearray(header)

    data = image.tobytes()
    for i in range(0, len(data), 4):
        r, g, b, a = data[i:i + 4]
        if a == 0:
            r = g = b = 0
        colour = (min(31, (r + 4) >> 3) << 11) | (min(63, (g + 2) >> 2) << 5) | min(31, (b + 4) >> 3)
        normal += struct.pack("<HB", colour, a)
        swapped += struct.pack(">HB", colour, a)

    return normal, swapped


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    for path in sys.argv[1:]:
        name = os.path.splitext(os.path.basename(path))[0] + ".bin"
        normal, swapped = convert(path)
        for folder, content in (("16bit", normal), ("16bitswapped", swapped)):
            with open(os.path.join(here, folder, name), "wb") as out:
                out.write(content)
        print("%s: %d bytes" % (name, len(normal)))


if __name__ == "__main__":
    main()
