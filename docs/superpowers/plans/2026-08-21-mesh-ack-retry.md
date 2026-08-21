# Mesh Message Delivery ACK + Retry Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add best-effort delivery confirmation to FSK mesh messaging — recipients ACK a stored message once, senders show live delivery status and auto-retransmit up to 3 times with a stepped+random backoff if no ACK arrives.

**Architecture:** A new single-fragment `MESH_MAGIC_ACK` wire frame (direct-hop only, no relay/TTL). Recipients queue an ACK send (jittered) from inside the existing `Mesh_HandleReassembled()` dedup-gated path. Senders track exactly one pending-send slot in `meshDat` (reusing `composeBuf` for retransmit text instead of a second buffer), driven by a SysTick-decremented timer checked non-blocking in `MeshTask()` — the same shape the existing relay-queue (`pendingRelay`/`backoffTime`) already uses. `Mesh_TxMessage()`'s TX setup/teardown is factored into a shared helper so the new ACK-send path doesn't duplicate it.

**Tech Stack:** C (gnu11), Cortex-M0 baremetal, no RTOS/emulator. Host-testable pure-C protocol code lives in `src/App/MeshProto.c`/`.h` and is exercised by `tests/host/test_meshproto.c` via `make test` (native gcc). Everything touching `meshDat`, the radio driver, or the LCD is Cortex-M0-only and can only be verified by a full `make` build (ARM cross toolchain) plus real hardware — hardware verification is the user's separate step, not part of this plan's automated checks.

**Spec:** `docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md`

## Global Constraints

