#ifndef __APPMESH_H
#define __APPMESH_H

#define MESH_INBOX_SIZE   10

/* MESHUI_READ body layout: text wraps at MESHREAD_ROW_CHARS chars/row, with
   MESHREAD_ROWS rows visible at once (see the geometry note in DisplayMeshRead()). */
#define MESHREAD_ROW_CHARS  20
#define MESHREAD_ROWS       3

#define MESH_ENABLED()    (g_radioInform.meshCfg & 0x01)
/* 0=ACTIVE, 1=A, 2=B; 3 is invalid (leftover codeplug/CPS write), normalized to ACTIVE */
#define MESH_VFOSEL()     (((((g_radioInform.meshCfg) >> 1) & 0x03) > 2) ? 0 : (((g_radioInform.meshCfg) >> 1) & 0x03))
#define MESH_TTL()        ((g_radioInform.meshCfg >> 3) & 0x07)

enum { MESH_IDLE = 0, MESH_ARMED };
enum { MESHUI_INBOX = 0, MESHUI_READ, MESHUI_COMPOSE };

/* Mesh_TxFrame() outcome: BUSY is recoverable (retry after backoff),
   REFUSED is persistent (txForbid/out-of-band/band disabled) and must
   not be retried. */
enum { MESH_TX_BUSY = 0, MESH_TX_OK = 1, MESH_TX_REFUSED = 2 };

/* Sender-side pending-send tracking, driven by MeshTask()'s ackAckWait-expiry check.
   WAITING -> DELIVERED (matching ACK received) or FAILED (3 retransmits, still no ACK). */
enum { MESH_SEND_IDLE = 0, MESH_SEND_WAITING, MESH_SEND_DELIVERED, MESH_SEND_FAILED };

typedef struct
{
    U8  origCs[6];
    U8  relayCs[6];
    U8  len;
    U8  unread;
    U8  text[MESH_TEXT_MAX];
} STR_MESH_MSG;

typedef struct
{
    U8  state;          /* MESH_IDLE / MESH_ARMED */
    U8  uiScreen;       /* MESHUI_* , valid in MODE_MESH */
    U8  cursor;         /* inbox selection index */
    U8  readScroll;     /* MESHUI_READ: index (in 20-char body rows) of the top row shown;
                            reset to 0 whenever a message is (re)opened */
    U8  unreadCnt;
    U8  inboxCnt;
    U8  msgIdCtr;
    U8  pendingRelay;
    U8  txInProgress;   /* 1 while Mesh_TxMessage() is keyed: suppresses ANI/PTT-ID tone burst */
    STR_MESH_FRAME relayFrame;
    U16 backoffTime;    /* ms, decremented in SysTickHandler */
    U16 relayDeadline;  /* ms, decremented in SysTickHandler; pendingRelay is dropped at 0 */
    U16 popupTime;      /* ms, decremented in SysTickHandler */
    U8  composeLen;
    U8  composeBuf[MESH_TEXT_MAX];
    U8  composeLastKey;
    U8  composeTapIdx;
    U16 composeTapTime; /* ms, decremented in SysTickHandler */
    U8  pendingAck;      /* 1 while an ACK is queued to send after ackBackoff elapses */
    U8  ackOrigCs[6];    /* origCs of the message being acknowledged */
    U8  ackMsgId;
    U16 ackBackoff;      /* ms, decremented in SysTickHandler; ACK sent when this hits 0 */
    U8  sendState;       /* MESH_SEND_*; tracks the single most-recently-sent message */
    U8  sendPopupDismissed; /* 1 once the user has dismissed the send-status popup via EXIT while
                                still WAITING; suppresses further popup redraws until a new send starts */
    U8  sendMsgId;
    U8  sendLen;         /* length of the text in meshDat.composeBuf that was sent -- retransmit
                             reuses composeBuf directly, see Mesh_SendText()'s comment */
    U8  sendRetryCount;  /* retransmits sent so far, 0-3 */
    U16 sendAckWait;     /* ms, decremented in SysTickHandler; retry/fail fires at 0 while
                             sendState == MESH_SEND_WAITING */
    U8  rxActive;        /* 1 while a fragment reassembly is in progress */
    STR_MESH_FRAME rxFrame;  /* ttl/origCs/msgId/relayCs from the in-progress frame 0; .text/.len
                                 fill in as continuation fragments arrive */
    U8  rxFragCount;     /* total fragments expected (frame 0 + continuation), from frame 0 */
    U32 rxFragMask;      /* bit (fragIdx-1) set once that continuation fragment has been received;
                             U32 to cover up to MESH_FRAGCOUNT_MAX-1 continuation fragments */
    U16 rxTimeout;       /* ms, decremented in SysTickHandler; reassembly abandoned at 0 */
} STR_MESH;

extern STR_MESH meshDat;
extern STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];

extern void Mesh_EnterMode(void);
extern void Mesh_ExitMode(void);
extern void KeyProcess_Mesh(U8 keyEvent);
extern void KeyProcess_MeshCompose(U8 keyEvent);   /* Task 9 fills in */
extern void Mesh_ComposeStart(void);               /* Task 9 fills in */
extern void MeshTask(void);
/* Returns MESH_TX_OK / MESH_TX_BUSY (channel busy, retry) /
   MESH_TX_REFUSED (mesh off, no callsign, empty text, band/txForbid) */
extern U8   Mesh_SendText(const U8 *text, U8 len);

#endif
