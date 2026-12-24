/* SPDX-License-Identifier: MPL-2.0 */
#include "M68k.h"
#undef REG_PC
#define REG_PC 12 /* x18 belongs to Darwin. The allocator uses x4..x11. */
