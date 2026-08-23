# FSK Mesh Messaging — Frame Fragmentation Design

## Summary

Fixes the root cause of mesh messages never being received: the on-air frame
format (`MESH_FRAME_BYTES = 64`, defined in
`docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md`) exceeds the
FD6818's real FSK FIFO depth. Bench testing (two radios, debug UART
instrumentation added to `AppMesh.c`/`DevFD6818.c` during the original bug
investigation) showed that only the first 16 bytes of every transmitted
64-byte frame ever arrive as real data; every word after that reads back as
a repeat of the frame's first word. 16 bytes matches `FSK_LEN` (`= 8` words),
the frame size already used by this driver's other, vendor-original FSK
paths (`Rfic_EnterFSKMode`/`Rfic_FskTransmit`/`Rfic_ReadFskData`,
MDC1200) — strong evidence the FIFO is fixed at that depth in hardware, not
just under-configured in software.

This replaces the single 64-byte frame with a small fixed metadata frame
plus one or more 16-byte continuation frames carrying the message text, all
sent as one continuous over-the-air transmission (one PTT key-up covering
every fragment of a message).

## Background

See the original design doc for the feature's overall scope, legal basis,
and UI — none of that changes here. This document only replaces its
"On-air protocol" section's frame layout and the parts of "Mesh engine" that
depend on it (TX sequencing, RX frame handling).

Also see `docs/bootloader-protocol.md` for unrelated reverse-engineering
context from the same investigation session (documents the separate factory
bootloader protocol; not used by anything in this design).

## On-air protocol

Two fragment shapes, both exactly 16 bytes (8 words) — the confirmed real
FSK FIFO depth for this radio.

### Frame 0 — metadata

```
offset  size  field
0       1     magic = 0xB6 (MESH_MAGIC)
1       1     ttl (bits 7:4) | msgType (bits 3:0) -- same packing as before
2-7     6     origCs -- originating callsign, space-padded ASCII
8       1     msgId
9-14    6     relayCs -- callsign of whoever last relayed this (== origCs if not yet relayed)
15      1     fragCount -- total fragments in this message, INCLUDING this one
```

Byte-for-byte identical to the first 16 bytes of the old 64-byte frame,
except byte 15 changes meaning from "text length" to "fragment count". This
layout is the part that has already been confirmed, over the air, to
transmit and receive correctly in every bench test so far — reusing it
unchanged minimizes new risk.

### Continuation fragment

```
offset  size  field
0       1     magic = 0xB7 (MESH_MAGIC_CONT) -- distinct from frame 0's magic
1       1     msgId -- must match the frame 0 currently being reassembled
2       1     fragIdx -- 1-based; frame 0 is conceptually fragment 0
3       1     textLen -- valid bytes in this fragment's text field, 0-12
4-15    12    text -- ASCII message bytes; unused trailing bytes are undefined and MUST be ignored (not trusted as padding), only textLen bytes are valid
```

`msgId` is duplicated here (rather than relying purely on transmission
order) so a fragment that doesn't belong to the in-progress reassembly can
be detected and dropped instead of silently corrupting an unrelated message
— defense against a lost/corrupted frame 0 leaving stale reassembly state.

### Limits

`MESH_TEXT_MAX` stays 48 (unchanged compose UI, unchanged
`STR_MESH_MSG.text[48]` inbox storage). 48 ÷ 12 bytes/fragment = exactly 4
continuation fragments for a full-length message, so a message is at most 5
physical fragments (1 metadata + up to 4 text) — this number falls out of
the per-fragment payload size rather than being a re-imposed cap; the actual
constraint is "how many fragments fit in a reasonable transmission",
consistent with keeping the existing 48-byte buffers untouched.

## Mesh engine changes (`src/App/AppMesh.c`, `src/App/MeshProto.c`, `src/Driver/DevFD6818.c`)

### TX

`Mesh_SendText()` and `Mesh_TryRelay()` both still build a single
`STR_MESH_FRAME` in RAM exactly as today (same struct, same fields — `ttl`,
`msgType`, `origCs`, `msgId`, `relayCs`, `len`, `text`). What changes is the
step that puts it on the air:

1. From the `STR_MESH_FRAME`, build one frame-0 metadata fragment (`len`
   used only to compute `fragCount = 1 + ceil(len / 12)`, not transmitted
   itself) and `fragCount - 1` continuation fragments carrying 12 text bytes
   each (the last one carrying however many remain, 1-12).
2. Channel-busy check (`MeshChannelBusy()`) happens once, before anything is
   sent — not per fragment.
3. Key up: the same `Radio_EnterTxMode()` / PA-and-chain-settle sequence
   `Mesh_TxFrame()` already does, done exactly once for the whole message.
4. For each fragment in order: `Rfic_EnterMeshMode(1)`, the existing FIFO
   settle delay, `Rfic_MeshTransmit()` (now writing 8 words instead of 32).
5. Key down: the same teardown `Mesh_TxFrame()` already does (`Rfic_SetPA(0)`,
   `RF_PowerSet(..., PWR_OFF)`, `RxReset()`), done exactly once, after the
   last fragment.

