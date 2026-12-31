// SPDX-License-Identifier: MIT
// ROM-free sequences exercise the public C adapter, including external waits.
#include "cpu00.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint8_t ram[1<<24];
static cycle00 logbuf[256];
static unsigned count, delay, level, bad;
static int64_t now;
static cpu00 *cpu;
static int trace;
static unsigned sequence;
static int64_t raise_at;
static int reply;
static unsigned device_vector, ack_wait, attempts;

static void word(unsigned a, unsigned data) {
    ram[a] = data >> 8;
    ram[a+1] = data;
}

static unsigned readword(unsigned a) {
    return (ram[a] << 8) | ram[a+1];
}

static uint8_t advance(void *ctx, int64_t clock) {
    CHECK(ctx == ram && clock >= now);
    now = clock;
    if (raise_at && clock >= raise_at) level = 4;
    return level;
}

static uint16_t wait_for_slot(void *ctx, const cycle00 *e) {
    CHECK(ctx == ram && e->clock == now);
    if (e->kind == CPU00_ACK) {
        ++attempts;
        if (ack_wait) {
            --ack_wait;
            level = 6; // IPL changed after acceptance. Keep the original vector.
            return 2;
        }
    }
    return e->address == 0x200 ? delay : 0;
}

static int access_bus(void *ctx, cycle00 *e) {
    CHECK(ctx == ram && e->clock == now);
    CHECK(count < sizeof(logbuf)/sizeof(*logbuf));
    unsigned a = e->address;
    CHECK(a < sizeof ram && (e->lanes != 3 || !(a & 1)));
    int fault = bad && bad == a;
    if (!fault && e->kind == CPU00_READ) {
        e->data = e->lanes == 3 ? readword(a) : ram[a];
    } else if (!fault && e->kind == CPU00_WRITE) {
        if (e->lanes == 3) word(a, e->data);
        else ram[a] = e->data;
    }
    if (trace) printf("%u,%" PRId64 ",%c,%06x,%04x,%d,%d,%d,%d\n", sequence, now,
        "RWI"[e->kind], a, e->data, e->lanes, e->fc, e->ipl, fault);
    logbuf[count++] = *e;
    if (e->kind == CPU00_ACK) {
        e->data = device_vector;
        return reply;
    }
    return fault;
}

static state00 state(void) {
    state00 s;
    cpu00_get(cpu, &s);
    return s;
}

static void start(unsigned op, unsigned next) {
    memset(ram, 0, sizeof ram);
    count = delay = level = bad = 0;
    now = raise_at = 0;
    reply = CPU00_AUTO;
    device_vector = ack_wait = attempts = 0;
    ++sequence;
    state00 s = {.ssp=0x8000, .pc=0x100, .sr=0x2000, .ir=op, .next=next};
    word(0x100, op);
    word(0x102, next);
    cpu00_seed(cpu, &s);
}

static void reset(void) {
    start(0x4e71, 0x4e71);
    word(2, 0x8000);
    word(6, 0x100);
    CHECK(cpu00_reset(cpu) == 0);
    CHECK(state().pc == 0x100 && state().ssp == 0x8000 && state().ir == 0x4e71);
    CHECK(count == 6 && now == 40);
    CHECK(cpu00_step(cpu) == 4);
}

static void reset_fault(void) {
    start(0x4e71, 0x4e71);
    bad = 2;
    CHECK(cpu00_reset(cpu) == -1);
    bad = 0;
    word(6, 0x100);
    CHECK(cpu00_reset(cpu) == 0 && state().pc == 0x100);
}

static void byte_shift(void) {
    start(0xe502, 0x4e71); // ASL.B #2,D2 must leave the upper 24 bits alone
    state00 s = state();
    s.d[2] = 0xcdfb7fbe;
    cpu00_seed(cpu, &s);
    CHECK(cpu00_step(cpu) == 10 && state().d[2] == 0xcdfb7ff8);
}

