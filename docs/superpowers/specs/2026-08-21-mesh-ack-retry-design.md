# FSK Mesh Messaging — Delivery ACK + Retry Design

## Summary

Adds best-effort delivery confirmation to mesh messaging: a recipient that
successfully reassembles and stores a message sends back a small ACK frame,
and the sender shows live delivery status and automatically retransmits
(up to 3 times, with a stepped+random backoff) if no ACK arrives. This
closes the "RX reliability: message ACK + retry" item in
`docs/mesh-messaging-followups.md`, scoped down per discussion:

- **Single delivered/not-delivered flag**, not a per-recipient list — any
  ACK from anyone marks the sent message DELIVERED. The mesh is broadcast,
  but the sender doesn't need to know *who specifically* got it, just that
  at least one node did.
- **ACK is direct-hop only** — it is not relayed and does not carry a TTL.
  A message that only reached the sender via a relay cannot be confirmed by
  this mechanism; that's an accepted limitation, not a bug (see
  "Out of scope" below).
- **One pending-send slot** — only the most recently sent message is
  tracked for ACK/retry, matching how compose already works today (one
  blocking send at a time, no send queue). Starting a new compose abandons
  tracking of the previous send.

See `docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md` and
`docs/superpowers/specs/2026-08-21-mesh-fragmentation-design.md` for the
messaging feature and on-air fragment format this builds on; both are
otherwise unchanged.

## On-air protocol: ACK frame

A third fragment magic byte, distinct from frame 0 (`0xB6`) and a
continuation fragment (`0xB7`). Sent as a single 16-byte fragment — no
frame-0/continuation split, since it carries no text:

```
offset  size  field
0       1     magic = 0xB8 (MESH_MAGIC_ACK)
1       1     msgId being acknowledged
2-7     6     origCs of the ORIGINAL message (space-padded ASCII, same encoding as elsewhere)
8-15    8     unused, zero-padded (reserved)
```

`origCs` + `msgId` together identify which sent message this ACK is for;
the sender matches both against its single pending-send slot
(`meshDat.sendMsgId` and its own callsign) before accepting the ACK.
`MeshProto_BuildAck()`/`MeshProto_ParseAck()` in `src/App/MeshProto.c`
follow the same shape as the existing frame0/continuation builder/parser
pairs — pure functions on a fixed 16-byte buffer, host-testable the same
way. `MESH_FRAGCOUNT_MIN`/`MAX` and the existing frame0/cont validation are
untouched; ACK is a fully separate frame kind with its own (much simpler)
validation: magic byte, and `origCs` printable ASCII.

## When an ACK is sent (recipient side)

Hooks into `Mesh_HandleReassembled()` (`src/App/AppMesh.c`), immediately
after the existing `MeshProto_DedupCheckAdd(f->origCs, f->msgId)` call
succeeds. That call already guarantees this code path runs at most once per
`(origCs, msgId)` pair per radio — exactly the "ack a given msgId only
once" requirement — so no separate ACK-dedup structure is needed.

On first-time acceptance of a message, queue an ACK send with a random
jitter before actually transmitting it, mirroring the existing relay-queue
pattern (`meshDat.pendingRelay`/`backoffTime`):

```
meshDat.pendingAck = 1;
meshDat.ackFrame = { msgId: f->msgId, origCs: f->origCs };  /* small, not a full STR_MESH_FRAME */
meshDat.ackBackoff = 100 + (SysTick->VAL % 400);   /* 100-500ms random jitter */
```

The jitter exists so that when multiple radios receive the same
transmission directly, their ACKs don't all key up in the same instant.
`MeshTask()` gains a check alongside the existing
`pendingRelay && backoffTime == 0` one: `pendingAck && ackBackoff == 0` →
send the queued ACK (channel-busy check first, same as every other mesh
TX). No deadline/expiry field is needed the way `relayDeadline` exists for
relay — an ACK is one small frame with a short jitter window, not worth the
extra state for the edge case of "channel busy for the entire jitter
window"; if that happens the ACK is simply sent a bit late (still fine,
since sender's ack-wait window is itself several times longer than the
jitter window, see below).

## Sender-side state: single pending-send slot

New fields on `meshDat` (`STR_MESH`, `src/App/AppMesh.h`) — small scalars,
no new large buffers:

```c
U8  sendState;      /* MESH_SEND_IDLE / _WAITING / _DELIVERED / _FAILED */
U8  sendMsgId;
U8  sendLen;
U8  sendRetryCount; /* number of retransmits sent so far, 0-3 */
U16 sendAckWait;    /* ms, SysTick-decremented; retry/fail fires at 0 while sendState == _WAITING */
```

