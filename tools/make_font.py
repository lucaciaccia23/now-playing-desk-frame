"""Turn a TTF into antialiased 4-bit glyph bitmaps the firmware can blit.

    python tools/make_font.py

U8g2 fonts are 1-bit, so their curves look jagged. Rendering here gives smooth
text without a TTF parser or a full font in flash. The typeface is Inter.
"""

import os
import sys
import unicodedata

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FONTS = os.path.join(ROOT, "assets", "fonts")
OUT_H = os.path.join(ROOT, "include", "font_aa.h")
OUT_C = os.path.join(ROOT, "src", "font_aa.cpp")

# Which glyphs to ship. Spotify titles are full of accents and curly quotes.
RANGES = [
    (0x0020, 0x007E),   # ASCII printable
    (0x00A0, 0x00FF),   # Latin-1 supplement
    (0x0100, 0x017F),   # Latin Extended-A
]
EXTRA = [
    0x2013, 0x2014,                 # en dash, em dash
    0x2018, 0x2019,                 # curly single quotes
    0x201C, 0x201D,                 # curly double quotes
    0x2026,                         # ellipsis
    0x00D7,                         # multiplication sign, used as "x" in titles
    0x2122,                         # trade mark
]

# (C identifier, font spec, cap height in pixels). A spec is a path, optionally
# with #Bold or #opsz=16,wght=700 to pick from a variable font. opsz 16 is the
# lowest that gives the bold title 19px capitals.
INTER = os.path.join(FONTS, "InterVariable.ttf")
FACES = [
    ("FONT_AA_TITLE",  INTER + "#opsz=16,wght=700", 19),
    ("FONT_AA_ARTIST", INTER + "#opsz=14,wght=350", 14),
]

# Pillow reports a variable font's axes by name, not by tag, so map the
# registered names back to the tags a spec uses.
AXIS_TAGS = {"Weight": "wght", "Width": "wdth", "Optical size": "opsz",
             "Optical Size": "opsz", "Slant": "slnt", "Italic": "ital"}

def parse_spec(spec):
    """Split 'path#Instance' into (path, instance or None)."""
    if "#" in spec:
        path, inst = spec.rsplit("#", 1)
        return path, inst
    return spec, None

def apply_instance(font, instance):
    """Select a named instance or axis values of a variable font, if given."""
    if not instance:
        return
    if "=" not in instance:
        font.set_variation_by_name(instance)
        return
    want = {}
    for part in instance.split(","):
        tag, val = part.split("=")
        want[tag.strip()] = float(val)
    values = []
    for axis in font.get_variation_axes():
        name = axis["name"]
        if isinstance(name, bytes):
            name = name.decode("utf-8", "replace")
        values.append(want.pop(AXIS_TAGS.get(name, name), axis["default"]))
    if want:
        sys.exit("font has no axis named %s" % ", ".join(sorted(want)))
    font.set_variation_by_axes(values)

def size_for_cap(path, instance, cap_px):
    """Find the pixel size whose capital H is exactly cap_px tall.

    Hinting rounds to whole pixels, so several sizes can match. This takes the
    one nearest the font's true proportions, measured at 1000px.
    """
    big = ImageFont.truetype(path, 1000)
    apply_instance(big, instance)
    box = big.getbbox("H", anchor="ls")
    ideal = cap_px * 1000.0 / (box[3] - box[1])

    best, hits = None, []
    for px in range(cap_px, cap_px * 4):
        f = ImageFont.truetype(path, px)
        apply_instance(f, instance)
        box = f.getbbox("H", anchor="ls")          # y is negative above baseline
        h = box[3] - box[1]
        if best is None or abs(h - cap_px) < abs(best[1] - cap_px):
            best = (px, h, f)
        if h == cap_px:
            hits.append((abs(px - ideal), px, f))
        if h > cap_px:
            break
    if hits:
        _, px, f = min(hits, key=lambda hit: (hit[0], hit[1]))
        return px, f
    px, h, f = best
    if h != cap_px:
        print("  note: closest cap height is %d, wanted %d" % (h, cap_px))
    return px, f

def notdef_signature(font):
    """What this font draws for a character it lacks. U+0378 is unassigned.

    Missing glyphs are left out, so textaa.cpp draws '?' instead of a box.
    """
    ch = chr(0x0378)
    return font.getbbox(ch, anchor="ls"), bytes(font.getmask(ch))

def render(font, ch):
    """Return (advance_q4, bx, by, w, h, nibbles) for one character.

    The advance is in quarter pixels, so rounding does not add up along a line.
    """
    advance_q4 = int(round(font.getlength(ch) * 4))

    box = font.getbbox(ch, anchor="ls")
    x0, y0, x1, y1 = box
    w, h = x1 - x0, y1 - y0
    if w <= 0 or h <= 0:                            # space and friends
        return advance_q4, 0, 0, 0, 0, b""

    img = Image.new("L", (w, h), 0)
    # Shift by the box origin so the ink lands exactly in the crop.
    ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")

    data = bytearray()
    px = img.load()
    for row in range(h):
        acc, have = 0, 0
        for col in range(w):
            nib = (px[col, row] * 15 + 127) // 255  # 0..255 -> 0..15, rounded
            acc = (acc << 4) | nib
            have += 1
            if have == 2:
                data.append(acc)
                acc, have = 0, 0
        if have:                                     # odd width, pad the row
            data.append(acc << 4)
    return advance_q4, x0, -y0, w, h, bytes(data)

