/* The Streamer: a computer's picture, sound and controls on the GamePad. The other side is libwupstream
 * (../../libwupstream): a program there draws, the library encodes it for the pad's hardware H.264
 * decoder and sends it here. The Homebrew Menu carries this (tools/mkstream.py) and starts it from its Streamer screen.
 *
 * Protocol (UDP, little endian). The pad listens on port 50000.
 *   pad -> broadcast:50001  'B' 3 0 0                        every second while no computer is connected (also the menu's
 *                                                            Streamer screen, which starts this at the first hello: ui.c)
 *   PC  -> pad   'H' 3 flags light led 0 0 0, name[24]        hello / keepalive (every 250 ms), 32 bytes
 *                flags: 1 = the microphone, 2 = the camera, 4 = NFC, 8 = the sensor bar, 16 = the program can end what
 *                runs (the GamePad's menu offers Quit Game); light: the backlight 1..6 (0 =
 *                leave it), bit 6 = off, bit 7 = keep it; led: the HOME button's light 0..100; name: the program's
 *                Any program is taken, the first to say hello; until it ends ('Q', or 1.5 s of nothing) the others wait.
 *                (Version 2 had a tag here that paired one app with one program. Older versions are not answered.)
 *   PC  -> pad   'X' id kind(1 = send, 2 = learn) 0, u32 carrier in Hz (learn: how long to wait, in ms), u16 count, u16 0,
 *                then count x u32 on/off times in us: infrared, said again until answered
 *   pad -> PC    'Y' id kind 0, i32 result, u16 count, u16 0, then count x u32: the answer (learn: the times)
 *                'V' flags(1 = keyframe) 0 0, u32 frame, u32 offset, u32 total, then <= 1400 bytes
 *                'A' 0 0 0, u32 seq, then 48 kHz 16-bit stereo PCM (a multiple of 16 bytes)
 *                'R' on(1)/off(0)                                 the rumble motor (said again with every frame while on)
 *                'Q'                                             the computer is done
 *                'K'                                             the camera's encoder again (a frame was lost)
 *   pad -> PC    'M' 0 0 0, u32 sample number, then the microphone: 16-bit mono 48 kHz
 *   pad -> PC    'C' run part parts, u32 frame, then <= 1024 bytes: the camera, encoded (640 x 480 H.264 slice data); run
 *                counts the encoder's starts, frame is the number within the run (0: a keyframe; every frame the
 *                encoder made is counted, sent or not: a gap is a lost frame, and only a new run repairs it)
 *   pad -> PC    'T' present protocol uid_len, u32 change, atqa[2], sak, whole(1: data is the tag's whole memory),
 *                u16 data length, 0 0, uid[10], 0 0, then the data (a Type 2 tag's pages; <= 924 bytes): the NFC reader.
 *                change counts the tags put down and taken away; sent at every change and twice a second
 *   pad -> PC    'N' count 0 0, then count x {u32 frame, u16 packet (0xffff: all of it), u16 0}: send these again
 *   pad -> PC    'E' 1 0 0                                       the GamePad's menu: Quit Game (said again until 'Q')
 *   pad -> PC    'I' flags(1 = send a keyframe; bits 1-3: frames waiting for the decoder), u16 clock ticks (~1 us)
 *                since the screen's last refresh, u8 backlight (1..6, 0 = off), 0 0 0, the 128-byte input report
 * Started with an app's path as its argument (an app that carries the Streamer, such as Moonlight), it starts that
 * app again when it ends, instead of the menu.
 * Video is each frame's raw CABAC slice data, put together here from its packets and handed whole to the hardware
 * decoder (libwup's wup_video_*: the kernel's driver). While video plays the screen's memory is the decoder's: the
 * screen is black again when a stream ends. */
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "wup.h"
#include "handoff.h"                                  /* (WUP_HO_STREAMER) */
#include "wup_hw.h"                                   /* (hw_backlight_percent: the table's levels) */

WUP_APP("Streamer");
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
#define CLOCK   (*(volatile u32 *)0xf0000408u)                /* free-running, ~997.3 kHz */

static u32 ms_, last_clk, frac;
static u32 clock_ms(void) { u32 c = CLOCK; frac += c - last_clk; last_clk = c; ms_ += frac / 997; frac %= 997; return ms_; }

/* ---- the computer */
static int sock = -1;
static struct sockaddr_in peer_sa;
static u32 peer_on, last_ms, quiet_until, beacon_ms, in_ms, stat_ms;
static u16 in_seq;
static void send_to(const struct sockaddr_in *to, const void *d, u32 n) { sendto(sock, d, n, 0, (const struct sockaddr *)to, sizeof *to); }
static void send_peer(const void *d, u32 n) { if (peer_on) send_to(&peer_sa, d, n); }
static int send_peer_ok(const void *d, u32 n) {           /* 0, or < 0: not taken now (no room): try again later */
    return peer_on && sendto(sock, d, n, MSG_DONTWAIT, (const struct sockaddr *)&peer_sa, sizeof peer_sa) == (int)n ? 0 : -1;
}