- ACK is **direct-hop only** — no relay, no TTL, no per-ACK dedup structure (the existing `MeshProto_DedupCheckAdd()` call in `Mesh_HandleReassembled()` already guarantees "queue an ACK at most once per (origCs, msgId)").
- **Single delivered/not-delivered flag** — no per-recipient ACK list.
- **One pending-send slot** — only the most recently sent message is tracked; starting a new compose (`Mesh_ComposeStart()`) abandons tracking of the previous send.
- Retransmission reuses `meshDat.composeBuf` directly (no second 252-byte text buffer) — this couples `Mesh_SendText()`'s retry path to its current single call site (`KeyProcess_MeshCompose()` passing `meshDat.composeBuf`); comment this coupling at both ends per the spec.
- Retry timing: wait window after attempt N (N=0 initial send, 1-3 retransmits) is `1200 + N*800 + random(0,400)` ms — see spec section "Retry timing".
- Every task that touches only `src/App/MeshProto.c`/`.h` must pass `make test` (host tests). Every task must pass a full `make` build with no new warnings before being marked done — build with `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"` if `arm-none-eabi-gcc` isn't already on `PATH`.
- No Chinese comments in any new/edited code (this repo's English-comments-only rule — none of the files this plan touches are GB18030-encoded, so no byte-level editing constraints apply here).

---

## Task 1: ACK wire frame (`MeshProto.h`/`.c`) + host tests

**Files:**
- Modify: `src/App/MeshProto.h`
- Modify: `src/App/MeshProto.c`
- Modify: `tests/host/test_meshproto.c`

**Interfaces:**
- Produces: `#define MESH_MAGIC_ACK 0xB8`; `void MeshProto_BuildAck(unsigned char *out16, const unsigned char *origCs, unsigned char msgId)`; `unsigned char MeshProto_ParseAck(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId)`. Both operate on a 16-byte buffer, matching the existing `MeshProto_Build/ParseFrame0`/`Cont` shape. Later tasks (3, 4, 5) call these.

- [ ] **Step 1: Write the failing test**

In `tests/host/test_meshproto.c`, insert this block right after the existing "continuation fragment: rejects" block (after the closing `}` that currently sits at line 104, before the `/* end-to-end: ... */` comment):

```c
    /* ACK frame: round-trip and rejects */
    {
        unsigned char rxOrigCs[MESH_CS_LEN], rxMsgId;

        MeshProto_BuildAck(buf, (const unsigned char *)"N0CALL", 7);
        assert(buf[0] == MESH_MAGIC_ACK);
        assert(buf[1] == 7);
        assert(memcmp(&buf[2], "N0CALL", 6) == 0);
        assert(buf[8] == 0 && buf[15] == 0);        /* reserved bytes zero-padded */

        assert(MeshProto_ParseAck(buf, rxOrigCs, &rxMsgId) == 1);
        assert(rxMsgId == 7);
        assert(memcmp(rxOrigCs, "N0CALL", 6) == 0);

        buf[0] = 0x55;
        assert(MeshProto_ParseAck(buf, rxOrigCs, &rxMsgId) == 0);   /* bad magic */

        MeshProto_BuildAck(buf, (const unsigned char *)"N0CALL", 7);
        buf[2 + 2] = 0xFF;
        assert(MeshProto_ParseAck(buf, rxOrigCs, &rxMsgId) == 0);   /* non-ASCII inside origCs */
    }
```

- [ ] **Step 2: Run test to verify it fails**

Run: `make test`
Expected: compile FAIL — `MESH_MAGIC_ACK`, `MeshProto_BuildAck`, `MeshProto_ParseAck` undeclared.

- [ ] **Step 3: Add the wire-format constant and prototypes**

In `src/App/MeshProto.h`, add the magic byte right after `MESH_MAGIC_CONT` (line 7):

```c
#define MESH_MAGIC          0xB6   /* frame 0 (metadata fragment) */
#define MESH_MAGIC_CONT     0xB7   /* continuation fragment (text) */
#define MESH_MAGIC_ACK      0xB8   /* delivery ACK: single fragment, direct-hop only (no relay/TTL) */
```

And add the prototypes after the existing continuation-fragment prototypes (after line 41, before `MeshProto_DedupCheckAdd`):

```c
/* Delivery ACK: magic/msgId/origCs of the message being acknowledged. Single 16-byte
   fragment, no relay/TTL -- see docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md. */
extern void          MeshProto_BuildAck(unsigned char *out16, const unsigned char *origCs, unsigned char msgId);
extern unsigned char MeshProto_ParseAck(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId);
```

- [ ] **Step 4: Implement `MeshProto_BuildAck`/`MeshProto_ParseAck`**

In `src/App/MeshProto.c`, add after `MeshProto_ParseCont` (after line 87, before `MeshProto_DedupCheckAdd`):

```c
extern void MeshProto_BuildAck(unsigned char *out16, const unsigned char *origCs, unsigned char msgId)
{
    unsigned char i;
    out16[0] = MESH_MAGIC_ACK;
    out16[1] = msgId;
    copy6(&out16[2], origCs);
    for (i = 8; i < MESH_FRAME_BYTES; i++) out16[i] = 0;
}

extern unsigned char MeshProto_ParseAck(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC_ACK) return 0;
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in16[2 + i])) return 0;
    }
    *msgId = in16[1];
    copy6(origCs, &in16[2]);
    return 1;
}
```

This reuses the existing `copy6()`/`printable()` static helpers already in the file (lines 8-24) — no new helpers needed.

- [ ] **Step 5: Run test to verify it passes**

Run: `make test`
Expected: `all meshproto tests pass`, exit 0.

- [ ] **Step 6: Commit**

```bash
git add src/App/MeshProto.h src/App/MeshProto.c tests/host/test_meshproto.c
git commit -m "mesh: add ACK wire frame (MESH_MAGIC_ACK), host-tested"
```

---

## Task 2: Sender/recipient ACK+retry state fields (`AppMesh.h`, `Systick.c`)

**Files:**
- Modify: `src/App/AppMesh.h`
- Modify: `src/Driver/Systick.c`

**Interfaces:**
- Consumes: none new.
- Produces: new `meshDat` fields `pendingAck`, `ackOrigCs[6]`, `ackMsgId`, `ackBackoff` (recipient-side ACK-send queue); `sendState`, `sendMsgId`, `sendLen`, `sendRetryCount`, `sendAckWait` (sender-side retry tracking); enum `MESH_SEND_IDLE`/`MESH_SEND_WAITING`/`MESH_SEND_DELIVERED`/`MESH_SEND_FAILED`. `ackBackoff` and `sendAckWait` decrement every 1ms tick like the existing `backoffTime`/`relayDeadline`/`rxTimeout`. Tasks 3-6 read/write these fields.

- [ ] **Step 1: Add the state fields and enum to `STR_MESH`**

In `src/App/AppMesh.h`, add the new enum next to the existing `MESH_TX_*` enum (after line 22):

```c
/* Sender-side pending-send tracking, driven by MeshTask()'s ackAckWait-expiry check.
   WAITING -> DELIVERED (matching ACK received) or FAILED (3 retransmits, still no ACK). */
enum { MESH_SEND_IDLE = 0, MESH_SEND_WAITING, MESH_SEND_DELIVERED, MESH_SEND_FAILED };
```

Then add the new fields to the `STR_MESH` struct (`AppMesh.h:33-61`), inserted after the existing `relayDeadline` field and again after `composeTapTime`, keeping the struct's existing grouping (relay-queue fields together, compose fields together, then a new ACK/retry group at the end before `rxTimeout`):

```c
typedef struct
{
    U8  state;          /* MESH_IDLE / MESH_ARMED */
    U8  uiScreen;       /* MESHUI_* , valid in MODE_MESH */
    U8  cursor;         /* inbox selection index */
    U8  readScroll;     /* MESHUI_READ: index (in 20-char body rows) of the top row shown;
                            reset to 0 whenever a message is (re)opened */
    U8  unreadCnt;
    U8  inboxCnt;
    U8  msgIdCtr;
    U8  pendingRelay;
    U8  txInProgress;   /* 1 while Mesh_TxMessage() is keyed: suppresses ANI/PTT-ID tone burst */
    STR_MESH_FRAME relayFrame;
    U16 backoffTime;    /* ms, decremented in SysTickHandler */
    U16 relayDeadline;  /* ms, decremented in SysTickHandler; pendingRelay is dropped at 0 */
    U16 popupTime;      /* ms, decremented in SysTickHandler */
    U8  composeLen;
    U8  composeBuf[MESH_TEXT_MAX];
    U8  composeLastKey;
    U8  composeTapIdx;
    U16 composeTapTime; /* ms, decremented in SysTickHandler */
    U8  rxActive;        /* 1 while a fragment reassembly is in progress */
    STR_MESH_FRAME rxFrame;  /* ttl/origCs/msgId/relayCs from the in-progress frame 0; .text/.len
                                 fill in as continuation fragments arrive */
    U8  rxFragCount;     /* total fragments expected (frame 0 + continuation), from frame 0 */
    U32 rxFragMask;      /* bit (fragIdx-1) set once that continuation fragment has been received;
                             U32 to cover up to MESH_FRAGCOUNT_MAX-1 continuation fragments */
    U16 rxTimeout;       /* ms, decremented in SysTickHandler; reassembly abandoned at 0 */
    U8  pendingAck;      /* 1 while an ACK is queued to send after ackBackoff elapses */
    U8  ackOrigCs[6];    /* origCs of the message being acknowledged */
    U8  ackMsgId;
    U16 ackBackoff;      /* ms, decremented in SysTickHandler; ACK sent when this hits 0 */
    U8  sendState;       /* MESH_SEND_*; tracks the single most-recently-sent message */
    U8  sendMsgId;
    U8  sendLen;         /* length of the text in meshDat.composeBuf that was sent -- retransmit
                             reuses composeBuf directly, see Mesh_SendText()'s comment */
    U8  sendRetryCount;  /* retransmits sent so far, 0-3 */
    U16 sendAckWait;     /* ms, decremented in SysTickHandler; retry/fail fires at 0 while
                             sendState == MESH_SEND_WAITING */
} STR_MESH;
```

- [ ] **Step 2: Decrement the two new timers in `SysTickHandler`**

In `src/Driver/Systick.c`, add alongside the existing mesh timer block (after `rxTimeout`, `Systick.c:25-28`):

```c
    if (meshDat.rxTimeout != 0)
    {
        meshDat.rxTimeout--;
    }
    if (meshDat.ackBackoff != 0)
    {
        meshDat.ackBackoff--;
    }
    if (meshDat.sendAckWait != 0)
    {
        meshDat.sendAckWait--;
    }
```

- [ ] **Step 3: Build to verify it compiles**

Run (with the ARM toolchain on `PATH`): `make`
Expected: build succeeds, no new warnings, `bf_uvk6.bin` produced. (`Systick.c` and `AppMesh.h` are struct/field-only changes with no logic yet touching the new fields, so nothing else should need to change to compile.)

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.h src/Driver/Systick.c
git commit -m "mesh: add ACK/retry state fields to meshDat"
```

---

## Task 3: TX plumbing refactor + `Mesh_TxAck()` (`AppMesh.c`)

**Files:**
- Modify: `src/App/AppMesh.c:311-432` (replaces `Mesh_TxMessage`, adds `MeshTxBegin`/`MeshTxEnd`/`Mesh_TxAck`)

**Interfaces:**
- Consumes: `MeshProto_BuildAck()` (Task 1), `meshDat.pendingAck`/`ackOrigCs`/`ackMsgId` (Task 2, not yet wired to a caller — that's Task 4).
- Produces: `static U8 MeshTxBegin(U8 *savedSwitchAB)` / `static void MeshTxEnd(U8 savedSwitchAB, U8 beginResult)` (radio side-select / channel-busy-check / key-up / teardown, shared by both TX paths); `static void Mesh_TxAck(const U8 *origCs, U8 msgId)`. `Mesh_TxMessage()`'s existing signature/behavior (`static U8 Mesh_TxMessage(const STR_MESH_FRAME *f)`, returns `MESH_TX_OK`/`MESH_TX_BUSY`/`MESH_TX_REFUSED`) is unchanged for all existing callers (`Mesh_SendText()`, `Mesh_TryRelay()`) — this is a behavior-preserving refactor, not a new feature.

This task has no host-testable unit (register-level radio code) — verification is a full `make` build plus a careful read-through diff against the pre-refactor logic (spelled out below) to confirm no behavior changed.

- [ ] **Step 1: Replace `Mesh_TxMessage()` (`AppMesh.c:311-432`) with the split version**

Replace the full block from the `MeshChannelBusy()` function through the end of `Mesh_TxMessage()` (currently `AppMesh.c:311-432`) with:

```c
static U8 MeshChannelBusy(void)
{
    /* At squelch level 0, GetSQLinkState is always TRUE, so skip the busy check in that case */
    if (g_radioInform.sqlLevel == 0)
    {
        return 0;
    }
    return Rfic_GetSQLinkState() ? 1 : 0;
}

/* Shared TX setup for both a multi-fragment message (Mesh_TxMessage) and a single-fragment
   ACK (Mesh_TxAck): radio side-select, channel-busy check, key-up. Returns MESH_TX_OK if the
   radio is now keyed and ready to write fragments, MESH_TX_BUSY (channel busy, nothing was
   touched beyond side-select) or MESH_TX_REFUSED (TX prohibited -- band/txForbid -- key-up
   itself failed) otherwise. Callers must pair this with MeshTxEnd(), passing this return
   value through, on every path including early-return ones. */
static U8 MeshTxBegin(U8 *savedSwitchAB)
{
    U16 waitMs;

    *savedSwitchAB = g_ChannelVfoInfo.switchAB;
    DualStandbyWorkOFF();

    /* The side selected by the MESH VFO setting is used for both RX and TX.
       Radio_EnterTxMode() internally calls DualStandbyWorkOFF() ->
       DualChannelSwitch2Main() again, which resets g_CurrentVfo based on switchAB,
       so just changing the pointer would get overwritten: here we temporarily
       switch the whole working side instead, so the TX-frequency legality check,
       RFIC configuration and PA band selection all act on the side that actually
       transmits. MeshTxEnd() restores it, on every exit path. */
    MeshSideSelect(MeshSideIndexCfg());

    if (MeshChannelBusy())                        /* Sampled once, before the whole TX burst */
    {
        /* Channel busy, don't transmit this time: don't tear down FSK, don't RxReset() --
           avoids interrupting an in-progress voice call every time a backoff retry happens */
        return MESH_TX_BUSY;
    }

    if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
    }

    meshDat.txInProgress = 1;     /* Suppress the ANI/callsign-tone burst in RF_TxTask()'s TX_READY branch */
    Radio_EnterTxMode();                          /* Includes the TX-frequency legality check */
    if (g_rfState != RF_TX)
    {
        meshDat.txInProgress = 0;
        return MESH_TX_REFUSED;                   /* TX is prohibited (band/txForbid), don't retry */
    }

    /* Radio_EnterTxMode() only synchronously sets g_rfState and sets g_rfTxState=TX_READY;
       actually switching the RFIC into TX state (frequency synthesizer / PA enable) happens
       in RF_TxTask()'s TX_READY branch, which is normally driven by the scheduler calling
       RF_Task() periodically. This is a single blocking call and won't naturally see the
       next scheduler pass, so we explicitly drive it once here to make sure the PA is
       really powered up before writing the first FSK fragment. */
    for (waitMs = 0; waitMs < 100 && g_rfTxState == TX_READY; waitMs++)
    {
        RF_Task();
        DelayMs(1);
    }

    Rfic_SetScramble(0, g_CurrentVfo->tx->frequency);   /* Regulatory: scrambling disabled */
    DelayMs(60);                                  /* TX chain settling time */
    return MESH_TX_OK;
}

