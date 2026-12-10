/* IR (wup.h): the kernel's IR port (wupk.h, version 8) and remote-control protocols on it. The protocols' timings
 * and bit orders are those of Linux's encoders (drivers/media/rc: ir-nec-decoder.c, ir-sony-decoder.c,
 * ir-rc5-decoder.c, rc-ir-raw.c); Samsung32 as the pad learned it from a Samsung remote (2026-12-01). */
#include <string.h>
#include "wup.h"
#include "wupk.h"

static int have(void) { return WUPK->version >= 8; }

int wup_ir_send(uint32_t carrier_hz, const uint32_t *us, int n) { return have() ? WUPK->ir_send(carrier_hz, us, n) : -1; }
int wup_ir_learn(uint32_t *us, int max, int ms) { return have() ? WUPK->ir_learn(us, max, ms) : -1; }
int wup_irda_open(uint32_t bitrate) { return have() ? WUPK->irda_open(bitrate) : -1; }
int wup_irda_write(const void *p, int n) { return have() ? WUPK->irda_write((const uint8_t *)p, n) : -1; }
int wup_irda_read(void *p, int max, int ms) { return have() ? WUPK->irda_read((uint8_t *)p, max, ms) : -1; }
void wup_irda_close(void) { if (have()) WUPK->ir_close(); }

/* durations built as levels: equal neighbours merge, the first is on */
typedef struct { uint32_t us[160]; int n; } code_t;
static void add(code_t *c, int on, uint32_t us) {
    if (!c->n && !on) return;                               /* (nothing before the first burst) */
    if (c->n && ((c->n - 1) & 1) == !on) c->us[c->n - 1] += us;   /* (same level as the last: longer) */
    else if (c->n < (int)(sizeof c->us / sizeof c->us[0])) c->us[c->n++] = us;
}
static int send(uint32_t carrier, code_t *c) {
    if (c->n && !(c->n & 1)) c->n--;                         /* (ends with a burst: the gap after is silence) */
    return wup_ir_send(carrier, c->us, c->n);
}

/* NEC, 38 kHz, 563 us units: 16 on, 8 off, 32 bits LSB first (1 on, then 1 off for 0 or 3 for 1), 1 on */
static void nec_frame(code_t *c, uint32_t bits32, uint32_t header_on) {
    add(c, 1, header_on); add(c, 0, 8 * 563);
    for (int i = 0; i < 32; i++) { add(c, 1, 563); add(c, 0, (bits32 >> i & 1) ? 3 * 563 : 563); }
    add(c, 1, 563);
}
int wup_ir_send_nec(uint16_t address, uint8_t command) {
    uint32_t a = address > 0xff ? address : (uint32_t)(address | (address ^ 0xff) << 8);   /* (16 bits: extended NEC) */
    code_t c = { .n = 0 };
    nec_frame(&c, a | (uint32_t)command << 16 | (uint32_t)(command ^ 0xff) << 24, 16 * 563);
    return send(38000, &c);
}
/* Samsung32: NEC's bits with a 4.5 ms header and the address sent twice; two frames 108 ms apart */
int wup_ir_send_samsung(uint8_t address, uint8_t command) {
    code_t c = { .n = 0 };
    for (int f = 0; f < 2; f++) {
        int start = c.n; uint32_t t = 0;
        uint32_t b = address | (uint32_t)address << 8 | (uint32_t)command << 16 | (uint32_t)(command ^ 0xff) << 24;
        add(&c, 1, 4500); add(&c, 0, 4500);
        for (int i = 0; i < 32; i++) { add(&c, 1, 560); add(&c, 0, (b >> i & 1) ? 1690 : 560); }
        add(&c, 1, 560);
        for (int i = start; i < c.n; i++) t += c.us[i];
        if (!f) add(&c, 0, 108000 - t);
    }
    return send(38000, &c);
}
/* Sony SIRC, 40 kHz, 600 us units: 4 on, then each bit LSB first: 1 off, 1 on (0) or 2 on (1). The command's 7 bits,
   then the device's 5 (12-bit codes) or 8 (15-bit), or 5 and an 8-bit extension (20-bit). Three frames, 45 ms each */
int wup_ir_send_sony(int bits, uint16_t device, uint8_t command, uint8_t extended) {
    uint32_t raw, len;
    if (bits == 12) { raw = (command & 0x7fu) | (device & 0x1fu) << 7; len = 12; }
    else if (bits == 15) { raw = (command & 0x7fu) | (device & 0xffu) << 7; len = 15; }
    else if (bits == 20) { raw = (command & 0x7fu) | (device & 0x1fu) << 7 | (uint32_t)extended << 12; len = 20; }
    else return -1;
    code_t c = { .n = 0 };
    for (int f = 0; f < 3; f++) {
        int start = c.n; uint32_t t = 0;
        add(&c, 1, 4 * 600);
        for (uint32_t i = 0; i < len; i++) { add(&c, 0, 600); add(&c, 1, (raw >> i & 1) ? 1200 : 600); }
        for (int i = start; i < c.n; i++) t += c.us[i];
        if (f < 2) add(&c, 0, 45000 - t);
    }
    return send(40000, &c);
}
/* RC-5 (Philips), 36 kHz: 14 Manchester bits of 2 x 889 us, MSB first, 1 = off then on: start (1), field (the inverse
   of command bit 6), toggle, 5 address bits, 6 command bits. The first start bit's off half is the silence before */
int wup_ir_send_rc5(uint8_t address, uint8_t command, int toggle) {
    uint32_t data = 1u << 13 | (uint32_t)!(command & 0x40) << 12 | (uint32_t)!!toggle << 11 | (address & 0x1fu) << 6 | (command & 0x3fu);
    code_t c = { .n = 0 };
    for (int i = 13; i >= 0; i--) {
        int one = data >> i & 1;
        add(&c, !one, 889); add(&c, one, 889);
    }
    return send(36000, &c);
}
