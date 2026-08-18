#ifndef __DFLOGIC_H
    #define __DFLOGIC_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

#define DF_SENS_STEPS       6
#define DF_SENS_MIN_IDX     0
#define DF_SENS_MAX_IDX     (DF_SENS_STEPS - 1)
#define DF_SENS_DEFAULT_IDX 3   /* x1 */

extern const char *DfSensLabel[DF_SENS_STEPS];

extern unsigned char DfLogic_SensitivityUp(unsigned char idx);
extern unsigned char DfLogic_SensitivityDown(unsigned char idx);
extern unsigned char DfLogic_PeakUpdate(unsigned char peak, unsigned char rawRssi);
extern unsigned char DfLogic_BarFillPx(unsigned char rawRssi, unsigned char barMaxPx);
extern void          DfLogic_FormatScaled(char *out, unsigned char rawRssi, unsigned char sensIdx);

#endif
