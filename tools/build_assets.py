#!/usr/bin/env python3
"""
Build the on-device menu assets without macOS: a Linux port of profiles/*/scripts/build_assets.swift.

Run it from a profile directory, with the same flags as the Swift script:
  cd profiles/lexus-rx350-2021-us
  python3 ../../tools/build_assets.py --lang en --ssid "Lexus-wireless"

It writes the same two files in the same binary format (RGBA sprites + 4-bit glyph atlas). The Swift script draws text
with Apple's San Francisco / PingFang SC, which only exist on macOS; this one uses Inter and Noto Sans CJK SC (both SIL
OFL), so text looks slightly different and the files are not byte-identical to a macOS build. The glyph atlas also has
two extra characters, U+30FB and U+30FC (katakana middle dot and long vowel mark).

Requires Python 3.9+, Pillow >= 10.1, Inter, Noto Sans CJK, fontconfig (finds the fonts), rsvg-convert (SVG logos only):
  Arch:                          pacman -S python-pillow inter-font noto-fonts-cjk fontconfig librsvg
  Debian 13+ / Ubuntu 24.04+:    apt install python3-pil fonts-inter fonts-noto-cjk-extra fontconfig librsvg2-bin
  Older Debian / Ubuntu:         the same packages, but Pillow from pip in a venv (the packaged one is too old)
Or pass font files with --font / --cjk-font. Use variable fonts there: a static file has only one weight.
"""
import argparse
import functools
import io
import math
import os
import struct
import subprocess
import sys

import PIL
from PIL import Image, ImageChops, ImageDraw, ImageFont

SS = 8  # supersampling factor for text and vector shapes
REGULAR, MEDIUM, SEMIBOLD = 400, 500, 600
# The same weights on fontconfig's scale. Noto Sans CJK has no SemiBold, so Bold (200) stands in for it.
FC_WEIGHT = {REGULAR: 80, MEDIUM: 100, SEMIBOLD: 180}
FC_WEIGHT_CJK = {REGULAR: 80, MEDIUM: 100, SEMIBOLD: 200}
CJK_SCALE = 0.94  # macOS sets PingFang slightly smaller than the Latin text; this matches its glyph advances
WHITE, RED = (255, 255, 255), (255, 69, 58)

# Sizes are the ones in each profile's build_assets.swift. When porting to a new screen, change both.
PROFILES = {
    "lexus-rx350-2021-us": {
        "ssid": "Lexus-wireless", "logo": "assets/lexus_emblem.png", "crop_ratio": 0.60, "out": "build/assets",
        "assets_file": "rx350_assets.bin", "font_file": "rx350_font.bin", "assets_magic": b"RXAS", "font_magic": b"RXFN",
        "emblem": (174, 126), "emblem_silver": True,
        "tag": {"size": (180, 24), "font": 14.0, "kern": 0.18, "icon": (12.0, 14.0), "gap": 6.5, "stroke": 1.45,
                "normal": (0.42, 0.46), "active": (0.85, 0.90)},
        "icons": (44, 38, 42, 36), "plus": (36, 32), "plus_stroke": 2.1, "big_icons": (54, 50),
        "labels": {"add": (20.5, -0.25), "pair": (21.0, -0.25), "timeout": 14.5, "brand": (26.0, -0.6), "delete": 15.5},
        "delete_text": {"zh": "再点移除", "en": "Tap to Remove"},
        "reserved_slot": True,
        "glyph": {"font": 21.5, "box": 36, "baseline": 26, "max_advance": 50, "line": (28, 22)},
    },
    "mazda-cx5-2023-us": {
        "ssid": "Mazda-wireless", "logo": "assets/mazda_clean.svg", "crop_ratio": 1.0, "out": "build/v4_assets",
        "assets_file": "mazda_assets_v4.bin", "font_file": "mazda_font_v4.bin",
        "assets_magic": b"MZAS", "font_magic": b"MZFN",
        "emblem": (184, 184), "emblem_silver": False,
        "tag": {"size": (200, 26), "font": 15.0, "kern": 0.22, "icon": (13.0, 15.0), "gap": 7.0, "stroke": 1.55,
                "normal": (0.42, 0.46), "active": (0.82, 0.88)},
        "icons": (48, 42, 46, 40), "plus": (38, 34), "plus_stroke": 2.2, "big_icons": (60, 56),
        "labels": {"add": (23.0, -0.3), "pair": (24.0, -0.3), "timeout": 16.0, "brand": (30.0, -0.7), "delete": 17.5},
        "delete_text": {"zh": "再按移除", "en": "Press to Remove"},
        "reserved_slot": False,
        "glyph": {"font": 25.0, "box": 40, "baseline": 30, "max_advance": 60, "line": (32, 25)},
    },
}
TEXT = {
    "zh": {"add": "连接其他设备", "pair": "等待新设备配对", "timeout": "未找到设备"},
    "en": {"add": "Connect Other Device", "pair": "Waiting for Pairing", "timeout": "Not Found"},
}


