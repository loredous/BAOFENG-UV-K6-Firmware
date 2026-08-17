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
    ExitAllFunction(0);         /* 先拆除当前模式(FM/菜单/天气/秒表/搜索), 避免叠加运行 */
    DualStandbyWorkOFF();
    meshDat.popupTime = 0;      /* 防御性清理: 避免残留的主界面弹窗计时在此后异常触发 */
    meshDat.pendingRelay = 0;   /* 丢弃进入时仍未发出的中继 */
    g_sysRunPara.sysRunMode = MODE_MESH;
    meshDat.uiScreen = MESHUI_INBOX;
    meshDat.cursor = 0;
    /* 未读计数不在此清零: 逐条打开消息时递减, 与列表中的'*'标记保持一致 */
    DisplayMeshInbox();
}

extern void Mesh_ExitMode(void)
{
    meshDat.popupTime = 0;      /* 避免遗留的SENT弹窗计时误触主界面弹窗关闭键 */
    g_sysRunPara.sysRunMode = MODE_MAIN;
    DisplayHomePage();
}

extern void KeyProcess_Mesh(U8 keyEvent)
{
    if (meshDat.uiScreen == MESHUI_COMPOSE)
    {
        KeyProcess_MeshCompose(keyEvent);   /* Task 9 */
        return;
    }

    switch (keyEvent)
    {
        case KEYID_UP:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor > 0)
            {
                meshDat.cursor--;
                DisplayMeshInbox();
            }
            break;
        case KEYID_DOWN:
            if (meshDat.uiScreen == MESHUI_INBOX && meshDat.cursor + 1 < meshDat.inboxCnt)
            {
                meshDat.cursor++;
                DisplayMeshInbox();
            }
            break;
        case KEYID_MENU:
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                if (meshDat.inboxCnt != 0)
                {
                    if (meshInbox[meshDat.cursor].unread)
                    {
                        meshInbox[meshDat.cursor].unread = 0;
                        if (meshDat.unreadCnt) meshDat.unreadCnt--;
                    }
                    meshDat.uiScreen = MESHUI_READ;
                    DisplayMeshRead();
                }
            }
            break;
        case KEYID_STAR:                     /* * = 新建消息 */
            if (meshDat.uiScreen == MESHUI_INBOX)
            {
                Mesh_ComposeStart();         /* Task 9 */
            }
            break;
        case KEYID_EXIT:
            if (meshDat.uiScreen == MESHUI_READ)
            {
                meshDat.uiScreen = MESHUI_INBOX;
                DisplayMeshInbox();
            }
            else
            {
                Mesh_ExitMode();
            }
            break;
        default:
            break;
    }
}

/* 键序: 与手机九宫格一致; 0=空格, *提供标点 */
static const char * const tapTable[10] =
{
    " 0", "1", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9"
};
static const char tapPunct[] = ".,?!/-+";

#define COMPOSE_TAP_MS  2000
#define MESH_RELAY_DEADLINE_MS  3000    /* 中继排队后的最长存活时间 */

extern void Mesh_ComposeStart(void)
{
    if (!MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        DisplayMeshResult("SET CALLSIGN");
        BeepOut(BEEP_ERROR);
        return;
    }
    meshDat.uiScreen = MESHUI_COMPOSE;
    meshDat.composeLen = 0;
    meshDat.composeLastKey = 0xFF;
    meshDat.composeTapIdx = 0;
    meshDat.composeTapTime = 0;
    DisplayMeshCompose();
}

static void ComposeCommitPending(void)
{
    meshDat.composeLastKey = 0xFF;
    meshDat.composeTapTime = 0;
}

static void ComposeTap(U8 key, const char *set)
{
    U8 setLen = (U8)strlen(set);

    if (meshDat.composeLastKey == key && meshDat.composeTapTime != 0 && meshDat.composeLen != 0)
    {
        /* 同键连按: 在原位循环字符 */
        meshDat.composeTapIdx = (U8)((meshDat.composeTapIdx + 1) % setLen);
        meshDat.composeBuf[meshDat.composeLen - 1] = set[meshDat.composeTapIdx];
    }
    else
    {
        if (meshDat.composeLen >= MESH_TEXT_MAX)
        {
            BeepOut(BEEP_ERROR);
            return;
        }
        meshDat.composeTapIdx = 0;
        meshDat.composeBuf[meshDat.composeLen++] = set[0];
        meshDat.composeLastKey = key;
    }
    meshDat.composeTapTime = COMPOSE_TAP_MS;
    DisplayMeshCompose();
}