/* Shared TX teardown, paired 1:1 with MeshTxBegin() -- beginResult is exactly what
   MeshTxBegin() returned (or MESH_TX_OK if fragments were written successfully). */
static void MeshTxEnd(U8 savedSwitchAB, U8 beginResult)
{
    if (beginResult == MESH_TX_OK)
    {
        Rfic_ExitFSKMode();
        /* Mirrors the TX teardown order used in AppAlarm.c */
        Rfic_SetPA(0);
        Rfic_RxTxOnOffSetup(RFIC_IDLE);
        RF_PowerSet(g_ChannelVfoInfo.BandFlag, PWR_OFF);
        g_rfTxState = TX_STOP;
        meshDat.txInProgress = 0;
    }
    MeshSideSelect(savedSwitchAB);                /* Restore the user's working side: every exit path goes through here */
    if (beginResult != MESH_TX_BUSY)
    {
        RxReset();                                /* Skipped when the channel was busy: RFIC state wasn't touched, no reconfig needed */
    }
}

/* Return value: MESH_TX_OK / MESH_TX_BUSY (recoverable, channel busy) / MESH_TX_REFUSED
   (permanent refusal, band TX-disabled/txForbid, should not retry) — callers must
   handle these differently. Sends every fragment of the message (one frame 0 plus
   MeshProto_FragCount(f->len)-1 continuation fragments) under a single continuous
   key-up. See docs/superpowers/specs/2026-08-21-mesh-fragmentation-design.md. */
