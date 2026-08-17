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

extern void MeshTask(void)
{
    /* Task 6 fleshes this out */
}