def main():
    # Options to try another typeface: --title SPEC, --artist SPEC, --out-c FILE
    # and --out-h FILE.
    faces_spec = list(FACES)
    out_c, out_h = OUT_C, OUT_H
    argv = sys.argv[1:]
    for i in range(0, len(argv) - 1, 2):
        flag, val = argv[i], argv[i + 1]
        if   flag == "--title":  faces_spec[0] = (faces_spec[0][0], val, faces_spec[0][2])
        elif flag == "--artist": faces_spec[1] = (faces_spec[1][0], val, faces_spec[1][2])
        elif flag == "--out-c":  out_c = val
        elif flag == "--out-h":  out_h = val
        else: sys.exit("unknown option: %s" % flag)

    codepoints = []
    for lo, hi in RANGES:
        codepoints.extend(range(lo, hi + 1))
    codepoints.extend(EXTRA)
    codepoints = sorted(set(codepoints))

    faces = []
    for ident, spec, cap in faces_spec:
        path, instance = parse_spec(spec)
        if not os.path.exists(path):
            sys.exit("font not found: %s" % path)
        px, font = size_for_cap(path, instance, cap)
        print("%s: %s %s %dpx -> cap %d"
              % (ident, os.path.basename(path), instance or "", px, cap))

        glyphs, blob = [], bytearray()
        skipped = 0
        missing = []
        notdef = notdef_signature(font)
        for cp in codepoints:
            ch = chr(cp)
            if unicodedata.category(ch) in ("Cc", "Cf", "Cs", "Co", "Cn"):
                skipped += 1
                continue
            if (font.getbbox(ch, anchor="ls"), bytes(font.getmask(ch))) == notdef:
                missing.append(cp)
                continue
            adv, bx, by, w, h, data = render(font, ch)
            glyphs.append((cp, adv, bx, by, w, h, len(blob)))
            blob.extend(data)

        asc = max((g[3] for g in glyphs), default=cap)
        desc = max((g[5] - g[3] for g in glyphs), default=0)
        faces.append((ident, glyphs, bytes(blob), cap, asc, desc))
        print("  %d glyphs, %d bytes of coverage data (%d skipped)"
              % (len(glyphs), len(blob), skipped))
        if missing:
            print("  not in this font, so drawn as '?': %s"
                  % " ".join("U+%04X" % cp for cp in missing))

    with open(out_h, "w", encoding="utf-8", newline="\n") as f:
        f.write(HEADER)

    with open(out_c, "w", encoding="utf-8", newline="\n") as f:
        f.write('// Generated by tools/make_font.py. Do not edit.\n')
        f.write('// Typeface: %s / %s\n\n'
                % (os.path.basename(faces_spec[0][1]),
                   os.path.basename(faces_spec[1][1])))
        f.write('#include "font_aa.h"\n\n')
        total = 0
        for ident, glyphs, blob, cap, asc, desc in faces:
            lower = ident.lower()
            f.write("static const uint8_t %s_bits[] = {\n" % lower)
            for i in range(0, len(blob), 16):
                f.write("  " + "".join("0x%02x," % b for b in blob[i:i + 16]) + "\n")
            f.write("};\n\n")

            f.write("static const AaGlyph %s_glyphs[] = {\n" % lower)
            for cp, adv, bx, by, w, h, off in glyphs:
                f.write("  {0x%04x,%d,%d,%d,%d,%d,%d},\n"
                        % (cp, adv, bx, by, w, h, off))
            f.write("};\n\n")

            f.write("const AaFont %s = {\n"
                    "  %s_glyphs, sizeof(%s_glyphs)/sizeof(AaGlyph),\n"
                    "  %s_bits, %d, %d, %d\n};\n\n"
                    % (ident, lower, lower, lower, cap, asc, desc))
            total += len(blob) + len(glyphs) * 12

    print("\nwrote %s and %s (~%d bytes of flash)" % (out_h, out_c, total))

HEADER = '''// Generated by tools/make_font.py. Do not edit.
//
// Antialiased text. See tools/make_font.py for why this exists rather than
// using the U8g2 bitmap fonts, which are 1-bit and visibly blocky at the
// sizes this frame uses.
//
// Typeface is whatever tools/make_font.py was last run with; see the banner
// at the top of the generated file. The default is Inter, which is under the
// SIL Open Font License, and assets/fonts/Inter-OFL.txt must ship with the
// source.
#pragma once
#include <stdint.h>
#include <stddef.h>

struct AaGlyph {
  uint16_t cp;       // Unicode code point
  uint16_t advance;  // pen movement in QUARTER pixels
  int8_t   bx;       // ink left, relative to the pen
  int8_t   by;       // ink top, measured UP from the baseline
  uint8_t  w, h;     // ink size in pixels
  uint32_t off;      // byte offset into bits[]
};

// Coverage is 4 bits per pixel, two pixels per byte, high nibble first, and
// every row starts on a byte boundary.
struct AaFont {
  const AaGlyph *glyphs;
  uint16_t       count;
  const uint8_t *bits;
  uint8_t        cap;      // height of a capital H
  uint8_t        ascent;   // tallest ink above the baseline
  uint8_t        descent;  // deepest ink below it
};

extern const AaFont FONT_AA_TITLE;
extern const AaFont FONT_AA_ARTIST;
'''

if __name__ == "__main__":
    main()