static U8 Mesh_TxMessage(const STR_MESH_FRAME *f)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];
    U8  savedSwitchAB;
    U8  result;
    U8  fragCount;
    U8  fragIdx;
    U8  sent;
    U8  chunkLen;

    result = MeshTxBegin(&savedSwitchAB);
    if (result != MESH_TX_OK)
    {
        MeshTxEnd(savedSwitchAB, result);
        return result;
    }

    fragCount = MeshProto_FragCount(f->len);

    /* One continuous key-up carries every fragment of the message: frame 0 (metadata,
       no text) followed by fragCount-1 continuation fragments (text, 12 bytes each,
       the last one carrying whatever remains). */
    MeshProto_BuildFrame0(bytes, f);
    MeshProto_BytesToWords(bytes, words);
    Rfic_EnterMeshMode(1);
    Rfic_MeshTransmit(words);

    sent = 0;
    for (fragIdx = 1; fragIdx < fragCount; fragIdx++)
    {
        chunkLen = (U8)(f->len - sent);
        if (chunkLen > MESH_CONT_TEXT_MAX)
        {
            chunkLen = MESH_CONT_TEXT_MAX;
        }
        MeshProto_BuildCont(bytes, f->msgId, fragIdx, &f->text[sent], chunkLen);
        MeshProto_BytesToWords(bytes, words);
        Rfic_EnterMeshMode(1);
        Rfic_MeshTransmit(words);
        sent = (U8)(sent + chunkLen);
    }

    MeshTxEnd(savedSwitchAB, MESH_TX_OK);
    return MESH_TX_OK;
}

/* Sends a single-fragment delivery ACK for (origCs, msgId). Best-effort, same as any other
   mesh TX: if the channel is busy or TX is refused, the ACK is simply lost -- there is no
   retry of the ACK itself (the sender's own retry, driven by Mesh_SendRetryOrFail(), is what
   covers a lost ACK from the sender's point of view). */
static void Mesh_TxAck(const U8 *origCs, U8 msgId)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];
    U8  savedSwitchAB;
    U8  result;

    result = MeshTxBegin(&savedSwitchAB);
    if (result == MESH_TX_OK)
    {
        MeshProto_BuildAck(bytes, origCs, msgId);
        MeshProto_BytesToWords(bytes, words);
        Rfic_EnterMeshMode(1);
        Rfic_MeshTransmit(words);
    }
    MeshTxEnd(savedSwitchAB, result);
}
```

Note `MeshChannelBusy()` is repeated verbatim above (it already existed at the top of this block, `AppMesh.c:311-319`) — it isn't changing, it's included so the replacement range is contiguous and unambiguous.

- [ ] **Step 2: Build to verify it compiles and behaves the same**

Run: `make`
Expected: build succeeds, no new warnings.

Read through the diff once against the description above and confirm: (a) `Mesh_TxMessage()`'s three return paths (busy / refused / ok) do exactly what they did before — busy skips all teardown and `RxReset()`, refused skips the RF teardown but still restores `switchAB` and calls `RxReset()`, ok does the full teardown; (b) no register-level call (`Rfic_*`, `RF_PowerSet`, `RxReset`, `Radio_EnterTxMode`) was added, removed, or reordered relative to the pre-refactor version, only moved between functions.

- [ ] **Step 3: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: factor TX setup/teardown into MeshTxBegin/MeshTxEnd, add Mesh_TxAck"
```

---

## Task 4: Recipient-side ACK send (`AppMesh.c`)

**Files:**
- Modify: `src/App/AppMesh.c:500-524` (`Mesh_HandleReassembled`)
- Modify: `src/App/AppMesh.c:593-681` (`MeshTask`)

**Interfaces:**
- Consumes: `Mesh_TxAck()` (Task 3), `meshDat.pendingAck`/`ackOrigCs`/`ackMsgId`/`ackBackoff` (Task 2).
- Produces: nothing new consumed by later tasks — this task is "recipient sends the ACK", Task 5 is "sender receives it".

- [ ] **Step 1: Queue an ACK send from `Mesh_HandleReassembled()`**

In `src/App/AppMesh.c`, modify `Mesh_HandleReassembled()` (currently lines 500-524):

