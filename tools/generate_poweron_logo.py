#!/usr/bin/env python3
"""
Generate a custom power-on splash logo (HRV shield + a callsign) for the
UV-K6/K63 firmware and patch it into src/Common/BitMap.c as `logoHrv[]`.

Layout (128x64, paged/1bpp -- see "Bitmap byte format" in CLAUDE.md):
  - The shield is centered at x = 128/3 (left third of the screen).
    The callsign is centered between the shield's right edge and the
    screen's right edge, rendered vertically top-to-bottom.
  - The shield: a flat-topped, taller-than-wide rectangle tapering to a
    triangular point at the bottom, with "H R V" on a diagonal and two
    parallel rule lines (one above, one below) running edge to edge at the
    same slant.
  - The callsign is rendered using the same rotation/stacking geometry as
    the firmware (tools/callsign_layout.py), truncated to
    MAX_CALLSIGN_CHARS with no dynamic font-size shrinking; glyph pixel
    shapes are a Liberation Sans stand-in since the real on-device font
    lives in external SPI NOR flash, not in this repo.

This does NOT touch anything else in BitMap.c -- it only replaces the
`const U8 logoHrv[] = { ... };` array in place.

Usage:
  python3 tools/generate_poweron_logo.py                        # shield only (the normal case -- the firmware draws the real callsign dynamically at boot)
  python3 tools/generate_poweron_logo.py --preview-only          # same, preview only, don't patch BitMap.c
  python3 tools/generate_poweron_logo.py K0JLB --preview-only    # bake a static demo callsign into the PREVIEW only, to sanity-check layout -- do not use this to patch BitMap.c for a real build
  python3 tools/generate_poweron_logo.py --screen-mm 30x22

Requires: Pillow (`pip install pillow`).
"""
import argparse
import math
import re
import sys
from pathlib import Path

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    sys.exit("This tool requires Pillow: pip install pillow")

REPO_ROOT = Path(__file__).resolve().parent.parent
BITMAP_C = REPO_ROOT / "src" / "Common" / "BitMap.c"
FONT_PATH = "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"

sys.path.insert(0, str(Path(__file__).resolve().parent))
from callsign_layout import callsign_pixels, MAX_CALLSIGN_CHARS  # noqa: E402

WIDTH, HEIGHT = 128, 64
SCALE = 6  # supersample factor while drawing, downsampled to WIDTHxHEIGHT at the end

SHIELD_ANGLE_DEG = 16          # slant of "H R V" and its two rule lines
SHIELD_RECT_WIDTH = 51         # top (rectangular) section width, px at 1x
SHIELD_RECT_HEIGHT = 44        # top section height, px at 1x
SHIELD_TOP_Y = 2               # px at 1x
SHIELD_TIP_Y = 62              # px at 1x, bottom point of the taper
HRV_FONT_SIZE = 16             # px at 1x


def load_font(size_px):
    return ImageFont.truetype(FONT_PATH, size_px)


