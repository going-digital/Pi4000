/* SPDX-License-Identifier: MPL-2.0 */
#include <arm_neon.h>

/* Each group of four output pixels spans at most four input pixels when
 * enlarging. Use a byte shuffle for both repetition and channel order.
 * Clamp the last load to the row. Duplicate lines come from cached RAM,
 * never from the (possibly uncached) display mapping. */
static void nearest(struct screen s,const uint32_t *src,struct view v,
                    int left,int top,int w,int h,int iw,int ih)
{
    static uint8x16_t masks[4096];
    static unsigned offsets[4096];
    static uint8_t line[16384*4];
    int first=left<0?0:left, last=left+w<(int)s.w?left+w:(int)s.w;
    if(first>=last) return;
    int width=last-first;
    int groups=(width+3)/4;
    for(int i=0;i<groups;i++) {
        uint8_t map[16];
        int off=(first+4*i-left)*iw/w;
        if(off>iw-4) off=iw-4;
        offsets[i]=off;
        for(int j=0;j<4;j++) {
            int x=first+4*i+j;
            int index=((x<last?x:last-1)-left)*iw/w-off;
            for(int k=0;k<4;k++)
                map[4*j+k]=4*index+(!s.red && !(k&1)?2-k:k);
        }
        masks[i]=vld1q_u8(map);
    }
    int prev=-1;
    for(int y=top<0?0:top;y<(int)s.h && y<top+h;y++) {
        int row=(y-top)*ih/h/2+v.cy;
        if(row!=prev) {
            const uint32_t *a=src+row*AGA_OUT_W+v.cx;
            for(int i=0;i<groups;i++) {
                uint8x16_t bytes=vld1q_u8((const uint8_t *)(a+offsets[i]));
                uint32x4_t c=vreinterpretq_u32_u8(vqtbl1q_u8(bytes,masks[i]));
                if(s.bpp==4) {
                    c=vorrq_u32(c,vdupq_n_u32(0xff000000));
                    vst1q_u8(line+16*i,vreinterpretq_u8_u32(c));
                } else {
                    uint16x4_t r=vand_u16(vshrn_n_u32(c,8),vdup_n_u16(0xf800));
                    uint16x4_t g=vand_u16(vshrn_n_u32(c,5),vdup_n_u16(0x07e0));
                    uint16x4_t b=vand_u16(vshrn_n_u32(c,3),vdup_n_u16(31));
                    vst1_u8(line+8*i,vreinterpret_u8_u16(vorr_u16(vorr_u16(r,g),b)));
                }
            }
            prev=row;
        }
        memcpy(s.base+(size_t)y*s.pitch+first*s.bpp,line,width*s.bpp);
    }
}