/* ---- video: whole frames to the hardware decoder (wup_video_frame). Every keyframe restarts it; after a lost or late
   frame only a keyframe goes on (wup_video_need_key); the kernel watches it for stalls. The screen stays dark until
   the decoder has taken 3 frames (no stale picture shown), then lights up. */
static u32 von, need_idr = 1, frames, shown, lit_at, lit_ms;
static u32 level, leave_ms;                               /* the screen's brightness now, 0..256; when HOME was pressed */
static int menu_on;                                       /* HOME's menu is up (the picture faded out; menu_* below) */
static char peer_name[25];                                /* the program's name, from its hello (the menu shows it) */
static int can_quit;                                      /* it can end the game (hello bit 4): the menu offers Quit Game */
static void hello_name(const u8 *d) { for (int i = 0; i < 24; i++) peer_name[i] = (char)d[8 + i]; peer_name[24] = 0; }
static u32 keys, lost, stalls, gap_max, poll_ms, full, t_start;   /* (counters, logged every 5 s) */
static int frame_done(const u8 *data, u32 len, int idr, u32 now) {   /* 0, or < 0: dropped */
    if (!idr && (need_idr || wup_video_need_key())) { need_idr = 1; return -1; }
    if (!shown) { gfx_brightness(0); if (wup_video_open()) return -1; shown = 1; lit_at = 0; }
    if (wup_video_frame(data, len, idr)) { need_idr = 1; if (von) stalls++; von = 0; return -1; }
    von = 1; need_idr = 0; frames++; if (idr) keys++;
    if (shown == 1 && ++lit_at == 3) { shown = 2; lit_ms = now; level = 0; }
    return 0;
}
static u32 waiting(void) { return von ? (u32)wup_video_waiting() : 0; }

/* Frames come in packets of 1400 bytes, and Wi-Fi loses some. The frames waiting for the decoder (the cushion) give the
   time to get a lost packet again: up to 4 frames are put together at once, each at its place in the ring, and go to
   the decoder in order as they become whole. What is missing is asked for again ('N'): when later packets show the
   gap, or nothing came for 6 ms. A frame still not whole after 45 ms is given up: a keyframe then. */
#define NASM 4
#define FRAME_MAX (128 * 1400u)                               /* (a frame of up to 128 packets) */
static struct { u32 len, npk, have, got[4], t_rx, t_nack, t_head; u8 known, idr; u8 *data; } as[NASM];
static u32 next_f, seen_f, sync, resent;
static void nack(u32 now);
static void as_clear(int i) { u8 *d = as[i].data; memset(&as[i], 0, sizeof as[i]); as[i].data = d; }
static void as_reset(u32 f) { for (int i = 0; i < NASM; i++) as_clear(i); next_f = seen_f = f; sync = 1; }
static void video(const u8 *d16, u32 len, const u8 *h, u32 now) {      /* d16: the data after the 16-byte header */
    u32 fno = *(u32 *)(h + 4), off = *(u32 *)(h + 8), total = *(u32 *)(h + 12), n = len - 16u, idr = h[1] & 1;
    if (idr && (!sync || fno != next_f || !as[0].idr)) {       /* a keyframe: the decoder starts again with it, at the ring's start */
        if (sync && (int)(fno - next_f) < 0) return;           /* (an old one, again) */
        as_reset(fno); as[0].idr = 1; as[0].t_head = now;
    }
    if (!sync || (need_idr && !as[0].idr)) return;             /* waiting for a keyframe */
    int d = (int)(fno - next_f);
    if (d < 0) return;                                         /* (already whole: a packet sent twice) */
    if (d >= NASM) { lost++; need_idr = 1; sync = 0; return; } /* too far ahead: we lost the thread */
    if ((int)(fno - seen_f) > 0) seen_f = fno;
    if (!as[d].known) {
        if (!total || total > FRAME_MAX) { full++; need_idr = 1; sync = 0; return; }
        as[d].known = 1; as[d].len = total; as[d].npk = (total + 1399) / 1400; as[d].have = 0; as[d].idr = (u8)idr;
        memset(as[d].got, 0, sizeof as[d].got);
    }
    u32 k = off / 1400;
    if (off % 1400 || k >= as[d].npk || off + n > as[d].len || (n != 1400 && off + n != as[d].len)) return;
    if (!(as[d].got[k / 32] >> (k % 32) & 1)) {
        memcpy(as[d].data + off, d16, n);
        as[d].got[k / 32] |= 1u << (k % 32); as[d].have++;
    }
    as[d].t_rx = now;
    if (d > 0 && as[d - 1].have != as[d - 1].npk) nack(now);   /* a later frame has begun: what the earlier lacks is lost */
    while (as[0].known && as[0].have == as[0].npk) {           /* whole frames, in order, to the decoder */
        if (frame_done(as[0].data, as[0].len, as[0].idr, now) && !as[0].idr) { sync = 0; return; }
        u8 *d0 = as[0].data;
        for (int i = 0; i < NASM - 1; i++) as[i] = as[i + 1];
        as[NASM - 1].data = d0; as_clear(NASM - 1);
        next_f++; as[0].t_head = now;
    }
}
/* the screen lit once the decoder has had its first 3 frames a moment (its stalls: the kernel's) */
static void watchdog(u32 now) {                           /* (the fades: libwup's, a step at a time, the stream going on) */
    static u32 step_ms;
    if (shown < 2 || now - step_ms < 8) return;
    step_ms = now;
    u32 to = leave_ms ? now - leave_ms < GFX_FADE_MS ? 256 - (now - leave_ms) * 256 / GFX_FADE_MS : 0
                      : now - lit_ms < 50 ? 0 : now - lit_ms - 50 < GFX_FADE_MS ? (now - lit_ms - 50) * 256 / GFX_FADE_MS : 256;
    if (leave_ms && to > level) to = level;               /* (not brighter than the fade in had come) */
    if (to != level) gfx_brightness((int)(level = to));
}
/* ask for what is missing of the frames being put together: 'N' count 0 0, then per packet u32 frame, u16 index
   (0xffff: the whole frame: none of it came), u16 0. A frame at most every 8 ms. */
