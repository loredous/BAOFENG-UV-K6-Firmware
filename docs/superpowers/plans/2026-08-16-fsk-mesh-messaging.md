# FSK Mesh Messaging Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Radio-to-radio text messaging over the FD6818's FSK modem with flood-mesh relaying, full on-radio UI, and four menu-configurable settings.

**Architecture:** A pure-C protocol module (`MeshProto.c`, host-testable), small variable-→fixed-frame additions to the FD6818 driver, a scheduler-driven mesh engine (`AppMesh.c`) polled from `App_10msTask()`, and a new `MODE_MESH` UI (`DisplayMesh.c`) entered via a side key. Config lives in `STR_RADIOINFORM` spare bytes.

**Tech Stack:** Baremetal C (gnu11), KD32F328 Cortex-M0, no RTOS/no test suite on target; host `gcc` unit tests for the pure protocol module only.

**Spec:** `docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md` — read it first; it explains the protocol, legal constraints, and every design decision this plan implements.

## Global Constraints

- `STR_RADIOINFORM` must remain exactly 64 bytes — only rename `remain0[6]`/`remain1`, never add/reorder fields.
- Both build systems must stay in sync: every new `.c` file goes into `Makefile` `OBJS` **and** is auto-globbed by PlatformIO; every new header goes into `src/Common/includes.h`.
- `-std=gnu11` everywhere; use `U8/U16/U32` aliases (exception: `MeshProto.h` is deliberately self-contained, see Task 1).
- `src/App/AppMenu.c`, `src/Gui/DisplayMain.c`, `src/Gui/DisplayMenu.c` are GB2312-encoded — **targeted edits only**, never rewrite/re-encode; read via `iconv -f GB18030 -t UTF-8` when needed.
- The five menu tables (enum, `MenuList[]`, `Menu_GetSubItemPara`, `Menu_SaveSelectItem`, `Menu_GetSubItemString`) are index-aligned and must be edited together; bump `MENU_MAX_CNT`.
- New software timers are decremented in `SysTickHandler()` (`src/Driver/Systick.c`), house convention.
- Build gate per task: `make` must succeed (if `arm-none-eabi-gcc` is missing, follow CLAUDE.md "Setting up a local toolchain" first — do not skip the gate). `pio run` needs no per-task change but Task 11 verifies it.
- On-air frame is a **fixed 64-byte modem payload** (zero-padded); the protocol-level `len` byte preserves the spec's variable-length text. Rationale: the FD6818 length register (0x5D) governs both TX and RX frame size, so a fixed size means one modem config for both directions.
- Verify on hardware where flagged; a bad `Rfic_*` write can transmit out of band. Never TX during bench tests without a dummy load/antenna and a legal frequency.

---

### Task 1: Protocol module (`MeshProto`) with host-run unit tests

**Files:**
- Create: `src/App/MeshProto.h`
- Create: `src/App/MeshProto.c`
- Create: `tests/host/test_meshproto.c`

**Interfaces:**
- Produces (used by Tasks 6/7/9):
  - `#define MESH_MAGIC 0xB6`, `MESH_TEXT_MAX 48`, `MESH_FRAME_BYTES 64`, `MESH_FRAME_WORDS 32`, `MESH_CS_LEN 6`
  - `typedef struct { unsigned char ttl, msgType; unsigned char origCs[6]; unsigned char msgId; unsigned char relayCs[6]; unsigned char len; unsigned char text[48]; } STR_MESH_FRAME;`
  - `void MeshProto_Build(unsigned char *out64, const STR_MESH_FRAME *f);`
  - `unsigned char MeshProto_Parse(const unsigned char *in64, STR_MESH_FRAME *f);` — returns 1 ok / 0 reject
  - `unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId);` — 1 = new, 0 = seen
  - `void MeshProto_DedupReset(void);`
  - `unsigned char MeshProto_CallsignValid(const unsigned char *cs);` — 1 if first char is A-Z/0-9
  - `void MeshProto_BytesToWords(const unsigned char *in64, unsigned short *out32);` and `void MeshProto_WordsToBytes(const unsigned short *in32, unsigned char *out64);` — word = `(byteN<<8)|byteN+1` (bench-verify order in Task 6)

`MeshProto.h/.c` deliberately use plain `unsigned char/short` and include **nothing** (not `includes.h`) so the same file compiles on host gcc and on target. This is the one sanctioned deviation from the U8 house style; firmware callers pass `U8*` — identical type.

- [ ] **Step 1: Write the failing host test**

`tests/host/test_meshproto.c`:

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
    STR_MESH_FRAME f = mk(3, "N0CALL", 7, "HELLO MESH");
    STR_MESH_FRAME g;

    /* round-trip */
    MeshProto_Build(buf, &f);
    assert(buf[0] == MESH_MAGIC);
    assert(buf[1] == ((3 << 4) | 0));
    assert(memcmp(&buf[2], "N0CALL", 6) == 0);
    assert(buf[8] == 7);
    assert(buf[15] == 10);
    assert(memcmp(&buf[16], "HELLO MESH", 10) == 0);
    assert(buf[16 + 10] == 0);                 /* zero padding */
    assert(MeshProto_Parse(buf, &g) == 1);
    assert(g.ttl == 3 && g.msgId == 7 && g.len == 10);
    assert(memcmp(g.text, "HELLO MESH", 10) == 0);

    /* rejects */
    buf[0] = 0x55;
    assert(MeshProto_Parse(buf, &g) == 0);     /* bad magic */
    MeshProto_Build(buf, &f);
    buf[15] = 49;
    assert(MeshProto_Parse(buf, &g) == 0);     /* len > 48 */
    MeshProto_Build(buf, &f);
    buf[1] = (3 << 4) | 1;
    assert(MeshProto_Parse(buf, &g) == 0);     /* reserved msgType */

    /* dedup: 16-entry ring keyed on (origCs, msgId) */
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

    /* callsign validity */
    assert(MeshProto_CallsignValid((unsigned char *)"N0CALL") == 1);
    assert(MeshProto_CallsignValid((unsigned char *)"      ") == 0);
    assert(MeshProto_CallsignValid((unsigned char *)"\xFF\xFF\xFF\xFF\xFF\xFF") == 0);

    /* word packing round-trip */
    { unsigned short w[MESH_FRAME_WORDS]; unsigned char b2[MESH_FRAME_BYTES];
      MeshProto_Build(buf, &f);
      MeshProto_BytesToWords(buf, w);
      assert(w[0] == (unsigned short)((MESH_MAGIC << 8) | buf[1]));
      MeshProto_WordsToBytes(w, b2);
      assert(memcmp(buf, b2, MESH_FRAME_BYTES) == 0); }

    printf("all meshproto tests pass\n");
    return 0;
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `gcc -std=gnu11 -Wall -o /tmp/claude-1000/-home-jbanker-code-BAOFENG-UV-K6-Firmware/35b217f9-ec33-4012-8780-eb200c5d4683/scratchpad/test_meshproto tests/host/test_meshproto.c src/App/MeshProto.c && /tmp/claude-1000/-home-jbanker-code-BAOFENG-UV-K6-Firmware/35b217f9-ec33-4012-8780-eb200c5d4683/scratchpad/test_meshproto`
Expected: FAIL — `MeshProto.h: No such file or directory`

- [ ] **Step 3: Implement `MeshProto.h` + `MeshProto.c`**

`src/App/MeshProto.h`:

