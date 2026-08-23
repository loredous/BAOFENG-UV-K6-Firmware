#include "includes.h"

STR_DUAL dualStandby; 

extern void DualChannelSwitch2Main(void)
{
    g_CurrentVfo = &g_ChannelVfoInfo.chVfoInfo[g_ChannelVfoInfo.switchAB];
    g_ChannelVfoInfo.dualAB = g_ChannelVfoInfo.switchAB;
    dualStandby.dualRxFlag = OFF;
}

extern void DualStandbyWorkON(void)
{
    if(MESH_ENABLED())
    {
        /* Dual Watch periodically reassigns g_CurrentVfo/g_rfRxState on its own
           50ms timer (see DualStandbyTask()) with no knowledge of Mesh. There are
           only two VFO sides total, so whichever side Mesh listens on is always
           one of the two sides Dual Watch alternates onto -- the two features
           fight over the single demodulator. Don't let Dual Watch engage while
           Mesh is on; it'll resume automatically once Mesh is disabled. */
        return;
    }
    if((g_radioInform.dualRxFlag == 1) && (alarmDat.alarmStates == 0))
    {
        dualStandby.dualOnFlag = ON;
        dualStandby.UpdateFalg = OFF;
    }
}

extern void DualStandbyWorkOFF(void)
{
    if(dualStandby.dualRxFlag == ON)
    {
        dualStandby.UpdateFalg = OFF;
    }
    //将信道切换为主信道
    DualChannelSwitch2Main();
    g_ChannelVfoInfo.currentChannelNum = g_ChannelVfoInfo.channelNum[g_ChannelVfoInfo.switchAB];
    
    //临时关闭双守
    dualStandby.dualOnFlag = OFF;
	g_rfRxState = RX_READY;
}

extern void ResetDualRxTime(void)
{
    dualStandby.dualRxTime = 100;
}

extern void DualStandbyTask(void)
{
    if(MESH_ENABLED())
    {
        /* Force it off even if it was already running when Mesh got turned on
           (e.g. via the menu) -- see the comment in DualStandbyWorkON(). */
        dualStandby.dualOnFlag = OFF;
        return;
    }

    if(dualStandby.dualOnFlag == OFF || dualStandby.dualRxTime)
    {//双守模式未开启
        return;
    }
    if(DtmfGetMatchStatue())
    {
        return;
    }
    
    dualStandby.dualRxTime = 100;

    if(g_rfRxState != GET_CALL)
    {//Wait Rx Mode
       return;
    }

    if(CheckPowerBusy() == ON)
    {//正在省电中
        return;
    }
    if(dualStandby.dualRxFlag == ON)
    {
        dualStandby.dualRxFlag = OFF;
        g_ChannelVfoInfo.dualAB = g_ChannelVfoInfo.switchAB;
    }
    else
    {
        dualStandby.dualRxFlag = ON;
        g_ChannelVfoInfo.dualAB = (g_ChannelVfoInfo.switchAB+1)&1;
    }
    g_CurrentVfo = &g_ChannelVfoInfo.chVfoInfo[g_ChannelVfoInfo.dualAB];
    g_rfRxState = RX_READY; 
}


