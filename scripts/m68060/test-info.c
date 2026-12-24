/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#define FRF_VIRTUAL_AGA
#include "thea_info.h"

static int reply;
#define LE(v) __builtin_bswap32(v)
int frf_mbox_property(uint32_t *msg, uint32_t bytes, int wait, uint32_t timeout)
{
    assert(bytes==68 && LE(msg[0])==68 && !wait && timeout==50);
    assert(LE(msg[2])==0x10002 && LE(msg[6])==0x30047 && LE(msg[9])==3);
    assert(LE(msg[11])==0x30006 && !msg[14] && !msg[16]);
    if(reply<0) return reply;
    msg[4]=LE(0x80000004);
    msg[5]=LE(0xd04180);
    msg[8]=LE(0x80000008);
    msg[10]=LE(2400000000u);
    msg[13]=LE(0x80000008);
    msg[15]=LE(48750);
    if(reply==1) { msg[8]=0; msg[15]=LE(UINT32_MAX); }
    return 0;
}

int main(void)
{
    struct thea_info info;
    for(reply=-2; reply<=1; reply++) {
        thea_init(&info,68060,1,123,2,"1.1.0-beta.1");
        thea_pi_status(&info);
        assert(info.words[0]==0x41313201 && info.words[1]==68060);
        assert(info.words[2]==1 && info.words[3]==123 && info.words[4]==2);
        assert(info.words[5]==(reply<0 ? 0 : 0xd04180));
        assert(info.words[6]==(reply ? 0 : 2400));
        assert(info.words[7]==(reply ? UINT32_MAX : 48));
        assert(!info.words[8] && info.words[9]==0x312e312e);
    }
}
