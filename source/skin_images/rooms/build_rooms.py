"""
Packs the pictures for the Room look into the .bin files used by build_skins.py

Usage: python3 build_rooms.py <folder with PNG files>

Expects <room>_<amp>_low.png and <room>_<amp>_full.png, 800x480: the same picture
with its light low and up. The amp "empty" is the room by itself, which is used for
all skins that have no picture of their own.

Each .bin has the length of the low picture (4 bytes), the low picture, then the full
picture. Both are baseline JPEG, as a raw pair would take 1.3 MB.
"""

import io
import os
import struct
import sys
from PIL import Image

# must match the order of RoomId and RoomAmp in ui_room.c
ROOMS = ["practice", "daylight", "studio", "liveroom"]
AMPS = ["empty", "chimera", "d25s", "d25b", "d40", "hc30"]

HEIGHT = 404        # SCENE_H in ui_room.c. The effect names are below this
FADE = 24           # the last rows fade to black, into the area of the effect names
GAMMA = 0.84        # the display shows dark colours darker than a computer screen
QUALITY = 88


def make_jpeg(path):
    image = Image.open(path).convert("RGB")
    if image.size != (800, 480):
        raise ValueError("%s: expected 800x480" % path)

    image = image.crop((0, 0, 800, HEIGHT))
    image = image.point([round(255 * (i / 255) ** GAMMA) for i in range(256)] * 3)

    fade = Image.new("L", (800, HEIGHT), 255)
    for n in range(FADE):
        fade.paste(round(255 * n / FADE), (0, HEIGHT - 1 - n, 800, HEIGHT - n))
    image = Image.composite(image, Image.new("RGB", image.size), fade)

    out = io.BytesIO()
    image.save(out, "JPEG", quality=QUALITY, optimize=True, progressive=False)
    return out.getvalue()


def main():
    source = sys.argv[1]
    target = os.path.dirname(os.path.abspath(__file__))
    total = 0

    for room in ROOMS:
        for amp in AMPS:
            paths = [os.path.join(source, "%s_%s_%s.png" % (room, amp, light)) for light in ("low", "full")]
            if not all(os.path.exists(path) for path in paths):
                print("missing: %s %s" % (room, amp))
                continue

            low, full = [make_jpeg(path) for path in paths]
            data = struct.pack("<I", len(low)) + low + full
            with open(os.path.join(target, "%s_%s.bin" % (room, amp)), "wb") as out:
                out.write(data)
            total += len(data)

    print("total %d bytes" % total)


if __name__ == "__main__":
    main()
