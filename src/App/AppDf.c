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
