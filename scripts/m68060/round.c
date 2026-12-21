/* SPDX-License-Identifier: MPL-2.0
 * Expose the same integer conversion to the rational oracle in every
 * direction, without changing Python's own floating point environment. */
#include "math/m060_extended.h"

uint64_t convert(uint16_t se, uint64_t sig, unsigned mode)
{
    return m060_load_ext(se, sig, mode);
}
