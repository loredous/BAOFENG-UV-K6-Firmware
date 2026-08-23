#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../../src/App/DfLogic.h"

int main(void)
{
    /* sensitivity stepping + clamping, across the 5 real gain steps */
    assert(DfLogic_SensitivityUp(2) == 3);
    assert(DfLogic_SensitivityUp(DF_SENS_MAX_IDX) == DF_SENS_MAX_IDX);
    assert(DfLogic_SensitivityDown(2) == 1);
    assert(DfLogic_SensitivityDown(DF_SENS_MIN_IDX) == DF_SENS_MIN_IDX);

    /* peak hold */
    assert(DfLogic_PeakUpdate(10, 50) == 50);
    assert(DfLogic_PeakUpdate(50, 10) == 50);
    assert(DfLogic_PeakUpdate(0, 0) == 0);

    /* bar fill: proportional to the fixed 0-255 raw range */
    assert(DfLogic_BarFillPx(0, 50) == 0);
    assert(DfLogic_BarFillPx(255, 50) == 50);
    assert(DfLogic_BarFillPx(128, 255) == 128);

    /* label table lines up with the index used elsewhere: default is max gain */
    assert(strcmp(DfSensLabel[DF_SENS_DEFAULT_IDX], "-7dB") == 0);
    assert(strcmp(DfSensLabel[DF_SENS_MIN_IDX], "-79dB") == 0);

    printf("all dflogic tests pass\n");
    return 0;
}