```c
static void Mesh_HandleReassembled(const STR_MESH_FRAME *f)
{
    STR_MESH_FRAME relay;

    /* Queue a delivery ACK on EVERY valid reassembled frame -- including a retransmit
       duplicate that the dedup check below is about to reject -- not just the first
       time this (origCs, msgId) is seen. The ACK itself has no retry (see Mesh_TxAck()
       in Task 3): if this attempt is lost to channel congestion during ackBackoff's
       jitter window, the ONLY other chance to ack this message is if the sender
       retransmits and we get to run this function again. Gating the ACK queue behind
       dedup would mean a single lost ACK permanently defeats the sender's whole retry
       mechanism -- the recipient already has the message and would never try to ack it
       again, so the sender would retry 3 times, get nothing, and show "NO ACK" even
       though delivery actually succeeded on attempt 1. Storage/notify/relay stay
       dedup-gated below exactly as before, to avoid duplicate UI churn and relay
       storms -- only re-acknowledging is cheap enough to always retry. Jittered so
       that when several radios receive the same transmission directly, their ACKs
       don't all key up in the same instant. Direct-hop only: no relay/TTL for the ACK
       itself, see the design doc. */
    memcpy(meshDat.ackOrigCs, f->origCs, 6);
    meshDat.ackMsgId = f->msgId;
    meshDat.pendingAck = 1;
    meshDat.ackBackoff = 100 + (U16)(SysTick->VAL % 400);   /* 100-500ms random jitter */

    if (!MeshProto_DedupCheckAdd(f->origCs, f->msgId))
    {
        return;
    }

    Mesh_StoreInbox(f);
    BeepOut(BEEP_FASTSW);
    Mesh_NotifyUi();                 /* Task 10: popup / badge / list refresh */

    /* Relay: TTL>0 and this radio's callsign is valid */
    if (f->ttl > 0 && MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        relay = *f;
        relay.ttl--;
        memcpy(relay.relayCs, g_radioInform.meshCallsign, 6);
        meshDat.relayFrame = relay;
        meshDat.pendingRelay = 1;
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);  /* Random backoff */
        meshDat.relayDeadline = MESH_RELAY_DEADLINE_MS;         /* Dropped if not sent before this expires */
    }
}
```

- [ ] **Step 2: Send the queued ACK, and drop it on disarm, in `MeshTask()`**

In `src/App/AppMesh.c`, modify `MeshTask()` (currently lines 593-681) in two places.

First, alongside the existing relay-send check (inside the `if (MeshRxAllowed())` block, currently lines 665-668):

```c
        if (meshDat.pendingRelay && meshDat.backoffTime == 0)
        {
            Mesh_TryRelay();         /* Task 7 */
        }

        if (meshDat.pendingAck && meshDat.ackBackoff == 0)
        {
            Mesh_TxAck(meshDat.ackOrigCs, meshDat.ackMsgId);
            meshDat.pendingAck = 0;
        }
```

Second, in the disarm branch (currently lines 670-680), drop any queued ACK the same way `pendingRelay` is already dropped:

```c
    else if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
        meshDat.pendingRelay = 0;   /* Disarmed (including MESH being turned off): drop any pending relay */
        meshDat.pendingAck = 0;    /* ...and any pending ACK */
        Mesh_RxAbort();             /* Any in-progress reassembly can't continue without RX */
        RxReset();                  /* Force RF_RxTask() through RX_READY -> Rfic_ConfigRxMode() to
                                        fully reprogram the RFIC back to FM mode; RF_RxTask() was
                                        skipped the whole time Mesh held the RFIC (see RF_RxTask()),
                                        so g_rfRxState is stale and must not just resume as-is. */
    }
```

- [ ] **Step 3: Build to verify it compiles**

Run: `make`
Expected: build succeeds, no new warnings.

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: send a delivery ACK once per received message"
```

---

## Task 5: Sender-side ACK receive + retry state machine (`AppMesh.c`)

**Files:**
- Modify: `src/App/AppMesh.c:125-128` (new timing constants)
- Modify: `src/App/AppMesh.c:6-23` (`Mesh_EnterMode`)
- Modify: `src/App/AppMesh.c:130-144` (`Mesh_ComposeStart`)
- Modify: `src/App/AppMesh.c:451-473` (`Mesh_SendText`)
- Modify: `src/App/AppMesh.c:549-591` region (add `Mesh_HandleAck`, `Mesh_SendRetryOrFail`)
- Modify: `src/App/AppMesh.c:593-681` (`MeshTask`: RX dispatch + ackWait-expiry check)

**Interfaces:**
- Consumes: `MeshProto_ParseAck()` (Task 1), `Mesh_TxMessage()` (Task 3), `meshDat.sendState`/`sendMsgId`/`sendLen`/`sendRetryCount`/`sendAckWait` (Task 2).
- Produces: `static void Mesh_SendUiRefresh(void)` (called by Task 6's key-handler edits), `static void Mesh_HandleAck(const U8 *bytes)`, `static void Mesh_SendRetryOrFail(void)` (not called outside this task).

- [ ] **Step 1: Add the retry timing constants**

In `src/App/AppMesh.c`, add alongside the existing timing `#define`s (currently lines 125-128):

```c
#define COMPOSE_TAP_MS  2000
#define MESH_RELAY_DEADLINE_MS  3000    /* Max lifetime of a queued relay before it's dropped */
#define MESH_RX_TIMEOUT_MS      2000    /* Max time to wait for the rest of a message's fragments
                                            before abandoning an in-progress reassembly */
#define SEND_ACKWAIT_BASE_MS    1200    /* Wait window after attempt N (0=initial send, 1-3=retry):
                                            BASE + N*STEP + random(0, JITTER) ms. See the design doc's
                                            "Retry timing" section for the resulting per-attempt table. */
#define SEND_ACKWAIT_STEP_MS    800
#define SEND_ACKWAIT_JITTER_MS  400
```

- [ ] **Step 2: Reset send-state on entering mesh mode and starting a new compose**

In `src/App/AppMesh.c`, modify `Mesh_EnterMode()` (currently lines 6-23):

```c
extern void Mesh_EnterMode(void)
{
    if (!MESH_ENABLED())
    {
        BeepOut(BEEP_ERROR);
        return;
    }
    ExitAllFunction(0);         /* Tear down the current mode (FM/menu/weather/stopwatch/search) first, to avoid stacking modes */
    DualStandbyWorkOFF();
    meshDat.popupTime = 0;      /* Defensive cleanup: avoid a leftover main-screen popup timer firing later by mistake */
    meshDat.pendingRelay = 0;   /* Drop any relay still unsent when entering */
    meshDat.pendingAck = 0;     /* ...and any pending ACK */
    meshDat.sendState = MESH_SEND_IDLE;   /* Abandon tracking of any previous send */
    meshDat.rxActive = 0;       /* Drop any in-progress reassembly when entering */
    g_sysRunPara.sysRunMode = MODE_MESH;
    meshDat.uiScreen = MESHUI_INBOX;
    meshDat.cursor = 0;
    /* Unread count is not cleared here: it decrements as each message is opened, kept in sync with the '*' marker in the list */
    DisplayMeshInbox();
}
```