extern void KeyProcess_MeshCompose(U8 keyEvent)
{
    switch (keyEvent)
    {
        case KEYID_0: case KEYID_1: case KEYID_2: case KEYID_3: case KEYID_4:
        case KEYID_5: case KEYID_6: case KEYID_7: case KEYID_8: case KEYID_9:
            ComposeTap(keyEvent, tapTable[keyEvent - KEYID_0]);
            break;
        case KEYID_STAR:
            ComposeTap(keyEvent, tapPunct);
            break;
        case KEYID_WELL:                        /* # = 退格 */
            ComposeCommitPending();
            if (meshDat.composeLen != 0)
            {
                meshDat.composeLen--;
                DisplayMeshCompose();
            }
            break;
        case KEYID_MENU:                        /* 发送 */
            ComposeCommitPending();
            if (meshDat.composeLen == 0)
            {
                BeepOut(BEEP_ERROR);
                break;
            }
            switch (Mesh_SendText(meshDat.composeBuf, meshDat.composeLen))
            {
                case MESH_TX_OK:
                    DisplayMeshResult("SENT");
                    meshDat.uiScreen = MESHUI_INBOX;
                    meshDat.popupTime = 1000;   /* 短暂显示SENT后由MeshTask刷回 */
                    break;
                case MESH_TX_REFUSED:           /* 频段禁发/txForbid: 重试无用 */
                    DisplayMeshResult("TX DISABLED");
                    BeepOut(BEEP_ERROR);        /* 停留在编辑器 */
                    break;
                default:                        /* MESH_TX_BUSY: 信道忙, 可重试 */
                    DisplayMeshResult("BUSY");
                    BeepOut(BEEP_ERROR);        /* 停留在编辑器 */
                    break;
            }
            break;
        case KEYID_EXIT:
            ComposeCommitPending();
            meshDat.uiScreen = MESHUI_INBOX;
            DisplayMeshInbox();
            break;
        default:
            break;
    }
}

/* chVfoInfo索引: 实机验证 index0 = A段, index1 = B段。
   注意 PublType.h 中 switchAB 的注释 "0:B段 1:A段" 与实际相反, 勿以其为准。 */
static U8 MeshSideIndex(U8 vfoSel)
{
    return (vfoSel == 1) ? 0 : 1;   /* 1=A -> index0, 2=B -> index1 (实机验证) */
}

/* MESH VFO生效索引: ACTIVE(0)跟随switchAB, A/B固定一侧。收发共用同一侧 */
static U8 MeshSideIndexCfg(void)
{
    U8 sel = MESH_VFOSEL();

    return (sel == 0) ? g_ChannelVfoInfo.switchAB : MeshSideIndex(sel);
}

/* 把工作侧整体切到idx: g_CurrentVfo/dualAB/当前信道号保持一致 */
static void MeshSideSelect(U8 idx)
{
    g_ChannelVfoInfo.switchAB = idx;
    g_ChannelVfoInfo.dualAB = idx;
    g_CurrentVfo = &g_ChannelVfoInfo.chVfoInfo[idx];
    g_ChannelVfoInfo.currentChannelNum = g_ChannelVfoInfo.channelNum[idx];
}

