// SPDX-License-Identifier: MIT
#ifndef PI4000_CPU00_H
#define PI4000_CPU00_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct cpu00 cpu00;
// For ACK only, return zero to autovector, a negative result for
// spurious, or supply a device vector through event.data.
enum { CPU00_SPURIOUS = -1, CPU00_AUTO = 0, CPU00_VECTOR = 1, CPU00_UNINITIALIZED = 2 };
enum { CPU00_READ, CPU00_WRITE, CPU00_ACK };
typedef struct {
    int64_t clock;              // CPU clocks at transfer callback, including waits
    uint32_t address;           // physical byte address, truncated to 24 bits
    uint16_t data;              // byte data is right justified
    uint8_t kind, lanes;        // 2 upper, 1 lower, 3 word
    uint8_t fc, ipl;
} cycle00;
typedef struct {
    void *context;
    // Called on clock advances. Return the current interrupt level.
    uint8_t (*advance)(void *, int64_t clock);
    // Optional. Called before access, return extra CPU clocks.
    uint16_t (*wait)(void *, const cycle00 *);
    // Provide read data or commit a write. Nonzero raises bus error.
    // ACK enters with the accepted level in data. See ACK replies above.
    int (*access)(void *, cycle00 *);
    unsigned retry_wait; // Re-evaluate arbitration after every wait until granted.
} bus00;
typedef struct {
    uint32_t d[8], a[7], usp, ssp, sr, pc, ir, next;
} state00;

cpu00 *cpu00_create(bus00 bus);
void cpu00_destroy(cpu00 *);
// Reset returns 0 on success. Step returns elapsed CPU clocks.
// Both return -1 for a fatal core error. Reset before resuming in that case.
int cpu00_reset(cpu00 *);
void cpu00_ipl(cpu00 *, uint8_t level);
int64_t cpu00_step(cpu00 *);
int64_t cpu00_clock(const cpu00 *);
int cpu00_halted(const cpu00 *);
int cpu00_stopped(const cpu00 *);
void cpu00_get(const cpu00 *, state00 *);
// Seed one standalone test instruction, not a resumable machine snapshot.
void cpu00_seed(cpu00 *, const state00 *);
#ifdef __cplusplus
}
#endif
#endif
