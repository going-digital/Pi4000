/* SPDX-License-Identifier: MPL-2.0
 * MC68060UM sections 4 and 8.4.4. Guest bus data is always big endian. */
#include "m060_runtime.h"
#include "m060_block.h"
#include "cm5_jit.h"
#ifdef CM5_STRICT_FP
#include "m060_precision.h"
#endif

void m060_begin(struct m060_exec *e, struct M68KState *c)
{
    struct m060_mmu *m = &e->mmu;
    if (m->root[0] != c->URP || m->root[1] != c->SRP || m->tcr != c->TCR ||
        m->ttr[0][0] != c->DTT0 || m->ttr[0][1] != c->DTT1 ||
        m->ttr[1][0] != c->ITT0 || m->ttr[1][1] != c->ITT1) {
        m060_flush(m, true, true, 0, false);
        m->root[0] = c->URP;
        m->root[1] = c->SRP;
        m->tcr = c->TCR;
        m->ttr[0][0] = c->DTT0;
        m->ttr[0][1] = c->DTT1;
        m->ttr[1][0] = c->ITT0;
        m->ttr[1][1] = c->ITT1;
    }
    e->retry_block = false;
    e->tail_branch = 0;
    e->block_words = 1;
    e->cache=(struct m060_cache_event){0};
    e->cpu = c;
    e->pc = c->PC;
    e->nread = e->count = e->reservation = e->fetched = 0;
    e->trace = !!(c->SR & SR_T1);
    e->entry_sp = c->A[7].u32;
    e->inhibit_irq = false;
    e->fslw = e->exception = e->op = 0;
    e->supervisor = (c->SR & SR_S) != 0;
    e->function = e->supervisor ? 5 : 1;
    __builtin_memcpy(e->before, c, sizeof(e->before));
}

static bool fault(struct m060_exec *e, enum m060_fault why, uint32_t va,
                  unsigned size, enum m060_access access, bool later, bool table)
{
    static const uint16_t cause[] = {
        [M060_ROOT] = 0x1000, [M060_POINTER] = 0x800, [M060_INDIRECT] = 0x400,
        [M060_PAGE] = 0x200, [M060_SUPERVISOR] = 0x100, [M060_WRITE_PROTECT] = 0x80
    };
    bool fetch = access == M060_FETCH, write = access == M060_WRITE;
    unsigned fc = fetch ? (e->supervisor ? 6 : 2) : e->function;
    /* SIZ encoding consumed by MMULib fault dispatch and the 060 ISP. */
    unsigned sz = size == 1 ? 1 : size == 2 ? 2 : size <= 4 ? 0 : 3;
    uint32_t status = (fc << 16) | (sz << 21) | (write ? 0x800000 : 0x1000000);
    if (fetch) status |= 0x8000;
    if (later || (fetch && va != e->pc)) status |= 0x8000000;
    if (e->mmu.transparent) status |= 8;
    if (e->cpu->BUSCR & 0x80000000u) status |= 0x2000000;
    if (!fetch && ((e->op & 0xffc0) == 0x4ac0 ||
        ((e->op & 0xf9c0) == 0x08c0 && (e->op & 0x600)))) status |= 0x3800000;
    e->fslw = status | (why == M060_BUS ? (table ? 0x40 : write ? 16 : 32) : cause[why]);
    e->fault_address = fetch ? e->pc : va;
    return false;
}

/* A ready prefix belongs to the interrupted execution context. An IRQ
 * handler can execute the same PC before the original task resumes. */
static bool retry_context(struct m060_exec *e, struct m060_retry *r)
{
    uint32_t stack=e->supervisor ? e->entry_sp : e->cpu->ISP.u32;
    return r && r->ready && r->pc==e->pc && r->frame==stack-16 &&
           r->supervisor==e->supervisor;
}

/* A MOVE can consume a device value, read another indirect pointer,
 * then fault on the destination. MOVEM may have consumed 15 registers.
 * Keep both read and write prefixes on the same format-4 frame. */
