# FSK Mesh Messaging — Periodic Station Beacon Design

## Summary

Adds an optional, periodic (default 300s) beacon that announces a radio's
mesh callsign and the frequency of its non-mesh VFO. Recipients keep a
roster of the most recent beacon heard from each station, with a relative
"heard N ago" timestamp, viewable from a new screen off the main mesh
inbox. Beacons relay (TTL-limited, like messages) but are never ACKed.

See `docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md`,
`docs/superpowers/specs/2026-08-21-mesh-fragmentation-design.md` and
`docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md` for the
messaging feature, fragment format, and ACK/retry mechanism this builds
alongside; all three are otherwise unchanged. Beacons are a fully separate
frame kind, dedup ring, relay-pending slot, and UI screen — no interaction
with the message inbox/ACK system.

## On-air protocol: beacon frame

A fourth fragment magic byte, distinct from frame 0 (`0xB6`), a
continuation fragment (`0xB7`), and ACK (`0xB8`). Sent as a single 16-byte
fragment, same as ACK — no frame-0/continuation split, since it carries a
fixed, small payload:

```
offset  size  field
0       1     magic = 0xB9 (MESH_MAGIC_BEACON)
1       1     ttl<<4 (bits 3-0 reserved, zero)
2-7     6     origCs of the beaconing station (space-padded ASCII)
8       1     msgId (shares the same per-radio meshDat.msgIdCtr counter used by messages)
9-12    4     frequency of the beaconing station's non-mesh VFO, U32 big-endian, 10Hz units
13-15   3     unused, zero-padded (reserved)
```

There is deliberately no `relayCs` field — frame0 spends 1 (magic) + 1
(ttl/type) + 6 (origCs) + 1 (msgId) + 6 (relayCs) = 15 bytes before any
payload, leaving no room for a 4-byte frequency within the fixed 16-byte
fragment. Dropping `relayCs` is safe: TTL decrement plus `(origCs, msgId)`
dedup are what actually prevent relay loops and duplicate re-relaying for
messages today — `relayCs` there is purely a "via X" UI nicety, not part
of loop prevention. The one consequence is that the beacon roster (below)
cannot show hop path, only origin callsign + frequency + how long ago
heard.

`MeshProto_BuildBeacon()`/`MeshProto_ParseBeacon()` in `src/App/MeshProto.c`
follow the same shape as the existing frame builder/parser pairs — pure
functions on a fixed 16-byte buffer, host-testable the same way.
`ParseBeacon()` validates the magic byte and that all 6 `origCs` bytes are
printable ASCII, same rigor as the other parsers.

## When a beacon is sent (own station)

New free-running fields on `meshDat` (`STR_MESH`, `src/App/AppMesh.h`):

```c
U32 uptimeHalfSec;       /* free-running half-second counter since boot, incremented in
                             SysTickHandler; used for beacon relative timestamps (below) and
                             the beacon TX interval countdown */
U16 beaconTxHalfSecLeft; /* half-seconds until the next own-station beacon; 0 on boot/RAM-init
                             so the first beacon fires as soon as mesh becomes armed */
```

`uptimeHalfSec` is incremented by one line added where `SysTickHandler`
(`src/Driver/Systick.c`) already sets `g_500msFlag` (every 500ms) — no new
ISR-level cascade needed. `beaconTxHalfSecLeft` is decremented alongside
it, guarded the same way every other mesh SysTick-decremented timer is
(`if (nonzero) decrement`).

