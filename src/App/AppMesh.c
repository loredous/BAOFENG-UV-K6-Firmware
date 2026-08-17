#include "includes.h"

STR_MESH meshDat;
STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];

extern void Mesh_EnterMode(void)
{
    if (!MESH_ENABLED())
    {
        BeepOut(BEEP_ERROR);
        return;
    }
    DualStandbyWorkOFF();
    g_sysRunPara.sysRunMode = MODE_MESH;
    meshDat.uiScreen = MESHUI_INBOX;
    meshDat.cursor = 0;
    meshDat.unreadCnt = 0;
    DisplayMeshInbox();
}

extern void Mesh_ExitMode(void)
{
    g_sysRunPara.sysRunMode = MODE_MAIN;
    DisplayHomePage();
}

extern void KeyProcess_Mesh(U8 keyEvent)
{
    /* Tasks 8/9 flesh this out */
    if (keyEvent == KEYID_EXIT)
    {
        Mesh_ExitMode();
    }
}

/* chVfoInfo索引: 依据PublType.h switchAB注释 0:B段 1:A段 —— 上机核对! */
static U8 MeshSideIndex(U8 vfoSel)
{
    return (vfoSel == 1) ? 1 : 0;   /* 1=A -> index1, 2=B -> index0 */
}

static U8 MeshRxAllowed(void)
{
    U8 sel;

    if (!MESH_ENABLED())
    {
        return 0;
    }
    if (g_sysRunPara.sysRunMode != MODE_MAIN && g_sysRunPara.sysRunMode != MODE_MESH)
    {
        return 0;
    }
    if (g_rfState != RF_RX)
    {
        return 0;
    }
    sel = MESH_VFOSEL();
    if (sel != 0 && g_CurrentVfo != &g_ChannelVfoInfo.chVfoInfo[MeshSideIndex(sel)])
    {
        return 0;
    }
    return 1;
}

static void Mesh_StoreInbox(const STR_MESH_FRAME *f)
{
    U8 i;

    /* newest first: shift down, drop the oldest */
    for (i = MESH_INBOX_SIZE - 1; i > 0; i--)
    {
        meshInbox[i] = meshInbox[i - 1];
    }
    memcpy(meshInbox[0].origCs, f->origCs, 6);
    memcpy(meshInbox[0].relayCs, f->relayCs, 6);
    meshInbox[0].len = f->len;
    memcpy(meshInbox[0].text, f->text, f->len);
    meshInbox[0].unread = 1;
    if (meshDat.inboxCnt < MESH_INBOX_SIZE)
    {
        meshDat.inboxCnt++;
    }
    if (meshDat.unreadCnt < 99)
    {
        meshDat.unreadCnt++;
    }
}

static void Mesh_TryRelay(void) { meshDat.pendingRelay = 0; }
static void Mesh_NotifyUi(void) { }

static void Mesh_HandleRxFrame(U8 *raw)
{
    STR_MESH_FRAME f;

    if (!MeshProto_Parse(raw, &f))
    {
        return;
    }
    if (!MeshProto_DedupCheckAdd(f.origCs, f.msgId))
    {
        return;
    }

    Mesh_StoreInbox(&f);
    BeepOut(BEEP_FASTSW);
    Mesh_NotifyUi();                 /* Task 10: popup / badge / list refresh */

    /* 中继: TTL>0 且本机呼号有效 */
    if (f.ttl > 0 && MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        f.ttl--;
        memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
        meshDat.relayFrame = f;
        meshDat.pendingRelay = 1;
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);  /* 随机退避 */
    }
}

extern void MeshTask(void)
{
    U16 raw[MESH_FRAME_WORDS];
    U8  bytes[MESH_FRAME_BYTES];

    if (MeshRxAllowed())
    {
        if (meshDat.state != MESH_ARMED)
        {
            Rfic_EnterMeshMode(0);
            meshDat.state = MESH_ARMED;
        }

        if (Rfic_GetFskRxFlag())
        {
            if (Rfic_ReadMeshData(raw))
            {
                MeshProto_WordsToBytes(raw, bytes);
                Mesh_HandleRxFrame(bytes);
            }
            Rfic_EnterMeshMode(0);   /* 清FIFO重新武装 */
        }

        if (meshDat.pendingRelay && meshDat.backoffTime == 0)
        {
            Mesh_TryRelay();         /* Task 7 */
        }
    }
    else if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
    }
}
