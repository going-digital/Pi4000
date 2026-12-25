/* SPDX-License-Identifier: MPL-2.0 */
#ifndef EMU_LINUX_IO_H
#define EMU_LINUX_IO_H
#include <stdint.h>
#include "aga/chipset.h"
struct linux_inputs {
    uint8_t x,y,buttons,fire;
    uint16_t joy;
    int mouse,pad;
};
extern struct linux_inputs controls;
void linux_finish(void);
void linux_start(void);
int linux_frame(aga_t *aga, int ready);
void linux_stats(unsigned fast, unsigned jit);
int linux_audio_test(void);
void linux_io_test(void);
const uint32_t *linux_capture(void);
#endif
