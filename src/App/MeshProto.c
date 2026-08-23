#include "MeshProto.h"

typedef struct { unsigned char cs[MESH_CS_LEN]; unsigned char id; } STR_DEDUP_ENTRY;
static STR_DEDUP_ENTRY dedupRing[MESH_DEDUP_SIZE];
static unsigned char dedupHead = 0;
static unsigned char dedupCount = 0;

static void copy6(unsigned char *d, const unsigned char *s)
{
    unsigned char i;
    for (i = 0; i < MESH_CS_LEN; i++) d[i] = s[i];
}

static unsigned char same6(const unsigned char *a, const unsigned char *b)
{
    unsigned char i;
    for (i = 0; i < MESH_CS_LEN; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static unsigned char printable(unsigned char c)
{
    return (c >= 0x20 && c <= 0x7E) ? 1 : 0;
}

extern unsigned char MeshProto_FragCount(unsigned char len)
{
    return (unsigned char)(1 + (len + MESH_CONT_TEXT_MAX - 1) / MESH_CONT_TEXT_MAX);
}

extern void MeshProto_BuildFrame0(unsigned char *out16, const STR_MESH_FRAME *f)
{
    out16[0] = MESH_MAGIC;
    out16[1] = (unsigned char)(((f->ttl & 0x0F) << 4) | (f->msgType & 0x0F));
    copy6(&out16[2], f->origCs);
    out16[8] = f->msgId;
    copy6(&out16[9], f->relayCs);
    out16[15] = MeshProto_FragCount(f->len);
}

extern unsigned char MeshProto_ParseFrame0(const unsigned char *in16, STR_MESH_FRAME *f, unsigned char *fragCount)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC) return 0;
    if ((in16[1] & 0x0F) != 0) return 0;        /* only msgType 0 in v1 */
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in16[2 + i]) || !printable(in16[9 + i])) return 0;
    }
    if (in16[15] < MESH_FRAGCOUNT_MIN || in16[15] > MESH_FRAGCOUNT_MAX) return 0;

    f->ttl = (unsigned char)(in16[1] >> 4);
    f->msgType = (unsigned char)(in16[1] & 0x0F);
    copy6(f->origCs, &in16[2]);
    f->msgId = in16[8];
    copy6(f->relayCs, &in16[9]);
    f->len = 0;                     /* not yet known -- filled in as continuation fragments arrive */
    *fragCount = in16[15];
    return 1;
}

extern void MeshProto_BuildCont(unsigned char *out16, unsigned char msgId, unsigned char fragIdx, const unsigned char *text, unsigned char textLen)
{
    unsigned char i;
    out16[0] = MESH_MAGIC_CONT;
    out16[1] = msgId;
    out16[2] = fragIdx;
    out16[3] = textLen;
    for (i = 0; i < MESH_CONT_TEXT_MAX; i++)
        out16[4 + i] = (i < textLen) ? text[i] : 0;
}

extern unsigned char MeshProto_ParseCont(const unsigned char *in16, unsigned char *msgId, unsigned char *fragIdx, unsigned char *text, unsigned char *textLen)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC_CONT) return 0;
    if (in16[3] > MESH_CONT_TEXT_MAX) return 0;
    for (i = 0; i < in16[3]; i++)
    {
        if (!printable(in16[4 + i])) return 0;
    }
    *msgId = in16[1];
    *fragIdx = in16[2];
    *textLen = in16[3];
    for (i = 0; i < in16[3]; i++) text[i] = in16[4 + i];
    return 1;
}

extern void MeshProto_BuildAck(unsigned char *out16, const unsigned char *origCs, unsigned char msgId)
{
    unsigned char i;
    out16[0] = MESH_MAGIC_ACK;
    out16[1] = msgId;
    copy6(&out16[2], origCs);
    for (i = 8; i < MESH_FRAME_BYTES; i++) out16[i] = 0;
}

extern unsigned char MeshProto_ParseAck(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC_ACK) return 0;
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in16[2 + i])) return 0;
    }
    *msgId = in16[1];
    copy6(origCs, &in16[2]);
    return 1;
}

