"""
Plain-assertion tests for tools/callsign_layout.py. No pytest dependency
(this repo's tooling only requires Pillow) -- run directly:

    python3 tools/test_callsign_layout.py
"""
from callsign_layout import (
    rotated_glyph_pixels,
    callsign_pixels,
    GLYPH_COLS,
    GLYPH_ROWS,
    MAX_CALLSIGN_CHARS,
    CALLSIGN_X0,
    SCREEN_HEIGHT,
    STACK_STEP,
)

EMPTY_GLYPH = [0x00] * 12
FULL_GLYPH = [0xFF] * 12  # every bit set: 8 rows in page 0, 4 rows (bits 0-3) in page 1


def glyph_with_pixel(col, row):
    """Build a 12-byte glyph with exactly one pixel set at (col, row)."""
    g = [0x00] * 12
    page = row >> 3
    bit = row & 7
    g[page * GLYPH_COLS + col] |= (1 << bit)
    return g


def test_empty_glyph_has_no_pixels():
    assert rotated_glyph_pixels(EMPTY_GLYPH) == []


def test_single_pixel_top_left_rotates_to_top_right():
    # (col=0, row=0) -- top-left of the unrotated glyph -- should map to
    # (11 - 0, 0) = (11, 0) in the rotated glyph, i.e. top-right.
    g = glyph_with_pixel(col=0, row=0)
    assert rotated_glyph_pixels(g) == [(11, 0)]


def test_single_pixel_bottom_left_rotates_to_top_left():
    # (col=0, row=11) -- bottom-left -- maps to (11-11, 0) = (0, 0).
    g = glyph_with_pixel(col=0, row=11)
    assert rotated_glyph_pixels(g) == [(0, 0)]


def test_single_pixel_top_right_rotates_to_bottom_right():
    # (col=5, row=0) -- top-right -- maps to (11, 5).
    g = glyph_with_pixel(col=5, row=0)
    assert rotated_glyph_pixels(g) == [(11, 5)]


def test_full_glyph_rotates_to_72_pixels():
    # FULL_GLYPH has every bit set across both pages -> all 6*12=72 source
    # pixels present -> 72 rotated pixels, filling the full 12x6 rotated area.
    pixels = rotated_glyph_pixels(FULL_GLYPH)
    assert len(pixels) == GLYPH_COLS * GLYPH_ROWS
    assert set(pixels) == {(x, y) for x in range(12) for y in range(6)}


def test_glyph_byte_count_is_validated():
    threw = False
    try:
        rotated_glyph_pixels([0x00] * 11)
    except ValueError:
        threw = True
    assert threw, "expected ValueError for a malformed glyph"


def test_empty_callsign_has_no_pixels():
    assert callsign_pixels([]) == []


def test_single_char_callsign_is_vertically_centered():
    g = glyph_with_pixel(col=0, row=11)  # rotates to (0, 0) in glyph space
    pixels = callsign_pixels([g])
    y0 = (SCREEN_HEIGHT - 1 * STACK_STEP) // 2
    assert pixels == [(CALLSIGN_X0 + 0, y0 + 0)]


def test_two_char_callsign_stacks_by_six_pixels():
    g = glyph_with_pixel(col=0, row=11)  # rotates to (0, 0)
    pixels = callsign_pixels([g, g])
    y0 = (SCREEN_HEIGHT - 2 * STACK_STEP) // 2
    assert pixels == [
        (CALLSIGN_X0, y0 + 0 * STACK_STEP + 0),
        (CALLSIGN_X0, y0 + 1 * STACK_STEP + 0),
    ]


def test_callsign_longer_than_max_is_truncated():
    g = glyph_with_pixel(col=0, row=11)
    glyphs = [g] * (MAX_CALLSIGN_CHARS + 5)
    pixels = callsign_pixels(glyphs)
    # Only MAX_CALLSIGN_CHARS glyphs contribute one pixel each.
    assert len(pixels) == MAX_CALLSIGN_CHARS
    expected_y0 = (SCREEN_HEIGHT - MAX_CALLSIGN_CHARS * STACK_STEP) // 2
    expected = [(CALLSIGN_X0, expected_y0 + i * STACK_STEP) for i in range(MAX_CALLSIGN_CHARS)]
    assert pixels == expected


def test_all_pixels_within_screen_bounds_for_max_callsign():
    g = FULL_GLYPH
    pixels = callsign_pixels([g] * MAX_CALLSIGN_CHARS)
    for x, y in pixels:
        assert 0 <= x < 128, f"x={x} out of bounds"
        assert 0 <= y < 64, f"y={y} out of bounds"


def run_all():
    tests = [obj for name, obj in list(globals().items()) if name.startswith("test_")]
    failures = []
    for t in tests:
        try:
            t()
            print(f"PASS {t.__name__}")
        except AssertionError as e:
            failures.append(t.__name__)
            print(f"FAIL {t.__name__}: {e}")
    print(f"\n{len(tests) - len(failures)}/{len(tests)} passed")
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    run_all()