@functools.lru_cache(maxsize=None)  # print each warning once
def warn(msg: str):
    print(f"Warning: {msg}", file=sys.stderr)


def fc_match(family: str, weight: int):
    """(path, face index) of an installed font, or None if fontconfig only offers a different family."""
    try:
        out = subprocess.run(["fc-match", "-f", "%{family}\t%{file}\t%{index}\t%{weight}",
                              f"{family}:weight={weight}:slant=0:width=100"],
                             capture_output=True, text=True, check=True).stdout
    except FileNotFoundError:
        sys.exit("fc-match not found: install fontconfig, or pass both --font and --cjk-font")
    except subprocess.CalledProcessError:
        return None
    if not out:
        return None  # no fonts installed at all
    families, path, index, found = out.split("\t")
    if family not in families.split(","):
        return None
    if found.isdigit() and int(found) != weight:  # a variable font reports the weight asked for, or a range
        warn(f"{family} is not installed in the right weight, so some text will look too light or too heavy "
             f"(using {path})")
    # For variable fonts the high 16 bits hold the named instance; only the face index matters here.
    return path, int(index) & 0xFFFF


def sc_face(path: str):
    """Pick the Simplified Chinese face when --cjk-font is a .ttc collection."""
    for index in range(64):
        try:
            if ImageFont.truetype(path, 16, index=index).getname()[0].endswith(" SC"):
                return path, index
        except OSError:
            break
    return path, 0


