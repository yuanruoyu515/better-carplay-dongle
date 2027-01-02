#!/usr/bin/env python3
"""
Linux (or any non-macOS) port of build_assets.swift. Generates the same two files, in the same binary format:
  1. build/assets/jolion_assets.bin - pre-rendered premultiplied RGBA sprites + fixed UI labels
  2. build/assets/jolion_font.bin   - antialiased 4-bit glyph atlas (ASCII + Latin punctuation + Kana)

The Swift script draws text with the macOS system font (San Francisco), which is only available on Apple systems.
This one uses Inter (SIL OFL), so glyph shapes differ slightly and the output is not byte-identical to a macOS build.

Requires: Python 3.9+, Pillow >= 10, Inter, Noto Sans CJK (Kana / fullwidth forms), fontconfig (only to find fonts)
  Arch:           pacman -S python-pillow inter-font noto-fonts-cjk
  Debian/Ubuntu:  apt install python3-pil fonts-inter fonts-noto-cjk fontconfig

Usage:
  python3 scripts/build_assets.py --ssid "Haval-wireless" --logo assets/haval_emblem.png --out build/assets
  (--font / --cjk-font take explicit font files, e.g. InterVariable.ttf from github.com/rsms/inter/releases)
"""
import argparse
import math
import os
import struct
import subprocess
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFont

K = 1.45   # scale from the 800x480 reference design (Lexus RX350 profile) to 1920x720
SS = 8     # supersampling factor for text and vector shapes
REGULAR, MEDIUM, SEMIBOLD = 400, 500, 600
RED = (255, 69, 58)
WHITE = (255, 255, 255)
BT_TAG_SIZE = (261, 35)