static bool same_instruction(struct m060_exec *e, struct m060_retry *r)
{
    return r->op==e->op && r->fetched==e->fetched &&
           !__builtin_memcmp(r->image,e->image,e->fetched);
}

static void save_prefix(struct m060_exec *e, unsigned stores)
{
    struct m060_retry *r=e->depth ? &e->retry[e->depth-1] : 0;
    if (!retry_context(e,r)) {
        if (e->depth==M060_RETRIES) { e->halted=true; return; }
        r=&e->retry[e->depth++];
    }
    r->ready=false;
    r->supervisor=e->supervisor;
    r->frame=(e->supervisor ? e->entry_sp : e->cpu->ISP.u32)-16;
    r->pc=e->pc;
    r->op=e->op;
    r->fetched=e->fetched;
    __builtin_memcpy(r->image,e->image,e->fetched);
    r->count=stores;
    r->nread=e->nread;
    __builtin_memcpy(r->done,e->writes,stores*sizeof(*r->done));
    __builtin_memcpy(r->reads,e->reads,e->nread*sizeof(*r->reads));
}

static bool read_operand(struct m060_exec *e, uint32_t va, uint8_t *data,
                         unsigned size, unsigned first, const uint32_t pa[2])
{
    struct m060_retry *r=e->depth ? &e->retry[e->depth-1] : 0;
    if (!retry_context(e,r)) r=0;
    for (unsigned off=0; off<size;) {
        unsigned page=off>=first;
        unsigned left=(page ? size : first)-off;
        unsigned n=left>=4 ? 4 : left>=2 ? 2 : 1;
        uint32_t address=pa[page]+off-(page ? first : 0);
        if (e->nread==M060_WRITES) { e->halted=true; return false; }
        struct m060_write *w=&e->reads[e->nread];
        w->va=va;
        w->pa=address;
        w->length=n;
        w->size=size;
        w->later=off;
        if (r && e->nread<r->nread) {
            struct m060_write *old=&r->reads[e->nread];
            if (same_instruction(e,r) && old->va==va && old->pa==address &&
                old->length==n && old->size==size && old->later==off) {
                *w=*old;
                __builtin_memcpy(data+off,w->data,n);
                ++e->nread;
                off+=n;
                continue;
            }
            /* A changed pointer invalidates all dependent transfers. */
            r->nread=e->nread;
            r->count=0;
        }
        if (!e->mmu.transfer(e->mmu.bus,address,data+off,n,false))
            return fault(e,M060_BUS,va,size,M060_READ,off!=0,false);
        __builtin_memcpy(w->data,data+off,n);
        ++e->nread;
        off+=n;
    }
    return true;
}

/* Resolve both pages before issuing a split write. A cross-page permission
 * failure must not touch the first page or a memory-mapped device. */