Inside `MeshTask()`'s existing `if (MeshRxAllowed())` block (the same
gating already used for the `pendingRelay`/`pendingAck` checks — mesh
enabled, valid run mode, RFIC actually RX-armed, on the mesh-configured
side): if the configured beacon interval is not OFF, `beaconTxHalfSecLeft
== 0`, and this radio has a valid callsign, send one beacon and reload the
countdown to the configured interval. Sending is best-effort, mirroring
`Mesh_TxAck()` exactly — `MeshTxBegin()` / write the one fragment /
`MeshTxEnd()` — with no retry: if the channel is busy or TX is refused,
this cycle's beacon is simply skipped and the timer still reloads to the
full interval, matching the "beacons are not ACKed, not retried" posture
requested. `origCs` is always `g_radioInform.meshCallsign` and `ttl` is
always `MESH_TTL()`, both read fresh at send time (same convention as
`Mesh_SendText()`/retransmission). The frequency is read fresh at send
time from `g_ChannelVfoInfo.chVfoInfo[otherIdx].rx->frequency`, where
`otherIdx` is the complement of `MeshSideIndexCfg()` (the mesh-configured
side) — i.e. whichever VFO side is *not* being used for mesh RX/TX. This
is well-defined the same way regardless of whether `MESH_VFOSEL()` is
ACTIVE/A/B, since there are always exactly two `chVfoInfo[]` indices.

`beaconTxHalfSecLeft` is intentionally NOT reset by `Mesh_EnterMode()`/
`Mesh_ExitMode()` — unlike `pendingRelay`/`pendingAck`/`sendState` (which
are per-session UI state, dropped when leaving mesh mode), the beacon
timer is a persistent background service that should keep ticking
regardless of what screen is showing, the same way relay/ACK processing
already keeps running in the background per the ACK/retry design.

## Interval setting: menu item, packed into existing meshCfg bits

`g_radioInform.meshCfg` currently uses bits 0 (enable), 1-2 (VFO select),
3-5 (TTL), leaving bits 6-7 unused. A 2-bit, 4-value preset fits there with
no struct growth (no CPS/flash format change):

| Bits 7:6 | Interval |
|----------|----------|
| 00       | OFF (no beacon sent, regardless of MESH_ENABLED) |
| 01       | 150s |
| 10       | 300s (default) |
| 11       | 600s |

New `S_MESHBEACON` menu item (`DisplayMenu.h` enum, inserted before
`S_INFO`; `MENU_MAX_CNT` bumped 60→61), following the exact
`Menu_GetSubItemPara()`/`Menu_SaveSelectItem()`/`Menu_GetSubItemString()`
pattern already used for `S_MESHTTL`/`S_MESHVFO` in `AppMenu.c`/
`DisplayMenu.c` (both GB18030-encoded — edit via byte-level splicing per
the existing project convention, not the normal Edit tool). `MenuList[]`
gets a new `{vo_Null, "MESH BEACON", "MESH BEACON"}` row (English text in
both slots, matching how the other mesh menu items were added — no new
Chinese translation invented).

`RadioDataReset.c`'s default `meshCfg` value changes from `(3 << 3)` to
`(3 << 3) | (2 << 6)` — TTL 3, beacon preset index 2 (300s) — so a freshly
reset radio has the "every 300s" default in place even though mesh itself
still defaults to off (bit 0 unchanged).

## RX handling + roster storage

`MeshTask()`'s existing fragment dispatch gains a fourth arm:

```c
else if (bytes[0] == MESH_MAGIC_BEACON)
{
    Mesh_HandleBeacon(bytes);
}
```

`Mesh_HandleBeacon()`:

1. Parse the frame; discard silently on failure (same as every other
   frame kind).
2. If `origCs` matches this radio's own `g_radioInform.meshCallsign`,
   return without storing or relaying — this is our own beacon echoed back
   by a relay. This is the same self-echo guard the recent mesh-ACK bug
   (identical/colliding test callsigns suppressing ACKs) taught us to add
   proactively, applied here from the start rather than found the hard
   way.
3. `MeshProto_BeaconDedupCheckAdd(origCs, msgId)` — a **separate** dedup
   ring from the existing message dedup ring (own static ring in
   `MeshProto.c`, structurally identical: same 16-entry size, same
   `same6()`-based linear scan). Kept separate so a chatty beacon interval
   can't evict message-dedup entries and vice versa. Returns early
   (already seen this exact beacon instance) on a repeat.
4. Store/upsert into the roster (below).
5. If `ttl > 0` and this radio has a valid callsign, queue a relay
   (below) — unconditionally overwriting any already-pending beacon relay,
   the same single-slot "newest wins" limitation the existing message
   relay already has (`Mesh_HandleReassembled`'s relay block behaves
   identically today; not a new limitation introduced here).