static void contention(void) {
    for (int extra = 0; extra <= 8; extra += 2) {
        start(0x2039, 0xab00); // MOVE.L $AB000200,D0
        word(0x104, 0x200);
        word(0x200, 0xdead);
        word(0x202, 0xbeef);
        delay = extra;
        if (extra == 8) raise_at = 14; // IPL changes while waiting for the grant
        CHECK(cpu00_step(cpu) == 20 + extra && state().d[0] == 0xdeadbeef);
        CHECK(count == 5 && now == cpu00_clock(cpu));
        const unsigned addresses[] = {0x104, 0x106, 0x200, 0x202, 0x108};
        for (unsigned i=0; i<count; i++) {
            cycle00 e = logbuf[i];
            CHECK(e.ipl == ((extra == 8 && i >= 2) ? 4 : 0));
            CHECK(e.address == addresses[i] && e.kind == CPU00_READ && e.lanes == 3);
            CHECK(e.fc == ((i == 2 || i == 3) ? 5 : 6));
            CHECK(e.clock == 2 + 4*i + (i >= 2 ? extra : 0));
        }
    }
}

static void bytes(void) {
    for (unsigned lane=0; lane<2; ++lane) {
        start(0x1080, 0x4e71); // MOVE.B D0,(A0)
        state00 s = state();
        s.a[0] = 0xff000200 + lane;
        s.d[0] = 0x123456ab;
        s.sr = 0;
        cpu00_seed(cpu, &s);
        delay = 4;
        CHECK(cpu00_step(cpu) == (lane ? 8 : 12));
        CHECK(count == 2 && logbuf[0].fc == 1 && logbuf[1].fc == 2);
        CHECK(logbuf[0].kind == CPU00_WRITE && logbuf[0].lanes == 2-lane);
        CHECK(readword(0x200) == (lane ? 0xab : 0xab00));
    }
}

static void prefetch(void) {
    start(0x3080, 0x7201); // MOVE.W D0,(A0) overwrites queued MOVEQ #1,D1
    state00 s = state();
    s.a[0] = 0x102;
    s.d[0] = 0x7202;
    word(0x104, 0x60fc); // BRA.S $102 refills the queue
    cpu00_seed(cpu, &s);
    CHECK(cpu00_step(cpu) == 8 && readword(0x102) == 0x7202);
    CHECK(cpu00_step(cpu) == 4 && state().d[1] == 1);
    CHECK(cpu00_step(cpu) == 10 && state().pc == 0x102);
    CHECK(cpu00_step(cpu) == 4 && state().d[1] == 2);
}

static void multiple(void) {
    start(0x48e7, 0xc000); // MOVEM.L D0-D1,-(SP)
    state00 s = state();
    s.d[0] = 0x12345678;
    s.d[1] = 0x9abcdef0;
    cpu00_seed(cpu, &s);
    CHECK(cpu00_step(cpu) == 24 && state().ssp == 0x7ff8);
    CHECK(count == 6);
    for (unsigned i=1; i<=4; ++i) {
        CHECK(logbuf[i].kind == CPU00_WRITE && logbuf[i].address == 0x8000-2*i);
        CHECK(logbuf[i].clock == 2+4*i);
    }
    CHECK(readword(0x7ff8) == 0x1234 && readword(0x7ffa) == 0x5678);
    CHECK(readword(0x7ffc) == 0x9abc && readword(0x7ffe) == 0xdef0);
}