static inline __attribute__((always_inline)) bool
operand(struct m060_exec *e, uint32_t va, uint8_t *data, unsigned size,
        enum m060_access access)
{
    if (e->fslw || e->halted || !size || size > 16) return false;
    struct m060_mmu *m = &e->mmu;
    bool write = access == M060_WRITE;
#ifdef CM5_SHADOW_TRIAL
    if (m->tcr & 0x8000)
        m060_count(access==M060_FETCH ? M060_FETCHES : write ? M060_DATA_WRITES : M060_DATA_READS);
#endif
    bool super = access == M060_FETCH ? e->supervisor : !!(e->function & 4);
    uint32_t mask = (m->tcr & 0x4000) ? 8191 : 4095;
    unsigned first = (va | mask) - va + 1;
    if (first > size) first = size;
    uint32_t pa[2];
    unsigned pages = first < size ? 2 : 1;
    /* Never skip preflight of either half of a split access. */
    bool hit = pages==1 &&
#ifdef CM5_CPU_TRIAL
        !e->previous &&
#endif
        m060_atc_hit(m,va,super,access==M060_FETCH,write,pa);
    for (unsigned i = 0; !hit && i < pages; ++i) {
        enum m060_fault why = m060_translate(m, va + i*first, super, access == M060_FETCH,
                                             write, pa+i);
        if (why) return fault(e, why, va, size, access, i != 0, true);
    }
    /* Ordinary MOVE, MOVEM, CMPM and memory ADDX/SUBX. Never replay
     * instruction fetches, exception frames or atomic reservations. */
    unsigned line=e->op>>12;
    if (access==M060_READ && ((line>=1 && line<=3) ||
        (e->op&0xfb80)==0x4880 || (e->op&0xf138)==0xb108 ||
        (e->op&0xb138)==0x9108))
        return read_operand(e,va,data,size,first,pa);
    for (unsigned i = 0; i < pages; ++i) {
        unsigned n = i ? size-first : first;
        if (access==M060_FETCH && (va==e->pc || !(va&15))) {
            unsigned line=(va-(e->pc&~15u))/16;
            if (line<M060_LINES) e->lines[line]=pa[i]&~15u;
        }
        /* Check all destinations of a multi-store before issuing even
         * the first device write. No guest read follows these stores. */
        if (write && ((size==16 && e->op) || (e->op & 0xff80) == 0x4880 || (e->op & 0xff00) == 0xf200 ||
                      (e->op & 0xffc0) == 0xf300 || (e->op & 0xff00) == 0xf600 || (e->fetched && pages > 1))) {
            /* Match the physical adapter's bus widths, including the
             * three longwords of a single extended-precision operand. */
            for (unsigned off = 0; off < n;) {
                if (e->count == M060_WRITES) { e->halted = true; return false; }
                struct m060_write *w = &e->writes[e->count++];
                w->va = va;
                w->pa = pa[i]+off;
                w->size = size;
                w->length = n-off >= 4 ? 4 : n-off >= 2 ? 2 : 1;
                /* MA describes transfer order, not just page order. A
                 * long at page_end-3 issues two writes on page one. */
                w->later = i || (off && size == 4);
                __builtin_memcpy(w->data, data+i*first+off, w->length);
                off += w->length;
            }
            continue;
        }
        /* The chipset adapter breaks a three-byte fragment into a word
         * and a byte. Keep that boundary visible for read errors too. */
        if (!write && n == 3 && size == 4) {
            uint8_t *part = data + i*first;
            if (!m->transfer(m->bus, pa[i], part, 2, false))
                return fault(e, M060_BUS, va, size, access, i != 0, false);
            if (!m->transfer(m->bus, pa[i]+2, part+2, 1, false))
                return fault(e, M060_BUS, va, size, access, true, false);
            continue;
        }
        if (!m->transfer(m->bus, pa[i], data + i*first, n, write))
            return fault(e, M060_BUS, va, size, access, i != 0, false);
        if (write && m->invalidate) m->invalidate(m->bus, pa[i], n);
    }
    return true;
}

bool m060_operand(struct m060_exec *e, uint32_t va, uint8_t *data, unsigned size,
                  enum m060_access access)
{
    return operand(e, va, data, size, access);
}

/* Return false only for STXR contention. On a fault let the JIT leave
 * its retry loop so the dispatcher can deliver the access exception. */
bool m060_exclusive(struct m060_exec *e, uint32_t va, uint8_t *data, unsigned size)
{
    if (e->fslw || e->halted) return true;
    if (e->reservation != size || e->exclusive_va != va) return false;
    e->reservation = 0;
    uint32_t pa;
    enum m060_fault why = m060_translate(&e->mmu, va, !!(e->function & 4), false, true, &pa);
    if (why) {
        fault(e, why, va, size, M060_WRITE, false, true);
        return true;
    }
    int result = e->compare_exchange ? e->compare_exchange(pa, size, e->reserved, data) : -1;
    if (result < 0) {
        /* Device callbacks execute serially on the CPU thread. Never
         * poll a device register a second time to validate a reservation. */
        m060_operand(e, va, data, size, M060_WRITE);
        return true;
    }
    if (result && e->mmu.invalidate) e->mmu.invalidate(e->mmu.bus, pa, size);
    return result != 0;
}