Retransmission reuses `meshDat.composeBuf` directly instead of a second
252-byte text buffer: `Mesh_SendText()`'s only caller
(`KeyProcess_MeshCompose()`) already passes `meshDat.composeBuf` as the
text pointer, so once a message is sent, `composeBuf[0..sendLen-1]` already
holds exactly the bytes that were transmitted. This is a deliberate
coupling to `Mesh_SendText()`'s current single call site, not a general
"retry buffer" abstraction — noted with a comment at both ends
(`Mesh_SendText()` and `Mesh_ComposeStart()`) so it doesn't become a silent
trap if a second caller is ever added.

`Mesh_ComposeStart()` sets `meshDat.sendState = MESH_SEND_IDLE` before
resetting `composeLen`, so starting a new compose explicitly abandons
tracking/retry of the previous send (matches "one pending-send slot,
newest replaces oldest") rather than leaving stale state that would
retransmit garbage once `composeBuf` starts being overwritten by new
typing.

`origCs` for retransmission is always `g_radioInform.meshCallsign` (read
fresh each time, not stored) and `ttl` is always `MESH_TTL()` (read fresh
each time) — both match today's `Mesh_SendText()` behavior of reading
current config at send time; there's no meaningful scenario where a
message needs to remember stale ttl/callsign across its own retries.

## Retry timing (stepped + random)

```c
#define SEND_ACKWAIT_BASE_MS    1200
#define SEND_ACKWAIT_STEP_MS    800    /* added once per retry attempt already sent */
#define SEND_ACKWAIT_JITTER_MS  400    /* + random(0..400) */
```

Wait window after attempt N (N = 0 for the initial send, 1-3 for each
retransmit): `BASE + N * STEP + random(0, JITTER)`.

| After attempt | Window (ms)   |
|----------------|---------------|
| 0 (initial send) | 1200-1600 |
| 1 (retry 1)       | 2000-2400 |
| 2 (retry 2)       | 2800-3200 |
| 3 (retry 3)       | 3600-4000 |

`MeshTask()` checks `sendState == MESH_SEND_WAITING && sendAckWait == 0`
(same non-blocking shape as the existing `pendingRelay && backoffTime == 0`
check): if `sendRetryCount < 3`, retransmit (rebuild a `STR_MESH_FRAME`
from `composeBuf`/`sendLen`/`sendMsgId`/current `ttl`/callsign, call the
same TX path as the initial send), increment `sendRetryCount`, and reset
`sendAckWait` to the next window. If `sendRetryCount` already reached 3,
set `sendState = MESH_SEND_FAILED` instead. Total worst-case time to
FAILED (no ACK at all) is the sum of all four windows plus TX burst time,
roughly 10 seconds.

Receiving a matching ACK while `sendState == MESH_SEND_WAITING` immediately
sets `sendState = MESH_SEND_DELIVERED` and clears `sendAckWait` — no more
retransmits happen once delivery is confirmed, even mid-window.

Retransmission is skipped (state goes straight to `MESH_SEND_FAILED`,
retries not attempted) if the radio has meanwhile left a state where
sending makes sense — mesh disabled, or `Mesh_ExitMode()`/leaving
`MODE_MESH` — same "don't retry the unretryable" posture
`Mesh_TryRelay()` already has for `MESH_TX_REFUSED`.

## TX plumbing: shared helper, not duplicated

`Mesh_TxMessage()` currently owns the full TX sequence: radio side-select
(`MeshSideSelect`/`MeshSideIndexCfg`), channel-busy check
(`MeshChannelBusy()`), key-up (`Radio_EnterTxMode()`, PA/chain settle), the
per-fragment transmit loop, and teardown (`Rfic_ExitFSKMode()`,
`Rfic_SetPA(0)`, `RF_PowerSet(..., PWR_OFF)`, `RxReset()`-equivalent
state). Sending an ACK needs the same side-select/busy-check/key-up/
teardown, just a different (and much shorter) payload.

Rather than duplicate that ~40 lines for a new `Mesh_TxAck()`, factor
`Mesh_TxMessage()`'s setup and teardown into a shared static helper (e.g.
`MeshTxBegin()`/`MeshTxEnd()`) that both `Mesh_TxMessage()` and a new,
small `Mesh_TxAck()` call around their respective per-fragment-write loops.
Pure refactor of already-working, already-bench-verified code — the actual
register writes and timing don't change, only where the code lives.
`Mesh_TxAck()` writes exactly one fragment (the ACK frame from
`MeshProto_BuildAck()`) between `MeshTxBegin()`/`MeshTxEnd()`, no fragment
loop needed.