extern void MeshProto_BuildBeacon(unsigned char *out16, const unsigned char *origCs, unsigned char msgId, unsigned char ttl, unsigned long freq)
{
    out16[0] = MESH_MAGIC_BEACON;
    out16[1] = (unsigned char)((ttl & 0x0F) << 4);
    copy6(&out16[2], origCs);
    out16[8] = msgId;
    out16[9]  = (unsigned char)(freq >> 24);
    out16[10] = (unsigned char)(freq >> 16);
    out16[11] = (unsigned char)(freq >> 8);
    out16[12] = (unsigned char)(freq);
    out16[13] = 0;
    out16[14] = 0;
    out16[15] = 0;
}

extern unsigned char MeshProto_ParseBeacon(const unsigned char *in16, unsigned char *origCs, unsigned char *msgId, unsigned char *ttl, unsigned long *freq)
{
    unsigned char i;
    if (in16[0] != MESH_MAGIC_BEACON) return 0;
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in16[2 + i])) return 0;
    }
    *ttl = (unsigned char)(in16[1] >> 4);
    copy6(origCs, &in16[2]);
    *msgId = in16[8];
    *freq = ((unsigned long)in16[9] << 24) | ((unsigned long)in16[10] << 16)
          | ((unsigned long)in16[11] << 8) | (unsigned long)in16[12];
    return 1;
}

extern unsigned char MeshProto_DedupCheckAdd(const unsigned char *origCs, unsigned char msgId)
{
    unsigned char i;
    for (i = 0; i < dedupCount; i++)
    {
        if (dedupRing[i].id == msgId && same6(dedupRing[i].cs, origCs)) return 0;
    }
    copy6(dedupRing[dedupHead].cs, origCs);
    dedupRing[dedupHead].id = msgId;
    dedupHead = (unsigned char)((dedupHead + 1) % MESH_DEDUP_SIZE);
    if (dedupCount < MESH_DEDUP_SIZE) dedupCount++;
    return 1;
}

extern void MeshProto_DedupReset(void)
{
    dedupHead = 0;
    dedupCount = 0;
}

static STR_DEDUP_ENTRY beaconDedupRing[MESH_DEDUP_SIZE];
static unsigned char beaconDedupHead = 0;
static unsigned char beaconDedupCount = 0;

extern unsigned char MeshProto_BeaconDedupCheckAdd(const unsigned char *origCs, unsigned char msgId)
{
    unsigned char i;
    for (i = 0; i < beaconDedupCount; i++)
    {
        if (beaconDedupRing[i].id == msgId && same6(beaconDedupRing[i].cs, origCs)) return 0;
    }
    copy6(beaconDedupRing[beaconDedupHead].cs, origCs);
    beaconDedupRing[beaconDedupHead].id = msgId;
    beaconDedupHead = (unsigned char)((beaconDedupHead + 1) % MESH_DEDUP_SIZE);
    if (beaconDedupCount < MESH_DEDUP_SIZE) beaconDedupCount++;
    return 1;
}

extern void MeshProto_BeaconDedupReset(void)
{
    beaconDedupHead = 0;
    beaconDedupCount = 0;
}

extern unsigned char MeshProto_CallsignValid(const unsigned char *cs)
{
    unsigned char c = cs[0];
    if (c >= 'A' && c <= 'Z') return 1;
    if (c >= '0' && c <= '9') return 1;
    return 0;
}

extern void MeshProto_BytesToWords(const unsigned char *in16, unsigned short *out8)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
        out8[i] = (unsigned short)(((unsigned short)in16[2 * i] << 8) | in16[2 * i + 1]);
}

extern void MeshProto_WordsToBytes(const unsigned short *in8, unsigned char *out16)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
    {
        out16[2 * i] = (unsigned char)(in8[i] >> 8);
        out16[2 * i + 1] = (unsigned char)(in8[i] & 0xFF);
    }
}
