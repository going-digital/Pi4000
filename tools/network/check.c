// SPDX-License-Identifier: MIT
#include "sana.h"
struct ExecBase *SysBase;
extern void transfer(void);
static NetReq r;
static Query q = {.available = sizeof q};
static struct TagItem tags[] = {{COPY_TO, (ULONG)transfer}, {COPY_FROM, (ULONG)transfer}, {0, 0}};
static UBYTE arp[28] = {0,  1,   8, 0, 6, 4, 0, 1, 2, 0x54, 0x41, 0x12, 0, 1,
                        10, 120, 0, 2, 0, 0, 0, 0, 0, 0,    10,   120,  0, 1};
static UBYTE data[1516];
static LONG issue(int cmd) {
    r.io.io_Command = cmd;
    return DoIO(&r.io);
}
static UBYTE packet[300], ssid[33] = "Test AP", pass[64] = "mock-only";
// Post the read before sending. An interrupt can deliver the reply
// immediately, even before DoIO on the transmit request returns.
static int exchange(void) {
    static NetReq rx;
    copy(&rx, &r, sizeof r);
    rx.data = data;
    rx.io.io_Command = CMD_READ;
    SendIO(&rx.io);
    int err = issue(BROADCAST);
    if (err)
        AbortIO(&rx.io);
    int readerr = WaitIO(&rx.io);
    r.len = rx.len;
    return err || readerr;
}
static int dhcp(int kind) {
    UBYTE *ip = packet;
    ip[0] = 0x45;
    ip[2] = 1;
    ip[3] = 44;
    ip[8] = 64;
    ip[9] = 17;
    for (int i = 16; i < 20; i++)
        ip[i] = 255;
    ip[10] = 0;
    ip[11] = 0;
    ULONG sum = 0;
    for (int i = 0; i < 20; i += 2)
        sum += ip[i] * 256 + ip[i + 1];
    while (sum >> 16)
        sum = (sum & 65535) + (sum >> 16);
    ip[10] = ~(sum >> 8);
    ip[11] = ~sum;
    ip[21] = 68;
    ip[23] = 67;
    ip[24] = 1;
    ip[25] = 24;
    ip[28] = 1;
    ip[29] = 1;
    ip[30] = 6;
    ip[32] = 18;
    copy(ip + 56, arp + 8, 6);
    ip[264] = 99;
    ip[265] = 130;
    ip[266] = 83;
    ip[267] = 99;
    ip[268] = 53;
    ip[269] = 1;
    ip[270] = kind;
    ip[271] = 255;
    r.type = 0x800;
    r.data = ip;
    r.len = 300;
    return exchange() || r.len != 328 || data[28] != 2 || data[32] != 18 || data[44] != 10 ||
           data[45] != 120 || data[47] != 2 || data[270] != (kind == 1 ? 2 : 5);
}
static int mock(void) {
    APTR pool = CreatePool(1, 2048, 1024);
    if (!pool)
        return 21;
    r.data = pool;
    r.stats = 0;
    if (issue(0xc011) || r.len != 1)
        return 22;
    struct TagItem **list = r.stats;
    if (list[0][2].ti_Data != 6)
        return 23;
    if (!submit(SAVE, ssid, pass) || REG(COMMAND) || !REG(RESULT) || REG(SECRET))
        return 24;
    if (issue(0xc014))
        return 25;
    LONG quality[2];
    r.stats = quality;
    if (issue(0xc010) || quality[0] != -45)
        return 26;
    if (!submit(FORGET, ssid, pass) || REG(COMMAND) || !REG(RESULT))
        return 27;
    DeletePool(pool);
    return 0;
}
// Only fixture 2 exposes the Mac loopback alias. Send a UDP datagram
// via the guest device and check the reply from the Mac integration test.
static int echo_test(void) {
    static UBYTE echo[33] = {0x45, 0,    0,   33, 0, 0,  0,   0,   64,  17,   0,
                             0,    10,   120, 0,  2, 10, 0,   2,   2,   0x78, 1,
                             0x9f, 0x41, 0,   13, 0, 0,  'A', 'm', 'i', 'g',  'a'};
    ULONG sum = 0;
    for (int i = 0; i < 20; i += 2)
        sum += echo[i] * 256 + echo[i + 1];
    while (sum >> 16)
        sum = (sum & 65535) + (sum >> 16);
    echo[10] = ~(sum >> 8);
    echo[11] = ~sum;
    r.type = 0x800;
    r.data = echo;
    r.len = sizeof echo;
    if (exchange() || r.len != 33 || data[22] != 0x78 || data[23] != 1)
        return 29;
    for (int i = 0; i < 5; i++)
        if (data[i + 28] != "reply"[i])
            return 30;
    return 0;
}
static int check(void) {
    NSQuery ns;
    struct IOStdReq *std = (struct IOStdReq *)&r;
    std->io_Data = &ns;
    std->io_Length = sizeof ns;
    if (issue(0x4000) || std->io_Actual != 16 || ns.type != 7 || ns.commands[0] != 0x4000)
        return 28;
    r.stats = &q;
    if (issue(QUERY) || q.mtu != 1500 || q.hardware != 1)
        return 12;
    if (issue(ADDRESS) || r.src[1] != 0x54 || issue(CONFIGURE))
        return 13;
    r.type = 0x806;
    r.data = arp;
    r.len = 28;
    if (exchange())
        return 14;
    if (r.len != 28 || data[7] != 2 || data[17] != 1)
        return 15;
    if (dhcp(1) || dhcp(3))
        return 20;
    if (REG(FIXTURE) == 2)
        return echo_test();
    r.io.io_Command = CMD_READ;
    SendIO(&r.io);
    AbortIO(&r.io);
    if (WaitIO(&r.io) != IOERR_ABORTED)
        return 16;
    r.len = 1501;
    if (issue(CMD_WRITE) != 6)
        return 17;
    if (issue(OFFLINE) || issue(CMD_READ) != 10)
        return 18;
    return mock();
}
int run(void) {
    SysBase = *(struct ExecBase **)4;
    if (REG(ID) != NIC_MAGIC || (REG(FIXTURE) != 1 && REG(FIXTURE) != 2))
        return 10;
    struct MsgPort *p = CreateMsgPort();
    if (!p)
        return 19;
    r.io.io_Message.mn_Length = sizeof r;
    r.io.io_Message.mn_ReplyPort = p;
    r.manage = tags;
    int rc = 11;
    if (!OpenDevice((CONST_STRPTR) "DEVS:Networks/" NAME, 0, &r.io, 0)) {
        rc = check();
        CloseDevice(&r.io);
    }
    DeleteMsgPort(p);
    return rc;
}