And `Mesh_ComposeStart()` (currently lines 130-144):

```c
extern void Mesh_ComposeStart(void)
{
    if (!MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        DisplayMeshResult("SET CALLSIGN");
        BeepOut(BEEP_ERROR);
        return;
    }
    /* Starting a new compose abandons tracking/retry of the previous send -- only one
       pending-send slot exists, and composeBuf (which retry reuses as the retransmit
       text buffer, see Mesh_SendText()) is about to start being overwritten by typing. */
    meshDat.sendState = MESH_SEND_IDLE;
    meshDat.uiScreen = MESHUI_COMPOSE;
    meshDat.composeLen = 0;
    meshDat.composeLastKey = 0xFF;
    meshDat.composeTapIdx = 0;
    meshDat.composeTapTime = 0;
    DisplayMeshCompose();
}
```

- [ ] **Step 3: Track the initial send in `Mesh_SendText()`**

In `src/App/AppMesh.c`, modify `Mesh_SendText()` (currently lines 451-473):

```c
/* text/len is always meshDat.composeBuf/meshDat.composeLen in practice (the only caller,
   KeyProcess_MeshCompose(), passes them directly) -- on a successful send this is relied
   on by Mesh_SendRetryOrFail(), which rebuilds a retransmit frame straight from
   meshDat.composeBuf rather than keeping a second copy of the text. If a second caller
   with a different buffer is ever added, this coupling needs revisiting. */
extern U8 Mesh_SendText(const U8 *text, U8 len)
{
    STR_MESH_FRAME f;
    U8 result;

    if (!MESH_ENABLED() || text == 0 || len == 0)
    {
        return MESH_TX_REFUSED;                   /* Feature disabled or empty body: not retryable */
    }
    if (!MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        return MESH_TX_REFUSED;                   /* Callsign not set: not retryable */
    }
    memset(&f, 0, sizeof(f));
    f.ttl = MESH_TTL();
    f.msgType = 0;
    memcpy(f.origCs, g_radioInform.meshCallsign, 6);
    memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
    f.msgId = ++meshDat.msgIdCtr;
    f.len = (len > MESH_TEXT_MAX) ? MESH_TEXT_MAX : len;
    memcpy(f.text, text, f.len);
    MeshProto_DedupCheckAdd(f.origCs, f.msgId);   /* Don't relay our own echo */
    result = Mesh_TxMessage(&f);                  /* MESH_TX_OK/BUSY/REFUSED reported as-is */
    if (result == MESH_TX_OK)
    {
        meshDat.sendState = MESH_SEND_WAITING;
        meshDat.sendMsgId = f.msgId;
        meshDat.sendLen = f.len;
        meshDat.sendRetryCount = 0;
        meshDat.sendAckWait = SEND_ACKWAIT_BASE_MS + (U16)(SysTick->VAL % SEND_ACKWAIT_JITTER_MS);
    }
    return result;
}
```

- [ ] **Step 4: Add `Mesh_SendUiRefresh()`, `Mesh_HandleAck()`, and `Mesh_SendRetryOrFail()`**

`Mesh_HandleAck()`/`Mesh_SendRetryOrFail()` (below) both need to redraw the send-status
popup on a state change, via a small helper, `Mesh_SendUiRefresh()`. That helper is also
needed later by `KeyProcess_MeshCompose()` (Task 6), which is defined *earlier* in the
file (`AppMesh.c:177`) than these two functions — so `Mesh_SendUiRefresh()` itself must be
defined earlier still, ahead of every caller. Add it right after `Mesh_ReadMaxScroll()`
(currently ending at line 44), before `KeyProcess_Mesh`:

```c
/* Redraws the send-status popup (or does nothing if there's nothing to show right now)
   from meshDat.sendState. Called on every state transition: initial send, each retry,
   and final DELIVERED/FAILED. The retry/ACK state machine in MeshTask() keeps running
   regardless of what's on screen -- this only updates the display when it's actually
   the current screen. Task 6 wires this into the key handlers that show/dismiss it;
   this task only needs it to exist so Mesh_HandleAck()/Mesh_SendRetryOrFail() below can
   call it and the file stays buildable on its own. */
static void Mesh_SendUiRefresh(void)
{
    char line[12];

    if (g_sysRunPara.sysRunMode != MODE_MESH || meshDat.uiScreen != MESHUI_INBOX)
    {
        return;
    }
    switch (meshDat.sendState)
    {
        case MESH_SEND_WAITING:
            if (meshDat.sendRetryCount == 0)
            {
                DisplayMeshResult("SENT");
            }
            else
            {
                sprintf(line, "RETRY %d/3", meshDat.sendRetryCount);
                DisplayMeshResult(line);
            }
            meshDat.popupTime = 0;         /* stays up until resolved or dismissed with EXIT */
            break;
        case MESH_SEND_DELIVERED:
            DisplayMeshResult("DELIVERED");
            meshDat.popupTime = 1000;      /* brief flash, then MeshTask returns to the inbox */
            break;
        case MESH_SEND_FAILED:
            DisplayMeshResult("NO ACK");
            meshDat.popupTime = 1000;
            break;
        default:
            break;
    }
}
```

Now add `Mesh_HandleAck()` and `Mesh_SendRetryOrFail()` after `Mesh_HandleContFrame()` (currently ending at line 591), before `MeshTask()`:

