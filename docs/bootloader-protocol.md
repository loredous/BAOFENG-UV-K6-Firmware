# Factory Bootloader Serial Protocol

Reverse-engineered from `BFK6_Bootloader.exe` / `BFK6_Bootloader_en.exe` (the
Windows firmware-flashing tool referenced in the top-level `CLAUDE.md`), by
decompiling it to CIL and reading the logic directly (it's a small .NET
WinForms app — `KDH_Bootloader.FormMain` / `KDH_Bootloader.BootHelper` /
`KDH_Bootloader.PackageFmt` — not obfuscated, so this is a high-confidence
read of the PC side). No firmware-side (device) source is available for this
protocol — see "Confidence and open questions" at the end for what's inferred
vs. verified.

Written as prep for a clean-room Python reimplementation. Intentionally
contains no code — only the wire format and state machine, described in
prose/tables, so an implementer writes fresh code from the spec rather than
copying decompiler output.

## This is a THIRD, distinct protocol

This repo's `CLAUDE.md` already documents two serial protocols implemented in
`src/CPS/ProgromFlash.c`, both of which run inside the **already-booted
application firmware**:

- **Protocol A** ("CPS / codeplug", `EnterProgromMode()`) — handshake string
  `"PROGRAMBF-K6PROU"`, header byte `0x06`/ack-based framing.
- **Protocol B** ("flash programming mode", `EnterFlashProgromMode()`) —
  header byte `0xA5`, frame shape `A5 | cmd | pkgHi pkgLo | lenHi lenLo |
  data[len] | crcHi crcLo`. Used for uploading boot-logo/voice/font assets
  into the external SPI NOR flash while the app is running.

**Neither of those is what `BFK6_Bootloader.exe` speaks.** This document
covers a third protocol, spoken by the **factory bootloader** — the opaque
first 8KB of MCU program flash (`FLASH` origin `0x8002000`, per the linker
script; the bootloader itself occupies the 8KB *before* that), which is not
part of this repo and is entered by holding both orange side keys while
powering the radio on (`"UPDATE"` shown on screen). This is the mechanism
that actually replaces the running application firmware image — i.e. what a
`pio run` / `make` build ultimately needs to get onto the radio in place of
`BFK6_Bootloader.exe`.

Confirmed distinct from Protocol A/B by direct comparison: different header
byte (`0xAA` vs `0xA5`), an extra trailing `0xEF` byte Protocol A/B doesn't
have, and a different fixed-header field layout (1-byte `cmdArgs` here vs. a
2-byte "package number" in Protocol B). The one thing shared is the CRC
algorithm (see below) — byte-for-byte identical to `CRC_ValidationCalc()` in
`src/Driver/crc.c` — which is a strong signal both protocols come from the
same codebase lineage even though they're otherwise unrelated.

## Physical serial parameters

- 115200 baud, 8 data bits, 1 stop bit, no parity (same USART1 pins/settings
  documented elsewhere in this repo — PA9 TX / PA10 RX).
- DTR and RTS are both asserted (set true) before the port is opened. The
  tool does **not** toggle either line to force the radio into bootloader
  mode (no ESP32-style auto-reset trick observed) — entry is purely the
  physical orange-key power-on sequence. The DTR/RTS assertion may just be a
  "leave them in a sane default state" habit rather than something the
  device depends on; not confirmed either way.
