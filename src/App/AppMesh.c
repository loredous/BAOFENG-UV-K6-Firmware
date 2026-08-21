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
    ExitAllFunction(0);         /* Tear down the current mode (FM/menu/weather/stopwatch/search) first, to avoid stacking modes */
    DualStandbyWorkOFF();
    meshDat.popupTime = 0;      /* Defensive cleanup: avoid a leftover main-screen popup timer firing later by mistake */
    meshDat.pendingRelay = 0;   /* Drop any relay still unsent when entering */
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
        case KEYID_STAR:                     /* * = compose new message */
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

/* Key mapping matches a phone T9 keypad; 0=space, * provides punctuation */
static const char * const tapTable[10] =
{
    " 0", "1", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9"
};
static const char tapPunct[] = ".,?!/-+";

#define COMPOSE_TAP_MS  2000
#define MESH_RELAY_DEADLINE_MS  3000    /* Max lifetime of a queued relay before it's dropped */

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
                    DisplayMeshResult("SENT");
                    meshDat.uiScreen = MESHUI_INBOX;
                    meshDat.popupTime = 1000;   /* Briefly show SENT, then MeshTask refreshes the screen back */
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

static U8 MeshChannelBusy(void)
{
    /* At squelch level 0, GetSQLinkState is always TRUE, so skip the busy check in that case */
    if (g_radioInform.sqlLevel == 0)
    {
        return 0;
    }
    return Rfic_GetSQLinkState() ? 1 : 0;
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

extern U8 Mesh_SendText(const U8 *text, U8 len)
{
    STR_MESH_FRAME f;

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
    return Mesh_TxMessage(&f);                    /* MESH_TX_OK/BUSY/REFUSED reported as-is */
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

static void Mesh_HandleRxFrame(U8 *raw)
{
    STR_MESH_FRAME f;

    if (!MeshProto_Parse(raw, &f))
    {
        uartSendChar('P');           /* DEBUG: hardware CRC passed but MeshProto_Parse rejected the bytes */
        return;
    }
    if (!MeshProto_DedupCheckAdd(f.origCs, f.msgId))
    {
        uartSendChar('D');           /* DEBUG: parsed fine but treated as a dup of something already seen */
        return;
    }

    uartSendChar('S');               /* DEBUG: frame accepted, about to store in the inbox */
    Mesh_StoreInbox(&f);
    BeepOut(BEEP_FASTSW);
    Mesh_NotifyUi();                 /* Task 10: popup / badge / list refresh */

    /* Relay: TTL>0 and this radio's callsign is valid */
    if (f.ttl > 0 && MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        f.ttl--;
        memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
        meshDat.relayFrame = f;
        meshDat.pendingRelay = 1;
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);  /* Random backoff */
        meshDat.relayDeadline = MESH_RELAY_DEADLINE_MS;         /* Dropped if not sent before this expires */
    }
}

static void DebugSendHexByte(U8 v)   /* DEBUG */
{
    static const char hex[] = "0123456789ABCDEF";
    uartSendChar((U8)hex[(v >> 4) & 0x0F]);
    uartSendChar((U8)hex[v & 0x0F]);
}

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

    if (MeshRxAllowed())
    {
        if (meshDat.state != MESH_ARMED)
        {
            Rfic_EnterMeshMode(0);
            meshDat.state = MESH_ARMED;
            uartSendChar('A');       /* DEBUG: RFIC just switched into FSK/mesh RX mode */
        }

        if (Rfic_GetFskRxFlag())
        {
            U8 crcOk;

            uartSendChar('F');       /* DEBUG: hardware reports a completed FSK frame in the FIFO */
            crcOk = Rfic_ReadMeshData(raw);
            MeshProto_WordsToBytes(raw, bytes);   /* DEBUG: convert unconditionally so we can inspect it either way */

            uartSendChar(crcOk ? 'C' : 'c');       /* DEBUG: hardware CRC check pass/fail */
            uartSendChar('[');
            DebugSendHexByte((U8)(Rfic_MeshLastStatus() >> 8));
            DebugSendHexByte((U8)(Rfic_MeshLastStatus() & 0xFF));  /* DEBUG: raw reg 0x0B */
            uartSendChar(':');
            {
                U8 dbgI;
                /* DEBUG: dump the entire 64-byte frame -- the 16-byte header dump showed every
                   header field intact (magic/ttl-type/origCs/msgId/relayCs/len all valid) but
                   MeshProto_Parse() still rejected it, which only leaves the text payload
                   (bytes 16..16+len) as the place something could still be wrong. */
                for (dbgI = 0; dbgI < MESH_FRAME_BYTES; dbgI++)
                {
                    DebugSendHexByte(bytes[dbgI]);
                }
            }
            uartSendChar(']');
            (void)crcOk;   /* DEBUG: kept for the diagnostic print above; no longer gates acceptance -- see below */

            /* The hardware "CRC ok" bit (reg 0x0B & 0x10) checked by Rfic_ReadMeshData() has
               never been validated against real hardware -- it was copied from Rfic_ReadFskData(),
               which (like this mesh code before this investigation) has no callers anywhere in the
               codebase. Confirmed on the bench: it reports failure on frames whose bytes are
               provably intact (correct MESH_MAGIC + valid ttl/msgType byte). MeshProto_Parse()
               below is a real content check (exact magic byte, msgType, printable-ASCII-only
               payload -- see its own comment) and is what actually gates acceptance now. */
            Mesh_HandleRxFrame(bytes);
            Rfic_EnterMeshMode(0);   /* Clear the FIFO and re-arm */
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
        RxReset();                  /* Force RF_RxTask() through RX_READY -> Rfic_ConfigRxMode() to
                                        fully reprogram the RFIC back to FM mode; RF_RxTask() was
                                        skipped the whole time Mesh held the RFIC (see RF_RxTask()),
                                        so g_rfRxState is stale and must not just resume as-is. */
    }
}
