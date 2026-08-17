# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Baremetal firmware for the Baofeng UV-K6 / K63 handheld transceiver. Target MCU is a **KD32F328CB** (ARM Cortex-M0, StdPeriph-style HAL under `src/Libraries/`). No RTOS, no dynamic allocation, no test suite — the only verification loop is "does it compile and does it run on the radio."

Datasheets and the board schematic are in `docs/` (KD32F328CB RM/DS, SC5260 LCD controller, `BF_K6_Plus_Open_V1.1.pdf`). Consult them before touching register-level code.

## Build

Two independent build systems that must be kept in sync:

**PlatformIO (primary, what the README documents):**
```bash
pio run                    # build -> .pio/build/BaoFeng-UV-K6x/ and out/bfk6-<timestamp>.bin
pio run -t clean
```
Requires the out-of-tree platform: `pio pkg install -g -p https://github.com/cnt7/BAOFENG-UV-K6-Firmware` (installs `platform = openradiox`, `board = BaoFeng-UV-K6x`, and `tool-openocd-kd32`). Sources are globbed via `build_src_filter`, so new `.c` files are picked up automatically. `post_build.py` copies the binary to `out/bfk6-YYYYMMDDHHMM.bin`, wiping older `out/bfk6-*.bin` first.

**Makefile (bare `arm-none-eabi-gcc`):**
```bash
make            # -> bf_uvk6, bf_uvk6.bin, bf_uvk6.hex + size report
make clean
```
The Makefile has an **explicit `OBJS` list** — a new `.c` file that builds under PlatformIO will silently not link here unless you add it. `make` also injects `-DGIT_HASH=...`, which PlatformIO does not.

Neither `pio`'s openradiox platform nor `arm-none-eabi-gcc` is guaranteed to be installed in a given environment; check before promising a build.

### Setting up a local toolchain

The `openradiox` PlatformIO platform pins a specific `platformio/toolchain-gccarmnoneeabi` version range in its `platform.json`. That range can fall outside what the current PlatformIO package registry serves (older pinned versions get pruned over time), in which case `pio pkg install`/`pio run` fails with `UnknownPackageError` before it ever reaches your code. If that happens, the Makefile path with a standalone toolchain is the reliable fallback.

Arch/distro package managers frequently don't carry `arm-none-eabi-gcc` anymore (AUR versions tend to be orphaned/out-of-date). The dependable source is ARM's own prebuilt **Arm GNU Toolchain**, which ships a build for whatever host architecture you're on, not just x86_64:

```bash
# Find your host triple: x86_64, aarch64, etc.
uname -m

# Grab the matching release from developer.arm.com (adjust <version> and <host>):
# https://developer.arm.com/-/media/Files/downloads/gnu/<version>/binrel/arm-gnu-toolchain-<version>-<host>-arm-none-eabi.tar.xz
# e.g. arm-gnu-toolchain-15.2.rel1-aarch64-arm-none-eabi.tar.xz for an aarch64 host,
#      arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-eabi.tar.xz for x86_64.

tar xJf arm-gnu-toolchain-<version>-<host>-arm-none-eabi.tar.xz -C ~/toolchains
export PATH="$HOME/toolchains/arm-gnu-toolchain-<version>-<host>-arm-none-eabi/bin:$PATH"
arm-none-eabi-gcc --version
```
This extracts to your home directory and only touches `PATH` — no system package manager involved. Add the `export` line to your shell rc file to persist it.

### Known cross-platform build gotchas (already fixed in this repo, but watch for regressions)

- **`#include "includes.h"` vs `src/Common/Includes.h`.** Every `.c` file includes the lowercase `includes.h`; the header used to be checked in as `Includes.h`. That only resolves on case-insensitive filesystems (Windows/macOS default). It's been renamed to `includes.h` to match — if you ever see `fatal error: includes.h: No such file or directory` on Linux, check for a re-introduced case mismatch.
- **`bool` as a C23 keyword.** `PublType.h` defines `typedef enum { FALSE = 0, TRUE = !FALSE } bool;`, a pre-C23 idiom. GCC 14+/newer Clang default to C23 (or treat `bool` as a keyword) unless told otherwise, which turns that typedef into a syntax error. Both `Makefile` (`CFLAGS`) and `platformio.ini` (`build_flags`) now pin `-std=gnu11` — keep that flag if you touch either build config.
- **Implicit function declarations are errors on modern GCC.** GCC 14+ rejects calls to undeclared functions by default (previously just a warning). `App_50msTask()` was defined in `AppTask.c` but never prototyped in `AppTask.h`; the prototype has been added. If you add a new `App_*msTask`-style function, declare it in the header before use or a modern toolchain will hard-fail the build.

