#include "includes.h"

/* 阅读界面: 标题行 + 3行正文, 行距12像素 (见DisplayMeshRead()内的几何说明) */
#define MESHREAD_Y0   12
#define MESHREAD_DY   12

extern void DisplayMeshInbox(void)
{
    U8 row, idx, y, n, csLen;
    char line[24];

    LCD_ClearWorkArea();
    if (meshDat.inboxCnt == 0)
    {
        LCD_DisplayText(30, 25, (U8 *)"NO MESSAGES", FONTSIZE_12x12, LCD_DIS_NORMAL);
        LCD_UpdateWorkAre();
        return;
    }

    /* 3行窗口, 光标行反显 */
    for (row = 0; row < 3; row++)
    {
        idx = (meshDat.cursor / 3) * 3 + row;
        if (idx >= meshDat.inboxCnt)
        {
            break;
        }
        y = 17 + row * 13;

        /* preview: unread marker + 6-char callsign + space + up to 10 chars of text,
           built with explicit memcpy/length math (not sprintf precision + a hand
           rolled truncation index) so the bound on `line` (24 bytes) is obvious. */
        line[0] = meshInbox[idx].unread ? '*' : ' ';
        csLen = 6;
        memcpy(&line[1], meshInbox[idx].origCs, csLen);
        line[1 + csLen] = ' ';
        n = (meshInbox[idx].len > 10) ? 10 : meshInbox[idx].len;
        memcpy(&line[1 + csLen + 1], meshInbox[idx].text, n);
        line[1 + csLen + 1 + n] = 0;

        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12,
                        (idx == meshDat.cursor) ? LCD_DIS_INVERT : LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}

extern void DisplayMeshRead(void)
{
    STR_MESH_MSG *m = &meshInbox[meshDat.cursor];
    char line[24];
    U8 i, y, n, csLen;

    LCD_ClearWorkArea();
    csLen = 6;
    if (memcmp(m->origCs, m->relayCs, 6) == 0)
    {
        memcpy(line, m->origCs, csLen);
        line[csLen] = ':';
        line[csLen + 1] = 0;
    }
    else
    {
        memcpy(line, m->origCs, csLen);
        memcpy(&line[csLen], " via ", 5);
        memcpy(&line[csLen + 5], m->relayCs, csLen);
        line[csLen + 5 + csLen] = 0;
    }
    LCD_DisplayText(MESHREAD_Y0, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);

    /* 正文按20字符宽换行, 3行×20 >= 48字符正文全部可见。
       工作区是第1~7页(y=8..63)共56行, 4行12像素正好排下: 首行y=12,
       末行y=48时最后一个像素落在y=59。y再大(如56)会让SC5260_DisplayArea()
       的第二次半页写落到gLcdBuffer[8], 越界。 */
    for (i = 0; i < 3 && i * 20 < m->len; i++)
    {
        n = (U8)((m->len - i * 20) > 20 ? 20 : (m->len - i * 20));
        memcpy(line, &m->text[i * 20], n);
        line[n] = 0;
        y = (U8)(MESHREAD_Y0 + (i + 1) * MESHREAD_DY);
        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}

extern void DisplayMeshCompose(void)
{
    char line[24];
    U8 i, y, start;

    LCD_ClearWorkArea();
    sprintf(line, "MSG %d/%d", meshDat.composeLen, MESH_TEXT_MAX);
    LCD_DisplayText(17, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);

    /* 显示末尾两行, 光标为下划线 */
    start = (meshDat.composeLen > 40) ? (U8)(meshDat.composeLen - 40) : 0;
    for (i = 0; i < 2; i++)
    {
        U8 off = (U8)(start + i * 20);
        U8 n = 0;
        while (n < 20 && off + n < meshDat.composeLen)
        {
            line[n] = meshDat.composeBuf[off + n];
            n++;
        }
        if (off + n == meshDat.composeLen && n < 20)
        {
            line[n++] = '_';
        }
        line[n] = 0;
        y = 30 + i * 13;
        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}

extern void DisplayMeshResult(const char *msg)
{
    LCD_ClearWorkArea();
    LCD_DisplayText(30, 40, (U8 *)msg, FONTSIZE_12x12, LCD_DIS_NORMAL);
    LCD_UpdateWorkAre();
}

extern void DisplayMeshPopup(void)
{
    STR_MESH_MSG *m = &meshInbox[0];
    char line[24];
    U8 n;

    LCD_ClearWorkArea();
    sprintf(line, "MSG %.6s:", m->origCs);
    LCD_DisplayText(17, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    n = (m->len > 20) ? 20 : m->len;
    memcpy(line, m->text, n);
    line[n] = 0;
    LCD_DisplayText(30, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    if (m->len > 20)
    {
        LCD_DisplayText(43, 2, (U8 *)"...", FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    LCD_UpdateWorkAre();
}