static void nack(u32 now) {
    u8 m[4 + 8 * 40] = { 'N' }; u32 c = 0;
    for (int i = 0; i < NASM && (int)(next_f + i - seen_f) <= 0 && c < 40; i++) {
        int newest = next_f + i == seen_f;
        if (as[i].known && as[i].have == as[i].npk) continue;
        if (now - as[i].t_nack < 8 && as[i].t_nack) continue;
        if (newest && as[i].known && now - as[i].t_rx < 6) continue;   /* (still coming) */
        u32 f = next_f + i;
        if (!as[i].known) { memcpy(m + 4 + 8 * c, &f, 4); m[8 + 8 * c] = m[9 + 8 * c] = 0xff; m[10 + 8 * c] = m[11 + 8 * c] = 0; c++; }
        else for (u32 k = 0; k < as[i].npk && c < 40; k++)
            if (!(as[i].got[k / 32] >> (k % 32) & 1)) { memcpy(m + 4 + 8 * c, &f, 4); m[8 + 8 * c] = (u8)k; m[9 + 8 * c] = (u8)(k >> 8); m[10 + 8 * c] = m[11 + 8 * c] = 0; c++; }
        as[i].t_nack = now ? now : 1;
    }
    if (!c || !peer_on) return;
    m[1] = (u8)c; resent += c;
    send_peer(m, 4 + 8 * c);
}

/* ---- sound: libwup's speaker ring, at most 128 ms queued */
static void audio(const u8 *d8, u32 len) {
    u32 n = (len - 8u) & ~15u;
    if (n && wup_audio_queued() < 48000 * 128 / 1000) wup_audio_queue((const int16_t *)d8, (int)(n / 4));
}
/* ---- the motor: on while the computer keeps saying so (with every frame), off 100 ms after the last "on" */
static u32 motor_ms, motor_on;
static void motor(int on, u32 now) {
    if (on) { if (!motor_on) wup_rumble(1); motor_on = 1; motor_ms = now; } else if (motor_on) { wup_rumble(0); motor_on = 0; }
}
/* ---- the microphone */
static u32 mic_on, mic_seq;
static void mic(int on) { if (on == (int)mic_on) return; if (on) wup_mic_open(); else wup_mic_close(); mic_on = (u32)on; }
static void mic_poll(u32 now) {                      /* in packets of 512 samples (or what came in 15 ms): read as it
                                                         comes, a few samples a time, it was ~1000 small packets a second,
                                                         which with the camera's brought the radio down (2026-11-26) */
    static u8 m[8 + 1024] __attribute__((aligned(4))) = { 'M' };
    static u32 have, first_ms;
    while (have < 512) {
        int n = wup_mic_read((int16_t *)(m + 8) + have, (int)(512 - have));
        if (n <= 0) break;
        if (!have) first_ms = now;
        have += (u32)n;
    }
    if (have == 512 || (have && now - first_ms >= 15)) {
        memcpy(m + 4, &mic_seq, 4); mic_seq += have;
        send_peer(m, 8 + 2 * have);
        have = 0;
    }
}
/* ---- the camera, through the hardware encoder (while video is open): a frame goes out in parts of 1024 bytes while
   the radio's send queue keeps 6 of its 16 places free, so the input and the requests for lost video ('N') always
   find room (measured in wup-os: sent as fast as the queue took them, the parts crowded those out). At most 4 parts a
   pass (~4 MB/s, a frame is ~50 KB at most): the queue's room shows only once lwIP's thread has passed them on, and a
   whole frame at once overran lwIP's buffers, losing parts in every frame (2026-11-26). A part not taken is sent
   again next pass. A frame that comes while the last is still going out is dropped; the computer asks for a new run
   ('K') when it sees a gap. */
