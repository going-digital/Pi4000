/* SPDX-License-Identifier: MIT
 * BCM2712 soldered, sector-addressed eMMC. Included by bm_sd_emmc2.h.
 * Keep the default one-bit SDR bus at 25 MHz. No partition switch,
 * boot configuration, high-speed tuning or persistent EXT_CSD writes.
 */
static int mmc_init(void)
{
    const uint32_t r1 = R_48 | F_CRC | F_INDEX;
    uint32_t ext[128];
    const uint8_t *bytes = (const uint8_t *)ext;
    uint64_t start;
    if (cmd(0, 0, R_NONE, 0)) return -30;
    delay_us(2000);
    start = now_us();
    for (;;) {
        if (cmd(1, 0x40ff8000u, R_48, 0)) return -31;
        uint32_t ocr = erd(E_RESP0);
        if (ocr & (1u << 31)) {
            if ((ocr & 0x60000000u) != 0x40000000u) return -32;
            break;
        }
        if (now_us() - start > 2000000) return -33;
        delay_us(10000);
    }
    s_rca = 1;
    if (cmd(2, 0, R_136 | F_CRC, 0)) return -34;
    if (cmd(3, s_rca << 16, r1, 0)) return -35;
    if (cmd(9, s_rca << 16, R_136 | F_CRC, 0)) return -36;
    if (cmd(7, s_rca << 16, R_48B | F_CRC | F_INDEX, 0) || wait_tran()) return -37;
    if (cmd(8, 0, r1, 1) || transfer_data(ext, 1)) return -38;
    /* PARTITION_ACCESS must be the user area. Reject native 4 KiB sectors. */
    if ((bytes[179] & 7) || (bytes[61] & 1)) return -39;
    uint32_t sectors = bytes[212] | ((uint32_t)bytes[213] << 8) |
        ((uint32_t)bytes[214] << 16) | ((uint32_t)bytes[215] << 24);
    if (!sectors || sectors == 0xffffffffu) return -40;
    if (set_clock(25000000) || wait_tran()) return -41;
    s_hc = 1;
    s_sectors = sectors;
    s_ready = 1;
    kprintf("[BM-SD] eMMC user area: %u sectors, EXT_CSD rev %u, base %u MHz\n",
            sectors, (unsigned)bytes[192], s_base_hz / 1000000u);
    return 0;
}
