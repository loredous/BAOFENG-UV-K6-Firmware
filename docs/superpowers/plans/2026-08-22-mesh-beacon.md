# Mesh Station Beacon Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add an optional, periodic (default 300s) mesh beacon that announces a
radio's callsign and non-mesh-VFO frequency, stored by recipients in a
per-callsign roster viewable from a new mesh screen, relayed like messages
but never ACKed.

**Architecture:** A fourth mesh frame kind (`MESH_MAGIC_BEACON`, single
16-byte fragment, no reassembly) alongside the existing frame0/continuation/
ACK kinds in `MeshProto.c`. Own-station TX is a SysTick-driven interval
timer; RX is dispatched from the existing `MeshTask()` fragment-handling
loop into a new handler that dedups (its own ring, separate from messages),
upserts a small roster, and optionally queues a relay (its own single-slot
pending-relay state, separate from the message relay). A new `MESHUI_BEACONS`
screen off the mesh inbox displays the roster. A 2-bit interval preset packs
into the two currently-unused bits of `g_radioInform.meshCfg` — no
persisted-struct size change.

**Tech Stack:** C (gnu11), StdPeriph-style bare-metal HAL, no RTOS, no
dynamic allocation. Host-side unit tests via native gcc for the
protocol-codec layer (`tests/host/test_meshproto.c`, run via `make test`).
Target build via `arm-none-eabi-gcc` (`make`) — this session has the
toolchain at `~/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin`;
export that onto `PATH` before running `make` in any task below:

```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
```

**Spec:** `docs/superpowers/specs/2026-08-22-mesh-beacon-design.md`

## Global Constraints

- All new comments must be in English (project convention; grep new/changed
  lines for CJK before finishing each task touching a GB18030 file).
- `src/App/AppMenu.c` and `src/Gui/DisplayMenu.c` are GB18030-encoded.
  **Never** edit them with a normal text-editing tool (Edit/Write) — it
  round-trips the whole file through UTF-8 decode/encode and silently
  corrupts existing Chinese strings even when your own edit is pure ASCII.
  Edit them only via raw byte-level Python I/O (`open(path,'rb')`/
  `open(path,'wb')`), locating the insertion point with `bytes.find()` on
  an ASCII anchor and splicing in new ASCII bytes so no existing byte is
  ever decoded/re-encoded. Verify afterward with
  `iconv -f GB18030 -t UTF-8 <file> > /dev/null` (must exit 0) and a
  `git diff --stat` sanity check that only the intended lines changed.
- `STR_RADIOINFORM` (`src/Common/PublType.h`) is exactly 64 bytes and is
  `memcpy`'d to/from flash and the CPS serial protocol — this plan does
  NOT grow it; the interval preset packs into `meshCfg`'s two unused bits.
- Frequencies in RAM are `U32` in units of 10Hz (`145.500 MHz` →
  `14550000`) — see `CLAUDE.md`.
- No emulator, no target unit tests — target-side tasks are verified by a
  clean `make` build; end-to-end behavior needs real hardware (out of
  scope for this plan's automated verification, called out per-task where
  it matters).

---

### Task 1: MeshProto beacon frame codec

**Files:**
- Modify: `src/App/MeshProto.h`
- Modify: `src/App/MeshProto.c`
- Test: `tests/host/test_meshproto.c`

**Interfaces:**
- Produces: `MESH_MAGIC_BEACON` (0xB9), `MeshProto_BuildBeacon(unsigned char *out16, const unsigned char *origCs, unsigned char msgId, unsigned char ttl, unsigned long freq)`, `MeshProto_ParseBeacon(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId, unsigned char *ttl, unsigned long *freq) -> unsigned char` (1 on success, 0 on reject). Consumed by Task 3/6/7/8 (AppMesh.c).

- [ ] **Step 1: Write the failing host test**

Add to `tests/host/test_meshproto.c`, after the existing ACK round-trip/reject
block (the code that ends with the `MeshProto_ParseAck` reject assertions,
right before the file's dedup-ring tests if present, otherwise right before
`return 0;` in `main()`):

```c
    /* beacon: round-trip */
    {
        unsigned char bbuf[MESH_FRAME_BYTES];
        unsigned char borigCs[6];
        unsigned char bmsgId, bttl;
        unsigned long bfreq;

        MeshProto_BuildBeacon(bbuf, (const unsigned char *)"N0CALL", 9, 3, 14550000UL);
        assert(bbuf[0] == MESH_MAGIC_BEACON);
        assert(bbuf[1] == (unsigned char)(3 << 4));
        assert(memcmp(&bbuf[2], "N0CALL", 6) == 0);
        assert(bbuf[8] == 9);
        assert(bbuf[9]  == (unsigned char)(14550000UL >> 24));
        assert(bbuf[10] == (unsigned char)(14550000UL >> 16));
        assert(bbuf[11] == (unsigned char)(14550000UL >> 8));
        assert(bbuf[12] == (unsigned char)(14550000UL));
        assert(bbuf[13] == 0 && bbuf[14] == 0 && bbuf[15] == 0);

        assert(MeshProto_ParseBeacon(bbuf, borigCs, &bmsgId, &bttl, &bfreq) == 1);
        assert(memcmp(borigCs, "N0CALL", 6) == 0);
        assert(bmsgId == 9);
        assert(bttl == 3);
        assert(bfreq == 14550000UL);

        /* beacon: rejects */
        bbuf[0] = 0x55;
        assert(MeshProto_ParseBeacon(bbuf, borigCs, &bmsgId, &bttl, &bfreq) == 0);   /* bad magic */
        MeshProto_BuildBeacon(bbuf, (const unsigned char *)"N0CALL", 9, 3, 14550000UL);
        bbuf[2 + 3] = 0xFF;
        assert(MeshProto_ParseBeacon(bbuf, borigCs, &bmsgId, &bttl, &bfreq) == 0);   /* non-ASCII inside origCs */

        printf("beacon codec: OK\n");
    }
```

- [ ] **Step 2: Run test to verify it fails**

Run: `cd /home/jbanker/code/BAOFENG-UV-K6-Firmware && make test`
Expected: FAIL to compile — `MESH_MAGIC_BEACON`/`MeshProto_BuildBeacon`/
`MeshProto_ParseBeacon` undeclared.

- [ ] **Step 3: Add the beacon magic byte and frame struct comment to MeshProto.h**

In `src/App/MeshProto.h`, right after the existing:
```c
#define MESH_MAGIC_ACK      0xB8   /* delivery ACK: single fragment, direct-hop only (no relay/TTL) */
```
add:
```c
#define MESH_MAGIC_BEACON   0xB9   /* station beacon: single fragment, relayed with TTL like a message, never ACKed */
```

