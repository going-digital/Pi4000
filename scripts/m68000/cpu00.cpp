// SPDX-License-Identifier: MIT
#include "cpu00.h"
#include "Moira.h"
#include <cstdlib>

using namespace moira;
struct cpu00 final : Moira {
    bus00 bus;
    bool seeding = false;

    explicit cpu00(bus00 b) : bus(b) { setModel(CPUModel::M68000); }

    void sync(int cycles) override {
        Moira::sync(cycles);
        if (!seeding && bus.advance) setIPL(bus.advance(bus.context, getClock()) & 7);
    }

    u16 transfer(u32 addr, bool word, bool write, u16 data = 0) {
        if (seeding) return 0;
        cycle00 event{};
        event.clock = getClock();
        event.address = addr & 0xffffff;
        event.kind = write ? CPU00_WRITE : CPU00_READ;
        event.lanes = word ? 3 : (addr & 1) ? 1 : 2;
        event.fc = getFC();
        event.ipl = getIPL();
        event.data = data;
        waitForBus(event);
        if (bus.access(bus.context, &event)) throw BusError(event.address);
        return event.data;
    }

    void waitForBus(cycle00 &event) {
        if (bus.wait) {
            do {
                auto extra = bus.wait(bus.context, &event);
                if (!extra) break;
                sync(extra);
                event.clock = getClock();
                event.ipl = getIPL();
            } while (bus.retry_wait);
        }
    }

    u8 read8(u32 a) const override { return const_cast<cpu00 *>(this)->transfer(a, false, false); }
    u16 read16(u32 a) const override { return const_cast<cpu00 *>(this)->transfer(a, true, false); }
    void write8(u32 a, u8 v) const override { const_cast<cpu00 *>(this)->transfer(a, false, true, v); }
    void write16(u32 a, u16 v) const override { const_cast<cpu00 *>(this)->transfer(a, true, true, v); }
    // A 68000 must never bypass the timed pair of 16-bit accesses.
    u32 read32(u32) const override { std::abort(); }
    void write32(u32, u32) const override { std::abort(); }

    IrqMode readIrqVector(u8 level, u8 *vector) const override {
        cycle00 ack{getClock(), 0xfffff1u | (unsigned(level) << 1), level,
                    CPU00_ACK, 1, 7, getIPL()};
        // Acknowledge bus errors select the spurious vector, never vector 2.
        const_cast<cpu00 *>(this)->waitForBus(ack);
        switch (bus.access(bus.context, &ack)) {
            case CPU00_AUTO: return IrqMode::AUTO;
            case CPU00_VECTOR: *vector = u8(ack.data); return IrqMode::USER;
            case CPU00_UNINITIALIZED: return IrqMode::UNINITIALIZED;
            default: return IrqMode::SPURIOUS;
        }
    }

#ifdef AMIGA_STOCK
    void willExecute(M68kException exc, u16) override {
        // Pinned Moira also applies MAME's +2 adjustment to DEFAULT on an
        // odd CMPM.L source. A500 addrerr25 shows the original An instead.
        // An even source followed by a failing destination must stay advanced.
        if (exc != M68kException::ADDRESS_ERROR || (getIRD() & 0xf1f8) != 0xb188) return;
        int src = getIRD() & 7;
        if (getA(src) & 1) setA(src, getA(src) - 2);
    }
#endif

    void seed(const state00 &s) {
        seeding = true;
        setIPL(0);
        reset();
        setSR(s.sr);
        setUSP(s.usp);
        setISP(s.ssp);
        for (int i = 0; i < 8; ++i) setD(i, s.d[i]);
        for (int i = 0; i < 7; ++i) setA(i, s.a[i]);
        setPC(s.pc);
        setPC0(s.pc);
        queue.ird = s.ir;
        queue.irc = s.next;
        setClock(0);
        seeding = false;
    }
};

cpu00 *cpu00_create(bus00 b) {
    try { return b.access ? new cpu00(b) : nullptr; }
    catch (...) { return nullptr; }
}
void cpu00_destroy(cpu00 *c) { delete c; }
int cpu00_reset(cpu00 *c) {
    // A failed reset-vector fetch cannot build an exception frame.
    try { c->reset(); return 0; }
    catch (...) { return -1; }
}
void cpu00_ipl(cpu00 *c, uint8_t level) { c->setIPL(level & 7); }
int64_t cpu00_step(cpu00 *c) {
    auto begin = c->getClock();
    try { c->execute(); }
    catch (...) { return -1; }
    return c->getClock() - begin;
}
int64_t cpu00_clock(const cpu00 *c) { return c->getClock(); }
int cpu00_halted(const cpu00 *c) { return c->isHalted(); }
int cpu00_stopped(const cpu00 *c) { return c->isStopped(); }
void cpu00_get(const cpu00 *c, state00 *s) {
    for (int i = 0; i < 8; ++i) s->d[i] = c->getD(i);
    for (int i = 0; i < 7; ++i) s->a[i] = c->getA(i);
    s->usp = c->getUSP();
    s->ssp = c->getISP();
    s->pc = c->getPC();
    s->sr = c->getSR();
    s->ir = c->getIRD();
    s->next = c->getIRC();
}
void cpu00_seed(cpu00 *c, const state00 *s) { c->seed(*s); }