class Fonts:
    def __init__(self, latin_file, cjk_file):
        self.latin_file, self.cjk_file = latin_file, cjk_file
        self.cache, self.checked = {}, {}

    def _find(self, cjk: bool, weight: int):
        if cjk:
            src = sc_face(self.cjk_file) if self.cjk_file else fc_match("Noto Sans CJK SC", FC_WEIGHT_CJK[weight])
            name, flag = "Noto Sans CJK SC", "--cjk-font"
        else:
            src = (self.latin_file, 0) if self.latin_file else (
                fc_match("Inter Variable", FC_WEIGHT[weight]) or fc_match("Inter", FC_WEIGHT[weight]))
            name, flag = "Inter", "--font"
        if not src:
            sys.exit(f"{name} font not found: install it (see the header of this script) or pass {flag} FILE")
        return src

    def get(self, ch: str, size: float, weight: int):
        cjk = ord(ch) >= 0x2E80
        key = (cjk, size, weight)
        if key not in self.cache:
            path, index = self._find(cjk, weight)
            try:
                # Basic layout keeps the output independent of whether libraqm is installed.
                f = ImageFont.truetype(path, size * SS * (CJK_SCALE if cjk else 1), index=index, layout_engine=ImageFont.Layout.BASIC)
            except OSError as e:
                sys.exit(f"Cannot open font {path}: {e}")
            try:
                axes = f.get_variation_axes()
            except OSError:
                axes = []  # static font: the file itself has the weight
            if axes:
                want = {"weight": weight, "optical size": size}
                values = []
                for a in axes:
                    name = a["name"].decode() if isinstance(a["name"], bytes) else str(a["name"])
                    values.append(min(a["maximum"], max(a["minimum"], want.get(name.lower(), a["default"]))))
                f.set_variation_by_axes(values)
            elif path in (self.latin_file, self.cjk_file):
                warn(f"{path} is not a variable font, so all its text gets the same weight")
            missing = f.getmask("\U0010FFFF")
            self.cache[key] = f, (missing.size, bytes(missing))
        font, missing = self.cache[key]
        if ch not in self.checked.setdefault(key, set()):
            mask = font.getmask(ch) if ch.isprintable() or ch in "\u00a0\u3000" else None
            if mask is None or (mask.size, bytes(mask)) == missing:
                sys.exit(f"Cannot draw U+{ord(ch):04X} ({ch!r}): {' '.join(font.getname())} has no such character")
            self.checked[key].add(ch)
        return font

    def width(self, text: str, size: float, weight: int, kern: float) -> float:
        return sum(self.get(c, size, weight).getlength(c) / SS + kern for c in text)

    def metrics(self, size: float, weight: int):
        """Ascent and descent of the Latin font. Used for Chinese too: Noto's taller metrics would push text down."""
        return tuple(m / SS for m in self.get("x", size, weight).getmetrics())

    def draw(self, mask, text: str, x: float, baseline: float, size: float, weight: int, kern: float):
        """Draw on a supersampled mask; x, baseline and kern are in output pixels."""
        d = ImageDraw.Draw(mask)
        for c in text:
            font = self.get(c, size, weight)
            d.text((x * SS, baseline * SS), c, font=font, fill=255, anchor="ls")
            x += font.getlength(c) / SS + kern


def rhu(v: float) -> int:
    """Round half up, like Swift's round() for v >= 0 (Python rounds half to even)."""
    return int(math.floor(v + 0.5))


def big_mask(w: int, h: int):
    return Image.new("L", (w * SS, h * SS), 0)