```c
#ifndef __MESHPROTO_H
#define __MESHPROTO_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

#define MESH_MAGIC        0xB6
#define MESH_TEXT_MAX     48
#define MESH_FRAME_BYTES  64
#define MESH_FRAME_WORDS  32
#define MESH_CS_LEN       6
#define MESH_DEDUP_SIZE   16

typedef struct
{
    unsigned char ttl;              /* 0-15 on air; config caps at 7 */
    unsigned char msgType;          /* 0 = text; 1-15 reserved */
    unsigned char origCs[MESH_CS_LEN];
    unsigned char msgId;
    unsigned char relayCs[MESH_CS_LEN];
    unsigned char len;              /* 0-48 */
    unsigned char text[MESH_TEXT_MAX];
} STR_MESH_FRAME;

extern void          MeshProto_Build(unsigned char *out64, const STR_MESH_FRAME *f);
extern unsigned char MeshProto_Parse(const unsigned char *in64, STR_MESH_FRAME *f);
extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_DedupReset(void);
extern unsigned char MeshProto_CallsignValid(const unsigned char *cs);
extern void          MeshProto_BytesToWords(const unsigned char *in64, unsigned short *out32);
extern void          MeshProto_WordsToBytes(const unsigned short *in32, unsigned char *out64);

#endif
```

`src/App/MeshProto.c` (complete):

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

extern void MeshProto_Build(unsigned char *out64, const STR_MESH_FRAME *f)
{
    unsigned char i;
    out64[0] = MESH_MAGIC;
    out64[1] = (unsigned char)(((f->ttl & 0x0F) << 4) | (f->msgType & 0x0F));
    copy6(&out64[2], f->origCs);
    out64[8] = f->msgId;
    copy6(&out64[9], f->relayCs);
    out64[15] = f->len;
    for (i = 0; i < MESH_TEXT_MAX; i++)
        out64[16 + i] = (i < f->len) ? f->text[i] : 0;
}

extern unsigned char MeshProto_Parse(const unsigned char *in64, STR_MESH_FRAME *f)
{
    unsigned char i;
    if (in64[0] != MESH_MAGIC) return 0;
    if ((in64[1] & 0x0F) != 0) return 0;        /* only msgType 0 in v1 */
    if (in64[15] > MESH_TEXT_MAX) return 0;
    f->ttl = (unsigned char)(in64[1] >> 4);
    f->msgType = (unsigned char)(in64[1] & 0x0F);
    copy6(f->origCs, &in64[2]);
    f->msgId = in64[8];
    copy6(f->relayCs, &in64[9]);
    f->len = in64[15];
    for (i = 0; i < MESH_TEXT_MAX; i++) f->text[i] = in64[16 + i];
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

extern void MeshProto_BytesToWords(const unsigned char *in64, unsigned short *out32)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
        out32[i] = (unsigned short)(((unsigned short)in64[2 * i] << 8) | in64[2 * i + 1]);
}

extern void MeshProto_WordsToBytes(const unsigned short *in32, unsigned char *out64)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
    {
        out64[2 * i] = (unsigned char)(in32[i] >> 8);
        out64[2 * i + 1] = (unsigned char)(in32[i] & 0xFF);
    }
}
```

Note on the dedup eviction test: after 16 new entries the ring has wrapped and overwritten the oldest slots, so a key inserted 17 adds ago reads as new — that is the intended (and tested) behavior.

- [ ] **Step 4: Run host tests — expect PASS**

Same command as Step 2. Expected: `all meshproto tests pass`

- [ ] **Step 5: Wire into the firmware build**

- `Makefile`: after the `OBJS += src/App/AppStopWatch.o` line, add `OBJS += src/App/MeshProto.o`
- `src/Common/includes.h`: after `#include "AppTask.h"`, add `#include "MeshProto.h"`

- [ ] **Step 6: Target build gate**

Run: `make`
Expected: builds clean (warnings-equal-to-baseline), size report prints.

- [ ] **Step 7: Commit**

```bash
git add src/App/MeshProto.h src/App/MeshProto.c tests/host/test_meshproto.c Makefile src/Common/includes.h
git commit -m "Add mesh protocol module with host-run unit tests"
```

---

### Task 2: FD6818 driver — 64-byte mesh frame primitives

**Files:**
- Modify: `src/Driver/DevFD6818.c` (add three functions near the existing FSK block, after `Rfic_ReadFskData`, ~line 1266)
- Modify: `src/Driver/DevFD6818.h` (declarations)

**Interfaces:**
- Consumes: existing `Rfic_WriteWord/Rfic_ReadWord`, `REG_59` (0x0028), `FSK_BAUD`, `DelayMs`.
- Produces (used by Tasks 6/7):
  - `void Rfic_EnterMeshMode(U8 flagTx);` — configures FSK at 1200 bps for 64-byte frames, scrambler-safe; `flagTx` 0 arms RX, 1 preps TX
  - `U8 Rfic_MeshTransmit(U16 *pData);` — bursts `MESH_FRAME_WORDS` (32) words, blocking ~520 ms, returns 1
  - `U8 Rfic_ReadMeshData(U16 *pData);` — drains 32 words from FIFO, returns 1 if the chip's CRC-good bit is set

- [ ] **Step 1: Add the three functions to `DevFD6818.c`**

These clone the proven `Rfic_EnterFSKMode`/`Rfic_FskTransmit`/`Rfic_ReadFskData` pattern with the length register set for 64 bytes. House comment style for driver functions.

```c
#define MESH_FRAME_BYTES_RF   64
#define MESH_FRAME_WORDS_RF   32

/****************************************************************************
* 函 数 名: Rfic_EnterMeshMode
* 功能描述: 进入Mesh短信FSK模式(64字节定长帧) flagTx: 0=接收 1=发射
****************************************************************************/
void Rfic_EnterMeshMode(U8 flagTx)
{
    Rfic_WriteWord(0x58, 0x00C1);                 /* FSK 1200bps 模式 */
    Rfic_WriteWord(0x70, 0x00E0);                 /* Gain */
    Rfic_WriteWord(0x72, FSK_BAUD);               /* 1200bps */
    Rfic_WriteWord(0x5C, 0x5665);                 /* 同步字 */
    Rfic_WriteWord(0x5D, (MESH_FRAME_BYTES_RF - 1) << 8);

    Rfic_WriteWord(0x59, REG_59 | 0x4000);        /* 清FIFO */
    if (flagTx == 0)
    {
        Rfic_WriteWord(0x59, REG_59 | 0x1000);    /* 使能FSK接收 */
        Rfic_WriteWord(0x3F, 0x2000);
    }
}

/****************************************************************************
* 函 数 名: Rfic_MeshTransmit
* 功能描述: 发送一帧64字节Mesh数据, 阻塞约520ms
****************************************************************************/
U8 Rfic_MeshTransmit(U16 *pData)
{
    U8 i;

    Rfic_WriteWord(0x3F, 0x8000);
    Rfic_WriteWord(0x59, REG_59 | 0x8000);
    Rfic_WriteWord(0x59, REG_59);

    for (i = 0; i < MESH_FRAME_WORDS_RF; i++)
    {
        Rfic_WriteWord(0x5F, pData[i]);
    }
    Rfic_WriteWord(0x59, REG_59 | 0x0800);        /* fsk_tx_en */
    DelayMs(520);                                 /* 64B*8bit/1200bps=427ms + 前导/同步余量 */
    Rfic_WriteWord(0x59, REG_59);
    return 1;
}

/****************************************************************************
* 函 数 名: Rfic_ReadMeshData
* 功能描述: 读取一帧Mesh数据, 返回1表示硬件CRC校验通过
****************************************************************************/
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

Scaling note baked into the code: `Rfic_FskTransmit` uses `DelayMs(150)` for a 16-byte frame (~107 ms on air); 520 ms preserves the same ~40% margin at 64 bytes. If bench testing shows truncated frames, raise the delay before touching anything else.

- [ ] **Step 2: Declare in `DevFD6818.h`**

Next to the existing `Rfic_EnterFSKMode`/`Rfic_FskTransmit`/`Rfic_GetFskRxFlag`/`Rfic_ReadFskData` declarations add:

```c
extern void Rfic_EnterMeshMode(U8 flagTx);
extern U8   Rfic_MeshTransmit(U16 *pData);
extern U8   Rfic_ReadMeshData(U16 *pData);
```

(`Rfic_ExitFSKMode` and `Rfic_GetFskRxFlag` are reused as-is for mesh — verify they are already declared in the header; if not, declare them too.)

- [ ] **Step 3: Build gate**

Run: `make`
Expected: clean build.

- [ ] **Step 4: Commit**

```bash
git add src/Driver/DevFD6818.c src/Driver/DevFD6818.h
git commit -m "Add 64-byte mesh frame primitives to FD6818 driver"
```

---

### Task 3: Config storage — rename spare bytes, defaults, accessors

**Files:**
- Modify: `src/Common/PublType.h:373` (`remain0[6]` → `meshCallsign[6]`) and `src/Common/PublType.h:391` (`remain1` → `meshCfg`)
- Modify: `src/Driver/RadioDataReset.c` (defaults in the same function that resets the rest of `g_radioInform` — locate `ResetRadioFunData()`)

**Interfaces:**
- Produces (used everywhere after):
  - `g_radioInform.meshCallsign[6]` — 6 chars, space-padded; "unset" = first byte not in [A-Z0-9] (handles legacy 0x00/0xFF saved configs without migration)
  - `g_radioInform.meshCfg` — b0 enable · b2:b1 VFO select (0 Active, 1 A, 2 B) · b5:b3 initial TTL · b7:b6 spare
  - Macros (defined in `AppMesh.h`, Task 5, listed here for reference): `MESH_ENABLED()`, `MESH_VFOSEL()`, `MESH_TTL()`

- [ ] **Step 1: Rename the fields in `PublType.h`**

```c
    U8   meshCallsign[6]; //Mesh呼号 6字符空格补齐 (原remain0)