**Flashing:** `BFK6_Bootloader.exe` (Windows) over the programming cable. Hold both orange side keys while powering on to enter the factory bootloader ("UPDATE" on screen).

## Memory layout (`kd32f328xb.ld`)

- `FLASH` origin **0x8002000**, length 120K — the first 8K holds the factory bootloader, which is never rebuilt from this repo.
- `RAM` 0x20000000, length 21856 bytes. `.bss` is **hard-pinned at 0x20001000**, so `.data` is capped at 4K and `.bss`+heap+stack share the remaining ~17K. Large buffers matter: `STR_PROGROM.rxBuf` is 1040 B, `STR_VOICE_PLAY` holds two 1024×`U16` DMA buffers, `Flash_ModifyChannelData()` puts a **4 KB buffer on the stack**.
- Interrupts are dispatched indirectly: `kd32f328_it.c` handlers call `UserVectors[n].intHandle()`, a table in `.intfun` at the top of `.bss`. `Board_Init()` installs slot 0 = SysTick, 1 = USART1, 3 = DMA1 ch4/5. Adding an ISR means registering it there, not just defining a `*_IRQHandler`.

## Architecture

### Include model
Every `.c` starts with `#include "includes.h"`, which pulls in *every* module header plus the global state. There are no per-module include lists — a new header must be added to `src/Common/Includes.h` (and `-I` paths in both `Makefile` and `platformio.ini` if it lives in a new directory).

### Cooperative scheduler (no RTOS)
`SysTick_Handler` → `SysTickHandler()` (`src/Driver/Systick.c`) ticks at 1 kHz. It sets `g_msFlag` / `g_10msFlag` / `g_50msFlag` / `g_100msFlag` / `g_500msFlag` and decrements essentially every software timer in the firmware (TOT, power save, backlight, DTMF match, scan dwell, menu exit, VOX delays…). `main()` polls those flags and dispatches to `App_10msTask` / `App_50msTask` / `App_100msTask` / `App_500msTask` in `src/App/AppTask.c`, then always runs `AppRunTask()` and `AlarmTask()`. `MeshTask()` (FSK mesh messaging, `MODE_MESH`) rides on the 10 ms task.

**Timer semantics:** a "timer" is a `U16` counted down by the ISR; consumers test for zero. If you add one, decrement it in `SysTickHandler` at the right cadence.

`AppRunTask()` is the mode dispatcher: `g_sysRunPara.sysRunMode` (`enum WORKMODE_Type` in `AppTask.h`) selects which `KeyProcess_*` handler receives the key event. Adding a screen/mode = new `MODE_*`, a `KeyProcess_*` in `src/App/`, and a `Display*` in `src/Gui/`.

**Blocking modes are real.** `EnterProgromMode()`, `EnterFlashProgromMode()`, `WaitPttRelease()` and the reset flow all spin in their own `while(1)` and only leave via `NVIC_SystemReset()` or a key release. Inside them, nothing else in the scheduler runs; they hand-poll `g_msFlag` for timing.

