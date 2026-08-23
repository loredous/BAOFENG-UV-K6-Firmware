#include "DfLogic.h"

/* Net RX gain at each hardware AGC-fix index (-1..3), computed from the
   LNA-short/LNA/mixer/PGA gain tables Rfic_Init() already programs into
   REG_10-REG_14. Index 0 here = hardware index -1 (least gain). */
const char *DfSensLabel[DF_SENS_STEPS] = {"-79dB", "-58dB", "-43dB", "-24dB", "-7dB"};

extern unsigned char DfLogic_SensitivityUp(unsigned char idx)
{
    if (idx < DF_SENS_MAX_IDX)
    {
        return idx + 1;
    }
    return idx;
}

extern unsigned char DfLogic_SensitivityDown(unsigned char idx)
{
    if (idx > DF_SENS_MIN_IDX)
    {
        return idx - 1;
    }
    return idx;
}

extern unsigned char DfLogic_PeakUpdate(unsigned char peak, unsigned char rawRssi)
{
    return (rawRssi > peak) ? rawRssi : peak;
}

extern unsigned char DfLogic_BarFillPx(unsigned char rawRssi, unsigned char barMaxPx)
{
    return (unsigned char)(((unsigned int)rawRssi * barMaxPx) / 255u);
}
