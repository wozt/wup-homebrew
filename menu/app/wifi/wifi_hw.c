/* wifi_hw: the GamePad's Broadcom BCM4319 radio, through the kernel's driver (libwup include/wupk.h). Its start
 * (wifi_up) loads the radio's firmware from Nintendo's bank already patched (the WPA2 OUI, the key rotation), sets the
 * country, legacy rates and power saving off, and brings the interface up; it also wakes a radio Nintendo's standby
 * left asleep. The menu's scan is Broadcom's ioctls, through the kernel. */
#include "wifi_hw.h"
#include "wupk.h"
void (*wifi_wait)(int ms);
static void DLY(int ms) { if (wifi_wait) wifi_wait(ms); else WUPK->sleep(ms); }
static u8 iobuf[0x2000 + 64] __attribute__((aligned(32)));
static int ioctl_(u32 cmd, const void *data, u32 dlen, u32 n, int set) {
    if (n > 0x2000) return -100;
    __builtin_memset(iobuf, 0, n); if (data) __builtin_memcpy(iobuf, data, dlen < n ? dlen : n);
    return WUPK->wifi_ioctl(cmd, iobuf, n, set);
}
static int radio_ok;
int wifi_country(const char *cc) { return WUPK->version >= 9 ? WUPK->wifi_country(cc) : -1; }
int wifi_bringup(void) {
    if (radio_ok) return 0;
    int r = WUPK->wifi_up();
    if (!r) radio_ok = 1;
    return r;
}
/* Scanning. A network's entry in the results (bss_info and its IEs) is 100-500 bytes. 2.0 to 2.2.0 asked for 8 KB,
   which the kernel then refused (-100) before the radio saw it, so the list was always empty (#30, #20); 2.2.1 asked
   for 1536 bytes, about four networks, and a channel with more than that came back empty (#30 again). Since 2.3.2
   the kernel takes answers of up to 8 KB (kernel/src/wifi.c), about 25 networks. When they still do not fit
   (BCME_BUFTOOSHORT, -14: a very busy place) the scan again a few channels at a time, a group that still does not fit
   one channel at a time, and everything merged. */
#define RES_MAX 8192
#define E_BUFTOOSHORT (-14)
#define E_NOTREADY (-25)
static void scan_params(u8 *p, const u16 *chans, int nch) {     /* wl_scan_params: any SSID, any BSSID, the firmware's
                                                                   timings, then the channels (none: all) */
    __builtin_memset(p, 0, 68 + 2 * 8);
    for (int i = 0; i < 6; i++) p[36 + i] = 0xff;
    p[42] = 2;
    for (int i = 0; i < 4; i++) *(int *)(p + 44 + 4 * i) = -1;
    *(u32 *)(p + 64) = (u32)nch;
    for (int i = 0; i < nch; i++) __builtin_memcpy(p + 68 + 2 * i, &chans[i], 2);
}
/* Why the radio can't join a network, from its beacon's elements (WIFI_*: wifi_hw.h). The radio's firmware (4.219.233)
   joins open networks and WPA2-PSK with AES; it has no SAE (WPA3) or management frame protection, no 802.1X, no WEP or
   TKIP-only WPA, and it is run as 802.11a (kernel/src/wifi.c, nmode 0). */
static int is_oui(const u8 *p, u8 t) { return p[0] == 0x00 && p[1] == 0x0f && p[2] == 0xac && p[3] == t; }
static int cant_join(const u8 *ie, u32 len, int privacy, int *sec) {
    int rsn = 0, wpa = 0;
    *sec = privacy ? WIFI_SEC_WPA2 : WIFI_SEC_OPEN;
    for (u32 o = 0; o + 2 <= len && o + 2 + ie[o + 1] <= len; o += 2 + ie[o + 1]) {
        const u8 *e = ie + o + 2; u32 l = ie[o + 1];
        if (ie[o] == 1 || ie[o] == 50)                                     /* rates: a BSS membership selector (basic bit +
                                                                              127 HT, 126 VHT, 122 HE): only those join */
            for (u32 i = 0; i < l; i++) if (e[i] == 0xff || e[i] == 0xfe || e[i] == 0xfa) return WIFI_NO_LEGACY;
        if (ie[o] == 221 && l >= 4 && e[0] == 0x00 && e[1] == 0x50 && e[2] == 0xf2 && e[3] == 1) wpa = 1;   /* old WPA */
        if (ie[o] != 48) continue;
        rsn = 1;
        u32 p = 2 + 4;                                                     /* version, group cipher */
        if (p + 2 > l) continue;
        u32 np = e[p] | e[p + 1] << 8; p += 2 + 4 * np;                    /* pairwise ciphers */
        if (p + 2 > l) continue;
        u32 na = e[p] | e[p + 1] << 8; p += 2;
        int psk = 0, eap = 0;
        for (u32 i = 0; i < na && p + 4 <= l; i++, p += 4) {
            if (is_oui(e + p, 2)) psk = 1;
            if (is_oui(e + p, 8)) *sec = WIFI_SEC_WPA2_WPA3;               /* (SAE beside PSK: WPA2/WPA3) */
            if (is_oui(e + p, 1) || is_oui(e + p, 5) || is_oui(e + p, 3)) eap = 1;   /* 802.1X (and its SHA-256, FT) */
        }
        int mfpr = p + 2 <= l && (e[p] & 0x40);
        if (!psk) return eap ? WIFI_NO_ENTERPRISE : WIFI_NO_WPA3;
        if (mfpr) return WIFI_NO_WPA3;
    }
    if (!rsn && wpa) return WIFI_NO_WPA1;
    if (!rsn && privacy) return WIFI_NO_WEP;
    return WIFI_OK;
}
static void merge(const u8 *res, wifi_net *out, int *n, int max) {
    u32 buflen = *(const u32 *)res, count = *(const u32 *)(res + 8), off = 12;
    if (buflen > RES_MAX) buflen = RES_MAX;
    for (u32 i = 0; i < count && off + 80 <= buflen; i++) {
        const u8 *b = res + off; u32 blen = *(const u32 *)(b + 4);
        if (blen < 80 || off + blen > buflen) break;
        u32 sl = b[18] > 32 ? 32 : b[18];
        int ch = *(const u16 *)(b + 72) & 0xff, rssi = *(const int16_t *)(b + 78), sec = (*(const u16 *)(b + 16) & 0x10) != 0;
        if (sl && ch >= 36) {
            int j;
            for (j = 0; j < *n; j++) if (out[j].ssid_len == sl && !__builtin_memcmp(out[j].ssid, b + 19, sl)) break;
            if (j == *n && *n < max) { (*n)++; out[j].rssi = -200; }
            if (j < *n && rssi > out[j].rssi) {
                __builtin_memcpy(out[j].ssid, b + 19, sl); out[j].ssid[sl] = 0; out[j].ssid_len = (u8)sl;
                __builtin_memcpy(out[j].bssid, b + 8, 6); out[j].channel = ch; out[j].rssi = rssi; out[j].secured = sec;
                u32 io = *(const u16 *)(b + 116), il = *(const u32 *)(b + 120);   /* (wl_bss_info 108, this firmware: its IEs at 124) */
                out[j].sec = sec ? WIFI_SEC_WPA2 : WIFI_SEC_OPEN;
                out[j].cant = io >= 100 && io + il <= blen ? cant_join(b + io, il, sec, &out[j].sec) : 0;
            }
        }
        off += blen;
    }
}
/* one scan: the channels (chanspecs; none: all), at least min_ms, then the results while the radio says not ready.
   -> 0 (merged), E_BUFTOOSHORT, or another error */