#define CAMF 0x10000
static u8 *cam_f, *cam_new;
static u32 cam_on, cam_want, cam_len, cam_pos, cam_no, cam_sent, cam_drop, cam_idx, cam_asked, cam_busy, cam_restarts;
static u8 cam_run, cam_seen;
static void cam(int on) {
    cam_want = (u32)on;
    if (on == (int)cam_on || (on && !von)) return;     /* (the encoder needs the decoder running: started with it) */
    if (on) { if (wup_camera_encode_open()) return; cam_len = cam_pos = 0; cam_seen = 0xff; }
    else wup_camera_encode_close();
    cam_on = (u32)on;
}
static void cam_poll(void) {
    for (;;) {
        int n = wup_camera_encode_read(cam_len ? cam_new : cam_f, CAMF);
        if (n <= 0) break;
        u8 run = (u8)wup_camera_encode_starts();
        if (run != cam_seen) { cam_seen = run; cam_idx = 0; }      /* (a new run: its frames from 0) */
        if (cam_len) cam_drop++; else { cam_len = (u32)n; cam_pos = 0; cam_no = cam_idx; cam_run = run; }
        cam_idx++;
    }
    for (int parts = 0; cam_len && parts < 4 && wup_net_tx_room() > 6; parts++) {
        static u8 m[8 + 1024] __attribute__((aligned(4))) = { 'C' };
        u32 k = cam_len - cam_pos < 1024 ? cam_len - cam_pos : 1024;
        m[1] = cam_run; m[2] = (u8)(cam_pos / 1024); m[3] = (u8)((cam_len + 1023) / 1024);
        memcpy(m + 4, &cam_no, 4); memcpy(m + 8, cam_f + cam_pos, k);
        if (send_peer_ok(m, 8 + k)) { cam_busy++; break; }
        cam_pos += k;
        if (cam_pos == cam_len) { cam_len = 0; cam_sent++; }
    }
}

/* ---- NFC (asked for with the hello's bit 2): a thread of its own looks for tags and reads them (the kernel's reader
   blocks for milliseconds at a time: never the video's loop), and reports what is on the reader ('T'): at every change,
   and twice a second (UDP: a lost report is made good by the next). Type 2 tags (amiibo, NTAG) are read whole when put
   down, then checked for every 300 ms by reading their first page; other tags are only identified. */
