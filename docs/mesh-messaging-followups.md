# Mesh Messaging — Follow-up Investigations

Running backlog of ideas/issues to look into for the FSK mesh messaging
feature (`src/App/AppMesh.c`, `src/App/MeshProto.c`, `src/Driver/DevFD6818.c`
mesh functions), beyond what's in the original design doc
(`docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md`). Not
scheduled — add items as they come up, check them off or expand into a
proper design doc when one gets picked up.

## RX reliability: message ACK + retry (done, direct-hop only)
Implemented per `docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md`: a
single-fragment `MESH_MAGIC_ACK` frame, sent once per received message
(deduped the same way regular messages are), and a sender-side retry state
machine (`meshDat.sendState`, driven from `MeshTask()`) that retransmits up
to 3 times with a stepped+random backoff if no ACK arrives, showing live
status in the send popup.

Deliberately out of scope, still open if it turns out to matter in practice:
- **ACK relaying / multi-hop delivery confirmation.** The ACK is direct-hop
  only (no relay/TTL) -- a message that only reached its recipient via a
  relay cannot be confirmed back to the original sender this way; the
  sender will retry 3 times and show "NO ACK" even though the message
  actually arrived.
- **Per-recipient ACK list.** Only a single delivered/not-delivered flag is
  tracked, not who specifically ACKed.
- **A "sent messages" history/folder.** Only the single most recently sent
  message is tracked; starting a new compose abandons tracking of the
  previous one.
- **No deadline on the sender's busy-channel retry loop.** If Mesh_TxMessage()
  returns MESH_TX_BUSY when a scheduled retry fires, Mesh_SendRetryOrFail()
  reschedules a short backoff without consuming one of the 3 retransmits and
  without any overall cap -- on a simplex frequency that stays busy
  indefinitely, sendState stays MESH_SEND_WAITING (and the "SENT" popup stays
  pinned) forever. Accepted as-is: non-damaging (periodic non-transmitting
  busy-checks only), and self-recoverable at any time by starting a new
  compose (Mesh_ComposeStart() unconditionally resets sendState to IDLE).
  Revisit only if this turns out to matter in practice; fixing it properly
  needs a new wall-clock deadline field on meshDat, which would mean revisiting
  the already-committed Task 2 struct.

## Open items

### PC/serial bridge for mesh messaging
Investigate exposing mesh send/receive over USART1 so a computer can
compose/read messages without using the radio's keypad/T9 UI. Things to
work out:
- USART1 is already multiplexed for the CPS protocols (`ProgromFlash.c`,
  handshake-triggered `MODE_PROGRAM`/`MODE_FLASH_PROGRAM`) and shares the
  PA10 RX pin with `PTT_GetKeyVal()` (see the CLAUDE.md gotcha) — a new
  mesh-over-serial mode needs its own unambiguous entry handshake distinct
  from `"PROGRAMBF-K6PROU"`, and needs to coexist with (or explicitly
  preempt) PTT detection while active.
- Framing: reuse the Protocol-B-style `A5 | cmd | ... | crc` packet framing
  from `EnterFlashProgromMode()`, or something simpler/text-based (e.g.
  line-oriented) since this is a much lower-throughput, more
  interactive/host-driven use case than bulk flash programming.
- Whether this runs as a full blocking mode like the existing programming
  modes (nothing else in the scheduler runs), or as a lightweight
  passthrough that layers on top of normal operation so the radio keeps
  working normally while a PC session is attached.
- Inbox sync: does the PC just get a live feed of new messages
  (`Mesh_HandleRxFrame` fan-out), or does it also need to read/replay the
  existing 10-slot RAM inbox (`meshInbox[]`, which is not flash-persisted —
  see "Out of scope (v1)" in the design doc)?
- Compose/send from the PC needs the same callsign-set and TX-gating checks
  `Mesh_SendText()` already enforces — don't bypass `MeshProto_CallsignValid()`
  or the TX-forbid/band checks just because the trigger came from serial.