```
and
```c
    U8   meshCfg;         //Mesh配置 b0:开关 b2:b1:VFO选择 b5:b3:TTL (原remain1)
```

`grep -rn "remain0\b\|remain1\b" src` afterwards — the only remaining hits must be the *other* struct's `remain0[2]` at `PublType.h:220`. If any code referenced the renamed fields, stop: that's a spec violation to investigate, not silently fix.

- [ ] **Step 2: Defaults in `RadioDataReset.c`**

Inside `ResetRadioFunData()` (same function that already does `memset(powerOnMsg,0xFF,16)` at line ~237), add:

```c
    memset(g_radioInform.meshCallsign, ' ', 6);
    g_radioInform.meshCfg = (3 << 3);   /* mesh off, VFO Active, TTL 3 */
```

- [ ] **Step 3: Build gate + size check**

Run: `make`
Expected: clean; confirm in the size report that `.data`/`.bss` are unchanged from the previous commit (this task adds zero bytes of state).

- [ ] **Step 4: Commit**

```bash
git add src/Common/PublType.h src/Driver/RadioDataReset.c
git commit -m "Claim STR_RADIOINFORM spare bytes for mesh config"
```

---

### Task 4: Menu items (MESH / MESH TTL / MESH VFO / MESH CS)

**Files:**
- Modify: `src/Gui/DisplayMenu.h` — enum + `MENU_MAX_CNT`
- Modify: `src/Gui/DisplayMenu.c` (GB2312!) — `MenuList[]` rows + `Menu_GetSubItemString()` cases
- Modify: `src/App/AppMenu.c` (GB2312!) — `Menu_GetSubItemPara()` + `Menu_SaveSelectItem()` cases

**Interfaces:**
- Consumes: Task 3 fields; existing `MENU_ONE_SELECT`/`MENU_ONE_CHAR` input modes, `g_inputbuf`, `g_menuInfo`.
- Produces: menu indices `S_MESH`, `S_MESHTTL`, `S_MESHVFO`, `S_MESHCS` (inserted **before `S_INFO`** so the VERSION item keeps its position as the final entry).

**Encoding discipline:** both `.c` files are GB2312. Make each edit with a narrowly-anchored `Edit` on ASCII-only anchor text (enum names, code lines). Chinese label strings for the new rows are written as ASCII in the `nameCn` slot ("MESH" etc.) — do NOT attempt to author new GB2312 Chinese text.

- [ ] **Step 1: Enum + count in `DisplayMenu.h`**

Change `#define MENU_MAX_CNT 56` → `60`. In the enum, immediately before `S_INFO`, insert:

```c
    S_MESH,
    S_MESHTTL,
    S_MESHVFO,
    S_MESHCS,
```

- [ ] **Step 2: `MenuList[]` rows in `DisplayMenu.c`**

The array is index-aligned with the enum; insert four rows immediately before the final (INFO/VERSION) row:

```c
    {vo_Null,   "MESH","MESH"},
    {vo_Null,   "MESH TTL","MESH TTL"},
    {vo_Null,   "MESH VFO","MESH VFO"},
    {vo_Null,   "MESH CALLSIGN","MESH CALLSIGN"},
```

- [ ] **Step 3: `Menu_GetSubItemPara()` cases in `AppMenu.c`**

Follow the `S_SK1` (line ~279) and `S_PONMSG` (line ~227) patterns exactly:

```c
        case S_MESH:
            g_menuInfo.subMaxItem = 2;
            g_menuInfo.selectedItem = g_radioInform.meshCfg & 0x01;
            break;
        case S_MESHTTL:
            g_menuInfo.subMaxItem = 8;
            g_menuInfo.selectedItem = (g_radioInform.meshCfg >> 3) & 0x07;
            break;
        case S_MESHVFO:
            g_menuInfo.subMaxItem = 3;
            g_menuInfo.selectedItem = (g_radioInform.meshCfg >> 1) & 0x03;
            break;
        case S_MESHCS:
            g_menuInfo.inputMode = MENU_ONE_CHAR;
            g_inputbuf.maxLen = 6;
            g_inputbuf.isFirstInput = 0xaa;
            if (MeshProto_CallsignValid(g_radioInform.meshCallsign))
            {
                U8 n;
                for (n = 0; n < 6 && g_radioInform.meshCallsign[n] != ' '; n++)
                {
                    g_inputbuf.buf[n] = g_radioInform.meshCallsign[n];
                }
                g_inputbuf.len = n;
            }
            break;
```

- [ ] **Step 4: `Menu_SaveSelectItem()` cases in `AppMenu.c`**

Near the `S_SK1` save case (line ~1324) and `S_PONMSG` save case (line ~1284):

```c
        case S_MESH:
            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0x01) | (g_menuInfo.selectedItem & 0x01);
            break;
        case S_MESHTTL:
            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0x38) | ((g_menuInfo.selectedItem & 0x07) << 3);
            break;
        case S_MESHVFO:
            g_radioInform.meshCfg = (g_radioInform.meshCfg & ~0x06) | ((g_menuInfo.selectedItem & 0x03) << 1);
            break;
        case S_MESHCS:
        {
            U8 n, c;
            memset(g_radioInform.meshCallsign, ' ', 6);
            for (n = 0; n < g_inputbuf.len && n < 6; n++)
            {
                c = g_inputbuf.buf[n];
                if (c >= 'a' && c <= 'z') c -= 32;           /* force uppercase */
                if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
                {
                    g_radioInform.meshCallsign[n] = c;
                }
            }
            break;
        }
```

Persistence needs no new code — `Menu_ExitMode()` already saves the whole `g_radioInform` block.

- [ ] **Step 5: `Menu_GetSubItemString()` cases in `DisplayMenu.c`**

Follow the `S_SK1` display pattern (line ~702). Value strings:

```c
            case S_MESH:
                sprintf(disBuf, "%s", (g_menuInfo.selectedItem == 0) ? "OFF" : "ON");
                break;
            case S_MESHTTL:
                sprintf(disBuf, "%d", g_menuInfo.selectedItem);
                break;
            case S_MESHVFO:
            {
                const char *vfoStr[3] = {"ACTIVE", "A", "B"};
                sprintf(disBuf, "%s", vfoStr[g_menuInfo.selectedItem]);
                break;
            }
```