static struct { u8 present, proto, uid_len, sak, whole, atqa[2]; u16 len; u8 uid[10]; u8 data[231 * 4]; } nfc_cur;
static volatile u32 nfc_want, nfc_change, nfc_quit;
static int nfc_lock = -1, nfc_thread = -1;
static u32 nfc_sent = ~0u, nfc_ms;
static void nfc_publish(const wup_nfc_tag_t *t, const u8 *data, int len) {
    wup_sem_wait(nfc_lock, -1);
    memset(&nfc_cur, 0, sizeof nfc_cur);
    if (t) {
        nfc_cur.present = 1; nfc_cur.proto = t->protocol; nfc_cur.uid_len = t->uid_len; nfc_cur.sak = t->sak;
        memcpy(nfc_cur.atqa, t->atqa, 2); memcpy(nfc_cur.uid, t->uid, t->uid_len);
        if (len > 0) { nfc_cur.whole = 1; nfc_cur.len = (u16)len; memcpy(nfc_cur.data, data, (size_t)len); }
    }
    nfc_change++;
    wup_sem_signal(nfc_lock);
}
static void nfc_run(void *unused) {
    (void)unused;
    static u8 mem[231 * 4];
    int open = 0, have = 0, misses = 0;
    wup_nfc_tag_t cur;
    while (!nfc_quit) {
        if (!nfc_want) {
            if (open) { wup_nfc_close(); open = 0; if (have) { have = 0; nfc_publish(NULL, NULL, 0); } }
            wup_thread_sleep(100); continue;
        }
        if (!open) {
            if (wup_nfc_open()) { wup_log("wupstream: the NFC reader did not start\n"); wup_thread_sleep(2000); continue; }
            open = 1;
        }
        wup_nfc_tag_t t;
        int r = wup_nfc_poll(&t);
        if (r == 1 && (!have || t.uid_len != cur.uid_len || memcmp(t.uid, cur.uid, t.uid_len))) {   /* put down */
            int len = 0;
            if (t.protocol == WUP_NFC_T2T) {
                int pages = wup_nfc_t2_pages();
                if (pages > 0 && !wup_nfc_t2_read(0, pages, mem)) len = pages * 4;
            }
            cur = t; have = 1; misses = 0;
            nfc_publish(&t, mem, len);
        } else if (r == 1) {                                  /* still there? */
            u8 rd[2] = { 0x30, 0x00 }, b[16];
            if (t.protocol != WUP_NFC_T2T || wup_nfc_transceive(rd, 2, b, sizeof b, 100) < 0) {
                wup_nfc_release();                            /* (others: found again by the next poll if still there) */
                if (t.protocol == WUP_NFC_T2T) { have = 0; nfc_publish(NULL, NULL, 0); }
            }
            misses = 0;
        } else if (have && ++misses >= 4) { have = 0; nfc_publish(NULL, NULL, 0); }   /* taken away */
        wup_thread_sleep(have ? 300 : 100);
    }
    if (open) wup_nfc_close();
}
static void nfc(int on) {
    nfc_want = (u32)on;
    if (on && nfc_thread < 0) {
        if (nfc_lock < 0) nfc_lock = wup_sem_new(1, 1);
        nfc_quit = 0; nfc_thread = wup_thread_start(nfc_run, NULL, 8192, -1);
    }
}
static void nfc_report(u32 now) {
    if (!nfc_want || nfc_lock < 0 || (nfc_sent == nfc_change && now - nfc_ms < 500)) return;
    static u8 m[28 + sizeof nfc_cur.data] __attribute__((aligned(4)));
    wup_sem_wait(nfc_lock, -1);
    u32 c = nfc_change;
    memset(m, 0, 28);
    m[0] = 'T'; m[1] = nfc_cur.present; m[2] = nfc_cur.proto; m[3] = nfc_cur.uid_len; memcpy(m + 4, &c, 4);
    m[8] = nfc_cur.atqa[0]; m[9] = nfc_cur.atqa[1]; m[10] = nfc_cur.sak; m[11] = nfc_cur.whole;
    m[12] = (u8)nfc_cur.len; m[13] = (u8)(nfc_cur.len >> 8); memcpy(m + 16, nfc_cur.uid, 10);
    memcpy(m + 28, nfc_cur.data, nfc_cur.len);
    u32 n = 28u + nfc_cur.len;
    wup_sem_signal(nfc_lock);
    send_peer(m, n); nfc_sent = c; nfc_ms = now;
}

/* ---- infrared ('X'): a thread of its own sends a code, or learns one from a remote (both wait). The answer is kept and
   said again when the same request comes again (UDP). While a code is being recorded the kernel has interrupts off, so
   the picture stands still for that moment. */
#define IR_MAX 340
static struct { u8 id, kind; u32 arg; int n; u32 us[IR_MAX]; } ir_req;
static u32 ir_us[IR_MAX];
static volatile u32 ir_busy, ir_have;                     /* running; the answer to ir_id is there */
static volatile int ir_result, ir_n;
static u8 ir_id, ir_kind;
static int ir_thread = -1;
static void ir_run(void *unused) {
    (void)unused;
    ir_n = 0;
    if (ir_req.kind == 1) ir_result = wup_ir_send(ir_req.arg, ir_req.us, ir_req.n);
    else { int n = wup_ir_learn(ir_us, IR_MAX, (int)(ir_req.arg > 15000 ? 15000 : ir_req.arg)); ir_result = n; ir_n = n > 0 ? n : 0; }
    ir_have = 1; ir_busy = 0;
}
static void ir_answer(void) {
    static u8 m[12 + 4 * IR_MAX] __attribute__((aligned(4)));
    int r = ir_result; u16 n = (u16)ir_n;
    memset(m, 0, 12);
    m[0] = 'Y'; m[1] = ir_id; m[2] = ir_kind; memcpy(m + 4, &r, 4); memcpy(m + 8, &n, 2);
    memcpy(m + 12, ir_us, 4u * n);
    send_peer(m, 12u + 4u * n);
}
static void ir_request(const u8 *d, u32 len) {
    u32 arg; u16 n;
    if (len < 12 || ir_busy) return;                      /* (busy: the computer asks again) */
    if (ir_have && d[1] == ir_id) { ir_answer(); return; }
    memcpy(&arg, d + 4, 4); memcpy(&n, d + 8, 2);
    if ((d[2] != 1 && d[2] != 2) || n > IR_MAX || len < 12u + 4u * n || (d[2] == 1 && !n)) return;
    if (ir_thread >= 0) { wup_thread_join(ir_thread, 100); ir_thread = -1; }
    ir_req.id = ir_id = d[1]; ir_req.kind = ir_kind = d[2]; ir_req.arg = arg; ir_req.n = n;
    memcpy(ir_req.us, d + 12, 4u * n);
    ir_have = 0; ir_busy = 1;
    ir_thread = wup_thread_start(ir_run, NULL, 4096, -1);
    if (ir_thread < 0) { ir_result = -1; ir_n = 0; ir_have = 1; ir_busy = 0; }
}
/* ---- the sensor bar and the HOME button's light (both said in every hello) */
static u32 bar_on, led_now;
static void bar(u32 on) { if (on != bar_on) { hw_sensorbar((int)on); bar_on = on; } }
static void led(u32 v) { if (v > 100) v = 100; if (v != led_now) { wup_home_led((int)v); led_now = v; } }