Right after the existing ACK declarations:
```c
extern void          MeshProto_BuildAck(unsigned char *out16, const unsigned char *origCs, unsigned char msgId);
extern unsigned char MeshProto_ParseAck(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId);
```
add:
```c
/* Station beacon: magic/ttl/origCs/msgId/frequency (10Hz units) of the beaconing
   station's non-mesh VFO. Single 16-byte fragment, TTL-relayed like a message but
   never ACKed -- see docs/superpowers/specs/2026-08-22-mesh-beacon-design.md.
   freq is `unsigned long` (not U32) to match this header's plain-C-type convention. */
extern void          MeshProto_BuildBeacon(unsigned char *out16, const unsigned char *origCs, unsigned char msgId, unsigned char ttl, unsigned long freq);
extern unsigned char MeshProto_ParseBeacon(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId, unsigned char *ttl, unsigned long *freq);
```

- [ ] **Step 4: Implement in MeshProto.c**

In `src/App/MeshProto.c`, right after the existing `MeshProto_ParseAck()`
function (before `MeshProto_DedupCheckAdd`), add:

```c
extern void MeshProto_BuildBeacon(unsigned char *out16, const unsigned char *origCs, unsigned char msgId, unsigned char ttl, unsigned long freq)
{
    out16[0] = MESH_MAGIC_BEACON;
    out16[1] = (unsigned char)((ttl & 0x0F) << 4);
    copy6(&out16[2], origCs);
    out16[8] = msgId;
    out16[9]  = (unsigned char)(freq >> 24);
    out16[10] = (unsigned char)(freq >> 16);
    out16[11] = (unsigned char)(freq >> 8);
    out16[12] = (unsigned char)(freq);
    out16[13] = 0;
    out16[14] = 0;
    out16[15] = 0;
}

extern unsigned char MeshProto_ParseBeacon(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId, unsigned char *ttl, unsigned long *freq)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC_BEACON) return 0;
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in16[2 + i])) return 0;
    }
    *ttl = (unsigned char)(in16[1] >> 4);
    copy6(origCs, &in16[2]);
    *msgId = in16[8];
    *freq = ((unsigned long)in16[9] << 24) | ((unsigned long)in16[10] << 16)
          | ((unsigned long)in16[11] << 8) | (unsigned long)in16[12];
    return 1;
}
```

- [ ] **Step 5: Run test to verify it passes**

Run: `cd /home/jbanker/code/BAOFENG-UV-K6-Firmware && make test`
Expected: PASS, prints `beacon codec: OK` among the other test output, exit
code 0.

- [ ] **Step 6: Commit**

```bash
git add src/App/MeshProto.h src/App/MeshProto.c tests/host/test_meshproto.c
git commit -m "mesh: add beacon frame codec (MeshProto_BuildBeacon/ParseBeacon)"
```

---

### Task 2: MeshProto beacon dedup ring

**Files:**
- Modify: `src/App/MeshProto.h`
- Modify: `src/App/MeshProto.c`
- Test: `tests/host/test_meshproto.c`

**Interfaces:**
- Consumes: nothing new (uses the existing static `same6()`/`copy6()` helpers
  and `STR_DEDUP_ENTRY` type already in `MeshProto.c`).
- Produces: `MeshProto_BeaconDedupCheckAdd(const unsigned char *origCs, unsigned char msgId) -> unsigned char`, `MeshProto_BeaconDedupReset(void)`. Consumed by Task 7 (`Mesh_HandleBeacon()`).

- [ ] **Step 1: Write the failing host test**

Add to `tests/host/test_meshproto.c`, right after the beacon codec block from
Task 1:

```c
    /* beacon dedup: separate ring from the message dedup ring */
    {
        unsigned char cs1[6], cs2[6];
        memset(cs1, ' ', 6); memcpy(cs1, "N0CALL", 6);
        memset(cs2, ' ', 6); memcpy(cs2, "N1CALL", 6);

        MeshProto_BeaconDedupReset();
        assert(MeshProto_BeaconDedupCheckAdd(cs1, 1) == 1);   /* first time: accept */
        assert(MeshProto_BeaconDedupCheckAdd(cs1, 1) == 0);   /* repeat: reject */
        assert(MeshProto_BeaconDedupCheckAdd(cs1, 2) == 1);   /* new msgId, same station: accept */
        assert(MeshProto_BeaconDedupCheckAdd(cs2, 1) == 1);   /* new station, same msgId: accept */

        /* Message dedup (origCs, msgId)=(cs1,1) was NOT consumed above -- the two
           rings are independent, so it's still fresh here. */
        assert(MeshProto_DedupCheckAdd(cs1, 1) == 1);

        printf("beacon dedup: OK\n");
    }
```

- [ ] **Step 2: Run test to verify it fails**

Run: `cd /home/jbanker/code/BAOFENG-UV-K6-Firmware && make test`
Expected: FAIL to compile — `MeshProto_BeaconDedupCheckAdd`/
`MeshProto_BeaconDedupReset` undeclared.

- [ ] **Step 3: Declare in MeshProto.h**

Right after:
```c
extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_DedupReset(void);
```
add:
```c
/* Separate dedup ring from the message one above, so a busy beacon interval
   can't evict message-dedup entries (and vice versa). */
extern unsigned char MeshProto_BeaconDedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_BeaconDedupReset(void);
```

- [ ] **Step 4: Implement in MeshProto.c**

Right after the existing `MeshProto_DedupReset()` function, add a second
static ring and its own check/reset pair, structurally identical to the
existing one:

```c
static STR_DEDUP_ENTRY beaconDedupRing[MESH_DEDUP_SIZE];
static unsigned char beaconDedupHead = 0;
static unsigned char beaconDedupCount = 0;

extern unsigned char MeshProto_BeaconDedupCheckAdd(const unsigned char *origCs, unsigned char msgId)
{
    unsigned char i;
    for (i = 0; i < beaconDedupCount; i++)
    {
        if (beaconDedupRing[i].id == msgId && same6(beaconDedupRing[i].cs, origCs)) return 0;
    }
    copy6(beaconDedupRing[beaconDedupHead].cs, origCs);
    beaconDedupRing[beaconDedupHead].id = msgId;
    beaconDedupHead = (unsigned char)((beaconDedupHead + 1) % MESH_DEDUP_SIZE);
    if (beaconDedupCount < MESH_DEDUP_SIZE) beaconDedupCount++;
    return 1;
}

extern void MeshProto_BeaconDedupReset(void)
{
    beaconDedupHead = 0;
    beaconDedupCount = 0;
}
```

- [ ] **Step 5: Run test to verify it passes**

