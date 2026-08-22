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
    STR_MESH_FRAME f = mk(3, "N0CALL", 7, "HELLO MESH");   /* 10 chars -> 2 fragments */
    STR_MESH_FRAME g;
    unsigned char fragCount;

    /* fragment count: 1 (frame 0) + ceil(len/12) */
    assert(MeshProto_FragCount(1) == 2);
    assert(MeshProto_FragCount(12) == 2);
    assert(MeshProto_FragCount(13) == 3);
    assert(MeshProto_FragCount(24) == 3);
    assert(MeshProto_FragCount(25) == 4);
    assert(MeshProto_FragCount(36) == 4);
    assert(MeshProto_FragCount(37) == 5);
    assert(MeshProto_FragCount(48) == 5);

    /* frame 0: round-trip */
    MeshProto_BuildFrame0(buf, &f);
    assert(buf[0] == MESH_MAGIC);
    assert(buf[1] == ((3 << 4) | 0));
    assert(memcmp(&buf[2], "N0CALL", 6) == 0);
    assert(buf[8] == 7);
    assert(memcmp(&buf[9], "N0CALL", 6) == 0);   /* relayCs defaults to origCs, per mk() */
    assert(buf[15] == 2);                        /* fragCount for a 10-char message */
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 1);
    assert(g.ttl == 3 && g.msgId == 7 && fragCount == 2);
    assert(memcmp(g.origCs, "N0CALL", 6) == 0);
    assert(memcmp(g.relayCs, "N0CALL", 6) == 0);

    /* frame 0: rejects */
    buf[0] = 0x55;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* bad magic */
    MeshProto_BuildFrame0(buf, &f);
    buf[1] = (3 << 4) | 1;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* reserved msgType */
    MeshProto_BuildFrame0(buf, &f);
    buf[2 + 2] = 0xFF;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* non-ASCII inside origCs */
    MeshProto_BuildFrame0(buf, &f);
    buf[9 + 5] = 0x00;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* non-ASCII inside relayCs */
    MeshProto_BuildFrame0(buf, &f);
    buf[15] = 1;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* fragCount below MESH_FRAGCOUNT_MIN */
    MeshProto_BuildFrame0(buf, &f);
    buf[15] = MESH_FRAGCOUNT_MAX + 1;
    assert(MeshProto_ParseFrame0(buf, &g, &fragCount) == 0);   /* fragCount above MESH_FRAGCOUNT_MAX */

    /* continuation fragment: round-trip (whole 10-char message fits in one) */
    {
        unsigned char rxMsgId, rxFragIdx, rxTextLen, rxText[MESH_CONT_TEXT_MAX];

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        assert(buf[0] == MESH_MAGIC_CONT);
        assert(buf[1] == 7);
        assert(buf[2] == 1);
        assert(buf[3] == 10);
        assert(memcmp(&buf[4], "HELLO MESH", 10) == 0);
        assert(buf[4 + 10] == 0);                  /* zero padding past textLen */

        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 1);
        assert(rxMsgId == 7 && rxFragIdx == 1 && rxTextLen == 10);
        assert(memcmp(rxText, "HELLO MESH", 10) == 0);
    }

    /* continuation fragment: rejects */
    {
        unsigned char rxMsgId, rxFragIdx, rxTextLen, rxText[MESH_CONT_TEXT_MAX];

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[0] = 0x55;
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 0);  /* bad magic */

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[3] = MESH_CONT_TEXT_MAX + 1;
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 0);  /* textLen too big */

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[4 + 3] = 0xA1;                          /* non-ASCII inside the valid text range */
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 0);

        MeshProto_BuildCont(buf, 7, 1, (const unsigned char *)"HELLO MESH", 10);
        buf[4 + 10] = 0xA1;                         /* non-ASCII in the padding, past textLen -- ignored */
        assert(MeshProto_ParseCont(buf, &rxMsgId, &rxFragIdx, rxText, &rxTextLen) == 1);
    }

    /* ACK frame: round-trip and rejects */
    {
        unsigned char rxOrigCs[MESH_CS_LEN], rxMsgId;

        MeshProto_BuildAck(buf, (const unsigned char *)"N0CALL", 7);
        assert(buf[0] == MESH_MAGIC_ACK);
        assert(buf[1] == 7);
        assert(memcmp(&buf[2], "N0CALL", 6) == 0);
        assert(buf[8] == 0 && buf[15] == 0);        /* reserved bytes zero-padded */

        assert(MeshProto_ParseAck(buf, rxOrigCs, &rxMsgId) == 1);
        assert(rxMsgId == 7);
        assert(memcmp(rxOrigCs, "N0CALL", 6) == 0);

        buf[0] = 0x55;
        assert(MeshProto_ParseAck(buf, rxOrigCs, &rxMsgId) == 0);   /* bad magic */

        MeshProto_BuildAck(buf, (const unsigned char *)"N0CALL", 7);
        buf[2 + 2] = 0xFF;
        assert(MeshProto_ParseAck(buf, rxOrigCs, &rxMsgId) == 0);   /* non-ASCII inside origCs */
    }

    /* beacon: round-trip */
    {
        unsigned char bbuf[MESH_FRAME_BYTES];
        unsigned char borigCs[6];
        unsigned char bmsgId, bttl;
        unsigned long bfreq;

        MeshProto_BuildBeacon(bbuf, (const unsigned char *)"N0CALL", 9, 3, 14550000UL);
        assert(bbuf[0] == MESH_MAGIC_BEACON);
        assert(bbuf[1] == (unsigned char)(3 << 4));
        assert(memcmp(&bbuf[2], "N0CALL", 6) == 0);
        assert(bbuf[8] == 9);
        assert(bbuf[9]  == (unsigned char)(14550000UL >> 24));
        assert(bbuf[10] == (unsigned char)(14550000UL >> 16));
        assert(bbuf[11] == (unsigned char)(14550000UL >> 8));
        assert(bbuf[12] == (unsigned char)(14550000UL));
        assert(bbuf[13] == 0 && bbuf[14] == 0 && bbuf[15] == 0);

        assert(MeshProto_ParseBeacon(bbuf, borigCs, &bmsgId, &bttl, &bfreq) == 1);
        assert(memcmp(borigCs, "N0CALL", 6) == 0);
        assert(bmsgId == 9);
        assert(bttl == 3);
        assert(bfreq == 14550000UL);

        /* beacon: rejects */
        bbuf[0] = 0x55;
        assert(MeshProto_ParseBeacon(bbuf, borigCs, &bmsgId, &bttl, &bfreq) == 0);   /* bad magic */
        MeshProto_BuildBeacon(bbuf, (const unsigned char *)"N0CALL", 9, 3, 14550000UL);
        bbuf[2 + 3] = 0xFF;
        assert(MeshProto_ParseBeacon(bbuf, borigCs, &bmsgId, &bttl, &bfreq) == 0);   /* non-ASCII inside origCs */

        printf("beacon codec: OK\n");
    }

    /* end-to-end: a 13-char message needs 3 fragments (frame 0 + two continuation) */
    {
        STR_MESH_FRAME big = mk(1, "K7ABC", 9, "0123456789ABC");   /* 13 chars */
        unsigned char fbuf[MESH_FRAME_BYTES];
        unsigned char cbuf1[MESH_FRAME_BYTES], cbuf2[MESH_FRAME_BYTES];
        unsigned char fc, m1, i1, l1, t1[MESH_CONT_TEXT_MAX], m2, i2, l2, t2[MESH_CONT_TEXT_MAX];
        unsigned char assembled[MESH_TEXT_MAX];

        assert(MeshProto_FragCount(big.len) == 3);

        MeshProto_BuildFrame0(fbuf, &big);
        MeshProto_BuildCont(cbuf1, big.msgId, 1, big.text, MESH_CONT_TEXT_MAX);
        MeshProto_BuildCont(cbuf2, big.msgId, 2, &big.text[MESH_CONT_TEXT_MAX], (unsigned char)(big.len - MESH_CONT_TEXT_MAX));

        assert(MeshProto_ParseFrame0(fbuf, &g, &fc) == 1 && fc == 3);
        assert(MeshProto_ParseCont(cbuf1, &m1, &i1, t1, &l1) == 1);
        assert(MeshProto_ParseCont(cbuf2, &m2, &i2, t2, &l2) == 1);
        assert(m1 == big.msgId && i1 == 1 && l1 == MESH_CONT_TEXT_MAX);
        assert(m2 == big.msgId && i2 == 2 && l2 == big.len - MESH_CONT_TEXT_MAX);

        memcpy(&assembled[0], t1, l1);
        memcpy(&assembled[l1], t2, l2);
        assert(memcmp(assembled, "0123456789ABC", 13) == 0);
    }

    /* dedup: 16-entry ring keyed on (origCs, msgId) -- unchanged by the frame format change */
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

    /* beacon dedup: separate ring from the message dedup ring */
    {
        unsigned char cs1[6], cs2[6];
        memset(cs1, ' ', 6); memcpy(cs1, "N0CALL", 6);
        memset(cs2, ' ', 6); memcpy(cs2, "N1CALL", 6);

        MeshProto_BeaconDedupReset();
        assert(MeshProto_BeaconDedupCheckAdd(cs1, 1) == 1);   /* first time: accept */
        assert(MeshProto_BeaconDedupCheckAdd(cs1, 1) == 0);   /* repeat: reject */
        assert(MeshProto_BeaconDedupCheckAdd(cs1, 2) == 1);   /* new msgId, same station: accept */
        assert(MeshProto_BeaconDedupCheckAdd(cs2, 1) == 1);   /* new station, same msgId: accept */

        /* Message dedup (origCs, msgId)=(cs1,1) was NOT consumed above -- the two
           rings are independent, so it's still fresh here. */
        assert(MeshProto_DedupCheckAdd(cs1, 1) == 1);

        printf("beacon dedup: OK\n");
    }

    /* callsign validity -- unchanged */
    assert(MeshProto_CallsignValid((unsigned char *)"N0CALL") == 1);
    assert(MeshProto_CallsignValid((unsigned char *)"      ") == 0);
    assert(MeshProto_CallsignValid((unsigned char *)"\xFF\xFF\xFF\xFF\xFF\xFF") == 0);

    /* word packing round-trip, now over a 16-byte/8-word fragment */
    { unsigned short w[MESH_FRAME_WORDS]; unsigned char b2[MESH_FRAME_BYTES];
      MeshProto_BuildFrame0(buf, &f);
      MeshProto_BytesToWords(buf, w);
      assert(w[0] == (unsigned short)((MESH_MAGIC << 8) | buf[1]));
      MeshProto_WordsToBytes(w, b2);
      assert(memcmp(buf, b2, MESH_FRAME_BYTES) == 0); }

    printf("all meshproto tests pass\n");
    return 0;
}