/* ---- the backlight: the computer's level while it streams (1..6: the pad's own table, as wupstream counts them; libwup
   takes a percentage), off and on. Told back to the computer as a level (1..6), the menu's own taken to the nearest. */
static u32 light_now, light_off;
static int level_now(void) {
    if (light_now & 7) return (int)(light_now & 7) > 6 ? 6 : (int)(light_now & 7);
    int p = wup_backlight_level(), best = 1;
    for (int l = 2; l <= 6; l++) if (abs(hw_backlight_percent(l) - p) < abs(hw_backlight_percent(best) - p)) best = l;
    return best;
}
static void light(u32 v) {                                /* (from every hello) */
    if (v == light_now) return;
    light_now = v;
    if (v & 0x40) { if (!light_off) wup_backlight(0); light_off = 1; return; }
    light_off = 0; wup_backlight(light_now & 7 ? hw_backlight_percent(level_now()) : wup_backlight_level());
}

/* ---- the screen while no computer streams */
static int net_ok;
static void black(void) {                                 /* nothing to see but pictures: black until the first, and after the last */
    wup_screen();
    gfx_fill(0, 0, GFX_W, GFX_H, RGB(0, 0, 0));
    gfx_present_all();
}
static u32 over, idle_ms;                                 /* a stream ran and is over; when nothing was connected last */
static void end_session(void) {
    u32 was = shown;
    if (was) over = 1;
    cam(0); cam_want = 0;                                  /* (the encoder first: it runs beside the decoder) */
    if (was) { if (level) gfx_fade((int)level, 0); level = 0; gfx_brightness(0); wup_video_close(); }     /* (the screen was the decoder's: drawn again, dark) */
    motor(0, 0); mic(0); nfc(0); bar(0); led(0);
    if (light_off) light_off = 0;
    if (light_now) { light_now = 0; wup_backlight(wup_backlight_level()); }
    peer_on = von = sync = shown = menu_on = 0; need_idr = 1;
    idle_ms = clock_ms();
    black();                                               /* (the screen was the decoder's) */
    wup_log("wupstream: stream ended\n");
}
static void packet(const u8 *d, u32 len, const struct sockaddr_in *from, u32 now) {
    u8 h[16] __attribute__((aligned(4)));
    u32 n = len < 16 ? len : 16;
    memcpy(h, d, n);
    if (n < 4 || (int)(now - quiet_until) < 0) return;
    if (h[0] == 'H' && (len < 32 || h[1] != 3)) return;      /* (another version) */
    if (!peer_on && h[0] == 'H') {
        peer_sa = *from; peer_on = 1; ir_have = 0; need_idr = 1; frames = keys = lost = resent = stalls = full = gap_max = 0; stat_ms = t_start = now;
        wup_log("wupstream: stream started\n");
    }
    if (!peer_on || from->sin_addr.s_addr != peer_sa.sin_addr.s_addr || from->sin_port != peer_sa.sin_port) return;
    last_ms = now;
    if (h[0] == 'H') { hello_name(d); can_quit = h[2] >> 4 & 1; }
    if (h[0] == 'H') { mic(h[2] & 1); cam(h[2] >> 1 & 1); nfc(h[2] >> 2 & 1); bar(h[2] >> 3 & 1); light(h[3]); led(h[4]); }   /* (hello: byte 2 bit 0 = the
                                                           microphone, bit 1 = the camera, bit 2 = NFC; byte 3 = the backlight) */
    if (menu_on && (h[0] == 'V' || h[0] == 'A')) return;   /* (the menu is up: no picture, no sound) */
    if (h[0] == 'V' && n == 16) video(d + 16, len, h, now);
    else if (h[0] == 'A' && len > 8) audio(d + 8, len);
    else if (h[0] == 'R') motor(h[1] & 1, now);
    else if (h[0] == 'X') ir_request(d, len);
    else if (h[0] == 'K' && cam_on && now - cam_asked > 200) { wup_camera_encode_restart(); cam_asked = now; cam_len = 0; cam_restarts++; }
    else if (h[0] == 'Q') { end_session(); quiet_until = now + 1000; }
}
static void tick(u32 now) {                               /* every 1-2 ms */
    if (now - poll_ms > gap_max && poll_ms) gap_max = now - poll_ms;
    poll_ms = now;
    if (peer_on && now - last_ms > 1500) end_session();  /* the computer is gone */
    if (!peer_on) {
        if (now - beacon_ms >= 1000) {
            u8 b[4] = { 'B', 3 };
            struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(50001), .sin_addr.s_addr = 0xffffffffu };
            send_to(&to, b, 4); beacon_ms = now;
        }
        return;
    }
    if (sync && (int)(seen_f - next_f) >= 0 && as[0].t_head) {
        if (now - as[0].t_head > 45 && (as[0].known ? as[0].have != as[0].npk : seen_f != next_f)) { lost++; need_idr = 1; sync = 0; }   /* given up */
        else nack(now);
    }
    watchdog(now);
    if (motor_on && now - motor_ms > 100) motor(0, now);
    if (mic_on) mic_poll(now);
    if (cam_want && !cam_on && von) cam(1);               /* (asked for before the first frame: now) */
    if (cam_on) cam_poll();
    nfc_report(now);
    if (ir_have == 1) { ir_have = 2; ir_answer(); }        /* (2: answered; again if asked again) */
    if (now - stat_ms >= 5000) {                             /* every 5 s: what the stream did (tools/padlog.py) */
        static const char *const name[] = { "frames ", " keyframes ", " lost ", " resent ", " stalls ", " full ", " gap-ms ", " camera ", " camera-dropped ", " camera-busy ", " camera-restarts " };
        u32 v[] = { frames, keys, lost, resent, stalls, full, gap_max, cam_sent, cam_drop, cam_busy, cam_restarts };
        char l[300], *e = l;
        for (int i = 0; i < 11; i++) {
            for (const char *q = name[i]; *q; q++) *e++ = *q;
            char t[12]; int k = 0; u32 x = v[i];
            do t[k++] = (char)('0' + x % 10); while (x /= 10);
            while (k) *e++ = t[--k];
        }
        *e++ = '\n'; *e = 0; wup_log(l); stat_ms = now; gap_max = 0;
    }
    const volatile u8 *report = wup_input_report();
    u16 seq = (u16)(report[0] | report[1] << 8);
    if (seq != in_seq || now - in_ms > 50) {
        u8 m[8 + 128] = { 'I', (u8)(need_idr | waiting() << 1) };
        u32 since = wup_us_since_vblank();                   /* since the screen's last refresh (the computer times frames to it) */
        m[2] = (u8)since; m[3] = (u8)(since >> 8); m[4] = (u8)(light_off ? 0 : level_now());
        for (int i = 0; i < 128; i++) m[8 + i] = report[i];
        if (menu_on) {                                       /* (the menu has the buttons: the computer is told they are let go) */
            m[8 + 2] = m[8 + 3] = 0; m[8 + 0x50] &= 0x1f;
            for (int i = 0; i < 4; i++) { m[8 + 6 + 2 * i] = 0x00; m[8 + 7 + 2 * i] = 0x08; }   /* (the sticks at rest) */
            for (int i = 36; i < 76; i++) m[8 + i] = 0;      /* (no touch) */
        }
        send_peer(m, sizeof m); in_seq = seq; in_ms = now;
    }
}