Run: `cd /home/jbanker/code/BAOFENG-UV-K6-Firmware && make test`
Expected: PASS, prints `beacon dedup: OK`, exit code 0.

- [ ] **Step 6: Commit**

```bash
git add src/App/MeshProto.h src/App/MeshProto.c tests/host/test_meshproto.c
git commit -m "mesh: add separate dedup ring for beacon frames"
```

---

### Task 3: AppMesh data model (struct fields, enums, macros)

**Files:**
- Modify: `src/App/AppMesh.h`
- Modify: `src/App/AppMesh.c` (definitions for the two new externs only)

**Interfaces:**
- Consumes: none.
- Produces: `MESHUI_BEACONS` (new `uiScreen` enum value), `MESH_BEACON_IDX()` macro, `STR_MESH_BEACON` type, `MESH_BEACON_ROSTER_SIZE`, `extern STR_MESH_BEACON meshBeacons[MESH_BEACON_ROSTER_SIZE]`, `extern U8 meshBeaconCnt`, and new fields on `meshDat` (`STR_MESH`): `uptimeHalfSec`, `beaconTxHalfSecLeft`, `pendingBeaconRelay`, `beaconRelayOrigCs[6]`, `beaconRelayMsgId`, `beaconRelayFreq`, `beaconRelayTtl`, `beaconRelayBackoff`, `beaconRelayDeadline`, `beaconCursor`. Consumed by every later task in this plan.

This task has no independent runtime test (it's pure data-model scaffolding);
verification is a clean compile.

- [ ] **Step 1: Add MESH_BEACON_IDX() macro**

In `src/App/AppMesh.h`, right after:
```c
#define MESH_TTL()        ((g_radioInform.meshCfg >> 3) & 0x07)
```
add:
```c
/* 2-bit preset in the previously-unused meshCfg bits 7:6: 0=OFF, 1=150s, 2=300s (default), 3=600s */
#define MESH_BEACON_IDX() ((g_radioInform.meshCfg >> 6) & 0x03)
```

- [ ] **Step 2: Add MESHUI_BEACONS to the uiScreen enum**

Change:
```c
enum { MESHUI_INBOX = 0, MESHUI_READ, MESHUI_COMPOSE };
```
to:
```c
enum { MESHUI_INBOX = 0, MESHUI_READ, MESHUI_COMPOSE, MESHUI_BEACONS };
```

- [ ] **Step 3: Add STR_MESH_BEACON type and roster externs**

Right after the existing `STR_MESH_MSG` typedef (before `typedef struct` /
`STR_MESH`), add:

```c
#define MESH_BEACON_ROSTER_SIZE  10

typedef struct
{
    U8  origCs[6];
    U32 freq;             /* 10Hz units, the ORIGIN's non-mesh VFO frequency */
    U32 heardAtHalfSec;   /* meshDat.uptimeHalfSec value at (re)receipt */
} STR_MESH_BEACON;
```

Right after the existing:
```c
extern STR_MESH meshDat;
extern STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];
```
add:
```c
extern STR_MESH_BEACON meshBeacons[MESH_BEACON_ROSTER_SIZE];
extern U8 meshBeaconCnt;
```

- [ ] **Step 4: Add the new fields to STR_MESH**

In the `STR_MESH` typedef, right after the last field
(`U16 rxTimeout; ...`), add:

```c
    U32 uptimeHalfSec;       /* free-running half-second counter since boot, incremented in
                                 SysTickHandler; used for beacon relative timestamps and the
                                 beacon TX interval countdown */
    U16 beaconTxHalfSecLeft; /* half-seconds until the next own-station beacon; 0 on boot so
                                 the first beacon fires as soon as mesh becomes armed */
    U8  pendingBeaconRelay;  /* 1 while a received beacon is queued to be relayed */
    U8  beaconRelayOrigCs[6];
    U8  beaconRelayMsgId;
    U32 beaconRelayFreq;
    U8  beaconRelayTtl;        /* already decremented, ready to send */
    U16 beaconRelayBackoff;    /* ms, decremented in SysTickHandler */
    U16 beaconRelayDeadline;   /* ms, decremented in SysTickHandler; pendingBeaconRelay dropped at 0 */
    U8  beaconCursor;          /* MESHUI_BEACONS list selection index, separate from the inbox's cursor */
```

- [ ] **Step 5: Define the roster storage in AppMesh.c**

In `src/App/AppMesh.c`, right after the existing:
```c
STR_MESH meshDat;
STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];
```
add:
```c
STR_MESH_BEACON meshBeacons[MESH_BEACON_ROSTER_SIZE];
U8 meshBeaconCnt;
```

- [ ] **Step 6: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds (no errors). Unused-field warnings are not
expected — `-Wall` doesn't flag unused struct fields, only unused locals/
functions, and none are introduced yet.

- [ ] **Step 7: Commit**

```bash
git add src/App/AppMesh.h src/App/AppMesh.c
git commit -m "mesh: add beacon data model (roster, relay/timer state, new screen)"
```

---

### Task 4: SysTick timer plumbing

**Files:**
- Modify: `src/Driver/Systick.c`

**Interfaces:**
- Consumes: `meshDat.uptimeHalfSec`, `meshDat.beaconTxHalfSecLeft`, `meshDat.beaconRelayBackoff`, `meshDat.beaconRelayDeadline` (Task 3).
- Produces: those four fields now tick correctly every SysTick interrupt. Consumed by Task 6/8 (TX timer, relay timer).

- [ ] **Step 1: Add the beacon-relay ms-decrement guards**

In `src/Driver/Systick.c`, right after the existing:
```c
    if (meshDat.sendAckWait != 0)
    {
        meshDat.sendAckWait--;
    }
```
add:
```c
    if (meshDat.beaconRelayBackoff != 0)
    {
        meshDat.beaconRelayBackoff--;
    }
    if (meshDat.beaconRelayDeadline != 0)
    {
        meshDat.beaconRelayDeadline--;
    }
```

- [ ] **Step 2: Add the half-second uptime/beacon-timer tick**

In the same file, inside the `if(g_10msCont >= 10)` block, right after:
```c
        if(g_10msCont >= 10)
        {
            g_10msCont = 0;
            g_100msCont++;
            g_100msFlag = TRUE;
            if(g_100msCont >= 5)
            {
                g_100msCont = 0;
                g_500msFlag = TRUE;
```
add, right after `g_500msFlag = TRUE;` (still inside that same `if`):
```c
                meshDat.uptimeHalfSec++;
                if (meshDat.beaconTxHalfSecLeft != 0)
                {
                    meshDat.beaconTxHalfSecLeft--;
                }
```

- [ ] **Step 3: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds.

- [ ] **Step 4: Commit**

```bash
git add src/Driver/Systick.c
git commit -m "mesh: tick beacon uptime/TX-interval/relay timers in SysTickHandler"
```

---

### Task 5: Roster storage (Mesh_StoreBeacon)

**Files:**
- Modify: `src/App/AppMesh.c`

**Interfaces:**
- Consumes: `STR_MESH_BEACON`, `meshBeacons[]`, `meshBeaconCnt`, `meshDat.uptimeHalfSec` (Task 3/4).
- Produces: `static void Mesh_StoreBeacon(const U8 *origCs, U32 freq)`. Consumed by Task 7 (`Mesh_HandleBeacon()`).

- [ ] **Step 1: Implement Mesh_StoreBeacon()**

In `src/App/AppMesh.c`, add right after the existing `Mesh_StoreInbox()`
function's closing `}` (line ~388 as of this plan being written — use
`grep -n "^static void Mesh_StoreInbox"` to relocate it if the file has
shifted). There is unrelated code between this point and
`Mesh_HandleReassembled()` further down the file (`MeshTxBegin`/`MeshTxEnd`/
`Mesh_TxMessage`/etc.) — that's fine, `Mesh_StoreBeacon()` doesn't need to
be adjacent to anything in particular, just declared (as `static`) before
its first caller, which Task 7 adds later in the file:

```c
/* Upsert by callsign: a station already in the roster is moved to the front
   (most-recent-first) with its frequency/heard-time refreshed, instead of
   appending a second entry -- see the design doc's "Storage: roster, keyed
   by callsign" section. */
static void Mesh_StoreBeacon(const U8 *origCs, U32 freq)
{
    U8 i, found;

    found = MESH_BEACON_ROSTER_SIZE;
    for (i = 0; i < meshBeaconCnt; i++)
    {
        if (memcmp(meshBeacons[i].origCs, origCs, 6) == 0)
        {
            found = i;
            break;
        }
    }

    if (found == MESH_BEACON_ROSTER_SIZE)
    {
        /* New station: shift down (dropping the oldest if already full), same
           pattern as Mesh_StoreInbox(). */
        for (i = (meshBeaconCnt < MESH_BEACON_ROSTER_SIZE) ? meshBeaconCnt : (U8)(MESH_BEACON_ROSTER_SIZE - 1); i > 0; i--)
        {
            meshBeacons[i] = meshBeacons[i - 1];
        }
        if (meshBeaconCnt < MESH_BEACON_ROSTER_SIZE)
        {
            meshBeaconCnt++;
        }
    }
    else
    {
        /* Existing station re-heard: close the gap at its old slot, then fall
           through to insert fresh at the front. */
        for (i = found; (U8)(i + 1) < meshBeaconCnt; i++)
        {
            meshBeacons[i] = meshBeacons[i + 1];
        }
    }

    memcpy(meshBeacons[0].origCs, origCs, 6);
    meshBeacons[0].freq = freq;
    meshBeacons[0].heardAtHalfSec = meshDat.uptimeHalfSec;
}
```

- [ ] **Step 2: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build fails with an "unused function" warning treated as an error
only if `-Werror` is set — check the build output. If it's just a plain
`-Wall` warning (`'Mesh_StoreBeacon' defined but not used`), that's expected
and acceptable at this point in the plan (Task 7 wires its only caller); note
it and continue. If the build hard-fails, stop and re-check the diff for a
typo before moving on.

- [ ] **Step 3: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: add beacon roster upsert (Mesh_StoreBeacon)"
```

---

### Task 6: Periodic own-station beacon TX

**Files:**
- Modify: `src/App/AppMesh.c`

**Interfaces:**
- Consumes: `MeshTxBegin()`/`MeshTxEnd()` (existing shared TX helpers), `MeshProto_BuildBeacon()` (Task 1), `MeshSideIndexCfg()` (existing), `meshDat.beaconTxHalfSecLeft` (Task 3/4), `MESH_BEACON_IDX()` (Task 3).
- Produces: `static U16 MeshBeaconIntervalSec(void)`, `static void Mesh_TxBeacon(void)`, and the periodic-send check wired into `MeshTask()`. Nothing later in this plan calls these directly (relay in Task 8 has its own send path), but they must both compile and be reachable from `MeshTask()`.

- [ ] **Step 1: Implement MeshBeaconIntervalSec() and Mesh_TxBeacon()**

In `src/App/AppMesh.c`, right after the existing `Mesh_TxAck()` function
(before `Mesh_TryRelay()`), add:

```c
/* Beacon interval preset -> seconds. Index comes from MESH_BEACON_IDX() (meshCfg bits 7:6).
   0 = OFF: no beacon is ever sent, independent of MESH_ENABLED(). */
static U16 MeshBeaconIntervalSec(void)
{
    static const U16 tbl[4] = {0, 150, 300, 600};
    return tbl[MESH_BEACON_IDX()];
}

/* Sends this radio's own periodic station beacon: callsign + the non-mesh VFO's
   frequency (the side NOT used for mesh RX/TX). Best-effort, same as Mesh_TxAck() --
   no retry if the channel is busy or TX is refused; the caller reloads the interval
   countdown either way. See the design doc's "When a beacon is sent" section. */
static void Mesh_TxBeacon(void)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];
    U8  savedSwitchAB;
    U8  result;
    U8  otherIdx;
    U32 freq;

    result = MeshTxBegin(&savedSwitchAB);
    if (result == MESH_TX_OK)
    {
        otherIdx = (U8)(1 - MeshSideIndexCfg());
        freq = g_ChannelVfoInfo.chVfoInfo[otherIdx].rx->frequency;
        MeshProto_BuildBeacon(bytes, g_radioInform.meshCallsign, ++meshDat.msgIdCtr, MESH_TTL(), freq);
        MeshProto_BytesToWords(bytes, words);
        Rfic_EnterMeshMode(1);
        Rfic_MeshTransmit(words);
    }
    MeshTxEnd(savedSwitchAB, result);
}
```

- [ ] **Step 2: Wire the periodic check into MeshTask()**

In `src/App/AppMesh.c`, inside `MeshTask()`'s `if (MeshRxAllowed())` block,
right after the existing:
```c
        if (meshDat.pendingAck && meshDat.ackBackoff == 0)
        {
            Mesh_TxAck(meshDat.ackOrigCs, meshDat.ackMsgId);
            meshDat.pendingAck = 0;
        }
```
add:
```c

        if (MeshBeaconIntervalSec() != 0 && meshDat.beaconTxHalfSecLeft == 0
            && MeshProto_CallsignValid(g_radioInform.meshCallsign))
        {
            Mesh_TxBeacon();
            meshDat.beaconTxHalfSecLeft = (U16)(MeshBeaconIntervalSec() * 2);
        }