## RX dispatch + UI

`MeshTask()`'s existing fragment dispatch
(`bytes[0] == MESH_MAGIC` / `MESH_MAGIC_CONT`) gains a third arm:

```c
else if (bytes[0] == MESH_MAGIC_ACK)
{
    Mesh_HandleAck(bytes);
}
```

`Mesh_HandleAck()` parses the frame, and if `meshDat.sendState ==
MESH_SEND_WAITING`, the ACK's `msgId` matches `meshDat.sendMsgId`, and its
`origCs` matches `g_radioInform.meshCallsign` (confirms this ACK is
actually addressed to this radio's own sent message, not some other
radio's), marks the send DELIVERED as described above and triggers a UI
refresh if the popup is currently showing.

The compose "SENT" popup (`DisplayMeshResult()`, driven today by a fixed
`meshDat.popupTime = 1000`) becomes state-driven instead of a fixed flash:

- Immediately after the initial send: `DisplayMeshResult("SENT")`,
  `sendState = MESH_SEND_WAITING`. No `popupTime` countdown yet — the popup
  stays up.
- On each retransmit: redraw with `"RETRY 1/3"` / `"RETRY 2/3"` /
  `"RETRY 3/3"`.
- On `MESH_SEND_DELIVERED`: redraw `"DELIVERED"`, then arm
  `meshDat.popupTime` (reusing the existing short-flash-then-return-to-
  inbox mechanism already in `MeshTask()`) so it briefly confirms and
  returns to the inbox.
- On `MESH_SEND_FAILED`: redraw `"NO ACK"`, same brief-flash-then-return.
- `KEYID_EXIT` while the popup is showing (i.e. `uiScreen == MESHUI_INBOX`
  and `sendState` is `WAITING`/just resolved) dismisses it immediately and
  returns to the inbox, without cancelling any still-pending retry — the
  retry/ACK state machine keeps running in the background via `MeshTask()`
  regardless of what's on screen (matches how relay/reassembly already
  keep running regardless of `uiScreen` today); only the *display* is
  dismissed early.

## Out of scope

- **ACK relaying / multi-hop delivery confirmation.** A message that only
  reached its recipient via a relay cannot be ACKed back to the original
  sender by this design — the sender will retry 3 times and show "NO ACK"
  even though the message actually arrived. Explicitly accepted per
  discussion; revisit only if it turns out to matter in practice.
- **Per-recipient ACK list / "delivered to: ..." UI.** Only a single
  delivered/not-delivered flag is tracked.
- **A "sent messages" history/folder.** Only the single most recent send is
  tracked; there is no way to check delivery status of an older sent
  message after starting a new compose.
- **PC/serial bridge, Dual Watch reconciliation** — unchanged, still
  tracked in `docs/mesh-messaging-followups.md`.

## Testing

No emulator; hardware verification plan (two radios minimum, three for the
relay-interaction check):

1. **Basic ACK round-trip:** send a short message between two radios in
   direct range, confirm the popup transitions SENT → DELIVERED without
   any retransmit, and confirm via `$D1` CAT debug output (or a bench
   logic analyzer) that only one ACK frame goes out from the recipient.
2. **No-recipient retry-to-failure:** send with the recipient radio powered
   off or out of mesh mode, confirm 3 retransmits happen at the expected
   stepped intervals and the popup ends on "NO ACK", not stuck on
   "SENDING"/"RETRY" forever.
3. **Late ACK during retry:** send with the recipient slow to respond
   (e.g. artificially delay by holding it in another mode until after the
   first retry fires), confirm a late-arriving ACK still stops further
   retries once it lands, and confirm a stray/duplicate ACK arriving after
   `sendState` is already `DELIVERED` or after a new compose has reset
   `sendState` is silently ignored (no crash, no stale-state corruption).
4. **Relay path still fails to confirm (expected):** three-radio relay
   setup, sender out of direct range of the final recipient, confirm the
   message is received and relayed correctly but the sender's popup still
   ends on "NO ACK" — expected per "out of scope" above, verifies the
   limitation is understood/documented rather than silently different in
   practice.
5. **Two near-simultaneous recipients:** two radios in direct range both
   receive the same message and both queue an ACK; confirm the random
   jitter is enough in practice that the sender still gets a clean single
   DELIVERED transition (a channel collision between the two ACKs would at
   worst delay delivery to the next attempt, not corrupt anything, but
   worth eyeballing on a bench capture).
6. Host tests (`tests/host/test_meshproto.c`): round-trip and reject cases
   for `MeshProto_BuildAck()`/`MeshProto_ParseAck()`, following the same
   pattern as the existing frame0/continuation tests.
