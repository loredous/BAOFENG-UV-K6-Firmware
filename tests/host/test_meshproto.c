#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../../src/App/MeshProto.h"

static STR_MESH_FRAME mk(unsigned char ttl, const char *cs, unsigned char id, const char *txt)
{
    STR_MESH_FRAME f;
    memset(&f, 0, sizeof(f));
    f.ttl = ttl; f.msgType = 0;
    memset(f.origCs, ' ', 6); memcpy(f.origCs, cs, strlen(cs));
    memcpy(f.relayCs, f.origCs, 6);
    f.msgId = id;
    f.len = (unsigned char)strlen(txt);
    memcpy(f.text, txt, f.len);
    return f;
}

int main(void)
{
    unsigned char buf[MESH_FRAME_BYTES];
    STR_MESH_FRAME f = mk(3, "N0CALL", 7, "HELLO MESH");
    STR_MESH_FRAME g;

    /* round-trip */
    MeshProto_Build(buf, &f);
    assert(buf[0] == MESH_MAGIC);
    assert(buf[1] == ((3 << 4) | 0));
    assert(memcmp(&buf[2], "N0CALL", 6) == 0);
    assert(buf[8] == 7);
    assert(buf[15] == 10);
    assert(memcmp(&buf[16], "HELLO MESH", 10) == 0);
    assert(buf[16 + 10] == 0);                 /* zero padding */
    assert(MeshProto_Parse(buf, &g) == 1);
    assert(g.ttl == 3 && g.msgId == 7 && g.len == 10);
    assert(memcmp(g.text, "HELLO MESH", 10) == 0);

    /* rejects */
    buf[0] = 0x55;
    assert(MeshProto_Parse(buf, &g) == 0);     /* bad magic */
    MeshProto_Build(buf, &f);
    buf[15] = 49;
    assert(MeshProto_Parse(buf, &g) == 0);     /* len > 48 */
    MeshProto_Build(buf, &f);
    buf[1] = (3 << 4) | 1;
    assert(MeshProto_Parse(buf, &g) == 0);     /* reserved msgType */

    /* over-the-air bytes must be printable ASCII (GB2312 lead bytes would
       let LCD_DisplayText() run past the string terminator) */
    MeshProto_Build(buf, &f);
    buf[16 + 3] = 0xA1;
    assert(MeshProto_Parse(buf, &g) == 0);     /* non-ASCII inside text */
    MeshProto_Build(buf, &f);
    buf[2 + 2] = 0xFF;
    assert(MeshProto_Parse(buf, &g) == 0);     /* non-ASCII inside origCs */
    MeshProto_Build(buf, &f);
    buf[9 + 5] = 0x00;
    assert(MeshProto_Parse(buf, &g) == 0);     /* non-ASCII inside relayCs */
    MeshProto_Build(buf, &f);
    buf[16 + 10] = 0xA1;                       /* padding past len is not text */
    assert(MeshProto_Parse(buf, &g) == 1);
    MeshProto_Build(buf, &f);
    assert(MeshProto_Parse(buf, &g) == 1);     /* all printable */

    /* dedup: 16-entry ring keyed on (origCs, msgId) */
    MeshProto_DedupReset();
    assert(MeshProto_DedupCheckAdd(f.origCs, 7) == 1);
    assert(MeshProto_DedupCheckAdd(f.origCs, 7) == 0);
    assert(MeshProto_DedupCheckAdd(f.origCs, 8) == 1);
    assert(MeshProto_DedupCheckAdd((unsigned char *)"K7ABC ", 7) == 1);
    { /* ring evicts oldest after 16 distinct entries */
        unsigned char i;
        for (i = 0; i < 16; i++) assert(MeshProto_DedupCheckAdd(f.origCs, (unsigned char)(100 + i)) == 1);
        assert(MeshProto_DedupCheckAdd(f.origCs, 7) == 1);  /* evicted, counts as new again */
    }

    /* callsign validity */
    assert(MeshProto_CallsignValid((unsigned char *)"N0CALL") == 1);
    assert(MeshProto_CallsignValid((unsigned char *)"      ") == 0);
    assert(MeshProto_CallsignValid((unsigned char *)"\xFF\xFF\xFF\xFF\xFF\xFF") == 0);

    /* word packing round-trip */
    { unsigned short w[MESH_FRAME_WORDS]; unsigned char b2[MESH_FRAME_BYTES];
      MeshProto_Build(buf, &f);
      MeshProto_BytesToWords(buf, w);
      assert(w[0] == (unsigned short)((MESH_MAGIC << 8) | buf[1]));
      MeshProto_WordsToBytes(w, b2);
      assert(memcmp(buf, b2, MESH_FRAME_BYTES) == 0); }

    printf("all meshproto tests pass\n");
    return 0;
}