```

- [ ] **Step 3: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds, no unused-function warning left for
`Mesh_TxBeacon()`/`MeshBeaconIntervalSec()` (both now called from
`MeshTask()`). `Mesh_StoreBeacon()` from Task 5 is still unused at this point
— that's expected until Task 7.

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: send a periodic own-station beacon (default 300s)"
```

---

### Task 7: Beacon RX handling (dedup, store, self-echo guard, queue relay)

**Files:**
- Modify: `src/App/AppMesh.c`

**Interfaces:**
- Consumes: `MeshProto_ParseBeacon()` (Task 1), `MeshProto_BeaconDedupCheckAdd()` (Task 2), `Mesh_StoreBeacon()` (Task 5), `meshDat.pendingBeaconRelay`/`beaconRelay*` fields (Task 3), `MESH_RELAY_DEADLINE_MS` (existing constant).
- Produces: `static void Mesh_HandleBeacon(const U8 *bytes)`, wired into `MeshTask()`'s fragment dispatch. Consumed by no later task directly (it's the RX entry point), but Task 9 (UI) depends on the roster it populates via `Mesh_StoreBeacon()` already being live for a screen to display.

- [ ] **Step 1: Implement Mesh_HandleBeacon()**

In `src/App/AppMesh.c`, right after the existing `Mesh_HandleAck()`
function (before `Mesh_SendRetryOrFail()`), add:

Note: this task deliberately omits the "redraw the beacon screen if it's
currently open" live-refresh call — `DisplayMeshBeacons()` doesn't exist
until Task 9. Task 9 adds that one line into this same function once the
screen exists, so this compiles cleanly now and gains the live-refresh
behavior later without a throwaway forward declaration in between.

```c
/* Received a beacon fragment. Stores/upserts the roster and queues a relay if
   TTL allows -- but never sends an ACK (beacons are not acknowledged, per the
   design doc). Drops a beacon whose origCs is this radio's own callsign: that's
   our own beacon echoed back by a relay, not a station to add to our own roster
   or to re-relay -- the same self-echo guard the mesh-ACK callsign-collision bug
   taught us to add for ACKs, applied here from the start. */
static void Mesh_HandleBeacon(const U8 *bytes)
{
    U8  origCs[MESH_CS_LEN];
    U8  msgId, ttl;
    U32 freq;

    if (!MeshProto_ParseBeacon(bytes, origCs, &msgId, &ttl, &freq))
    {
        return;
    }
    if (memcmp(origCs, g_radioInform.meshCallsign, 6) == 0)
    {
        return;
    }
    if (!MeshProto_BeaconDedupCheckAdd(origCs, msgId))
    {
        return;
    }

    Mesh_StoreBeacon(origCs, freq);

    if (ttl > 0 && MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        memcpy(meshDat.beaconRelayOrigCs, origCs, 6);
        meshDat.beaconRelayMsgId = msgId;
        meshDat.beaconRelayFreq = freq;
        meshDat.beaconRelayTtl = (U8)(ttl - 1);
        meshDat.pendingBeaconRelay = 1;
        meshDat.beaconRelayBackoff = 200 + (U16)(SysTick->VAL % 600);
        meshDat.beaconRelayDeadline = MESH_RELAY_DEADLINE_MS;
    }
}
```

(Task 9 adds the `DisplayMeshBeacons()` live-refresh call into this same
function as part of wiring up the screen.)

- [ ] **Step 2: Wire the RX dispatch arm in MeshTask()**

In `src/App/AppMesh.c`, inside `MeshTask()`, right after the existing:
```c
            else if (bytes[0] == MESH_MAGIC_ACK)
            {
                Mesh_HandleAck(bytes);
            }
```
add:
```c
            else if (bytes[0] == MESH_MAGIC_BEACON)
            {
                Mesh_HandleBeacon(bytes);
            }
```

- [ ] **Step 3: Also drop any deadline-expired pending beacon relay**

Still in `MeshTask()`, right after the existing:
```c
    if (meshDat.pendingRelay && meshDat.relayDeadline == 0)
    {
        meshDat.pendingRelay = 0;
    }
```
add:
```c
    if (meshDat.pendingBeaconRelay && meshDat.beaconRelayDeadline == 0)
    {
        meshDat.pendingBeaconRelay = 0;
    }
```

(This is the "deadline drop" half of relay handling; the "actually send it"
half is Task 8.)

- [ ] **Step 4: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds. `Mesh_StoreBeacon()` (Task 5) is now called, so its
"unused function" warning is gone.

- [ ] **Step 5: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: handle received beacons (dedup, roster store, self-echo guard, queue relay)"
```

---

### Task 8: Beacon relay TX

**Files:**
- Modify: `src/App/AppMesh.c`

**Interfaces:**
- Consumes: `MeshTxBegin()`/`MeshTxEnd()` (existing), `MeshProto_BuildBeacon()` (Task 1), `meshDat.pendingBeaconRelay`/`beaconRelay*` fields (Task 3, populated by Task 7).
- Produces: `static void Mesh_TryRelayBeacon(void)`, wired into `MeshTask()`.

- [ ] **Step 1: Implement Mesh_TryRelayBeacon()**

In `src/App/AppMesh.c`, right after the existing `Mesh_TryRelay()` function,
add:

```c
/* Forwards a beacon this radio received and queued to relay. Mirrors
   Mesh_TryRelay()'s exact busy/backoff-vs-done logic. */
static void Mesh_TryRelayBeacon(void)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];
    U8  savedSwitchAB;
    U8  result;

    result = MeshTxBegin(&savedSwitchAB);
    if (result == MESH_TX_OK)
    {
        MeshProto_BuildBeacon(bytes, meshDat.beaconRelayOrigCs, meshDat.beaconRelayMsgId,
                               meshDat.beaconRelayTtl, meshDat.beaconRelayFreq);
        MeshProto_BytesToWords(bytes, words);
        Rfic_EnterMeshMode(1);
        Rfic_MeshTransmit(words);
    }
    MeshTxEnd(savedSwitchAB, result);

    if (result == MESH_TX_BUSY)
    {
        meshDat.beaconRelayBackoff = 200 + (U16)(SysTick->VAL % 600);
    }
    else
    {
        meshDat.pendingBeaconRelay = 0;
    }
}
```

- [ ] **Step 2: Wire the backoff-fire check into MeshTask()**

In `src/App/AppMesh.c`, inside `MeshTask()`'s `if (MeshRxAllowed())` block,
right after the existing:
```c
        if (meshDat.pendingRelay && meshDat.backoffTime == 0)
        {
            Mesh_TryRelay();         /* Task 7 */
        }
