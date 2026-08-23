#ifndef __MESHPROTO_H
#define __MESHPROTO_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

#define MESH_MAGIC          0xB6   /* frame 0 (metadata fragment) */
#define MESH_MAGIC_CONT     0xB7   /* continuation fragment (text) */
#define MESH_MAGIC_ACK      0xB8   /* delivery ACK: single fragment, direct-hop only (no relay/TTL) */
#define MESH_MAGIC_BEACON   0xB9   /* station beacon: single fragment, relayed with TTL like a message, never ACKed */
#define MESH_TEXT_MAX       252    /* max message text length: 21 continuation fragments x
                                       MESH_CONT_TEXT_MAX, the closest whole-fragment count to 256 */
#define MESH_CONT_TEXT_MAX  12     /* text bytes carried per continuation fragment */
#define MESH_FRAME_BYTES    16     /* one physical fragment == the FD6818's real FSK FIFO depth */
#define MESH_FRAME_WORDS    8
#define MESH_CS_LEN         6
#define MESH_DEDUP_SIZE     16
#define MESH_FRAGCOUNT_MIN  2      /* frame 0 + at least one continuation fragment */
#define MESH_FRAGCOUNT_MAX  22     /* frame 0 + ceil(MESH_TEXT_MAX / MESH_CONT_TEXT_MAX); fits the
                                       single-byte fragCount field in frame 0 and the U32 rxFragMask */

typedef struct
{
    unsigned char ttl;              /* 0-15 on air; config caps at 7 */
    unsigned char msgType;          /* 0 = text; 1-15 reserved */
    unsigned char origCs[MESH_CS_LEN];
    unsigned char msgId;
    unsigned char relayCs[MESH_CS_LEN];
    unsigned char len;              /* 0-MESH_TEXT_MAX; total text length -- meaningful on a
                                        fully-built or fully-reassembled frame, not on an
                                        in-progress reassembly */
    unsigned char text[MESH_TEXT_MAX];
} STR_MESH_FRAME;

/* Number of fragments (including frame 0) needed to carry `len` bytes of text. */
extern unsigned char MeshProto_FragCount(unsigned char len);

/* Frame 0 (metadata): magic/ttl/msgType/origCs/msgId/relayCs/fragCount. Carries no text. */
extern void          MeshProto_BuildFrame0(unsigned char *out16, const STR_MESH_FRAME *f);
extern unsigned char MeshProto_ParseFrame0(const unsigned char *in16, STR_MESH_FRAME *f, unsigned char *fragCount);

/* Continuation fragment: magic/msgId/fragIdx/textLen/text (up to MESH_CONT_TEXT_MAX bytes). */
extern void          MeshProto_BuildCont(unsigned char *out16, unsigned char msgId, unsigned char fragIdx, const unsigned char *text, unsigned char textLen);
extern unsigned char MeshProto_ParseCont(const unsigned char *in16, unsigned char *msgId, unsigned char *fragIdx, unsigned char *text, unsigned char *textLen);

/* Delivery ACK: magic/msgId/origCs of the message being acknowledged. Single 16-byte
   fragment, no relay/TTL -- see docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md. */
extern void          MeshProto_BuildAck(unsigned char *out16, const unsigned char *origCs, unsigned char msgId);
extern unsigned char MeshProto_ParseAck(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId);

/* Station beacon: magic/ttl/origCs/msgId/frequency (10Hz units) of the beaconing
   station's non-mesh VFO. Single 16-byte fragment, TTL-relayed like a message but
   never ACKed -- see docs/superpowers/specs/2026-08-22-mesh-beacon-design.md.
   freq is `unsigned long` (not U32) to match this header's plain-C-type convention. */
extern void          MeshProto_BuildBeacon(unsigned char *out16, const unsigned char *origCs, unsigned char msgId, unsigned char ttl, unsigned long freq);
extern unsigned char MeshProto_ParseBeacon(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId, unsigned char *ttl, unsigned long *freq);

extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_DedupReset(void);
/* Separate dedup ring from the message one above, so a busy beacon interval
   can't evict message-dedup entries (and vice versa). */
extern unsigned char MeshProto_BeaconDedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_BeaconDedupReset(void);
extern unsigned char MeshProto_CallsignValid(const unsigned char *cs);
extern void          MeshProto_BytesToWords(const unsigned char *in16, unsigned short *out8);
extern void          MeshProto_WordsToBytes(const unsigned short *in8, unsigned char *out16);

#endif
