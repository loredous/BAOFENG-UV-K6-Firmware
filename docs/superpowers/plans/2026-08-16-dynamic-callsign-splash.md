# Dynamic Power-On Callsign Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a 4th `POWER ON TYPE` ("CALLSIGN") that draws the existing HRV shield plus the user's callsign, rendered at boot from the existing "Power on MSG" text using the flash-resident ASCII font, rotated 90° in software.

**Architecture:** No new persisted config, no CPS protocol change, no change to `logoHrv[]`. A new `DrawPowerOnCallsign()` in `src/Gui/DisplayPowerOn.c` reads `powerOnMsg`, fetches each character's glyph via the already-proven `Font_Read_6x12_ASCII()`, rotates each glyph 90° with a plain bit loop, and stamps it into `gLcdBuffer` via a new `LcdSetPixel()` helper. The rotation/stacking math is first implemented and verified in pure Python (testable without hardware), then ported to C 1:1.

**Tech Stack:** C (GCC ARM, `-std=gnu11`), Python 3 + Pillow (host-side tooling only, not shipped on-device).

**Spec:** `docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md`

## Global Constraints

- No growth of `STR_RADIOINFORM` (hard-capped at 64 bytes, shared with the CPS wire format) or any other persisted struct.
- No new CPS/serial protocol support for setting the callsign — keypad-menu-only.
- No dynamic font-size shrinking in firmware — fixed 6×12 glyphs, callsigns longer than `MAX_CALLSIGN_CHARS = 10` are truncated to the first 10 characters.
- The callsign column is horizontally centered at `x0 = 92` (columns `[92, 103]`), derived from centering between the shield's right edge (~68px) and the screen's right edge (128px) — see spec §Design/Rendering step 6.
- `logoHrv[]` (`src/Common/BitMap.c`) is not modified by this feature.
- `src/App/AppMenu.c`, `src/Gui/DisplayMain.c`, `src/Gui/DisplayMenu.c` are GB2312/GB18030-encoded — never open/save them as UTF-8 text; edit via exact byte-sequence replacement (see Task 1) or you will corrupt every Chinese string in the file.
- Build/verify via the Makefile toolchain: `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"` then `make clean && make` from the repo root (the `pio`/`openradiox` platform is not installable in this environment — see CLAUDE.md's documented registry-gap fallback). A successful build with no new warnings is the only "test" available for the C changes; there is no unit test harness for this firmware (hardware-only verification loop, per CLAUDE.md).

---

### Task 1: Menu plumbing — 4th POWER ON TYPE option

**Files:**
- Modify: `src/App/AppMenu.c:220` (`S_PONTYPE` case in `Menu_GetSubItemPara`)
- Modify: `src/Gui/DisplayMenu.c:271-282` (`PwrOnCnStr[]` / `PwrOnEnStr[]`)
- Test: `docs/superpowers/plans/scratch/task1_check.py` (throwaway verification script, delete after use)

**Interfaces:**
- Produces: `PwrOnEnStr[3]` = `"CALLSIGN"`, `PwrOnCnStr[3]` = `"呼号"` (GB18030 bytes `\xBA\xF4\xBA\xC5`), both arrays now length 4. `g_menuInfo.subMaxItem` for `S_PONTYPE` is `4`. `g_radioInform.OpFlag1.Bit.b0 == 3` is now a reachable, valid menu selection (previously only 0-2 were selectable after the earlier off-by-one fix in this branch).

- [ ] **Step 1: Bump `subMaxItem` for `S_PONTYPE`**

In `src/App/AppMenu.c`, the `S_PONTYPE` case currently reads (this is the real, current text — the earlier menu-range bug fix already landed on this branch):

```c
        case S_PONTYPE:
            g_menuInfo.subMaxItem = 3;
            g_menuInfo.selectedItem = g_radioInform.OpFlag1.Bit.b0;
            break;
```

Change it to:

```c
        case S_PONTYPE:
            g_menuInfo.subMaxItem = 4;
            g_menuInfo.selectedItem = g_radioInform.OpFlag1.Bit.b0;
            break;
```

The only change is `3` → `4`. **Do not use a text-editing tool that reads-and-rewrites the whole file for this** — `src/App/AppMenu.c` is GB18030-encoded, and any tool that opens the full file as text (implicitly decoding it, almost always as UTF-8) and writes it back will silently corrupt every Chinese comment in the file, even though this specific line is plain ASCII, because the round-trip touches the whole file's bytes, not just the changed line. This exact corruption already happened once earlier on this branch and was reverted — do not repeat it. Instead, make this change with a byte-level Python replacement, the same technique used for `DisplayMenu.c` in Step 3 below:

```python
path = "src/App/AppMenu.c"
data = open(path, "rb").read()

old = b"case S_PONTYPE:\n            g_menuInfo.subMaxItem = 3;\n"
new = b"case S_PONTYPE:\n            g_menuInfo.subMaxItem = 4;\n"

assert data.count(old) == 1, "expected exactly one match for the S_PONTYPE case"
data = data.replace(old, new)
open(path, "wb").write(data)
```

This exact byte pattern was verified against the real file during planning (`data.count(old) == 1`). Save this as a temporary `.py` file, run it from the repo root, then delete the temp file.

- [ ] **Step 2: Add the English label**

In `src/Gui/DisplayMenu.c`, `PwrOnEnStr[]` currently reads:

```c
const String *PwrOnEnStr[] = 
{
    "LOGO",
    "MESSAGE",
    "VOLTAGE"
};
```

Change to:

```c
const String *PwrOnEnStr[] = 
{
    "LOGO",
    "MESSAGE",
    "VOLTAGE",
    "CALLSIGN"
};
```

This part of the file is plain ASCII, so a normal text edit is safe here.

- [ ] **Step 3: Add the Chinese label via byte-safe edit (do not open this file as UTF-8 text)**

`src/Gui/DisplayMenu.c` is GB18030-encoded. `PwrOnCnStr[]` currently decodes (via `iconv -f GB18030 -t UTF-8`) to:

```c
const String *PwrOnCnStr[] = 
{
    "预设图标",
    "预设信息",
    "电池电压"
};
```

Add a 4th entry, `"呼号"` (the standard Chinese amateur-radio term for "callsign", GB18030 bytes `\xBA\xF4\xBA\xC5`), matching the existing style. Do this with a raw byte-level Python replacement, not a text editor, to avoid corrupting the file's encoding:

```python
path = "src/Gui/DisplayMenu.c"
data = open(path, "rb").read()

old = b'"\xB5\xE7\xB3\xD8\xB5\xE7\xD1\xB9"\n};'
new = b'"\xB5\xE7\xB3\xD8\xB5\xE7\xD1\xB9",\n    "\xBA\xF4\xBA\xC5"\n};'

assert data.count(old) == 1, "expected exactly one match for PwrOnCnStr's closing brace"
data = data.replace(old, new)
open(path, "wb").write(data)
```

This exact byte sequence (including the `\n` line endings, not `\r\n`) was verified directly against the real file during planning:
`b'"\xd4\xa4\xc9\xe8\xcd\xbc\xb1\xea",\n    "\xd4\xa4\xc9\xe8\xd0\xc5\xcf\xa2",\n    "\xb5\xe7\xb3\xd8\xb5\xe7\xd1\xb9"\n};'`
decodes correctly as GB18030 to `预设图标`/`预设信息`/`电池电压`, and the replacement was dry-run in-memory and confirmed to decode to the expected 4-entry array before this plan was written. Run the script from the repo root: save it as a temporary `.py` file, run it, then delete the temp file.

- [ ] **Step 4: Verify the edit**

```bash
iconv -f GB18030 -t UTF-8 src/Gui/DisplayMenu.c | grep -A5 "PwrOnCnStr\[\] ="
```

Expected output:

```c
const String *PwrOnCnStr[] = 
{
    "预设图标",
    "预设信息",
    "电池电压",
    "呼号"
};
```

If this doesn't match, the byte replacement in Step 3 was wrong — do not proceed until it does. Revert with `git checkout -- src/Gui/DisplayMenu.c` and retry rather than hand-patching further.

Also verify the `S_PONTYPE` change from Step 1 landed and neither file's encoding got corrupted along the way:

```bash
grep -A2 "case S_PONTYPE:" src/App/AppMenu.c
file src/App/AppMenu.c src/Gui/DisplayMenu.c
```

Expected: the grep shows `subMaxItem = 4`, and `file` reports both as `C source, ISO-8859 text` (or similar — anything other than `Unicode text, UTF-8 text`/`Unicode text, UTF-8 text with CRLF line terminators` is fine; `Unicode text, UTF-8` specifically means the GB18030 content got corrupted and you must revert and redo the edit with the byte-level script, not a text editor).

- [ ] **Step 5: Build to confirm no regressions**

```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
make clean && make 2>&1 | tail -20
```

Expected: build succeeds, `arm-none-eabi-size` report prints, no new warnings referencing `AppMenu.c` or `DisplayMenu.c`.

- [ ] **Step 6: Commit**

```bash
git add src/App/AppMenu.c src/Gui/DisplayMenu.c
git commit -m "$(cat <<'EOF'
Add CALLSIGN as a 4th POWER ON TYPE menu option

Extends the existing LOGO/MESSAGE/VOLTAGE power-on display selector
with a 4th choice that will render the HRV shield plus the user's
callsign. Rendering itself lands in a later commit; this only makes
the option selectable.

Co-Authored-By: Claude Sonnet 5 <noreply@anthropic.com>
EOF
)"
```

---

### Task 2: Pure-Python rotation/stacking algorithm + tests

**Files:**
- Create: `tools/callsign_layout.py`
- Create: `tools/test_callsign_layout.py`

**Interfaces:**
- Consumes: nothing (pure functions, no I/O, no Pillow dependency).
- Produces: `rotated_glyph_pixels(glyph: list[int]) -> list[tuple[int, int]]` and `callsign_pixels(glyphs: list[list[int]], max_chars: int = 10, x0: int = 92) -> list[tuple[int, int]]`, both consumed by Task 3.

This is the algorithm from the spec's C pseudocode, implemented first in Python so it's testable without a hardware round-trip, then ported to C unchanged in Task 4. The two implementations must stay in lockstep — Task 4's C code mirrors this file's logic exactly.

- [ ] **Step 1: Write `tools/callsign_layout.py`**

```python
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
```

- [ ] **Step 2: Write `tools/test_callsign_layout.py`**

```python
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
```

- [ ] **Step 3: Run the tests and verify they fail before the implementation exists**

This is a reference-implementation-first task, not strict red/green TDD against pre-existing code — `callsign_layout.py` is written in Step 1 alongside its tests, so there's no separate "fails first" state to observe here. Instead, run the tests immediately after writing both files and confirm they pass on the first try, since the implementation and tests were designed together from the spec's pseudocode:

```bash
cd tools && python3 test_callsign_layout.py
```

Expected: all tests print `PASS`, final line `11/11 passed`, exit code 0.

- [ ] **Step 4: If any test fails, fix `callsign_layout.py` (not the test)**

The tests encode the spec's geometry directly (e.g. `(11 - row, col)` rotation, `y0 = (64 - N*6) // 2` centering, `x0 = 92`) — if a test fails, the bug is almost certainly in `callsign_layout.py`'s arithmetic, not the test's expected value. Re-read spec §Design/Rendering steps 4-6 and `docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md`'s pseudocode before changing anything.

- [ ] **Step 5: Commit**

```bash
git add tools/callsign_layout.py tools/test_callsign_layout.py
git commit -m "$(cat <<'EOF'
Add and test the callsign rotation/stacking algorithm in Python

Pure-Python reference implementation of the 90-degree glyph rotation
and vertical-stacking math that will be ported to C in
DrawPowerOnCallsign(). Verified here with plain-assertion tests since
this geometry has no hardware dependency, ahead of porting it to C
where it's much harder to unit-test.

Co-Authored-By: Claude Sonnet 5 <noreply@anthropic.com>
EOF
)"
```

---

### Task 3: Wire the verified algorithm into the preview tool

**Files:**
- Modify: `tools/generate_poweron_logo.py`

**Interfaces:**
- Consumes: `tools.callsign_layout.callsign_pixels()`, `rotated_glyph_pixels()` from Task 2 (same repo, imported directly — both files live in `tools/`).
- Produces: an updated `--preview-only` / default run of `generate_poweron_logo.py` whose callsign *position and truncation* exactly match what the firmware will do, while its glyph *pixel shapes* remain a Liberation Sans stand-in (documented limitation — the real font is on-radio SPI flash, not in this repo, so pixel-exact glyph preview isn't possible from the repo alone).

- [ ] **Step 1: Read the current callsign rendering code to replace**

`render_callsign()` and its call site in `generate_logo()` (in `tools/generate_poweron_logo.py`) currently auto-shrink a TrueType font and position it at a fixed thirds-based `call_cx`. This step replaces the *positioning* logic (not the glyph rendering) with `callsign_layout.callsign_pixels()`, so position/truncation are provably identical to firmware, and removes the auto-shrink behavior per the spec's "no dynamic font-size shrinking in firmware" constraint — the preview should stop implying a feature the firmware won't have.

- [ ] **Step 2: Replace `render_callsign()`**

Replace the existing `render_callsign()` function and its call site with:

```python
import sys as _sys
from pathlib import Path as _Path
_sys.path.insert(0, str(_Path(__file__).resolve().parent))
from callsign_layout import callsign_pixels, MAX_CALLSIGN_CHARS  # noqa: E402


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


def render_callsign(callsign, canvas_w, canvas_h, avail_h_1x):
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
    return tmp.resize((canvas_w, canvas_h), Image.NEAREST), 12
```

This changes `render_callsign`'s return type from a rotated PIL image sized to fit a caller-supplied paste box to a full-canvas (`WIDTH x HEIGHT`, i.e. 128x64) image already positioned correctly, upscaled to the caller's working canvas size. Update the call site in `generate_logo()` accordingly:

```python
    call_img, used_size = render_callsign(callsign.upper(), W, H, HEIGHT)
    img = Image.composite(Image.new("L", (W, H), 255), img, call_img.point(lambda p: 255 if p > 128 else 0))
```

(replacing the old `paste_x`/`paste_y`/`img.paste(...)` block, which is no longer needed since `render_callsign` now returns a full-canvas image already in the right place).

- [ ] **Step 3: Regenerate the previews and confirm the callsign position didn't move**

```bash
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
python3 tools/generate_poweron_logo.py K0JLB --preview-only --out-dir /tmp/task3_check
```

Open `/tmp/task3_check/logoHrv_physical.png` and compare against the previously-approved layout (shield at x=128/3, callsign centered in the space right of the shield, reading K-0-J-L-B top to bottom). The glyph shapes will look blockier/different from the previous TrueType rendering — that's expected (see the docstring note); position should be visually unchanged.

- [ ] **Step 4: Commit**

```bash
git add tools/generate_poweron_logo.py
git commit -m "$(cat <<'EOF'
Preview callsign layout using the verified firmware algorithm

Swaps the preview tool's ad-hoc TrueType rotation for the same
tools/callsign_layout.py geometry DrawPowerOnCallsign() will use in
firmware, so the preview's callsign position and truncation behavior
are provably identical to what ships. Glyph pixel shapes remain a
stand-in since the real font lives in external SPI NOR flash, not in
this repo.

Co-Authored-By: Claude Sonnet 5 <noreply@anthropic.com>
EOF
)"
```

---

### Task 4: C implementation — `DrawPowerOnCallsign()`

**Files:**
- Modify: `src/Gui/DisplayPowerOn.c`

**Interfaces:**
- Consumes: `Font_Read_6x12_ASCII(uint8_t *pString, uint8_t *pdat)` (declared in `src/Driver/FlashFont.h`, already reachable via `includes.h`), `powerOnMsg` (existing global, 16-byte array), `gLcdBuffer[8][128]` (existing global framebuffer).
- Produces: `static void LcdSetPixel(U8 x, U8 y, U8 on)`, `static void DrawPowerOnCallsign(void)`, both file-local to `DisplayPowerOn.c`. A new `else if (g_radioInform.OpFlag1.Bit.b0 == 3)` branch in `UI_DisplayPowerOn()`.

This is a direct C port of `tools/callsign_layout.py` from Task 2 — same constants, same loop structure, same rotation formula. Keep them in lockstep; if you change one, change the other and re-run Task 2's tests.

- [ ] **Step 1: Replace the full contents of `src/Gui/DisplayPowerOn.c`**

Current file (for reference — the `else` branch on line 27 currently catches both `b0==2` and any other value, which must become an explicit `else if (b0 == 2)` so `b0 == 3` can be handled separately):

```c
#include "includes.h"

extern void UI_DisplayPowerOn(void)
{
    U8 i;
    U8 picDisBuf[1024+1] = {0};

    SC5620_SetContpastRatio(g_radioInform.brightness);

    if(g_radioInform.OpFlag1.Bit.b0 == 0)
    {
        SC5260_DisplayArea(0,0,LOGO_HRV_SIZEX,LOGO_HRV_SIZEY,logoHrv,LCD_DIS_NORMAL);
    }
    else if(g_radioInform.OpFlag1.Bit.b0 == 1)
    {
        memset(picDisBuf,' ',16);
        for(i=0;i<16;i++)
        {
            if(powerOnMsg[i] == 0xFF || powerOnMsg[i] == 0x00)
            {
               break;
            }
            picDisBuf[i] = powerOnMsg[i];
        }
        LCD_DisplayText(24,(64-i*4),(U8 *)picDisBuf, FONTSIZE_16x16,LCD_DIS_NORMAL);
    }
    else
    {
        DisplayBatteryVol(0);
    }

    LCD_UpdateStateBar();
    LCD_UpdateWorkAre();
    LcdBackLightSwitch(LED_ON);
    //延时500ms
    DelayMs(500);
}
```

Replace it with:

```c
#include "includes.h"

#define CALLSIGN_MAX_CHARS  10
#define CALLSIGN_X0         92
#define CALLSIGN_STACK_STEP 6
#define CALLSIGN_GLYPH_COLS 6
#define CALLSIGN_GLYPH_ROWS 12

static void LcdSetPixel(U8 x, U8 y, U8 on)
{
    if(x >= 128 || y >= 64)
    {
        return;
    }

    if(on)
    {
        gLcdBuffer[y >> 3][x] |= (1 << (y & 7));
    }
    else
    {
        gLcdBuffer[y >> 3][x] &= ~(1 << (y & 7));
    }
}

/* Mirrors tools/callsign_layout.py's rotated_glyph_pixels() + callsign_pixels() --
   keep the two in lockstep if either changes. */
static void DrawPowerOnCallsign(void)
{
    U8 len = 0;
    U8 i;
    U8 y0;

    while(len < CALLSIGN_MAX_CHARS && powerOnMsg[len] != 0xFF && powerOnMsg[len] != 0x00)
    {
        len++;
    }

    if(len == 0)
    {
        return;
    }

    y0 = (64 - len * CALLSIGN_STACK_STEP) / 2;

    for(i = 0; i < len; i++)
    {
        U8 glyph[12];
        U8 row;

        Font_Read_6x12_ASCII(&powerOnMsg[i], glyph);

        for(row = 0; row < CALLSIGN_GLYPH_ROWS; row++)
        {
            U8 page = row >> 3;
            U8 bit = row & 7;
            U8 col;

            for(col = 0; col < CALLSIGN_GLYPH_COLS; col++)
            {
                U8 byteVal = glyph[page * CALLSIGN_GLYPH_COLS + col];

                if(byteVal & (1 << bit))
                {
                    LcdSetPixel(CALLSIGN_X0 + (CALLSIGN_GLYPH_ROWS - 1 - row),
                                y0 + i * CALLSIGN_STACK_STEP + col, 1);
                }
            }
        }
    }
}

extern void UI_DisplayPowerOn(void)
{
    U8 i;
    U8 picDisBuf[1024+1] = {0};

    SC5620_SetContpastRatio(g_radioInform.brightness);

    if(g_radioInform.OpFlag1.Bit.b0 == 0)
    {
        SC5260_DisplayArea(0,0,LOGO_HRV_SIZEX,LOGO_HRV_SIZEY,logoHrv,LCD_DIS_NORMAL);
    }
    else if(g_radioInform.OpFlag1.Bit.b0 == 1)
    {
        memset(picDisBuf,' ',16);
        for(i=0;i<16;i++)
        {
            if(powerOnMsg[i] == 0xFF || powerOnMsg[i] == 0x00)
            {
               break;
            }
            picDisBuf[i] = powerOnMsg[i];
        }
        LCD_DisplayText(24,(64-i*4),(U8 *)picDisBuf, FONTSIZE_16x16,LCD_DIS_NORMAL);
    }
    else if(g_radioInform.OpFlag1.Bit.b0 == 2)
    {
        DisplayBatteryVol(0);
    }
    else
    {
        SC5260_DisplayArea(0,0,LOGO_HRV_SIZEX,LOGO_HRV_SIZEY,logoHrv,LCD_DIS_NORMAL);
        DrawPowerOnCallsign();
    }

    LCD_UpdateStateBar();
    LCD_UpdateWorkAre();
    LcdBackLightSwitch(LED_ON);
    //延时500ms
    DelayMs(500);
}
```

- [ ] **Step 2: Build**

```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make clean && make 2>&1 | tail -20
```

Expected: build succeeds, size report prints, no new warnings from `DisplayPowerOn.c` (in particular, no "implicit declaration" warning for `Font_Read_6x12_ASCII` — if you see one, `FlashFont.h` isn't reaching this file through `includes.h`; check `src/Common/Includes.h`/`includes.h` includes `FlashFont.h`, and add it there if missing rather than adding a local `#include` to `DisplayPowerOn.c`, per this codebase's "every `.c` includes `includes.h`, headers get added there" convention).

- [ ] **Step 3: Commit**

```bash
git add src/Gui/DisplayPowerOn.c
git commit -m "$(cat <<'EOF'
Render the user's callsign on the power-on splash

When POWER ON TYPE is set to CALLSIGN, draws the HRV shield plus the
Power on MSG text rotated 90 degrees down the right side, using the
existing flash-resident ASCII font. Geometry mirrors
tools/callsign_layout.py, which is unit-tested since this code has no
hardware-independent test path of its own.

Co-Authored-By: Claude Sonnet 5 <noreply@anthropic.com>
EOF
)"
```

---

### Task 5: Documentation

**Files:**
- Modify: `CLAUDE.md`

**Interfaces:** none (docs only).

- [ ] **Step 1: Add a note to the `## Display` section**

In `CLAUDE.md`, immediately after the existing "**Bitmap byte format**" paragraph (the one ending "...which decode correctly under this convention."), add:

```markdown

**The ASCII/CJK fonts used by `LCD_DisplayText()` live in external SPI NOR flash, not in this repository.** `src/Driver/FlashFont.c`'s `Font_Read_*` functions (`Font_Read_6x12_ASCII`, `Font_Read_8x16_ASCII`, `Font_Read_12x12_CN`, `Font_Read_16x16_CN`) read glyph bytes from fixed SPI flash addresses (e.g. `0x076d40` for the 6x12 ASCII table) that are provisioned onto the radio separately from the MCU firmware — there is no font asset checked into this repo to reference. Practical implication: any host-side Python preview of text-based UI elements (see `tools/`) can only approximate real glyph *shapes* with a substitute font; it can still be made geometrically exact (position, rotation, spacing) by mirroring the firmware's pixel-placement math, but final glyph-shape verification always requires real hardware.

**`POWER ON TYPE` (menu item, `S_PONTYPE`, backed by `g_radioInform.OpFlag1.Bit.b0`)** has four values, handled in `UI_DisplayPowerOn()` (`src/Gui/DisplayPowerOn.c`): `0` = LOGO (draws the baked `logoHrv[]` shield bitmap), `1` = MESSAGE (draws the `powerOnMsg` string as horizontal text), `2` = VOLTAGE (`DisplayBatteryVol()`), `3` = CALLSIGN (draws `logoHrv[]` plus `powerOnMsg` rendered vertically down the right side via `DrawPowerOnCallsign()`, reusing the flash ASCII font rather than a baked bitmap). CALLSIGN reuses `powerOnMsg`/`S_PONMSG` storage and entry UI as-is — it is not a separate persisted field. See `docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md` for the full design.
```

- [ ] **Step 2: Commit**

```bash
git add CLAUDE.md
git commit -m "$(cat <<'EOF'
Document the CALLSIGN power-on option and the external font source

Co-Authored-By: Claude Sonnet 5 <noreply@anthropic.com>
EOF
)"
```

---

### Task 6: Final build and packaging

**Files:** none modified — build verification only.

**Interfaces:** none.

- [ ] **Step 1: Full clean rebuild**

```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make clean && make 2>&1 | tail -20
```

Expected: clean build, size report, no new warnings versus the pre-feature baseline.

- [ ] **Step 2: Run the Python algorithm tests one more time (regression check)**

```bash
cd tools && python3 test_callsign_layout.py
```

Expected: `11/11 passed`.

- [ ] **Step 3: Regenerate and eyeball the preview**

```bash
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
python3 tools/generate_poweron_logo.py K0JLB --preview-only --out-dir /tmp/final_check
```

Open `/tmp/final_check/logoHrv_physical.png` — confirm shield unchanged, callsign column positioned right of the shield, reading top-to-bottom.

- [ ] **Step 4: Produce the deliverable binary**

```bash
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
rm -f bfk6-debug-*.bin
STAMP=$(date +%Y%m%d-%H%M%S)
OUT="bfk6-debug-${STAMP}.bin"
cp bf_uvk6.bin "$OUT"
md5sum "$OUT"
realpath "$OUT"
```

Report the resulting path and md5sum back to the user as the deliverable.

- [ ] **Step 5: Final status check**

```bash
git status --short
git log --oneline -8
```

Confirm all 5 prior tasks' commits are present and the working tree is clean (only the untracked `bfk6-debug-*.bin` and any pre-existing untracked files from before this feature should remain).