```
add:
```c

        if (meshDat.pendingBeaconRelay && meshDat.beaconRelayBackoff == 0)
        {
            Mesh_TryRelayBeacon();
        }
```

- [ ] **Step 3: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds.

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: relay received beacons (TTL-limited, like messages)"
```

---

### Task 9: Beacon roster UI screen

**Files:**
- Modify: `src/Gui/DisplayMesh.h`
- Modify: `src/Gui/DisplayMesh.c`
- Modify: `src/App/AppMesh.c`

**Interfaces:**
- Consumes: `meshBeacons[]`, `meshBeaconCnt`, `meshDat.beaconCursor`, `meshDat.uptimeHalfSec` (Task 3), `MESHUI_BEACONS` (Task 3), `LCD_ClearWorkArea()`/`LCD_DisplayText()`/`LCD_UpdateWorkAre()`/`FONTSIZE_12x12`/`LCD_DIS_NORMAL`/`LCD_DIS_INVERT` (existing display primitives, same ones `DisplayMeshInbox()` already uses).
- Produces: `extern void DisplayMeshBeacons(void)`. Wired into `KeyProcess_Mesh()`'s `#` key and `Mesh_HandleBeacon()`'s live-refresh call.

- [ ] **Step 1: Declare DisplayMeshBeacons() in DisplayMesh.h**

In `src/Gui/DisplayMesh.h`, right after:
```c
extern void DisplayMeshInbox(void);
```
add:
```c
extern void DisplayMeshBeacons(void);
```

- [ ] **Step 2: Implement DisplayMeshBeacons() in DisplayMesh.c**

In `src/Gui/DisplayMesh.c`, right after the existing `DisplayMeshInbox()`
function, add:

```c
/* Age formatting: compact to at most 3 chars so a full row (6-char callsign +
   space + 9-char freq + space + age) stays within the ~20-char single-line
   budget the inbox preview already works within. Hours are capped at 99. */
static void MeshBeaconAgeStr(char *out, U32 ageSec)
{
    if (ageSec < 60)
    {
        sprintf(out, "%lus", (unsigned long)ageSec);
    }
    else if (ageSec < 3600)
    {
        sprintf(out, "%lum", (unsigned long)(ageSec / 60));
    }
    else
    {
        U32 hours = ageSec / 3600;
        if (hours > 99) hours = 99;
        sprintf(out, "%luh", (unsigned long)hours);
    }
}

extern void DisplayMeshBeacons(void)
{
    U8 row, idx, y;
    char line[24];
    char ageStr[4];
    U32 ageSec;

    LCD_ClearWorkArea();
    if (meshBeaconCnt == 0)
    {
        LCD_DisplayText(26, 20, (U8 *)"NO BEACONS", FONTSIZE_12x12, LCD_DIS_NORMAL);
        LCD_UpdateWorkAre();
        return;
    }

    for (row = 0; row < 3; row++)
    {
        idx = (U8)((meshDat.beaconCursor / 3) * 3 + row);
        if (idx >= meshBeaconCnt)
        {
            break;
        }
        y = (U8)(14 + row * 12);

        ageSec = (meshDat.uptimeHalfSec - meshBeacons[idx].heardAtHalfSec) / 2;
        MeshBeaconAgeStr(ageStr, ageSec);

        sprintf(line, "%.6s %03lu.%05lu %s",
                meshBeacons[idx].origCs,
                (unsigned long)(meshBeacons[idx].freq / 100000),
                (unsigned long)(meshBeacons[idx].freq % 100000),
                ageStr);

        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12,
                        (idx == meshDat.beaconCursor) ? LCD_DIS_INVERT : LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}
```

- [ ] **Step 3: Wire the live-refresh call into Mesh_HandleBeacon()**

In `src/App/AppMesh.c`, in `Mesh_HandleBeacon()` (Task 7), right after the
`Mesh_StoreBeacon(origCs, freq);` line, add:
```c
    if (g_sysRunPara.sysRunMode == MODE_MESH && meshDat.uiScreen == MESHUI_BEACONS)
    {
        DisplayMeshBeacons();
    }
```

- [ ] **Step 4: Wire the `#` key to open the screen, and UP/DOWN/EXIT for it**

In `src/App/AppMesh.c`, in `KeyProcess_Mesh()`:

Change the `KEYID_UP` case from:
```c
        case KEYID_UP:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor > 0)
            {
                meshDat.cursor--;
                DisplayMeshInbox();
            }
            else if (meshDat.uiScreen == MESHUI_READ && meshDat.readScroll > 0)
            {
                meshDat.readScroll--;
                DisplayMeshRead();
            }
            break;
```
to:
```c
        case KEYID_UP:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor > 0)
            {
                meshDat.cursor--;
                DisplayMeshInbox();
            }
            else if (meshDat.uiScreen == MESHUI_READ && meshDat.readScroll > 0)
            {
                meshDat.readScroll--;
                DisplayMeshRead();
            }
            else if (meshDat.uiScreen == MESHUI_BEACONS && meshDat.beaconCursor > 0)
            {
                meshDat.beaconCursor--;
                DisplayMeshBeacons();
            }
            break;
```

Change the `KEYID_DOWN` case from:
```c
        case KEYID_DOWN:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor + 1 < meshDat.inboxCnt)
            {
                meshDat.cursor++;
                DisplayMeshInbox();
            }
            else if (meshDat.uiScreen == MESHUI_READ && meshDat.readScroll < Mesh_ReadMaxScroll())
            {
                meshDat.readScroll++;
                DisplayMeshRead();
            }
            break;
```
to:
```c
        case KEYID_DOWN:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor + 1 < meshDat.inboxCnt)
            {
                meshDat.cursor++;
                DisplayMeshInbox();
            }
            else if (meshDat.uiScreen == MESHUI_READ && meshDat.readScroll < Mesh_ReadMaxScroll())
            {
                meshDat.readScroll++;
                DisplayMeshRead();
            }
            else if (meshDat.uiScreen == MESHUI_BEACONS && (U8)(meshDat.beaconCursor + 1) < meshBeaconCnt)
            {
                meshDat.beaconCursor++;
                DisplayMeshBeacons();
            }
            break;
```

Add a new case for `KEYID_WELL`, right after the existing `KEYID_STAR` case:
```c
        case KEYID_STAR:                     /* * = compose new message */
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                Mesh_ComposeStart();         /* Task 9 */
            }
            break;
```
add:
```c
        case KEYID_WELL:                     /* # = view beacon roster */
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                meshDat.uiScreen = MESHUI_BEACONS;
                meshDat.beaconCursor = 0;
                DisplayMeshBeacons();
            }
            break;
```

