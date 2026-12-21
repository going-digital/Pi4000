/* SPDX-License-Identifier: MPL-2.0 */
/* Independent integer oracle. Use bit-at-a-time shifts, including
 * register counts of zero and counts beyond the operand width. */
static uint32_t shift_ref(unsigned op,unsigned count,uint32_t v,unsigned sign,unsigned *flags)
{
    unsigned kind=(op>>3)&3, x=(*flags>>4)&1, c=kind==2 && x, overflow=0;
    bool left=op&256;
    for(unsigned i=0;i<count;i++) {
        unsigned old=v;
        c=left ? !!(v&sign) : v&1;
        unsigned in=kind==3 ? c : kind==2 ? x : !kind && !left && (v&sign);
        v=left ? ((v<<1)|in)&(sign*2-1) : (v>>1)|(in*sign);
        if(!kind && ((old^v)&sign)) overflow=2;
        if(kind!=3) x=c;
    }
    *flags=x*16+overflow+c;
    return v;
}

static void integer_tests(void)
{
    static const unsigned edge[]={0,1,7,8,9,15,16,17,31,32,33,63,0x7fffffff,
                                  0x80000000,0xffffffff,0x80808080};
    unsigned pc=0x10000, words=0, runs=0, digest=2166136261u;
    unsigned mode=mode_blocks;
    mode_blocks=0;
    for(unsigned op=0x5000;op<0xf000;op++) {
        unsigned line=op>>12, ea=op&63, reg=(op>>9)&7, fmt=(op>>6)&3;
        bool rev=op&256, quick=line==5, shift=line==14;
        bool addr=fmt==3 && (line==9 || line==11 || line==13);
        bool md=fmt==3 && (line==8 || line==12);
        bool mem=ea>=16 && ea<58;
        if(shift) {
            if(fmt==3 && (!mem || op&0x800)) continue;
        } else if(quick) {
            if(ea>=58 || (ea/8==1 && (!fmt || fmt==3))) continue;
        } else {
            if(line!=8 && line!=9 && line!=11 && line!=12 && line!=13) continue;
            if(md && (ea>60 || ea/8==1)) continue;
            if(!addr && !md && rev) {
                if(!mem && !(line==11 && ea<8)) continue;
            } else if(ea>60 || (ea/8==1 && (!fmt || line==8 || line==12))) continue;
        }
        words++;
        digest=(digest^op)*16777619u;
        unsigned trials=shift && fmt!=3 ? 32 : 4;
        for(unsigned t=0;t<trials;t++) {
            unsigned flags=trials==32 ? t : (unsigned[]){0,31,16,5}[t];
            unsigned size=addr ? (rev ? 4 : 2) : fmt==3 ? (shift || md ? 2 : 1) : 1u<<fmt;
            unsigned sign=1u<<(size*8-1),mask=sign*2-1;
            unsigned next=pc+2, d[8],a[8],at=0,v=0;
            unsigned r=ea&7;
            put_word(pc,op);
            cpu=(struct M68KState){.PC=pc,.SR=0x2700|flags,.PCR=M060_PCR_RESET};
            for(unsigned i=0;i<8;i++) {
                d[i]=0x81ef4512u+op*39233u+i*12345u+t*0x42424242u;
                a[i]=0x20000+i*256;
            }
            d[7]=3;
            if(md && line==8) {
                d[reg]=(unsigned[]){0x7ffe,0xffff8001,0x7fffffff,0x80000001}[t];
                if(ea<8 && ea!=reg) d[ea]=(unsigned[]){3,0xfffd,1,0xffff}[t];
                if(ea/8==6 || ea==59) d[7]=3;
            }
            if(shift && fmt!=3) {
                d[r]=edge[(t+11)%16]^(t>=16 ? 0x55555555 : 0);
                if(op&32) d[reg]=edge[t%16];
                ea=r;
            }
            for(unsigned i=0;i<8;i++) {
                cpu.D[i].u32=d[i];
                cpu.A[i].u32=a[i];
            }
            if(ea<16) v=(ea<8 ? d[r] : a[r])&mask;
            else {
                at=move_ea(ea,size,&next,a);
                if(ea!=60) descriptor_write(NULL,at,0x8012abcd^op*3803u^t*0x55555555u);
                for(unsigned i=0;i<size;i++) v=v*256+ram[at+i];
            }
            bool to_ea=shift || quick || (rev && !addr && !md);
            bool cmp=line==11 && (!rev || addr);
            unsigned lhs=to_ea ? v : addr ? a[reg] : d[reg]&mask;
            unsigned rhs=quick ? (reg ? reg : 8) : to_ea ? d[reg]&mask : v;
            unsigned value=0;
            bool set=quick && fmt==3;
            if(addr || (quick && ea/8==1)) {
                if(addr && size==2) rhs=(int16_t)rhs;
                if(quick) lhs=a[r];
                mask=~0u;
                sign=1u<<31;
            }
            unsigned ignore=0;
            if(md) {
                flags&=16;
                mask=~0u;
                sign=1u<<31;
                if(line==12) value=rev ? (uint32_t)((int16_t)lhs*(int16_t)v) : lhs*v;
                else {
                    int64_t dividend=d[reg], divisor=v;
                    if(rev) { dividend=(int32_t)dividend; divisor=(int16_t)v; }
                    assert(divisor);
                    int64_t q=dividend/divisor;
                    if(rev ? q<-32768 || q>32767 : q>65535) {
                        value=d[reg];
                        flags|=2;
                        ignore=12;
                    } else {
                        value=((uint32_t)(dividend%divisor)<<16)|(q&65535);
                        flags|=q&32768 ? 8 : !q ? 4 : 0;
                    }
                }
            } else if(set) value=audit_cc((op>>8)&15,flags) ? 255 : 0;
            else if(shift) {
                unsigned count=fmt==3 ? 1 : op&32 ? d[reg]&63 : reg ? reg : 8;
                unsigned code=fmt==3 ? (op&256)|((op>>6)&24) : op;
                value=shift_ref(code,count,v,sign,&flags);
            } else if(line==8 || line==12 || (line==11 && !cmp)) {
                value=line==8 ? lhs|rhs : line==12 ? lhs&rhs : lhs^rhs;
                flags&=16;
            } else {
                bool sub=cmp || line==9 || (quick && rev);
                value=(sub ? lhs-rhs : lhs+rhs)&mask;
                unsigned carry=sub ? lhs<rhs : value<lhs;
                unsigned ov=(lhs^value)&(sub ? lhs^rhs : ~(lhs^rhs))&sign;
                flags=(cmp ? flags&16 : carry*16)+carry+(ov ? 2 : 0);
            }
            if(set || (addr && !cmp) || (quick && ea/8==1)) flags=cpu.SR&31;
            else if(!md || line==12) flags|=value&sign ? 8 : !value ? 4 : 0;
            if(!cmp) {
                if(addr) a[reg]=value;
                else if(quick && ea/8==1) a[r]=value;
                else if(!to_ea) d[reg]=(d[reg]&~mask)|value;
                else if(!at) d[r]=(d[r]&~mask)|value;
            }
            step();
            bool ok=cpu.PC==next && ((cpu.SR^(0x2700|flags))&~ignore)==0;
            for(unsigned i=0;i<8;i++) ok&=d[i]==cpu.D[i].u32 && a[i]==cpu.A[i].u32;
            unsigned got=0;
            if(at) {
                for(unsigned i=0;i<size;i++) got=got*256+ram[at+i];
                ok&=got==(to_ea ? value : v);
            }
            if(!ok) {
                fprintf(stderr,"integer %04x t%u pc %x/%x sr %x/%x lhs %x rhs %x value %x mem %x D%u %x/%x A%u %x/%x\n",
                        op,t,cpu.PC,next,cpu.SR,flags,lhs,rhs,value,got,r,cpu.D[r].u32,d[r],r,cpu.A[r].u32,a[r]);
                abort();
            }
            runs++;
        }
    }
    mode_blocks=mode;
    /* Match the independent enumeration in opcodes.py. */
    assert(words==23464 && digest==0x01467a6d && runs==179872);
    printf("Integer execution: %u primary words, %u cases, digest %08x passed\n",words,runs,digest);
}