- The port is opened at 115200 baud from the very start for the normal
  (orange-key) flashing path — there is no separate slower "wake" baud rate
  used in that path. (A different, unused-by-default code path *does* exist
  that sends a raw byte burst before any framed command and switches baud
  rates mid-handshake — see "Two different connection paths" below. It is
  not the one this repo's users need.)

## Frame format (both directions, PC→radio and radio→PC)

```
byte 0        : 0xAA               (PACKAGE_HEADER, fixed)
byte 1        : cmd                (1 byte, see command table)
byte 2        : cmdArgs            (1 byte — command-specific argument; 0x06 means "success" in a response)
bytes 3-4     : dataLen, big-endian (dataLen >> 8, then dataLen & 0xFF)
bytes 5..5+N-1: data[0..N-1]        (N = dataLen bytes of payload)
bytes 5+N,5+N+1: crc, big-endian    (crc >> 8, then crc & 0xFF)
byte 5+N+2    : 0xEF               (PACKAGE_END, fixed)
```

Total frame length is always `8 + dataLen` bytes. `dataLen` is a 16-bit
big-endian byte count (not including the 8-byte header/trailer overhead).

**CRC** covers bytes 1 through `4+dataLen` inclusive — i.e. `cmd`, `cmdArgs`,
the two length bytes, and the payload — but **not** the leading `0xAA` and
**not** the CRC/trailer bytes themselves. It's CRC-16/XMODEM: polynomial
`0x1021`, initial value `0`, no final XOR, MSB-first, processed one byte at a
time (XOR the byte into the top 8 bits of a running 16-bit register, then
shift left 8 times, XORing in the polynomial whenever the top bit is set
before each shift). This is exactly the algorithm already in this repo as
`CRC_ValidationCalc()` (`src/Driver/crc.c`) — confirmed by direct
side-by-side comparison of the CIL against that C function, instruction for
instruction.

**Receiver framing note (observed behavior, PC side):** when waiting for a
response, the tool reads one byte at a time until it sees `0xAA`, silently
discarding anything else before it (a lightweight resync against stray
bytes). It does not appear to validate the response's own trailing `0xEF`
byte at all — that byte is read into the buffer but never checked. Don't
assume the radio is equally lenient in the PC→radio direction; there's no
device-side source to check this against, so a real implementation should
send well-formed frames regardless.

## Command bytes

| Value | Name | Direction | Notes |
|---|---|---|---|
| `0x01` | `CMD_HANDSHAKE` | PC→radio | Payload is the ASCII string `"BOOTLOADER"` (10 bytes, no NUL terminator). First command sent in the normal (orange-key) flow. |
| `0x02` | `CMD_GETTYPE` | — | Declared but **never sent or otherwise used** anywhere in the decompiled logic. Vestigial. |
| `0x03` | `CMD_UPDATE` | PC→radio | One 1024-byte firmware data page. `cmdArgs` is a sequence counter (see "Data transfer" below). |
| `0x04` | `CMD_UPDATE_DATA_PACKAGES` | PC→radio | Announces the total page count before transfer starts. |
| `0x42` | `CMD_INTO_BOOT` | PC→radio | Only used on the "Auto Update" (remote-wake) path — see below. Not part of the normal orange-key flow. |
| `0x45` | `CMD_UPDATE_END` | PC→radio | Sent after the last data page; radio's ack to this ends the session successfully. |
| `0xEE` | `CMD_INTO_ERASE_MODE` | — | Declared but **never sent or otherwise used**. Vestigial (erasing appears to be handled implicitly by the device between/around `CMD_UPDATE` pages, not explicitly commanded by the PC). |

A **response** frame reuses `cmd` to echo back the request command it's
acknowledging, with `cmdArgs == 0x06` meaning success. E.g. after sending a
`CMD_UPDATE` (`0x03`) page, a successful ack comes back as `cmd=0x03,
cmdArgs=0x06`. This is a plain echo, not a distinct "next state" instruction
— the PC side's own state machine decides what to do next based on which
command just got a `0x06`.

## Error responses

When a response's `cmdArgs != 0x06` (and its CRC still checks out), `cmd`
instead carries one of these values:

| Value | Meaning | PC tool's reaction |
|---|---|---|
| `0xE1` | Handshake code error | Fatal — abort, close file/port. |
| `0xE2` | Data verification error | **Recoverable** — resend the last frame (goes through the normal retry path, see below). |
| `0xE3` | Address error | Fatal — abort. |
| `0xE4` | Flash write error | Fatal — abort. |
| `0xE5` | Command error | Fatal — abort. |

A frame that fails CRC verification entirely (`Verify == false`) is treated
as no response at all — the PC just keeps polling until either a valid frame
arrives or the timeout below fires.

## Timeout and retry

Each outstanding request arms a 2000ms timer when sent. If it fires before a
valid response arrives, the tool treats that exactly like an `0xE2`
data-verification error: retry. Retry budget is 5 attempts *per stage*
(`cntRetry` starts at 5 and is reset back to 5 — along with a separate,
apparently-unused `cntError` counter reset to 3 — every time a stage
succeeds). A retry resends the exact same previously-built frame verbatim
(not rebuilt). After 5 failed retries (6 total attempts including the
original) the whole transfer aborts with a "Failed!" message.

## Two different connection paths

The tool has two entry points, both ending up in the same core state
machine, differing only in how the very first step is skipped or not:

- **"Download" button** (the normal, relevant path for this project — the
  user has already held both orange keys during power-on, so the radio is
  already sitting in the factory bootloader waiting for commands). The tool
  sets an internal `flagPTTPress = true`, which causes the handshake routine
  to skip straight to sending `CMD_HANDSHAKE` (`0x01`, `"BOOTLOADER"`) as the
  very first frame — no raw byte burst, no baud-rate switch mid-session.

- **"Auto Update" button** (`flagPTTPress = false`) — intended to remotely
  wake a bootloader on a radio that's currently running its normal
  application firmware, without the user physically holding any keys. This
  path first sends a raw (non-framed) byte sequence — three fixed byte
  tables described below — and waits for two separate single-byte `0x06`
  ACKs, closing and reopening the port at 115200 baud partway through,
  before finally landing on sending `CMD_INTO_BOOT` (`0x42`) as a proper
  framed command, whose successful ack is what then triggers
  `CMD_HANDSHAKE`. **This path is almost certainly not relevant to this
  project** — this repo's application firmware (`src/CPS/ProgromFlash.c`)
  doesn't appear to implement anything resembling this raw wake sequence, so
  there'd be nothing on the radio side to answer it. Documented here for
  completeness/in case that assumption turns out wrong, but a Python
  flasher should target the orange-key ("Download") path.

  The three raw byte tables sent in this path (extracted directly from the
  `.exe`'s data section, not yet decoded to a "why these specific bytes"
  explanation): a 7-byte table `FF FF 80 00 3F FF F0`, a per-model 8-byte
  table (only one model — index 0 — actually exists in this build:
  `03 FF FF FF FF FF FF FF`; `MODELTYPE` is hardcoded to `0` in the
  constructor with no UI or code path that ever sets it otherwise), then a
  single byte `0x55`, sent in that order; after the first `0x06` ACK, a
  6-byte table `00 00 00 FF FF FF` is sent, and after the second `0x06` ACK
  the port is closed, reopened at 115200 baud, and the tool sleeps 20ms
  before proceeding. These look like a hand-crafted bit pattern meant for
  some kind of UART auto-baud/wake detection on the device side, but that's
  an inference, not something confirmed from the PC-side code alone.

## Session sequence (orange-key / "Download" path — the one to implement)

1. Open the serial port as described above (115200 8N1, DTR/RTS high).
2. Send `CMD_HANDSHAKE` (`0x01`) with payload = ASCII `"BOOTLOADER"`
   (`cmdArgs = 0`, `dataLen = 10`). Wait for a valid ack (`cmd=0x01,
   cmdArgs=0x06`), applying the timeout/retry rules above.
3. Compute `totalPackages = ceil(fileLength / 1024)`. Send
   `CMD_UPDATE_DATA_PACKAGES` (`0x04`) with a **1-byte** payload containing
   that count (`cmdArgs = 0`, `dataLen = 1`). Wait for ack (`cmd=0x04,
   cmdArgs=0x06`).

   **Caution:** the original tool truncates `totalPackages` to a single byte
   here (`(byte)totalPackage`), which silently wraps for files needing more
   than 255 pages — i.e. firmware images larger than 255 × 1024 = 261,120
   bytes (255KB). This repo's builds are currently around 85–150KB (well
   under that), so it hasn't mattered in practice, but a from-scratch
   implementation should decide deliberately whether to replicate this
   limitation (for wire compatibility with the existing device-side
   bootloader, in case it also only expects/uses one byte) or treat it as a
   bug to avoid — this can't be resolved from the PC-tool code alone; would
   need to observe real device behavior or find bootloader-side source.

