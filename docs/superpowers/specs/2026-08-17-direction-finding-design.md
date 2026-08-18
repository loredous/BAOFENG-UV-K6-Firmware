# Direction Finding — Design

**Date:** 2026-08-17
**Status:** Implemented, pending hardware verification

## Summary

A new radio mode for RF direction finding: a live VFO for tuning the target
frequency, a continuously-updating signal-strength meter (bar + numeric
readout with peak hold), and a sensitivity multiplier (0.001x–100x) so the
meter stays readable at both long range and close to the transmitter.
Entered via a new side-key function, alongside `MESH`/`FM`/`SOS`/etc.

## Background / feasibility findings

- `src/Driver/DevFD6818.c:920` `Rfic_GetRssiVal(void)` already reads raw
  signal strength off the FD6818 (register `0x67`, masked `0x01FF`, shifted
  right 1 → **0–255** range). This is a live hardware register read, cheap to
  poll repeatedly.
- The existing S-meter (`DisplaySingalFlag()`, `DisplayMain.c:714`) only
  consumes a pre-bucketed 0–4 level from `CalculateSqlLevel()`
  (`RadioTask.c:377`) and is gated to `MODE_MAIN`/`MODE_MONI` — it cannot be
  reused as-is. DF draws its own meter directly from `Rfic_GetRssiVal()`.
- `MODE_MESH` is the precedent for adding a whole new mode end-to-end: enum
  entry in `AppTask.h`, a dedicated `App*.c/h` with `*_EnterMode`/
  `*_ExitMode`/`KeyProcess_*`, a `case` in `AppRunTask()`'s dispatch switch,
  its own `Display*.c/h`, and entry wired through the side-key function list
  (`src/App/AppMain.c:3` `sideKeyEvent[]`, `src/Driver/keyboard.h:16`).
- `EnterMoniMode()` (`AppMoni.c:3`) is the precedent for continuous
  unsquelched audio: force `g_rfRxState = RX_MONI`, `Rfic_SetAfout(ON)`,
  `SpeakerSwitch(ON)`.
- `VfoFreqUp/Down(isScan)` and `VfoFreqTypeIn(&STR_INPUTBOX)`
  (`src/Core/Radio.c:374,429,483`) operate directly on the live
  `g_ChannelVfoInfo.chVfoInfo[switchAB]` VFO struct and already call
  `RxReset()` internally — reusable as-is for DF's frequency entry, no new
  tuning logic needed.
- `src/Driver/keyboard.c:20-28` (`KEYBOARD_TABLE`) plus the long-press
  remap in `Key_GetRealEvent()` (`keyboard.c:195`) confirm the physical key
  layout: `V/M`, `A/B`, `BAND`, `MENU`, `UP`, `DOWN`, `EXIT`, digits, `*`,
  `#`, plus two side keys. `KeyProcess_Main`'s `KEYID_VM`/`KEYID_AB`/
  `KEYID_BAND` handlers (`AppMain.c:293-301`) are plain per-mode `case`
  branches — confirmed safe to remap independently inside a new
  `KeyProcess_Df()` without touching `KeyProcess_Main`.

## Sensing & sensitivity (`src/App/AppDf.c`)

Runs entirely from the existing cooperative scheduler; no new blocking loops.

**Sampling.** New `DfTask()`, called from `App_100msTask()`
(`src/App/AppTask.c`) only while `sysRunMode == MODE_DF`. Each tick: read
`rawRssi = Rfic_GetRssiVal()` (0–255), update peak hold
(`dfDat.peakRaw = max(dfDat.peakRaw, rawRssi)`), and if the mode is currently
on the DF screen, redraw the meter.

**Sensitivity.** A **display-only gain**, one of six decade steps
`{0.001, 0.01, 0.1, 1, 10, 100}`. Applied only to the numeric readout
(`scaledValue = rawRssi * sensitivity`); the bar graph always renders
against the fixed raw 0–255 range, so bar behavior stays intuitive
regardless of the multiplier. Starts at `1x` on mode entry. `V/M` steps up
one decade, `A/B` steps down one decade; both **clamp** at the array ends
(no wraparound) with a short error beep at the limit — matching the
"navigate a bounded list" beep convention already used elsewhere (e.g. menu
scroll limits).

**Peak hold.** `dfDat.peakRaw` tracks the highest raw RSSI seen since mode
entry or since the last reset. Short-press `BAND` (`KEYID_BAND`) resets it to
the current instantaneous `rawRssi`. Peak is stored and displayed in raw
units, then scaled by the current sensitivity for display like the live
reading — so a sensitivity change updates both numbers consistently.