/* ---- HOME during a stream: the picture fades out and a menu shows over black, the game going on on the computer:
   Resume (the picture fades back in, from a keyframe), Quit Game (when the program offers it: it ends the game, then the
   stream), Disconnect (the stream ends; the game goes on). While it shows the computer gets no picture or sound and
   reads the controls as let go. Touch, the D-pad and A; B and HOME: Resume. */
static int menu_sel, quitting;
static u32 quit_ms;
enum { M_RESUME, M_QUIT, M_LEAVE };
#define MB_W 380
#define MB_H 60
#define MB_GAP 16
static int menu_items(int *it) { int n = 0; it[n++] = M_RESUME; if (can_quit) it[n++] = M_QUIT; it[n++] = M_LEAVE; return n; }
static int item_y(int i, int n) { return (GFX_H - (n * MB_H + (n - 1) * MB_GAP)) / 2 + 34 + i * (MB_H + MB_GAP); }
static void menu_draw(void) {
    int it[3], n = menu_items(it);
    gfx_fill(0, 0, GFX_W, GFX_H, RGB(0, 0, 0));
    gfx_text_c(&font_title, GFX_W / 2, item_y(0, n) - 34, peer_name[0] ? peer_name : "Stream", RGB(255, 255, 255));
    for (int i = 0; i < n; i++) {
        int y = item_y(i, n), x = (GFX_W - MB_W) / 2, sel = i == menu_sel, quit = it[i] == M_QUIT;
        gfx_rrect(x, y, MB_W, MB_H, MB_H / 2, sel ? (quit ? RGB(0xe5, 0x48, 0x4d) : RGB(0x21, 0x96, 0xf3)) : RGB(0x3a, 0x3f, 0x46), 256);
        const char *t = it[i] == M_RESUME ? "Resume" : quit ? (quitting ? "Quitting..." : "Quit Game") : "Disconnect";
        gfx_text_c(&font_label, GFX_W / 2, y + (MB_H + font_label.ascent) / 2 - 3, t, !sel && quit ? RGB(0xe5, 0x48, 0x4d) : RGB(255, 255, 255));
    }
    gfx_present_all();
}
static void menu_open(void) {
    if (level) gfx_fade((int)level, 0);
    gfx_brightness(0); level = 0;
    if (shown) wup_video_close();
    von = sync = shown = 0; need_idr = 1;
    menu_on = 1; menu_sel = 0; quitting = 0;
    menu_draw(); gfx_fade(0, 256);
}
static void menu_resume(void) {                           /* the picture again: dark, then the decoder from a keyframe */
    gfx_fade(256, 0); gfx_brightness(0); black();
    menu_on = 0; need_idr = 1;
}
static int menu_step(unsigned pressed, u32 now) {         /* 1: leave the stream (Disconnect) */
    int it[3], n = menu_items(it);
    if (quitting) {                                       /* (asked: said again until the computer ends the stream) */
        if (now - quit_ms > 250) { u8 m[4] = { 'E', 1 }; send_peer(m, 4); quit_ms = now; }
        return 0;
    }
    int pick = -1;                                        /* (the buttons only) */
    if ((pressed & WUP_UP) && menu_sel > 0) { menu_sel--; menu_draw(); }
    if ((pressed & WUP_DOWN) && menu_sel < n - 1) { menu_sel++; menu_draw(); }
    if (pressed & WUP_A) pick = menu_sel;
    if (pressed & (WUP_B | WUP_HOME)) pick = 0;
    if (pick < 0) return 0;
    if (it[pick] == M_RESUME) { menu_resume(); return 0; }
    if (it[pick] == M_QUIT) { quitting = 1; quit_ms = now - 1000; menu_draw(); return 0; }
    return 1;
}

