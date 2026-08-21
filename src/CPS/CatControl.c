#include "includes.h"

// CAT command frame start character; does not collide with the CPS handshake string "PROGRAMBF-K6PROU"
#define CAT_SYNC_CHAR   '$'
#define CAT_BUF_LEN     16

static U8 catRxBuf[CAT_BUF_LEN];
static U8 catRxLen;
static U8 catCollecting;
static U8 catLineReady;
static U8 catMeshDebugEn;   // 0 (default) = mesh RX debug bytes ('0'/'c'/'R'/'T') suppressed; set via "$D1"

/*********************************************************************
* Function: CatUartRxByte
* Description: Collects a CAT command line byte-by-byte from the USART1 interrupt;
*              bytes that are not part of a CAT frame are handed back to the CPS handler
* Params: rxData: byte received on the serial port
* Returns: TRUE if the byte was consumed by the CAT protocol, FALSE to hand it to the CPS handshake detector
***********************************************************************/
extern Boolean CatUartRxByte(U8 rxData)
{
    if(!catCollecting)
    {
        if(rxData != CAT_SYNC_CHAR || catLineReady)
        {
            return FALSE;
        }
        catCollecting = 1;
        catRxLen = 0;
        return TRUE;
    }

    if(rxData == '\r' || rxData == '\n')
    {
        catCollecting = 0;
        if(catRxLen > 0)
        {
            catRxBuf[catRxLen] = 0;
            catLineReady = 1;
        }
        return TRUE;
    }

    if(catRxLen < (CAT_BUF_LEN - 1))
    {
        catRxBuf[catRxLen++] = rxData;
    }
    else
    {// line too long, discard
        catCollecting = 0;
    }

    return TRUE;
}

static void CatSendStr(U8 *str)
{
    while(*str)
    {
        uartSendChar(*str++);
    }
}

static U32 CatParseU32(U8 *str)
{
    U32 val = 0;

    while(*str >= '0' && *str <= '9')
    {
        val = val * 10 + (*str - '0');
        str++;
    }

    return val;
}

static void CatFormatU32(U32 val, U8 *dest)
{
    U8 tmp[10];
    U8 i = 0;
    U8 j = 0;

    if(val == 0)
    {
        dest[0] = '0';
        dest[1] = 0;
        return;
    }

    while(val > 0 && i < 10)
    {
        tmp[i++] = (val % 10) + '0';
        val /= 10;
    }

    while(i > 0)
    {
        dest[j++] = tmp[--i];
    }
    dest[j] = 0;
}

// Reads 'A'/'B' as a VFO side selector into *side; returns TRUE and advances nothing itself
// (caller advances the line pointer) if c was a valid selector, FALSE otherwise.
static Boolean CatParseSide(U8 c, U8 *side)
{
    if(c == 'A')
    {
        *side = 0;
        return TRUE;
    }
    if(c == 'B')
    {
        *side = 1;
        return TRUE;
    }
    return FALSE;
}

static void CatSendFreq(U8 side)
{
    U8 str[12];

    // Read the requested side directly out of chVfoInfo[] rather than through g_CurrentVfo --
    // dual-watch can repoint g_CurrentVfo to the other side between commands, which would
    // otherwise desync get from the side that set() just wrote.
    // Frequencies are stored internally in 10Hz units; the CAT protocol trades in whole Hz.
    CatFormatU32(g_ChannelVfoInfo.chVfoInfo[side].freqRx.frequency * 10, str);
    CatSendStr(str);
    CatSendStr((U8 *)"\r\n");
}

static void CatSetFreq(U8 side, U32 freq10Hz)
{
    U8 origSide;

    if(g_ChannelVfoInfo.chVfoInfo[side].chVfoMode != VFO_MODE)
    {
        CatSendStr((U8 *)"ERR\r\n");
        return;
    }

    if(!CheckFreqInRange(freq10Hz))
    {
        CatSendStr((U8 *)"ERR\r\n");
        return;
    }

    DualStandbyWorkOFF();

    // CalculateVfoTxFreq()/VfoFreqSave()/Radio_ReverseOff() all operate implicitly on
    // g_ChannelVfoInfo.switchAB, so setting a non-active side temporarily points switchAB
    // at it for these calls, then restores it -- the active side never visibly changes.
    origSide = g_ChannelVfoInfo.switchAB;
    g_ChannelVfoInfo.switchAB = side;

    Radio_ReverseOff();
    g_ChannelVfoInfo.chVfoInfo[side].freqRx.frequency = freq10Hz;
    CalculateVfoTxFreq();
    VfoFreqSave();

    g_ChannelVfoInfo.switchAB = origSide;

    RxReset();
    DisplayRadioHome();

    CatSendStr((U8 *)"OK\r\n");
}

