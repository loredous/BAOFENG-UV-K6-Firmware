#include "includes.h"

//CAT命令帧起始字符，与CPS握手字符串"PROGRAMBF-K6PROU"不冲突
#define CAT_SYNC_CHAR   '$'
#define CAT_BUF_LEN     16

static U8 catRxBuf[CAT_BUF_LEN];
static U8 catRxLen;
static U8 catCollecting;
static U8 catLineReady;

/*********************************************************************
* 函 数 名: CatUartRxByte
* 功能描述: 在USART1中断中逐字节收集CAT命令行，不属于CAT帧的字节交回CPS处理
* 输入参数：rxData:串口接收到的数据
* 返　　回: TRUE 表示该字节已被CAT协议消费，FALSE 表示交给CPS握手检测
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
    {//行过长，丢弃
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

static void CatHandleGetFreq(void)
{
    U8 str[12];

    //读取当前显示侧(switchAB)的频率，而非g_CurrentVfo——
    //双守候(dual-watch)会周期性地将g_CurrentVfo指向另一侧，
    //导致查询结果与CatHandleSetFreq写入的一侧不一致
    //内部以10Hz为单位存储，CAT协议以Hz为单位交互
    CatFormatU32(g_ChannelVfoInfo.chVfoInfo[g_ChannelVfoInfo.switchAB].freqRx.frequency * 10, str);
    CatSendStr(str);
    CatSendStr((U8 *)"\r\n");
}

static void CatHandleSetFreq(U8 *arg)
{
    U32 freq10Hz;

    if(g_ChannelVfoInfo.chVfoInfo[g_ChannelVfoInfo.switchAB].chVfoMode != VFO_MODE)
    {
        CatSendStr((U8 *)"ERR\r\n");
        return;
    }

    freq10Hz = CatParseU32(arg) / 10;

    if(!CheckFreqInRange(freq10Hz))
    {
        CatSendStr((U8 *)"ERR\r\n");
        return;
    }

    DualStandbyWorkOFF();
    Radio_ReverseOff();

    g_ChannelVfoInfo.chVfoInfo[g_ChannelVfoInfo.switchAB].freqRx.frequency = freq10Hz;
    CalculateVfoTxFreq();
    VfoFreqSave();
    RxReset();
    DisplayRadioHome();

    CatSendStr((U8 *)"OK\r\n");
}

static void CatProcessLine(U8 *line)
{
    switch(line[0])
    {
        case 'F':
            if(line[1] == 0)
            {
                CatHandleGetFreq();
            }
            else
            {
                CatHandleSetFreq(&line[1]);
            }
            break;
        default:
            CatSendStr((U8 *)"ERR\r\n");
            break;
    }
}

/*********************************************************************
* 函 数 名: CatControlTask
* 功能描述: 由App_10msTask轮询，处理已收齐的CAT命令行，不在中断中执行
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
