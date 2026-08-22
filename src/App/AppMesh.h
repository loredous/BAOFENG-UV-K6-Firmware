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
/* 2-bit preset in the previously-unused meshCfg bits 7:6: 0=OFF, 1=150s, 2=300s (default), 3=600s */
#define MESH_BEACON_IDX() ((g_radioInform.meshCfg >> 6) & 0x03)

enum { MESH_IDLE = 0, MESH_ARMED };
enum { MESHUI_INBOX = 0, MESHUI_READ, MESHUI_COMPOSE, MESHUI_BEACONS };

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

#define MESH_BEACON_ROSTER_SIZE  10

typedef struct
{
    U8  origCs[6];
    U32 freq;             /* 10Hz units, the ORIGIN's non-mesh VFO frequency */
    U32 heardAtHalfSec;   /* meshDat.uptimeHalfSec value at (re)receipt */
} STR_MESH_BEACON;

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
    U32 uptimeHalfSec;       /* free-running half-second counter since boot, incremented in
                                 SysTickHandler; used for beacon relative timestamps and the
                                 beacon TX interval countdown */
    U16 beaconTxHalfSecLeft; /* half-seconds until the next own-station beacon; 0 on boot so
                                 the first beacon fires as soon as mesh becomes armed */
    U8  pendingBeaconRelay;  /* 1 while a received beacon is queued to be relayed */
    U8  beaconRelayOrigCs[6];
    U8  beaconRelayMsgId;
    U32 beaconRelayFreq;
    U8  beaconRelayTtl;        /* already decremented, ready to send */
    U16 beaconRelayBackoff;    /* ms, decremented in SysTickHandler */
    U16 beaconRelayDeadline;   /* ms, decremented in SysTickHandler; pendingBeaconRelay dropped at 0 */
    U8  beaconCursor;          /* MESHUI_BEACONS list selection index, separate from the inbox's cursor */
} STR_MESH;

extern STR_MESH meshDat;
extern STR_MESH_MSG meshInbox[MESH_INBOX_SIZE];
extern STR_MESH_BEACON meshBeacons[MESH_BEACON_ROSTER_SIZE];
extern U8 meshBeaconCnt;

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
