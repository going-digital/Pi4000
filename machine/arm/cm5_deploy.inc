// SPDX-License-Identifier: MIT
// Included by bm_sd.c so the write exception never exports a raw write API.
#include <string.h>
#include "bm_crypto.h"
#include "ext/monocypher/monocypher-ed25519.h"
#include "cm5_slot.inc"
#define SLOT_BYTES ((SLOT_SECTORS-1)*512u)
static struct {
    uint8_t pub[32], key[32], ticket[108], head[512], block[32768];
    unsigned size, received, active, enabled;
} dep;

void deploy_disconnect(void) { dep.active=0; }

static uint32_t dep_u32(const uint8_t *p)
{
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}

static int ticket_ok(const uint8_t *p)
{
    return !memcmp(p,"P4CM5V01",8) && dep_u32(p+8)>=64 && dep_u32(p+8)<=SLOT_BYTES &&
           !crypto_ed25519_check(p+44,dep.pub,p,44);
}

void deploy_init(const uint8_t *pub, const uint8_t *key)
{
    dep.active=0;
    memcpy(dep.pub,pub,32);
    bm_hmac_sha256(key,32,"P4/CM5/upload/v1",16,dep.key);
    dep.enabled=1;
}

// Hash all bytes that the firmware loads, including the zero padding.
// During commit the first sector is held in RAM until the rest reads back.
static int verify_slot(int staged)
{
    bm_sha256_t sha;
    uint8_t hash[32];
    bm_sha256_init(&sha);
    for (unsigned i=0;i<SLOT_SECTORS-1;) {
        unsigned n=SLOT_SECTORS-1-i;
        if (n>64) n=64;
        if (slot_io(i,n,dep.block,0)) return 0;
        if (!i && staged) memcpy(dep.block,dep.head,512);
        bm_sha256_update(&sha,dep.block,n*512);
        i+=n;
    }
    bm_sha256_final(&sha,hash);
    return !memcmp(hash,dep.ticket+12,32);
}

int deploy_valid(void)
{
    if (!dep.enabled || dep.active || slot_open() ||
        slot_io(SLOT_SECTORS-1,1,dep.block,0) || !ticket_ok(dep.block)) return 0;
    for (unsigned i=108;i<512;i++) if (dep.block[i]) return 0;
    memcpy(dep.ticket,dep.block,108);
    return verify_slot(0);
}

static int dep_flush(unsigned offset, unsigned bytes)
{
    unsigned skip=offset ? 0 : 512;
    if (!offset) memcpy(dep.head,dep.block,512);
    return slot_io((offset+skip)/512,(bytes-skip)/512,dep.block+skip,1);
}

// The outer authenticated header contains the current session and sequence.
// BEGIN also requires a fresh signature from the Mac's private signing key.
int deploy_packet(const uint8_t *q, unsigned len)
{
    uint8_t plain[1024];
    if (!dep.enabled || len<66 || len>66+sizeof plain || q[4]!=9 ||
        crypto_aead_unlock(plain,q+50,dep.key,q+26,q,26,q+66,len-66)) return 0;
    unsigned op=dep_u32(q+18), offset=dep_u32(q+22);
    unsigned n=len-66;
    if (op==1) {
        uint8_t auth[26+108];
        if (offset || n!=172 || !ticket_ok(plain)) return 0;
        memcpy(auth,q,26);
        memcpy(auth+26,plain,108);
        if (crypto_ed25519_check(plain+108,dep.pub,auth,sizeof auth)) return 0;
        dep.active=0;
        if (slot_open()) return 0;
        dep.size=dep_u32(plain+8);
        dep.received=0;
        memcpy(dep.ticket,plain,108);
        dep.active=1;
        return 1;
    }
    if (op==4 && !n && !offset) { dep.active=0; return 1; }
    if (!dep.active || offset!=dep.received) return 0;
    if (op==2) {
        if (!n || n>dep.size-offset || (n!=1024 && n!=dep.size-offset)) return 0;
        if (!offset && (n<64 || memcmp(plain+56,"ARM\x64",4))) return 0;
        memcpy(dep.block+offset%32768,plain,n);
        dep.received+=n;
        if (!(dep.received%32768) && dep_flush(dep.received-32768,32768)) {
            dep.active=0;
            return 0;
        }
        return 1;
    }
    if (op!=3 || n || offset!=dep.size) return 0;
    dep.active=0;
    unsigned pos=offset-offset%32768;
    while (pos<SLOT_BYTES) {
        unsigned used=pos<offset ? offset-pos : 0;
        unsigned size=SLOT_BYTES-pos;
        if (size>32768) size=32768;
        memset(dep.block+used,0,size-used);
        if (dep_flush(pos,size)) return 0;
        pos+=size;
    }
    if (!verify_slot(1)) return 0;
    memset(dep.block,0,512);
    memcpy(dep.block,dep.ticket,108);
    if (slot_io(SLOT_SECTORS-1,1,dep.block,1) || slot_io(0,1,dep.head,1)) return 0;
    // Only these two sectors changed after the full read-back. Check both
    // now. LAB_TRY always independently reopens and hashes the whole file.
    if (slot_io(0,1,dep.block+512,0) || memcmp(dep.block+512,dep.head,512) ||
        slot_io(SLOT_SECTORS-1,1,dep.block+512,0)) return 0;
    return !memcmp(dep.block,dep.block+512,512);
}
