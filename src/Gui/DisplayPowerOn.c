#include "includes.h"

#define CALLSIGN_MAX_CHARS  10
#define CALLSIGN_X0         92
#define CALLSIGN_STACK_STEP 6
#define CALLSIGN_GLYPH_COLS 6
#define CALLSIGN_GLYPH_ROWS 12

static void LcdSetPixel(U8 x, U8 y, U8 on)
{
    if(x >= 128 || y >= 64)
    {
        return;
    }

    if(on)
    {
        gLcdBuffer[y >> 3][x] |= (1 << (y & 7));
    }
    else
    {
        gLcdBuffer[y >> 3][x] &= ~(1 << (y & 7));
    }
}

/* Mirrors tools/callsign_layout.py's rotated_glyph_pixels() + callsign_pixels() --
   keep the two in lockstep if either changes. */
static void DrawPowerOnCallsign(void)
{
    U8 len = 0;
    U8 i;
    U8 y0;

    while(len < CALLSIGN_MAX_CHARS && powerOnMsg[len] != 0xFF && powerOnMsg[len] != 0x00)
    {
        len++;
    }

    if(len == 0)
    {
        return;
    }

    y0 = (64 - len * CALLSIGN_STACK_STEP) / 2;

    for(i = 0; i < len; i++)
    {
        U8 glyph[12];
        U8 row;

        Font_Read_6x12_ASCII(&powerOnMsg[i], glyph);

        for(row = 0; row < CALLSIGN_GLYPH_ROWS; row++)
        {
            U8 page = row >> 3;
            U8 bit = row & 7;
            U8 col;

            for(col = 0; col < CALLSIGN_GLYPH_COLS; col++)
            {
                U8 byteVal = glyph[page * CALLSIGN_GLYPH_COLS + col];

                if(byteVal & (1 << bit))
                {
                    LcdSetPixel(CALLSIGN_X0 + (CALLSIGN_GLYPH_ROWS - 1 - row),
                                y0 + i * CALLSIGN_STACK_STEP + col, 1);
                }
            }
        }
    }
}

extern void UI_DisplayPowerOn(void)
{
    SC5620_SetContpastRatio(g_radioInform.brightness);

    if(g_radioInform.OpFlag1.Bit.b0 == 0)
    {
        SC5260_DisplayArea(0,0,LOGO_HRV_SIZEX,LOGO_HRV_SIZEY,logoHrv,LCD_DIS_NORMAL);
    }
    else if(g_radioInform.OpFlag1.Bit.b0 == 1)
    {
        U8 i;
        U8 picDisBuf[17] = {0};

        memset(picDisBuf,' ',16);
        for(i=0;i<16;i++)
        {
            if(powerOnMsg[i] == 0xFF || powerOnMsg[i] == 0x00)
            {
               break;
            }
            picDisBuf[i] = powerOnMsg[i];
        }
        LCD_DisplayText(24,(64-i*4),(U8 *)picDisBuf, FONTSIZE_16x16,LCD_DIS_NORMAL);
    }
    else if(g_radioInform.OpFlag1.Bit.b0 == 2)
    {
        DisplayBatteryVol(0);
    }
    else
    {
        SC5260_DisplayArea(0,0,LOGO_HRV_SIZEX,LOGO_HRV_SIZEY,logoHrv,LCD_DIS_NORMAL);
        DrawPowerOnCallsign();
    }

    LCD_UpdateStateBar();
    LCD_UpdateWorkAre();
    LcdBackLightSwitch(LED_ON);
    //延时500ms
    DelayMs(500);
}