Relay reuses this same builder/sender, fed from the relayed
`STR_MESH_FRAME` (with `ttl` already decremented and `relayCs` already
rewritten to this radio's callsign, exactly as today) instead of a freshly
composed message — no new relay-specific code path, same abstraction
boundary `Mesh_TxFrame()` already provides today between "I have a frame,
send it" and "how a frame gets composed".

### RX

New fields in `meshDat` (`STR_MESH`, `src/App/AppMesh.h`): an in-progress
reassembly buffer (up to 48 text bytes), the frame-0 metadata already parsed
(`origCs`, `relayCs`, `ttl`, `msgId`, `fragCount`), a count of continuation
fragments received so far, and a reassembly timeout (SysTick-decremented
`U16`, same pattern as `meshDat.relayDeadline`).

`MeshTask()`'s existing per-fragment receive loop (`Rfic_GetFskRxFlag()` →
`Rfic_ReadMeshData()` → re-arm via `Rfic_EnterMeshMode(0)`) is unchanged in
shape, just now runs once per physical fragment instead of once per
message, and dispatches on the received fragment's magic byte:

- **`0xB6` (frame 0):** validate it (magic, `msgType == 0`, `origCs`/`relayCs`
  printable ASCII, `fragCount` between 2 and 5 inclusive -- 2 is the minimum
  possible (frame 0 plus one continuation fragment, for a 1-12 char
  message; `Mesh_SendText()` already rejects `len == 0`), 5 is the maximum
  per the `MESH_TEXT_MAX = 48` limit above). If valid, this **starts a
  fresh reassembly**, discarding whatever partial reassembly (if any) was
  already in progress — a new frame 0 always wins over stale state. Reset
  the received-fragment count to 0 and arm the reassembly timeout.
- **`0xB7` (continuation):** validate it (magic, `textLen <= 12`, text bytes
  printable ASCII). If its `msgId` doesn't match the in-progress
  reassembly's `msgId`, or there's no reassembly in progress, discard it
  silently. Otherwise copy `textLen` bytes to
  `buffer[(fragIdx-1)*12 .. ]`, mark that fragment received, refresh the
  timeout.
- **Any validation failure** (bad magic, bad length, non-printable bytes):
  discard that fragment silently — same "untrusted over-the-air bytes"
  posture `MeshProto_Parse()` already documents today, just applied per
  fragment instead of once per message.

When the received-fragment count reaches `fragCount - 1` (every continuation
fragment present), reassembly is complete: hand off to the existing
`Mesh_HandleRxFrame()` logic unchanged — dedup check
(`MeshProto_DedupCheckAdd(origCs, msgId)`), store in `meshInbox[]`, UI
notify, and the existing TTL/relay-queue decision.

If the reassembly timeout expires before completion (a fragment was lost,
or the transmission ended early), the partial message is **silently
dropped** — no partial/placeholder display. This matches today's
already-best-effort, no-ack behavior (a single-frame message can already be
lost outright); real reliability is the separate ACK/retry item already
tracked in `docs/mesh-messaging-followups.md`, not something this change
attempts to solve.

### Driver layer (`src/Driver/DevFD6818.c`)

`MESH_FRAME_BYTES_RF`/`MESH_FRAME_WORDS_RF` shrink from 64/32 back to 16/8,
matching `FSK_LEN`. `Rfic_EnterMeshMode()`'s register `0x5D` write goes back
to `(16 - 1) << 8` instead of `(64 - 1) << 8`. `Rfic_MeshTransmit()` and
`Rfic_ReadMeshData()`'s loops shrink from 32 iterations to 8. The
`DelayMs(20)` settle fix from the earlier investigation (between loading the
FIFO and asserting `fsk_tx_en`) stays as-is, and now applies per fragment.

`MeshProto.h`/`MeshProto.c` (`src/App/MeshProto.c`, host-testable) need
their `MESH_FRAME_BYTES`/`MESH_FRAME_WORDS` constants updated to match, and
`MeshProto_Build()`/`MeshProto_Parse()` split conceptually into "build/parse
frame 0" and "build/parse a continuation fragment" — still pure functions
operating on fixed-size byte buffers, still host-testable the same way
`tests/host/` already exercises this module (test coverage needs updating
for the new shapes, not just the old one).

## Out of scope (unchanged from the original design, still applies)

Everything the original design doc already marked out of scope (addressed
messages, flash-persisted inbox, packet fragmentation as a *general*
concept was literally the thing marked out of scope there — this document
supersedes that specific line, since fragmentation turned out to be
required rather than optional). Also out of scope here, tracked separately
in `docs/mesh-messaging-followups.md`: message ACK + retry, a PC/serial
bridge, and reconciling Dual Watch with continuous mesh RX.

## Testing

Still no emulator/test suite beyond `tests/host/` for the pure-C protocol
functions; hardware verification plan:

1. Single-fragment-equivalent message (≤12 chars, so 1 metadata + 1
   continuation fragment) between two radios — confirms the basic fragment
   exchange and reassembly work at all.
2. Full-length message (48 chars, 5 fragments) — confirms multi-fragment
   reassembly, ordering, and the one-key-up-per-message TX sequencing sounds
   and behaves as one continuous burst rather than chattering PTT.
3. Reassembly-timeout path: interrupt a transmission mid-message (e.g. key
   up the sending radio then power it off before finishing) and confirm the
   receiving radio silently drops the partial message rather than showing
   garbage or hanging its reassembly state indefinitely.
4. Three-radio relay test (as already planned in the original design doc):
   confirm the relay reassembles fully before re-fragmenting and
   retransmitting with updated `ttl`/`relayCs`, and that dedup still
   prevents relay storms.
5. Re-run the debug UART instrumentation from the original bug
   investigation (`A`/`F`/`C`/`c`/`P`/`D`/`S` trail in `MeshTask()`) against
   the new fragment types until a real message is confirmed landing in the
   inbox end to end, then remove that instrumentation as a cleanup step
   once this design is confirmed working.