### Layers (`src/`)
| Dir | Role |
|---|---|
| `App/` | Modes/features: main screen, menu, scan, search, FM, weather, DTMF, alarm, dual-watch, stopwatch, battery, mesh messaging (`AppMesh.c` mode/TX/RX logic, `MeshProto.c` host-testable frame codec) |
| `Core/` | `Radio.c` (channel/VFO data model + tuning), `RadioTask.c` (RX/TX state machines), `Functions.c` (misc UI-level actions) |
| `Driver/` | Chip drivers: `DevFD6818` (RF transceiver), `Sc5260` (LCD), `NorFlash` (SPI NOR), `Rda5807` (FM RX), `keyboard`, `key_ptt`, `Systick`, `crc`, `RadioDataStorage` / `RadioDataReset` (persistence) |
| `Gui/` | Screen rendering into the LCD framebuffer (`DisplayMesh.c` = mesh inbox/read/composer/popup) |
| `CPS/` | `ProgromFlash.c` — the PC serial programming protocols |
| `BSP/` | `Board.c` (clock/GPIO/SPI/USART/ADC init + ISRs), `BoardFun.c` (LEDs, backlight, speaker, RF power switching, power-off) |
| `Voice/` | Beeps (`Beep.c`) and DMA-driven voice playback from SPI flash |
| `Interface/` | Bit-banged I²C (PA4=SCL, PA12=SDA) for the RDA5807 FM chip |
| `Common/` | Types (`PublType.h`), globals (`Globe.c/h`), bitmaps, delays |

### Buses / pins (from the drivers, cross-check against `docs/schematic/`)
- **SPI1** (PA5/6/7, CS=PA2) → SPI NOR flash (all persistent data, fonts, voice)
- **SPI2** (PB13/PB15, CS=PB12, RS=PC15, RST=PB8) → SC5260 LCD
- **Bit-banged 3-wire** (PB3=SCN, PB5=SCK, PB6=SDA) → FD6818 RF IC (`Rfic_WriteWord`/`Rfic_ReadWord`)
- **Bit-banged I²C** (PA4/PA12) → RDA5807 FM receiver
- **USART1** PA9 TX / PA10 RX, 115200 8N1
- RX/TX LEDs and the TX band-select lines hang off *FD6818 GPIOs* (`Rfic_GpioSetBit`), not MCU pins — see `RF_PowerSet()` and `LedTxSwitch()`

Note that `PTT_GetKeyVal()` reads **PA10**, the same pin `Usart_Init()` configures as USART1_RX. Keep that in mind when debugging PTT behaviour while a programming cable is attached.

## Global state

There is one shared mutable world, declared in `src/Common/Globe.h` and typed in `src/Common/PublType.h`:

- **`g_radioInform`** (`STR_RADIOINFORM`) — every user-facing *radio-wide* setting (squelch, VOX, TOT, backlight, side-key mapping, dual-watch, PTT-ID, power-on password…). Persisted at flash `0x9000`.
- **`g_ChannelVfoInfo`** (`STR_CHANNEL_VFO`) — the A/B working set:
  - `vfoInfo[2]` (`STR_VFOMODE`) and `channelInfo[2]` (`STR_CHANNEL`) are *raw flash images*.
  - `chVfoInfo[2]` (`STR_CH_VFO_INFO`) is the *decoded* working copy that the rest of the firmware reads.
  - `switchAB` = which side the user is on; `dualAB` = which side the receiver is currently parked on.
  - `scanList[]` / `chanActiveList[]` are 999-bit bitmaps built by `ChannelCheckActiveAll()` at boot.
- **`g_CurrentVfo`** — pointer into `chVfoInfo[]`. **Everything RF-facing dereferences this**, and dual-watch (`DualStandbyTask()`) repoints it to the *other* side between polls. Call `DualStandbyWorkOFF()` before any operation that assumes `g_CurrentVfo == &chVfoInfo[switchAB]` — the existing code does this religiously.
- `g_sysRunPara` (`STR_SYSTEM`) — run-time state: mode, RX/TX flag structs, moni, LED, battery.
- `g_rfState` / `g_rfRxState` / `g_rfTxState`, `g_scanInfo`, `g_menuInfo`, `g_keyScan`, `g_inputbuf`, `dualStandby`, `alarmDat`, `dtmfInfo`, `bandRang`, `g_rfMoudel`.
- **`meshDat` / `meshInbox`** (`src/App/AppMesh.h`) — RAM-only mesh runtime state (mode screen, arm state, timers, compose buffer, pending relay) plus a 10-slot inbox; never persisted, cleared at power-on.

## Frequency representation (get this wrong and nothing works)