**Audio.** DF forces continuous unsquelched RX, Moni-style: on entry,
`g_rfRxState = RX_MONI`, `Rfic_SetAfout(ON)`, `SpeakerSwitch(ON)` (only if
`rfRxFlag.rxReceiveOn == ON`; otherwise wake the chip first, mirroring
`EnterMoniMode()`'s branch). On exit, tear these back down and restore
`g_rfRxState = RX_READY`, `SpeakerSwitch(OFF)`, same order as
`ExitMoniMode()`.

## Frequency tuning

DF's VFO **is** the live VFO — no private/shadow frequency variable.

- `UP`/`DOWN` → `VfoFreqUp(0)` / `VfoFreqDown(0)`, identical to
  `KeyProcess_Main`.
- Digit keys `0`–`9` → accumulate into `g_inputbuf` and call
  `VfoFreqTypeIn(&g_inputbuf)`, identical to `Main_KeyDigitalInput()`'s
  path. Six digits commits the typed frequency exactly as it does on the
  main screen (including the `MOD_LIST` sub-kHz correction and
  `CheckFreqInRange()` validation).
- Because these call `RxReset()` internally, retuning during DF takes effect
  immediately on the RF path — no extra plumbing needed.
- Whatever frequency DF leaves the radio on persists to the real VFO A/B
  record, same as tuning from the main screen. DF does not touch channel
  mode, A/B side selection, or any other VFO/channel state. If the active side
  was in channel mode on entry, DF forces it to VFO mode (the tuning calls above
  require it) and restores channel mode on exit, so the forcing is transient.

## Key map (`KeyProcess_Df`, new `src/App/AppDf.c`)

| Key | Action |
|---|---|
| `UP` / `DOWN` | `VfoFreqUp(0)` / `VfoFreqDown(0)` |
| `0`–`9` | Digit entry into `g_inputbuf` → `VfoFreqTypeIn()` |
| `V/M` | Sensitivity up one decade (clamped at 100x) |
| `A/B` | Sensitivity down one decade (clamped at 0.001x) |
| `BAND` | Reset peak hold to current instantaneous reading |
| `EXIT` | `Df_ExitMode()` → back to home screen |
| anything else | `BeepOut(BEEP_NULL)` |

`KEYID_MENU`, `KEYID_STAR`, `KEYID_WELL` are intentionally unbound in v1 (see
Out of scope).

## Mode lifecycle

- **Enum:** `MODE_DF` added to `enum WORKMODE_Type` (`AppTask.h`), inserted
  the same way `MODE_MESH` was (before the programming-mode sentinels).
- **Entry:** `Df_EnterMode()` (`AppDf.c`) — `ExitAllFunction(0)`,
  `DualStandbyWorkOFF()`, force continuous RX per "Audio" above, reset
  `dfDat` (sensitivity = 1x, peak = current raw reading), set
  `sysRunMode = MODE_DF`, call `DisplayDf()`.
- **Dispatch:** new `case MODE_DF: KeyProcess_Df(keyEvent); break;` in
  `AppRunTask()`'s switch (`AppTask.c`), alongside the existing
  `MODE_MESH`/`MODE_FM`/etc. cases.
- **Exit:** `Df_ExitMode()` — tear down continuous-RX state,
  `sysRunMode = MODE_MAIN`, `DisplayHomePage()`.
- **Entry point:** new `KEYID_DF` appended to `KeyID_Enum`
  (`src/Driver/keyboard.h`) and to `sideKeyEvent[]`
  (`src/App/AppMain.c:3`), with a `case KEYID_DF: Df_EnterMode(); break;`
  added to `SideKey_Process()` (`AppMain.c:50`), following the `KEYID_MESH`
  pattern exactly. Not in `DefaultSideKeyEvent[]` — unassigned until the
  user picks it in the side-key menu, same as mesh.

## UI (`src/Gui/DisplayDf.c`, new)

Single screen, `DisplayDf()`:
- VFO frequency at the top, reusing the existing frequency-text drawing
  routine used on the home screen.
- A vertical bar graph (per the earlier UI decision) scaled to the fixed raw
  0–255 RSSI range, filling bottom-to-top.
- Numeric scaled reading (`rawRssi * sensitivity`) beside the bar, current
  sensitivity multiplier printed near it (e.g. `x10`).
- Peak-hold value shown as a smaller secondary number below/beside the live
  reading.

Redrawn from `DfTask()` on every sample (100 ms cadence) while the DF screen
is active, and immediately on any key action that changes tuning,
sensitivity, or peak hold.

## State (RAM only, no persistence)

```c
typedef struct {
    U8  sensitivityIdx;   // 0-5, index into {0.001,0.01,0.1,1,10,100}
    U8  peakRaw;          // 0-255, highest raw RSSI since entry/reset
} STR_DF;

extern STR_DF dfDat;
```

Declared alongside `meshDat` in `Globe.h`/`Globe.c`, cleared implicitly by
`Df_EnterMode()` each time (not zeroed at power-on specifically, matching
`meshDat`'s RAM-only convention). No flash layout changes, no CPS changes —
DF has no persisted configuration in v1.

## Out of scope (v1)

- Persisting sensitivity or peak hold across mode re-entry or power cycle.
- A menu-driven entry point (side-key only, matching mesh).
- Audible tone/beep feedback proportional to signal strength (visual meter
  only).
- Bearing/triangulation math, logging, or multi-reading history — this is a
  single live instrument, the operator does the direction finding by ear
  and by physically sweeping the antenna.
- `MENU`/`STAR`/`WELL` key functions in DF mode (reserved for future use,
  e.g. saving a marked frequency).

## Testing

No emulator or test suite exists; verification is on hardware:
1. Entry/exit via a side-key slot; confirm return to the correct home state
   (channel vs VFO mode, A/B side unchanged).
2. Frequency tuning: `UP`/`DOWN` step and wrap at band edges; 6-digit typed
   entry commits and retunes; confirm RX audio follows the new frequency.
3. Meter behavior: bar and numeric reading track a signal source moved
   closer/farther; sensitivity steps up/down through all 6 decades with
   correct clamping/beep at both ends; peak hold latches the max and resets
   cleanly on `BAND`.
4. Continuous-RX regression: confirm audio is unsquelched throughout DF mode
   and that exiting restores normal squelch behavior on the main screen.
5. Interaction sweep: entering DF from various prior states (scan, FM,
   dual-watch, moni) via `ExitAllFunction(0)`; confirm no leftover state
   (e.g. dual-watch doesn't resume mid-DF).
