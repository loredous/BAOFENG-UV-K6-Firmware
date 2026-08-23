#include "includes.h"

STR_MESH meshDat;
STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];
STR_MESH_BEACON meshBeacons[MESH_BEACON_ROSTER_SIZE];
U8 meshBeaconCnt;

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
    meshDat.pendingBeaconRelay = 0;   /* ...and any pending beacon relay */
    meshDat.sendState = MESH_SEND_IDLE;   /* Abandon tracking of any previous send */
    meshDat.sendPopupDismissed = 0;
    meshDat.rxActive = 0;       /* Drop any in-progress reassembly when entering */
    g_sysRunPara.sysRunMode = MODE_MESH;
    meshDat.uiScreen = MESHUI_INBOX;
    meshDat.cursor = 0;
    /* Unread count is not cleared here: it decrements as each message is opened, kept in sync with the '*' marker in the list */
    DisplayMeshInbox();
}

extern void Mesh_ExitMode(void)
{
    meshDat.popupTime = 0;      /* Avoid a leftover SENT popup timer accidentally triggering the main-screen popup-close key */
    g_sysRunPara.sysRunMode = MODE_MAIN;
    DisplayHomePage();
}

/* Returns the highest legal meshDat.readScroll value for the currently-open
   message -- 0 if it fits in the MESHREAD_ROWS-row window as-is. */
static U8 Mesh_ReadMaxScroll(void)
{
    U8 totalRows;

    if (meshDat.inboxCnt == 0)
    {
        return 0;
    }
    totalRows = (U8)((meshInbox[meshDat.cursor].len + MESHREAD_ROW_CHARS - 1) / MESHREAD_ROW_CHARS);
    return (totalRows > MESHREAD_ROWS) ? (U8)(totalRows - MESHREAD_ROWS) : 0;
}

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
    if (meshDat.sendPopupDismissed)
    {
        /* User already dismissed this send's popup with EXIT -- don't let a later retry
           or resolution redraw it over the inbox; it stays suppressed until a new send
           (Mesh_SendText()) clears the flag. */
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
                    meshDat.readScroll = 0;
                    DisplayMeshRead();
                }
            }
            break;
        case KEYID_STAR:                     /* * = compose new message */
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                Mesh_ComposeStart();         /* Task 9 */
            }
            break;
        case KEYID_WELL:                     /* # = view beacon roster */
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                meshDat.uiScreen = MESHUI_BEACONS;
                meshDat.beaconCursor = 0;
                DisplayMeshBeacons();
            }
            break;
        case KEYID_EXIT:
            if (meshDat.uiScreen == MESHUI_READ || meshDat.uiScreen == MESHUI_BEACONS)
            {
                meshDat.uiScreen = MESHUI_INBOX;
                DisplayMeshInbox();
            }
            else if (meshDat.uiScreen == MESHUI_INBOX && meshDat.sendState != MESH_SEND_IDLE
                     && !meshDat.sendPopupDismissed)
            {
                /* Dismiss the send-status popup early; the retry/ACK state machine keeps
                   running in MeshTask() regardless of what's on screen -- only the display
                   is dismissed here, same "don't steal the display" posture as elsewhere
                   in this file. A still-WAITING send keeps tracking in the background; a
                   resolved DELIVERED/FAILED has nothing left to track, so it resets to IDLE.
                   sendPopupDismissed is latched here so a SECOND EXIT press (and the
                   condition above) falls through to Mesh_ExitMode() instead of re-triggering
                   this no-op dismiss forever while sendState stays WAITING. */
                if (meshDat.sendState == MESH_SEND_DELIVERED || meshDat.sendState == MESH_SEND_FAILED)
                {
                    meshDat.sendState = MESH_SEND_IDLE;
                }
                meshDat.sendPopupDismissed = 1;
                meshDat.popupTime = 0;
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

/* Key mapping matches a phone T9 keypad; 0=space, * provides punctuation */
static const char * const tapTable[10] =
{
    " 0", "1", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9"
};
static const char tapPunct[] = ".,?!/-+";

#define COMPOSE_TAP_MS  2000
#define MESH_RELAY_DEADLINE_MS  3000    /* Max lifetime of a queued relay before it's dropped */
#define MESH_RX_TIMEOUT_MS      2000    /* Max time to wait for the rest of a message's fragments
                                            before abandoning an in-progress reassembly */
#define SEND_ACKWAIT_BASE_MS    1200    /* Wait window after attempt N (0=initial send, 1-3=retry):
                                            BASE + N*STEP + random(0, JITTER) ms. See the design doc's
                                            "Retry timing" section for the resulting per-attempt table. */
#define SEND_ACKWAIT_STEP_MS    800
#define SEND_ACKWAIT_JITTER_MS  400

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
        /* Same key pressed again: cycle the character in place */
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
        case KEYID_WELL:                        /* # = backspace */
            ComposeCommitPending();
            if (meshDat.composeLen != 0)
            {
                meshDat.composeLen--;
                DisplayMeshCompose();
            }
            break;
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
        case KEYID_EXIT:
            ComposeCommitPending();
            meshDat.uiScreen = MESHUI_INBOX;
            DisplayMeshInbox();
            break;
        default:
            break;
    }
}