(`S_MESHCS` renders through the existing `MENU_ONE_CHAR` text-input display path automatically, same as `S_PONMSG` — verify while testing, and mirror whatever extra display case `S_PONMSG` has if one exists.)

- [ ] **Step 6: Build gate**

Run: `make`
Expected: clean. Also run `iconv -f GB18030 -t UTF-8 src/App/AppMenu.c > /dev/null && iconv -f GB18030 -t UTF-8 src/Gui/DisplayMenu.c > /dev/null` — both must still decode (proves the encoding wasn't mangled).

- [ ] **Step 7: Commit**

```bash
git add src/Gui/DisplayMenu.h src/Gui/DisplayMenu.c src/App/AppMenu.c
git commit -m "Add mesh config menu items"
```

**Hardware checkpoint (whenever a radio is next flashed):** all four items appear before VERSION, values cycle and persist across power cycle, callsign entry uppercases and drops punctuation.

---

### Task 5: Mode scaffolding — MODE_MESH, side-key entry, module skeletons

**Files:**
- Create: `src/App/AppMesh.h`, `src/App/AppMesh.c`
- Create: `src/Gui/DisplayMesh.h`, `src/Gui/DisplayMesh.c`
- Modify: `src/App/AppTask.h` (enum), `src/App/AppTask.c` (dispatch + 10 ms hook)
- Modify: `src/Driver/keyboard.h` (KEYID_MESH), `src/App/AppMain.c` (side-key table + guards)
- Modify: `src/App/AppMenu.c` (side-key submenu `subMaxItem` 7→8, three cases)
- Modify: `src/Common/includes.h`, `Makefile`

**Interfaces:**
- Consumes: Tasks 1-4.
- Produces (used by Tasks 6-10):
  - `MODE_MESH` in `WORKMODE_Type`; `KEYID_MESH` in the key enum
  - `extern STR_MESH meshDat;` and `extern STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];` (types below)
  - `void Mesh_EnterMode(void);` `void Mesh_ExitMode(void);` `void KeyProcess_Mesh(U8 keyEvent);` `void MeshTask(void);`
  - Config macros `MESH_ENABLED()` / `MESH_VFOSEL()` / `MESH_TTL()`
  - Display stubs: `void DisplayMeshInbox(void);` `void DisplayMeshRead(void);` `void DisplayMeshCompose(void);` `void DisplayMeshPopup(void);`

- [ ] **Step 1: `AppMesh.h`**

```c
#ifndef __APPMESH_H
#define __APPMESH_H

#define MESH_INBOX_SIZE   10

#define MESH_ENABLED()    (g_radioInform.meshCfg & 0x01)
#define MESH_VFOSEL()     ((g_radioInform.meshCfg >> 1) & 0x03)
#define MESH_TTL()        ((g_radioInform.meshCfg >> 3) & 0x07)

enum { MESH_IDLE = 0, MESH_ARMED };
enum { MESHUI_INBOX = 0, MESHUI_READ, MESHUI_COMPOSE };

typedef struct
{
    U8  origCs[6];
    U8  relayCs[6];
    U8  len;
    U8  unread;
    U8  text[48];
} STR_MESH_MSG;

typedef struct
{
    U8  state;          /* MESH_IDLE / MESH_ARMED */
    U8  uiScreen;       /* MESHUI_* , valid in MODE_MESH */
    U8  cursor;         /* inbox selection index */
    U8  unreadCnt;
    U8  inboxCnt;
    U8  msgIdCtr;
    U8  pendingRelay;
    STR_MESH_FRAME relayFrame;
    U16 backoffTime;    /* ms, decremented in SysTickHandler */
    U16 popupTime;      /* ms, decremented in SysTickHandler */
    U8  composeLen;
    U8  composeBuf[48];
    U8  composeLastKey;
    U8  composeTapIdx;
    U16 composeTapTime; /* ms, decremented in SysTickHandler */
} STR_MESH;

extern STR_MESH meshDat;
extern STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];

extern void Mesh_EnterMode(void);
extern void Mesh_ExitMode(void);
extern void KeyProcess_Mesh(U8 keyEvent);
extern void MeshTask(void);
extern U8   Mesh_SendText(const U8 *text, U8 len);   /* Task 7 fills in */

#endif
```

- [ ] **Step 2: `AppMesh.c` skeleton**

```c
#include "includes.h"

STR_MESH meshDat;
STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];

extern void Mesh_EnterMode(void)
{
    if (!MESH_ENABLED())
    {
        BeepOut(BEEP_ERROR);
        return;
    }
    DualStandbyWorkOFF();
    g_sysRunPara.sysRunMode = MODE_MESH;
    meshDat.uiScreen = MESHUI_INBOX;
    meshDat.cursor = 0;
    meshDat.unreadCnt = 0;
    DisplayMeshInbox();
}

extern void Mesh_ExitMode(void)
{
    g_sysRunPara.sysRunMode = MODE_MAIN;
    DisplayHomePage();
}

extern void KeyProcess_Mesh(U8 keyEvent)
{
    /* Tasks 8/9 flesh this out */
    if (keyEvent == KEYID_EXIT)
    {
        Mesh_ExitMode();
    }
}

extern void MeshTask(void)
{
    /* Task 6 fleshes this out */
}
```

- [ ] **Step 3: `DisplayMesh.h` / `DisplayMesh.c` stubs**

```c
#ifndef __DISPLAYMESH_H
#define __DISPLAYMESH_H
extern void DisplayMeshInbox(void);
extern void DisplayMeshRead(void);
extern void DisplayMeshCompose(void);
extern void DisplayMeshPopup(void);
#endif
```

```c
#include "includes.h"

extern void DisplayMeshInbox(void)
{
    LCD_ClearWorkArea();
    LCD_DisplayText(17, 34, (U8 *)"MESH", FONTSIZE_16x16, LCD_DIS_NORMAL);
    LCD_UpdateWorkAre();
}

extern void DisplayMeshRead(void)    { }
extern void DisplayMeshCompose(void) { }
extern void DisplayMeshPopup(void)   { }
```

- [ ] **Step 4: Mode + dispatch + task hook**

- `src/App/AppTask.h`: add `MODE_MESH,` after `MODE_DTMF,` in `WORKMODE_Type`.
- `src/App/AppTask.c` in `AppRunTask()`: after the `case MODE_DTMF:` block add

```c
                   case MODE_MESH:
                       KeyProcess_Mesh(keyEvent);
                       break;
```

- `src/App/AppTask.c` in `App_10msTask()`: after `CatControlTask();` add `MeshTask();`

- [ ] **Step 5: Side-key plumbing**

- `src/Driver/keyboard.h`: extend the enum line `KEYID_LIGHT, KEYID_VOX,KEYID_FM,KEYID_SOS,` → append `KEYID_MESH,` after `KEYID_SOS`.
- `src/App/AppMain.c:3`: `sideKeyEvent[]` gains a 8th entry: `{KEYID_NONE,KEYID_LIGHT,KEYID_PWRSW,KEYID_SCAN,KEYID_VOX,KEYID_SOS,KEYID_FM,KEYID_MESH}`.
- `src/App/AppMain.c` lines ~13/23/33: change all three `> 6` guards to `> 7`.
- `SideKey_Process()` (`AppMain.c:50`): add

```c
        case KEYID_MESH:
             Mesh_EnterMode();
             break;
```

- `src/App/AppMenu.c` (`Menu_GetSubItemPara`, ~line 279): the three side-key cases `S_SK1`/`S_SKL1`/`S_SK2` change `subMaxItem = 7;` → `subMaxItem = 8;`.
- `src/Gui/DisplayMenu.c`: find the side-key value-name table used by the `S_SK1/S_SKL1/S_SK2` display case (~line 702) and append a `"MESH"` entry in the same position in both the EN and CN arrays (write ASCII "MESH" for both).

- [ ] **Step 6: Systick timers**

In `src/Driver/Systick.c`, in the 1 ms section alongside the existing patterns (e.g. `g_inputbuf.time--`), add:

```c
            if (meshDat.backoffTime != 0)
            {
                meshDat.backoffTime--;
            }
            if (meshDat.popupTime != 0)
            {
                meshDat.popupTime--;
            }
            if (meshDat.composeTapTime != 0)
            {
                meshDat.composeTapTime--;
            }
```

- [ ] **Step 7: Build wiring**

- `src/Common/includes.h`: add `#include "AppMesh.h"` (after the `MeshProto.h` include from Task 1) and `#include "DisplayMesh.h"` (with the other Display headers). Note `AppMesh.h` references `STR_MESH_FRAME`, so `MeshProto.h` must come first.
- `Makefile`: `OBJS += src/App/AppMesh.o` and `OBJS += src/Gui/DisplayMesh.o` next to their siblings.

- [ ] **Step 8: Build gate**

Run: `make`
Expected: clean build; `.bss` grows by roughly `sizeof(STR_MESH)` + 10×62 B ≈ 750 B — confirm against the size report and that total RAM is still comfortably inside 21856 B.

- [ ] **Step 9: Commit**

```bash
git add src/App/AppMesh.h src/App/AppMesh.c src/Gui/DisplayMesh.h src/Gui/DisplayMesh.c \
        src/App/AppTask.h src/App/AppTask.c src/Driver/keyboard.h src/App/AppMain.c \
        src/App/AppMenu.c src/Gui/DisplayMenu.c src/Driver/Systick.c src/Common/includes.h Makefile
git commit -m "Add MODE_MESH scaffolding, side-key entry, and mesh timers"
```

**Hardware checkpoint:** side key mapped to MESH (menu value 7) opens the MESH placeholder screen when mesh is ON, error-beeps when OFF; EXIT returns home.

---

### Task 6: Mesh engine — RX arming, receive path, inbox store

**Files:**
- Modify: `src/App/AppMesh.c` (flesh out `MeshTask()` + add internals)

**Interfaces:**
- Consumes: `Rfic_EnterMeshMode/Rfic_GetFskRxFlag/Rfic_ReadMeshData/Rfic_ExitFSKMode` (Task 2), `MeshProto_*` (Task 1), `g_rfState`, `g_sysRunPara.sysRunMode`, `g_CurrentVfo`, `g_ChannelVfoInfo`.
- Produces: `Mesh_StoreInbox()` (used by popup/UI tasks); populated `meshInbox[]` newest-first; `meshDat.pendingRelay/relayFrame` for Task 7.

- [ ] **Step 1: Implement the arming logic and RX path**

Replace the `MeshTask()` stub and add statics above it:

```c
/* chVfoInfo索引: 依据PublType.h switchAB注释 0:B段 1:A段 —— 上机核对! */
static U8 MeshSideIndex(U8 vfoSel)
{
    return (vfoSel == 1) ? 1 : 0;   /* 1=A -> index1, 2=B -> index0 */
}

static U8 MeshRxAllowed(void)
{
    U8 sel;

    if (!MESH_ENABLED())
    {
        return 0;
    }
    if (g_sysRunPara.sysRunMode != MODE_MAIN && g_sysRunPara.sysRunMode != MODE_MESH)
    {
        return 0;
    }
    if (g_rfState != RF_RX)
    {
        return 0;
    }
    sel = MESH_VFOSEL();
    if (sel != 0 && g_CurrentVfo != &g_ChannelVfoInfo.chVfoInfo[MeshSideIndex(sel)])
    {
        return 0;
    }
    return 1;
}

static void Mesh_StoreInbox(const STR_MESH_FRAME *f)
{
    U8 i;

    /* newest first: shift down, drop the oldest */
    for (i = MESH_INBOX_SIZE - 1; i > 0; i--)
    {
        meshInbox[i] = meshInbox[i - 1];
    }
    memcpy(meshInbox[0].origCs, f->origCs, 6);
    memcpy(meshInbox[0].relayCs, f->relayCs, 6);
    meshInbox[0].len = f->len;
    memcpy(meshInbox[0].text, f->text, f->len);
    meshInbox[0].unread = 1;
    if (meshDat.inboxCnt < MESH_INBOX_SIZE)
    {
        meshDat.inboxCnt++;
    }
    if (meshDat.unreadCnt < 99)
    {
        meshDat.unreadCnt++;
    }
}

static void Mesh_HandleRxFrame(U8 *raw)
{
    STR_MESH_FRAME f;

    if (!MeshProto_Parse(raw, &f))
    {
        return;
    }
    if (!MeshProto_DedupCheckAdd(f.origCs, f.msgId))
    {
        return;
    }

    Mesh_StoreInbox(&f);
    BeepOut(BEEP_FASTSW);
    Mesh_NotifyUi();                 /* Task 10: popup / badge / list refresh */

    /* 中继: TTL>0 且本机呼号有效 */
    if (f.ttl > 0 && MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        f.ttl--;
        memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
        meshDat.relayFrame = f;
        meshDat.pendingRelay = 1;
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);  /* 随机退避 */
    }
}

extern void MeshTask(void)
{
    U16 raw[MESH_FRAME_WORDS];
    U8  bytes[MESH_FRAME_BYTES];

    if (MeshRxAllowed())
    {
        if (meshDat.state != MESH_ARMED)
        {
            Rfic_EnterMeshMode(0);
            meshDat.state = MESH_ARMED;
        }

        if (Rfic_GetFskRxFlag())
        {
            if (Rfic_ReadMeshData(raw))
            {
                MeshProto_WordsToBytes(raw, bytes);
                Mesh_HandleRxFrame(bytes);
            }
            Rfic_EnterMeshMode(0);   /* 清FIFO重新武装 */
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
    }
}
```

For this task, add temporary one-line stubs so it links (Task 7/10 replace them):

```c
static void Mesh_TryRelay(void) { meshDat.pendingRelay = 0; }
static void Mesh_NotifyUi(void) { }
```

`SysTick->VAL` is the free-running 24-bit systick counter — cheap entropy for backoff; it's declared via the CMSIS headers `includes.h` already pulls in.

- [ ] **Step 2: Build gate**

Run: `make`
Expected: clean.

- [ ] **Step 3: Commit**

```bash
git add src/App/AppMesh.c
git commit -m "Implement mesh RX arming, receive, dedup, and inbox store"
```

**Hardware checkpoint (needs 2 radios; first real over-the-air test):**
1. Radio A runs Task 7's send path (or temporarily call `Rfic_EnterMeshMode(1)` + `Rfic_MeshTransmit` with a `MeshProto_Build` frame from a debug hook). Radio B armed on the same frequency: frame arrives, beeps, inbox count increments.
2. **Word/byte order check:** if the received callsign shows byte-swapped, swap the packing order inside `MeshProto_BytesToWords`/`WordsToBytes` (one-line change, host tests updated to match).
3. **Voice regression (spec flag):** with mesh armed, verify normal FM voice RX + squelch still work on B. If broken, fall back per spec: arm FSK only while squelch is closed (gate `MeshRxAllowed()` on `!Rfic_GetSQLinkState()` and re-arm on close).
4. **A/B index check:** set MESH VFO to A and to B and confirm arming follows the labeled side on the display (validates `MeshSideIndex` against the `switchAB` comment).

---

### Task 7: Mesh TX path — originate, relay, channel-clear, power save

**Files:**
- Modify: `src/App/AppMesh.c` (replace `Mesh_TryRelay` stub; add `Mesh_TxFrame`, `Mesh_SendText`)
- Modify: the power-save entry decision — locate with `grep -n "powerSave" src/App/Battery.c` and gate it

**Interfaces:**
- Consumes: `Radio_EnterTxMode()` (`src/Core/RadioTask.h:10`), `RxReset()`, `Rfic_SetPA`, `Rfic_RxTxOnOffSetup(RFIC_IDLE)`, `RF_PowerSet`, `Rfic_GetSQLinkState()`, `Rfic_SetScramble`, `DelayMs`, Task 2 primitives.
- Produces: `U8 Mesh_SendText(const U8 *text, U8 len);` — returns 1 sent / 0 refused (busy or no callsign); used by the composer (Task 9).

- [ ] **Step 1: Implement the shared TX path**

The keying/teardown sequence mirrors the alarm feature (`src/App/AppAlarm.c:115-135`), the only other code that transmits without PTT. Replace the `Mesh_TryRelay` stub with:

```c
static U8 MeshChannelBusy(void)
{
    /* 静噪级别0时GetSQLinkState恒为TRUE, 此时跳过忙检测 */
    if (g_radioInform.sqlLevel == 0)
    {
        return 0;
    }
    return Rfic_GetSQLinkState() ? 1 : 0;
}

static U8 Mesh_TxFrame(const STR_MESH_FRAME *f)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];

    if (MeshChannelBusy())
    {
        return 0;
    }

    MeshProto_Build(bytes, f);
    MeshProto_BytesToWords(bytes, words);

    if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
    }

    DualStandbyWorkOFF();
    Radio_EnterTxMode();                          /* 含发射频率合法性检查 */
    if (g_rfState != RF_TX)
    {
        RxReset();
        return 0;                                 /* 发射被禁止(频段/txForbid) */
    }
    Rfic_SetScramble(0, g_CurrentVfo->tx->frequency);   /* 法规: 禁用扰频 */
    DelayMs(60);                                  /* 发射链路建立 */

    Rfic_EnterMeshMode(1);
    Rfic_MeshTransmit(words);
    Rfic_ExitFSKMode();

    /* 参照AppAlarm.c的发射拆除顺序 */
    Rfic_SetPA(0);
    Rfic_RxTxOnOffSetup(RFIC_IDLE);
    RF_PowerSet(g_ChannelVfoInfo.BandFlag, PWR_OFF);
    g_rfTxState = TX_STOP;
    RxReset();
    return 1;
}

static void Mesh_TryRelay(void)
{
    if (Mesh_TxFrame(&meshDat.relayFrame))
    {
        meshDat.pendingRelay = 0;
    }
    else
    {
        /* 信道忙: 重新退避 */
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);
    }
}

extern U8 Mesh_SendText(const U8 *text, U8 len)
{
    STR_MESH_FRAME f;

    if (!MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        return 0;                                 /* 呼号未设置 */
    }
    memset(&f, 0, sizeof(f));
    f.ttl = MESH_TTL();
    f.msgType = 0;
    memcpy(f.origCs, g_radioInform.meshCallsign, 6);
    memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
    f.msgId = ++meshDat.msgIdCtr;
    f.len = (len > MESH_TEXT_MAX) ? MESH_TEXT_MAX : len;
    memcpy(f.text, text, f.len);
    MeshProto_DedupCheckAdd(f.origCs, f.msgId);   /* 勿中继自己的回声 */
    return Mesh_TxFrame(&f);
}
```

Note `Radio_EnterTxMode()` internally runs the TX-legality gates (`CheckFreqInTxFreqRange`, `txForbid`); the `g_rfState != RF_TX` check afterwards is how we detect refusal. Verify during implementation that `Radio_EnterTxMode()` sets `g_rfState = RF_TX` synchronously (read `src/Core/RadioTask.c:139` onward); if the state advances in `RF_TxTask()` instead, key via `Radio_EnterTxMode()` + one `RF_Task()` poll loop with a 100 ms timeout, then proceed identically. Also confirm `TX_STOP` is the correct teardown enum spelling at `RadioTask.c:224`.

- [ ] **Step 2: Suppress power save while mesh is enabled**

`grep -n "powerSave" src/App/Battery.c` — in the function that decides to enter power save (the one that arms/uses `powerSave.time`), add at the top:

```c
    if (MESH_ENABLED())
    {
        return;   /* Mesh需要持续接收, 禁用省电轮休 */
    }
```

- [ ] **Step 3: Build gate**

Run: `make`
Expected: clean.

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.c src/App/Battery.c
git commit -m "Implement mesh TX path with channel-clear, relay backoff, power-save suppression"
```

**Hardware checkpoint (2 radios, then 3):**
1. A sends (via Task 9 composer, or a temporary debug hook calling `Mesh_SendText((U8*)"TEST",4)` from a key handler) → B receives. Both directions.
2. Busy channel: hold an open carrier on frequency; sender must refuse (relay: silently re-backoff; composer shows BUSY in Task 9).
3. Three-radio relay: A (TTL≥1) → B relays → C receives showing "via B-callsign"; A does **not** re-relay its own echo (dedup). No relay storm between B and a fourth radio.
4. TX-forbidden band: tune somewhere `CheckFreqInTxFreqRange` blocks; send must refuse cleanly and return to RX.

---

### Task 8: Inbox + read view UI

**Files:**
- Modify: `src/Gui/DisplayMesh.c` (implement `DisplayMeshInbox`, `DisplayMeshRead`)
- Modify: `src/App/AppMesh.c` (`KeyProcess_Mesh` navigation)

**Interfaces:**
- Consumes: `meshInbox[]`, `meshDat.cursor/inboxCnt/uiScreen`, `LCD_DisplayText(y,x,str,FONTSIZE_12x12,LCD_DIS_NORMAL)`, `LCD_ClearWorkArea()`, `LCD_UpdateWorkAre()`, `disBuf`.
- Produces: working inbox/read navigation; `meshDat.unreadCnt` cleared appropriately.

- [ ] **Step 1: Implement the two screens**

Work area rows: the state bar owns page 0; use y = 17/30/43 as three 12px text rows like `DisplayWeather.c`/`DisplayScanQT.c` do.

```c
extern void DisplayMeshInbox(void)
{
    U8 row, idx, y;
    char line[24];

    LCD_ClearWorkArea();
    if (meshDat.inboxCnt == 0)
    {
        LCD_DisplayText(30, 25, (U8 *)"NO MESSAGES", FONTSIZE_12x12, LCD_DIS_NORMAL);
        LCD_UpdateWorkAre();
        return;
    }

    /* 3行窗口, 光标行反显 */
    for (row = 0; row < 3; row++)
    {
        idx = (meshDat.cursor / 3) * 3 + row;
        if (idx >= meshDat.inboxCnt)
        {
            break;
        }
        y = 17 + row * 13;
        sprintf(line, "%c%.6s %.10s",
                meshInbox[idx].unread ? '*' : ' ',
                meshInbox[idx].origCs,
                meshInbox[idx].text);
        line[meshInbox[idx].len + 8 < 18 ? meshInbox[idx].len + 8 : 18] = 0;
        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12,
                        (idx == meshDat.cursor) ? LCD_DIS_REVERSE : LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}

extern void DisplayMeshRead(void)
{
    STR_MESH_MSG *m = &meshInbox[meshDat.cursor];
    char line[24];
    U8 i, y;

    LCD_ClearWorkArea();
    if (memcmp(m->origCs, m->relayCs, 6) == 0)
    {
        sprintf(line, "%.6s:", m->origCs);
    }
    else
    {
        sprintf(line, "%.6s via %.6s", m->origCs, m->relayCs);
    }
    LCD_DisplayText(17, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);

    /* 正文按20字符宽换行, 最多两行余下截断 */
    for (i = 0; i < 2 && i * 20 < m->len; i++)
    {
        U8 n = (U8)((m->len - i * 20) > 20 ? 20 : (m->len - i * 20));
        memcpy(line, &m->text[i * 20], n);
        line[n] = 0;
        y = 30 + i * 13;
        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}
```

Check the actual invert-flag name with `grep -n "LCD_DIS_" src/Gui/LcdFillDot.h src/Common/*.h` — the normal flag is `LCD_DIS_NORMAL`; use whatever the existing reverse/invert counterpart is called (menu selection rendering in `DisplayMenu.c` uses it). If ASCII glyph width in `FONTSIZE_12x12` is 6 px (half-width), 20 chars/line fits 128 px with margins; adjust the per-line count once, on hardware, if it's 12 px.

- [ ] **Step 2: Navigation in `KeyProcess_Mesh`**

Replace the Task 5 stub body:

```c
extern void KeyProcess_Mesh(U8 keyEvent)
{
    if (meshDat.uiScreen == MESHUI_COMPOSE)
    {
        KeyProcess_MeshCompose(keyEvent);   /* Task 9 */
        return;
    }

    switch (keyEvent)
    {
        case KEYID_UP:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor > 0)
            {
                meshDat.cursor--;
                DisplayMeshInbox();
            }
            break;
        case KEYID_DOWN:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor + 1 < meshDat.inboxCnt)
            {
                meshDat.cursor++;
                DisplayMeshInbox();
            }
            break;
        case KEYID_MENU:
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                if (meshDat.inboxCnt != 0)
                {
                    if (meshInbox[meshDat.cursor].unread)
                    {
                        meshInbox[meshDat.cursor].unread = 0;
                        if (meshDat.unreadCnt) meshDat.unreadCnt--;
                    }
                    meshDat.uiScreen = MESHUI_READ;
                    DisplayMeshRead();
                }
            }
            break;
        case KEYID_STAR:                     /* * = 新建消息 */
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                Mesh_ComposeStart();         /* Task 9 */
            }
            break;
        case KEYID_EXIT:
            if (meshDat.uiScreen == MESHUI_READ)
            {
                meshDat.uiScreen = MESHUI_INBOX;
                DisplayMeshInbox();
            }
            else
            {
                Mesh_ExitMode();
            }
            break;
        default:
            break;
    }
}
```

Add matching one-line stubs `extern void KeyProcess_MeshCompose(U8 keyEvent) { (void)keyEvent; }` and `extern void Mesh_ComposeStart(void) { }` (Task 9 replaces), and declare both plus the display functions in `AppMesh.h`/`DisplayMesh.h`.

- [ ] **Step 3: Build gate**

Run: `make`
Expected: clean.

- [ ] **Step 4: Commit**

```bash
git add src/Gui/DisplayMesh.c src/App/AppMesh.c src/App/AppMesh.h src/Gui/DisplayMesh.h
git commit -m "Implement mesh inbox and read view UI"
```

**Hardware checkpoint:** receive a few messages → inbox lists newest first with `*` markers; open clears unread; via-line shows only on relayed messages; scrolling paginates past 3 entries; EXIT walks read→inbox→home.

---

### Task 9: Multi-tap composer + send

**Files:**
- Modify: `src/App/AppMesh.c` (`Mesh_ComposeStart`, `KeyProcess_MeshCompose`, tap tables)
- Modify: `src/Gui/DisplayMesh.c` (`DisplayMeshCompose`, result flash)

**Interfaces:**
- Consumes: `Mesh_SendText` (Task 7), `meshDat.compose*` fields (Task 5), `meshDat.composeTapTime` Systick timer.
- Produces: complete compose/send flow.

- [ ] **Step 1: Multi-tap engine in `AppMesh.c`**

```c
/* 键序: 与手机九宫格一致; 0=空格, *提供标点 */
static const char * const tapTable[10] =
{
    " 0", "1", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9"
};
static const char tapPunct[] = ".,?!/-+";

