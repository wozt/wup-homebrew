/* IR: the transceiver on the top edge (its light and its sensor) behind UART 2, as LVC rev 7677 drives it (drvir:
 * ir_uart.c 0xc800-0xd4d0, ir_dma.c 0xc944-0xcd00; mc_ir 0x27a10-0x2a100), measured on the pad 2026-12-01.
 *
 *   UART 2   0xF0004C80, 16 MHz (32 MHz / (0xF0000048 + 1): LVC's board init). A 16550 in its registers:
 *            +0x00 data, +0x08 interrupt enables (bit 0 received data, 1 transmit, 2 line status), +0x0C interrupt id
 *            (bit 0 none pending; >> 1: 1 transmit, 2 data, 3 line status, 6 receive timeout), +0x10 FIFO resets
 *            (bit 1 receive, bit 2 transmit; they clear themselves), +0x14 line control (3: 8N1), +0x1C line status
 *            (bit 0 data, bit 5 room, bit 6 transmitter empty; 1-4, 7 errors), +0x34 FIFO levels (bits 8-12 receive).
 *            +0x30 bit 0: the block on (until set the other registers ignore writes), bit 1: set for TV codes
 *            (LVC 0xd2ae). Timing: +0x24 c, +0x28 a, +0x2C b (a <= b / 2); +0x24 read and written back after (LVC).
 *   modes    +0x3C: 0 IrDA (bit 2: the short 1.6 us pulses LVC's IRCOM uses; without it the receiver floods), bit
 *            rate 1 MHz * a / b (LVC's table 0xafddc); 3 TV codes: carrier 16 MHz * a / (b * c), duty 1 / c, a slot
 *            of d = bits 8-14 carrier cycles, 8 slots a byte, the first slot bit 7, 1 = carrier on. TV codes come
 *            only through DMA (CPU writes are dropped in that mode): channel 1 of the shared controller, 0xF0004060
 *            (LVC 0xc762: source +0x34, length - 1 +0x30, mode +0x24 |= 1, &= ~0xE, |= 0xC: to UART 2, start +0x20
 *            bit 0, 2 stops). Channel 0 is the SPI's (spi.c).
 *   IRQ 5    the UART (LVC 0xccac, handler 0xd3a0): received bytes into a ring here, as LVC's 0xd4fc.
 *
 * Learning (no stock counterpart: LVC only sends TV codes): in the IrDA receive configuration a remote's carrier
 * bursts arrive as back-to-back bytes (one every 87 us at 115200) and its gaps as silence; their timing is the code. */
#include "os.h"

#define U(o)    REG(0xf0004c80u + (o))
#define DMA(o)  REG(0xf0004060u + (o))
#define IRQ     5

enum { OFF, IRDA };
static int st = OFF, lk = -1;
static void lock(void) { if (lk < 0) lk = sem_new(1, 1); sem_wait(lk, -1); }
static void unlock(void) { sem_signal(lk); }

static void block_off(void) { U(0x08) = 0; DMA(0x00) = 2; U(0x10) |= 6; U(0x30) = 0; }
static void block_on(void) { U(0x30) = 0; U(0x30) = 1; U(0x08) = 0; U(0x10) |= 6; }
static void timing(u32 a, u32 b, u32 c) { U(0x28) = a; U(0x2c) = b; U(0x24) = c; U(0x24) = U(0x24); }

/* a / b with 16 MHz * a / (b * c) nearest hz (a 1..255, b <= 65535, b >= 2a) -> b; *a */
static u32 fraction(u32 hz, u32 c, u32 *a_out) {
    u32 ba = 1, bb = 2, be = 0xffffffffu;
    for (u32 a = 1; a <= 255; a++) {
        u32 num = 16000000u * a, den = hz * c, b = (num + den / 2) / den;   /* (32 bits: a <= 255, hz * c <= 1.5 M) */
        if (b < 2 * a || b > 65535) continue;
        u32 got = num / (b * c), e = got > hz ? got - hz : hz - got;
        if (e < be) { be = e; ba = a; bb = b; if (!e) break; }
    }
    *a_out = ba;
    return bb;
}