/* chVfoInfo index: verified on real hardware, index0 = side A, index1 = side B.
   Note the PublType.h comment on switchAB says "0:side B 1:side A", which is the
   opposite of the verified behavior — do not trust it. */
static U8 MeshSideIndex(U8 vfoSel)
{
    return (vfoSel == 1) ? 0 : 1;   /* 1=A -> index0, 2=B -> index1 (verified on real hardware) */
}

/* Effective MESH VFO index: ACTIVE(0) follows switchAB, A/B pin to a fixed side. RX and TX share the same side */
static U8 MeshSideIndexCfg(void)
{
    U8 sel = MESH_VFOSEL();

    return (sel == 0) ? g_ChannelVfoInfo.switchAB : MeshSideIndex(sel);
}

/* Switch the whole working side to idx: keeps g_CurrentVfo/dualAB/current channel number consistent */
static void MeshSideSelect(U8 idx)
{
    g_ChannelVfoInfo.switchAB = idx;
    g_ChannelVfoInfo.dualAB = idx;
    g_CurrentVfo = &g_ChannelVfoInfo.chVfoInfo[idx];
    g_ChannelVfoInfo.currentChannelNum = g_ChannelVfoInfo.channelNum[idx];
}

static U8 MeshRxAllowed(void)
{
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
    if (g_rfRxState == RX_READY)
    {
        /* RX_READY means RF_RxTask() hasn't run Rfic_ConfigRxMode() for the
           current pass yet (e.g. immediately after a TX_STOP->RF_RX flip);
           arming now would leave meshDat.state==MESH_ARMED without the RFIC
           actually reconfigured for RX -> armed-but-deaf. Wait one more pass. */
        return 0;
    }
    /* Follow switchAB when ACTIVE, lock to that side when A/B: during the dual-watch
       window where g_CurrentVfo points at the other side, do not receive — avoids
       arming the FSK demod on the wrong side */
    if (g_CurrentVfo != &g_ChannelVfoInfo.chVfoInfo[MeshSideIndexCfg()])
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

/* Beacon interval preset -> seconds. Index comes from MESH_BEACON_IDX() (meshCfg bits 7:6).
   0 = OFF: no beacon is ever sent regardless of MESH_ENABLED(). A nonzero interval still
   requires MESH_ENABLED() (checked via MeshRxAllowed()). */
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

static void Mesh_TryRelay(void)
{
    U8 result = Mesh_TxMessage(&meshDat.relayFrame);

    if (result == MESH_TX_BUSY)
    {
        /* Channel busy: recoverable, back off and retry */
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);
    }
    else
    {
        /* Neither OK nor REFUSED is retried: REFUSED is permanent (band/txForbid),
           and retrying forever would just make WaitPttRelease() beep repeatedly */
        meshDat.pendingRelay = 0;
    }
}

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
        meshDat.sendPopupDismissed = 0;   /* a brand new send always shows its own popup */
        meshDat.sendMsgId = f.msgId;
        meshDat.sendLen = f.len;
        meshDat.sendRetryCount = 0;
        meshDat.sendAckWait = SEND_ACKWAIT_BASE_MS + (U16)(SysTick->VAL % SEND_ACKWAIT_JITTER_MS);
    }
    return result;
}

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
    DisplayStateBar();          /* Redraw and push the status bar, to refresh the unread badge */
}

static void Mesh_RxAbort(void)
{
    meshDat.rxActive = 0;
    meshDat.rxFragMask = 0;
    meshDat.rxTimeout = 0;
}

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
       itself, see the design doc.

       That "always queue, even past dedup" reasoning only holds for a genuine
       retransmit arriving directly from the sender -- it does NOT justify queuing for
       every repeat delivery of this (origCs, msgId). Two other repeat sources exist
       that are NOT sender retransmits and must NOT queue an ACK: (a) this radio's own
       sent message coming back to it after being relayed by another node (origCs ==
       our own callsign) -- an ACK addressed to ourselves is unconsumeable, wastes
       airtime, and its delayed TX can land inside this same radio's own ack-wait
       listening window for that pending send and mask a real incoming ACK, forcing a
       needless retry; and (b) any relayed (non-direct) copy of someone else's message
       -- ACK has no relay of its own (out of scope per the design doc), so an ACK
       triggered by a relayed copy could never reach a sender who was out of direct
       range in the first place, which is exactly when the relay was needed. Both are
       identified by relayCs vs origCs: relayCs starts equal to origCs and only
       diverges once a relay node overwrites it with its own callsign (see the relay
       block below / Mesh_TryRelay()), so relayCs == origCs means "reached me
       direct-hop from the sender" -- true for every direct TX including retransmits,
       false for a relayed echo. Combined with the self-callsign check this excludes
       exactly (a) and (b) while leaving retransmits from other senders queuing an ACK
       attempt on every arrival, same as before. */
    if (memcmp(f->relayCs, f->origCs, 6) == 0 && memcmp(f->origCs, g_radioInform.meshCallsign, 6) != 0)
    {
        memcpy(meshDat.ackOrigCs, f->origCs, 6);
        meshDat.ackMsgId = f->msgId;
        meshDat.pendingAck = 1;
        meshDat.ackBackoff = 100 + (U16)(SysTick->VAL % 400);   /* 100-500ms random jitter */
    }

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
    if (CatMeshDebugEnabled())
    {
        uartSendChar('0');       /* frame 0 accepted, reassembly (re)started */
    }
}