def draw_shield(img_draw, hrv_compose_target, cx):
    """Draw the shield outline + diagonal 'H R V' + two rule lines, centered at cx (in SCALE units)."""
    left = cx - (SHIELD_RECT_WIDTH * SCALE) / 2
    right = cx + (SHIELD_RECT_WIDTH * SCALE) / 2
    top_y = SHIELD_TOP_Y * SCALE
    shoulder_y = top_y + SHIELD_RECT_HEIGHT * SCALE
    tip_y = SHIELD_TIP_Y * SCALE

    pts = [
        (left, top_y),
        (right, top_y),
        (right, shoulder_y),
        (cx, tip_y),
        (left, shoulder_y),
    ]
    img_draw.line(pts + [pts[0]], fill=255, width=SCALE, joint="curve")

    font = load_font(HRV_FONT_SIZE * SCALE)
    txt = "H R V"
    tdraw = ImageDraw.Draw(hrv_compose_target)
    bbox = tdraw.textbbox((0, 0), txt, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    text_cy = (top_y + shoulder_y) / 2
    tdraw.text((cx - tw / 2 - bbox[0], text_cy - th / 2 - bbox[1]), txt, fill=255, font=font)
    hrv_compose_target = hrv_compose_target.rotate(SHIELD_ANGLE_DEG, center=(cx, text_cy), resample=Image.BICUBIC)

    def slanted_line_to_edges(y_center, w):
        t = math.tan(math.radians(SHIELD_ANGLE_DEG))
        y_left = y_center + (cx - left) * t
        y_right = y_center - (cx - left) * t
        img_draw.line([(left, y_left), (right, y_right)], fill=255, width=w)

    slanted_line_to_edges(text_cy - th * 1.05, SCALE)
    slanted_line_to_edges(text_cy + th * 1.05, SCALE)

    return hrv_compose_target


def render_callsign_stand_in_glyph(char, font):
    """Render one character with a stand-in TrueType font, thresholded and
    resampled to the real 6x12 glyph cell the firmware actually uses. This
    is NOT the real on-device font -- that font lives in external SPI NOR
    flash on the radio (see src/Driver/FlashFont.c), not in this repo, so
    pixel-exact preview isn't possible from source alone. Returns a 12-byte
    paged glyph in the same format Font_Read_6x12_ASCII produces.
    """
    cell = Image.new("L", (6, 12), 0)
    draw = ImageDraw.Draw(cell)
    bbox = draw.textbbox((0, 0), char, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    draw.text((3 - tw / 2 - bbox[0], 6 - th / 2 - bbox[1]), char, fill=255, font=font)

    glyph = [0] * 12
    px = cell.load()
    for row in range(12):
        page = row >> 3
        bit = row & 7
        for col in range(6):
            if px[col, row] > 128:
                glyph[page * 6 + col] |= (1 << bit)
    return glyph


def render_callsign(callsign, canvas_w, canvas_h):
    """Render the callsign using the exact firmware geometry (callsign_layout),
    with stand-in glyph pixel content (see render_callsign_stand_in_glyph)."""
    small_font = load_font(11)  # 11px, close to the real 6x12 cell's proportions
    glyphs = [render_callsign_stand_in_glyph(ch, small_font) for ch in callsign.upper()]
    pixels = callsign_pixels(glyphs, max_chars=MAX_CALLSIGN_CHARS)

    tmp = Image.new("L", (WIDTH, HEIGHT), 0)
    tpx = tmp.load()
    for x, y in pixels:
        if 0 <= x < WIDTH and 0 <= y < HEIGHT:
            tpx[x, y] = 255
    return tmp.resize((canvas_w, canvas_h), Image.NEAREST)


def generate_logo(callsign):
    W, H = WIDTH * SCALE, HEIGHT * SCALE
    img = Image.new("L", (W, H), 0)
    draw = ImageDraw.Draw(img)

    shield_cx = (WIDTH / 3) * SCALE
    hrv_layer = Image.new("L", (W, H), 0)
    hrv_layer = draw_shield(draw, hrv_layer, shield_cx)
    img = Image.composite(Image.new("L", (W, H), 255), img, hrv_layer.point(lambda p: 255 if p > 128 else 0))
    draw = ImageDraw.Draw(img)

    call_img = render_callsign(callsign.upper(), W, H)
    img = Image.composite(Image.new("L", (W, H), 255), img, call_img.point(lambda p: 255 if p > 128 else 0))

    final = img.resize((WIDTH, HEIGHT), Image.LANCZOS)
    final = final.point(lambda p: 255 if p > 110 else 0).convert("1")
    return final


def image_to_paged_bytes(img):
    assert img.size == (WIDTH, HEIGHT)
    px = img.load()
    out = []
    for page in range((HEIGHT + 7) // 8):
        for col in range(WIDTH):
            b = 0
            for bit in range(8):
                y = page * 8 + bit
                if y < HEIGHT and px[col, y]:
                    b |= 1 << bit
            out.append(b)
    return out


def bytes_to_c_array(data, name="logoHrv"):
    lines = []
    for i in range(0, len(data), 16):
        row = data[i:i + 16]
        lines.append(",".join(f"0x{b:02X}" for b in row) + ",")
    return f"const U8 {name}[] =\n{{\n" + "\n".join(lines) + "\n};\n"


def patch_bitmap_c(c_array_text, name="logoHrv"):
    text = BITMAP_C.read_text()
    pattern = re.compile(rf"const\s+U8\s+{re.escape(name)}\s*\[\s*\]\s*=\s*\{{.*?\}};\n?", re.S)
    if not pattern.search(text):
        sys.exit(f"could not find `const U8 {name}[]` in {BITMAP_C} to replace")
    new_text = pattern.sub(c_array_text, text, count=1)
    BITMAP_C.write_text(new_text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("callsign", nargs="?", default="", help="Callsign to bake into the LOGO bitmap as a static demo/preview (rarely what you want -- leave unset for shield-only, since the firmware renders the real callsign dynamically at boot from the user's Power on MSG setting). e.g. K0JLB")
    ap.add_argument("--preview-only", action="store_true", help="Only write preview PNGs, do not patch BitMap.c")
    ap.add_argument("--screen-mm", default="30x22", help="Measured physical visible screen size WxH in mm (default: 30x22)")
    ap.add_argument("--out-dir", type=Path, default=REPO_ROOT / "out" / "bitmap-preview")
    args = ap.parse_args()

    img = generate_logo(args.callsign)

    args.out_dir.mkdir(parents=True, exist_ok=True)
    true_path = args.out_dir / "logoHrv_1to1.png"
    img.resize((WIDTH * SCALE, HEIGHT * SCALE), Image.NEAREST).save(true_path)

    mm_w, mm_h = (float(x) for x in args.screen_mm.lower().split("x"))
    squashed_h = HEIGHT * SCALE
    squashed_w = round(squashed_h * (mm_w / mm_h))
    squashed_path = args.out_dir / "logoHrv_physical.png"
    img.resize((squashed_w, squashed_h), Image.NEAREST).save(squashed_path)

    print(f"preview: {true_path} (1:1 pixels)")
    print(f"preview: {squashed_path} (physical aspect ~{mm_w:g}x{mm_h:g}mm)")

    data = image_to_paged_bytes(img)
    c_array = bytes_to_c_array(data)

    if args.preview_only:
        print("\n--preview-only set, not patching BitMap.c. Generated array:\n")
        print(c_array)
        return

    patch_bitmap_c(c_array)
    print(f"patched logoHrv[] in {BITMAP_C.relative_to(REPO_ROOT)}")


if __name__ == "__main__":
    main()
