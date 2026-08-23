#include "includes.h"

/* DisplayCurFreq() draws ~7 bold 12x13 digits/dot (~85px) plus a smaller
   6x7 sub-kHz suffix (~14px) starting at DF_FREQ_X, so DF_FREQ_X is kept
   low enough that the ~99px-wide frequency text clears DF_BAR_X with a
   few pixels of margin. */
#define DF_FREQ_X       2
#define DF_FREQ_Y       10

#define DF_BAR_X        108
#define DF_BAR_Y        8
#define DF_BAR_WIDTH    12
#define DF_BAR_HEIGHT   52

/* Row budget for the work area (rows 8-63). gLcdBuffer is 8 pages of 8 rows,
   so no draw may reach row 64: LCD_DisplayText() renders a 12x12 cell as two
   SC5260_DisplaySmallArea() passes at posY and posY+8, and a 16x16 cell as two
   passes at posY and posY+8 (the third pass has wide==0 and returns), so the
   last touched row is posY+11 / posY+15 respectively. Hence 12x12 needs
   posY <= 52 and 16x16 needs posY <= 48.
     freq  (12x13 bold) rows 10-22
     sens  (12x12)      rows 24-35
     value (16x16)      rows 36-51
     peak  (12x12)      rows 52-63  */
#define DF_SENS_Y       24
#define DF_VALUE_Y      36
#define DF_PEAK_Y       52
#define DF_TEXT_X       4

extern void DisplayDf(void)
{
    char buf[24];
    U8 rawRssi;
    U8 fillPx;

    LCD_ClearWorkArea();

    DisplayCurFreq(DF_FREQ_X, DF_FREQ_Y, g_CurrentVfo->rx->frequency);

    /* rendering only: the RSSI sample comes from DfTask(), never from a read here */
    rawRssi = dfDat.liveRaw;

    /* meter outline, then a proportional fill anchored to the bottom */
    LCD_DrawRectangle(DF_BAR_Y, DF_BAR_X, DF_BAR_WIDTH, DF_BAR_HEIGHT, 0);
    fillPx = DfLogic_BarFillPx(rawRssi, DF_BAR_HEIGHT - 2);
    if (fillPx > 0)
    {
        LCD_DrawRectangle(DF_BAR_Y + (DF_BAR_HEIGHT - 1) - fillPx, DF_BAR_X + 1, DF_BAR_WIDTH - 2, fillPx, 1);
    }

    /* SENS now labels the real RX gain step (see DfLogic.h) rather than a
       display-only multiplier, so the live/peak readings below are the raw
       RSSI Rfic_GetRssiVal() reports at that gain - no separate scaling. */
    sprintf(buf, "SENS %s", DfSensLabel[dfDat.sensitivityIdx]);
    LCD_DisplayText(DF_SENS_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_12x12, LCD_DIS_NORMAL);

    sprintf(buf, "%u", rawRssi);
    LCD_DisplayText(DF_VALUE_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_16x16, LCD_DIS_NORMAL);

    sprintf(buf, "PK %u", dfDat.peakRaw);
    LCD_DisplayText(DF_PEAK_Y, DF_TEXT_X, (U8 *)buf, FONTSIZE_12x12, LCD_DIS_NORMAL);

    LCD_UpdateWorkAre();
}
