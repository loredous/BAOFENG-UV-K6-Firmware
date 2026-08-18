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