```c
static void Mesh_HandleAck(const U8 *bytes)
{
    U8 origCs[MESH_CS_LEN];
    U8 msgId;

    if (!MeshProto_ParseAck(bytes, origCs, &msgId))
    {
        return;
    }
    if (meshDat.sendState != MESH_SEND_WAITING || msgId != meshDat.sendMsgId)
    {
        return;                       /* not for the message we're currently tracking */
    }
    if (memcmp(origCs, g_radioInform.meshCallsign, 6) != 0)
    {
        return;                       /* addressed to some other radio's sent message */
    }
    meshDat.sendState = MESH_SEND_DELIVERED;
    meshDat.sendAckWait = 0;
    Mesh_SendUiRefresh();
}

/* Called from MeshTask() when meshDat.sendAckWait reaches 0 while sendState == WAITING:
   either retransmit (up to 3 times total) or give up. Runs regardless of MeshRxAllowed() --
   Mesh_TxMessage() manages RF state itself, the same as the initial send from the composer
   does without needing to check MeshRxAllowed() first. */
static void Mesh_SendRetryOrFail(void)
{
    STR_MESH_FRAME f;
    U8 result;

    if (meshDat.sendRetryCount >= 3 || !MESH_ENABLED() ||
        g_sysRunPara.sysRunMode != MODE_MESH || !MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        /* Either exhausted the retry budget, or the radio has meanwhile left a state
           where sending makes sense (mesh disabled / left MODE_MESH / callsign cleared) --
           give up rather than retry into a state that can't succeed. */
        meshDat.sendState = MESH_SEND_FAILED;
        Mesh_SendUiRefresh();
        return;
    }

    memset(&f, 0, sizeof(f));
    f.ttl = MESH_TTL();                            /* read fresh, same as Mesh_SendText() */
    f.msgType = 0;
    memcpy(f.origCs, g_radioInform.meshCallsign, 6);
    memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
    f.msgId = meshDat.sendMsgId;
    f.len = meshDat.sendLen;
    memcpy(f.text, meshDat.composeBuf, f.len);      /* retransmit reuses composeBuf, see Mesh_SendText() */

    result = Mesh_TxMessage(&f);
    if (result == MESH_TX_OK)
    {
        meshDat.sendRetryCount++;
        meshDat.sendAckWait = (U16)(SEND_ACKWAIT_BASE_MS + meshDat.sendRetryCount * SEND_ACKWAIT_STEP_MS
                                     + (SysTick->VAL % SEND_ACKWAIT_JITTER_MS));
        Mesh_SendUiRefresh();
    }
    else if (result == MESH_TX_BUSY)
    {
        /* Channel still busy right now: don't burn a retry attempt on it, just wait a
           short random backoff and check again. Retry counting is "message went out N
           times with no ACK", not "N attempts to find a clear channel". */
        meshDat.sendAckWait = 200 + (U16)(SysTick->VAL % 400);
    }
    else /* MESH_TX_REFUSED */
    {
        meshDat.sendState = MESH_SEND_FAILED;
        Mesh_SendUiRefresh();
    }
}
```

(`Mesh_SendUiRefresh()` is defined in Task 6 — this task's build step will fail to link/compile until Task 6 adds it. That's expected; Task 6 follows immediately and the two are reviewed as a pair if needed. If you want Task 5 to build in isolation, add a temporary `static void Mesh_SendUiRefresh(void) {}` stub here and remove it in Task 6 — not required, just an option.)

- [ ] **Step 5: Wire the RX dispatch and the ackWait-expiry check into `MeshTask()`**

In `src/App/AppMesh.c`, modify `MeshTask()` (currently lines 593-681) in two places.

First, add the ackWait-expiry check right after the existing "Reassembly abandoned" block (currently lines 627-637), before `if (MeshRxAllowed())`:

```c
    /* Reassembly abandoned: a fragment was lost, or the transmission ended early.
       Silently drop the partial message -- best-effort, no ack, matching the
       existing behavior for a single lost frame (see the design doc). */
    if (meshDat.rxActive && meshDat.rxTimeout == 0)
    {
        if (CatMeshDebugEnabled())
        {
            uartSendChar('T');   /* reassembly timed out */
        }
        Mesh_RxAbort();
    }

    /* Sent message got no ACK within its wait window: retransmit (up to 3 times) or
       give up. Runs unconditionally, same as the two timeout checks above. */
    if (meshDat.sendState == MESH_SEND_WAITING && meshDat.sendAckWait == 0)
    {
        Mesh_SendRetryOrFail();
    }
```

Second, add the `MESH_MAGIC_ACK` dispatch arm alongside the existing frame0/continuation dispatch (currently lines 654-661):

```c
            if (bytes[0] == MESH_MAGIC)
            {
                Mesh_HandleFrame0(bytes);
            }
            else if (bytes[0] == MESH_MAGIC_CONT)
            {
                Mesh_HandleContFrame(bytes);
            }
            else if (bytes[0] == MESH_MAGIC_ACK)
            {
                Mesh_HandleAck(bytes);
            }
```

- [ ] **Step 6: Build to verify it compiles**