static U8 MeshRxAllowed(void)
{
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
    if (g_rfRxState == RX_READY)
    {
        /* RX_READY means RF_RxTask() hasn't run Rfic_ConfigRxMode() for the
           current pass yet (e.g. immediately after a TX_STOP->RF_RX flip);
           arming now would leave meshDat.state==MESH_ARMED without the RFIC
           actually reconfigured for RX -> armed-but-deaf. Wait one more pass. */
        return 0;
    }
    /* ACTIVE时跟随switchAB, A/B时锁定该侧: 双守把g_CurrentVfo指向另一侧的
       轮询窗口内不接收, 避免在错误的一侧武装FSK解调 */
    if (g_CurrentVfo != &g_ChannelVfoInfo.chVfoInfo[MeshSideIndexCfg()])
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

static U8 MeshChannelBusy(void)
{
    /* 静噪级别0时GetSQLinkState恒为TRUE, 此时跳过忙检测 */
    if (g_radioInform.sqlLevel == 0)
    {
        return 0;
    }
    return Rfic_GetSQLinkState() ? 1 : 0;
}

/* 返回值: MESH_TX_OK / MESH_TX_BUSY(可恢复,信道忙) / MESH_TX_REFUSED(持久性拒发,
   频段禁发/txForbid,不应重试) —— 调用方必须区分对待 */
static U8 Mesh_TxFrame(const STR_MESH_FRAME *f)
{
    U8  bytes[MESH_FRAME_BYTES];
    U16 words[MESH_FRAME_WORDS];
    U16 waitMs;
    U8  savedSwitchAB;
    U8  result;

    MeshProto_Build(bytes, f);
    MeshProto_BytesToWords(bytes, words);

    DualStandbyWorkOFF();

    /* MESH VFO选定的一侧同时用于收和发。Radio_EnterTxMode()内部会再调一次
       DualStandbyWorkOFF() -> DualChannelSwitch2Main(), 后者按switchAB重置
       g_CurrentVfo, 所以只改指针会被覆盖: 这里整体临时切换工作侧, 使发射
       频率合法性检查、RFIC配置与功放频段选择都作用于真正发射的那一侧。
       无论走哪条出口都在done处还原(单一还原点)。 */
    savedSwitchAB = g_ChannelVfoInfo.switchAB;
    MeshSideSelect(MeshSideIndexCfg());

    if (MeshChannelBusy())                        /* 采样的是即将发射的那一侧 */
    {
        /* 信道忙, 本次不发射: 不拆除FSK/不RxReset(), 避免每次退避重试都打断
           正在进行的通话音频(见done处的result判断) */
        result = MESH_TX_BUSY;
        goto done;
    }

    if (meshDat.state == MESH_ARMED)
    {
        Rfic_ExitFSKMode();
        meshDat.state = MESH_IDLE;
    }

    meshDat.txInProgress = 1;     /* 抑制RF_TxTask() TX_READY分支的ANI/呼号音突发 */
    Radio_EnterTxMode();                          /* 含发射频率合法性检查 */
    if (g_rfState != RF_TX)
    {
        meshDat.txInProgress = 0;
        result = MESH_TX_REFUSED;                 /* 发射被禁止(频段/txForbid), 不重试 */
        goto done;
    }

    /* Radio_EnterTxMode()仅同步设置g_rfState/置位g_rfTxState=TX_READY;
       真正切换RFIC到发射态(频率合成器/PA使能)在RF_TxTask()的TX_READY分支,
       该分支正常情况下由调度器周期性调用RF_Task()驱动。Mesh_TxFrame()是
       单次阻塞调用,不会自然经历下一轮调度, 因此这里显式驱动一次, 确保
       写FSK帧前PA已经真正上电 (对应任务简报中的轮询兜底方案)。 */
    for (waitMs = 0; waitMs < 100 && g_rfTxState == TX_READY; waitMs++)
    {
        RF_Task();
        DelayMs(1);
    }

    Rfic_SetScramble(0, g_CurrentVfo->tx->frequency);   /* 法规: 禁用扰频 */
    DelayMs(60);                                  /* 发射链路建立 */

    Rfic_EnterMeshMode(1);
    Rfic_MeshTransmit(words);
    Rfic_ExitFSKMode();

    /* 参照AppAlarm.c的发射拆除顺序 */
    Rfic_SetPA(0);
    Rfic_RxTxOnOffSetup(RFIC_IDLE);
    RF_PowerSet(g_ChannelVfoInfo.BandFlag, PWR_OFF);
    g_rfTxState = TX_STOP;
    meshDat.txInProgress = 0;
    result = MESH_TX_OK;

done:
    MeshSideSelect(savedSwitchAB);                /* 还原用户所在的工作侧: 所有出口都要走 */
    if (result != MESH_TX_BUSY)
    {
        RxReset();                                /* 信道忙时跳过: 未改动RFIC状态, 无需重配 */
    }
    return result;
}

static void Mesh_TryRelay(void)
{
    U8 result = Mesh_TxFrame(&meshDat.relayFrame);

    if (result == MESH_TX_BUSY)
    {
        /* 信道忙: 可恢复, 重新退避 */
        meshDat.backoffTime = 200 + (U16)(SysTick->VAL % 600);
    }
    else
    {
        /* OK或REFUSED均不再重试: REFUSED是持久性的(频段/txForbid),
           无限重试只会导致WaitPttRelease()反复触发蜂鸣 */
        meshDat.pendingRelay = 0;
    }
}

extern U8 Mesh_SendText(const U8 *text, U8 len)
{
    STR_MESH_FRAME f;

    if (!MESH_ENABLED() || text == 0 || len == 0)
    {
        return MESH_TX_REFUSED;                   /* 功能关闭或无正文: 不可重试 */
    }
    if (!MeshProto_CallsignValid(g_radioInform.meshCallsign))
    {
        return MESH_TX_REFUSED;                   /* 呼号未设置: 不可重试 */
    }
    memset(&f, 0, sizeof(f));
    f.ttl = MESH_TTL();
    f.msgType = 0;
    memcpy(f.origCs, g_radioInform.meshCallsign, 6);
    memcpy(f.relayCs, g_radioInform.meshCallsign, 6);
    f.msgId = ++meshDat.msgIdCtr;
    f.len = (len > MESH_TEXT_MAX) ? MESH_TEXT_MAX : len;
    memcpy(f.text, text, f.len);
    MeshProto_DedupCheckAdd(f.origCs, f.msgId);   /* 勿中继自己的回声 */
    return Mesh_TxFrame(&f);                      /* MESH_TX_OK/BUSY/REFUSED原样上报 */
}

static void Mesh_NotifyUi(void)
{
    if (g_sysRunPara.sysRunMode == MODE_MESH)
    {
        if (meshDat.uiScreen == MESHUI_INBOX)
        {
            DisplayMeshInbox();
        }
        return;
    }
    if (g_sysRunPara.sysRunMode == MODE_MAIN)
    {
        DisplayMeshPopup();
        meshDat.popupTime = 5000;
    }
    DisplayStateBar();          /* 重新绘制并推送状态栏, 刷新未读角标 */
}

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
        meshDat.relayDeadline = MESH_RELAY_DEADLINE_MS;         /* 超时未发出即丢弃 */
    }
}