Change the `KEYID_EXIT` case's first branch from:
```c
        case KEYID_EXIT:
            if (meshDat.uiScreen == MESHUI_READ)
            {
                meshDat.uiScreen = MESHUI_INBOX;
                DisplayMeshInbox();
            }
```
to:
```c
        case KEYID_EXIT:
            if (meshDat.uiScreen == MESHUI_READ || meshDat.uiScreen == MESHUI_BEACONS)
            {
                meshDat.uiScreen = MESHUI_INBOX;
                DisplayMeshInbox();
            }
```

- [ ] **Step 5: Update the inbox hint text**

`DisplayMeshHint("* TO COMPOSE")` is called twice in `DisplayMeshInbox()`
(`src/Gui/DisplayMesh.c`) — once in the `inboxCnt == 0` early-return branch,
once at the end of the normal path — both byte-identical. `#` works
regardless of whether the inbox has messages (the roster is independent of
`meshInbox[]`), so both should advertise it. Use a single `replace_all` edit
changing every occurrence of:
```c
    DisplayMeshHint("* TO COMPOSE");
```
to:
```c
    DisplayMeshHint("* MSG  # BEACON");
```

- [ ] **Step 6: Verify it compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds.

- [ ] **Step 7: Grep the diff for CJK in new comments**

Run: `git diff -- src/Gui/DisplayMesh.c src/Gui/DisplayMesh.h src/App/AppMesh.c | grep -P '[\x{4e00}-\x{9fff}]'`
Expected: no output (this repo requires all new comments to be English;
`DisplayMesh.c`/`.h`/`AppMesh.c` are plain UTF-8/ASCII files here, not
GB18030, so a normal grep is sufficient — the GB18030 caveat only applies
to `AppMenu.c`/`DisplayMenu.c`/`DisplayMain.c`, touched in Task 10).

- [ ] **Step 8: Commit**

```bash
git add src/Gui/DisplayMesh.h src/Gui/DisplayMesh.c src/App/AppMesh.c
git commit -m "mesh: add beacon roster screen (# from the mesh inbox)"
```

---

### Task 10: Menu item for the beacon interval, and its default

**Files:**
- Modify: `src/Gui/DisplayMenu.h`
- Modify: `src/Gui/DisplayMenu.c` (**GB18030 — byte-level edit only**, see Global Constraints)
- Modify: `src/App/AppMenu.c` (**GB18030 — byte-level edit only**, see Global Constraints)
- Modify: `src/Driver/RadioDataReset.c`

**Interfaces:**
- Consumes: `MESH_BEACON_IDX()` semantics (bits 7:6 of `meshCfg`, Task 3) — this task is where those bits actually get read/written by the user-facing menu; no other task depends on this one.
- Produces: a working `S_MESHBEACON` menu item, and the "default 300s"
  persisted value for a freshly-reset radio.

- [ ] **Step 1: Add S_MESHBEACON to the menu enum and bump MENU_MAX_CNT**

In `src/Gui/DisplayMenu.h`, change:
```c
#define MENU_MAX_CNT              60
```
to:
```c
#define MENU_MAX_CNT              61
```

Change:
```c
    S_MESH,
    S_MESHTTL,
    S_MESHVFO,
    S_MESHCS,
    S_INFO
```
to:
```c
    S_MESH,
    S_MESHTTL,
    S_MESHVFO,
    S_MESHCS,
    S_MESHBEACON,
    S_INFO
```

(`DisplayMenu.h` is plain ASCII/UTF-8, not GB18030 — a normal Edit is fine
here. Only `DisplayMenu.c`/`AppMenu.c` below need the byte-level approach.)

- [ ] **Step 2: Add the MenuList[] row (GB18030 byte-level edit)**

`src/Gui/DisplayMenu.c`'s `MenuList[]` array has this row (pure ASCII,
byte-identical whether read as GB18030 or UTF-8):
```c
    {vo_Null,    "MESH CALLSIGN","MESH CALLSIGN"},
```
immediately followed by the `"VERSION"` row. Insert a new row for the
beacon interval between them, using the same English-both-slots pattern the
other mesh menu items already use (no Chinese translation invented). Do
this with a byte-level Python script (do NOT open the file with Edit/Write):

```python
path = "src/Gui/DisplayMenu.c"
data = open(path, "rb").read()
anchor = b'{vo_Null,    "MESH CALLSIGN","MESH CALLSIGN"},\n'
insert = b'    {vo_Null,    "MESH BEACON","MESH BEACON"},\n'
i = data.find(anchor)
assert i != -1, "anchor not found"
i += len(anchor)
data = data[:i] + insert + data[i:]
open(path, "wb").write(data)
```

Run this as a one-off script (e.g. `python3 - <<'EOF' ... EOF` or a
temp `.py` file executed then discarded), from the repo root.

- [ ] **Step 3: Add the Menu_GetSubItemString() case (GB18030 byte-level edit)**

`src/Gui/DisplayMenu.c` has, inside `Menu_GetSubItemString()`:
```c
            case S_MESHVFO:
            {
                const char *vfoStr[3] = {"ACTIVE", "A", "B"};
                sprintf(disBuf, "%s", vfoStr[g_menuInfo.selectedItem]);
                break;
            }
            case S_MESHCS:
```
Insert a new case between `S_MESHVFO`'s closing `}` and `case S_MESHCS:`,
via the same byte-level approach:

```python
path = "src/Gui/DisplayMenu.c"
data = open(path, "rb").read()
anchor = b'''            case S_MESHVFO:
            {
                const char *vfoStr[3] = {"ACTIVE", "A", "B"};
                sprintf(disBuf, "%s", vfoStr[g_menuInfo.selectedItem]);
                break;
            }
            case S_MESHCS:'''
insert = b'''            case S_MESHVFO:
            {
                const char *vfoStr[3] = {"ACTIVE", "A", "B"};
                sprintf(disBuf, "%s", vfoStr[g_menuInfo.selectedItem]);
                break;
            }
            case S_MESHBEACON:
            {
                const char *beaconStr[4] = {"OFF", "150S", "300S", "600S"};
                sprintf(disBuf, "%s", beaconStr[g_menuInfo.selectedItem]);
                break;
            }
            case S_MESHCS:'''
i = data.find(anchor)
assert i != -1, "anchor not found"
data = data[:i] + insert + data[i + len(anchor):]
open(path, "wb").write(data)
```

- [ ] **Step 4: Verify DisplayMenu.c is still valid GB18030 and only the intended lines changed**

Run:
```bash
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
iconv -f GB18030 -t UTF-8 src/Gui/DisplayMenu.c > /dev/null
echo "iconv exit: $?"
git diff --stat src/Gui/DisplayMenu.c
```
Expected: `iconv exit: 0`, and the diff stat shows only a small number of
insertions (roughly the 1 + 6 lines added above), no deletions, no
unrelated churn.

