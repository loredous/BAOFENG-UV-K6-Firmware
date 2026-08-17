#ifndef __MESHPROTO_H
#define __MESHPROTO_H
/* Self-contained on purpose: compiles on host gcc for unit tests and on
   target. Uses plain C types instead of the U8 aliases for that reason. */

#define MESH_MAGIC        0xB6
#define MESH_TEXT_MAX     48
#define MESH_FRAME_BYTES  64
#define MESH_FRAME_WORDS  32
#define MESH_CS_LEN       6
#define MESH_DEDUP_SIZE   16

typedef struct
{
    unsigned char ttl;              /* 0-15 on air; config caps at 7 */
    unsigned char msgType;          /* 0 = text; 1-15 reserved */
    unsigned char origCs[MESH_CS_LEN];
    unsigned char msgId;
    unsigned char relayCs[MESH_CS_LEN];
    unsigned char len;              /* 0-48 */
    unsigned char text[MESH_TEXT_MAX];
} STR_MESH_FRAME;

extern void          MeshProto_Build(unsigned char *out64, const STR_MESH_FRAME *f);
extern unsigned char MeshProto_Parse(const unsigned char *in64, STR_MESH_FRAME *f);
extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId);
extern void          MeshProto_DedupReset(void);
extern unsigned char MeshProto_CallsignValid(const unsigned char *cs);
extern void          MeshProto_BytesToWords(const unsigned char *in64, unsigned short *out32);
extern void          MeshProto_WordsToBytes(const unsigned short *in32, unsigned char *out64);

#endif