int main(void) {
    wup_screen_own();                                      /* (dark until the first picture: the fades are ours) */
    last_clk = CLOCK;
    for (int i = 0; i < NASM; i++) if (!(as[i].data = malloc(FRAME_MAX))) return 1;   /* (frames put together: 700 KB) */
    if (!(cam_f = malloc(CAMF)) || !(cam_new = malloc(CAMF))) return 1;
    net_ok = wup_net_init() == 0;
    if (net_ok) {
        sock = socket(AF_INET, SOCK_DGRAM, 0);
        int one = 1;
        setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
        struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons(50000), .sin_addr.s_addr = INADDR_ANY };
        if (sock < 0 || bind(sock, (struct sockaddr *)&me, sizeof me)) net_ok = 0;
    }
    wup_audio_open();
    black();
    idle_ms = clock_ms();
    unsigned held = wup_buttons();
    static u8 buf[1536] __attribute__((aligned(4)));
    for (;;) {
        wup_sleep(peer_on ? 1 : 16);                         /* (the network runs in its own threads) */
        u32 now = clock_ms();
        if (net_ok) {
            for (;;) {
                struct sockaddr_in from; socklen_t fl = sizeof from;
                int n = (int)recvfrom(sock, buf, sizeof buf, MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
                if (n <= 0) break;
                packet(buf, (u32)n, &from, clock_ms());
            }
            tick(clock_ms());
        }
        unsigned b = wup_buttons(), pressed = b & ~held; held = b;
        if (menu_on) {                                       /* (HOME's menu: Disconnect ends the stream; the game goes on) */
            if (menu_step(pressed, now)) { end_session(); over = 1; break; }
            continue;
        }
        if ((pressed & WUP_HOME) && !leave_ms) {             /* HOME: the menu over the stream; with no stream: the way out */
            if (peer_on && shown == 2) { menu_open(); continue; }
            if (!peer_on || !level) break;
            leave_ms = now ? now : 1;
        }
        if (leave_ms && (!level || now - leave_ms > 2 * GFX_FADE_MS)) break;
        if (!leave_ms && !peer_on && (over || !net_ok || (pressed & WUP_B) || now - idle_ms > 4000)) { WUP_HANDOFF->flags |= WUP_HO_STREAMER; break; }
                                                             /* (the computer is done, or never came: the menu's Streamer
                                                                screen; while a stream runs, the buttons are the computer's) */
    }
    if (peer_on) end_session();
    if (ir_thread >= 0) wup_thread_join(ir_thread, 300);      /* (a code still being learned: ends with the app) */
    if (nfc_thread >= 0) { nfc_quit = 1; wup_thread_join(nfc_thread, 3000); }
    const char *back = wup_arg();                         /* started by an app that carries it (Moonlight): that app again */
    if (back[0] == '/' && !wup_exec(back, "streamed")) WUP_HANDOFF->flags &= ~WUP_HO_STREAMER;
    return 0;
}