- [ ] **Step 5: Add the Menu_GetSubItemPara() case in AppMenu.c (GB18030 byte-level edit)**

`src/App/AppMenu.c` has, inside `Menu_GetSubItemPara()`:
```c
        case S_MESHVFO:
        {
            U8 sel = (g_radioInform.meshCfg >> 1) & 0x03;
```
(this is the start of the existing `S_MESHVFO` case; find its full body
through to its closing `break;`/`}` and the following `case S_MESHCS:`
line by reading the file first with the `Read` tool, since the exact
surrounding lines matter for an unambiguous anchor). Insert a new case
right before `case S_MESHCS:`:

```python
path = "src/App/AppMenu.c"
data = open(path, "rb").read()
anchor = b"        case S_MESHCS:\n            g_menuInfo.inputMode = MENU_ONE_CHAR;"
insert = (b"        case S_MESHBEACON:\n"
          b"            g_menuInfo.subMaxItem = 4;\n"
          b"            g_menuInfo.selectedItem = (g_radioInform.meshCfg >> 6) & 0x03;\n"
          b"            break;\n")
i = data.find(anchor)
assert i != -1, "anchor not found"
data = data[:i] + insert + data[i:]
open(path, "wb").write(data)
```

(This inserts the new `case` immediately before the existing `case
S_MESHCS:` line, using the first few bytes of that case's body as a unique
anchor so the insertion point is unambiguous.)

- [ ] **Step 6: Add the Menu_SaveSelectItem() case in AppMenu.c (GB18030 byte-level edit)**

`src/App/AppMenu.c` has, inside `Menu_SaveSelectItem()`:
```c
        case S_MESHVFO:
            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0x06) | ((g_menuInfo.selectedItem & 0x03) << 1);
            break;
        case S_MESHCS:
        {
```
Insert a new case right before `case S_MESHCS:` here too:

```python
path = "src/App/AppMenu.c"
data = open(path, "rb").read()
anchor = (b'        case S_MESHVFO:\n'
          b'            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0x06) | ((g_menuInfo.selectedItem & 0x03) << 1);\n'
          b'            break;\n'
          b'        case S_MESHCS:\n')
insert = (b'        case S_MESHVFO:\n'
          b'            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0x06) | ((g_menuInfo.selectedItem & 0x03) << 1);\n'
          b'            break;\n'
          b'        case S_MESHBEACON:\n'
          b'            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0xC0) | ((g_menuInfo.selectedItem & 0x03) << 6);\n'
          b'            break;\n'
          b'        case S_MESHCS:\n')
i = data.find(anchor)
assert i != -1, "anchor not found"
data = data[:i] + insert + data[i + len(anchor):]
open(path, "wb").write(data)
```

- [ ] **Step 7: Verify AppMenu.c is still valid GB18030 and only the intended lines changed**

Run:
```bash
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
iconv -f GB18030 -t UTF-8 src/App/AppMenu.c > /dev/null
echo "iconv exit: $?"
git diff --stat src/App/AppMenu.c
```
Expected: `iconv exit: 0`, diff stat shows only the ~9 lines added across
the two insertions, no deletions, no unrelated churn.

- [ ] **Step 8: Update the default meshCfg in RadioDataReset.c**

In `src/Driver/RadioDataReset.c` (plain ASCII/UTF-8, normal Edit is fine),
change:
```c
    g_radioInform.meshCfg = (3 << 3);   /* mesh off, VFO Active, TTL 3 */
```
to:
```c
    g_radioInform.meshCfg = (3 << 3) | (2 << 6);   /* mesh off, VFO Active, TTL 3, beacon 300s */
```

- [ ] **Step 9: Verify it all compiles**

Run:
```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make
```
Expected: build succeeds.

- [ ] **Step 10: Grep the diff for CJK in the new comment**

Run: `git diff -- src/Driver/RadioDataReset.c src/Gui/DisplayMenu.h | grep -P '[\x{4e00}-\x{9fff}]'`
Expected: no output. (The GB18030 files' new lines were already
hand-verified as pure ASCII in Steps 2/3/5/6 above — those bytes are
identical whether decoded as GB18030 or UTF-8, so no separate CJK check is
needed for them beyond the `iconv` exit-code check already run.)

- [ ] **Step 11: Commit**

```bash
git add src/Gui/DisplayMenu.h src/Gui/DisplayMenu.c src/App/AppMenu.c src/Driver/RadioDataReset.c
git commit -m "mesh: add MESH BEACON interval menu item (OFF/150S/300S/600S, default 300S)"
```

---

### Task 11: Full integration verification

**Files:** none modified — verification only.

**Interfaces:** none.

- [ ] **Step 1: Full clean rebuild**

```bash
export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"
cd /home/jbanker/code/BAOFENG-UV-K6-Firmware
make clean
make
```
Expected: build succeeds from clean, producing `bf_uvk6`/`bf_uvk6.bin`/
`bf_uvk6.hex` with a size report.

- [ ] **Step 2: Re-run the full host test suite**

```bash
make test
```
Expected: both `test_meshproto` and `test_dflogic` PASS (exit 0), including
the beacon codec/dedup assertions added in Tasks 1-2.

- [ ] **Step 3: Full-diff CJK sweep**

```bash
git diff --stat
git diff | grep -P '[\x{4e00}-\x{9fff}]'
```
Expected: no CJK output across the entire feature diff (this repo requires
all new comments in English).

- [ ] **Step 4: Review the full diff for scope**

```bash
git diff --stat
```
Expected: only the files this plan touched: `src/App/MeshProto.h`,
`src/App/MeshProto.c`, `tests/host/test_meshproto.c`, `src/App/AppMesh.h`,
`src/App/AppMesh.c`, `src/Driver/Systick.c`, `src/Gui/DisplayMesh.h`,
`src/Gui/DisplayMesh.c`, `src/Gui/DisplayMenu.h`, `src/Gui/DisplayMenu.c`,
`src/App/AppMenu.c`, `src/Driver/RadioDataReset.c`.

- [ ] **Step 5: Note hardware verification is still outstanding**

This plan's automated verification is limited to "compiles + host tests
pass" (per this repo's own testing philosophy — no emulator exists). Report
to the user that the design doc's "Testing" section (7 scenarios: basic
receipt, roster upsert-not-append, no-ACK confirmation, relay path, OFF
setting, roster capacity, host tests) still needs real hardware to fully
verify, same as every other mesh feature in this codebase.

- [ ] **Step 6: No commit needed**

This task only verifies work already committed in Tasks 1-10.