Roster storage (`STR_MESH_BEACON`, new type in `AppMesh.h`):

```c
typedef struct
{
    U8  origCs[6];
    U32 freq;             /* 10Hz units, the ORIGIN's non-mesh VFO frequency */
    U32 heardAtHalfSec;   /* meshDat.uptimeHalfSec value at (re)receipt */
} STR_MESH_BEACON;

#define MESH_BEACON_ROSTER_SIZE  10
extern STR_MESH_BEACON meshBeacons[MESH_BEACON_ROSTER_SIZE];
extern U8 meshBeaconCnt;
```

Upsert (`Mesh_StoreBeacon()`, mirrors `Mesh_StoreInbox()`'s shift-down
pattern): if `origCs` already has a roster entry, remove it from its
current slot (shifting the gap closed) then insert fresh at index 0;
otherwise insert at index 0, shifting everything down and dropping the
oldest entry if already at `MESH_BEACON_ROSTER_SIZE`. Net effect: the
roster is always ordered most-recently-heard-first, one entry per
callsign, exactly like the message inbox's "newest first" convention but
deduplicated by station instead of appended per message.

If the beacon screen (below) is the currently-displayed screen, redraw it
immediately on a fresh roster update — same "live refresh if visible"
posture `Mesh_NotifyUi()` already has for the message inbox.

## Relay

Own single-slot pending-relay state, structurally identical to the
existing message relay (`pendingRelay`/`relayFrame`/`backoffTime`/
`relayDeadline`) but sized for the small beacon payload instead of reusing
`STR_MESH_FRAME`:

```c
U8  pendingBeaconRelay;
U8  beaconRelayOrigCs[6];
U8  beaconRelayMsgId;
U32 beaconRelayFreq;
U8  beaconRelayTtl;        /* already decremented, ready to send */
U16 beaconRelayBackoff;    /* ms, decremented in SysTickHandler */
U16 beaconRelayDeadline;   /* ms, decremented in SysTickHandler; dropped if not sent before this expires */
```

`MeshTask()` gains, alongside the existing `pendingRelay`/`pendingAck`
checks inside `if (MeshRxAllowed())`:

```c
if (meshDat.pendingBeaconRelay && meshDat.beaconRelayDeadline == 0)
{
    meshDat.pendingBeaconRelay = 0;   /* dropped: channel busy too long */
}
...
if (meshDat.pendingBeaconRelay && meshDat.beaconRelayBackoff == 0)
{
    Mesh_TryRelayBeacon();
}
```

`Mesh_TryRelayBeacon()` mirrors `Mesh_TryRelay()` exactly: on
`MESH_TX_BUSY`, re-arm `beaconRelayBackoff` with fresh jitter and try again
later; on `MESH_TX_OK` or `MESH_TX_REFUSED`, clear `pendingBeaconRelay`
(REFUSED is permanent, not retried; OK is simply done).

## TX plumbing: reuses MeshTxBegin()/MeshTxEnd()

