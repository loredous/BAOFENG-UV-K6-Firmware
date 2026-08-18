#include "includes.h"

/* DisplayCurFreq() draws ~7 bold 12x13 digits/dot (~85px) plus a smaller
   6x7 sub-kHz suffix (~14px) starting at DF_FREQ_X, so DF_FREQ_X is kept
   low enough that the ~99px-wide frequency text clears DF_BAR_X with a
   few pixels of margin. */
#define DF_FREQ_X       2
#define DF_FREQ_Y       12

#define DF_BAR_X        108
#define DF_BAR_Y        8
#define DF_BAR_WIDTH    12
#define DF_BAR_HEIGHT   52

#define DF_SENS_Y       30
#define DF_VALUE_Y      44
#define DF_PEAK_Y       58
#define DF_TEXT_X       4

extern void DisplayDf(void)
{
    char buf[16];
    U8 rawRssi;
    U8 fillPx;

    LCD_ClearWorkArea();

    DisplayCurFreq(DF_FREQ_X, DF_FREQ_Y, g_CurrentVfo->rx->frequency);

    rawRssi = (U8)Rfic_GetRssiVal();

    /* meter outline, then a proportional fill anchored to the bottom */
    LCD_DrawRectangle(DF_BAR_Y, DF_BAR_X, DF_BAR_WIDTH, DF_BAR_HEIGHT, 0);
    fillPx = DfLogic_BarFillPx(rawRssi, DF_BAR_HEIGHT - 2);
    if (fillPx > 0)
    {
        LCD_DrawRectangle(DF_BAR_Y + (DF_BAR_HEIGHT - 1) - fillPx, DF_BAR_X + 1, DF_BAR_WIDTH - 2, fillPx, 1);
    }

    sprintf(buf, "SENS %s", DfSensLabel[dfDat.sensitivityIdx]);
    LCD_DisplayText(DF_SENS_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_12x12, LCD_DIS_NORMAL);

    DfLogic_FormatScaled(buf, rawRssi, dfDat.sensitivityIdx);
    LCD_DisplayText(DF_VALUE_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_16x16, LCD_DIS_NORMAL);

    sprintf(buf, "PK %u", dfDat.peakRaw);
    LCD_DisplayText(DF_PEAK_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_12x12, LCD_DIS_NORMAL);

    LCD_UpdateWorkAre();
}
