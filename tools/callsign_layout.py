"""
Pure-Python reference implementation of the firmware's callsign rotation
and stacking algorithm (see docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md).

This mirrors src/Gui/DisplayPowerOn.c's DrawPowerOnCallsign() bit-for-bit
so the two can be kept in lockstep and the geometry can be verified
without a hardware round-trip. It does NOT know about real glyph pixel
shapes -- the actual ASCII font lives in external SPI NOR flash on the
radio, not in this repository (see FlashFont.c), so glyph content here
is always a caller-supplied stand-in.

Glyph format: 12 bytes, page-major, 2 pages of 6 columns each (matches
Font_Read_6x12_ASCII's output and the "Bitmap byte format" convention
documented in CLAUDE.md): glyph[page * 6 + col], bit0 = that page's top
row.
"""

GLYPH_COLS = 6
GLYPH_ROWS = 12
MAX_CALLSIGN_CHARS = 10
CALLSIGN_X0 = 92
SCREEN_WIDTH = 128
SCREEN_HEIGHT = 64
STACK_STEP = 6  # rotated glyph height (was GLYPH_COLS before rotation)


def rotated_glyph_pixels(glyph):
    """Return the set-pixel (x, y) coordinates of `glyph` rotated 90 degrees
    clockwise, in the rotated glyph's own coordinate space (12 wide x 6 tall).

    Mirrors the C loop:
        for row in 0..11: page=row>>3; bit=row&7
            for col in 0..5:
                if glyph[page*6+col] & (1<<bit): set pixel (11-row, col)
    """
    if len(glyph) != (GLYPH_ROWS // 8 + (1 if GLYPH_ROWS % 8 else 0)) * GLYPH_COLS:
        raise ValueError(f"glyph must be {((GLYPH_ROWS // 8) + 1) * GLYPH_COLS} bytes, got {len(glyph)}")

    pixels = []
    for row in range(GLYPH_ROWS):
        page = row >> 3
        bit = row & 7
        for col in range(GLYPH_COLS):
            byte = glyph[page * GLYPH_COLS + col]
            if byte & (1 << bit):
                pixels.append((GLYPH_ROWS - 1 - row, col))
    return pixels


def callsign_pixels(glyphs, max_chars=MAX_CALLSIGN_CHARS, x0=CALLSIGN_X0):
    """Return the final (x, y) framebuffer coordinates for a full callsign.

    `glyphs` is a list of 12-byte glyphs, one per character, in reading
    order (glyphs[0] is drawn at the top). Mirrors DrawPowerOnCallsign():
    truncates to `max_chars`, vertically centers the whole stack, and
    horizontally centers each rotated glyph at `x0`.
    """
    glyphs = glyphs[:max_chars]
    n = len(glyphs)
    if n == 0:
        return []

    y0 = (SCREEN_HEIGHT - n * STACK_STEP) // 2

    pixels = []
    for i, glyph in enumerate(glyphs):
        for rx, ry in rotated_glyph_pixels(glyph):
            pixels.append((x0 + rx, y0 + i * STACK_STEP + ry))
    return pixels
