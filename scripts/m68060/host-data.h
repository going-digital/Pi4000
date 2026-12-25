/* SPDX-License-Identifier: MPL-2.0
 * Guest RAM is big endian. Fixed-size copies permit unaligned host
 * backing storage without violating aliasing rules. */
static inline uint32_t load_data(const uint8_t *p,unsigned size)
{
    if(size==1) return *p;
    if(size==2) {
        uint16_t v;
        __builtin_memcpy(&v,p,2);
        return __builtin_bswap16(v);
    }
    uint32_t v;
    __builtin_memcpy(&v,p,4);
    return __builtin_bswap32(v);
}

static inline void store_data(uint8_t *p,unsigned size,uint32_t value)
{
    if(size==1) *p=value;
    else if(size==2) {
        uint16_t v=__builtin_bswap16(value);
        __builtin_memcpy(p,&v,2);
    } else {
        uint32_t v=__builtin_bswap32(value);
        __builtin_memcpy(p,&v,4);
    }
}
