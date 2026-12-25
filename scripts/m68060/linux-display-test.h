/* SPDX-License-Identifier: MPL-2.0 */
static void display_test(void)
{
    struct view saved=view;
    static uint32_t src[AGA_OUT_W*AGA_OUT_H];
    for(unsigned i=0;i<AGA_OUT_W*AGA_OUT_H;i++) src[i]=i*2654435761u;
    for(unsigned b=2;b<=4;b+=2) for(int swap=0;swap<2;swap++) {
        unsigned high=b==4?16:11;
        struct screen s={NULL,1281,721,1281*b+7,b,swap?0:high,swap?high:0};
        size_t n=s.pitch*s.h;
        uint8_t *ref=malloc(n),*got=malloc(n);
        assert(ref && got);
        for(int m=ASPECT;m<=STRETCH;m++) for(int off=-1;off<=1;off++) {
            view=(struct view){m,3,5,off*319,off*47};
            memset(ref,0x55,n);
            memset(got,0x55,n);
            s.base=ref;
            present(s,src,0);
            s.base=got;
            draw(s,src,0,1);
            assert(!memcmp(ref,got,n));
        }
        free(got);
        free(ref);
    }
    view=saved;
    puts("Display comparison passed 60 cases");
}
