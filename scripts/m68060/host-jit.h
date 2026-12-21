/* SPDX-License-Identifier: MPL-2.0 */
static struct m060_exec host_exec;
static void host_publish_code(uint32_t *, unsigned);
uint16_t cache_read_16(enum CacheType t,uint32_t addr) { return m060_window(&host_exec,addr,2); }
uint32_t cache_read_32(enum CacheType t,uint32_t addr) { return m060_window(&host_exec,addr,4); }
uint8_t M68K_GetSRMask(uint16_t *pc) { return 31; }
int M68K_GetLine6Length(uint16_t *pc)
{
    unsigned d=cache_read_16(ICACHE,(uintptr_t)pc)&255;
    return !d ? 2 : d==255 ? 3 : 1;
}