static void put32(uint8_t *p, uint32_t n)
{
    p[0] = n >> 24; p[1] = n >> 16; p[2] = n >> 8; p[3] = n;
}

static bool commit_writes(struct m060_exec *e)
{
    struct m060_mmu *m = &e->mmu;
    unsigned count = e->count;
    e->count = 0;
    struct m060_retry *r = e->depth ? &e->retry[e->depth-1] : 0;
    unsigned skip = 0;
    if (e->op && retry_context(e,r)) {
        if (same_instruction(e,r) && count>=r->count) {
            for (; skip<r->count; ++skip) {
                struct m060_write *a = &e->writes[skip], *b = &r->done[skip];
                if (a->pa!=b->pa || a->va!=b->va || a->length!=b->length ||
                    a->size!=b->size || a->later!=b->later ||
                    __builtin_memcmp(a->data,b->data,a->length)) break;
            }
        }
        --e->depth;
    }
    for (unsigned i = skip; i < count; ++i) {
        struct m060_write *w = &e->writes[i];
        if (!m->transfer(m->bus, w->pa, w->data, w->length, true)) {
            if (e->op && (i || e->nread)) {
                save_prefix(e,i);
                e->nread=0; /* Already saved with the committed writes. */
            }
            return fault(e, M060_BUS, w->va, w->size, M060_WRITE, w->later, false);
        }
        if (m->invalidate) m->invalidate(m->bus, w->pa, w->length);
    }
    return true;
}

/* The saved context stores architectural SR (C/V already normalized). */
bool m060_frame(struct m060_exec *e, unsigned type, uint32_t first, uint32_t second)
{
    struct M68KState *c = e->cpu;
    unsigned fmt = type >> 12;
    unsigned length = fmt == 4 ? 16 : fmt == 2 || fmt == 3 ? 12 : 8;
    uint8_t frame[16], dest[4];
    /* A7 is authoritative in supervisor mode, including SR.M. */
    uint32_t sp = ((c->SR & SR_S) ? c->A[7].u32 : c->ISP.u32) - length;
    frame[0] = c->SR >> 8; frame[1] = c->SR;
    put32(frame+2, c->PC);
    frame[6] = type >> 8; frame[7] = type;
    put32(frame+8, fmt == 4 ? second : first);
    put32(frame+12, first);
    /* Resolve supervisor accesses independently of the faulting FC.
     * Failure during ordinary exception entry escalates once. */
    uint32_t saved = e->fslw;
    bool fatal = (type & 4095) == 8 || (type & 4095) == 12;
    e->function = 5;
    e->op = 0;
    e->fslw = 0;
    e->count = 0;
    if (!m060_operand(e, sp, frame, length, M060_WRITE) ||
        !commit_writes(e) ||
        !m060_operand(e, c->VBR + (type & 4095), dest, 4, M060_READ)) {
        if (!fatal && !e->halted)
            return m060_frame(e, 0x4008, e->fslw, e->fault_address);
        e->halted = true;
        return false;
    }
    e->fslw = saved;
    if (!(c->SR & SR_S)) c->USP.u32 = c->A[7].u32;
    c->A[7].u32 = c->ISP.u32 = c->MSP.u32 = sp;
    c->PC = (uint32_t)dest[0]<<24 | (uint32_t)dest[1]<<16 | dest[2]<<8 | dest[3];
    c->SR = (c->SR & 0x171f) | SR_S;
    c->BUSCR = m060_shadow_locks(c->BUSCR);
    return true;
}

/* Saved SR has architectural C/V ordering. Bit n of each mask is
 * the result for NZVC=n, with odd conditions the inverse of even. */
static bool branch_taken(unsigned condition, unsigned sr)
{
    static const uint16_t masks[8] = {
        0xffff, 0x0505, 0x5555, 0x0f0f, 0x3333, 0x00ff, 0xcc33, 0x0c03
    };
    return ((masks[condition>>1] >> (sr&15)) ^ condition) & 1;
}

