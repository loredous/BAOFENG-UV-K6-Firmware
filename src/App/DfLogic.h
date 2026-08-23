#ifndef __DFLOGIC_H
    #define __DFLOGIC_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

/* Five real, chip-calibrated RX gain steps (RFIC AGC fix-mode indices -1..3,
   see Rfic_SetManualGain()), not a display-only scale factor. Stored here as
   an unsigned 0-4 index (0 = lowest gain / least sensitive, matching hardware
   index -1) so this file stays driver-agnostic; AppDf.c subtracts 1 when
   calling the driver. */
#define DF_SENS_STEPS       5
#define DF_SENS_MIN_IDX     0
#define DF_SENS_MAX_IDX     (DF_SENS_STEPS - 1)
#define DF_SENS_DEFAULT_IDX DF_SENS_MAX_IDX   /* max gain: most sensitive, dial down as the source is approached */

extern const char *DfSensLabel[DF_SENS_STEPS];

extern unsigned char DfLogic_SensitivityUp(unsigned char idx);
extern unsigned char DfLogic_SensitivityDown(unsigned char idx);
extern unsigned char DfLogic_PeakUpdate(unsigned char peak, unsigned char rawRssi);
extern unsigned char DfLogic_BarFillPx(unsigned char rawRssi, unsigned char barMaxPx);

#endif
