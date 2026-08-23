# Direction Finding Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a new radio mode (`MODE_DF`) for RF direction finding — a live VFO, a continuous signal-strength meter with peak hold, and a 6-step decade sensitivity control — entered via a new side-key function.

**Architecture:** Follows the `MODE_MESH` precedent exactly: a new enum value in `WORKMODE_Type`, a dedicated `src/App/AppDf.c/h` (mode lifecycle + key handling + periodic sampling task) and `src/Gui/DisplayDf.c/h` (screen draw), wired into `AppRunTask()`'s dispatch switch and the existing side-key function list. All pure math (sensitivity stepping, peak-hold, bar scaling, numeric formatting) lives in a separate host-testable module (`src/App/DfLogic.c/h`), mirroring how `MeshProto.c` was split out from `AppMesh.c` for unit testing without hardware.

**Tech Stack:** Baremetal C (`-std=gnu11`), StdPeriph HAL, no RTOS. Host-side logic tests run under plain `gcc` via `make test` (no ARM toolchain required for that part). The full firmware build requires `arm-none-eabi-gcc` via the Makefile or PlatformIO's `openradiox` platform — **neither is guaranteed to be installed** in a given environment (see `CLAUDE.md`); if unavailable, note that plainly instead of claiming a build succeeded.

**Spec:** `docs/superpowers/specs/2026-08-17-direction-finding-design.md`

## Global Constraints