bool m060_finish(struct m060_exec *e)
{
    if (e->halted) return false;
    /* A format-3 FP exception is post-instruction. The result must be
     * visible to the handler unless the destination itself faulted. */
    if (!e->fslw && (!e->exception || (e->exception >> 12)==3)) {
        commit_writes(e);
        if (e->halted) return false;
    }
    if (e->fslw) {
        __builtin_memcpy(e->cpu, e->before, sizeof(e->before));
        /* A translation fault can preempt the retry before commit. Bind
         * its prefix to the new frame so RTE can also abandon it. */
        struct m060_retry *r=e->depth ? &e->retry[e->depth-1] : 0;
        if (e->nread && (!retry_context(e,r) || e->nread>r->nread))
            save_prefix(e,0);
        else if (retry_context(e,r)) r->ready=false;
        if (e->halted) return false;
        return m060_frame(e, 0x4008, e->fslw, e->fault_address);
    }
    if (e->exception) return m060_frame(e, e->exception, e->first, e->second);
    if (e->depth && e->op==0x4e73) {
        struct m060_retry *r = &e->retry[e->depth-1];
        if (r->frame==e->entry_sp && !r->ready) {
            if (r->pc==e->cpu->PC) r->ready = true;
            else --e->depth; /* Handler deliberately skipped the instruction. */
        }
    }
    /* The branch itself has no data cycles. Never fetch its target
     * here: the next dispatch performs translation and protection there. */
    if (e->tail_branch && e->cpu->PC == e->pc + 2*e->block_words) {
        unsigned op=e->tail_branch;
        e->cpu->PC += 2;
        if (branch_taken((op>>8)&15,e->cpu->SR))
            e->cpu->PC += (int8_t)op;
        e->cpu->INSN_COUNT++;
    }
    if (e->trace) {
        e->inhibit_irq = true;
        return m060_frame(e, 0x2024, e->pc, 0);
    }
    return true;
}

bool m060_interrupt(struct m060_exec *e, unsigned level)
{
    struct M68KState *c = e->cpu;
    if (!level || level > 7 || (level < 7 && level <= ((c->SR & SR_IPL) >> SRB_IPL)))
        return false;
    if (!m060_frame(e, 0x60 + level*4, 0, 0) || e->fslw) return false;
    c->SR = (c->SR & ~SR_IPL) | (level << SRB_IPL);
    return true;
}

/* MC68060UM 5.2, 5.3 and Appendix D. The address is physical:
 * no ATC lookup, bus callback or possible operand fault is involved. */
static bool cache_control(struct m060_exec *e, uint16_t op)
{
    struct M68KState *c=e->cpu;
    if ((op&0xfffe)==0x4e7a) {
        unsigned ext=m060_window(e,e->pc+2,2);
        if ((ext&0xfff)!=2) return false;
        if (!e->supervisor) { e->exception=32; return true; }
        unsigned n=(ext>>12)&7;
        uint32_t *reg=(ext&0x8000) ? &c->A[n].u32 : &c->D[n].u32;
        if (op&1) {
            uint32_t value=*reg & M060_CACR_READBACK;
            if ((value^c->CACR)&0xe000) e->cache.actions=M060_IC_INVALIDATE;
            c->CACR=value;
        } else {
            *reg=c->CACR & M060_CACR_READBACK;
            if ((ext>>12)==15) c->ISP.u32=c->MSP.u32=*reg;
        }
        c->PC+=4;
        return true;
    }
    if ((op&0xff00)!=0xf400) return false;
    unsigned scope=op&24;
    if (!scope) { e->exception=16; return true; }
    if (!e->supervisor) { e->exception=32; return true; }
    struct m060_cache_event *event=&e->cache;
    event->mask=scope==8 ? ~15u : scope==16 ? ((c->TCR&0x4000) ? ~8191u : ~4095u) : 0;
    event->base=c->A[op&7].u32 & event->mask;
    if (op&128) event->actions|=M060_IC_INVALIDATE;
    if (op&64) {
        if (op&32) event->actions|=M060_DC_PUSH;
        if (!(op&32) || !(c->CACR&0x10000000)) event->actions|=M060_DC_INVALIDATE;
    }
    c->PC+=2;
    return true;
}

