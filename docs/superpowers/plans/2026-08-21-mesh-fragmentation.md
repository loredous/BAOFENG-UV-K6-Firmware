# Mesh Message Fragmentation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the mesh feature's single 64-byte on-air frame (which exceeds the FD6818's real 16-byte FSK FIFO depth, causing every message to be silently corrupted) with a small metadata fragment plus one or more 16-byte text fragments, all sent as one continuous transmission.

**Architecture:** Two fragment shapes at 16 bytes each: a "frame 0" metadata fragment (magic/ttl/origCs/msgId/relayCs/fragCount, no text) and 1-4 continuation fragments (magic/msgId/fragIdx/textLen/text, 12 text bytes each). TX builds and sends all fragments of a message under one PTT key-up. RX reassembles fragments into the existing `STR_MESH_FRAME` structure, keyed by `msgId`, with a timeout that silently drops an incomplete reassembly. Everything downstream of "I have a complete message" (dedup, inbox storage, UI notify, relay queuing) is unchanged.

**Tech Stack:** C (`-std=gnu11`), StdPeriph/CMSIS baremetal firmware, no RTOS. Host-testable protocol layer (`tests/host/`, built with the native `gcc`, no radio required) plus target-only driver/app layers (verified by `make` compiling cleanly; functional correctness requires real hardware, no emulator exists).

**Spec:** `docs/superpowers/specs/2026-08-21-mesh-fragmentation-design.md`

## Global Constraints