static void CatSendPower(U8 side)
{
    U8 str[2];

    str[0] = (g_ChannelVfoInfo.chVfoInfo[side].txPower == 0) ? '0' : '1';
    str[1] = 0;
    CatSendStr(str);
    CatSendStr((U8 *)"\r\n");
}

static void CatSetPower(U8 side, U8 value)
{
    if(value > 1)
    {
        CatSendStr((U8 *)"ERR\r\n");
        return;
    }

    DualStandbyWorkOFF();

    g_ChannelVfoInfo.chVfoInfo[side].txPower = value;

    // Per-channel/VFO settings must land in both the decoded copy above and the matching
    // raw flash record. The scramble code lives in the high nibble of the raw txPower byte
    // (see ChannleVfoDataInit in Radio.c), so preserve it and only replace the power bit.
    if(g_ChannelVfoInfo.chVfoInfo[side].chVfoMode == CHAN_MODE)
    {
        g_ChannelVfoInfo.channelInfo[side].txPower = (g_ChannelVfoInfo.channelInfo[side].txPower & 0xF0) | value;
        Flash_SaveChannelData(g_ChannelVfoInfo.channelNum[side], (U8 *)&g_ChannelVfoInfo.channelInfo[side].rxFreq, g_ChannelVfoInfo.chVfoInfo[side].channelName);
    }
    else
    {
        g_ChannelVfoInfo.vfoInfo[side].txPower = (g_ChannelVfoInfo.vfoInfo[side].txPower & 0xF0) | value;
        Flash_SaveVfoData(side);
    }

    RxReset();
    DisplayRadioHome();

    CatSendStr((U8 *)"OK\r\n");
}

static void CatSendMeshDebug(void)
{
    CatSendStr(catMeshDebugEn ? (U8 *)"1\r\n" : (U8 *)"0\r\n");
}

static void CatSetMeshDebug(U8 value)
{
    if(value > 1)
    {
        CatSendStr((U8 *)"ERR\r\n");
        return;
    }

    catMeshDebugEn = value;
    CatSendStr((U8 *)"OK\r\n");
}

static void CatSendActiveVfo(void)
{
    CatSendStr(g_ChannelVfoInfo.switchAB == 0 ? (U8 *)"A\r\n" : (U8 *)"B\r\n");
}

static void CatSetActiveVfo(U8 side)
{
    if(g_ChannelVfoInfo.switchAB != side)
    {
        Radio_SwitchAOrB();
    }
    CatSendStr((U8 *)"OK\r\n");
}

static void CatProcessLine(U8 *line)
{
    U8 *arg;
    U8 side;

    switch(line[0])
    {
        case 'F':
            arg = &line[1];
            side = g_ChannelVfoInfo.switchAB;
            if(CatParseSide(arg[0], &side))
            {
                arg++;
            }
            if(arg[0] == 0)
            {
                CatSendFreq(side);
            }
            else
            {
                CatSetFreq(side, CatParseU32(arg) / 10);
            }
            break;
        case 'P':
            arg = &line[1];
            side = g_ChannelVfoInfo.switchAB;
            if(CatParseSide(arg[0], &side))
            {
                arg++;
            }
            if(arg[0] == 0)
            {
                CatSendPower(side);
            }
            else if((arg[0] == '0' || arg[0] == '1') && arg[1] == 0)
            {
                CatSetPower(side, arg[0] - '0');
            }
            else
            {
                CatSendStr((U8 *)"ERR\r\n");
            }
            break;
        case 'V':
            arg = &line[1];
            if(arg[0] == 0)
            {
                CatSendActiveVfo();
            }
            else if((arg[0] == 'A' || arg[0] == 'B') && arg[1] == 0)
            {
                CatSetActiveVfo(arg[0] == 'A' ? 0 : 1);
            }
            else
            {
                CatSendStr((U8 *)"ERR\r\n");
            }
            break;
        case 'D':
            arg = &line[1];
            if(arg[0] == 0)
            {
                CatSendMeshDebug();
            }
            else if((arg[0] == '0' || arg[0] == '1') && arg[1] == 0)
            {
                CatSetMeshDebug(arg[0] - '0');
            }
            else
            {
                CatSendStr((U8 *)"ERR\r\n");
            }
            break;
        default:
            CatSendStr((U8 *)"ERR\r\n");
            break;
    }
}

/*********************************************************************
* Function: CatMeshDebugEnabled
* Description: Whether the "$D1" CAT command has enabled mesh RX debug
*              output; disabled by default so normal operation stays silent
***********************************************************************/
extern Boolean CatMeshDebugEnabled(void)
{
    return catMeshDebugEn ? TRUE : FALSE;
}

/*********************************************************************
* Function: CatControlTask
* Description: Polled from App_10msTask; processes a fully-received CAT command line,
*              never runs in interrupt context
***********************************************************************/
extern void CatControlTask(void)
{
    if(!catLineReady)
    {
        return;
    }

    CatProcessLine(catRxBuf);
    catLineReady = 0;
}
