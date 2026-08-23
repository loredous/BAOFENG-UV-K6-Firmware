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
        dfDat.forcedVfoMode = 1;   /* restored on exit so the forcing stays transient */
    }
    else
    {
        dfDat.forcedVfoMode = 0;
    }

    g_sysRunPara.moniFlag = 1;   /* keeps RF_RxTask() re-arming RX_MONI after every RxReset() */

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
    Rfic_SetManualGain(dfDat.sensitivityIdx - 1);   /* 0-4 index -> hardware AGC-fix index -1..3 */
    dfDat.liveRaw = (U8)Rfic_GetRssiVal();
    dfDat.peakRaw = dfDat.liveRaw;

    g_sysRunPara.sysRunMode = MODE_DF;
    DisplayDf();
}

extern void Df_ExitMode(void)
{
    g_sysRunPara.sysRunMode = MODE_MAIN;
    g_sysRunPara.moniFlag = 0;
    Rfic_SetAutoGain();   /* leave DF's manual gain override behind for every other mode */
    RF_RxEnd();
    SpeakerSwitch(OFF);
    RF_PowerSet(g_ChannelVfoInfo.BandFlag, PWR_OFF);

    /* undo the entry-time channel->VFO forcing so DF leaves no persistent state */
    if (dfDat.forcedVfoMode)
    {
        Radio_SwitchChannelOrVfo();
        dfDat.forcedVfoMode = 0;
    }

    g_rfRxState = RX_READY;
    ResetInputBuf();
    DisplayHomePage();
}

extern void KeyProcess_Df(U8 keyEvent)
{
    U8 newIdx;

    switch (keyEvent)
    {
        case KEYID_UP:
            ResetInputBuf();   /* abandon any partial digit entry so DfTask()'s gate clears */
            VfoFreqUp(0);
            DisplayDf();
            break;
        case KEYID_DOWN:
            ResetInputBuf();   /* abandon any partial digit entry so DfTask()'s gate clears */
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
            ResetInputBuf();   /* abandon any partial digit entry so DfTask()'s gate clears */
            newIdx = DfLogic_SensitivityUp(dfDat.sensitivityIdx);
            if (newIdx == dfDat.sensitivityIdx)
            {
                BeepOut(BEEP_ERROR);
            }
            else
            {
                dfDat.sensitivityIdx = newIdx;
                Rfic_SetManualGain(dfDat.sensitivityIdx - 1);
                BeepOut(BEEP_FASTSW);
                DisplayDf();
            }
            break;
        case KEYID_AB:
            ResetInputBuf();   /* abandon any partial digit entry so DfTask()'s gate clears */
            newIdx = DfLogic_SensitivityDown(dfDat.sensitivityIdx);
            if (newIdx == dfDat.sensitivityIdx)
            {
                BeepOut(BEEP_ERROR);
            }
            else
            {
                dfDat.sensitivityIdx = newIdx;
                Rfic_SetManualGain(dfDat.sensitivityIdx - 1);
                BeepOut(BEEP_FASTSW);
                DisplayDf();
            }
            break;
        case KEYID_BAND:
            ResetInputBuf();   /* abandon any partial digit entry so DfTask()'s gate clears */
            dfDat.peakRaw = dfDat.liveRaw;   /* most recent DfTask() sample, <=100ms old */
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

    /* single RSSI sample per tick: the meter, the numeric value and the peak
       all derive from the same reading */
    rawRssi = (U8)Rfic_GetRssiVal();
    dfDat.liveRaw = rawRssi;
    dfDat.peakRaw = DfLogic_PeakUpdate(dfDat.peakRaw, rawRssi);

    if (g_inputbuf.len != 0)
    {
        /* frequency digits are being typed - leave the input overlay on screen */
        return;
    }

    DisplayDf();
}