/* ---- TV codes: on/off durations (us, starting with on) */
static u8 slots[8192] __attribute__((aligned(32)));
int ir_send(u32 carrier, const u32 *us, int n) {
    if (carrier < 10000 || carrier > 500000 || n < 1) return -1;
    for (int i = 0; i < n; i++) if (us[i] > 10000000) return -1;   /* (no single burst or gap over 10 s) */
    lock();
    if (st != OFF) { unlock(); return -2; }                 /* (IrDA open) */
    u32 d = (carrier * 50 + 500000) / 1000000;              /* slots of ~50 us */
    if (d < 1) d = 1;
    if (d > 127) d = 127;
    u32 slot16 = d * 16000000u / carrier, pos = 0;          /* a slot in 1/16 us */
    memset(slots, 0, sizeof slots);
    for (int i = 0; i < n; i++) {
        u32 k = (us[i] * 16 + slot16 / 2) / slot16;
        if (pos + k > sizeof slots * 8 - 16) { unlock(); return -3; }   /* (too long: ~3 s at 38 kHz) */
        if (!(i & 1)) for (u32 j = pos; j < pos + k; j++) slots[j >> 3] |= (u8)(0x80u >> (j & 7));
        pos += k;
    }
    u32 bytes = (pos + 7) / 8 + 2;                          /* (two bytes of quiet after: the line ends off) */
    dcache_clean(slots, bytes);
    u32 a, b = fraction(carrier, 3, &a);
    block_on();
    timing(a, b, 3);                                        /* duty 1/3, as remotes */
    U(0x3c) = d << 8 | 3;
    U(0x30) |= 2;
    DMA(0x14) = (u32)slots; DMA(0x10) = bytes - 1;
    DMA(0x04) = ((DMA(0x04) | 1) & ~0xeu) | 0xc; DMA(0x08) = 0; DMA(0x0c) = 0;
    DMA(0x00) |= 1;
    u32 t = time_us(), max = pos / 16 * slot16 + 50000;
    int r = 0;
    while (DMA(0x00) & 1) { if (time_us() - t > max) { r = -4; break; } sched_sleep(1); }
    while (!r && !(U(0x1c) & 0x40)) if (time_us() - t > max) { r = -4; break; }
    block_off();
    unlock();
    return r;
}

/* ---- learning: a remote's code as on/off durations; 0 nothing in ms, < 0 an error */
int ir_learn(u32 *us, int max, int ms) {
    if (max < 1) return -1;
    lock();
    if (st != OFF) { unlock(); return -2; }
    block_on();
    timing(144, 1250, 1);                                   /* IrDA 115200 (LVC's table entry 0) */
    U(0x3c) = 4;
    for (u32 q = time_us(), t = q; time_us() - t < 100000; ) {   /* stale bytes out; then 20 ms of quiet */
        while (U(0x1c) & 1) { (void)U(0x00); q = time_us(); }
        if (time_us() - q > 20000) break;
    }
    (void)U(0x1c);
    u32 t0 = time_us();
    while (!(U(0x1c) & 1)) {
        if ((int)(time_us() - t0) / 1000 > ms) { block_off(); unlock(); return 0; }
        sched_sleep(1);
    }
    /* timed with interrupts off (a burst's bytes 87 us apart); at most 2 s, done after 150 ms of quiet. Each byte
       lands ~90 us after the flash that began it: bursts read 90 us short and gaps 90 us long (measured against a
       Samsung remote), corrected below */
    irq_off();
    u32 start = time_us(), waiting = (U(0x34) >> 8) & 0x1f;
    if (waiting > 1) start -= (waiting - 1) * 87;           /* (noticed after a sleep: the bytes already queued) */
    u32 last = time_us(), mark = start;
    int n = 0, on = 1;
    for (;;) {
        u32 now = time_us();
        if (U(0x1c) & 1) {
            while (U(0x1c) & 1) (void)U(0x00);
            if (!on) { if (n < max) us[n++] = now - last > 90 ? now - last - 90 : 1; mark = now; on = 1; }
            last = now;
        } else if (on && now - last > 300) {
            if (n < max) us[n++] = last - mark + 135;
            on = 0;
        } else if (!on && now - last > 150000) break;
        if (now - start > 2000000 || n >= max) break;
    }
    irq_on();
    block_off();
    unlock();
    if (n && !(n & 1)) n--;                                 /* (a code ends with a burst) */
    return n;
}

