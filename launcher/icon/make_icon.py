# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws this project's app icon: an "XC3" monogram in gold on a night-blue tile. No outside artwork is used; the
letters are set in a serif font installed with Windows (rasterised, as the font licences allow). Needs Pillow.

    python icon/make_icon.py [--font georgiab.ttf] [--out-png PATH]

Writes icon/icon.png (1024 px, the source for `npx tauri icon`), the four files src-tauri/tauri.conf.json
lists under bundle.icon, so a package build has all of them, and xc3/src/xc3_boot.res: the same icon as a resource
file for the game's exe, which is linked on the player's PC. With --res only that file is made, from the icon.ico there is.
"""
import argparse
import os
import struct

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
LAUNCHER = os.path.dirname(HERE)
RES = os.path.join(os.path.dirname(LAUNCHER), 'xc3', 'src', 'xc3_boot.res')
S = 2048
FONTS = ['georgiab.ttf', 'constanb.ttf', 'timesbd.ttf', 'arialbd.ttf']


def vertical(size, top, bottom):
    """A vertical gradient from top to bottom, drawn small and scaled up."""
    small = Image.new('RGB', (1, 64))
    px = small.load()
    for y in range(64):
        t = y / 63.0
        px[0, y] = tuple(int(round(a + (b - a) * t)) for a, b in zip(top, bottom))
    return small.resize((size, size), Image.BILINEAR)


def font(size):
    for name in FONTS:
        path = os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts', name)
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def write_res(ico, res):
    """The .ico as a Windows resource file: every picture an RT_ICON (ids from 1), and the RT_GROUP_ICON 1 that lists them.
    Explorer and the taskbar show the first group; xc3_boot.cpp gives the window number 1. Zig takes a finished .res as it
    is, while an .rc would make it build its resource compiler first."""
    def entry(kind, name, data, flags=0x1010, language=0x409):
        head = struct.pack('<IIHHHHIHHII', len(data), 32, 0xFFFF, kind, 0xFFFF, name, 0, flags, language, 0, 0)
        return head + data + bytes(-len(data) % 4)

    with open(ico, 'rb') as f:
        d = f.read()
    count = struct.unpack_from('<HHH', d)[2]
    out = entry(0, 0, b'', 0, 0)    # a .res starts with an empty one
    group = struct.pack('<HHH', 0, 1, count)
    for i in range(count):
        w, h, colours, _, planes, bits, size, at = struct.unpack_from('<BBBBHHII', d, 6 + 16 * i)
        out += entry(3, i + 1, d[at:at + size])
        group += struct.pack('<BBBBHHIH', w, h, colours, 0, planes or 1, bits, size, i + 1)
    with open(res, 'wb') as f:
        f.write(out + entry(14, 1, group))
    print('wrote', res)


def rounded(size, radius):
    """A white rounded square, used as a mask so the tile has soft corners."""
    m = Image.new('L', (size, size), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, size - 1, size - 1], radius=radius, fill=255)
    return m


def draw(text):
    # night blue, lighter at the top, like the page the launcher itself shows
    img = vertical(S, (30, 58, 104), (9, 16, 32)).convert('RGBA')
    # a soft blue glow behind the letters, so the monogram reads at 32 px on the dark tile
    glow = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    f = font(int(S * 0.46))
    box = gd.textbbox((0, 0), text, font=f)
    x = (S - (box[2] - box[0])) // 2 - box[0]
    y = (S - (box[3] - box[1])) // 2 - box[1]
    gd.text((x, y), text, font=f, fill=(74, 168, 255, 190))
    img = Image.alpha_composite(img, glow.filter(ImageFilter.GaussianBlur(S * 0.045)))
    # the letters themselves in gold, with a darker edge so they keep their shape when small
    d = ImageDraw.Draw(img)
    d.text((x, y), text, font=f, fill=(120, 80, 10, 160), stroke_width=int(S * 0.012), stroke_fill=(120, 80, 10, 160))
    d.text((x, y), text, font=f, fill=(242, 181, 68, 255))
    img.putalpha(rounded(S, int(S * 0.20)))
    return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--font', default='')
    ap.add_argument('--out-png', default=os.path.join(HERE, 'icon.png'))
    ap.add_argument('--res', action='store_true', help='only write xc3/src/xc3_boot.res from the icon.ico there is')
    a = ap.parse_args()
    if a.res:
        write_res(os.path.join(LAUNCHER, 'src-tauri', 'icons', 'icon.ico'), RES)
        return
    if a.font:
        FONTS.insert(0, a.font)

    big = draw('XC3')
    big.resize((1024, 1024), Image.LANCZOS).save(a.out_png)
    print('wrote', a.out_png)

    icons = os.path.join(LAUNCHER, 'src-tauri', 'icons')
    os.makedirs(icons, exist_ok=True)
    for name, px in (('32x32.png', 32), ('128x128.png', 128), ('128x128@2x.png', 256)):
        big.resize((px, px), Image.LANCZOS).save(os.path.join(icons, name))
        print('wrote', os.path.join(icons, name))
    # Windows picks the closest size out of the .ico; 16 to 256 covers the title bar and the large thumbnails
    ico = os.path.join(icons, 'icon.ico')
    big.resize((256, 256), Image.LANCZOS).save(ico, sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
    print('wrote', ico)
    write_res(ico, RES)


if __name__ == '__main__':
    main()