static void fault(unsigned vector) {
    start(0x3010, 0x4e71); // MOVE.W (A0),D0
    state00 s = state();
    s.a[0] = vector == 3 ? 0x201 : 0x200;
    bad = vector == 2 ? 0x200 : 0;
    word(4*vector+2, 0x400);
    word(0x400, 0x4e71);
    cpu00_seed(cpu, &s);
    int64_t clocks = cpu00_step(cpu);
    CHECK(state().pc == 0x400 && state().ssp == 0x7ff2);
    CHECK(readword(0x7ff6) == s.a[0] && readword(0x7ff8) == s.ir);
    CHECK(readword(0x7ffa) == s.sr && readword(0x7ffe) == 0x102);
    CHECK((readword(0x7ff2) & 31) == 0x15); // data read, supervisor
    CHECK(clocks == (vector == 3 ? 58 : 60));
    if (vector == 3) {
        for (unsigned i=0; i<count; i++) CHECK(logbuf[i].address != 0x200);
    }
    fprintf(stderr, "vector %u clocks=%" PRId64 "\n", vector, clocks);
}

static void arithmetic(void) {
    const unsigned operand[] = {0, 1, 0x5555, 0xffff};
    for (unsigned i=0; i<4; ++i) {
        start(0xc0c1, 0x4e71); // MULU D1,D0
        state00 s = state();
        s.d[0] = 123;
        s.d[1] = operand[i];
        cpu00_seed(cpu, &s);
        int64_t clocks = cpu00_step(cpu);
        CHECK(state().d[0] == operand[i]*123);
        CHECK(clocks == 38 + 2*__builtin_popcount(operand[i]));
    }
    for (unsigned i=0; i<3; ++i) {
        start(0x80c1, 0x4e71); // DIVU D1,D0
        state00 s = state();
        s.d[0] = i == 0 ? 0 : i == 1 ? 65535 : 100000;
        s.d[1] = 3;
        unsigned result = (s.d[0]%3 << 16) | (s.d[0]/3);
        cpu00_seed(cpu, &s);
        int64_t clocks = cpu00_step(cpu);
        CHECK(state().d[0] == result);
        const unsigned expected[] = {136, 122, 126};
        CHECK(clocks == expected[i] && count == 1 && logbuf[0].clock == clocks-2);
        fprintf(stderr, "DIVU %u clocks=%" PRId64 " prefetch=%" PRId64 "\n", i, clocks, logbuf[0].clock);
    }
}

static void tas(void) {
    start(0x4ad0, 0x4e71); // TAS (A0)
    state00 s = state();
    s.a[0] = 0x201;
    cpu00_seed(cpu, &s);
    CHECK(cpu00_step(cpu) == 14 && count == 3);
    CHECK(logbuf[0].clock == 2 && logbuf[0].kind == CPU00_READ);
    CHECK(logbuf[1].clock == 8 && logbuf[1].kind == CPU00_WRITE);
    CHECK(logbuf[0].address == 0x201 && logbuf[1].address == 0x201);
    CHECK(ram[0x201] == 0x80 && (state().sr & 15) == 4);
}

static void trapv(void) {
    for (int v=0; v<=1; ++v) {
        start(0x4e76, 0x4e71);
        state00 s = state();
        s.sr = v << 1;  // user mode
        cpu00_seed(cpu, &s);
        word(7*4+2, 0x600);
        CHECK(cpu00_step(cpu) == (v ? 34 : 4));
        CHECK(state().pc == (v ? 0x600 : 0x102));
        if (v) CHECK(readword(0x7ffa) == 2 && readword(0x7ffe) == 0x102);
    }
}

static void wrap(void) {
    start(0x2010, 0x4e71); // MOVE.L (A0),D0 across the physical address limit
    state00 s = state();
    s.a[0] = 0xfffffe;
    word(0xfffffe, 0x1234);
    word(0, 0x5678);
    cpu00_seed(cpu, &s);
    CHECK(cpu00_step(cpu) == 12 && state().d[0] == 0x12345678);
    CHECK(logbuf[0].address == 0xfffffe && logbuf[1].address == 0);
}