`Mesh_TxBeacon()` (own-station periodic send) and `Mesh_TryRelayBeacon()`
(forwarding someone else's beacon) both follow the exact `Mesh_TxAck()`
shape: `MeshTxBegin()`, build the one 16-byte frame via
`MeshProto_BuildBeacon()`, `Rfic_EnterMeshMode(1)` +
`Rfic_MeshTransmit()`, `MeshTxEnd()`. No new TX infrastructure — this is
the same shared setup/teardown helper factored out during the ACK/retry
work, used a third way.

## UI: new screen off the mesh inbox

New `MESHUI_BEACONS` value added to the `uiScreen` enum
(`MESHUI_INBOX`/`MESHUI_READ`/`MESHUI_COMPOSE`/`MESHUI_BEACONS`). From
`MESHUI_INBOX`, the `#` key (`KEYID_WELL`, otherwise unused on that
screen) opens it — the natural complement to `*` opening compose, matching
this radio's existing `*`/`#` punctuation-key convention. `EXIT` from
`MESHUI_BEACONS` returns to `MESHUI_INBOX`.

New `meshDat.beaconCursor` (U8) — deliberately separate from the existing
`meshDat.cursor` used by the inbox, so switching between the two list
screens can't leave a stale/out-of-range index from the other list's
count. Reset to 0 whenever `MESHUI_BEACONS` is entered.

`DisplayMeshBeacons()` (new, `src/Gui/DisplayMesh.c`) follows
`DisplayMeshInbox()`'s exact layout: `"NO BEACONS"` centered message when
`meshBeaconCnt == 0`; otherwise a 3-row window (`y = 14/26/38`, same
geometry constants as the inbox) scrolled by `beaconCursor` via UP/DOWN,
cursor row inverted. Each row is one station, most-recent-first:

```
CALLSIGN FREQ.FREQ AGE
K0JLB1 146.52000 45s
```

Age is formatted compactly from `(uptimeHalfSec - heardAtHalfSec) / 2`
seconds: `Ns` under a minute, `Nm` under an hour, `Nh` beyond that (capped
at a 2-digit hour count) — kept to at most 3 characters so the whole row
fits the same ~20-char single-line budget the inbox preview line already
works within. No detail/"read" screen — a roster row already is the whole
record (callsign, frequency, age), nothing further to drill into via
`MENU`.

## Out of scope

- **Hop-path display ("via X").** Dropped along with `relayCs` on the wire
  for frame-budget reasons (see "On-air protocol" above); the roster shows
  origin + frequency + age only, not how many hops away the source was.
- **Any interaction with the message inbox/ACK system.** Fully separate
  frame kind, separate dedup ring, separate relay-pending slot, separate
  UI screen and cursor. A beacon is never stored in `meshInbox[]` and a
  message is never stored in `meshBeacons[]`.
- **Beacon staleness eviction by age.** The roster only evicts by
  capacity (oldest entry dropped once 10 distinct stations are tracked);
  a station that goes silent stays in the roster indefinitely (with a
  growing age) until evicted by a newer station, not removed automatically
  after some elapsed time.
- **PC/serial bridge, Dual Watch reconciliation** — unchanged, still
  tracked in `docs/mesh-messaging-followups.md`.

## Testing

No emulator; hardware verification plan (two radios minimum, three for the
relay-interaction check):

1. **Basic beacon receipt:** enable mesh + set the interval to 150s on
   radio A (with a valid callsign and a distinct non-mesh VFO frequency
   set), confirm radio B's beacon screen shows A's callsign and that exact
   frequency within ~150s of A entering mesh mode, and that the age climbs
   correctly (`Ns` → `Nm`) as time passes without a fresh beacon.
2. **Roster upsert, not append:** wait for radio A to send at least two
   beacons to radio B (interval elapses twice); confirm B's roster still
   shows exactly one entry for A (not two), with the age reset to near-zero
   after each fresh beacon and the frequency updated if A's non-mesh VFO
   was retuned between beacons.
3. **No ACK sent for a beacon:** confirm via `$D1` CAT debug output (or a
   bench logic analyzer) that a radio receiving a beacon never keys up in
   response to it — only frame0/cont/ACK dispatch exist for messages; a
   beacon must produce zero outbound frames from the recipient absent an
   independent relay/own-beacon timer coincidentally firing at the same
   moment.
4. **Relay path:** three-radio setup, sender (A) out of direct range of
   the final recipient (C) but reachable via a relay (B); confirm C's
   roster picks up A's callsign/frequency via B's relay, and confirm A's
   own beacon echoed back through B is correctly dropped by A (self-echo
   guard) rather than appearing in A's own roster or being re-relayed by
   A.
5. **Interval OFF:** set the preset to OFF, confirm no beacons are sent
   from that radio while mesh messaging (send/receive/ACK) continues to
   work normally.
6. **Roster capacity:** (bench/simulated with more than 10 distinct test
   callsigns if feasible, otherwise a code-level check) confirm the 11th
   distinct station drops the oldest (least-recently-heard) roster entry
   rather than growing unbounded or overwriting the wrong slot.
7. Host tests (`tests/host/test_meshproto.c`): round-trip and reject cases
   for `MeshProto_BuildBeacon()`/`MeshProto_ParseBeacon()`, following the
   same pattern as the existing frame0/continuation/ACK tests.
