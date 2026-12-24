// SPDX-License-Identifier: MIT
// WP118. Resolve only the existing 8 MiB WP118.IMG in the first FAT32
// partition. No FAT or directory writes. Reject fragmentation, mismatched
// mirrors and any extent outside the partition. Only offline provisioning
// creates the file. The mounted Pi4000 data filesystem is never switched.
#define SLOT_SECTORS 16384u
static uint32_t slot_first;
static uint32_t le16s(const uint8_t *p) { return p[0] | ((uint32_t)p[1]<<8); }
static uint32_t le32s(const uint8_t *p) { return le16s(p) | (le16s(p+2)<<16); }

static int slot_open(void)
{
    uint8_t s[512], mirror[512];
    slot_first = 0;
    if (bm_sd_read(0,1,s) || le16s(s+510)!=0xaa55 ||
        (s[450]!=0x0c && s[450]!=0x0b)) return -1;
    uint32_t base=le32s(s+454), size=le32s(s+458), second=le32s(s+470);
    if (!base || base>=second || size>second-base || second>=bm_sd_sectors() ||
        bm_sd_read(base,1,s) || le16s(s+510)!=0xaa55 || le16s(s+11)!=512 ||
        s[16]!=2 || le16s(s+17) || le16s(s+22) || le32s(s+32)>size) return -1;
    // mkfs.fat may leave alignment sectors at the end of the partition.
    // Never treat them as filesystem space.
    size=le32s(s+32);
    uint32_t spc=s[13], reserved=le16s(s+14), fat=le32s(s+36), root=le32s(s+44);
    if (!spc || spc>128 || (spc&(spc-1)) || !reserved || reserved>=size ||
        !fat || fat>=(size-reserved)/2) return -1;
    uint32_t data=reserved+2*fat, clusters=(size-data)/spc;
    if (clusters<65525 || clusters>0x0ffffff5 || fat<(clusters+129)/128 ||
        root<2 || root>=clusters+2) return -1;
    uint32_t first=0, n=SLOT_SECTORS/spc, dir=root;
    for (unsigned step=0; step<64; ++step) {
        if (dir<2 || dir>=clusters+2) return -1;
        for (unsigned i=0; i<spc; i++) {
            if (bm_sd_read(base+data+(dir-2)*spc+i,1,s)) return -1;
            for (unsigned j=0;j<512;j+=32) {
                uint8_t *e=s+j;
                if (!*e) goto found;
                if (e[11]&0x18 || memcmp(e,"WP118   IMG",11)) continue;
                if (first || le32s(e+28)!=SLOT_SECTORS*512u) return -1;
                first=le16s(e+26) | (le16s(e+20)<<16);
            }
        }
        if (bm_sd_read(base+reserved+dir/128,1,s)) return -1;
        dir=le32s(s+4*(dir%128))&0xfffffff;
        if (dir>=0xffffff8) goto found;
    }
    return -1;
found:
    if (first<2 || first>=clusters+2 || n>clusters+2-first ||
        (root>=first && root<first+n)) return -1;
    for (uint32_t c=first; c<first+n; c++) {
        if (c==first || !(c%128)) {
            uint32_t sec=base+reserved+c/128;
            if (bm_sd_read(sec,1,s) || bm_sd_read(sec+fat,1,mirror) ||
                memcmp(s,mirror,512)) return -1;
        }
        uint32_t next=le32s(s+4*(c%128))&0xfffffff;
        if (c==first+n-1 ? next<0xffffff8 : next!=c+1) return -1;
    }
    slot_first=base+data+(first-2)*spc;
    return 0;
}

static int slot_io(unsigned sector, unsigned count, uint8_t *buf, int write)
{
    if (!slot_first || !count || sector>=SLOT_SECTORS || count>SLOT_SECTORS-sector) return -1;
    if (!write) return bm_sd_read(slot_first+sector,count,buf);
    sd_lock();
    int rc=xfer(slot_first+sector,count,buf,0);
    sd_unlock();
    return rc;
}
