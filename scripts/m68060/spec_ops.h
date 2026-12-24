/* SPDX-License-Identifier: MPL-2.0
 * Shared by the block generator and single-step reference. */
static const unsigned short spec_ops[] = {
    0x0422, /* FP0 += FP1 */
    0x0123, /* FP2 *= FP0 */
    0x0984, /* FP3 = sqrt(FP2) */
    0x0e20, /* FP4 /= FP3 */
    0x1028, /* FP0 -= FP4 */
    0x0023, /* FP0 *= FP0 */
    0x0222, /* FP4 += FP0 */
    0x10a8  /* FP1 -= FP4 */
};
