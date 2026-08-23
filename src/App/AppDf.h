#ifndef __APPDF_H
    #define __APPDF_H

typedef struct
{
    U8 sensitivityIdx;   /* index into DfSensLabel[]/RX gain table, 0-4 (see DfLogic.h) */
    U8 peakRaw;          /* highest raw RSSI (0-255) seen since entry/reset */
    U8 liveRaw;          /* current raw RSSI, sampled once per DfTask() tick */
    U8 forcedVfoMode;    /* 1 if entry forced the active side from channel to VFO mode */
} STR_DF;

extern STR_DF dfDat;

extern void Df_EnterMode(void);
extern void Df_ExitMode(void);
extern void KeyProcess_Df(U8 keyEvent);
extern void DfTask(void);

#endif