static void interrupt(void) {
    start(0x4e72, 0x2200); // STOP with IPL mask 2
    word(0x104, 0x4e71);
    word(4*27+2, 0x500);
    word(0x500, 0x4e73); // RTE
    CHECK(cpu00_step(cpu) == 4 && cpu00_stopped(cpu));
    level = 2;
    for (int i=0; i<4; ++i) cpu00_step(cpu);
    CHECK(cpu00_stopped(cpu) && !count);
    level = 3;
    cpu00_ipl(cpu, 3);
    for (int i=0; i<8 && state().pc != 0x500; ++i) cpu00_step(cpu);
    CHECK(!cpu00_stopped(cpu) && state().pc == 0x500);
    CHECK(state().ssp == 0x7ffa && readword(0x7ffa) == 0x2200 && readword(0x7ffe) == 0x104);
    unsigned ack = 0;
    for (unsigned i=0; i<count; ++i) {
        cycle00 e = logbuf[i];
        if (e.kind == CPU00_ACK) {
            ++ack;
            CHECK(e.fc == 7 && e.ipl == 3 && e.data == 3 && e.address == 0xfffff7);
        }
    }
    CHECK(ack == 1);
    level = 0;
    cpu00_ipl(cpu, 0);
    CHECK(cpu00_step(cpu) == 20 && state().pc == 0x104 && state().ssp == 0x8000);
}

static void trap_return(void)
{
    start(0x4e43,0x4e71); // user TRAP #3
    state00 s=state();
    s.sr=0x11;
    s.usp=0x3000;
    word(4*35+2,0x400);
    word(0x400,0x4e73);
    cpu00_seed(cpu,&s);
    CHECK(cpu00_step(cpu)==34 && state().pc==0x400);
    CHECK(state().ssp==0x7ffa && state().usp==0x3000 && (state().sr&0x2000));
    CHECK(readword(0x7ffa)==s.sr && readword(0x7ffe)==0x102);
    CHECK(cpu00_step(cpu)==20 && state().pc==0x102 && state().sr==s.sr);
    CHECK(state().usp==0x3000 && state().ssp==0x8000);
}

static void tas_wait(void)
{
    start(0x4ad0,0x4e71);
    state00 s=state();
    s.a[0]=0x200;
    ram[0x200]=0x41;
    delay=4;
    raise_at=4;
    cpu00_seed(cpu,&s);
    CHECK(cpu00_step(cpu)==22 && count==3);
    CHECK(logbuf[0].clock==6 && logbuf[0].kind==CPU00_READ && logbuf[0].ipl==4);
    CHECK(logbuf[1].clock==16 && logbuf[1].kind==CPU00_WRITE && logbuf[1].lanes==2);
    CHECK(ram[0x200]==0xc1 && !(state().sr&15));
}

static void acknowledge(void)
{
    const int modes[] = {CPU00_AUTO, CPU00_VECTOR, CPU00_UNINITIALIZED, CPU00_SPURIOUS};
    const unsigned vectors[] = {27, 0x68, 15, 24};
    int64_t base = 0;
    for (unsigned i=0; i<4; ++i) for (unsigned waits=0; waits<=3; waits+=3) {
        start(0x4e72, 0x2200);
        word(0x104, 0x4e71);
        word(4*vectors[i]+2, 0x600);
        word(0x600, 0x4e73);
        CHECK(cpu00_step(cpu)==4 && cpu00_stopped(cpu));
        reply = modes[i];
        device_vector = 0x68;
        ack_wait = waits;
        level = 3;
        cpu00_ipl(cpu, level);
        for (int t=0; t<6 && cpu00_stopped(cpu); ++t) CHECK(cpu00_step(cpu)>0);
        CHECK(state().pc==0x600 && attempts==waits+1 && !cpu00_halted(cpu));
        CHECK(readword(0x7ffa)==0x2200 && readword(0x7ffe)==0x104);
        unsigned n=0;
        for (unsigned j=0; j<count; ++j) if (logbuf[j].kind==CPU00_ACK) {
            cycle00 e=logbuf[j];
            ++n;
            CHECK(e.address==0xfffff7 && e.fc==7 && e.lanes==1 && e.data==3);
            CHECK(e.ipl==(waits ? 6 : 3));
        }
        CHECK(n==1);
        if (!i && !waits) base=now;
        CHECK(now==base+2*waits);
    }
}