void m060_evict(const struct m060_cache_event *event, struct m060_slot *slots, unsigned count)
{
    if (!(event->actions&M060_IC_INVALIDATE)) return;
    for (unsigned i=0;i<count;i++) {
        struct m060_slot *s=slots+i;
        if (!s->bytes) continue;
        unsigned lines=((s->pc&15)+s->bytes+15)/16;
        for (unsigned j=0;j<lines;j++) {
            if ((s->lines[j]&event->mask)==event->base) {
                s->bytes=0;
                break;
            }
        }
    }
}

bool m060_control(struct m060_exec *e, uint16_t op)
{
    struct M68KState *c = e->cpu;
    if (cache_control(e,op)) return true;
    if (op==0x4e70 && !e->supervisor) { e->exception=32; return true; }
    if (op>=0x1000 && op<0x4000 && m060_bad_move(op)) {
        e->exception=16;
        return true;
    }
    if (op == 0x4e72 && e->trace && e->supervisor) {
        /* Traced STOP loads SR but does not wait for an interrupt. */
        c->SR = m060_window(e, e->pc+2, 2) & SR_ALL;
        if (!(c->SR & SR_S)) {
            c->ISP.u32 = c->MSP.u32 = c->A[7].u32;
            c->A[7].u32 = c->USP.u32;
        }
        c->PC += 4;
        return true;
    }
    bool plpa = m060_plpa(op);
    if (!plpa && (op & 0xffe0) != 0xf500) return false;
    if (!e->supervisor) {
        e->exception = 8*4;
        return true;
    }
    unsigned reg = op & 7;
    uint32_t va = c->A[reg].u32;
    e->function = c->DFC & 7;
    bool super = (e->function & 4) != 0;
    if (plpa) {
        bool write = !(op & 0x40);
        uint32_t pa;
        enum m060_fault why = m060_translate(&e->mmu, va, super, false, write, &pa);
        if (why) {
            fault(e, why, va, 4, write ? M060_WRITE : M060_READ, false, true);
            return true;
        }
        c->A[reg].u32 = pa;
        if (reg == 7) c->ISP.u32 = c->MSP.u32 = pa;
    } else {
        m060_flush(&e->mmu, op & 16, op & 8, va, super);
    }
    c->PC += 2;
    return true;
}

/* Length decoding can look ahead even for a one-word instruction. Never
 * issue a speculative fetch across an unmapped page for that lookahead. */
uint64_t m060_window(const struct m060_exec *e, uint32_t addr, unsigned n)
{
    uint32_t off = addr - e->pc;
    uint64_t value = 0;
    if (n <= 8 && off <= M060_WINDOW-n)
        for (unsigned i = 0; i < n; ++i) value = (value << 8) | e->image[off+i];
    return value;
}

#if defined(CM5_MMU_KERNEL) || defined(EMU_HOST)
/* Only the head may touch data. The existing gateway and entry snapshot
 * cover that instruction, including address updates. The suffix cannot
 * fault. Require a live data ATC hit in ordinary RAM to avoid devices,
 * table walks and stores through physical aliases of the suffix. */