- **In RAM**, frequencies are `U32` in units of **10 Hz**: 145.500 MHz → `14550000`. Band comparisons throughout use `freq / 10000` (i.e. tenths of a MHz: `1360` = 136.0 MHz).
- **Channel records in flash** store RX/TX freq as **4 bytes of packed BCD each**, decoded via `changeHexToInt()` in `ChannleVfoDataInit()`.
- **VFO records in flash** store `U8 freq[8]` as one decimal digit per byte (0–9, not ASCII); `VfoFrequency2Buf()` writes it, `VfoFreqCalculate()` reads it.
- `stepList[9] = {250,500,625,1000,1250,2000,2500,5000,10000}` in `Radio.c` — also 10 Hz units, so `2500` = 25 kHz. Index comes from `chVfoInfo[].freqStep`.

## VFO / channel tuning path

Entry points live in `src/Core/Radio.c`:

- `VfoFreqUp/Down(isScan)` — add/subtract `stepList[freqStep]`, wrap at the band edge (`bandRang.bandbuf`) or, when `isScan`, at `g_radioInform.vfoScanRangeL/H`, then `CalculateVfoTxFreq()` → `VfoFreqSave()` → `RxReset()` → `DisplayRadioHome()`.
- `VfoFreqTypeIn(&g_inputbuf)` — keypad entry; on the 6th digit, `freq = digits * 100` plus a sub-kHz correction from `MOD_LIST[lastDigit]` (`{0,25,50,75,100,0,25,50,75,25}`), validated by `CheckFreqInRange()`.
- `ChannelUp/Down` / `ChannelNumTypeIn` — walk `chanActiveList`/`scanList` via `SeekActiveChannel_Up/Down` (returns `0xFFFF` when nothing is active), then `ChannelNumChangeRead()`.
- `ChannleVfoDataInit(flagAB, readFlag)` — **the decoder**. Reads the raw channel or VFO record and expands it into `chVfoInfo[flagAB]`: frequencies, CTCSS/DCS type via `GetCTSDCSType()`, bandwidth, power, scramble, sp-mute, busy-lock, shift direction/offset. Call it (with `readFlag = 0`) after mutating a raw record in RAM so the working copy stays coherent.
- `Radio_ReverseSwitch()` / `Radio_ReverseOff()` swap the `rx`/`tx` *pointers* inside `chVfoInfo[]`. Read frequencies through `g_CurrentVfo->rx->frequency` / `->tx->frequency`, never through `freqRx`/`freqTx` directly, or reverse mode breaks.

Nothing above touches the radio chip. The RF IC is only reprogrammed when `RF_RxTask()`/`RF_TxTask()` (`src/Core/RadioTask.c`) reach `RX_READY`/`TX_READY` and call `Rfic_ConfigRxMode()` / `Rfic_ConfigTxMode()` — which is why every tuning function ends with `RxReset()` (forces `g_rfRxState = RX_READY`). **If a change doesn't take effect on air, you forgot `RxReset()`.**

`Rfic_ConfigRxMode/TxMode` (`src/Driver/DevFD6818.c`) sequence: band select → AM/FM switch → `Rfic_BandInitial()` (writes the synthesizer words to regs `0x38/0x39` after applying the `XTAL_ADJUST` crystal correction, and bandwidth to `0x43`) → squelch thresholds → CTCSS/DCS setup → scrambler → `Rfic_RxTxOnOffSetup()` → PA/band power via `RF_PowerSet()`.

TX gating is `CheckFreqInTxFreqRange()` in `RadioTask.c`: the `TxCheckFreq[moduleType][6]` table (region/model code) plus `g_rfMoudel.txEn220M/txEn350M/txEn520M` and `g_sysRunPara.rfTxFlag.txEnable[band]`. `moduleType` comes from flash `0xD000`.

## Settings

### Menu system
Four index-aligned tables must be edited together for any menu change:

| Location | Role |
|---|---|
| `src/Gui/DisplayMenu.h` — `enum { S_CHNAME … S_INFO }` | canonical item index |
| `src/Gui/DisplayMenu.c` — `MenuList[]` | voice ID + EN/CN label |
| `src/App/AppMenu.c` — `Menu_GetSubItemPara()` | load current value into `g_menuInfo.selectedItem` + set `inputMode`/`subMaxItem` |
| `src/App/AppMenu.c` — `Menu_SaveSelectItem()` | commit `selectedItem` back into `g_radioInform` / `chVfoInfo` / raw records |
| `src/Gui/DisplayMenu.c` — `Menu_GetSubItemString()` | render the selected value |

