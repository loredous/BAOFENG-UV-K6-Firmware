# BAOFENG UV-K6x Firmware (Custom Fork)

## Introduction

This repository is a fork of the original [BAOFENG-UV-K6-Firmware](https://github.com/cnt7/BAOFENG-UV-K6-Firmware) source for the Baofeng UV-K6 / UV-K6 Plus / K63 handheld transceivers. It builds on top of the original CNT7 release and adds new features on top of the stock firmware behavior. The original upstream README has been preserved as [README_OG.md](README_OG.md).

The code is written in C and targets the KD32F328CB (ARM Cortex-M0) MCU on the radio's mainboard. There is no RTOS and no emulator — the radio itself is the only test environment.

## New Features in This Fork

### HRV + Callsign Boot Splash

The stock `POWER ON TYPE` menu setting (`LOGO` / `MESSAGE` / `VOLTAGE`) gains a 4th option: **CALLSIGN**. Selecting it draws the redrawn HRV shield badge logo alongside your callsign (entered via the existing power-on message field), rendered vertically down the right side of the screen using the radio's built-in font rather than a baked-in bitmap. The stock HRV logo has also been redrawn as a cleaner shield badge for the plain `LOGO` option.

See [`docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md`](docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md) for the full design writeup.

### CAT Control over the Programming Serial Port

The radio now accepts a lightweight CAT (Computer Aided Transceiver) command protocol over the same USART1 programming cable connection used for CPS/codeplug uploads (115200 8N1). Commands are ASCII lines beginning with `$` and terminated with `\r` or `\n`, and coexist with the existing CPS handshake without interfering with it.

Currently supported:

| Command | Description |
|---|---|
| `$F\r\n` | Query the active VFO's receive frequency, in whole Hz |
| `$F<freq>\r\n` | Set the active VFO's receive frequency, in whole Hz (e.g. `$F145090000\r\n` for 145.090000 MHz) |
| `$FA\r\n` / `$FB\r\n` | Query VFO A's / B's receive frequency, regardless of which side is active |
| `$FA<freq>\r\n` / `$FB<freq>\r\n` | Set VFO A's / B's receive frequency, without changing which side is active |
| `$P\r\n` | Query the active VFO's TX power: `0` = HIGH, `1` = LOW |
| `$P<0\|1>\r\n` | Set the active VFO's TX power |
| `$PA\r\n` / `$PB\r\n` | Query VFO A's / B's TX power |
| `$PA<0\|1>\r\n` / `$PB<0\|1>\r\n` | Set VFO A's / B's TX power |
| `$V\r\n` | Query the active VFO, `A` or `B` |
| `$VA\r\n` / `$VB\r\n` | Switch the active VFO to A / B |

Notes:
- No space is allowed between the command letter, the optional `A`/`B` side selector, and any argument.
- `F` and `P` default to the active VFO when no `A`/`B` side selector is given.
- Frequency-set only works while the target side is in **VFO mode** — channel mode returns `ERR\r\n`.
- Successful commands reply `OK\r\n` (or the requested value for queries); failures reply `ERR\r\n`.
- Because `PTT_GetKeyVal()` shares PA10 with USART1_RX, PTT behavior can be affected while a CAT/programming cable is connected.

A small CLI client for this protocol is included at [`tools/baocat.py`](tools/baocat.py) (stdlib-only, no `pyserial` required):

```bash
python3 tools/baocat.py -f                    # read the active VFO frequency
python3 tools/baocat.py -f 145.090            # set it (MHz, kHz-shorthand, or whole Hz all accepted)
python3 tools/baocat.py -f 145.090 --side B   # set VFO B's frequency without switching to it

python3 tools/baocat.py -x                    # read the active VFO's TX power
python3 tools/baocat.py -x LOW                # set it (HIGH or LOW)
python3 tools/baocat.py -x HIGH --side A      # set VFO A's TX power

python3 tools/baocat.py -a                    # read the active VFO (A or B)
python3 tools/baocat.py -a B                  # switch the active VFO to B
```

### Mesh Messaging (FSK)

The radio can send and relay short text messages to other radios over the FD6818's built-in FSK modem — no additional hardware. Messages are 1200 bps FSK bursts on the current mesh frequency, flood-relayed hop-by-hop (Meshtastic-style) up to a configurable TTL so out-of-range radios can be reached via intermediate ones; every frame carries the originator's callsign and gets restamped with each relay's callsign. See [`docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md`](docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md) for the full protocol, legal analysis, and design rationale.

**Menu items** (`MENU` → scroll to just before `VERSION`):

| Item | Values | Default |
|---|---|---|
| `MESH` | OFF / ON | OFF |
| `MESH TTL` | 0–7 (0 = originate only, never relay) | 3 |
| `MESH VFO` | ACTIVE / A / B — which side the modem listens/transmits on | ACTIVE |
| `MESH CALLSIGN` | 6-character text field; A–Z and 0–9 only, other characters are dropped on save | blank |

**Opening the messenger:** assign the `MESH` function to a side key via the `PF1` / `PF1 LONG PRESS` / `PF2` menu items (the same list `SCAN`/`VOX`/`FM`/`SOS` live in) and press it from the main screen.

**Screens and keys:**
- **Inbox** (up to 10 messages, newest first, RAM only): `Up`/`Down` scroll, `Menu` opens the selected message, `*` starts a new message, `Exit` leaves the messenger.
- **Read view:** the full 48-character message text (3 rows of 20) plus a "via `CALLSIGN`" line when it arrived through a relay. `Exit` returns to the inbox.
- **Composer:** old-style multi-tap keypad text entry — `2`–`9` cycle letters (pause 2 s, or press a different key, to advance to the next character — so `HELLO` is `44 33 555 <pause> 555 666`), `0` = space, `*` cycles punctuation, `#` backspaces, `Menu` sends (shows `SENT`, `BUSY` if the channel wasn't clear — retry — or `TX DISABLED` if transmitting is refused on this band/frequency), `Exit` cancels.

**Legal notes (US Part 97):** narrowband FSK data is permitted on 2 m/70 cm amateur allocations at these bit rates, but it is not legal on FRS/GMRS/MURS — that's on the operator, same as voice. The on-air protocol is fully documented in the design spec above (§97.113(a)(4)). The FD6818 scrambler is forced off whenever the modem is in FSK mode. Every frame self-identifies with a callsign (§97.119): transmitting (originating or relaying) is refused with a `SET CALLSIGN` prompt until `MESH CALLSIGN` is set; receiving works with a blank callsign.

**Other behavior to know:**
- The inbox lives in RAM only and is cleared on power-off/reset by design — nothing is written to flash.
- A message arriving while another is still queued for relay: the relay is dropped if it cannot be sent within 3 seconds.
- The protocol codec has host-side unit tests: `make test` (native `gcc`, no radio or ARM toolchain needed).
- Turning `MESH` on disables the radio's RX power-save duty cycling (a burst arriving during a sleep window would be lost), which costs battery life while mesh is enabled.

**Hardware verification checklist.** This feature was implemented and host-tested (protocol framing/CRC unit tests, both firmware build systems) without an attached radio, so the following need bench confirmation before/while relying on it in the field — none of these have been verified on real hardware yet:
- Two radios on the same frequency: send, receive, inbox, receive popup, and the unread indicator (envelope) in the status bar all work end to end. The envelope is a presence indicator only — v1 does not show a count.
- FSK FIFO word byte order: if a received callsign shows up byte-swapped, swap the packing in `MeshProto_BytesToWords`/`MeshProto_WordsToBytes` (`src/App/MeshProto.c`).
- Voice RX/squelch behaves normally with the FSK demod armed for mesh listening; if it doesn't, fall back to arming the demod only while squelch is closed.
- FSK FIFO depth: `Rfic_MeshTransmit` pushes all 32 words before asserting `fsk_tx_en` (the vendor path pushes 8). If the FD6818 FIFO is shallower than 64 B, frames truncate silently — the most likely cause of "nothing works".
- `Rfic_MeshTransmit`'s fixed 520 ms TX hold (`src/Driver/DevFD6818.c`) is enough to clock out a full 64-byte frame at 1200 bps without truncation; raise it if frames get cut short on air.
- `g_radioInform.sqlLevel == 0` is expected to skip busy-channel detection entirely (treat channel as always clear) — confirm that's the intended behavior at squelch level 0.
- Three-radio relay test: dedup (no relay storms), the "via `CALLSIGN`" display, and TTL exhaustion (TTL 0 frames never relayed).
- Interaction sweep with mesh on and off: scan, dual-watch, FM mode, DTMF, VOX, TOT, PTT mid-receive, and TX band gating all behave the same as with mesh off.
- CPS codeplug round-trip (read, write back) with mesh config set — callsign/TTL/VFO survive, confirming the spare-byte layout in `STR_RADIOINFORM` round-trips opaquely through the existing CPS protocol.

### English-Translated Bootloader (`BFK6_Bootloader_en.exe`)

The stock `BFK6_Bootloader.exe` flashing tool ships with a Chinese-only UI. This fork bundles an English-localized build, `BFK6_Bootloader_en.exe`, produced by directly translating the original tool's UI resources — it's a drop-in replacement with the same flashing workflow, just in English. See the [Uploading](#uploading) section below.

## Building

This fork keeps both of the original build paths in sync — see [`CLAUDE.md`](CLAUDE.md) for full details, including known cross-platform build gotchas and a from-scratch toolchain setup guide.

### PlatformIO (primary)

```bash
pio pkg install -g -p https://github.com/cnt7/BAOFENG-UV-K6-Firmware
pio run
```

Output binaries land in `./out/` as `bfk6-<timestamp>.bin`.

### Makefile (bare `arm-none-eabi-gcc`)

```bash
make
```

Produces `bf_uvk6`, `bf_uvk6.bin`, and `bf_uvk6.hex` in the repo root, plus a size report. Useful as a fallback if the PlatformIO `openradiox` platform's pinned toolchain version isn't available from the package registry.

On Linux, install the OpenOCD udev rules once so the programming cable is accessible without root:

```bash
sudo cp ~/.platformio/packages/tool-openocd-kd32/contrib/60-openocd.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

## Uploading

Flashing requires a UV-K6 programming cable and, on Windows, `BFK6_Bootloader.exe` (or the English-localized `BFK6_Bootloader_en.exe` — see above):

1. Power off the radio.
2. Connect the programming cable.
3. Hold both ORANGE side keys while powering on — the screen shows "UPDATE".
4. Run `BFK6_Bootloader.exe`, select the built `.bin` file and the correct COM port.
5. Click "按两个侧键开机进入升级 (Power on with side buttons pressed to Enter Upgrade)" — or, in `BFK6_Bootloader_en.exe`, the equivalent English-labeled button — to flash.

## License

Released under the BFPL-1.0 license — see [LICENSE](LICENSE).

## Credits

Based on upstream work by Baofeng and the CNT7 / BD4VOW contributor group — see [README_OG.md](README_OG.md) for the original credits. Thanks to all upstream contributors for the reverse-engineering and tooling that made this fork possible.
