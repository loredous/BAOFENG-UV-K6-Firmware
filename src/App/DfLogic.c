#include "DfLogic.h"
#include <stdio.h>

const char *DfSensLabel[DF_SENS_STEPS] = {"x0.001", "x0.01", "x0.1", "x1", "x10", "x100"};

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

/* rawRssi is 0-255 (Rfic_GetRssiVal()'s range); sensIdx selects a fixed
   decade exponent from -3 to +2. Formatted directly per case instead of a
   generic pow10 loop so every code path is a single sprintf with an
   obviously-correct format string. */
extern void DfLogic_FormatScaled(char *out, unsigned char rawRssi, unsigned char sensIdx)
{
    unsigned int r = rawRssi;

    switch (sensIdx)
    {
        case 0: /* x0.001 */
            sprintf(out, "0.%03u", r);
            break;
        case 1: /* x0.01 */
            sprintf(out, "%u.%02u", r / 100u, r % 100u);
            break;
        case 2: /* x0.1 */
            sprintf(out, "%u.%u", r / 10u, r % 10u);
            break;
        case 3: /* x1 */
            sprintf(out, "%u", r);
            break;
        case 4: /* x10 */
            sprintf(out, "%u", r * 10u);
            break;
        default: /* x100 */
            sprintf(out, "%u", r * 100u);
            break;
    }
}