static int scan_once(const u16 *chans, int nch, int min_ms, wifi_net *out, int *n, int max) {
    u8 p[68 + 2 * 8] __attribute__((aligned(4)));
    scan_params(p, chans, nch);
    int r = ioctl_(50 /* WLC_SCAN */, p, 68 + 2 * (u32)nch, 68 + 2 * (u32)(nch ? nch : 0), 1);
    if (r) return r;
    for (int t = 0; t < min_ms; t += 100) DLY(100);
    for (int t = 0; ; t += 200) {
        u32 hdr[3] = { RES_MAX, 0, 0 };
        r = ioctl_(51 /* WLC_SCAN_RESULTS */, hdr, 12, RES_MAX, 0);
        if (r != E_NOTREADY || t >= 10000) break;
        DLY(200);
    }
    if (r) return r;
    merge(iobuf, out, n, max);
    return 0;
}
static u16 chanspec(int ch) { return (u16)(0x1b00 | ch); }       /* 5 GHz, 20 MHz, no sideband (wlioctl.h) */
int wifi_scan(wifi_net *out, int max) {
    int n = 0;
    int r = scan_once(0, 0, 7000, out, &n, max);                  /* (every channel: ~7 s) */
    if (r && r != E_BUFTOOSHORT) return r < 0 ? r : -r;
    if (r == E_BUFTOOSHORT) {                                     /* too many to fit: the radio's channels, a few at a time */
    u32 vc[1 + 64] = { 64 };
    int nv = 0; static u16 ch[64];
    if (!ioctl_(217 /* WLC_GET_VALID_CHANNELS */, vc, sizeof vc, sizeof vc, 0)) {
        u32 c = *(u32 *)iobuf; if (c > 64) c = 64;
        for (u32 i = 0; i < c; i++) { u32 v = *(u32 *)(iobuf + 4 + 4 * i); if (v >= 36 && v <= 165) ch[nv++] = (u16)v; }
    }
    if (!nv) {                                                    /* (not known: US's, the country the kernel sets) */
        static const u8 us[] = { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165 };
        for (unsigned i = 0; i < sizeof us; i++) ch[nv++] = us[i];
    }
    for (int g = 0; g < nv; g += 4) {
        u16 cs[4]; int k = 0;
        for (; k < 4 && g + k < nv; k++) cs[k] = chanspec(ch[g + k]);
        r = scan_once(cs, k, 120 * k + 200, out, &n, max);
        if (r == E_BUFTOOSHORT)                                   /* (still too many: one channel at a time) */
            for (int i = 0; i < k; i++) scan_once(&cs[i], 1, 320, out, &n, max);
    }
    }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && out[j].rssi > out[j - 1].rssi; j--) { wifi_net t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n;
}
int wifi_join(const wifi_net *net, const u8 *pmk) { return WUPK->wifi_join(net->ssid, pmk); }
int wifi_associated(const wifi_net *net) { (void)net; return WUPK->wifi_state() == 2; }   /* (2: joined, the key in place) */
int wifi_leave(void) { WUPK->wifi_leave(); return 0; }
int wifi_rssi(void) { int v = 0; ioctl_(127 /* WLC_GET_RSSI */, 0, 0, 4, 0); v = *(int *)iobuf; return v; }
int wifi_mac(u8 *mac) { __builtin_memcpy(mac, WUPK->mac, 6); return 0; }
