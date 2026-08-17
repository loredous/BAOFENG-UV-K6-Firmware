# FSK Mesh Messaging — Design

**Date:** 2026-08-16
**Status:** Approved design, pre-implementation

## Summary

Radio-to-radio text messaging over the FD6818's built-in FSK modem, with
Meshtastic-style flood rebroadcasting so out-of-range radios are reached via
intermediate ones. Full on-radio UI: multi-tap composer, 10-message RAM inbox,
receive popup, unread badge. Four config items (callsign, TTL, enable, VFO
select) stored in existing spare bytes of `STR_RADIOINFORM`.

## Background / feasibility findings

- `src/Driver/DevFD6818.c` already contains a complete, unused vendor FSK API:
  `Rfic_EnterFSKMode(flagTx)`, `Rfic_FskTransmit()`, `Rfic_GetFskRxFlag()`,
  `Rfic_ReadFskData()`, `Rfic_ExitFSKMode()`, plus a parallel MDC-1200
  implementation. Registers 0x58/0x59/0x5C/0x5D/0x5F match the BK4819 FSK
  block register-for-register, so BK4819 community documentation applies.
- Modem config as shipped: 1200 bps (2400 via `FSK2400` define), sync word
  0x5665, fixed 16-byte packets (`FSK_LEN = 8` words), hardware CRC checked on
  read. The MDC code proves the length register (0x5D) accepts other sizes;
  we reprogram it per packet for variable-length frames.
- Precedent: joaquimorg's "Messenger" mod on the UV-K5/BK4819 uses the same
  modem the same way.

## Legal basis (US Part 97)