`MENU_MAX_CNT` (`DisplayMenu.h`, currently 60) bounds scrolling and numeric jump; the tables currently hold **60** rows, so the last one (`S_INFO`/"VERSION") is reachable. Bump `MENU_MAX_CNT` when adding items.

Per-channel settings must be written to **both** the decoded copy (`chVfoInfo[switchAB]`) **and** the raw record (`channelInfo[]` in channel mode, `vfoInfo[]` in VFO mode) — see the `S_WN`/`S_TXPR` cases for the pattern.

### Persistence
`Menu_SaveSelectItem()` only mutates RAM. Data reaches flash at:
- `Menu_ExitMode()` — `Flash_SaveRadioImfosData()` + channel or VFO record
- `CheckPowerOff()` (`BoardFun.c`) — same, plus `Flash_SaveSystemRunData()`
- `ChannelNumChangeRead()`, `VfoFreqSave()` — on tuning

All of it lives in the **SPI NOR flash**, not MCU flash. Addresses are in `src/Driver/AddrMap_BFK6.h`:

| Addr | Contents |
|---|---|
| `0x0000` | 999 channels × 32 B (20 B `STR_CHANNEL` + 12 B name at offset 20) |
| `0x8000` | VFO A/B records (32 B each) |
| `0x9000` | `STR_RADIOINFORM` (64 B) + power-on message (16 B) |
| `0xA000` | DTMF settings / kill code / code list |
| `0xC000` | FM broadcast memories |
| `0xD000` | model code + per-band TX-enable |
| `0xE000` | current channel numbers / run-state |
| `0xF000+` | factory calibration: TX power tables, squelch thresholds, modulation, band limits (`BAND_ADDR 0xF230`) |

Each settings block uses a **wear-levelling scheme**: the first 16 bytes of the 4 KB sector are reserved as a slot bitmap (only the first 6–8 are actually used); `Flash_GetLogicAddrShift()` finds the current slot; a save writes the *next* slot and advances the bitmap; when slots run out the sector is erased and the record restarts at the base. Records carry a trailing CRC (`CRC_ValidationCalc`), and a failed CRC on read falls back to `ResetRadioFunData()` / `ResetVfoModeData()` in `RadioDataReset.c`.

### Adding a setting — layout constraints
`STR_RADIOINFORM` is **exactly 64 bytes** and is `memcpy`'d bytewise to/from flash *and* to/from the PC over the serial protocol. Grow it and you break both the saved-config layout and the CPS. Use `remain0[6]` / `remain1` for new fields. Same rule for `STR_CHANNEL` (20 B within a 32 B slot) and `STR_VFOMODE` (32 B) — these structs are read straight out of flash with `SpiFlash_ReadBytes()`, so field order *is* the on-flash format. New defaults also belong in `RadioDataReset.c`.

## Serial communication (`src/CPS/ProgromFlash.c`)

USART1, 115200 8N1, interrupt-driven single-byte RX. `Board.c: USART1_Handler()` → `CheckProgromMode(byte)`; there is no TX interrupt — `uartSendChar()` busy-waits on TXE.

**Entering programming mode:** `CheckProgromMode()` watches for the "PR"/"RO" byte pair from the magic string `"PROGRAMBF-K6PROU"`. On a hit it sets `progrom.enterMode` and `g_sysRunPara.sysRunMode = MODE_PROGRAM`; the next `AppRunTask()` calls `EnterProgromMode()`, which never returns. All subsequent bytes are appended to `progrom.rxBuf`. A 2 s silence (`UART_TIMEOUT`) or 3 errors → `NVIC_SystemReset()`.

**Protocol A — CPS / codeplug (`EnterProgromMode`)**, state machine `PRG_CHECKHEAD → PRG_FRQRANGE → PRG_WR → PRG_END`:

