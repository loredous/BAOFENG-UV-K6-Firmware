#ifndef __CATCONTROL_H__
    #define __CATCONTROL_H__

extern Boolean CatUartRxByte(U8 rxData);
extern void CatControlTask(void);
extern Boolean CatMeshDebugEnabled(void);

#endif