/* ---- IrDA: bytes both ways, received through IRQ 5 into a ring */
static u8 ring[2048]; static volatile u32 head, tail; static volatile int storm;
static void take(void) {                                    /* the receive FIFO into the ring */
    while (U(0x1c) & 1) {
        u8 c = (u8)U(0x00);
        if (head - tail < sizeof ring) { ring[head % sizeof ring] = c; head++; }
    }
}
/* LVC's handler (0xd3a0) loops while +0x0C bit 0 is clear: 2/6 data (0xd4fc), 3 line status (0xd472: on an error it
   turns the receive interrupts off). Here an error (a remote's carrier is not IrDA: framing errors) resets the receive
   FIFO, which clears it, and reception goes on; if the UART still asks after 64 rounds its interrupts go off (no
   storm: irda_read turns them on again) */
static void isr(int irq) {
    (void)irq;
    for (int k = 0; k < 64; k++) {
        u32 iir = U(0x0c);
        if (iir & 1) return;                                /* nothing pending */
        take();
        if ((iir >> 1 & 7) == 3 || (U(0x1c) & 0x9e)) { U(0x10) |= 2; (void)U(0x1c); }
    }
    U(0x08) = 0; storm = 1;
}
static const u16 rate_ab[12][3] = {                         /* LVC's table 0xafddc: bit rate, a, b */
    { 1152, 144, 1250 }, { 960, 120, 1250 }, { 720, 90, 1250 }, { 576, 72, 1250 }, { 480, 60, 1250 }, { 384, 48, 1250 },
    { 360, 36, 1000 }, { 240, 24, 1000 }, { 192, 24, 1250 }, { 180, 18, 1000 }, { 120, 12, 1000 }, { 96, 12, 1250 } };
int irda_open(u32 bitrate) {
    u32 a = 0, b = 0;
    for (int i = 0; i < 12; i++) if (rate_ab[i][0] * 100u == bitrate) { a = rate_ab[i][1]; b = rate_ab[i][2]; }
    if (!a) {                                               /* (another rate: 1 MHz * a / b, the nearest) */
        if (bitrate < 16 || bitrate > 500000) return -1;
        b = fraction(bitrate * 16, 1, &a);
    }
    lock();
    if (st != OFF) { unlock(); return -2; }
    block_on();
    timing(a, b, 1);
    U(0x3c) = 4;                                            /* IrDA, short pulses (LVC's mc_ir, 0x2870c) */
    U(0x10) |= 2; head = tail = 0; storm = 0;
    irq_attach(IRQ, 6, isr);
    U(0x08) = 5;                                            /* received data, line status (LVC 0xd08a) */
    st = IRDA;
    unlock();
    return 0;
}
int irda_write(const u8 *p, int n) {
    lock();
    if (st != IRDA) { unlock(); return -2; }
    u32 t = time_us();
    for (int i = 0; i < n; ) {
        if (U(0x1c) & 0x20) { for (int k = 0; k < 16 && i < n; k++) U(0x00) = p[i++]; t = time_us(); }
        else if (time_us() - t > 500000) { unlock(); return -4; }
    }
    while (!(U(0x1c) & 0x40)) if (time_us() - t > 500000) break;
    unlock();
    return n;
}
int irda_read(u8 *p, int max, int ms) {
    if (st != IRDA) return -2;
    u32 t = time_us();
    for (;;) {
        if (storm) {                                        /* (interrupts were turned off: by hand, then on again) */
            irq_off(); take(); if (U(0x1c) & 0x9e) U(0x10) |= 2; storm = 0; U(0x08) = 5; irq_on();
        }
        if (head != tail || (int)(time_us() - t) / 1000 >= ms) break;
        sched_sleep(1);
    }
    int n = 0;
    while (n < max && head != tail) { p[n++] = ring[tail % sizeof ring]; tail++; }
    return n;
}
void ir_close(void) {                                       /* (also when an app ends: app.c) */
    lock();
    if (st == IRDA) irq_mask(IRQ);
    block_off();
    st = OFF;
    unlock();
}
