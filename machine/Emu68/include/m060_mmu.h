/* SPDX-License-Identifier: MPL-2.0
 * MC68060UM section 4. Shared guest translation model.
 * Callbacks deal in guest physical addresses and decoded 32-bit words.
 * Never cast a guest descriptor address to a native pointer. */
#ifndef EMU68_M060_MMU_H
#define EMU68_M060_MMU_H
#include <stdbool.h>
#include <stdint.h>

enum m060_fault {
    M060_OK,
    M060_BUS,
    M060_ROOT,
    M060_POINTER,
    M060_PAGE,
    M060_SUPERVISOR,
    M060_INDIRECT,
    M060_WRITE_PROTECT
};
struct m060_entry {
    uint32_t logical, physical, attrs;
    bool valid, supervisor;
};
struct m060_mmu {
    uint32_t root[2];   /* user, supervisor */
    uint32_t ttr[2][2]; /* data, instruction */
    uint16_t tcr;
    bool transparent;
    struct m060_entry atc[2][64];
    uint32_t next[2];
    uint8_t hint[2][64]; /* Index only. Always validate tag, FC and rights. */
    void *bus;
    /* Page-local raw guest bytes. Each callback succeeds in full or fails
     * before transferring any bytes. Invalidate translated code on writes. */
    bool (*transfer)(void *, uint32_t, uint8_t *, uint32_t, bool write);
    void (*invalidate)(void *, uint32_t, uint32_t);
    bool (*read32)(void *, uint32_t, uint32_t *);
    bool (*write32)(void *, uint32_t, uint32_t);
};
enum m060_fault m060_translate(struct m060_mmu *, uint32_t logical, bool supervisor,
                               bool instruction, bool write, uint32_t *physical);
void m060_flush(struct m060_mmu *, bool all, bool include_global, uint32_t logical,
                bool supervisor);
enum m060_access { M060_READ, M060_WRITE, M060_FETCH };
struct m060_result {
    enum m060_fault fault;
    uint32_t completed, next;
};
struct m060_result m060_access_bytes(struct m060_mmu *, uint32_t logical, bool supervisor,
                                     enum m060_access, uint8_t *, uint32_t size);
#endif