static bool memory_head(struct m060_exec *e)
{
    unsigned op=e->op, line=op>>12, mode=(op>>3)&7, reg=op&7;
    unsigned size=(op>>6)&3;
    bool write=false;
    if (line>=1 && line<=3) {
        /* MOVE between memory and Dn or An. No byte address registers. */
        unsigned dest=(op>>6)&7;
        if (dest>=2 && dest<=4) {
            if (mode!=0 && !(mode==1 && line!=1)) return false;
            /* The MOVE emitter always ends an indirect store in the
             * Chip RAM aperture, even when MMU-mapped to Fast RAM. */
            if (cm5_chip_code(e->pc)) return false;
            write=true;
            mode=dest;
            reg=(op>>9)&7;
        } else if (dest!=0 && !(dest==1 && line!=1)) return false;
        size=line==1 ? 0 : line==3 ? 1 : 2;
    } else {
        /* TST and memory-source OR, SUB, CMP, AND, ADD to Dn. */
        if (size==3) return false;
        if ((op&0xff00)!=0x4a00 && ((op&0x100) ||
            !(line==8 || line==9 || line==11 || line==12 || line==13))) return false;
    }
    if (mode<2 || mode>4) return false;
    unsigned bytes=1u<<size;
    uint32_t va=e->cpu->A[reg].u32, pa;
    if (mode==4) va-=reg==7 && bytes==1 ? 2 : bytes;
    /* A cold operand must not permanently set the single-op hint. */
    e->retry_block=true;
    if ((va&4095)+bytes>4096 ||
        !m060_atc_hit(&e->mmu,va,e->supervisor,false,write,&pa) ||
        (write && (pa>>12)==(e->lines[0]>>12)) ||
        !m060_block_ram(pa,bytes)) return false;
    e->retry_block=false;
    return true;
}

/* The instruction ATC has already checked the first word. Never walk
 * a second guest page speculatively, even with 8 KiB guest pages. */
static unsigned m060_expand(struct m060_exec *e)
{
#ifdef CM5_CPU_TRIAL
    bool baseline=e->baseline;
#else
    const bool baseline=false;
#endif
    if (!m060_plain(e->op,baseline)) {
#ifdef CM5_CPU_TRIAL
        if (e->register_only) return 1;
#endif
        if (e->depth || (e->cpu->SR & (SR_T0|SR_T1)) || !memory_head(e)) return 1;
    }
    uint32_t pa = e->lines[0] | (e->pc & 15);
    unsigned limit = e->block_words;
    const uint8_t *ram = m060_block_ram(pa, 2 * limit);
    if (!ram) return 1;
    unsigned count = m060_extend(e->image, ram, limit, baseline);
    /* Inspect a fresh terminal byte branch only within the approved
     * RAM window. Never cache the displacement or follow the target.
     * Exclude BSR, extension words and odd address-error targets. */
    if (count < limit && !e->depth && !(e->cpu->SR & (SR_T0|SR_T1))
#ifdef CM5_CPU_TRIAL
        && !e->previous
#endif
    ) {
        unsigned op=((unsigned)ram[2*count]<<8)|ram[2*count+1];
        if ((op>>12)==6 && (op>>8)!=0x61 && (op&255) && !(op&1))
            e->tail_branch=op;
    }
    if ((pa & 15) + 2 * count > 16) e->lines[1] = e->lines[0] + 16;
    return count;
}
#endif

#if defined(CM5_MMU_KERNEL) || defined(EMU_HOST)
/* Revalidate a hot suffix in one pass. The opcode already passed the
 * current instruction ATC and ARM mapping checks. A 4 KiB boundary is
 * always a hard stop, including on 8 KiB guest pages. Never read ahead
 * from device memory. Re-decode a changed prefix with precise faults. */
static bool hot_suffix(struct m060_exec *e, const struct m060_slot *slot)
{
    unsigned n=slot->bytes;
    if (n<=2 || (e->pc&4095)+n>4096 ||
        (slot->block && (n!=2*e->block_words || !m060_plain(e->op,false))) ||
        __builtin_memcmp(e->image,slot->image,2)) return false;
    uint32_t pa=e->lines[0] | (e->pc&15);
    const uint8_t *ram=m060_block_ram(pa,n);
    if (!ram) return false;
    __builtin_memcpy(e->image+2,ram+2,n-2);
    if (__builtin_memcmp(e->image+2,slot->image+2,n-2)) {
        __builtin_memset(e->image+2,0,n-2);
        return false;
    }
    e->fetched=n;
    e->block_words=slot->block ? n/2 : 1;
    for (unsigned i=1; i<((pa&15)+n+15)/16; i++)
        e->lines[i]=e->lines[0]+16*i;
    return true;
}
#endif