Run: `make`
Expected: build succeeds, no new warnings. (The popup won't yet show live RETRY/DELIVERED/NO ACK status on screen — `KeyProcess_MeshCompose()` still sets its own fixed `popupTime = 1000` until Task 6 rewires it — but everything added in this task compiles and links cleanly on its own.)

- [ ] **Step 7: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: sender-side ACK receive and stepped+random retry (up to 3 retransmits)"
```

---

## Task 6: Delivery-status popup UI (`AppMesh.c`)

**Files:**
- Modify: `src/App/AppMesh.c:102-116` (`KeyProcess_Mesh`'s `KEYID_EXIT` case)
- Modify: `src/App/AppMesh.c:196-219` (`KeyProcess_MeshCompose`'s `KEYID_MENU`/send case)
- Modify: `src/App/AppMesh.c:598-618` (`MeshTask`'s popup-expiry block)

**Interfaces:**
- Consumes: `meshDat.sendState`/`sendRetryCount` (Tasks 2, 5), `Mesh_SendUiRefresh()` (Task 5 — already defined, this task only adds callers/removes now-redundant old logic), `DisplayMeshResult()` (existing, `src/Gui/DisplayMesh.h`).
- Produces: nothing new — this task only wires existing pieces into the key handlers.

- [ ] **Step 1: Drive the popup from the initial send in `KeyProcess_MeshCompose()`**

In `src/App/AppMesh.c`, modify the `KEYID_MENU` case of `KeyProcess_MeshCompose()` (currently lines 196-219):

```c
        case KEYID_MENU:                        /* send */
            ComposeCommitPending();
            if (meshDat.composeLen == 0)
            {
                BeepOut(BEEP_ERROR);
                break;
            }
            switch (Mesh_SendText(meshDat.composeBuf, meshDat.composeLen))
            {
                case MESH_TX_OK:
                    meshDat.uiScreen = MESHUI_INBOX;
                    Mesh_SendUiRefresh();       /* shows "SENT" -- Mesh_SendText() already set sendState */
                    break;
                case MESH_TX_REFUSED:           /* Band TX-disabled/txForbid: retrying is pointless */
                    DisplayMeshResult("TX DISABLED");
                    BeepOut(BEEP_ERROR);        /* Stay in the composer */
                    break;
                default:                        /* MESH_TX_BUSY: channel busy, may retry */
                    DisplayMeshResult("BUSY");
                    BeepOut(BEEP_ERROR);        /* Stay in the composer */
                    break;
            }
            break;
```

Note this removes the old fixed `meshDat.popupTime = 1000;` line — `Mesh_SendUiRefresh()` now owns `popupTime` for this screen (0 while WAITING so the popup stays up, 1000 only once DELIVERED/FAILED).

- [ ] **Step 2: Let EXIT dismiss the popup without leaving mesh mode**

In `src/App/AppMesh.c`, modify the `KEYID_EXIT` case of `KeyProcess_Mesh()` (currently lines 102-112):

```c
        case KEYID_EXIT:
            if (meshDat.uiScreen == MESHUI_READ)
            {
                meshDat.uiScreen = MESHUI_INBOX;
                DisplayMeshInbox();
            }
            else if (meshDat.uiScreen == MESHUI_INBOX && meshDat.sendState != MESH_SEND_IDLE)
            {
                /* Dismiss the send-status popup early; the retry/ACK state machine keeps
                   running in MeshTask() regardless of what's on screen -- only the display
                   is dismissed here, same "don't steal the display" posture as elsewhere
                   in this file. A still-WAITING send keeps tracking in the background; a
                   resolved DELIVERED/FAILED has nothing left to track, so it resets to IDLE. */
                if (meshDat.sendState == MESH_SEND_DELIVERED || meshDat.sendState == MESH_SEND_FAILED)
                {
                    meshDat.sendState = MESH_SEND_IDLE;
                }
                meshDat.popupTime = 0;
                DisplayMeshInbox();
            }
            else
            {
                Mesh_ExitMode();
            }
            break;
```

- [ ] **Step 3: Reset `sendState` to IDLE once a resolved popup auto-clears**

In `src/App/AppMesh.c`, modify the MODE_MESH popup-expiry block in `MeshTask()` (currently lines 598-610):

```c
    /* SENT/RETRY/DELIVERED/NO ACK popup timer expiring: the one-shot redraw that fires
       when SysTickHandler decrements popupTime down to 1 overwrites the screen left
       behind by the DisplayHomePage() call that RF_TxTask()'s TX_STOP branch makes one
       tick after the popup is shown. Limited to MODE_MESH, to avoid conflicting with
       Task 10's MODE_MAIN popupTime hook below. Only DELIVERED/FAILED ever arm this timer
       from Mesh_SendUiRefresh() (WAITING leaves popupTime at 0, staying up indefinitely) --
       resolve sendState back to IDLE here so a later EXIT press on the inbox behaves like
       a normal exit instead of thinking there's still a popup to dismiss. */
    if (meshDat.popupTime != 0 && meshDat.popupTime <= 10 && g_sysRunPara.sysRunMode == MODE_MESH)
    {
        meshDat.popupTime = 0;
        if (meshDat.sendState == MESH_SEND_DELIVERED || meshDat.sendState == MESH_SEND_FAILED)
        {
            meshDat.sendState = MESH_SEND_IDLE;
        }
        if (meshDat.uiScreen == MESHUI_INBOX)
        {//the user may have already navigated to a different mesh screen in the meantime; don't steal the display
            DisplayMeshInbox();
        }
    }
```

- [ ] **Step 4: Build to verify it compiles**

Run: `make`
Expected: build succeeds, no new warnings.

- [ ] **Step 5: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: show live SENT/RETRY/DELIVERED/NO ACK status in the send popup"
```

---

## Task 7: Full verification + backlog doc update

**Files:**
- Modify: `docs/mesh-messaging-followups.md`

**Interfaces:** none — this task is verification and documentation only.

- [ ] **Step 1: Run the full host test suite**

Run: `make test`
Expected: `all meshproto tests pass` and `all dflogic tests pass` (the second suite is unrelated pre-existing coverage that must still pass), exit 0.

- [ ] **Step 2: Full clean build**

Run: `make clean && make`
Expected: build succeeds, no new warnings beyond the pre-existing `_close`/`_lseek`/`_read`/`_write not implemented` linker notices (those are unrelated nano-libc stubs, not something this feature touches).

- [ ] **Step 3: Grep for stray debug/placeholder text**

Run: `grep -n "TODO\|FIXME\|XXX" src/App/AppMesh.c src/App/MeshProto.c src/App/MeshProto.h src/App/AppMesh.h`
Expected: no output (or only pre-existing hits unrelated to this feature — check with `git diff main -- <file>` if anything shows up, don't assume).

- [ ] **Step 4: Update the backlog doc**

In `docs/mesh-messaging-followups.md`, replace the "RX reliability: message ACK + retry" section (the whole block from its `###` heading through the paragraph ending "...no point designing retry semantics until basic single-hop reception is confirmed reliable on hardware.") with:

```markdown
### RX reliability: message ACK + retry (done, direct-hop only)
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
```

- [ ] **Step 5: Commit**

```bash
git add docs/mesh-messaging-followups.md
git commit -m "docs: mark mesh ACK+retry done in the followups backlog, note remaining gaps"
```

---

## After this plan

Real verification (does an ACK actually arrive, does retry actually retransmit on air, does the popup look right on the physical LCD) requires two radios and is the user's separate hardware-testing step — see the "Testing" section of `docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md` for the specific scenarios to run (basic round-trip, no-recipient retry-to-failure, late-ACK-during-retry, relay-path-still-fails-to-confirm, two-near-simultaneous-recipients).