def fc_match(pattern: str, want_family: str):
    """Return (path, index) for a fontconfig pattern, or None if the family is not installed."""
    try:
        out = subprocess.run(["fc-match", "-f", "%{family}\t%{file}\t%{index}", pattern],
                             capture_output=True, text=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    family, path, index = out.split("\t")
    # Variable fonts encode the named instance in the high 16 bits; only the face index matters here.
    return (path, int(index) & 0xFFFF) if want_family.lower() in family.lower() else None


class Fonts:
    def __init__(self, font, cjk_font):
        self.font, self.cjk_font, self.cache = font, cjk_font, {}

    def latin(self, size: float, weight: int):
        key = ("latin", size, weight)
        if key not in self.cache:
            src = (self.font, 0) if self.font else None
            if not src:
                style = {REGULAR: "Regular", MEDIUM: "Medium", SEMIBOLD: "SemiBold"}[weight]
                src = fc_match("Inter Variable", "Inter") or fc_match(f"Inter:style={style}", "Inter")
            if not src:
                sys.exit("Inter font not found: install it (see the header of this script) or pass --font FILE")
            f = ImageFont.truetype(src[0], size * SS, index=src[1], layout_engine=ImageFont.Layout.BASIC)
            try:
                axes = f.get_variation_axes()
            except OSError:
                axes = []  # static font file: its own weight is used
            if axes:
                values = []
                for a in axes:
                    name = a["name"].decode() if isinstance(a["name"], bytes) else str(a["name"])
                    v = {"weight": weight, "optical size": size}.get(name.lower(), a["default"])
                    values.append(min(a["maximum"], max(a["minimum"], v)))
                f.set_variation_by_axes(values)
            self.cache[key] = f
        return self.cache[key]

    def cjk(self, size: float):
        key = ("cjk", size)
        if key not in self.cache:
            src = (self.cjk_font, 0) if self.cjk_font else fc_match("Noto Sans CJK JP:medium", "Noto Sans CJK")
            if not src:
                sys.exit("Noto Sans CJK not found: install it (see the header of this script) or pass --cjk-font FILE")
            self.cache[key] = ImageFont.truetype(src[0], size * SS, index=src[1], layout_engine=ImageFont.Layout.BASIC)
        return self.cache[key]


def rhu(v: float) -> int:
    """Round half away from zero for v >= 0, like Swift's round() (Python's rounds half to even)."""
    return int(math.floor(v + 0.5))


def downsample(mask: Image.Image, w: int, h: int) -> Image.Image:
    return mask.resize((w, h), Image.Resampling.BOX)


def draw_text(mask: Image.Image, font, text: str, x: float, baseline: float, tracking: float):
    """Draw text on a supersampled mask; x / baseline / tracking are in output pixels."""
    d = ImageDraw.Draw(mask)
    for i, ch in enumerate(text):
        pen = font.getlength(text[:i + 1]) - font.getlength(ch)  # prefix width keeps kerning
        layer_x = x * SS + pen + i * tracking * SS
        d.text((layer_x, baseline * SS), ch, font=font, fill=255, anchor="ls")


def text_width(font, text: str, tracking: float) -> float:
    return font.getlength(text) / SS + tracking * len(text)


def scaled_alpha(mask: Image.Image, alpha: float) -> Image.Image:
    return mask.point([rhu(v * alpha) for v in range(256)])


def premultiply(img: Image.Image) -> bytes:
    """Straight-alpha RGBA image -> premultiplied RGBA bytes."""
    r, g, b, a = img.split()
    return Image.merge("RGBA", [ImageChops.multiply(c, a) for c in (r, g, b)] + [a]).tobytes()


def tint(mask: Image.Image, color) -> bytes:
    img = Image.new("RGBA", mask.size, color + (0,))
    img.putalpha(mask)
    return premultiply(img)


def resize_premul(img: Image.Image, size) -> Image.Image:
    """High-quality resize without dark fringes. Pillow premultiplies RGBA internally when resampling."""
    return img.resize(size, Image.Resampling.LANCZOS)


def render_emblem(path: str, crop_ratio: float, tw: int, th: int) -> bytes:
    src = Image.open(path).convert("RGBA")
    crop_h = max(1, min(src.height, int(src.height * crop_ratio)))
    src = src.crop((0, 0, src.width, crop_h))
    box = src.getchannel("A").point([255 if v > 12 else 0 for v in range(256)]).getbbox()
    if not box:
        sys.exit(f"Logo {path} is fully transparent")
    src = src.crop(box)
    scale = min((tw - 4) / src.width, (th - 4) / src.height)
    size = (max(1, rhu(src.width * scale)), max(1, rhu(src.height * scale)))
    canvas = Image.new("RGBA", (tw, th), (0, 0, 0, 0))
    canvas.paste(resize_premul(src, size), ((tw - size[0]) // 2, (th - size[1]) // 2))

    # Brushed platinum silver gradient (#F5F5F7 -> #D1D1D6 -> #8E8E93)
    stops = ((245.0, 245.0, 247.0), (209.0, 209.0, 214.0), (142.0, 142.0, 147.0))
    data, out = canvas.tobytes(), bytearray(tw * th * 4)
    for y in range(th):
        t = y / max(1, th - 1)
        lo, hi, k = (stops[0], stops[1], t / 0.55) if t < 0.55 else (stops[1], stops[2], (t - 0.55) / 0.45)
        grad = [a + (b - a) * k for a, b in zip(lo, hi)]
        for x in range(tw):
            o = (y * tw + x) * 4
            a = data[o + 3]
            if a == 0:
                continue
            lum = (0.299 * data[o] + 0.587 * data[o + 1] + 0.114 * data[o + 2]) / 255.0
            shade = 0.88 + 0.16 * lum
            for c in range(3):
                out[o + c] = min(255, rhu(min(255.0, grad[c] * shade) * a / 255.0))
            out[o + 3] = a
    return bytes(out)


def round_line(d: ImageDraw.ImageDraw, pts, width: float):
    """Polyline with round caps and joins, coordinates in output pixels."""
    p = [(x * SS, y * SS) for x, y in pts]
    r = width * SS / 2.0
    d.line(p, fill=255, width=rhu(width * SS))
    for x, y in p:
        d.ellipse((x - r, y - r, x + r, y + r), fill=255)


def render_bt_tag(fonts: Fonts, ssid: str, glyph_alpha: float, text_alpha: float, weight: int) -> bytes:
    w, h = BT_TAG_SIZE
    font, tracking = fonts.latin(14.0 * K, weight), 0.18 * K
    tw = text_width(font, ssid, tracking)
    total = 18.5 * K + tw
    if total > w:
        sys.exit(f'--ssid "{ssid}" is too wide for the {w} px name tag ({math.ceil(total)} px); use a shorter name')
    x0, cy = (w - total) / 2.0, h / 2.0
    asc, desc = (m / SS for m in font.getmetrics())

    icon = Image.new("L", (w * SS, h * SS), 0)
    sx, sy, oy = 12.0 * K / 14.0, 14.0 * K / 20.0, cy - 7.0 * K
    path = ((2.5, 5.5), (11.5, 14.0), (7.0, 18.2), (7.0, 1.8), (11.5, 6.0), (2.5, 14.5))
    round_line(ImageDraw.Draw(icon), [(x0 + x * sx, oy + y * sy) for x, y in path], 1.45 * K)
    text = Image.new("L", icon.size, 0)
    draw_text(text, font, ssid, x0 + 18.5 * K, cy + (asc - desc) * 0.48, tracking)
    return tint(ImageChops.lighter(scaled_alpha(downsample(icon, w, h), glyph_alpha),
                                   scaled_alpha(downsample(text, w, h), text_alpha)), WHITE)


def text_sprite(fonts: Fonts, text: str, size: float, weight: int, tracking: float, color=WHITE):
    font = fonts.latin(size, weight)
    asc, desc = (m / SS for m in font.getmetrics())
    w = max(4, math.ceil(text_width(font, text, tracking)) + 8)
    h = max(4, math.ceil(asc + desc) + 8)
    mask = Image.new("L", (w * SS, h * SS), 0)
    draw_text(mask, font, text, 4.0, h / 2.0 + (asc - desc) * 0.48, tracking)
    return w, h, tint(downsample(mask, w, h), color)


def plus_sprite(size: int):
    c = size / 2.0
    r = c - 1.0
    disc = Image.new("L", (size * SS, size * SS), 0)
    ImageDraw.Draw(disc).ellipse([(c - r) * SS, (c - r) * SS, (c + r) * SS, (c + r) * SS], fill=255)
    cross, arm = Image.new("L", disc.size, 0), r * 0.44
    d = ImageDraw.Draw(cross)
    round_line(d, ((c - arm, c), (c + arm, c)), 2.1 * K)
    round_line(d, ((c, c - arm), (c, c + arm)), 2.1 * K)
    # source-over of white on white: a = a1 + a2 * (1 - a1)
    a = ImageChops.screen(scaled_alpha(downsample(disc, size, size), 0.14),
                          scaled_alpha(downsample(cross, size, size), 0.92))
    return size, size, tint(a, WHITE)


def icon_sprite(img: Image.Image, n: int):
    return n, n, premultiply(resize_premul(img, (n, n)))


def build_assets(args, fonts: Fonts) -> bytes:
    cp = Image.open("assets/carplay_icon.png").convert("RGBA")
    aa = Image.open("assets/android_auto_icon.png").convert("RGBA")
    # Order must match enum AssetId in src/jolion_render.h
    sprites = [
        (240, 174, render_emblem(args.logo, args.crop_ratio, 240, 174)),
        (*BT_TAG_SIZE, render_bt_tag(fonts, args.ssid, 0.42, 0.46, REGULAR)),
        (*BT_TAG_SIZE, render_bt_tag(fonts, args.ssid, 0.85, 0.90, MEDIUM)),
        icon_sprite(cp, 64), icon_sprite(cp, 55),
        icon_sprite(aa, 61), icon_sprite(aa, 52),
        plus_sprite(52), plus_sprite(46),
        text_sprite(fonts, "Connect Other Device", 20.5 * K, MEDIUM, -0.25 * K),
        text_sprite(fonts, "Waiting for Pairing", 21.0 * K, SEMIBOLD, -0.25 * K),
        text_sprite(fonts, "Not Found", 14.5 * K, REGULAR, 0.0),
        text_sprite(fonts, "CarPlay", 26.0 * K, SEMIBOLD, -0.6 * K),
        text_sprite(fonts, "Android Auto", 26.0 * K, SEMIBOLD, -0.6 * K),
        icon_sprite(cp, 78), icon_sprite(aa, 73),
        text_sprite(fonts, "Tap to Remove", 15.5 * K, MEDIUM, 0.0, RED),
        (4, 4, bytes(64)),  # slot 17 reserved
    ]
    out, off = bytearray(b"RXAS" + struct.pack("<I", len(sprites))), 8 + len(sprites) * 12
    for w, h, px in sprites:
        assert len(px) == w * h * 4
        out += struct.pack("<IHHI", off, w, h, len(px))
        off += len(px)
    for s in sprites:
        out += s[2]
    return bytes(out)


def build_font(fonts: Fonts):
    cps = set(range(0x20, 0x7F)) | {0xA0, 0xB7, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026}
    for lo, hi in ((0x3000, 0x301F), (0x3041, 0x3096), (0x30A1, 0x30FC), (0xFF01, 0xFF5E)):
        cps |= set(range(lo, hi + 1))
    size, box, base = 21.5 * K, 52, 38
    latin, cjk = fonts.latin(size, SEMIBOLD), fonts.cjk(size)
    glyphs = []
    for cp in sorted(cps):
        font, ch = (cjk if cp >= 0x3000 else latin), chr(cp)
        adv = max(1, min(72, rhu(font.getlength(ch) / SS)))
        mask = Image.new("L", (box * SS, box * SS), 0)
        draw_text(mask, font, ch, 6.0, base, 0.0)
        mask = downsample(mask, box, box)
        bb = mask.point([255 if v >= 8 else 0 for v in range(256)]).getbbox()
        if not bb:
            glyphs.append((cp, 0, 0, 0, 0, adv, b""))
            continue
        px = [min(15, (v + 8) >> 4) for v in mask.crop(bb).tobytes()]
        px += [0] * (len(px) & 1)
        packed = bytes((px[i] << 4) | px[i + 1] for i in range(0, len(px), 2))
        glyphs.append((cp, bb[0] - 6, bb[1] - base, bb[2] - bb[0], bb[3] - bb[1], adv, packed))
    out, off = bytearray(b"RXFN" + struct.pack("<IHH", len(glyphs), 41, 32)), 12 + len(glyphs) * 16
    for cp, xo, yo, w, h, adv, packed in glyphs:
        out += struct.pack("<IIhhBBBB", cp, off, xo, yo, w, h, adv, 0)
        off += len(packed)
    for g in glyphs:
        out += g[6]
    return bytes(out), len(glyphs)


def main():
    ap = argparse.ArgumentParser(description="Build Jolion 1920x720 on-device assets without macOS")
    ap.add_argument("--ssid", default="Haval-wireless", help="Bluetooth / Wi-Fi label shown under the brand emblem")
    ap.add_argument("--logo", default="assets/haval_emblem.png", help="Brand emblem image (PNG)")
    ap.add_argument("--crop-ratio", type=float, default=1.0, help="Top fraction of the logo to keep (1.0 = all)")
    ap.add_argument("--out", default="build/assets", help="Output directory")
    ap.add_argument("--font", help="Latin font file (default: installed Inter)")
    ap.add_argument("--cjk-font", help="Kana / fullwidth font file (default: installed Noto Sans CJK)")
    args = ap.parse_args()

    fonts = Fonts(args.font, args.cjk_font)
    os.makedirs(args.out, exist_ok=True)
    assets = build_assets(args, fonts)
    font, count = build_font(fonts)
    for name, data, what in (("jolion_assets.bin", assets, "18 sprites"), ("jolion_font.bin", font, f"{count} glyphs")):
        path = os.path.join(args.out, name)
        with open(path, "wb") as f:
            f.write(data)
        print(f"Wrote {path}: {len(data)} bytes ({what})")


if __name__ == "__main__":
    main()