4. For each 1024-byte page of the file, in order, starting from a 0-based
   sequence counter that **wraps at 256** (it's stored as a single byte,
   incrementing by 1 each page, no other framing to distinguish page 300
   from page 44):
   - Read up to 1024 bytes from the file.
   - If this read is short (i.e. this is the last, partial page), zero-pad
     the remainder up to exactly 1024 bytes. The frame is always exactly
     1024 bytes of payload regardless of how much real file data remains.
   - Send `CMD_UPDATE` (`0x03`) with `cmdArgs = <sequence counter, then
     increment>`, `dataLen = 1024`, `data = <the 1024-byte page>`.
   - Wait for ack (`cmd=0x03, cmdArgs=0x06`) before moving to the next page.
   - (The original UI computes a progress percentage here as
     `sequenceCounter * 100 / totalPackages` for display purposes only —
     not part of the wire protocol.)
   - If the file read at the top of this step returned 0 bytes (i.e. the
     previous page was exactly the last one and the file is now fully
     consumed with no partial page pending), skip sending another page and
     go directly to step 5 instead.
5. Send `CMD_UPDATE_END` (`0x45`) with `cmdArgs = 0, dataLen = 0` (no
   payload). Wait for ack (`cmd=0x45, cmdArgs=0x06`). On success, the
   transfer is complete; close the file.