- Narrowband FSK data (F1D/F2D) is permitted on 2 m / 70 cm; 1200–2400 bps is
  far below the symbol-rate caps. No type acceptance required for amateur use.
  (Not legal on FRS/GMRS/MURS — operator's responsibility, same as voice.)
- §97.113(a)(4): protocol is publicly documented in this repo; the FD6818
  scrambler is forced OFF in FSK mode; no encryption.
- §97.119: every frame carries the originator callsign, and each relay writes
  its own callsign into the frame, so every transmission self-identifies.
  Transmit paths are suppressed until the user sets a callsign.
- Automatic retransmission of amateur signals above 50 MHz (digipeating) is
  established legal practice.

## On-air protocol

Single variable-length packet per message (chosen over fixed-size fragment
chains: at 1200 bps a max-size burst is ~0.5 s, so fragmentation buys little
and relay logic stays trivial — a relay re-emits the packet it heard). If
field testing shows long packets fail in weak signal, fragmenting is a
protocol version bump, not a redesign.

```
byte 0      magic / protocol version: 0xB6
byte 1      flags: [7:4] TTL remaining, [3:0] msg type (0 = text; 1-15 reserved)
bytes 2-7   originator callsign, 6 chars, space-padded (A-Z, 0-9)
byte 8      message ID (rolling counter, assigned by originator)
bytes 9-14  last-relay callsign (= originator on first hop)
byte 15     text length N (0-48)
bytes 16..  text, N bytes
last 2      CRC16 (modem hardware, verified on RX)
```

- Character set: uppercase A–Z, 0–9, space, basic punctuation (what the
  12-key composer can enter and the 6x12 flash font renders).
- Dedup key: (originator callsign, message ID). 16-entry seen-ring; duplicates
  arriving via other paths are dropped silently.
- Relay rule: if TTL > 0 and not a duplicate — decrement TTL, overwrite
  last-relay with own callsign, retransmit after channel-clear + random
  200–800 ms backoff. TTL 0 is never relayed.
- Broadcast only in v1: no destination field. Every radio in the mesh shows
  every message. Directed messages fit the reserved msg-type bits later.
- UI shows "via XXXXXX" when last-relay differs from originator.

## Mesh engine (`src/App/AppMesh.c`)

Runs entirely from the existing cooperative scheduler; no new blocking loops.

**Listening.** With mesh enabled, FSK RX (`Rfic_EnterFSKMode(0)`) is armed
whenever the radio is parked idle in normal RX: main screen, `RX_READY`, no
voice RX in progress, not scanning / FM / weather / menu / TX, and the parked
frequency is the mesh frequency (per VFO select). `App_10msTask()` polls
`Rfic_GetFskRxFlag()`; on a hit: read, validate magic + CRC, dedup, store to
inbox, beep, popup. Leaving idle state disarms FSK; returning re-arms.

*Hardware-test flag:* confirm voice RX audio/squelch is unaffected with the
FSK demod armed (`Rfic_EnterFSKMode` touches gain reg 0x70 and int-mask 0x3F).
Fallback if not: arm FSK only while squelch is closed.

**VFO select (Active / A / B).** "Active" follows `switchAB`. Mesh RX arms
only when the parked frequency is the mesh side's frequency; dual-watch
continues to work, mesh is simply deaf during other-side polls (the same price
dual-watch charges voice).

**Transmit (originate and relay share one path).** Wait channel-clear
(squelch closed) plus randomized backoff (relay only) → key TX via the normal
TX state machine → `Rfic_EnterFSKMode(1)` → burst (blocks up to ~0.5 s,
accepted) → `Rfic_ExitFSKMode()` → unkey → return to RX and re-arm.
`CheckFreqInTxFreqRange()` gating applies unchanged — mesh can never transmit
where voice couldn't.

**Relay queue.** Single-slot pending-relay buffer + backoff timer decremented
in `SysTickHandler()` (house timer convention). A newer relayable packet
replaces a pending one; flood redundancy makes dropped relays cheap.

**Power save.** Mesh-enabled suppresses power-save RX duty cycling (bursts
arriving in a sleep window would be lost). Battery cost noted to the user.
Wake-on-long-preamble is a possible v2.

## Config & storage

All in existing `STR_RADIOINFORM` spare bytes — struct stays 64 bytes, flash
layout and CPS untouched (the CPS round-trips the block opaquely):

- `remain0[6]` → `meshCallsign[6]`: 6 chars, space-padded, default blank.
- `remain1` → `meshCfg`: b0 enable · b2:b1 VFO select (0 Active, 1 A, 2 B) ·
  b5:b3 initial TTL (0–7) · b7:b6 spare.

Persistence rides `Menu_ExitMode()` / existing 0x9000 save. Defaults in
`RadioDataReset.c`: mesh off, TTL 3, VFO Active, callsign blank.

**Menu items** (appended before `S_INFO`; bump `MENU_MAX_CNT`; edit all five
index-aligned tables together):

| Item | Values | Notes |
|---|---|---|
| `MESH` | OFF / ON | |
| `MESH TTL` | 0–7 | 0 = originate only |
| `MESH VFO` | ACTIVE / A / B | |
| `MESH CS` | 6-char text entry | reuses `S_PONMSG` editor pattern |

**Callsign guard.** Blank callsign: RX/inbox work, but originate *and* relay
are suppressed; attempting to send pops "SET CALLSIGN". The splash CALLSIGN
feature keeps using `powerOnMsg` — independent fields, deliberate mild
duplication (different lengths/charsets).

## UI

New run mode `MODE_MESH` (`WORKMODE_Type`), `KeyProcess_Mesh()` dispatched
from `AppRunTask()`, screens in new `src/Gui/DisplayMesh.c`. Entry: "MESH"
added to the side-key function list.

Screens:
1. **Inbox** — 10 slots, RAM-only (lost at power-off, by design), newest
   first; callsign + preview per line, `*` = unread. Up/Down scroll,
   Menu open, Exit back.
2. **Read view** — full wrapped text + "via XXXXXX" line. Exit to inbox.
3. **Composer** — multi-tap keypad (2=ABC … 0=space, `*` punctuation cycle,
   `#` backspace; key roles borrowed from the `S_PONMSG` editor), max 48
   chars. Menu = send → channel-clear check → burst → "SENT" / "BUSY".

Passive surfaces:
- **Receive popup** on the main screen: beep + callsign/text in the work area
  until timeout or keypress; stored unread regardless.
- **Status-bar envelope** indicator (new paged-format bitmap in
  `BitMap.c`); count not shown in v1. Shown while any message is unread,
  cleared as messages are opened.

RAM budget: 10 × 64 B inbox + relay buffer + dedup ring ≈ ~900 B of `.bss` —
comfortable within the ~17 K shared region.

## Out of scope (v1)

- Directed/addressed messages (reserved msg-type bits)
- Flash-persisted inbox
- Packet fragmentation
- Wake-on-preamble power saving
- AX.25/APRS interop (separate feature; hardware modem cannot do Bell 202)

## Testing

No emulator or test suite exists; verification is on hardware:
1. Bench: two radios, same frequency — send/receive, inbox, popup, badge.
2. FSK-armed voice RX regression (the hardware-test flag above).
3. Relay: three radios, middle one relaying (ends out of range of each
   other or forced via TTL/attenuators); verify dedup (no relay storms),
   "via" display, TTL exhaustion.
4. Interaction sweep: scan, dual-watch, FM mode, menu, PTT mid-receive,
   power save disabled while enabled-mesh, TX gating on a locked band.
5. Regression: codeplug read/write via CPS with mesh config set (spare-byte
   round-trip).