- All new comments must be in English — never Chinese, even to "match" surrounding vendor comments (`CLAUDE.md`).
- `src/App/AppMenu.c`, `src/Gui/DisplayMain.c`, `src/Gui/DisplayMenu.c` are GB2312/GB18030-encoded. Edit them **only** via raw byte-level I/O (Python `open(path,'rb')`/`open(path,'wb')`, splicing ASCII bytes located via `bytes.find()`) — never with the Edit tool, which round-trips the file through UTF-8 and corrupts the Chinese strings. Verify every such edit with `iconv -f GB18030 -t UTF-8 <file> > /dev/null` (must exit 0) and a `git diff --stat` sanity check that only intended lines changed.
- Types are the `U8/U16/U32/S8…/Boolean` aliases from `PublType.h` in target-facing code — except in `DfLogic.h/.c`, which is deliberately self-contained (plain C types, no `includes.h`) so it compiles standalone on host `gcc`, matching `MeshProto.h`'s documented rationale.
- `extern` is used on function *definitions*, not just declarations, throughout — match it.
- No test suite/emulator exists for the target; the only real verification is compiling (where toolchain permits) and running on hardware. Do not claim "compiles" or "works" without having actually run the corresponding command and observed the result.
- Sensitivity steps are exactly `{0.001, 0.01, 0.1, 1, 10, 100}` (6 values), starting at `1x` (index 3), clamped (no wraparound) at both ends with `BeepOut(BEEP_ERROR)` on a no-op press.
- The bar graph always renders against the fixed raw RSSI range (0–255); only the numeric readout is sensitivity-scaled.
- DF state (`dfDat`) is RAM-only, reset every time `Df_EnterMode()` runs — no flash persistence, no `RadioDataReset.c` entry (matches `meshDat`'s convention of relying on `.bss` zero-init and mode-entry reset).

---

## Task 1: `DfLogic` pure-logic module (host-testable)

**Files:**
- Create: `src/App/DfLogic.h`
- Create: `src/App/DfLogic.c`
- Create: `tests/host/test_dflogic.c`
- Modify: `Makefile:172-177` (host `test` target)

**Interfaces:**
- Produces: `DF_SENS_STEPS` (6), `DF_SENS_MIN_IDX` (0), `DF_SENS_MAX_IDX` (5), `DF_SENS_DEFAULT_IDX` (3); `extern const char *DfSensLabel[DF_SENS_STEPS]`; `unsigned char DfLogic_SensitivityUp(unsigned char idx)`; `unsigned char DfLogic_SensitivityDown(unsigned char idx)`; `unsigned char DfLogic_PeakUpdate(unsigned char peak, unsigned char rawRssi)`; `unsigned char DfLogic_BarFillPx(unsigned char rawRssi, unsigned char barMaxPx)`; `void DfLogic_FormatScaled(char *out, unsigned char rawRssi, unsigned char sensIdx)`. Task 2's `AppDf.c`/`DisplayDf.c` consume all of these by name and signature exactly as declared here.

- [ ] **Step 1: Write the failing host test**

Create `tests/host/test_dflogic.c`:

```c
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../../src/App/DfLogic.h"

int main(void)
{
    char buf[16];

    /* sensitivity stepping + clamping */
    assert(DfLogic_SensitivityUp(3) == 4);
    assert(DfLogic_SensitivityUp(DF_SENS_MAX_IDX) == DF_SENS_MAX_IDX);
    assert(DfLogic_SensitivityDown(3) == 2);
    assert(DfLogic_SensitivityDown(DF_SENS_MIN_IDX) == DF_SENS_MIN_IDX);

    /* peak hold */
    assert(DfLogic_PeakUpdate(10, 50) == 50);
    assert(DfLogic_PeakUpdate(50, 10) == 50);
    assert(DfLogic_PeakUpdate(0, 0) == 0);

    /* bar fill: proportional to the fixed 0-255 raw range */
    assert(DfLogic_BarFillPx(0, 50) == 0);
    assert(DfLogic_BarFillPx(255, 50) == 50);
    assert(DfLogic_BarFillPx(128, 255) == 128);

    /* scaled formatting across all six decades, raw = 255 */
    DfLogic_FormatScaled(buf, 255, 0); assert(strcmp(buf, "0.255") == 0);
    DfLogic_FormatScaled(buf, 255, 1); assert(strcmp(buf, "2.55") == 0);
    DfLogic_FormatScaled(buf, 255, 2); assert(strcmp(buf, "25.5") == 0);
    DfLogic_FormatScaled(buf, 255, 3); assert(strcmp(buf, "255") == 0);
    DfLogic_FormatScaled(buf, 255, 4); assert(strcmp(buf, "2550") == 0);
    DfLogic_FormatScaled(buf, 255, 5); assert(strcmp(buf, "25500") == 0);

    /* small raw value, zero-padding at the low end */
    DfLogic_FormatScaled(buf, 5, 0); assert(strcmp(buf, "0.005") == 0);
    DfLogic_FormatScaled(buf, 5, 1); assert(strcmp(buf, "0.05") == 0);
    DfLogic_FormatScaled(buf, 5, 2); assert(strcmp(buf, "0.5") == 0);
    DfLogic_FormatScaled(buf, 0, 3); assert(strcmp(buf, "0") == 0);

    /* label table lines up with the index used elsewhere */
    assert(strcmp(DfSensLabel[DF_SENS_DEFAULT_IDX], "x1") == 0);

    printf("all dflogic tests pass\n");
    return 0;
}
```

- [ ] **Step 2: Run it to confirm it fails to build (DfLogic.h/.c don't exist yet)**

Run: `mkdir -p build-host && gcc -std=gnu11 -Wall -o build-host/test_dflogic tests/host/test_dflogic.c 2>&1 | head -5`
Expected: FAIL — `src/App/DfLogic.h: No such file or directory` (or similar).

- [ ] **Step 3: Implement `DfLogic.h`**

Create `src/App/DfLogic.h`:

```c
#ifndef __DFLOGIC_H
    #define __DFLOGIC_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

#define DF_SENS_STEPS       6
#define DF_SENS_MIN_IDX     0
#define DF_SENS_MAX_IDX     (DF_SENS_STEPS - 1)
#define DF_SENS_DEFAULT_IDX 3   /* x1 */

extern const char *DfSensLabel[DF_SENS_STEPS];

extern unsigned char DfLogic_SensitivityUp(unsigned char idx);
extern unsigned char DfLogic_SensitivityDown(unsigned char idx);
extern unsigned char DfLogic_PeakUpdate(unsigned char peak, unsigned char rawRssi);
extern unsigned char DfLogic_BarFillPx(unsigned char rawRssi, unsigned char barMaxPx);
extern void          DfLogic_FormatScaled(char *out, unsigned char rawRssi, unsigned char sensIdx);

#endif
```

- [ ] **Step 4: Implement `DfLogic.c`**

Create `src/App/DfLogic.c`:

```c
#include "DfLogic.h"
#include <stdio.h>

const char *DfSensLabel[DF_SENS_STEPS] = {"x0.001", "x0.01", "x0.1", "x1", "x10", "x100"};

unsigned char DfLogic_SensitivityUp(unsigned char idx)
{
    if (idx < DF_SENS_MAX_IDX)
    {
        return idx + 1;
    }
    return idx;
}

unsigned char DfLogic_SensitivityDown(unsigned char idx)
{
    if (idx > DF_SENS_MIN_IDX)
    {
        return idx - 1;
    }
    return idx;
}

unsigned char DfLogic_PeakUpdate(unsigned char peak, unsigned char rawRssi)
{
    return (rawRssi > peak) ? rawRssi : peak;
}

unsigned char DfLogic_BarFillPx(unsigned char rawRssi, unsigned char barMaxPx)
{
    return (unsigned char)(((unsigned int)rawRssi * barMaxPx) / 255u);
}

/* rawRssi is 0-255 (Rfic_GetRssiVal()'s range); sensIdx selects a fixed
   decade exponent from -3 to +2. Formatted directly per case instead of a
   generic pow10 loop so every code path is a single sprintf with an
   obviously-correct format string. */
void DfLogic_FormatScaled(char *out, unsigned char rawRssi, unsigned char sensIdx)
{
    unsigned int r = rawRssi;

    switch (sensIdx)
    {
        case 0: /* x0.001 */
            sprintf(out, "0.%03u", r);
            break;
        case 1: /* x0.01 */
            sprintf(out, "%u.%02u", r / 100u, r % 100u);
            break;
        case 2: /* x0.1 */
            sprintf(out, "%u.%u", r / 10u, r % 10u);
            break;
        case 3: /* x1 */
            sprintf(out, "%u", r);
            break;
        case 4: /* x10 */
            sprintf(out, "%u", r * 10u);
            break;
        default: /* x100 */
            sprintf(out, "%u", r * 100u);
            break;
    }
}
```

- [ ] **Step 5: Wire the host test into `make test`**

In `Makefile`, the current `test` target (`Makefile:172-177`) reads:

```makefile
test:
	@mkdir -p $(HOST_TESTDIR)
	$(CC_HOST) $(HOST_CFLAGS) -o $(HOST_TESTDIR)/test_meshproto tests/host/test_meshproto.c src/App/MeshProto.c
	./$(HOST_TESTDIR)/test_meshproto
```

Change it to:

```makefile
test:
	@mkdir -p $(HOST_TESTDIR)
	$(CC_HOST) $(HOST_CFLAGS) -o $(HOST_TESTDIR)/test_meshproto tests/host/test_meshproto.c src/App/MeshProto.c
	./$(HOST_TESTDIR)/test_meshproto
	$(CC_HOST) $(HOST_CFLAGS) -o $(HOST_TESTDIR)/test_dflogic tests/host/test_dflogic.c src/App/DfLogic.c
	./$(HOST_TESTDIR)/test_dflogic
```

- [ ] **Step 6: Run the test and confirm it passes**

Run: `make test`
Expected: both `all meshproto tests pass` and `all dflogic tests pass` printed, exit code 0.

- [ ] **Step 7: Commit**

```bash
git add src/App/DfLogic.h src/App/DfLogic.c tests/host/test_dflogic.c Makefile
git commit -m "Add DfLogic pure-math module for direction finding, with host tests"
```

---

## Task 2: `MODE_DF` skeleton — mode lifecycle, key handling, sampling task, screen

**Files:**
- Modify: `src/Driver/keyboard.h:16` (add `KEYID_DF`)
- Modify: `src/App/AppTask.h:4-16` (add `MODE_DF`)
- Create: `src/App/AppDf.h`
- Create: `src/App/AppDf.c`
- Create: `src/Gui/DisplayDf.h`
- Create: `src/Gui/DisplayDf.c`
- Modify: `src/App/AppTask.c` (`App_100msTask()`, `AppRunTask()`)
- Modify: `src/Common/includes.h` (add new headers)
- Modify: `Makefile` (OBJS list)

**Interfaces:**
- Consumes: `DfLogic_SensitivityUp/Down`, `DfLogic_PeakUpdate`, `DfLogic_BarFillPx`, `DfLogic_FormatScaled`, `DfSensLabel[]`, `DF_SENS_DEFAULT_IDX` from Task 1's `DfLogic.h`.
- Consumes (existing firmware): `Rfic_GetRssiVal()` (`DevFD6818.h`), `VfoFreqUp(U8)`/`VfoFreqDown(U8)`/`Main_KeyDigitalInput(U8)` (`Radio.h`/`AppMain.h`), `Radio_SwitchChannelOrVfo()` (`Radio.h`), `ExitAllFunction(U8)`, `DualStandbyWorkOFF()`, `RF_RxEnd()`, `RF_PowerSet(U8,U8)`, `LedRxSwitch(U8)`, `Rfic_SetAfout(U8)`, `SpeakerSwitch(U8)`, `Rfic_WakeUp()`, `Rfic_TxSingleTone_Off()`, `DisplayHomePage()`, `DisplayCurFreq(U8,U8,U32)`, `LCD_ClearWorkArea()`, `LCD_UpdateWorkAre()`, `LCD_DrawRectangle(U8,U8,U8,U8,U8)`, `LCD_DisplayText(U8,U8,U8*,U8,U8)`, `BeepOut(ENUM_BEEPMODE)`.
- Produces: `STR_DF` struct + `extern STR_DF dfDat;`, `void Df_EnterMode(void)`, `void Df_ExitMode(void)`, `void KeyProcess_Df(U8 keyEvent)`, `void DfTask(void)` (all in `AppDf.h`); `void DisplayDf(void)` (in `DisplayDf.h`). Task 3 consumes `Df_EnterMode` by name.

- [ ] **Step 1: Add `KEYID_DF` to the key enum**

In `src/Driver/keyboard.h`, the enum currently ends:

```c
	KEYID_LIGHT, KEYID_VOX,KEYID_FM,KEYID_SOS,KEYID_MESH,
	
	KEYID_NONE = 0XFF,
} KeyID_Enum;  
```

Change to:

```c
	KEYID_LIGHT, KEYID_VOX,KEYID_FM,KEYID_SOS,KEYID_MESH,
	KEYID_DF,
	
	KEYID_NONE = 0XFF,
} KeyID_Enum;  
```

- [ ] **Step 2: Add `MODE_DF` to `WORKMODE_Type`**

In `src/App/AppTask.h`:

```c
enum WORKMODE_Type
{
    MODE_MAIN = 0,
    MODE_MENU,
    MODE_FM,
    MODE_MONI,
    MODE_SCAN,
    MODE_SEARCH,
    MODE_SCAN_QT,
    MODE_WEATHER,
    MODE_STOPWATCH,
    MODE_DTMF,
    MODE_MESH,
    MODE_PROGRAM,
    MODE_FLASH_PROGRAM
};
```

Change to:

```c
enum WORKMODE_Type
{
    MODE_MAIN = 0,
    MODE_MENU,
    MODE_FM,
    MODE_MONI,
    MODE_SCAN,
    MODE_SEARCH,
    MODE_SCAN_QT,
    MODE_WEATHER,
    MODE_STOPWATCH,
    MODE_DTMF,
    MODE_MESH,
    MODE_DF,
    MODE_PROGRAM,
    MODE_FLASH_PROGRAM
};
```

- [ ] **Step 3: Create `src/App/AppDf.h`**

```c
#ifndef __APPDF_H
    #define __APPDF_H

typedef struct
{
    U8 sensitivityIdx;   /* index into DfSensLabel[]/decade table, 0-5 */
    U8 peakRaw;          /* highest raw RSSI (0-255) seen since entry/reset */
} STR_DF;

extern STR_DF dfDat;

extern void Df_EnterMode(void);
extern void Df_ExitMode(void);
extern void KeyProcess_Df(U8 keyEvent);
extern void DfTask(void);

#endif
```

- [ ] **Step 4: Create `src/Gui/DisplayDf.h`**

```c
#ifndef __DISPLAYDF_H
    #define __DISPLAYDF_H

extern void DisplayDf(void);

#endif
```

- [ ] **Step 5: Add both new headers to `src/Common/includes.h`**

Current (`includes.h`, App/Gui block):

```c
#include "AppMesh.h"
#include "AppWeather.h"
```

and

```c
#include "DisplayMesh.h"
#include "DisplayBattery.h"
```

Change to:

```c
#include "AppMesh.h"
#include "DfLogic.h"
#include "AppDf.h"
#include "AppWeather.h"
```

and

```c
#include "DisplayMesh.h"
#include "DisplayDf.h"
#include "DisplayBattery.h"
```

(Groups the new headers next to their nearest sibling module, matching how `AppMesh.h`/`DisplayMesh.h` were placed — this block is not alphabetized.)

- [ ] **Step 6: Create `src/Gui/DisplayDf.c`**

```c
#include "includes.h"

#define DF_FREQ_X       14
#define DF_FREQ_Y       12

#define DF_BAR_X        108
#define DF_BAR_Y        8
#define DF_BAR_WIDTH    12
#define DF_BAR_HEIGHT   52

#define DF_SENS_Y       30
#define DF_VALUE_Y      44
#define DF_PEAK_Y       58
#define DF_TEXT_X       4

extern void DisplayDf(void)
{
    char buf[16];
    U8 rawRssi;
    U8 fillPx;

    LCD_ClearWorkArea();

    DisplayCurFreq(DF_FREQ_X, DF_FREQ_Y, g_CurrentVfo->rx->frequency);

    rawRssi = (U8)Rfic_GetRssiVal();

    /* meter outline, then a proportional fill anchored to the bottom */
    LCD_DrawRectangle(DF_BAR_Y, DF_BAR_X, DF_BAR_WIDTH, DF_BAR_HEIGHT, 0);
    fillPx = DfLogic_BarFillPx(rawRssi, DF_BAR_HEIGHT - 2);
    if (fillPx > 0)
    {
        LCD_DrawRectangle(DF_BAR_Y + (DF_BAR_HEIGHT - 1) - fillPx, DF_BAR_X + 1, DF_BAR_WIDTH - 2, fillPx, 1);
    }

    sprintf(buf, "SENS %s", DfSensLabel[dfDat.sensitivityIdx]);
    LCD_DisplayText(DF_SENS_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_12x12, LCD_DIS_NORMAL);

    DfLogic_FormatScaled(buf, rawRssi, dfDat.sensitivityIdx);
    LCD_DisplayText(DF_VALUE_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_16x16, LCD_DIS_NORMAL);

    sprintf(buf, "PK %u", dfDat.peakRaw);
    LCD_DisplayText(DF_PEAK_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_12x12, LCD_DIS_NORMAL);

    LCD_UpdateWorkAre();
}
```

- [ ] **Step 7: Create `src/App/AppDf.c`**

```c
#include "includes.h"

STR_DF dfDat;

extern void Df_EnterMode(void)
{
    ExitAllFunction(0);
    DualStandbyWorkOFF();

    /* DF reuses the live VFO's tuning path (VfoFreqUp/Down/TypeIn), which
       only operates correctly in VFO mode - force it if the active side
       is currently showing a channel. */
    if (g_ChannelVfoInfo.chVfoInfo[g_ChannelVfoInfo.switchAB].chVfoMode == CHAN_MODE)
    {
        Radio_SwitchChannelOrVfo();
    }

    if (g_sysRunPara.rfRxFlag.rxReceiveOn == ON)
    {
        LedRxSwitch(LED_ON);
        Rfic_SetAfout(ON);
        SpeakerSwitch(ON);
        g_rfRxState = RX_MONI;
    }
    else
    {
        Rfic_WakeUp();
        Rfic_TxSingleTone_Off();
    }

    dfDat.sensitivityIdx = DF_SENS_DEFAULT_IDX;
    dfDat.peakRaw = (U8)Rfic_GetRssiVal();

    g_sysRunPara.sysRunMode = MODE_DF;
    DisplayDf();
}

extern void Df_ExitMode(void)
{
    g_sysRunPara.sysRunMode = MODE_MAIN;
    RF_RxEnd();
    SpeakerSwitch(OFF);
    RF_PowerSet(g_ChannelVfoInfo.BandFlag, PWR_OFF);
    g_rfRxState = RX_READY;
    DisplayHomePage();
}

extern void KeyProcess_Df(U8 keyEvent)
{
    U8 newIdx;

    switch (keyEvent)
    {
        case KEYID_UP:
            VfoFreqUp(0);
            DisplayDf();
            break;
        case KEYID_DOWN:
            VfoFreqDown(0);
            DisplayDf();
            break;
        case KEYID_0:
        case KEYID_1:
        case KEYID_2:
        case KEYID_3:
        case KEYID_4:
        case KEYID_5:
        case KEYID_6:
        case KEYID_7:
        case KEYID_8:
        case KEYID_9:
            Main_KeyDigitalInput(keyEvent);
            break;
        case KEYID_VM:
            newIdx = DfLogic_SensitivityUp(dfDat.sensitivityIdx);
            if (newIdx == dfDat.sensitivityIdx)
            {
                BeepOut(BEEP_ERROR);
            }
            else
            {
                dfDat.sensitivityIdx = newIdx;
                BeepOut(BEEP_FASTSW);
                DisplayDf();
            }
            break;
        case KEYID_AB:
            newIdx = DfLogic_SensitivityDown(dfDat.sensitivityIdx);
            if (newIdx == dfDat.sensitivityIdx)
            {
                BeepOut(BEEP_ERROR);
            }
            else
            {
                dfDat.sensitivityIdx = newIdx;
                BeepOut(BEEP_FASTSW);
                DisplayDf();
            }
            break;
        case KEYID_BAND:
            dfDat.peakRaw = (U8)Rfic_GetRssiVal();
            BeepOut(BEEP_FASTSW);
            DisplayDf();
            break;
        case KEYID_EXIT:
            Df_ExitMode();
            break;
        default:
            BeepOut(BEEP_NULL);
            break;
    }
}

extern void DfTask(void)
{
    U8 rawRssi;

    if (g_sysRunPara.sysRunMode != MODE_DF)
    {
        return;
    }

    rawRssi = (U8)Rfic_GetRssiVal();
    dfDat.peakRaw = DfLogic_PeakUpdate(dfDat.peakRaw, rawRssi);
    DisplayDf();
}
```

- [ ] **Step 8: Wire `DfTask()` into the scheduler**

In `src/App/AppTask.c`, `App_100msTask()` currently reads:

```c
extern void App_100msTask(void)
{
    g_100msFlag = FALSE;
    SearchFreqTask();
    TaskRemoteScanQT();
    CheckExitMenu();
    CheckPowerOff();
    CheckAutoKeyLockTask();
    LightFlashTask();
    VoxCheckTask();
}
```

Change to:

```c
extern void App_100msTask(void)
{
    g_100msFlag = FALSE;
    SearchFreqTask();
    TaskRemoteScanQT();
    CheckExitMenu();
    CheckPowerOff();
    CheckAutoKeyLockTask();
    LightFlashTask();
    VoxCheckTask();
    DfTask();
}
```

- [ ] **Step 9: Add `case MODE_DF` to `AppRunTask()`'s dispatch switch**

In `src/App/AppTask.c`, `AppRunTask()` currently has:

```c
                   case MODE_MESH:
                       KeyProcess_Mesh(keyEvent);
                       break;
                   case MODE_MAIN:
                   default:
                       KeyProcess_Main(keyEvent);
                       break;
```

Change to:

```c
                   case MODE_MESH:
                       KeyProcess_Mesh(keyEvent);
                       break;
                   case MODE_DF:
                       KeyProcess_Df(keyEvent);
                       break;
                   case MODE_MAIN:
                   default:
                       KeyProcess_Main(keyEvent);
                       break;
```

- [ ] **Step 10: Add the new files to the Makefile's `OBJS` list**

In `Makefile`, the Gui section currently has:

```makefile
OBJS += src/Gui/DisplayCheckPassword.o
OBJS += src/Gui/DisplayDtmf.o
```

Change to:

```makefile
OBJS += src/Gui/DisplayCheckPassword.o
OBJS += src/Gui/DisplayDf.o
OBJS += src/Gui/DisplayDtmf.o
```

The App section currently has:

```makefile
OBJS += src/App/AppAlarm.o
OBJS += src/App/AppDtmf.o
```

Change to (grouping `DfLogic.o` right after its owner `AppDf.o`, the same adjacency the existing list uses for `AppMesh.o`/`MeshProto.o`):

```makefile
OBJS += src/App/AppAlarm.o
OBJS += src/App/AppDf.o
OBJS += src/App/DfLogic.o
OBJS += src/App/AppDtmf.o
```

- [ ] **Step 11: Attempt a full build**

Run: `arm-none-eabi-gcc --version` to check the toolchain is present.
- If present: run `make` and confirm it builds `bf_uvk6.bin` with no errors.
- If absent: state plainly that the ARM toolchain isn't available in this environment (per `CLAUDE.md`'s documented caveat) and that this task's C code has been reviewed by hand for type/signature correctness against the interfaces listed above, but a real compile must happen on a toolchain-equipped machine before this branch is considered done. Do not claim it compiles.

Also re-run the Task 1 host tests to confirm nothing here broke them: `make test`.

- [ ] **Step 12: Commit**

```bash
git add src/Driver/keyboard.h src/App/AppTask.h src/App/AppTask.c \
        src/App/AppDf.h src/App/AppDf.c src/Gui/DisplayDf.h src/Gui/DisplayDf.c \
        src/Common/includes.h Makefile
git commit -m "Add MODE_DF: direction-finding mode, key handling, and meter screen"
```

---

## Task 3: Side-key entry point and menu wiring

**Files:**
- Modify: `src/App/AppMain.c:3` (`sideKeyEvent[]`)
- Modify: `src/App/AppMain.c:6-48` (`Sidekey_GetRemapEvent`)
- Modify: `src/App/AppMain.c:50-108` (`SideKey_Process`)
- Modify: `src/App/AppMenu.c` (GB2312 — byte-level edit only) — `Menu_GetSubItemPara()`'s `S_SK1`/`S_SKL1`/`S_SK2` cases
- Modify: `src/Gui/DisplayMenu.c` (GB2312 — byte-level edit only) — `SideKeyCnStr[]`/`SideKeyEnStr[]`

**Interfaces:**
- Consumes: `Df_EnterMode()` from Task 2's `AppDf.h`, `KEYID_DF` from Task 2's `keyboard.h` edit.
- Produces: DF reachable end-to-end as an assignable side-key function, with a correctly-sized (9-entry) selection range and an "DF" label in the side-key menu.

- [ ] **Step 1: Append `KEYID_DF` to the side-key event list**

In `src/App/AppMain.c`, line 3 currently reads:

```c
const U8 sideKeyEvent[] = {KEYID_NONE,KEYID_LIGHT,KEYID_PWRSW,KEYID_SCAN,KEYID_VOX,KEYID_SOS,KEYID_FM,KEYID_MESH};
```

Change to:

```c
const U8 sideKeyEvent[] = {KEYID_NONE,KEYID_LIGHT,KEYID_PWRSW,KEYID_SCAN,KEYID_VOX,KEYID_SOS,KEYID_FM,KEYID_MESH,KEYID_DF};
```

- [ ] **Step 2: Bump the three `> 7` bounds checks in `Sidekey_GetRemapEvent` to `> 8`**

`sideKeyEvent[]` now has 9 entries (indices 0-8), so the "out of range, use default" checks must widen too. In `src/App/AppMain.c`, the three occurrences (one per side-key slot) currently read:

```c
        case KEYID_SIDEKEY1:
             if(g_radioInform.userSideKey[0] > 7)
             {
                 realEvent = DefaultSideKeyEvent[0];
             }
```

```c
        case KEYID_SIDEKEYL1:
             if(g_radioInform.userSideKey[1] > 7)
             {
                 realEvent = DefaultSideKeyEvent[1];
             }
```

```c
        case KEYID_SIDEKEY2:
             if(g_radioInform.userSideKey[2] > 7)
             {
                 realEvent = DefaultSideKeyEvent[2];
             }
```

Change each `> 7` to `> 8`, keeping the rest of each block identical:

```c
        case KEYID_SIDEKEY1:
             if(g_radioInform.userSideKey[0] > 8)
             {
                 realEvent = DefaultSideKeyEvent[0];
             }
```

```c
        case KEYID_SIDEKEYL1:
             if(g_radioInform.userSideKey[1] > 8)
             {
                 realEvent = DefaultSideKeyEvent[1];
             }
```

```c
        case KEYID_SIDEKEY2:
             if(g_radioInform.userSideKey[2] > 8)
             {
                 realEvent = DefaultSideKeyEvent[2];
             }
```

- [ ] **Step 3: Add the `KEYID_DF` case to `SideKey_Process`**

In `src/App/AppMain.c`, `SideKey_Process()` currently ends:

```c
        case KEYID_MESH:
             Mesh_EnterMode();
             break;
        default:
            break;
    }
}
```

Change to:

```c
        case KEYID_MESH:
             Mesh_EnterMode();
             break;
        case KEYID_DF:
             Df_EnterMode();
             break;
        default:
            break;
    }
}
```

- [ ] **Step 4: Bump `subMaxItem` from 8 to 9 for the three side-key menu items (GB2312 file — byte-level edit)**

`src/App/AppMenu.c` is GB2312-encoded (per Global Constraints) — do not use the Edit tool. `Menu_GetSubItemPara()` has three blocks to change (verified at `AppMenu.c:279-290` in the current tree):

```c
        case S_SK1:
            g_menuInfo.subMaxItem = 8;
            g_menuInfo.selectedItem = g_radioInform.userSideKey[0];
            break;
        case S_SKL1:
            g_menuInfo.subMaxItem = 8;
            g_menuInfo.selectedItem = g_radioInform.userSideKey[1];
            break;
        case S_SK2:
            g_menuInfo.subMaxItem = 8;
            g_menuInfo.selectedItem = g_radioInform.userSideKey[2];
            break;
```

All three `subMaxItem = 8;` need to become `subMaxItem = 9;`. Do this with a byte-level Python script, using each unique `case S_SKx:` label as the anchor so only these three assignments change (there are other unrelated `subMaxItem = 8;` lines elsewhere in the file for `S_STEP`/`S_MESHTTL`, which must NOT be touched):

```python
path = "src/App/AppMenu.c"
with open(path, "rb") as f:
    data = f.read()

targets = [b"case S_SK1:", b"case S_SKL1:", b"case S_SK2:"]
old = b"subMaxItem = 8;"
new = b"subMaxItem = 9;"

for anchor in targets:
    i = data.find(anchor)
    assert i != -1, anchor
    j = data.find(old, i)
    assert j != -1 and j - i < 80, anchor  # the assignment is the very next statement
    data = data[:j] + new + data[j + len(old):]

with open(path, "wb") as f:
    f.write(data)
```

Run this script once (e.g. `python3 -c "<script above>"` or save to a scratch `.py` file and run it), then verify:

```bash
iconv -f GB18030 -t UTF-8 src/App/AppMenu.c > /dev/null && echo OK
git diff --stat src/App/AppMenu.c
```

Expected: `OK` printed, and the diff shows only 3 changed lines in `AppMenu.c`.

- [ ] **Step 5: Append a "DF" entry to both side-key name arrays (GB2312 file — byte-level edit)**

`src/Gui/DisplayMenu.c` is also GB2312-encoded. It defines two parallel string arrays, `SideKeyCnStr[]` and `SideKeyEnStr[]`, each currently ending with a `"MESH",` entry followed by the closing `};` (index 7, matching `sideKeyEvent[]` before Task 3 Step 1). Append a `"DF",` entry (pure ASCII, safe to splice) right after `"MESH",` in **both** arrays, keeping index parity with the now-9-entry `sideKeyEvent[]`:

```python
path = "src/Gui/DisplayMenu.c"
with open(path, "rb") as f:
    data = f.read()

for array_name in [b"SideKeyCnStr[]", b"SideKeyEnStr[]"]:
    i = data.find(array_name)
    assert i != -1, array_name
    j = data.find(b'"MESH",', i)
    assert j != -1, array_name
    insert_at = j + len(b'"MESH",')
    data = data[:insert_at] + b'\n    "DF",' + data[insert_at:]

with open(path, "wb") as f:
    f.write(data)
```

Run it, then verify the same way:

```bash
iconv -f GB18030 -t UTF-8 src/Gui/DisplayMenu.c > /dev/null && echo OK
git diff --stat src/Gui/DisplayMenu.c
```

Expected: `OK` printed, and the diff shows only 2 added lines (one per array).

- [ ] **Step 6: Attempt a full build**

Same as Task 2 Step 11: run `arm-none-eabi-gcc --version`; if present, `make` and confirm success; if absent, state that plainly rather than claiming success. Re-run `make test` to confirm the host tests still pass (this task doesn't touch `DfLogic`, so they should be unaffected).

- [ ] **Step 7: Commit**

```bash
git add src/App/AppMain.c src/App/AppMenu.c src/Gui/DisplayMenu.c
git commit -m "Wire direction finding into the side-key function list and menu"
```

---

## Task 4: Final verification pass

**Files:** none created; this task only reviews and, if needed, fixes the diff produced by Tasks 1-3.

- [ ] **Step 1: Grep the diff for stray non-ASCII in new comments**

Per `CLAUDE.md`, all new comments must be English/ASCII — this also catches accidental mojibake from the byte-level edits.

Run:
```bash
git diff main -- src/App/DfLogic.h src/App/DfLogic.c src/App/AppDf.h src/App/AppDf.c \
    src/Gui/DisplayDf.h src/Gui/DisplayDf.c src/App/AppTask.h src/App/AppTask.c \
    src/Driver/keyboard.h src/App/AppMain.c src/Common/includes.h Makefile \
    tests/host/test_dflogic.c | grep -P '[^\x00-\x7F]'
```
Expected: no output (everything in these files is pure ASCII).

- [ ] **Step 2: Re-verify the two GB2312 files one more time**

```bash
iconv -f GB18030 -t UTF-8 src/App/AppMenu.c > /dev/null && echo AppMenu.c OK
iconv -f GB18030 -t UTF-8 src/Gui/DisplayMenu.c > /dev/null && echo DisplayMenu.c OK
git diff --stat src/App/AppMenu.c src/Gui/DisplayMenu.c
```
Expected: both `OK` lines, and the diff stat shows only the small, targeted changes from Task 3 (3 lines in `AppMenu.c`, 2 lines in `DisplayMenu.c`) — no large spurious insert/delete counts, which would indicate the file got corrupted.

- [ ] **Step 3: Run the full host test suite one more time**

Run: `make test`
Expected: both `all meshproto tests pass` and `all dflogic tests pass`.

- [ ] **Step 4: Attempt the full target build one more time**

Run: `arm-none-eabi-gcc --version`
- If present: `make clean && make`, confirm it finishes and prints a size report with no errors.
- If absent: state plainly that a toolchain-equipped machine (or `pio run` with the `openradiox` platform installed) still needs to build and flash this branch before it's considered verified on real hardware — this environment could not do so.

- [ ] **Step 5: Update the design doc status**

In `docs/superpowers/specs/2026-08-17-direction-finding-design.md`, change the header:

```markdown
**Status:** Approved design, pre-implementation
```

to:

```markdown
**Status:** Implemented, pending hardware verification
```

- [ ] **Step 6: Final review of `git status` / `git diff --stat` across the whole branch**

Run: `git status --short` and `git diff main --stat`
Confirm only the files listed in Tasks 1-3 (plus the spec status edit) changed, nothing unrelated got touched, and there's nothing unexpectedly staged/unstaged.

- [ ] **Step 7: Commit**

```bash
git add docs/superpowers/specs/2026-08-17-direction-finding-design.md
git commit -m "Mark direction-finding design doc implemented"
```
