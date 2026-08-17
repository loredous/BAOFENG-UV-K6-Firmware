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

extern void MeshProto_Build(unsigned char *out64, const STR_MESH_FRAME *f)
{
    unsigned char i;
    out64[0] = MESH_MAGIC;
    out64[1] = (unsigned char)(((f->ttl & 0x0F) << 4) | (f->msgType & 0x0F));
    copy6(&out64[2], f->origCs);
    out64[8] = f->msgId;
    copy6(&out64[9], f->relayCs);
    out64[15] = f->len;
    for (i = 0; i < MESH_TEXT_MAX; i++)
        out64[16 + i] = (i < f->len) ? f->text[i] : 0;
}

extern unsigned char MeshProto_Parse(const unsigned char *in64, STR_MESH_FRAME *f)
{
    unsigned char i;
    if (in64[0] != MESH_MAGIC) return 0;
    if ((in64[1] & 0x0F) != 0) return 0;        /* only msgType 0 in v1 */
    if (in64[15] > MESH_TEXT_MAX) return 0;
    /* Over-the-air bytes are untrusted: anything outside printable ASCII is
       rejected. LCD_DisplayText() treats a byte >= 0xA1 as a GB2312 lead byte
       and consumes the following byte, which can step over the terminating
       NUL of an inbox string. */
    for (i = 0; i < MESH_CS_LEN; i++)
    {
        if (!printable(in64[2 + i]) || !printable(in64[9 + i])) return 0;
    }
    for (i = 0; i < in64[15]; i++)
    {
        if (!printable(in64[16 + i])) return 0;
    }
    f->ttl = (unsigned char)(in64[1] >> 4);
    f->msgType = (unsigned char)(in64[1] & 0x0F);
    copy6(f->origCs, &in64[2]);
    f->msgId = in64[8];
    copy6(f->relayCs, &in64[9]);
    f->len = in64[15];
    for (i = 0; i < MESH_TEXT_MAX; i++) f->text[i] = in64[16 + i];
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

extern unsigned char MeshProto_CallsignValid(const unsigned char *cs)
{
    unsigned char c = cs[0];
    if (c >= 'A' && c <= 'Z') return 1;
    if (c >= '0' && c <= '9') return 1;
    return 0;
}

extern void MeshProto_BytesToWords(const unsigned char *in64, unsigned short *out32)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
        out32[i] = (unsigned short)(((unsigned short)in64[2 * i] << 8) | in64[2 * i + 1]);
}

extern void MeshProto_WordsToBytes(const unsigned short *in32, unsigned char *out64)
{
    unsigned char i;
    for (i = 0; i < MESH_FRAME_WORDS; i++)
    {
        out64[2 * i] = (unsigned char)(in32[i] >> 8);
        out64[2 * i + 1] = (unsigned char)(in32[i] & 0xFF);
    }
}