static bool fetch_instruction(struct m060_exec *e, const struct m060_slot *slot,
                              int (*decode)(uint16_t *), bool *hit)
{
    __builtin_memset(e->image, 0, M060_WINDOW);
    unsigned have = 0, need = 2;
    bool same = slot && slot->bytes && slot->pc == e->pc;
    bool single = same && !slot->block;
    while (have < need) {
        if (need > M060_WINDOW) { e->exception = 16; return false; }
        if (!operand(e, e->pc + have, e->image + have, 2, M060_FETCH)) return false;
        have += 2;
        if (have == 2) {
            e->op = (e->image[0] << 8) | e->image[1];
#if defined(CM5_MMU_KERNEL) || defined(EMU_HOST)
            if (same &&
#ifdef CM5_CPU_TRIAL
                !e->baseline &&
#endif
                hot_suffix(e,slot)) {
                *hit=true;
                return true;
            }
            if (e->block_words > 1) {
                e->block_words = m060_expand(e);
                if (e->block_words > 1) {
                    e->fetched = 2 * e->block_words;
                    *hit = same && slot->block && slot->bytes == e->fetched &&
                           !__builtin_memcmp(slot->image, e->image, e->fetched);
                    return true;
                }
            }
#endif
        }
        /* A matching prefix previously required at least the next word.
         * Still translate and fetch each word, including across pages. On
         * the first mismatch decode the current zero-padded prefix before
         * touching another word: an extension can shorten the instruction. */
        if (single && !__builtin_memcmp(e->image+have-2, slot->image+have-2, 2)) {
            need = slot->bytes;
            continue;
        }
        single = false;
        need = 2*decode((uint16_t *)(uintptr_t)e->pc);
        if ((e->op & 0xffe0) == 0xf500 || m060_plpa(e->op)) need = 2;
    }
    *hit = single;
    e->fetched = have;
    return true;
}

bool m060_fetch(struct m060_exec *e, unsigned *length, int (*decode)(uint16_t *))
{
    bool hit;
    if (!fetch_instruction(e, NULL, decode, &hit)) return false;
    *length = e->fetched;
    return true;
}

/* Share the fetch, privilege, control and code-revalidation decisions
 * with the native runner. Only code allocation and publication differ. */
bool m060_dispatch(struct m060_exec *e, struct m060_slot *s, int (*decode)(uint16_t *),
                   bool (*publish)(struct m060_slot *, uint32_t))
{
    if (e->pc & 1) {
        e->exception = 0x200c;
        e->first = e->pc;
        return false;
    }
    bool hit;
    if (!fetch_instruction(e, s, decode, &hit) || m060_control(e, e->op)) return false;
    unsigned bytes = e->fetched;
#ifdef CM5_STRICT_FP
    /* Register-only and integer instructions need no extended FP decode. */
    if ((
#ifdef CM5_CPU_TRIAL
         e->baseline ||
#endif
         (e->op & 0xffc0)==0xf200) && m060_precision(e)) return false;
#endif
    if ((e->op & 0xff00) == 0x0e00 && (e->op & 0xc0) != 0xc0)
        e->function = ((e->image[2] & 8) ? e->cpu->DFC : e->cpu->SFC) & 7;
    if (!hit) {
        s->bytes = 0;
        if (!publish(s, e->pc)) {
            e->halted = true;
            return false;
        }
        __builtin_memcpy(s->image, e->image, bytes);
        s->pc = e->pc;
        s->solo = false;
        s->block = e->block_words > 1;
        s->bytes = bytes;
    }
    /* An identical byte sequence may have moved to new physical pages. */
    unsigned lines=((e->pc&15)+bytes+15)/16;
    for (unsigned i=0;i<lines;i++) s->lines[i]=e->lines[i];
    return true;
}