static void cmpm_fault(void)
{
    for (int dst=0; dst<=1; ++dst) {
        start(0xbb8c,0x4e71); // CMPM.L (A4)+,(A5)+
        state00 s=state();
        s.a[4]=dst ? 0x200 : 0x414243;
        s.a[5]=dst ? 0x414243 : 0x300;
        word(14,0x400);
        cpu00_seed(cpu,&s);
        CHECK(cpu00_step(cpu)>0 && state().pc==0x400);
        CHECK(state().a[4]==(dst ? 0x204 : 0x414243));
        CHECK(state().a[5]==s.a[5]);
        CHECK(readword(0x7ff4)==0x41 && readword(0x7ff6)==0x4243);
    }
}

static void faults(void)
{
    for (int write=0; write<=1; ++write) {
        start(write ? 0x2080 : 0x2010, 0x4e71); // MOVE.L D0,(A0) or (A0),D0
        state00 s=state();
        s.a[0]=0x200;
        s.d[0]=0x12345678;
        s.sr=0;
        s.usp=0x3000;
        word(10,0x400);
        word(0x400,0x4e71);
        bad=0x202;
        cpu00_seed(cpu,&s);
        CHECK(cpu00_step(cpu)>0 && state().pc==0x400);
        CHECK(state().ssp==0x7ff2 && state().usp==0x3000);
        CHECK((readword(0x7ff2)&31)==(write ? 1 : 17));
        CHECK(readword(0x7ff6)==0x202 && readword(0x7ff8)==s.ir);
        CHECK(readword(0x200)==(write ? 0x1234 : 0) && !readword(0x202));
    }
    // A fault while stacking the address-error frame cannot recurse.
    start(0x3010,0x4e71);
    state00 s=state();
    s.a[0]=0x201;
    s.ssp=0x8001;
    cpu00_seed(cpu,&s);
    cpu00_step(cpu);
    CHECK(cpu00_halted(cpu));
    unsigned before=count;
    cpu00_step(cpu);
    CHECK(count==before && cpu00_halted(cpu));
    word(2,0x8000);
    word(6,0x100);
    CHECK(!cpu00_reset(cpu) && !cpu00_halted(cpu));
}

static void nmi(void)
{
    start(0x4e72,0x2700);
    word(4*31+2,0x500);
    word(0x500,0x4e71);
    word(0x502,0x4e71);
    CHECK(cpu00_step(cpu)==4);
    level=7;
    cpu00_ipl(cpu,level);
    for (int i=0; i<6 && cpu00_stopped(cpu); ++i) CHECK(cpu00_step(cpu)>0);
    CHECK(state().pc==0x500 && readword(0x7ffa)==0x2700);
    CHECK(cpu00_step(cpu)==4 && state().pc==0x502 && attempts==1);
}

int main(int argc, char **argv) {
    trace = argc == 2 && !strcmp(argv[1], "--trace");
    if (trace) puts("sequence,clock,kind,address,data,lanes,fc,ipl,fault");
    cpu = cpu00_create((bus00){ram, advance, wait_for_slot, access_bus});
    CHECK(cpu);
    reset();
    reset_fault();
    byte_shift();
    contention();
    bytes();
    prefetch();
    multiple();
    wrap();
    arithmetic();
    tas();
    trapv();
    fault(3);
    fault(2);
    interrupt();
    trap_return();
    tas_wait();
    cpu00_destroy(cpu);
    cpu=cpu00_create((bus00){ram,advance,wait_for_slot,access_bus,1});
    CHECK(cpu);
    acknowledge();
    nmi();
    cmpm_fault();
    faults();
    cpu00_destroy(cpu);
    fprintf(stderr, "68000 bus checks passed\n");
}