- `MESH_TEXT_MAX` stays 48 (unchanged compose UI and inbox storage).
- One physical fragment is exactly 16 bytes (8 words) — this is the FD6818's real FSK FIFO depth, confirmed by bench testing; do not go back to 64 bytes.
- A continuation fragment carries at most 12 text bytes (`MESH_CONT_TEXT_MAX`).
- `fragCount` (total fragments including frame 0) is bounded to `MESH_FRAGCOUNT_MIN=2` .. `MESH_FRAGCOUNT_MAX=5`.
- All fragments of one message are sent under a single PTT key-up (one `Radio_EnterTxMode()`/teardown), not one key-up per fragment.
- Reassembly is best-effort: a lost fragment means the whole message is silently dropped after a timeout, no partial/placeholder display, no ack (that's the separate, already-logged ACK/retry followup in `docs/mesh-messaging-followups.md`).
- No code comments in Chinese (project-wide rule; not relevant to the files this plan touches, all of which are ASCII/English already, but stated for completeness).
- Do not touch `MESH_FRAME_BYTES_RF`/`MESH_FRAME_WORDS_RF`'s *usage* pattern in `DevFD6818.c` beyond their values — the surrounding TX/RX register sequences (settle delay, FIFO clear, etc.) stay structurally the same, just sized for 16 bytes instead of 64.

---

## Task 1: MeshProto wire format — 16-byte fragments (TDD, host-testable)

**Files:**
- Modify: `src/App/MeshProto.h` (full rewrite)
- Modify: `src/App/MeshProto.c` (full rewrite)
- Modify: `tests/host/test_meshproto.c` (full rewrite)

**Interfaces:**
- Produces: `MeshProto_FragCount(unsigned char len) -> unsigned char`, `MeshProto_BuildFrame0(unsigned char *out16, const STR_MESH_FRAME *f)`, `MeshProto_ParseFrame0(const unsigned char *in16, STR_MESH_FRAME *f, unsigned char *fragCount) -> unsigned char`, `MeshProto_BuildCont(unsigned char *out16, unsigned char msgId, unsigned char fragIdx, const unsigned char *text, unsigned char textLen)`, `MeshProto_ParseCont(const unsigned char *in16, unsigned char *msgId, unsigned char *fragIdx, unsigned char *text, unsigned char *textLen) -> unsigned char`. `STR_MESH_FRAME` keeps its current fields/sizes unchanged. `MeshProto_BytesToWords`/`MeshProto_WordsToBytes` keep their names/signatures, now operating on 16-byte/8-word buffers. `MeshProto_DedupCheckAdd`/`MeshProto_DedupReset`/`MeshProto_CallsignValid` unchanged. Constants: `MESH_MAGIC=0xB6`, `MESH_MAGIC_CONT=0xB7`, `MESH_TEXT_MAX=48`, `MESH_CONT_TEXT_MAX=12`, `MESH_FRAME_BYTES=16`, `MESH_FRAME_WORDS=8`, `MESH_CS_LEN=6`, `MESH_DEDUP_SIZE=16`, `MESH_FRAGCOUNT_MIN=2`, `MESH_FRAGCOUNT_MAX=5`.
- Removes: `MeshProto_Build`/`MeshProto_Parse` (the old whole-64-byte-frame functions) — no longer exist, replaced by the frame0/cont pair above. This is a breaking API change to this module; there are no other callers yet (Task 4/5 add the only callers).

- [ ] **Step 1: Write the new header**

Replace the full contents of `src/App/MeshProto.h` with:

```c
#ifndef __MESHPROTO_H
#define __MESHPROTO_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

#define MESH_MAGIC          0xB6   /* frame 0 (metadata fragment) */
#define MESH_MAGIC_CONT     0xB7   /* continuation fragment (text) */
#define MESH_TEXT_MAX       48     /* max message text length, unchanged from the original design */
#define MESH_CONT_TEXT_MAX  12     /* text bytes carried per continuation fragment */
#define MESH_FRAME_BYTES    16     /* one physical fragment == the FD6818's real FSK FIFO depth */
#define MESH_FRAME_WORDS    8
#define MESH_CS_LEN         6
#define MESH_DEDUP_SIZE     16
#define MESH_FRAGCOUNT_MIN  2      /* frame 0 + at least one continuation fragment */
#define MESH_FRAGCOUNT_MAX  5      /* frame 0 + ceil(MESH_TEXT_MAX / MESH_CONT_TEXT_MAX) */

typedef struct
{
    unsigned char ttl;              /* 0-15 on air; config caps at 7 */
    unsigned char msgType;          /* 0 = text; 1-15 reserved */
    unsigned char origCs[MESH_CS_LEN];
    unsigned char msgId;
    unsigned char relayCs[MESH_CS_LEN];
    unsigned char len;              /* 0-48; total text length -- meaningful on a fully-built or
                                        fully-reassembled frame, not on an in-progress reassembly */
    unsigned char text[MESH_TEXT_MAX];
} STR_MESH_FRAME;

/* Number of fragments (including frame 0) needed to carry `len` bytes of text. */
extern unsigned char MeshProto_FragCount(unsigned char len);

/* Frame 0 (metadata): magic/ttl/msgType/origCs/msgId/relayCs/fragCount. Carries no text. */
extern void          MeshProto_BuildFrame0(unsigned char *out16, const STR_MESH_FRAME *f);
extern unsigned char MeshProto_ParseFrame0(const unsigned char *in16, STR_MESH_FRAME *f, unsigned char *fragCount);

/* Continuation fragment: magic/msgId/fragIdx/textLen/text (up to MESH_CONT_TEXT_MAX bytes). */
extern void          MeshProto_BuildCont(unsigned char *out16, unsigned char msgId, unsigned char fragIdx, const unsigned char *text, unsigned char textLen);
extern unsigned char MeshProto_ParseCont(const unsigned char *in16, unsigned char *msgId, unsigned char *fragIdx, unsigned char *text, unsigned char *textLen);

extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_DedupReset(void);
extern unsigned char MeshProto_CallsignValid(const unsigned char *cs);
extern void          MeshProto_BytesToWords(const unsigned char *in16, unsigned short *out8);
extern void          MeshProto_WordsToBytes(const unsigned short *in8, unsigned char *out16);

#endif
```

- [ ] **Step 2: Write the new test file (will fail to build — the implementation doesn't exist yet)**

Replace the full contents of `tests/host/test_meshproto.c` with:

```c
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../../src/App/MeshProto.h"

static STR_MESH_FRAME mk(unsigned char ttl, const char *cs, unsigned char id, const char *txt)
{
    STR_MESH_FRAME f;
    memset(&f, 0, sizeof(f));
    f.ttl = ttl; f.msgType = 0;
    memset(f.origCs, ' ', 6); memcpy(f.origCs, cs, strlen(cs));
    memcpy(f.relayCs, f.origCs, 6);
    f.msgId = id;
    f.len = (unsigned char)strlen(txt);
    memcpy(f.text, txt, f.len);
    return f;
}

int main(void)
{
    unsigned char buf[MESH_FRAME_BYTES];
    STR_MESH_FRAME f = mk(3, "N0CALL", 7, "HELLO MESH");   /* 10 chars -> 2 fragments */
    STR_MESH_FRAME g;
    unsigned char fragCount;

    /* fragment count: 1 (frame 0) + ceil(len/12) */
    assert(MeshProto_FragCount(1) == 2);
    assert(MeshProto_FragCount(12) == 2);
    assert(MeshProto_FragCount(13) == 3);
    assert(MeshProto_FragCount(24) == 3);
    assert(MeshProto_FragCount(25) == 4);
    assert(MeshProto_FragCount(36) == 4);
    assert(MeshProto_FragCount(37) == 5);
    assert(MeshProto_FragCount(48) == 5);

    /* frame 0: round-trip */
    MeshProto_BuildFrame0(buf, &f);
    assert(buf[0] == MESH_MAGIC);
    assert(buf[1] == ((3 << 4) | 0));
    assert(memcmp(&buf[2], "N0CALL", 6) == 0);
    assert(buf[8] == 7);
    assert(memcmp(&buf[9], "N0CALL", 6) == 0);   /* relayCs defaults to origCs, per mk() */
    assert(buf[15] == 2);                        /* fragCount for a 10-char message */
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 1);
    assert(g.ttl == 3 && g.msgId == 7 && fragCount == 2);
    assert(memcmp(g.origCs, "N0CALL", 6) == 0);
    assert(memcmp(g.relayCs, "N0CALL", 6) == 0);

    /* frame 0: rejects */
    buf[0] = 0x55;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* bad magic */
    MeshProto_BuildFrame0(buf, &f);
    buf[1] = (3 << 4) | 1;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* reserved msgType */
    MeshProto_BuildFrame0(buf, &f);
    buf[2 + 2] = 0xFF;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* non-ASCII inside origCs */
    MeshProto_BuildFrame0(buf, &f);
    buf[9 + 5] = 0x00;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* non-ASCII inside relayCs */
    MeshProto_BuildFrame0(buf, &f);
    buf[15] = 1;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* fragCount below MESH_FRAGCOUNT_MIN */
    MeshProto_BuildFrame0(buf, &f);
    buf[15] = 6;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* fragCount above MESH_FRAGCOUNT_MAX */

    /* continuation fragment: round-trip (whole 10-char message fits in one) */
    {
        unsigned char rxMsgId, rxFragIdx, rxTextLen, rxText[MESH_CONT_TEXT_MAX];

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        assert(buf[0] == MESH_MAGIC_CONT);
        assert(buf[1] == 7);
        assert(buf[2] == 1);
        assert(buf[3] == 10);
        assert(memcmp(&buf[4], "HELLO MESH", 10) == 0);
        assert(buf[4 + 10] == 0);                  /* zero padding past textLen */

        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 1);
        assert(rxMsgId == 7 && rxFragIdx == 1 && rxTextLen == 10);
        assert(memcmp(rxText, "HELLO MESH", 10) == 0);
    }

    /* continuation fragment: rejects */
    {
        unsigned char rxMsgId, rxFragIdx, rxTextLen, rxText[MESH_CONT_TEXT_MAX];

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[0] = 0x55;
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 0);  /* bad magic */

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[3] = MESH_CONT_TEXT_MAX + 1;
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 0);  /* textLen too big */

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[4 + 3] = 0xA1;                          /* non-ASCII inside the valid text range */
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 0);

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[4 + 10] = 0xA1;                         /* non-ASCII in the padding, past textLen -- ignored */
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 1);
    }

    /* end-to-end: a 13-char message needs 3 fragments (frame 0 + two continuation) */
    {
        STR_MESH_FRAME big = mk(1, "K7ABC", 9, "0123456789ABC");   /* 13 chars */
        unsigned char fbuf[MESH_FRAME_BYTES];
        unsigned char cbuf1[MESH_FRAME_BYTES], cbuf2[MESH_FRAME_BYTES];
        unsigned char fc, m1, i1, l1, t1[MESH_CONT_TEXT_MAX], m2, i2, l2, t2[MESH_CONT_TEXT_MAX];
        unsigned char assembled[MESH_TEXT_MAX];

        assert(MeshProto_FragCount(big.len) == 3);

        MeshProto_BuildFrame0(fbuf, &big);
        MeshProto_BuildCont(cbuf1, big.msgId, 1, big.text, MESH_CONT_TEXT_MAX);
        MeshProto_BuildCont(cbuf2, big.msgId, 2, &big.text[MESH_CONT_TEXT_MAX], (unsigned char)(big.len - MESH_CONT_TEXT_MAX));

        assert(MeshProto_ParseFrame0(fbuf, &g, &fc) == 1 && fc == 3);
        assert(MeshProto_ParseCont(cbuf1, &m1, &i1, t1, &l1) == 1);
        assert(MeshProto_ParseCont(cbuf2, &m2, &i2, t2, &l2) == 1);
        assert(m1 == big.msgId && i1 == 1 && l1 == MESH_CONT_TEXT_MAX);
        assert(m2 == big.msgId && i2 == 2 && l2 == big.len - MESH_CONT_TEXT_MAX);

        memcpy(&assembled[0], t1, l1);
        memcpy(&assembled[l1], t2, l2);
        assert(memcmp(assembled, "0123456789ABC", 13) == 0);
    }

    /* dedup: 16-entry ring keyed on (origCs, msgId) -- unchanged by the frame format change */
    MeshProto_DedupReset();
    assert(MeshProto_DedupCheckAdd(f.origCs, 7) == 1);
    assert(MeshProto_DedupCheckAdd(f.origCs, 7) == 0);
    assert(MeshProto_DedupCheckAdd(f.origCs, 8) == 1);
    assert(MeshProto_DedupCheckAdd((unsigned char *)"K7ABC ", 7) == 1);
    { /* ring evicts oldest after 16 distinct entries */
        unsigned char i;
        for (i = 0; i < 16; i++) assert(MeshProto_DedupCheckAdd(f.origCs, (unsigned char)(100 + i)) == 1);
        assert(MeshProto_DedupCheckAdd(f.origCs, 7) == 1);  /* evicted, counts as new again */
    }

    /* callsign validity -- unchanged */
    assert(MeshProto_CallsignValid((unsigned char *)"N0CALL") == 1);
    assert(MeshProto_CallsignValid((unsigned char *)"      ") == 0);
    assert(MeshProto_CallsignValid((unsigned char *)"\xFF\xFF\xFF\xFF\xFF\xFF") == 0);

    /* word packing round-trip, now over a 16-byte/8-word fragment */
    { unsigned short w[MESH_FRAME_WORDS]; unsigned char b2[MESH_FRAME_BYTES];
      MeshProto_BuildFrame0(buf, &f);
      MeshProto_BytesToWords(buf, w);
      assert(w[0] == (unsigned short)((MESH_MAGIC << 8) | buf[1]));
      MeshProto_WordsToBytes(w, b2);
      assert(memcmp(buf, b2, MESH_FRAME_BYTES) == 0); }

    printf("all meshproto tests pass\n");
    return 0;
}
```

- [ ] **Step 3: Run the test to verify it fails to build**

Run: `make test`
Expected: compile error from `tests/host/test_meshproto.c` — `MeshProto_FragCount`, `MeshProto_BuildFrame0`, etc. are undeclared (the header from Step 1 doesn't match `MeshProto.c` yet, which still defines the old `MeshProto_Build`/`MeshProto_Parse`).

- [ ] **Step 4: Write the implementation**

Replace the full contents of `src/App/MeshProto.c` with:

```c
#include "MeshProto.h"

typedef struct { unsigned char cs[MESH_CS_LEN]; unsigned char id; } STR_DEDUP_ENTRY;
static STR_DEDUP_ENTRY dedupRing[MESH_DEDUP_SIZE];
static unsigned char dedupHead = 0;
static unsigned char dedupCount = 0;

static void copy6(unsigned char *d, const unsigned char *s)
{
    unsigned char i;
    for (i = 0; i < MESH_CS_LEN; i++) d[i] = s[i];
}

static unsigned char same6(const unsigned char *a, const unsigned char *b)
{
    unsigned char i;
    for (i = 0; i < MESH_CS_LEN; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static unsigned char printable(unsigned char c)
{
    return (c >= 0x20 && c <= 0x7E) ? 1 : 0;
}

extern unsigned char MeshProto_FragCount(unsigned char len)
{
    return (unsigned char)(1 + (len + MESH_CONT_TEXT_MAX - 1) / MESH_CONT_TEXT_MAX);
}

extern void MeshProto_BuildFrame0(unsigned char *out16, const STR_MESH_FRAME *f)
{
    out16[0] = MESH_MAGIC;
    out16[1] = (unsigned char)(((f->ttl & 0x0F) << 4) | (f->msgType & 0x0F));
    copy6(&out16[2], f->origCs);
    out16[8] = f->msgId;
    copy6(&out16[9], f->relayCs);
    out16[15] = MeshProto_FragCount(f->len);
}

extern unsigned char MeshProto_ParseFrame0(const unsigned char *in16, STR_MESH_FRAME *f, unsigned char *fragCount)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC) return 0;
    if ((in16[1] & 0x0F) != 0) return 0;        /* only msgType 0 in v1 */
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in16[2 + i]) || !printable(in16[9 + i])) return 0;
    }
    if (in16[15] < MESH_FRAGCOUNT_MIN || in16[15] > MESH_FRAGCOUNT_MAX) return 0;

    f->ttl = (unsigned char)(in16[1] >> 4);
    f->msgType = (unsigned char)(in16[1] & 0x0F);
    copy6(f->origCs, &in16[2]);
    f->msgId = in16[8];
    copy6(f->relayCs, &in16[9]);
    f->len = 0;                     /* not yet known -- filled in as continuation fragments arrive */
    *fragCount = in16[15];
    return 1;
}

extern void MeshProto_BuildCont(unsigned char *out16, unsigned char msgId, unsigned char fragIdx, const unsigned char *text, unsigned char textLen)
{
    unsigned char i;
    out16[0] = MESH_MAGIC_CONT;
    out16[1] = msgId;
    out16[2] = fragIdx;
    out16[3] = textLen;
    for (i = 0; i < MESH_CONT_TEXT_MAX; i++)
        out16[4 + i] = (i < textLen) ? text[i] : 0;
}

extern unsigned char MeshProto_ParseCont(const unsigned char *in16, unsigned char *msgId, unsigned char *fragIdx, unsigned char *text, unsigned char *textLen)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC_CONT) return 0;
    if (in16[3] > MESH_CONT_TEXT_MAX) return 0;
    for (i = 0; i < in16[3]; i++)
    {
        if (!printable(in16[4 + i])) return 0;
    }
    *msgId = in16[1];
    *fragIdx = in16[2];
    *textLen = in16[3];
    for (i = 0; i < in16[3]; i++) text[i] = in16[4 + i];
    return 1;
}

extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId)
{
    unsigned char i;
    for (i = 0; i < dedupCount; i++)
    {
        if (dedupRing[i].id == msgId && same6(dedupRing[i].cs, origCs)) return 0;
    }
    copy6(dedupRing[dedupHead].cs, origCs);
    dedupRing[dedupHead].id = msgId;
    dedupHead = (unsigned char)((dedupHead + 1) % MESH_DEDUP_SIZE);
    if (dedupCount < MESH_DEDUP_SIZE) dedupCount++;
    return 1;
}

extern void MeshProto_DedupReset(void)
{
    dedupHead = 0;
    dedupCount = 0;
}

extern unsigned char MeshProto_CallsignValid(const unsigned char *cs)
{
    unsigned char c = cs[0];
    if (c >= 'A' && c <= 'Z') return 1;
    if (c >= '0' && c <= '9') return 1;
    return 0;
}

extern void MeshProto_BytesToWords(const unsigned char *in16, unsigned short *out8)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
        out8[i] = (unsigned short)(((unsigned short)in16[2 * i] << 8) | in16[2 * i + 1]);
}

extern void MeshProto_WordsToBytes(const unsigned short *in8, unsigned char *out16)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
    {
        out16[2 * i] = (unsigned char)(in8[i] >> 8);
        out16[2 * i + 1] = (unsigned char)(in8[i] & 0xFF);
    }
}
```

- [ ] **Step 5: Run the test to verify it passes**

Run: `make test`
Expected: `all meshproto tests pass` printed, and the `test_dflogic` suite (unrelated, also run by `make test`) still passes too. Exit code 0.

- [ ] **Step 6: Commit**

```bash
git add src/App/MeshProto.h src/App/MeshProto.c tests/host/test_meshproto.c
git commit -m "mesh: redesign wire format as 16-byte fragments (real FSK FIFO depth)"
```

---

## Task 2: Driver layer — shrink RFIC mesh frame size to 16 bytes

**Files:**
- Modify: `src/Driver/DevFD6818.c:1310-1389` (the `MESH` section)

**Interfaces:**
- Consumes: nothing new.
- Produces: `Rfic_EnterMeshMode(U8 flagTx)`, `Rfic_MeshTransmit(U16 *pData)`, `Rfic_ReadMeshData(U16 *pData)` — same signatures as today, now operating on 8-word/16-byte frames instead of 32-word/64-byte. `MESH_FRAME_BYTES_RF`/`MESH_FRAME_WORDS_RF` become `16`/`8`.

- [ ] **Step 1: Shrink the frame-size constants and register 0x5D length field**

In `src/Driver/DevFD6818.c`, change:

```c
#define MESH_FRAME_BYTES_RF   64
#define MESH_FRAME_WORDS_RF   32
```

to:

```c
#define MESH_FRAME_BYTES_RF   16     /* the FD6818's real FSK FIFO depth -- confirmed by bench
                                         testing; a 64-byte frame silently repeated its first
                                         word after byte 16 on every reception */
#define MESH_FRAME_WORDS_RF   8
```

The `Rfic_EnterMeshMode()` function already computes the register `0x5D` length field from `MESH_FRAME_BYTES_RF` (`Rfic_WriteWord(0x5D, (MESH_FRAME_BYTES_RF - 1) << 8);`), so it picks up the new value automatically — no change needed there beyond the constant.

- [ ] **Step 2: Re-time the transmit delay for the smaller frame**

In `Rfic_MeshTransmit()`, change:

```c
    DelayMs(20);
    Rfic_WriteWord(0x59, REG_59 | 0x0800);        /* fsk_tx_en */
    DelayMs(520);                                 /* 64B*8bit/1200bps=427ms + preamble/sync margin */
```

to:

```c
    DelayMs(20);
    Rfic_WriteWord(0x59, REG_59 | 0x0800);        /* fsk_tx_en */
    DelayMs(150);                                 /* 16B*8bit/1200bps=107ms + preamble/sync margin */
```

- [ ] **Step 3: Update the function doc comments for the new frame size**

Change:

```c
/****************************************************************************
* Function: Rfic_EnterMeshMode
* Purpose: Enter Mesh text-message FSK mode (fixed 64-byte frame). The flagTx
*          parameter is kept for API symmetry.
****************************************************************************/
```

to:

```c
/****************************************************************************
* Function: Rfic_EnterMeshMode
* Purpose: Enter Mesh text-message FSK mode (fixed 16-byte frame -- the
*          FD6818's real FSK FIFO depth). The flagTx parameter is kept for
*          API symmetry.
****************************************************************************/
```

And change:

```c
/****************************************************************************
* Function: Rfic_MeshTransmit
* Purpose: Transmit one 64-byte Mesh frame, blocks for about 520ms.
****************************************************************************/
```

to:

```c
/****************************************************************************
* Function: Rfic_MeshTransmit
* Purpose: Transmit one 16-byte Mesh fragment, blocks for about 150ms.
****************************************************************************/
```

And change:

```c
/****************************************************************************
* Function: Rfic_ReadMeshData
* Purpose: Read one Mesh data frame; returns 1 when the hardware CRC check passes.
****************************************************************************/
```

to:

```c
/****************************************************************************
* Function: Rfic_ReadMeshData
* Purpose: Read one Mesh fragment. The return value (hardware CRC check bit)
*          is unreliable -- confirmed on the bench to report failure on
*          fragments whose bytes are provably intact -- and is not used for
*          acceptance; see MeshProto_ParseFrame0()/MeshProto_ParseCont() in
*          src/App/MeshProto.c for the real integrity check.
****************************************************************************/
```

- [ ] **Step 4: Verify it builds**

Run: `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"; make -j$(nproc)` (adjust the toolchain path if different on the machine running this)
Expected: builds cleanly, `bf_uvk6.bin` produced, no new warnings. (This will not yet compile cleanly against `AppMesh.c` until Tasks 4/5 update its callers to match the new `Rfic_MeshTransmit`/`Rfic_ReadMeshData` word-count expectations implied by `MESH_FRAME_WORDS`/`MESH_FRAME_WORDS_RF` -- both are 8 after this task and Task 1, so no mismatch actually exists; the two constants are independent by design (driver layer vs. protocol layer) and this task alone should build fine.)

- [ ] **Step 5: Commit**

```bash
git add src/Driver/DevFD6818.c
git commit -m "mesh: shrink RFIC frame size to the real 16-byte FSK FIFO depth"
```

---

## Task 3: AppMesh — RX reassembly state + timeout wiring

**Files:**
- Modify: `src/App/AppMesh.h:30-47` (the `STR_MESH` struct)
- Modify: `src/Driver/Systick.c:21-24`

**Interfaces:**
- Consumes: nothing new.
- Produces: new `STR_MESH` fields `rxActive` (`U8`), `rxFrame` (`STR_MESH_FRAME`), `rxFragCount` (`U8`), `rxFragMask` (`U8`), `rxTimeout` (`U16`) — all accessed as `meshDat.rxActive` etc. by Task 5. `rxTimeout` is decremented once per ms by `SysTickHandler()`, matching the existing pattern for `meshDat.backoffTime`/`relayDeadline`/`popupTime`/`composeTapTime`.

- [ ] **Step 1: Add the reassembly fields to `STR_MESH`**

In `src/App/AppMesh.h`, change:

```c
typedef struct
{
    U8  state;          /* MESH_IDLE / MESH_ARMED */
    U8  uiScreen;       /* MESHUI_* , valid in MODE_MESH */
    U8  cursor;         /* inbox selection index */
    U8  unreadCnt;
    U8  inboxCnt;
    U8  msgIdCtr;
    U8  pendingRelay;
    U8  txInProgress;   /* 1 while Mesh_TxFrame() is keyed: suppresses ANI/PTT-ID tone burst */
    STR_MESH_FRAME relayFrame;
    U16 backoffTime;    /* ms, decremented in SysTickHandler */
    U16 relayDeadline;  /* ms, decremented in SysTickHandler; pendingRelay is dropped at 0 */
    U16 popupTime;      /* ms, decremented in SysTickHandler */
    U8  composeLen;
    U8  composeBuf[48];
    U8  composeLastKey;
    U8  composeTapIdx;
    U16 composeTapTime; /* ms, decremented in SysTickHandler */
} STR_MESH;
```

to:

```c
typedef struct
{
    U8  state;          /* MESH_IDLE / MESH_ARMED */
    U8  uiScreen;       /* MESHUI_* , valid in MODE_MESH */
    U8  cursor;         /* inbox selection index */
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
    U8  composeBuf[48];
    U8  composeLastKey;
    U8  composeTapIdx;
    U16 composeTapTime; /* ms, decremented in SysTickHandler */
    U8  rxActive;        /* 1 while a fragment reassembly is in progress */
    STR_MESH_FRAME rxFrame;  /* ttl/origCs/msgId/relayCs from the in-progress frame 0; .text/.len
                                 fill in as continuation fragments arrive */
    U8  rxFragCount;     /* total fragments expected (frame 0 + continuation), from frame 0 */
    U8  rxFragMask;      /* bit (fragIdx-1) set once that continuation fragment has been received */
    U16 rxTimeout;       /* ms, decremented in SysTickHandler; reassembly abandoned at 0 */
} STR_MESH;
```

- [ ] **Step 2: Wire the new timer into `SysTickHandler()`**

In `src/Driver/Systick.c`, change:

```c
    if (meshDat.composeTapTime != 0)
    {
        meshDat.composeTapTime--;
    }
```

to:

```c
    if (meshDat.composeTapTime != 0)
    {
        meshDat.composeTapTime--;
    }
    if (meshDat.rxTimeout != 0)
    {
        meshDat.rxTimeout--;
    }
```

- [ ] **Step 3: Verify it builds**

Run: `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"; make -j$(nproc)`
Expected: builds cleanly. `meshDat.rxActive` etc. are unused at this point (no reads yet, only zero-initialized by the compiler's static init of the global `meshDat`) -- that's expected and not an error; Task 5 adds the code that uses them.

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.h src/Driver/Systick.c
git commit -m "mesh: add RX reassembly state and its SysTick timeout"
```

---

## Task 4: AppMesh — multi-fragment TX (`Mesh_TxMessage`)

**Files:**
- Modify: `src/App/AppMesh.c:293-419` (renames/rewrites `Mesh_TxFrame`, updates its two call sites)
- Modify: `src/Core/Functions.c:29-33` (comment-only, references the renamed function)

**Interfaces:**
- Consumes: `MeshProto_FragCount`, `MeshProto_BuildFrame0`, `MeshProto_BuildCont`, `MeshProto_BytesToWords` (Task 1); `Rfic_EnterMeshMode`, `Rfic_MeshTransmit` (Task 2, now 16-byte/8-word); `MESH_CONT_TEXT_MAX`, `MESH_FRAME_BYTES`, `MESH_FRAME_WORDS` (Task 1's `MeshProto.h`).
- Produces: `Mesh_TxMessage(const STR_MESH_FRAME *f) -> U8` (renamed from `Mesh_TxFrame`, same `MESH_TX_OK`/`MESH_TX_BUSY`/`MESH_TX_REFUSED` return contract) — used by Task 5's relay handling and already-existing `Mesh_SendText()`.

- [ ] **Step 1: Rename and rewrite `Mesh_TxFrame` as `Mesh_TxMessage`, sending every fragment under one key-up**

In `src/App/AppMesh.c`, replace the entire function (from the `/* Return value: ... */` comment through the closing `}` of the old `Mesh_TxFrame`) with:

```c
/* Return value: MESH_TX_OK / MESH_TX_BUSY (recoverable, channel busy) / MESH_TX_REFUSED
   (permanent refusal, band TX-disabled/txForbid, should not retry) — callers must
   handle these differently. Sends every fragment of the message (one frame 0 plus
   MeshProto_FragCount(f->len)-1 continuation fragments) under a single continuous
   key-up. See docs/superpowers/specs/2026-08-21-mesh-fragmentation-design.md. */
static U8 Mesh_TxMessage(const STR_MESH_FRAME *f)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];
    U16 waitMs;
    U8  savedSwitchAB;
    U8  result;
    U8  fragCount;
    U8  fragIdx;
    U8  sent;
    U8  chunkLen;

    fragCount = MeshProto_FragCount(f->len);

    DualStandbyWorkOFF();

    /* The side selected by the MESH VFO setting is used for both RX and TX.
       Radio_EnterTxMode() internally calls DualStandbyWorkOFF() ->
       DualChannelSwitch2Main() again, which resets g_CurrentVfo based on switchAB,
       so just changing the pointer would get overwritten: here we temporarily
       switch the whole working side instead, so the TX-frequency legality check,
       RFIC configuration and PA band selection all act on the side that actually
       transmits. Every exit path restores it at done: (single restore point). */
    savedSwitchAB = g_ChannelVfoInfo.switchAB;
    MeshSideSelect(MeshSideIndexCfg());

    if (MeshChannelBusy())                        /* Sampled once, before the whole multi-fragment burst */
    {
        /* Channel busy, don't transmit this time: don't tear down FSK, don't RxReset() —
           avoids interrupting an in-progress voice call every time a backoff retry happens
           (see the result handling at done:) */
        result = MESH_TX_BUSY;
        goto done;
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
        result = MESH_TX_REFUSED;                 /* TX is prohibited (band/txForbid), don't retry */
        goto done;
    }

    /* Radio_EnterTxMode() only synchronously sets g_rfState and sets g_rfTxState=TX_READY;
       actually switching the RFIC into TX state (frequency synthesizer / PA enable) happens
       in RF_TxTask()'s TX_READY branch, which is normally driven by the scheduler calling
       RF_Task() periodically. Mesh_TxMessage() is a single blocking call and won't naturally
       see the next scheduler pass, so we explicitly drive it once here to make sure the PA
       is really powered up before writing the first FSK fragment (the polling fallback
       described in the task brief). */
    for (waitMs = 0; waitMs < 100 && g_rfTxState == TX_READY; waitMs++)
    {
        RF_Task();
        DelayMs(1);
    }

    Rfic_SetScramble(0, g_CurrentVfo->tx->frequency);   /* Regulatory: scrambling disabled */
    DelayMs(60);                                  /* TX chain settling time */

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

    Rfic_ExitFSKMode();

    /* Mirrors the TX teardown order used in AppAlarm.c */
    Rfic_SetPA(0);
    Rfic_RxTxOnOffSetup(RFIC_IDLE);
    RF_PowerSet(g_ChannelVfoInfo.BandFlag, PWR_OFF);
    g_rfTxState = TX_STOP;
    meshDat.txInProgress = 0;
    result = MESH_TX_OK;

done:
    MeshSideSelect(savedSwitchAB);                /* Restore the user's working side: every exit path goes through here */
    if (result != MESH_TX_BUSY)
    {
        RxReset();                                /* Skipped when the channel was busy: RFIC state wasn't touched, no reconfig needed */
    }
    return result;
}
```

- [ ] **Step 2: Update the two call sites**

In `Mesh_TryRelay()`, change:

```c
    U8 result = Mesh_TxFrame(&meshDat.relayFrame);
```

to:

```c
    U8 result = Mesh_TxMessage(&meshDat.relayFrame);
```

In `Mesh_SendText()`, change:

```c
    return Mesh_TxFrame(&f);                      /* MESH_TX_OK/BUSY/REFUSED reported as-is */
```

to:

```c
    return Mesh_TxMessage(&f);                    /* MESH_TX_OK/BUSY/REFUSED reported as-is */
```

- [ ] **Step 3: Update the stale comment reference in `Functions.c`**

In `src/Core/Functions.c`, change:

```c
    if(g_sysRunPara.sysRunMode == MODE_MESH && meshDat.txInProgress == 0)
    {//Mesh mode: fall back to the main screen on a PTT-style preemption. If txInProgress is
     //set, this call came from Radio_EnterTxMode() inside Mesh_TxFrame() itself, so don't tear down our own mode
        Mesh_ExitMode();
    }
```

to:

```c
    if(g_sysRunPara.sysRunMode == MODE_MESH && meshDat.txInProgress == 0)
    {//Mesh mode: fall back to the main screen on a PTT-style preemption. If txInProgress is
     //set, this call came from Radio_EnterTxMode() inside Mesh_TxMessage() itself, so don't tear down our own mode
        Mesh_ExitMode();
    }
```

- [ ] **Step 4: Verify it builds**

Run: `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"; make -j$(nproc)`
Expected: builds cleanly. (`Mesh_HandleRxFrame()` still calls the old single-frame RX path at this point and still compiles against the unchanged RX code -- Task 5 replaces that side; this task only touches TX.)

- [ ] **Step 5: Commit**

```bash
git add src/App/AppMesh.c src/Core/Functions.c
git commit -m "mesh: send every message fragment under one continuous key-up"
```

---

## Task 5: AppMesh — RX reassembly and `MeshTask()` integration

**Files:**
- Modify: `src/App/AppMesh.c:6-22` (`Mesh_EnterMode`, one added reset line)
- Modify: `src/App/AppMesh.c:439-574` (replaces `Mesh_HandleRxFrame`/`DebugSendHexByte` and rewrites `MeshTask`)

**Interfaces:**
- Consumes: `MeshProto_ParseFrame0`, `MeshProto_ParseCont` (Task 1); `meshDat.rxActive`/`rxFrame`/`rxFragCount`/`rxFragMask`/`rxTimeout` (Task 3); `MESH_MAGIC`, `MESH_MAGIC_CONT`, `MESH_CONT_TEXT_MAX` (Task 1's `MeshProto.h`).
- Produces: `Mesh_RxAbort(void)`, `Mesh_HandleReassembled(const STR_MESH_FRAME *f)`, `Mesh_HandleFrame0(const U8 *bytes)`, `Mesh_HandleContFrame(const U8 *bytes)` — all `static`, only used within `AppMesh.c`. `MeshTask()`'s external signature is unchanged.

- [ ] **Step 1: Reset reassembly state when entering Mesh mode**

In `Mesh_EnterMode()`, change:

```c
    ExitAllFunction(0);         /* Tear down the current mode (FM/menu/weather/stopwatch/search) first, to avoid stacking modes */
    DualStandbyWorkOFF();
    meshDat.popupTime = 0;      /* Defensive cleanup: avoid a leftover main-screen popup timer firing later by mistake */
    meshDat.pendingRelay = 0;   /* Drop any relay still unsent when entering */
```

to:

```c
    ExitAllFunction(0);         /* Tear down the current mode (FM/menu/weather/stopwatch/search) first, to avoid stacking modes */
    DualStandbyWorkOFF();
    meshDat.popupTime = 0;      /* Defensive cleanup: avoid a leftover main-screen popup timer firing later by mistake */
    meshDat.pendingRelay = 0;   /* Drop any relay still unsent when entering */
    meshDat.rxActive = 0;       /* Drop any in-progress reassembly when entering */
```

- [ ] **Step 2: Add the `MESH_RX_TIMEOUT_MS` constant**

In `src/App/AppMesh.c`, change:

```c
#define COMPOSE_TAP_MS  2000
#define MESH_RELAY_DEADLINE_MS  3000    /* Max lifetime of a queued relay before it's dropped */
```

to:

```c
#define COMPOSE_TAP_MS  2000
#define MESH_RELAY_DEADLINE_MS  3000    /* Max lifetime of a queued relay before it's dropped */
#define MESH_RX_TIMEOUT_MS      2000    /* Max time to wait for the rest of a message's fragments
                                            before abandoning an in-progress reassembly */
```

- [ ] **Step 3: Replace `Mesh_HandleRxFrame`/`DebugSendHexByte` with the reassembly functions**

In `src/App/AppMesh.c`, replace everything from `static void Mesh_HandleRxFrame(U8 *raw)` through the end of `static void DebugSendHexByte(U8 v)` (i.e. both of those functions, back to back) with:

```c
static void Mesh_RxAbort(void)
{
    meshDat.rxActive = 0;
    meshDat.rxFragMask = 0;
    meshDat.rxTimeout = 0;
}

static void Mesh_HandleReassembled(const STR_MESH_FRAME *f)
{
    STR_MESH_FRAME relay;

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

static void Mesh_HandleFrame0(const U8 *bytes)
{
    STR_MESH_FRAME f;
    U8 fragCount;

    if (!MeshProto_ParseFrame0(bytes, &f, &fragCount))
    {
        return;
    }
    /* A new frame 0 always starts a fresh reassembly, discarding whatever partial
       reassembly (if any) was already in progress. */
    meshDat.rxFrame = f;
    meshDat.rxFrame.len = 0;
    meshDat.rxFragCount = fragCount;
    meshDat.rxFragMask = 0;
    meshDat.rxActive = 1;
    meshDat.rxTimeout = MESH_RX_TIMEOUT_MS;
    uartSendChar('0');           /* DEBUG: frame 0 accepted, reassembly (re)started -- remove once
                                     this design is confirmed working on hardware */
}

static void Mesh_HandleContFrame(const U8 *bytes)
{
    U8 msgId, fragIdx, textLen;
    U8 text[MESH_CONT_TEXT_MAX];
    U8 bit;

    if (!MeshProto_ParseCont(bytes, &msgId, &fragIdx, text, &textLen))
    {
        return;
    }
    if (!meshDat.rxActive || msgId != meshDat.rxFrame.msgId)
    {
        return;                       /* doesn't belong to the reassembly currently in progress */
    }
    if (fragIdx < 1 || fragIdx >= meshDat.rxFragCount)
    {
        return;
    }
    bit = (U8)(1u << (fragIdx - 1));
    if (meshDat.rxFragMask & bit)
    {
        return;                       /* duplicate, already have this fragment */
    }

    memcpy(&meshDat.rxFrame.text[(fragIdx - 1) * MESH_CONT_TEXT_MAX], text, textLen);
    meshDat.rxFrame.len = (U8)(meshDat.rxFrame.len + textLen);
    meshDat.rxFragMask |= bit;
    meshDat.rxTimeout = MESH_RX_TIMEOUT_MS;
    uartSendChar('c');           /* DEBUG: continuation fragment accepted -- remove once this
                                     design is confirmed working on hardware */

    if (meshDat.rxFragMask == (U8)((1u << (meshDat.rxFragCount - 1)) - 1))
    {
        uartSendChar('R');       /* DEBUG: all fragments present -- remove once confirmed working */
        Mesh_HandleReassembled(&meshDat.rxFrame);
        Mesh_RxAbort();
    }
}
```

- [ ] **Step 4: Rewrite `MeshTask()` to dispatch frame 0 vs. continuation fragments and check the reassembly timeout**

Replace the full body of `MeshTask()` with:

```c
extern void MeshTask(void)
{
    U16 raw[MESH_FRAME_WORDS];
    U8  bytes[MESH_FRAME_BYTES];

    /* SENT popup timer expiring: the one-shot redraw that fires when SysTickHandler
       decrements popupTime down to 1 overwrites the screen left behind by the
       DisplayHomePage() call that RF_TxTask()'s TX_STOP branch makes one tick after
       SENT is shown. Limited to MODE_MESH, to avoid conflicting with Task 10's
       MODE_MAIN popupTime hook below. */
    if (meshDat.popupTime != 0 && meshDat.popupTime <= 10 && g_sysRunPara.sysRunMode == MODE_MESH)
    {
        meshDat.popupTime = 0;
        if (meshDat.uiScreen == MESHUI_INBOX)
        {//the user may have already navigated to a different mesh screen in the meantime; don't steal the display
            DisplayMeshInbox();
        }
    }

    /* Task 10: auto-close the main-screen popup after its 5 s timeout; mutually exclusive
       with the MODE_MESH hook above by mode */
    if (meshDat.popupTime != 0 && meshDat.popupTime <= 10 && g_sysRunPara.sysRunMode == MODE_MAIN)
    {
        meshDat.popupTime = 0;
        DisplayHomePage();
    }

    /* Queued relay timed out without being sent (channel busy for a long time / left the
       sendable state for a long time): drop it rather than let it pile up */
    if (meshDat.pendingRelay && meshDat.relayDeadline == 0)
    {
        meshDat.pendingRelay = 0;
    }

    /* Reassembly abandoned: a fragment was lost, or the transmission ended early.
       Silently drop the partial message -- best-effort, no ack, matching the
       existing behavior for a single lost frame (see the design doc). */
    if (meshDat.rxActive && meshDat.rxTimeout == 0)
    {
        uartSendChar('T');       /* DEBUG: reassembly timed out -- remove once confirmed working */
        Mesh_RxAbort();
    }

    if (MeshRxAllowed())
    {
        if (meshDat.state != MESH_ARMED)
        {
            Rfic_EnterMeshMode(0);
            meshDat.state = MESH_ARMED;
        }

        if (Rfic_GetFskRxFlag())
        {
            Rfic_ReadMeshData(raw);   /* Return value (hardware "CRC" bit) is unreliable -- see
                                          MeshProto_ParseFrame0()/MeshProto_ParseCont(), the real
                                          integrity check */
            MeshProto_WordsToBytes(raw, bytes);

            if (bytes[0] == MESH_MAGIC)
            {
                Mesh_HandleFrame0(bytes);
            }
            else if (bytes[0] == MESH_MAGIC_CONT)
            {
                Mesh_HandleContFrame(bytes);
            }
            Rfic_EnterMeshMode(0);   /* Clear the FIFO and re-arm for the next fragment */
        }

        if (meshDat.pendingRelay && meshDat.backoffTime == 0)
        {
            Mesh_TryRelay();         /* Task 7 */
        }
    }
    else if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
        meshDat.pendingRelay = 0;   /* Disarmed (including MESH being turned off): drop any pending relay */
        Mesh_RxAbort();             /* Any in-progress reassembly can't continue without RX */
        RxReset();                  /* Force RF_RxTask() through RX_READY -> Rfic_ConfigRxMode() to
                                        fully reprogram the RFIC back to FM mode; RF_RxTask() was
                                        skipped the whole time Mesh held the RFIC (see RF_RxTask()),
                                        so g_rfRxState is stale and must not just resume as-is. */
    }
}
```

- [ ] **Step 5: Verify it builds**

Run: `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"; make -j$(nproc)`
Expected: builds cleanly, no warnings about unused functions/variables (`Rfic_MeshLastStatus`/`s_meshLastStatus` in `DevFD6818.c` are still referenced nowhere in `AppMesh.c` after this task -- they were already unused as of Task 2/this task; Task 6 removes them along with the rest of the debug instrumentation).

- [ ] **Step 6: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "mesh: reassemble fragmented messages on RX, with a drop-on-timeout policy"
```

---

## Task 6: Remove mesh debug instrumentation (only after hardware verification)

**Do not start this task until the user has confirmed on real hardware that mesh
messages are being sent and received correctly with Tasks 1-5's changes.**
This is a manual, physical-radio verification step — nothing a subagent can do —
matching the design doc's testing section. If dispatching subagents for this
plan, hold this task back and ask the user to test on hardware first; do not
auto-proceed into it once Task 5 finishes.

**Files:**
- Modify: `src/App/AppMesh.c` (remove the four `uartSendChar('0'/'c'/'R'/'T')` DEBUG lines added in Task 5)
- Modify: `src/Driver/DevFD6818.c:1368-1391` (remove `s_meshLastStatus`/`Rfic_MeshLastStatus`)
- Modify: `src/Driver/DevFD6818.h:155` (remove the `Rfic_MeshLastStatus` declaration)

**Interfaces:**
- Consumes: nothing new.
- Produces: nothing new -- pure removal of temporary diagnostics added during this investigation and the fragmentation rework. No behavior change.

- [ ] **Step 1: Remove the DEBUG lines added in Task 5**

In `src/App/AppMesh.c`, remove these four lines (leaving the surrounding logic exactly as Task 5 left it):
- `uartSendChar('0');           /* DEBUG: frame 0 accepted, reassembly (re)started -- remove once\n                                     this design is confirmed working on hardware */` in `Mesh_HandleFrame0()`
- `uartSendChar('c');           /* DEBUG: continuation fragment accepted -- remove once this\n                                     design is confirmed working on hardware */` in `Mesh_HandleContFrame()`
- `uartSendChar('R');       /* DEBUG: all fragments present -- remove once confirmed working */` in `Mesh_HandleContFrame()`
- `uartSendChar('T');       /* DEBUG: reassembly timed out -- remove once confirmed working */` in `MeshTask()`

Also simplify the comment above `Rfic_ReadMeshData(raw);` in `MeshTask()` from:

```c
            Rfic_ReadMeshData(raw);   /* Return value (hardware "CRC" bit) is unreliable -- see
                                          MeshProto_ParseFrame0()/MeshProto_ParseCont(), the real
                                          integrity check */
```

to:

```c
            Rfic_ReadMeshData(raw);   /* Return value intentionally ignored -- the hardware "CRC"
                                          check bit is unreliable; MeshProto_ParseFrame0()/
                                          MeshProto_ParseCont() are the real integrity check */
```

- [ ] **Step 2: Remove the now-unused `Rfic_MeshLastStatus` diagnostic from the driver**

In `src/Driver/DevFD6818.c`, change:

```c
static U16 s_meshLastStatus;   /* DEBUG: raw reg 0x0B captured by the last Rfic_ReadMeshData() call */

U8 Rfic_ReadMeshData(U16 *pData)
{
    U8  i;
    U16 temp;

    for (i = 0; i < MESH_FRAME_WORDS_RF; i++)
    {
        pData[i] = Rfic_ReadWord(0x5F);
    }

    Rfic_WriteWord(0x02, 0x0000);
    temp = Rfic_ReadWord(0x0B);
    s_meshLastStatus = temp;      /* DEBUG: see Rfic_MeshLastStatus() */
    if (temp & 0x10)
    {
        return 1;
    }
    return 0;
}

U16 Rfic_MeshLastStatus(void)     /* DEBUG: raw reg 0x0B from the last Rfic_ReadMeshData() call */
{
    return s_meshLastStatus;
}
```

to:

```c
U8 Rfic_ReadMeshData(U16 *pData)
{
    U8  i;
    U16 temp;

    for (i = 0; i < MESH_FRAME_WORDS_RF; i++)
    {
        pData[i] = Rfic_ReadWord(0x5F);
    }

    Rfic_WriteWord(0x02, 0x0000);
    temp = Rfic_ReadWord(0x0B);
    if (temp & 0x10)
    {
        return 1;
    }
    return 0;
}
```

- [ ] **Step 3: Remove its header declaration**

In `src/Driver/DevFD6818.h`, remove the line:

```c
extern U16  Rfic_MeshLastStatus(void);   /* DEBUG: raw reg 0x0B from the last Rfic_ReadMeshData() call */
```

- [ ] **Step 4: Verify everything still builds and host tests still pass**

Run: `make test`
Expected: `all meshproto tests pass`, `test_dflogic` passes too.

Run: `export PATH="$HOME/toolchains/arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi/bin:$PATH"; make -j$(nproc)`
Expected: builds cleanly, no warnings.

- [ ] **Step 5: Commit**

```bash
git add src/App/AppMesh.c src/Driver/DevFD6818.c src/Driver/DevFD6818.h
git commit -m "mesh: remove debug instrumentation now that fragmentation is confirmed working"
```