extern void MeshTask(void)
{
    U16 raw[MESH_FRAME_WORDS];
    U8  bytes[MESH_FRAME_BYTES];

    /* SENT弹窗计时结束: popupTime由SysTickHandler递减到1的那一次触发一次性
       重绘, 覆盖掉RF_TxTask() TX_STOP分支在SENT弹出后一拍调用的
       DisplayHomePage()留下的画面。仅限MODE_MESH, 避免与Task 10的MODE_MAIN
       popupTime钩子冲突。 */
    if (meshDat.popupTime == 1 && g_sysRunPara.sysRunMode == MODE_MESH)
    {
        meshDat.popupTime = 0;
        if (meshDat.uiScreen == MESHUI_INBOX)
        {//期间用户可能已经进了别的网格画面, 不要抢画
            DisplayMeshInbox();
        }
    }

    /* Task 10: 主界面弹窗超时(5s)后自动关闭, 与上面的MODE_MESH钩子按模式互斥 */
    if (meshDat.popupTime == 1 && g_sysRunPara.sysRunMode == MODE_MAIN)
    {
        meshDat.popupTime = 0;
        DisplayHomePage();
    }

    /* 排队的中继超时未发出(信道长期忙/长时间离开可发送状态): 丢弃, 不再堆积 */
    if (meshDat.pendingRelay && meshDat.relayDeadline == 0)
    {
        meshDat.pendingRelay = 0;
    }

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
        meshDat.pendingRelay = 0;   /* 已撤防(含MESH关闭): 丢弃待发中继 */
    }
}