| Cmd | Frame | Response |
|---|---|---|
| handshake | `"PROGRAMBF-K6PROU"` (verified by `CheckLinkHead()`) | `0x06` |
| `'F'` | — | 16 bytes of band limits, derived from `BAND_ADDR` (0xF230) skipping bytes 5/10/15/16 |
| `'R'` | `'R' addrHi addrLo len` | echo of the 4-byte header + 64 bytes of data |
| `'W'` | `'W' addrHi addrLo len` + 64 bytes | `0x06` |
| `'D'` | — | switches to protocol B (`MODE_FLASH_PROGRAM`) |
| `'E'` | — | `0x06`, then reset |

Payload size is fixed at `PROGROMLEN` (64). Addresses are 16-bit into the SPI-flash map above, and `ProgromWriteReadData()` **special-cases** `0x8000` (VFO buf → `Flash_SaveVfoData(0xFF)`), `0x9000` (`g_radioInform` in RAM), `0x9040` (power-on message), `FM_IMFOS_ADDR`, `RF_MODEL_ADDR`; anything else goes straight through `SpiFlash_ReadBytes`/`WriteBytes`, erasing the sector when `addr % 0x1000 == 0`. Writing `BAND2_ADDR` also latches byte 21 as the model code. If you add a settings block, add its case here or the CPS silently reads/writes stale flash.

**Protocol B — bulk flash / boot-logo & voice data (`EnterFlashProgromMode`)**, framed packets delimited by a 5 ms inter-byte gap (`progrom.packageTime`):

```
A5 | cmd | pkgHi pkgLo | lenHi lenLo | data[len] | crcHi crcLo
```
CRC (`CRC_ValidationCalc`) covers `cmd` through the last data byte. Commands: `0x02` handshake, `0x03` set start address (4 B LE), `0x04` erase (`rxBuf[3]` = 1 chip / 2 4K / 3 32K / 4 64K, with address + block count in the payload), `0x57` write (packet counter must match `flashProgrom.packageNum`), `0x06` end → reset. Errors reply `0xEE` with `ERROR_CODE_*`; success replies `0x59`.

## Display

`gLcdBuffer[8][128]` is the framebuffer. `Gui/` code draws into it, then one of `LCD_UpdateFullScreen()` / `LCD_UpdateStateBar()` / `LCD_UpdateWorkAre()` pushes it over SPI2. Rendering is always "mutate globals → call a `Display*()`"; there is no automatic redraw. `gDisplayMode` (`Display_Type`) tracks which screen owns the work area; `DisplayHomePage()` is the usual "back to normal" call.

**Physical aspect ratio is not 2:1.** The addressable framebuffer is 128×64 (a 2:1 logical grid), but the physical LCD panel on the radio squishes that into a roughly *square* visible area — pixels are effectively taller than they are wide on-screen. Bitmap art authored by naively rendering the 128×64 buffer at square pixels (e.g. in an image editor or a quick Python preview script) will look measurably more horizontally-elongated than what actually appears on the radio. When authoring or reviewing full-width/full-height bitmaps (splash logos, icons meant to look geometrically correct — circles, squares, evenly-slanted lines), preview at a squashed/roughly-square aspect (not a naive 2:1 stretch) before treating the render as ground truth, and confirm on real hardware — a shape that looks right in a 128×64 square-pixel preview can look stretched on the actual screen.

