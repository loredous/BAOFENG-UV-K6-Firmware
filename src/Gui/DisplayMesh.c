#include "includes.h"

/* Read screen: title line + 3 lines of body text, 12px line spacing (see the geometry note inside DisplayMeshRead()) */
#define MESHREAD_Y0   12
#define MESHREAD_DY   12

extern void DisplayMeshInbox(void)
{
    U8 row, idx, y, n, csLen;
    char line[24];

    LCD_ClearWorkArea();
    if (meshDat.inboxCnt == 0)
    {
        LCD_DisplayText(26, 25, (U8 *)"NO MESSAGES", FONTSIZE_12x12, LCD_DIS_NORMAL);
        DisplayMeshHint("* MSG  # BEACON");
        LCD_UpdateWorkAre();
        return;
    }

    /* 3-line window (y=14/26/38), cursor row inverted; y=50 reserved for the action hint */
    for (row = 0; row < 3; row++)
    {
        idx = (meshDat.cursor / 3) * 3 + row;
        if (idx >= meshDat.inboxCnt)
        {
            break;
        }
        y = 14 + row * 12;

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
    DisplayMeshHint("* MSG  # BEACON");
    LCD_UpdateWorkAre();
}

/* Age formatting: compact to at most 3 chars so a full row (6-char callsign +
   space + 9-char freq + space + age) stays within the ~20-char single-line
   budget the inbox preview already works within. Hours are capped at 99. */
static void MeshBeaconAgeStr(char *out, U32 ageSec)
{
    if (ageSec < 60)
    {
        sprintf(out, "%lus", (unsigned long)ageSec);
    }
    else if (ageSec < 3600)
    {
        sprintf(out, "%lum", (unsigned long)(ageSec / 60));
    }
    else
    {
        U32 hours = ageSec / 3600;
        if (hours > 99) hours = 99;
        sprintf(out, "%luh", (unsigned long)hours);
    }
}

extern void DisplayMeshBeacons(void)
{
    U8 row, idx, y;
    char line[32];
    char ageStr[4];
    U32 ageSec;

    LCD_ClearWorkArea();
    if (meshBeaconCnt == 0)
    {
        LCD_DisplayText(26, 20, (U8 *)"NO BEACONS", FONTSIZE_12x12, LCD_DIS_NORMAL);
        DisplayMeshHint("EXIT TO INBOX");
        LCD_UpdateWorkAre();
        return;
    }

    for (row = 0; row < 3; row++)
    {
        idx = (U8)((meshDat.beaconCursor / 3) * 3 + row);
        if (idx >= meshBeaconCnt)
        {
            break;
        }
        y = (U8)(14 + row * 12);

        ageSec = (meshDat.uptimeHalfSec - meshBeacons[idx].heardAtHalfSec) / 2;
        MeshBeaconAgeStr(ageStr, ageSec);

        sprintf(line, "%.6s %03lu.%05lu %s",
                meshBeacons[idx].origCs,
                (unsigned long)(meshBeacons[idx].freq / 100000),
                (unsigned long)(meshBeacons[idx].freq % 100000),
                ageStr);

        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12,
                        (idx == meshDat.beaconCursor) ? LCD_DIS_INVERT : LCD_DIS_NORMAL);
    }
    DisplayMeshHint("EXIT TO INBOX");
    LCD_UpdateWorkAre();
}

extern void DisplayMeshRead(void)
{
    STR_MESH_MSG *m = &meshInbox[meshDat.cursor];
    char line[24];
    U8 i, y, n, csLen;
    U16 off;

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

    /* Body wraps at MESHREAD_ROW_CHARS chars/row, MESHREAD_ROWS rows visible at a time,
       scrolled by meshDat.readScroll (rows) via the UP/DOWN keys -- see Mesh_ReadMaxScroll().
       The work area is pages 1..7 (y = 8..63), 56 rows, which fits exactly four
       12-px rows: header at y=12, last body row at y=48 (last pixel y=59). Any
       lower (e.g. y=56) makes SC5260_DisplayArea()'s second half-page write land
       in gLcdBuffer[8] — out of bounds. */
    for (i = 0; i < MESHREAD_ROWS && (U16)(meshDat.readScroll + i) * MESHREAD_ROW_CHARS < m->len; i++)
    {
        off = (U16)(meshDat.readScroll + i) * MESHREAD_ROW_CHARS;
        n = (U8)((m->len - off) > MESHREAD_ROW_CHARS ? MESHREAD_ROW_CHARS : (m->len - off));
        memcpy(line, &m->text[off], n);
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
    LCD_DisplayText(14, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);

    /* Show the last two 20-char rows of the buffer with '_' as the cursor;
       rows at y=26/38, hint row at y=50 (see DisplayMeshHint). */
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
        y = 26 + i * 12;
        LCD_DisplayText(y, 2, (U8 *)line, FONTSIZE_12x12, LCD_DIS_NORMAL);
    }
    DisplayMeshHint("MENU TO SEND");
    LCD_UpdateWorkAre();
}

/* One-line key hint on the bottom row of the work area (y=50: base page 6 with a
   guarded spill into page 7 — the lowest row a 12-px glyph fits without touching
   gLcdBuffer[8]). Right-aligned assuming 6-px ASCII glyphs; caller flushes. */
extern void DisplayMeshHint(const char *hint)
{
    U8 len = (U8)strlen(hint);
    U8 x = (len * 6 < 126) ? (U8)(126 - len * 6) : 0;

    LCD_DisplayText(50, x, (U8 *)hint, FONTSIZE_12x12, LCD_DIS_NORMAL);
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