#define COMPOSE_TAP_MS  800

extern void Mesh_ComposeStart(void)
{
    if (!MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        DisplayMeshResult("SET CALLSIGN");
        BeepOut(BEEP_ERROR);
        return;
    }
    meshDat.uiScreen = MESHUI_COMPOSE;
    meshDat.composeLen = 0;
    meshDat.composeLastKey = 0xFF;
    meshDat.composeTapIdx = 0;
    meshDat.composeTapTime = 0;
    DisplayMeshCompose();
}

static void ComposeCommitPending(void)
{
    meshDat.composeLastKey = 0xFF;
    meshDat.composeTapTime = 0;
}

static void ComposeTap(U8 key, const char *set)
{
    U8 setLen = (U8)strlen(set);

    if (meshDat.composeLastKey == key && meshDat.composeTapTime != 0 && meshDat.composeLen != 0)
    {
        /* 同键连按: 在原位循环字符 */
        meshDat.composeTapIdx = (U8)((meshDat.composeTapIdx + 1) % setLen);
        meshDat.composeBuf[meshDat.composeLen - 1] = set[meshDat.composeTapIdx];
    }
    else
    {
        if (meshDat.composeLen >= MESH_TEXT_MAX)
        {
            BeepOut(BEEP_ERROR);
            return;
        }
        meshDat.composeTapIdx = 0;
        meshDat.composeBuf[meshDat.composeLen++] = set[0];
        meshDat.composeLastKey = key;
    }
    meshDat.composeTapTime = COMPOSE_TAP_MS;
    DisplayMeshCompose();
}