**Bitmap byte format** (`gLcdBuffer`, and any raw `const U8 icon[]`/`logoHrv[]`-style asset consumed by `SC5260_DisplayArea()` / `LCD_DisplayPicture()` / `SC5260_DisplaySmallArea()`): "paged", same convention as SSD1306-family controllers. The image is split into 8 horizontal pages of 8 rows each (page 0 = top, page 7 = bottom); each byte is **one column within one page** (bit 0 = that page's top row, bit 7 = its bottom row); the array is page-major — all width-many bytes for page 0 left-to-right, then page 1, etc. Verified against the existing numeral font (`num_6X7_*`) and battery icons (`iconBatt*`) in `src/Common/BitMap.c`, which decode correctly under this convention.

**The ASCII/CJK fonts used by `LCD_DisplayText()` live in external SPI NOR flash, not in this repository.** `src/Driver/FlashFont.c`'s `Font_Read_*` functions (`Font_Read_6x12_ASCII`, `Font_Read_8x16_ASCII`, `Font_Read_12x12_CN`, `Font_Read_16x16_CN`) read glyph bytes from fixed SPI flash addresses (e.g. `0x076d40` for the 6x12 ASCII table) that are provisioned onto the radio separately from the MCU firmware — there is no font asset checked into this repo to reference. Practical implication: any host-side Python preview of text-based UI elements (see `tools/`) can only approximate real glyph *shapes* with a substitute font; it can still be made geometrically exact (position, rotation, spacing) by mirroring the firmware's pixel-placement math, but final glyph-shape verification always requires real hardware.

**`POWER ON TYPE` (menu item, `S_PONTYPE`, backed by `g_radioInform.OpFlag1.Bit.b0`)** has four values, handled in `UI_DisplayPowerOn()` (`src/Gui/DisplayPowerOn.c`): `0` = LOGO (draws the baked `logoHrv[]` shield bitmap), `1` = MESSAGE (draws the `powerOnMsg` string as horizontal text), `2` = VOLTAGE (`DisplayBatteryVol()`), `3` = CALLSIGN (draws `logoHrv[]` plus `powerOnMsg` rendered vertically down the right side via `DrawPowerOnCallsign()`, reusing the flash ASCII font rather than a baked bitmap). CALLSIGN reuses `powerOnMsg`/`S_PONMSG` storage and entry UI as-is — it is not a separate persisted field. See `docs/superpowers/specs/2026-08-16-dynamic-callsign-splash-design.md` for the full design. Note: the CPS serial protocol can still upload a boot logo to `FLASH_PON_MSG_ADDR` (`src/Driver/FlashDataMap.h`), but no code path reads it any more — the LOGO option always displays the compiled-in `logoHrv[]` bitmap instead.

## Conventions & gotchas

- **Mixed file encodings.** `src/App/AppMenu.c`, `src/Gui/DisplayMain.c` and `src/Gui/DisplayMenu.c` are **GB2312/GB18030** (Chinese comments and UI strings); everything else is UTF-8/ASCII. Do not rewrite these files wholesale or normalize their encoding — targeted edits only, and read them with `iconv -f GB18030 -t UTF-8` when you need the comments. Menu labels carry both `nameEn` and `nameCn`.
- **Editing the GB18030 files above.** A normal text-editing tool (this includes the Edit tool) round-trips the whole file through its own decode/encode and assumes UTF-8, which silently corrupts every Chinese string in the file even when the actual old/new text you're touching is pure ASCII — this happened while building the mesh-messaging feature (`git diff --stat` showed hundreds of spurious insertions/deletions, and `iconv -f GB18030 -t UTF-8` failed with "illegal input sequence"). Edit these files only via raw byte-level I/O (e.g. Python `open(path,'rb')`/`open(path,'wb')`, locating insertion points by `bytes.find()` on an ASCII anchor and splicing in new ASCII byte sequences) so no existing byte is ever decoded/re-encoded, and verify afterward with `iconv -f GB18030 -t UTF-8 <file> > /dev/null` (must exit 0) plus a `git diff --stat` sanity check that only the intended lines changed.
- The vendor code's comments are predominantly Chinese. **All new comments we add must be in English** — do not write Chinese comments to "match the surrounding style", and do not mechanically translate existing vendor comments in files you aren't otherwise changing. For new driver-level functions you may keep the vendor's block-comment *shape* (name / purpose / parameters) but with English text.
- `extern` is used on function *definitions*, not just declarations, throughout. Match it.
- Types are the `U8/U16/U32/S8…/Boolean` aliases from `PublType.h`, not `uint8_t`, outside the vendor libraries.
- Bitfield unions (`ChParaFlag1`, `VfoParaFlag1`, `UNION_FLAG*`) map directly onto flash bytes — bit positions are documented in the `PublType.h` comments and are part of the codeplug format.
- `src/Libraries/` is vendor CMSIS + StdPeriph; treat as read-only.
- Verify changes on hardware. There is no emulator, no unit tests, and a bad `Rfic_*` register write can transmit out of band.
