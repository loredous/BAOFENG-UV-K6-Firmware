#include "includes.h"

extern void DisplayMeshInbox(void)
{
    LCD_ClearWorkArea();
    LCD_DisplayText(17, 34, (U8 *)"MESH", FONTSIZE_16x16, LCD_DIS_NORMAL);
    LCD_UpdateWorkAre();
}

extern void DisplayMeshRead(void)    { }
extern void DisplayMeshCompose(void) { }
extern void DisplayMeshPopup(void)   { }