def downsample(mask):
    return mask.resize((mask.width // SS, mask.height // SS), Image.Resampling.BOX)


def scaled(mask, alpha: float):
    return mask.point([rhu(v * alpha) for v in range(256)])


def premultiply(img) -> bytes:
    r, g, b, a = img.split()
    return Image.merge("RGBA", [ImageChops.multiply(c, a) for c in (r, g, b)] + [a]).tobytes()


def tint(mask, color) -> bytes:
    img = Image.new("RGBA", mask.size, color + (0,))
    img.putalpha(mask)
    return premultiply(img)


def load_image(path: str, svg_width: int = 0):
    try:
        if path.lower().endswith(".svg"):
            png = subprocess.run(["rsvg-convert", "--keep-aspect-ratio", "--width", str(svg_width), path],
                                 capture_output=True, check=True).stdout
            return Image.open(io.BytesIO(png)).convert("RGBA")
        return Image.open(path).convert("RGBA")
    except FileNotFoundError as e:
        sys.exit("SVG logos need rsvg-convert (see the header of this script)" if e.filename == "rsvg-convert"
                 else f"Image not found: {path} (run this from a profile directory)")
    except subprocess.CalledProcessError as e:
        sys.exit(f"Cannot render {path}: {e.stderr.decode(errors='replace').strip()}")
    except OSError as e:
        sys.exit(f"Cannot read image {path}: {e}")


def fit(img, w: int, h: int, margin: int):
    """Scale to fit, centred on a transparent w x h canvas. Pillow resamples RGBA premultiplied, so no dark fringes."""
    scale = min((w - margin) / img.width, (h - margin) / img.height)
    size = (max(1, rhu(img.width * scale)), max(1, rhu(img.height * scale)))
    canvas = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    canvas.paste(img.resize(size, Image.Resampling.LANCZOS), ((w - size[0]) // 2, (h - size[1]) // 2))
    return canvas


def emblem(path: str, crop_ratio: float, w: int, h: int, silver: bool):
    src = load_image(path, svg_width=w * 4)
    src = src.crop((0, 0, src.width, max(1, int(src.height * crop_ratio))))
    box = src.getchannel("A").point([255 if v > 12 else 0 for v in range(256)]).getbbox()
    if not box:
        sys.exit(f"Logo {path} is fully transparent in the part that is kept")
    if not silver:  # the logo file already has its final colours and margins
        return w, h, premultiply(fit(src, w, h, 0))
    data, out = fit(src.crop(box), w, h, 4).tobytes(), bytearray(w * h * 4)
    # Brushed platinum silver gradient (#F5F5F7 -> #D1D1D6 -> #8E8E93)
    top, mid, low = (245.0, 245.0, 247.0), (209.0, 209.0, 214.0), (142.0, 142.0, 147.0)
    for y in range(h):
        t = y / max(1, h - 1)
        a, b, k = (top, mid, t / 0.55) if t < 0.55 else (mid, low, (t - 0.55) / 0.45)
        grad = [p + (q - p) * k for p, q in zip(a, b)]
        for o in range(y * w * 4, (y + 1) * w * 4, 4):
            alpha = data[o + 3]
            shade = 0.88 + 0.16 * (0.299 * data[o] + 0.587 * data[o + 1] + 0.114 * data[o + 2]) / 255.0
            for c in range(3):
                out[o + c] = rhu(min(255.0, grad[c] * shade) * alpha / 255.0)
            out[o + 3] = alpha
    return w, h, bytes(out)


def round_line(mask, pts, width: float):
    """Polyline with round caps and joins; coordinates in output pixels."""
    d, p, r = ImageDraw.Draw(mask), [(x * SS, y * SS) for x, y in pts], width * SS / 2.0
    d.line(p, fill=255, width=rhu(width * SS))
    for x, y in p:
        d.ellipse((x - r, y - r, x + r, y + r), fill=255)


def bt_tag(fonts: Fonts, ssid: str, t: dict, alphas, weight: int):
    (w, h), (iw, ih) = t["size"], t["icon"]
    total = iw + t["gap"] + fonts.width(ssid, t["font"], weight, t["kern"])
    if total > w:
        sys.exit(f'--ssid "{ssid}" is too wide for the name tag ({math.ceil(total)} px, limit {w}): use a shorter name')
    x0, cy = (w - total) / 2.0, h / 2.0
    icon, text = big_mask(w, h), big_mask(w, h)
    rune = ((2.5, 5.5), (11.5, 14.0), (7.0, 18.2), (7.0, 1.8), (11.5, 6.0), (2.5, 14.5))  # on a 14 x 20 grid
    round_line(icon, [(x0 + x * iw / 14.0, cy - ih / 2.0 + y * ih / 20.0) for x, y in rune], t["stroke"])
    asc, desc = fonts.metrics(t["font"], weight)
    fonts.draw(text, ssid, x0 + iw + t["gap"], cy + (asc - desc) * 0.48, t["font"], weight, t["kern"])
    return w, h, tint(ImageChops.lighter(scaled(downsample(icon), alphas[0]), scaled(downsample(text), alphas[1])), WHITE)


def label(fonts: Fonts, text: str, size: float, weight: int, kern: float = 0.0, color=WHITE):
    asc, desc = fonts.metrics(size, weight)
    w, h = math.ceil(fonts.width(text, size, weight, kern)) + 8, math.ceil(asc + desc) + 8
    mask = big_mask(w, h)
    fonts.draw(mask, text, 4.0, h / 2.0 + (asc - desc) * 0.48, size, weight, kern)
    return w, h, tint(downsample(mask), color)


def plus(size: int, stroke: float):
    c = size / 2.0
    r = c - 1.0
    arm = r * 0.44
    disc, cross = big_mask(size, size), big_mask(size, size)
    ImageDraw.Draw(disc).ellipse([(c - r) * SS, (c - r) * SS, (c + r) * SS, (c + r) * SS], fill=255)
    round_line(cross, ((c - arm, c), (c + arm, c)), stroke)
    round_line(cross, ((c, c - arm), (c, c + arm)), stroke)
    # White over white: a = a1 + a2 * (1 - a1), which is what "screen" computes
    return size, size, tint(ImageChops.screen(scaled(downsample(disc), 0.14), scaled(downsample(cross), 0.92)), WHITE)


def build_assets(p: dict, args, fonts: Fonts):
    cp, aa = load_image("assets/carplay_icon.png"), load_image("assets/android_auto_icon.png")
    text, lb = TEXT[args.lang], p["labels"]

    def icon(img, n):
        return n, n, premultiply(img.resize((n, n), Image.Resampling.LANCZOS))

    # The order must match enum AssetId in the profile's render header
    sprites = [
        emblem(args.logo, args.crop_ratio, *p["emblem"], p["emblem_silver"]),
        bt_tag(fonts, args.ssid, p["tag"], p["tag"]["normal"], REGULAR),
        bt_tag(fonts, args.ssid, p["tag"], p["tag"]["active"], MEDIUM),
        icon(cp, p["icons"][0]), icon(cp, p["icons"][1]), icon(aa, p["icons"][2]), icon(aa, p["icons"][3]),
        plus(p["plus"][0], p["plus_stroke"]), plus(p["plus"][1], p["plus_stroke"]),
        label(fonts, text["add"], lb["add"][0], MEDIUM, lb["add"][1]),
        label(fonts, text["pair"], lb["pair"][0], SEMIBOLD, lb["pair"][1]),
        label(fonts, text["timeout"], lb["timeout"], REGULAR),
        label(fonts, "CarPlay", lb["brand"][0], SEMIBOLD, lb["brand"][1]),
        label(fonts, "Android Auto", lb["brand"][0], SEMIBOLD, lb["brand"][1]),
        icon(cp, p["big_icons"][0]), icon(aa, p["big_icons"][1]),
        label(fonts, p["delete_text"][args.lang], lb["delete"], MEDIUM, color=RED),
    ]
    if p["reserved_slot"]:
        sprites.append((4, 4, bytes(64)))
    out, off = bytearray(p["assets_magic"] + struct.pack("<I", len(sprites))), 8 + len(sprites) * 12
    for w, h, px in sprites:
        out += struct.pack("<IHHI", off, w, h, len(px))
        off += len(px)
    return bytes(out) + b"".join(s[2] for s in sprites), len(sprites)


def codepoints(include_cjk: bool):
    cps = set(range(0x20, 0x7F)) | {0xA0, 0xB7, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026}
    # 0x30FB-0x30FC (middle dot, long vowel mark) are not in the Swift script; many katakana names use them
    for lo, hi in ((0x3000, 0x301F), (0x3041, 0x3096), (0x30A1, 0x30FC), (0xFF01, 0xFF5E)):
        cps |= set(range(lo, hi + 1))
    if include_cjk:  # GB2312 level 1: 3755 common Chinese characters
        for row in range(0xB0, 0xD8):
            for col in range(0xA1, 0xFA if row == 0xD7 else 0xFF):
                cps.add(ord(bytes((row, col)).decode("gb2312")))
    return sorted(cps)


def build_font(p: dict, include_cjk: bool, fonts: Fonts):
    g, glyphs = p["glyph"], []
    for cp in codepoints(include_cjk):
        ch = chr(cp)
        adv = max(1, min(g["max_advance"], rhu(fonts.width(ch, g["font"], SEMIBOLD, 0.0))))
        mask = big_mask(g["box"], g["box"])
        fonts.draw(mask, ch, 4.0, g["baseline"], g["font"], SEMIBOLD, 0.0)
        mask = downsample(mask)
        box = mask.point([255 if v >= 8 else 0 for v in range(256)]).getbbox()
        if not box:
            glyphs.append((cp, 0, 0, 0, 0, adv, b""))
            continue
        px = [min(15, (v + 8) >> 4) for v in mask.crop(box).tobytes()]
        px += [0] * (len(px) & 1)
        packed = bytes(px[i] << 4 | px[i + 1] for i in range(0, len(px), 2))
        glyphs.append((cp, box[0] - 4, box[1] - g["baseline"], box[2] - box[0], box[3] - box[1], adv, packed))
    out, off = bytearray(p["font_magic"] + struct.pack("<IHH", len(glyphs), *g["line"])), 12 + len(glyphs) * 16
    for cp, xoff, yoff, w, h, adv, packed in glyphs:
        out += struct.pack("<IIhhBBBB", cp, off, xoff, yoff, w, h, adv, 0)
        off += len(packed)
    return bytes(out) + b"".join(x[6] for x in glyphs), len(glyphs)


def ratio(s: str) -> float:
    v = float(s)
    if not 0.0 < v <= 1.0:
        raise argparse.ArgumentTypeError("must be greater than 0 and at most 1")
    return v


def main():
    here = os.path.basename(os.getcwd())
    ap = argparse.ArgumentParser(description="Build on-device menu assets without macOS (run from a profile directory)")
    ap.add_argument("--profile", choices=sorted(PROFILES), default=here if here in PROFILES else None,
                    help="size preset to use if the profile directory was renamed or copied")
    ap.add_argument("--ssid", help="Bluetooth / Wi-Fi label shown under the brand emblem")
    ap.add_argument("--logo", help="brand emblem image (PNG or SVG)")
    ap.add_argument("--crop-ratio", type=ratio, help="top fraction of the logo to keep: 1.0 = all (default: 0.6 for Lexus, 1.0 for Mazda)")
    ap.add_argument("--lang", type=str.lower, choices=("zh", "en"), default="zh", help="menu language (default: zh)")
    ap.add_argument("--no-cjk", action="store_true", help="leave Chinese characters out of the glyph atlas")
    ap.add_argument("--out", help="output directory")
    ap.add_argument("--font", help="Latin font file (default: the installed Inter)")
    ap.add_argument("--cjk-font", help="Chinese / kana font file (default: the installed Noto Sans CJK SC)")
    args = ap.parse_args()
    if not args.profile:
        ap.error("run this from a profile directory (and pass --profile if it was renamed or copied)")
    p = PROFILES[args.profile]
    for name in ("ssid", "logo", "crop_ratio", "out"):
        if getattr(args, name) is None:
            setattr(args, name, p[name])

    if not args.ssid.strip():
        ap.error("--ssid is empty")
    if tuple(int(v) for v in PIL.__version__.split(".")[:2]) < (10, 1):
        sys.exit(f"Pillow 10.1 or newer is required (found {PIL.__version__}): install it with pip in a venv")

    fonts = Fonts(args.font, args.cjk_font)
    assets, sprite_count = build_assets(p, args, fonts)
    font, glyph_count = build_font(p, not args.no_cjk, fonts)
    try:
        os.makedirs(args.out, exist_ok=True)
        for name, data, what in ((p["assets_file"], assets, f"{sprite_count} sprites, lang={args.lang}, ssid={args.ssid}"),
                                 (p["font_file"], font, f"{glyph_count} glyphs")):
            path = os.path.join(args.out, name)
            with open(path, "wb") as f:
                f.write(data)
            print(f"Wrote {path}: {len(data)} bytes ({what})")
    except OSError as e:
        sys.exit(f"Cannot write to {args.out}: {e}")


if __name__ == "__main__":
    main()
