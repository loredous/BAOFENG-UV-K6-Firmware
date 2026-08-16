#!/usr/bin/env python3
"""
Render a paged SC5260/SSD1306-style LCD bitmap (as authored in
src/Common/BitMap.c) to a PNG, both at true 1:1 pixels and squashed to the
physical screen's aspect ratio.

The 128x64 framebuffer is logically 2:1, but the physical glass on the
UV-K6/K63 is close to square (measured ~30mm x 22mm, i.e. ~1.36:1) -- see
the "Physical aspect ratio is not 2:1" note in CLAUDE.md. A bitmap that
looks correctly proportioned in a naive square-pixel preview (or in an
image editor) will look visibly different -- shapes wider, verticals
foreshortened -- once actually displayed on the radio. Use the squashed
preview, not the 1:1 preview, to judge whether art "looks right".

Byte format (paged, matches SSD1306-family controllers, verified against
the existing num_6X7_* and iconBatt* assets in src/Common/BitMap.c):
  - The image is split into ceil(height/8) horizontal pages of 8 rows each,
    page 0 at the top.
  - Each byte is one column within one page: bit 0 is that page's top row,
    bit 7 its bottom row.
  - The array is page-major: all `width` bytes for page 0 (left to right),
    then page 1, etc.

Usage:
  # Render every const U8 array in BitMap.c that looks like a full-screen
  # 128x64 image (logoHrv, etc) to out/*.png:
  python3 tools/lcd_bitmap_preview.py

  # Render one named array explicitly, with a custom size:
  python3 tools/lcd_bitmap_preview.py --name logoHrv --width 128 --height 64

  # Render raw bytes from a file (e.g. a flash dump of FLASH_PON_MSG_ADDR):
  python3 tools/lcd_bitmap_preview.py --raw-file dump.bin --width 128 --height 64

  # Override the measured physical screen size (mm) used for the squashed
  # preview:
  python3 tools/lcd_bitmap_preview.py --screen-mm 30x22

Requires: Pillow (`pip install pillow`).
"""
import argparse
import re
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    sys.exit("This tool requires Pillow: pip install pillow")

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BITMAP_C = REPO_ROOT / "src" / "Common" / "BitMap.c"

# Physical glass measured on a UV-K6 unit (see CLAUDE.md, Display section).
DEFAULT_SCREEN_MM = (30.0, 22.0)

# Nearest-neighbor upscale applied to make small previews visible.
PREVIEW_SCALE = 6


def parse_c_array(text, name):
    """Extract a `const U8 <name>[] = { ... };` byte array from C source."""
    m = re.search(rf"\b{re.escape(name)}\s*\[\s*\]\s*=\s*\{{(.*?)\}}\s*;", text, re.S)
    if not m:
        return None
    return [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{1,2}", m.group(1))]


def find_all_arrays(text):
    """Find every `const U8 <name>[] = { ... };` array and its byte count."""
    out = []
    for m in re.finditer(r"const\s+U8\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\};", text, re.S):
        name, body = m.group(1), m.group(2)
        vals = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{1,2}", body)]
        out.append((name, vals))
    return out


def decode_paged_bitmap(data, width, height):
    """Decode paged/column-major/bit0-top bytes into a Pillow 1-bit image."""
    pages = (height + 7) // 8
    if len(data) != pages * width:
        raise ValueError(
            f"byte count {len(data)} does not match {width}x{height} "
            f"({pages} pages x {width} cols = {pages * width} bytes expected)"
        )
    img = Image.new("1", (width, height), 0)
    px = img.load()
    for page in range(pages):
        for col in range(width):
            b = data[page * width + col]
            for bit in range(8):
                y = page * 8 + bit
                if y >= height:
                    break
                if b & (1 << bit):
                    px[col, y] = 1
    return img


def save_previews(img, out_prefix, screen_mm):
    width, height = img.size

    true_pixels = img.resize(
        (width * PREVIEW_SCALE, height * PREVIEW_SCALE), Image.NEAREST
    )
    true_path = out_prefix.with_name(out_prefix.name + "_1to1.png")
    true_pixels.save(true_path)

    mm_w, mm_h = screen_mm
    squashed_h = height * PREVIEW_SCALE
    squashed_w = round(squashed_h * (mm_w / mm_h))
    squashed = img.resize((squashed_w, squashed_h), Image.NEAREST)
    squashed_path = out_prefix.with_name(out_prefix.name + "_physical.png")
    squashed.save(squashed_path)

    return true_path, squashed_path


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file", type=Path, default=DEFAULT_BITMAP_C,
                     help=f"C source to read arrays from (default: {DEFAULT_BITMAP_C.relative_to(REPO_ROOT)})")
    ap.add_argument("--name", help="Render only this array name (default: auto-detect full-screen 128x64 arrays)")
    ap.add_argument("--raw-file", type=Path, help="Render raw bytes from a binary file instead of C source")
    ap.add_argument("--width", type=int, default=128)
    ap.add_argument("--height", type=int, default=64)
    ap.add_argument("--screen-mm", default="30x22",
                     help="Measured physical visible screen size as WxH in mm (default: 30x22)")
    ap.add_argument("--out-dir", type=Path, default=REPO_ROOT / "out" / "bitmap-preview")
    args = ap.parse_args()

    mm_w, mm_h = (float(x) for x in args.screen_mm.lower().split("x"))
    args.out_dir.mkdir(parents=True, exist_ok=True)

    targets = []  # list of (name, data)

    if args.raw_file:
        data = list(args.raw_file.read_bytes())
        targets.append((args.raw_file.stem, data))
    else:
        text = args.file.read_text(errors="replace")
        if args.name:
            data = parse_c_array(text, args.name)
            if data is None:
                sys.exit(f"array '{args.name}' not found in {args.file}")
            targets.append((args.name, data))
        else:
            expected = ((args.height + 7) // 8) * args.width
            for name, data in find_all_arrays(text):
                if len(data) == expected:
                    targets.append((name, data))
            if not targets:
                sys.exit(
                    f"no {args.width}x{args.height} ({expected}-byte) arrays found in {args.file}; "
                    f"pass --name explicitly"
                )

    def display_path(p):
        try:
            return p.relative_to(REPO_ROOT)
        except ValueError:
            return p

    for name, data in targets:
        img = decode_paged_bitmap(data, args.width, args.height)
        true_path, squashed_path = save_previews(img, args.out_dir / name, (mm_w, mm_h))
        print(f"{name}: {display_path(true_path)} (1:1 pixels), "
              f"{display_path(squashed_path)} (physical aspect ~{mm_w:g}x{mm_h:g}mm)")


if __name__ == "__main__":
    main()