extern void KeyProcess_MeshCompose(U8 keyEvent)
{
    switch (keyEvent)
    {
        case KEYID_0: case KEYID_1: case KEYID_2: case KEYID_3: case KEYID_4:
        case KEYID_5: case KEYID_6: case KEYID_7: case KEYID_8: case KEYID_9:
            ComposeTap(keyEvent, tapTable[keyEvent - KEYID_0]);
            break;
        case KEYID_STAR:
            ComposeTap(keyEvent, tapPunct);
            break;
        case KEYID_WELL:                        /* # = 退格 */
            ComposeCommitPending();
            if (meshDat.composeLen != 0)
            {
                meshDat.composeLen--;
                DisplayMeshCompose();
            }
            break;
        case KEYID_MENU:                        /* 发送 */
            ComposeCommitPending();
            if (meshDat.composeLen == 0)
            {
                BeepOut(BEEP_ERROR);
                break;
            }
            if (Mesh_SendText(meshDat.composeBuf, meshDat.composeLen))
            {
                DisplayMeshResult("SENT");
                meshDat.uiScreen = MESHUI_INBOX;
                meshDat.popupTime = 1000;       /* 短暂显示SENT后由MeshTask/按键刷回 */
            }
            else
            {
                DisplayMeshResult("BUSY");
                BeepOut(BEEP_ERROR);            /* 停留在编辑器, 可重试 */
            }
            break;
        case KEYID_EXIT:
            ComposeCommitPending();
            meshDat.uiScreen = MESHUI_INBOX;
            DisplayMeshInbox();
            break;
        default:
            break;
    }
}
```

Note `KEYID_0`..`KEYID_9` are **not** a contiguous 0-9 run in `keyboard.h` (`KEYID_0 = 10, KEYID_1 = 11, ... KEYID_9 = 19` — they are contiguous from KEYID_0, so `keyEvent - KEYID_0` is correct; double-check against `src/Driver/keyboard.h:9-11` when implementing).

The tap-commit timeout works passively: `composeTapTime` hitting zero simply means the next press of the same key starts a new character (the `composeTapTime != 0` test) — no polling needed.

- [ ] **Step 2: Composer screen + result flash in `DisplayMesh.c`**

```c
extern void DisplayMeshCompose(void)
{
    char line[24];
    U8 i, y, start;

    LCD_ClearWorkArea();
    sprintf(line, "MSG %d/%d", meshDat.composeLen, MESH_TEXT_MAX);
    LCD_DisplayText(17, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);

    /* 显示末尾两行, 光标为下划线 */
    start = (meshDat.composeLen > 40) ? (U8)(meshDat.composeLen - 40) : 0;
    for (i = 0; i < 2; i++)
    {
        U8 off = (U8)(start + i * 20);
        U8 n = 0;
        while (n < 20 && off + n < meshDat.composeLen)
        {
            line[n] = meshDat.composeBuf[off + n];
            n++;
        }
        if (off + n == meshDat.composeLen && n < 20)
        {
            line[n++] = '_';
        }
        line[n] = 0;
        y = 30 + i * 13;
        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}

extern void DisplayMeshResult(const char *msg)
{
    LCD_ClearWorkArea();
    LCD_DisplayText(30, 40, (U8 *)msg, FONTSIZE_12x12, LCD_DIS_NORMAL);
    LCD_UpdateWorkAre();
}
```

Declare `DisplayMeshResult` in `DisplayMesh.h` (`extern void DisplayMeshResult(const char *msg);`) and remove the Task 8 stubs it replaces.

- [ ] **Step 3: Build gate**

Run: `make`
Expected: clean.

- [ ] **Step 4: Commit**

```bash
git add src/App/AppMesh.c src/Gui/DisplayMesh.c src/Gui/DisplayMesh.h src/App/AppMesh.h
git commit -m "Implement multi-tap composer and send flow"
```

**Hardware checkpoint:** compose "HELLO" via multi-tap (44-33-555-555-666), tap-timeout advances the cursor, `#` backspaces, `*` cycles punctuation, Menu sends → "SENT" → other radio receives; blank callsign → "SET CALLSIGN"; busy channel → "BUSY" and text preserved.

---

### Task 10: Receive popup + status-bar unread badge

**Files:**
- Modify: `src/App/AppMesh.c` (implement `Mesh_NotifyUi`, popup dismissal)
- Modify: `src/Gui/DisplayMesh.c` (`DisplayMeshPopup`)
- Modify: `src/Common/BitMap.c` + its header (envelope icon)
- Modify: `src/Gui/DisplayMain.c` (GB2312! — one targeted insertion in the state-bar draw path)
- Modify: `src/App/AppMain.c` (`KeyProcess_Main`: dismiss popup on any key)

**Interfaces:**
- Consumes: `meshDat.popupTime` (Systick-decremented), `meshDat.unreadCnt`, `gDisplayMode` conventions, `SC5260_DisplaySmallArea`/state-bar icon drawing pattern (see how `iconBatt*` is placed in `DisplayMain.c`).
- Produces: popup on `MODE_MAIN`, badge in the state bar.

- [ ] **Step 1: Envelope icon in `BitMap.c`**

8×8, paged format (one page tall, byte = column, bit0 = top row):

```c
/* Mesh未读消息信封图标 8x8 */
const U8 iconMeshMsg[8] = {0x7E, 0x46, 0x4A, 0x52, 0x52, 0x4A, 0x46, 0x7E};
```

(Envelope outline with a diagonal flap; verify visually on hardware, tweak bytes freely.) Declare `extern const U8 iconMeshMsg[8];` in the same header that declares `iconBatt*`.

- [ ] **Step 2: Popup + notify in `AppMesh.c` / `DisplayMesh.c`**

Replace the `Mesh_NotifyUi()` stub:

```c
static void Mesh_NotifyUi(void)
{
    if (g_sysRunPara.sysRunMode == MODE_MESH)
    {
        if (meshDat.uiScreen == MESHUI_INBOX)
        {
            DisplayMeshInbox();
        }
        return;
    }
    if (g_sysRunPara.sysRunMode == MODE_MAIN)
    {
        DisplayMeshPopup();
        meshDat.popupTime = 5000;
    }
    LCD_UpdateStateBar();       /* 刷新未读角标 */
}
```

In `MeshTask()`, after the RX block, add popup timeout handling:

```c
    if (meshDat.popupTime == 1 && g_sysRunPara.sysRunMode == MODE_MAIN)
    {
        meshDat.popupTime = 0;
        DisplayHomePage();
    }
```

(`popupTime == 1` rather than `== 0` so the redraw fires exactly once as the timer expires; the Systick decrement stops at 0.)

`DisplayMeshPopup` in `DisplayMesh.c`:

```c
extern void DisplayMeshPopup(void)
{
    STR_MESH_MSG *m = &meshInbox[0];
    char line[24];
    U8 n;

    LCD_ClearWorkArea();
    sprintf(line, "MSG %.6s:", m->origCs);
    LCD_DisplayText(17, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    n = (m->len > 20) ? 20 : m->len;
    memcpy(line, m->text, n);
    line[n] = 0;
    LCD_DisplayText(30, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    if (m->len > 20)
    {
        LCD_DisplayText(43, 2, (U8 *)"...", FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}
```

- [ ] **Step 3: Dismiss on keypress in `KeyProcess_Main`**

At the top of `KeyProcess_Main()` in `src/App/AppMain.c`:

```c
    if (meshDat.popupTime != 0)
    {
        meshDat.popupTime = 0;
        DisplayHomePage();
        return;             /* 该按键仅用于关闭弹窗 */
    }
```

- [ ] **Step 4: State-bar badge in `DisplayMain.c` (targeted GB2312 edit)**

Find the function that draws the state bar (the one placing `iconBatt*`). Immediately after the battery icon placement, insert a call that draws `iconMeshMsg` at a free state-bar x-position (pick a gap left of the battery icon; exact x chosen on hardware) when `meshDat.unreadCnt != 0`, using the same drawing call the battery icon uses (`SC5260_DisplaySmallArea` or equivalent — copy the adjacent call's signature exactly). Guard with `MESH_ENABLED()`.

- [ ] **Step 5: Build gate**

Run: `make` and the two `iconv` decode checks (for `DisplayMain.c` this time).
Expected: clean.

- [ ] **Step 6: Commit**

```bash
git add src/App/AppMesh.c src/Gui/DisplayMesh.c src/Gui/DisplayMesh.h src/Common/BitMap.c \
        src/Gui/DisplayMain.c src/App/AppMain.c
git commit -m "Add mesh receive popup and status-bar unread badge"
```

**Hardware checkpoint:** message arriving on home screen pops for ~5 s with beep, any key dismisses, badge shows while unread > 0 and clears after reading; arriving mid-menu/scan produces no popup (and no FSK RX at all — expected per arming rules).

---

### Task 11: Full-system verification + docs

**Files:**
- Modify: `README.md` (feature section)
- No code changes expected; fixes discovered here get their own focused commits.

- [ ] **Step 1: Both build systems**

Run: `make clean && make` and, if the `openradiox` platform is installed, `pio run` (CLAUDE.md warns the pinned toolchain may be unavailable — if `pio` fails on `UnknownPackageError`, note it and rely on `make`).
Expected: both produce binaries; `make` size report shows RAM within budget.

- [ ] **Step 2: Host tests still green**

Re-run the Task 1 gcc test command. Expected: `all meshproto tests pass`.

- [ ] **Step 3: Hardware regression sweep (spec test plan §Testing)**

Work through every checkpoint listed in Tasks 4-10 that hasn't been run on real hardware yet, plus:
- CPS round-trip: read codeplug with mesh config set, write it back, confirm callsign/settings survive (spare-byte transparency).
- Dual-watch on + mesh on: voice dual-watch still functions; mesh receives when parked on the mesh side.
- Power-off/on: mesh re-arms per config; inbox empty (RAM-only, by design).
- TOT, VOX, DTMF, FM radio, scan: unchanged behavior with mesh enabled and disabled.

- [ ] **Step 4: Document**

Add a "Mesh messaging" section to `README.md`: what it is, the four menu items, the side-key entry, the legal notes from the spec (callsign required, scrambler disabled, protocol documented in the spec file), and a pointer to `docs/superpowers/specs/2026-08-16-fsk-mesh-messaging-design.md`.

- [ ] **Step 5: Commit**

```bash
git add README.md
git commit -m "Document mesh messaging feature"
```