static void Mesh_HandleContFrame(const U8 *bytes)
{
    U8 msgId, fragIdx, textLen;
    U8 text[MESH_CONT_TEXT_MAX];
    U32 bit;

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
    bit = (U32)1u << (fragIdx - 1);
    if (meshDat.rxFragMask & bit)
    {
        return;                       /* duplicate, already have this fragment */
    }

    memcpy(&meshDat.rxFrame.text[(fragIdx - 1) * MESH_CONT_TEXT_MAX], text, textLen);
    meshDat.rxFrame.len = (U8)(meshDat.rxFrame.len + textLen);
    meshDat.rxFragMask |= bit;
    meshDat.rxTimeout = MESH_RX_TIMEOUT_MS;
    if (CatMeshDebugEnabled())
    {
        uartSendChar('c');       /* continuation fragment accepted */
    }

    if (meshDat.rxFragMask == (((U32)1u << (meshDat.rxFragCount - 1)) - 1))
    {
        if (CatMeshDebugEnabled())
        {
            uartSendChar('R');   /* all fragments present */
        }
        Mesh_HandleReassembled(&meshDat.rxFrame);
        Mesh_RxAbort();
    }
}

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

    /* freq is a raw U32 straight off the wire, fully peer/attacker-controlled -- not a
       memory-safety concern, but an implausible value could still evict a real station's
       roster entry. Cheap sanity bound only (10 kHz to 1.3 GHz in 10Hz units, a generous
       VHF/UHF ham-radio-plausible range), not a real band-legality check. */
    if (freq < 100000 || freq > 130000000)
    {
        return;
    }

    Mesh_StoreBeacon(origCs, freq);

    if (g_sysRunPara.sysRunMode == MODE_MESH && meshDat.uiScreen == MESHUI_BEACONS)
    {
        DisplayMeshBeacons();
    }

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

extern void MeshTask(void)
{
    U16 raw[MESH_FRAME_WORDS];
    U8  bytes[MESH_FRAME_BYTES];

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

    if (meshDat.pendingBeaconRelay && meshDat.beaconRelayDeadline == 0)
    {
        meshDat.pendingBeaconRelay = 0;
    }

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
            else if (bytes[0] == MESH_MAGIC_ACK)
            {
                Mesh_HandleAck(bytes);
            }
            else if (bytes[0] == MESH_MAGIC_BEACON)
            {
                Mesh_HandleBeacon(bytes);
            }
            Rfic_EnterMeshMode(0);   /* Clear the FIFO and re-arm for the next fragment */
        }

        if (meshDat.pendingRelay && meshDat.backoffTime == 0)
        {
            Mesh_TryRelay();         /* Task 7 */
        }

        if (meshDat.pendingBeaconRelay && meshDat.beaconRelayBackoff == 0)
        {
            Mesh_TryRelayBeacon();
        }

        if (meshDat.pendingAck && meshDat.ackBackoff == 0)
        {
            Mesh_TxAck(meshDat.ackOrigCs, meshDat.ackMsgId);
            meshDat.pendingAck = 0;
        }

        /* Deferred (leave the countdown at 0 so it's re-checked next pass), not skipped
           permanently, when a beacon would collide with a time-sensitive, uncorrelated
           wall-clock event on this radio: mid-reassembly (rxActive) would destroy another
           station's in-progress message, and firing during our own ACK-wait window
           (sendState == MESH_SEND_WAITING) would make us deaf to a real incoming ACK and
           trigger a spurious retransmit. */
        if (MeshBeaconIntervalSec() != 0 && meshDat.beaconTxHalfSecLeft == 0
            && !meshDat.rxActive && meshDat.sendState != MESH_SEND_WAITING
            && MeshProto_CallsignValid(g_radioInform.meshCallsign))
        {
            Mesh_TxBeacon();
            meshDat.beaconTxHalfSecLeft = (U16)(MeshBeaconIntervalSec() * 2
                + (SysTick->VAL % (MeshBeaconIntervalSec() / 5)));
        }
    }
    else if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
        meshDat.pendingRelay = 0;   /* Disarmed (including MESH being turned off): drop any pending relay */
        meshDat.pendingAck = 0;    /* ...and any pending ACK */
        meshDat.pendingBeaconRelay = 0;   /* ...and any pending beacon relay */
        Mesh_RxAbort();             /* Any in-progress reassembly can't continue without RX */
        RxReset();                  /* Force RF_RxTask() through RX_READY -> Rfic_ConfigRxMode() to
                                        fully reprogram the RFIC back to FM mode; RF_RxTask() was
                                        skipped the whole time Mesh held the RFIC (see RF_RxTask()),
                                        so g_rfRxState is stale and must not just resume as-is. */
    }
}
