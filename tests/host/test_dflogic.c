#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../../src/App/DfLogic.h"

int main(void)
{
    char buf[16];

    /* sensitivity stepping + clamping */
    assert(DfLogic_SensitivityUp(3) == 4);
    assert(DfLogic_SensitivityUp(DF_SENS_MAX_IDX) == DF_SENS_MAX_IDX);
    assert(DfLogic_SensitivityDown(3) == 2);
    assert(DfLogic_SensitivityDown(DF_SENS_MIN_IDX) == DF_SENS_MIN_IDX);

    /* peak hold */
    assert(DfLogic_PeakUpdate(10, 50) == 50);
    assert(DfLogic_PeakUpdate(50, 10) == 50);
    assert(DfLogic_PeakUpdate(0, 0) == 0);

    /* bar fill: proportional to the fixed 0-255 raw range */
    assert(DfLogic_BarFillPx(0, 50) == 0);
    assert(DfLogic_BarFillPx(255, 50) == 50);
    assert(DfLogic_BarFillPx(128, 255) == 128);

    /* scaled formatting across all six decades, raw = 255 */
    DfLogic_FormatScaled(buf, 255, 0); assert(strcmp(buf, "0.255") == 0);
    DfLogic_FormatScaled(buf, 255, 1); assert(strcmp(buf, "2.55") == 0);
    DfLogic_FormatScaled(buf, 255, 2); assert(strcmp(buf, "25.5") == 0);
    DfLogic_FormatScaled(buf, 255, 3); assert(strcmp(buf, "255") == 0);
    DfLogic_FormatScaled(buf, 255, 4); assert(strcmp(buf, "2550") == 0);
    DfLogic_FormatScaled(buf, 255, 5); assert(strcmp(buf, "25500") == 0);

    /* small raw value, zero-padding at the low end */
    DfLogic_FormatScaled(buf, 5, 0); assert(strcmp(buf, "0.005") == 0);
    DfLogic_FormatScaled(buf, 5, 1); assert(strcmp(buf, "0.05") == 0);
    DfLogic_FormatScaled(buf, 5, 2); assert(strcmp(buf, "0.5") == 0);
    DfLogic_FormatScaled(buf, 0, 3); assert(strcmp(buf, "0") == 0);

    /* label table lines up with the index used elsewhere */
    assert(strcmp(DfSensLabel[DF_SENS_DEFAULT_IDX], "x1") == 0);

    printf("all dflogic tests pass\n");
    return 0;
}
