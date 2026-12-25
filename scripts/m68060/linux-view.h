/* SPDX-License-Identifier: MPL-2.0 */
enum scale_mode { ASPECT, INTEGER, PIXEL, SHARP, STRETCH };
struct view {
    enum scale_mode mode;
    int cx,cy,dx,dy;
};
static struct view view;

static int parse_view(struct view *v,const char *mode,const char *args)
{
    const char *names[]={"aspect","integer","pixel","sharp","stretch"};
    *v=(struct view){0};
    if(mode) {
        unsigned i=0;
        while(i<5 && strcmp(mode,names[i])) i++;
        if(i==5) return 0;
        v->mode=i;
    }
    char extra;
    if(args && sscanf(args,"%6d,%6d,%6d,%6d%c",&v->cx,&v->cy,&v->dx,&v->dy,&extra)!=4) return 0;
    return v->cx>=0 && v->cx<AGA_OUT_W/2 && v->cy>=0 && v->cy<AGA_OUT_H &&
           abs(v->dx)<=8192 && abs(v->dy)<=8192;
}

/* Sharp keeps texel centres flat and mixes only at pixel boundaries. */
struct tap { int first,second,weight; };
static struct tap taps(int pos,int width,int input,int sharp)
{
    int index=(int)((int64_t)pos*input/width);
    struct tap t={index,index,0};
    if(sharp) {
        int64_t x=((2LL*pos+1)*input*128)/width-128;
        if(x>0 && x<(input-1)*256) {
            t.first=x>>8;
            t.second=t.first+1;
            int weight=128+((int)(x&255)-128)*(width>input ? width : input)/input;
            t.weight=weight<0 ? 0 : weight>256 ? 256 : weight;
        }
    }
    return t;
}
static uint32_t blend(uint32_t a,uint32_t b,unsigned f)
{
    unsigned g=256-f;
    return ((((a&0xff00ff)*g+(b&0xff00ff)*f)>>8)&0xff00ff) |
           ((((a&0xff00)*g+(b&0xff00)*f)>>8)&0xff00);
}

#include "linux-neon.h"
static void draw(struct screen s,const uint32_t *src,int native,int fast)
{
    struct view v=native ? (struct view){.mode=STRETCH} : view;
    int w=s.w,h=s.h,iw=AGA_OUT_W-2*v.cx,ih=2*(AGA_OUT_H-v.cy);
    if(v.mode==INTEGER || v.mode==PIXEL) {
        int zoom=w/iw<h/ih ? w/iw : h/ih;
        if(zoom<1 || v.mode==PIXEL) zoom=1;
        w=iw*zoom;
        h=ih*zoom;
    } else if(v.mode!=STRETCH) {
        if(w*3>h*4) w=h*4/3;
        else h=w*3/4;
    }
    if(!w || !h) return;
    int left=((int)s.w-w)/2+v.dx,top=((int)s.h-h)/2+v.dy;
    if(fast && v.mode!=SHARP && w>=iw && iw>=4) {
        nearest(s,src,v,left,top,w,h,iw,ih);
        return;
    }
    static struct tap columns[16384];
    for(int x=0;x<(int)s.w;x++)
        if(x>=left && x<left+w) columns[x]=taps(x-left,w,iw,v.mode==SHARP);
    for(int y=0;y<(int)s.h;y++) {
        if(y<top || y>=top+h) continue;
        struct tap row=taps(y-top,h,ih,v.mode==SHARP);
        const uint32_t *a=src+(row.first/2+v.cy)*AGA_OUT_W+v.cx;
        const uint32_t *b=src+(row.second/2+v.cy)*AGA_OUT_W+v.cx;
        int first=left<0?0:left;
        if(first>=(int)s.w) continue;
        uint8_t *dst=s.base+(size_t)y*s.pitch+first*s.bpp;
        for(int x=first;x<(int)s.w && x<left+w;x++,dst+=s.bpp) {
            struct tap c=columns[x];
            uint32_t rgb=a[c.first];
            if(v.mode==SHARP)
                rgb=blend(blend(rgb,a[c.second],c.weight),
                          blend(b[c.first],b[c.second],c.weight),row.weight);
            unsigned red=(rgb>>16)&255,green=(rgb>>8)&255,blue=rgb&255;
            if(s.bpp==2) {
                uint16_t p=((red>>3)<<s.red)|((green>>2)<<5)|((blue>>3)<<s.blue);
                memcpy(dst,&p,2);
            } else {
                uint32_t p=0xff000000|(red<<s.red)|(green<<8)|(blue<<s.blue);
                memcpy(dst,&p,4);
            }
        }
    }
}

static void present(struct screen s,const uint32_t *src,int native)
{
    draw(s,src,native,0);
}