No explicit erase command and no explicit flash address are ever sent by the
PC (the `CMD_INTO_ERASE_MODE` command and an `addr` field both exist in the
code but are never actually used/transmitted). This strongly implies the
factory bootloader manages erasing and the write address entirely on its own
— almost certainly writing sequentially starting from a fixed base address
just past its own 8KB (`0x8002000`, per this repo's linker script), advancing
by 1024 bytes per accepted `CMD_UPDATE` page, and presumably erasing whatever
flash sector(s) a page falls into before writing it. **This is inference,
not confirmed** — there's no bootloader-side source available to check it
against. See open questions below.

## Confidence and open questions

**High confidence** (read directly from unobfuscated CIL, cross-checked
against this repo's own CRC implementation): frame format, CRC algorithm,
command byte values, the orange-key session sequence in section above,
retry/timeout counts, the 1024-byte page size and zero-padding behavior, the
single-byte total-package-count truncation.

**Inferred, not confirmed** (would need either a real capture against
hardware or bootloader-side source, neither of which is available here):

- That the device-side factory bootloader actually implements erase/address
  management transparently as described. If it instead expects an explicit
  erase command or address field the PC tool simply never uses (e.g. because
  it assumes single-image full-flash replacement and never needed
  anything else), a from-scratch implementation that also omits them should
  still work — but if the real device has *some* other expectation not
  exercised by this particular tool version, that would only surface as a
  hardware-level failure, not something visible in this static analysis.
- Exact meaning/necessity of the DTR/RTS assertion.
- Whether the single-byte page-count truncation is a real compatibility
  requirement (device only reads 1 byte) or just an unnoticed bug in the PC
  tool that happens not to matter for images under 255 pages.
- The three raw handshake byte tables' purpose in the "Auto Update" path
  (believed but not confirmed to be an autobaud/wake pattern) — moot for
  this project's purposes per above, but flagged in case that changes.

**Before trusting this against a real radio:** the safest validation path is
to capture an actual `BFK6_Bootloader.exe` session against real hardware
with a serial sniffer (e.g. a USB-to-serial tap, or software capture on the
COM port) and diff the observed bytes against this document, rather than
trusting the static analysis alone for a first attempt at writing to a
device's program flash.
