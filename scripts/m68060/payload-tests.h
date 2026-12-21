/* SPDX-License-Identifier: MPL-2.0 */
static void payload_tests(void)
{
    /* Exercise both ends of the Fast RAM mapping and reject transfers
     * that would cross a file or bank boundary. No guest media needed. */
    uint8_t data[]={0,0,0,3,0x12,0x34,0x56};
    unsigned original=fast_size;
    payload=data;
    payload_size=sizeof data;
    reports=true;
    for(unsigned mb=16;mb<=128;mb*=2) {
        fast_size=mb<<20;
        unsigned end=0x08000000+fast_size, addr=end-16;
        assert(descriptor_ram(end-4) && !descriptor_ram(end));
        uint8_t ptr[]={addr>>24,addr>>16,addr>>8,addr};
        uint8_t buf[16];
        assert(transfer(NULL,end,buf,4,false) && be(buf)==0xffffffff);
        assert(!transfer(NULL,end-1,buf,2,false));
        for(unsigned size=0;size<=5;++size) {
            uint8_t req[]={'P','B','F','1',0,0,0,1,0,0,0,size,0,0,0,0};
            assert(transfer(NULL,addr,req,sizeof req,true));
            assert(transfer(NULL,0xdff1fc,ptr,4,true));
            assert(transfer(NULL,addr,buf,sizeof buf,false));
            if(size==1 || size==2) {
                assert(!be(buf) && buf[12]==0x34 && buf[13]==(size==1 ? 0 : 0x56));
            } else assert(!__builtin_memcmp(buf,req,sizeof buf));
        }
        uint8_t tiny[]={'P','B','F','1',0,0,0,0,0,0,0,1};
        ptr[3]+=4;
        assert(transfer(NULL,end-12,tiny,12,true));
        assert(transfer(NULL,0xdff1fc,ptr,4,true));
        assert(transfer(NULL,end-12,buf,12,false) && be(buf)==0x50424631);
    }
    fast_size=original;
    reports=false;
    payload=NULL;
    payload_size=0;
}
