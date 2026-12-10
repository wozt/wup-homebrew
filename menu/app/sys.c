/* sys: the pad's power state for the menu: the input report's byte 4 (AC, charging, headphones) and the UIC's battery
 * level (command 0x10: 0..6), through the kernel. */
#include <string.h>
#include "sys.h"
typedef unsigned u32; typedef unsigned char u8;
#include "wupk.h"
#define FW_REPORT (WUPK->report)
int uic_query(int cmd) { u8 c = (u8)cmd, v = 0; return WUPK->uic(&c, 1, &v, 1) ? -1 : v; }
/* the GamePad's region, from the power chip's EEPROM: 0 Japan, 1 North America, 2 Europe, 3 China, 4 South Korea,
   5 Taiwan, 6 Australia (LVC's names: 0x69572), -1 not known. The record {region, CRC-16} is at 0x1203, its copy at
   0x1283: LVC 0x3c35c checks them (0x3c240; the CRC 0x3b18c) in its RAM copy of the EEPROM from 0x1100, at +0x103 and
   +0x183, and 0x3c456 uses the byte. Read in 128-byte blocks, as libwup's fs.c does */
int sys_region(void) {
    static uint8_t blk[128] __attribute__((aligned(4)));
    for (int copy = 0; copy < 2; copy++) {
        uint8_t q[4] = { 0x03, 0x12, (uint8_t)(copy * 0x80), 0x80 };
        memset(blk, 0xff, sizeof blk);
        if (WUPK->uic(q, 4, blk, sizeof blk)) continue;
        uint32_t c = 0xffffu ^ blk[3];
        for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0x8408u : c >> 1;
        if (c == (uint32_t)(blk[4] | blk[5] << 8) && blk[3] <= 6) return blk[3];
    }
    return -1;
}
void sys_power(power_t *p) {
    u8 s = FW_REPORT[4];
    p->ac = s & 1; p->charging = (s >> 6) & 1; p->headphones = (s >> 5) & 1;
    p->raw = FW_REPORT[5];
    int lv = uic_query(0x10);
    p->level = lv;
    p->percent = lv >= 0 && lv <= 6 ? (lv * 100 + 3) / 6 : -1;
    if (lv == 0 && p->charging) p->percent = -1;          /* the UIC reports level 0 while charging (seen) ... */
    else if (lv == 0 && p->ac) p->percent = 100;          /* ... and on power once charged: full, not empty (2026-11-30) */
}