/* Register bitfields wrap from bit 0 to bit 31. Include dynamic fields,
 * zero-encoded width 32 and a distinct source/destination register. */
static void field_tests(void)
{
    unsigned runs=0, pc=0x10000;
    for(unsigned kind=0;kind<8;kind++) for(unsigned r=0;r<8;r++)
    for(unsigned t=0;t<128;t++) {
        unsigned reg=(r+1)%8, ro=(r+2)%8, rw=(r+3)%8;
        unsigned offset=t%32, width=(t*13)%32+1;
        unsigned ext=(kind&1 ? reg<<12 : 0) |
            (t&32 ? 0x800|(ro<<6) : offset<<6) | (t&64 ? 32|rw : width%32);
        unsigned op=0xe8c0+kind*256+r;
        put_word(pc,op);
        put_word(pc+2,ext);
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
        unsigned d[8]={0}, bits=0, output=0;
        d[ro]=offset;
        d[rw]=width;
        d[r]=t%5 ? 0x9234abcd^t*1973u : 0;
        d[reg]=0x1234fedc;
        for(unsigned i=0;i<8;i++) cpu.D[i].u32=d[i];
        for(unsigned i=0;i<width;i++) {
            unsigned mask=1u<<(31-(offset+i)%32);
            bool bit=d[r]&mask;
            if(kind==7) bit=(d[reg]>>(width-1-i))&1;
            bits=bits*2+bit;
            if(kind==2) d[r]^=mask;
            if(kind==4 || kind==7) d[r]&=~mask;
            if(kind==6 || (kind==7 && bit)) d[r]|=mask;
        }
        bool neg=bits>>(width-1);
        if(kind==1) d[reg]=bits;
        if(kind==3) d[reg]=neg && width<32 ? bits|(~0u<<width) : bits;
        if(kind==5) {
            while(output<width && !(bits&(1u<<(width-1-output)))) output++;
            d[reg]=offset+output;
        }
        unsigned sr=0x2710|(neg ? 8 : !bits ? 4 : 0);
        step();
        bool ok=cpu.PC==pc+4 && cpu.SR==sr;
        for(unsigned i=0;i<8;i++) ok&=d[i]==cpu.D[i].u32;
        if(!ok) {
            fprintf(stderr,"field %04x %04x offset %u width %u sr %x/%x source %x/%x result %x/%x\n",
                op,ext,offset,width,cpu.SR,sr,cpu.D[r].u32,d[r],cpu.D[reg].u32,d[reg]);
            abort();
        }
        runs++;
    }
    printf("Register bitfields: %u cases passed\n",runs);
}
