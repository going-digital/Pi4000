// SPDX-License-Identifier: MIT
// SingleStepTests/m68000 binary v1. This uses the pinned upstream file reader.
#include "SSTFile.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include "cpu00.h"
#include <iostream>
#include <vector>

static uint8_t ram[1 << 24];
static std::vector<uint32_t> dirty;
static std::vector<cycle00> events;

static void store(uint32_t addr, uint8_t value) {
    dirty.push_back(addr);
    ram[addr] = value;
}

static int access00(void *, cycle00 *e) {
    const auto a = e->address;
    if (e->kind == CPU00_READ) {
        e->data = e->lanes == 3 ? ram[a] * 256 + ram[a+1] : ram[a];
    } else if (e->kind == CPU00_WRITE) {
        if (e->lanes == 3) store(a, e->data >> 8);
        store(a + (e->lanes == 3), e->data);
    }
    events.push_back(*e);
    return 0;
}

static bool bus_matches(const sst::Test &t) {
    int64_t clock = 0;
    size_t i = 0;
    for (auto &b : t.bus) {
        using B = sst::Bus;
        // No address strobe on aborted address-error cycles. Keep their timing.
        if (b.type != B::IDLE && b.type != B::READ_AE && b.type != B::WRITE_AE) {
            if (i == events.size()) return false;
            auto &got = events[i++];
            int lanes = 2*b.uds + b.lds;
            auto addr = (b.addr & 0xfffffe) | (lanes == 1);
            auto value = lanes == 3 ? b.data : (b.data >> (b.uds ? 8 : 0)) & 255;
            if (got.clock != clock+2 || got.fc != b.fc || got.address != addr ||
                got.data != value || got.lanes != lanes ||
                got.kind != (b.type == B::WRITE ? CPU00_WRITE : CPU00_READ)) return false;
        }
        clock += b.cycles;
    }
    return i == events.size();
}

// Optional diagnostics keep the standard CSV and failure status unchanged.
static FILE *differences;
struct Stats {
    unsigned total = 0, failed = 0, state = 0, time = 0, bus = 0, queue = 0;
};

static void check(cpu00 *cpu, const sst::Test &t, Stats &stats) {
    for (auto a : dirty) ram[a] = 0;
    dirty.clear();
    events.clear();
    auto &start = t.initial;
    auto &end = t.final;
    for (auto [a, v] : start.ram) store(a & 0xffffff, v);
    state00 s{{}, {}, start.usp, start.ssp, start.sr, start.pc-4,
              start.prefetch[0], start.prefetch[1]};
    std::copy_n(start.d, 8, s.d);
    std::copy_n(start.a, 7, s.a);
    cpu00_seed(cpu, &s);
    auto clocks = cpu00_step(cpu);
    cpu00_get(cpu, &s);
    auto pc = s.pc + (cpu00_stopped(cpu) ? 0 : 4);
    bool state = std::equal(s.d, s.d+8, end.d) && std::equal(s.a, s.a+7, end.a)
        && s.usp == end.usp && s.ssp == end.ssp && !((s.sr ^ end.sr) & 0xa71f)
        && !((pc ^ end.pc) & 0xffffff);
    for (auto [a, v] : end.ram) state &= ram[a & 0xffffff] == v;
    bool bus = bus_matches(t);
    bool queue = s.ir == end.prefetch[0] && s.next == end.prefetch[1];
    ++stats.total;
    stats.state += !state;
    stats.time += clocks != t.cycles;
    stats.bus += !bus;
    stats.queue += !queue;
    if (!state || clocks != t.cycles || !bus || !queue) {
        if (differences) {
            bool ae = std::any_of(t.bus.begin(),t.bus.end(),[](const auto &b) {
                return b.type==sst::Bus::READ_AE || b.type==sst::Bus::WRITE_AE;
            });
            unsigned regs = 0;
            for (int j=0;j<8;++j) if (s.d[j]!=end.d[j]) regs |= 1u<<j;
            for (int j=0;j<7;++j) if (s.a[j]!=end.a[j]) regs |= 256u<<j;
            unsigned mem = 0;
            for (auto [a,v] : end.ram) mem += ram[a & 0xffffff]!=v;
            std::fprintf(differences,"%04x,%d,%d,%d,%d,%d,%04x,%u,%d,%d,%d\n",
                start.prefetch[0],ae,!state,!bus,clocks!=t.cycles,!queue,regs,mem,
                s.usp!=end.usp || s.ssp!=end.ssp,!!((pc^end.pc)&0xffffff),
                !!((s.sr^end.sr)&0xa71f));
        }
        if (!stats.failed++) std::cerr << t.name << " state=" << state
            << " clocks=" << clocks << "/" << t.cycles << " bus=" << bus
            << " queue=" << s.ir << "," << s.next << "/" << end.prefetch[0]
            << "," << end.prefetch[1] << '\n';
    }
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (auto path=std::getenv("SST_DIFFERENCES")) {
        differences=std::fopen(path,"wx");
        if (!differences) return 2;
        std::fputs("opcode,address_error,state,bus,cycles,queue,register_mask,memory_bytes,sp,pc,sr\n",differences);
    }
    auto cpu = cpu00_create({nullptr, nullptr, nullptr, access00});
    unsigned failures = 0;
    std::cout << "group,total,failed,state,clocks,bus,queue\n";
    for (int i = 1; i < argc; ++i) {
        sst::File file;
        if (!file.open(argv[i]) || !file.tests()) return 2;
        Stats stats;
        sst::Test test;
        while (file.tests()) {
            if (!file.next(test)) return 2;
            check(cpu, test, stats);
        }
        failures += stats.failed;
        std::cout << std::filesystem::path(argv[i]).stem().stem().string()
                  << ',' << stats.total << ',' << stats.failed << ',' << stats.state
                  << ',' << stats.time << ',' << stats.bus << ',' << stats.queue << '\n';
    }
    cpu00_destroy(cpu);
    if (differences && std::fclose(differences)) return 2;
    return failures ? 1 : 0;
}
