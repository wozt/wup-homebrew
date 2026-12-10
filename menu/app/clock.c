/* clock: the date and time from the network (lwIP's SNTP client, pool.ntp.org, once Wi-Fi is joined and then every
 * hour), the time zone (set by hand, or automatically: looked up from the network's address), the 12/24-hour and
 * AM/PM choices (kept in /config/clock), and the time as the status bar shows it. The pad keeps no time while it is
 * off: until the network has answered there is no time to show. Time zones are POSIX TZ rules, so the C library
 * handles summer time itself. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "menu.h"
#include "fs.h"
#include "wup_https.h"

const clock_zone_t clock_zones[] = {
    { "UTC", "UTC", "UTC0" },
    { "Pacific/Honolulu", "Honolulu", "HST10" },
    { "America/Anchorage", "Anchorage", "AKST9AKDT,M3.2.0,M11.1.0" },
    { "America/Los_Angeles", "Los Angeles, Vancouver", "PST8PDT,M3.2.0,M11.1.0" },
    { "America/Phoenix", "Phoenix", "MST7" },
    { "America/Denver", "Denver, Calgary", "MST7MDT,M3.2.0,M11.1.0" },
    { "America/Chicago", "Chicago, Dallas", "CST6CDT,M3.2.0,M11.1.0" },
    { "America/Mexico_City", "Mexico City", "CST6" },
    { "America/New_York", "New York, Toronto", "EST5EDT,M3.2.0,M11.1.0" },
    { "America/Bogota", "Bogotá, Lima", "<-05>5" },
    { "America/Halifax", "Halifax", "AST4ADT,M3.2.0,M11.1.0" },
    { "America/St_Johns", "St. John's", "NST3:30NDT,M3.2.0,M11.1.0" },
    { "America/Sao_Paulo", "São Paulo, Buenos Aires", "<-03>3" },
    { "Europe/London", "London, Dublin, Lisbon", "GMT0BST,M3.5.0/1,M10.5.0" },
    { "Europe/Berlin", "Berlin, Paris, Rome, Madrid", "CET-1CEST,M3.5.0,M10.5.0/3" },
    { "Africa/Lagos", "Lagos", "WAT-1" },
    { "Europe/Athens", "Athens, Helsinki, Kyiv", "EET-2EEST,M3.5.0/3,M10.5.0/4" },
    { "Africa/Johannesburg", "Johannesburg", "SAST-2" },
    { "Europe/Moscow", "Moscow, Istanbul, Nairobi", "MSK-3" },
    { "Asia/Dubai", "Dubai", "<+04>-4" },
    { "Asia/Kolkata", "Mumbai, Delhi", "IST-5:30" },
    { "Asia/Bangkok", "Bangkok, Jakarta", "<+07>-7" },
    { "Asia/Shanghai", "Beijing, Singapore, Perth", "CST-8" },
    { "Asia/Tokyo", "Tokyo, Seoul", "JST-9" },
    { "Australia/Adelaide", "Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3" },
    { "Australia/Brisbane", "Brisbane", "AEST-10" },
    { "Australia/Sydney", "Sydney, Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3" },
    { "Pacific/Auckland", "Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3" },
};
const int clock_nzones = (int)(sizeof clock_zones / sizeof clock_zones[0]);

#define CLK1 0x314b4c43u                               /* "CLK1" */
/* (48 bytes, as before: zone was 40, its last 4 bytes always 0 (IANA names are at most 32), now checked) */
static struct { uint32_t magic; char zone[36]; uint32_t checked; uint8_t h24, ampm_off, tz_mode, spare; } cfg;
_Static_assert(sizeof cfg == 48, "/config/clock keeps its size: older menus' files load");
enum { TZ_UNSET, TZ_AUTO, TZ_MANUAL };                 /* tz_mode. Unset (before 2.4): automatic, unless a zone was chosen */
static int zone_i, sntp_on, tries;                    /* tries: lookups of the time zone that failed (clock_step) */

static void apply(void) {                              /* cfg.zone -> the C library's rule; zone_i: its place in the list */
    const char *tz = tzdb_rule(cfg.zone);
    zone_i = -1;
    for (int i = 0; i < clock_nzones; i++) if (!strcmp(cfg.zone, clock_zones[i].id)) { zone_i = i; tz = clock_zones[i].tz; }
    if (!tz) { strcpy(cfg.zone, "UTC"); zone_i = 0; tz = clock_zones[0].tz; }
    wup_time_zone(tz);
}
void clock_load(void) {
    if (fs_read("/config/clock", 0, &cfg, sizeof cfg) != (int)sizeof cfg || cfg.magic != CLK1) { memset(&cfg, 0, sizeof cfg); strcpy(cfg.zone, "UTC"); }
    cfg.zone[sizeof cfg.zone - 1] = 0;
    if (cfg.tz_mode == TZ_UNSET) cfg.tz_mode = strcmp(cfg.zone, "UTC") ? TZ_MANUAL : TZ_AUTO;
    apply();
#ifdef MENU_PREVIEW                                    /* (pictures from the emulator, which has no network) */
    if (!wup_time_known()) wup_time_set(1794994860, 0);        /* Wed Nov 18 2026, 9:41 */
#endif
}
static void save(void) { if (!fs_ok()) return; cfg.magic = CLK1; lfs_mkdir(&fs_lfs, "/config"); fs_write("/config/clock", &cfg, sizeof cfg); }
int clock_zone(void) { return zone_i; }
const char *clock_zone_name(void) {                    /* the list's name for it, or its city: "America/Port_of_Spain" ->
                                                          "Port of Spain" */
    static char n[40];
    if (zone_i >= 0) return clock_zones[zone_i].name;
    const char *c = strrchr(cfg.zone, '/');
    snprintf(n, sizeof n, "%s", c ? c + 1 : cfg.zone);
    for (char *p = n; *p; p++) if (*p == '_') *p = ' ';
    return n;
}
void clock_set_zone(int i) {                           /* (chosen by hand: Set Automatically goes off) */
    if (i < 0 || i >= clock_nzones) return;
    memset(cfg.zone, 0, sizeof cfg.zone); strncpy(cfg.zone, clock_zones[i].id, sizeof cfg.zone - 1);
    cfg.tz_mode = TZ_MANUAL; apply(); save();
}
int clock_auto(void) { return cfg.tz_mode == TZ_AUTO; }
void clock_set_auto(int on) { cfg.tz_mode = on ? TZ_AUTO : TZ_MANUAL; cfg.checked = 0; tries = 0; save(); }   /* (on: looked up again) */
int clock_24h(void) { return cfg.h24; }
void clock_set_24h(int on) { cfg.h24 = (uint8_t)!!on; save(); }
int clock_ampm(void) { return !cfg.ampm_off; }
void clock_set_ampm(int on) { cfg.ampm_off = (uint8_t)!on; save(); }

/* SNTP: started the first time there is an address (libwup: wup_net_time; lwIP asks again every hour by itself) */
static uint32_t mono_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
void clock_network(int online) {
    static uint32_t since; static int http_tried;
    if (!online) return;
    if (!sntp_on) { wup_net_time(); sntp_on = 1; since = mono_ms(); return; }
    /* SNTP silent for 10 s (some networks block NTP, #29): the date from an HTTP Date header instead, once */
    if (!http_tried && !wup_time_known() && mono_ms() - since > 10000) { http_tried = 1; wup_https_time(); }
}

/* the automatic time zone: the zone of the network's public address, from ipapi.co (plain text: "America/Chicago"), or
   ipwho.is if that fails (JSON). Once the time is known (the certificates need it), then again after 6 hours; a failed
   try again a minute later, three times a start. Blocking, a second or two: only from the menu's own loop (clock_step),
   never inside another request (the App Store's waits run menu_poll: one request at a time). The screen keeps moving
   meanwhile; the buttons wait. */
typedef struct { char *b; int n, max; } body_t;
static int collect(void *arg, const uint8_t *d, size_t n, long long total) {
    body_t *b = arg; (void)total;
    for (size_t i = 0; i < n; i++) { if (b->n >= b->max - 1) return 1; b->b[b->n++] = (char)d[i]; }
    b->b[b->n] = 0;
    return 0;
}
static void lookup_idle(void) { lv_timer_handler(); }
static int lookup(const char *url, char *out, int max) {
    body_t b = { out, 0, max }; out[0] = 0;
    wup_https_opts o = { 0 }; o.timeout_ms = 6000; o.idle = lookup_idle;
    return wup_https_get(url, &o, collect, &b) == 200 ? b.n : -1;
}
static int found(const char *id) {                     /* a zone we know: taken (and saved if it changed) */
    char z[sizeof cfg.zone];
    int n = 0; while (id[n] && id[n] != '"' && id[n] != '\r' && id[n] != '\n' && n < (int)sizeof z - 1) { z[n] = id[n]; n++; }
    z[n] = 0;
    if (!n || !tzdb_rule(z)) return 0;
    if (strcmp(z, cfg.zone)) { memset(cfg.zone, 0, sizeof cfg.zone); strcpy(cfg.zone, z); apply(); }
    return 1;
}
void clock_step(int online) {
    static uint32_t after;
    if (cfg.tz_mode != TZ_AUTO || !online || !wup_time_known() || tries >= 3 || (int32_t)(mono_ms() - after) < 0) return;
    time_t now = time(NULL);
    if (cfg.checked && now >= (time_t)cfg.checked && now - (time_t)cfg.checked < 6 * 3600) return;
    lv_indev_t *keys = wup_lvgl_keys(), *touch = wup_lvgl_touch();
    if (keys) lv_indev_enable(keys, false); if (touch) lv_indev_enable(touch, false);
    char r[512]; int ok = 0;
    if (lookup("https://ipapi.co/timezone/", r, sizeof r) > 0) ok = found(r);
    if (!ok && lookup("https://ipwho.is/?fields=timezone", r, sizeof r) > 0) {
        const char *p = strstr(r, "\"id\"");                     /* {"timezone":{"id":"America/Chicago",...}} */
        if (p && (p = strchr(p + 4, '"'))) ok = found(p + 1);
    }
    if (keys) lv_indev_enable(keys, true); if (touch) lv_indev_enable(touch, true);
    printf("[clock] time zone %s: %s\n", ok ? "found" : "not found", cfg.zone);
    if (ok) { cfg.checked = (uint32_t)time(NULL); save(); tries = 0; }
    else { tries++; after = mono_ms() + 60000; }
}

/* "9:41 PM" (12-hour; "9:41" with AM/PM off) or "21:41"; long: "Tue, Nov 18, 9:41 PM" or "Tue, Nov 18, 21:41";
   "" while the time is not known */
int clock_text(char *out, int n, int long_form) {
    static const char *const day[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const mon[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    if (!wup_time_known()) { if (n) out[0] = 0; return 0; }
    time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
    int h = tm.tm_hour;
    if (!cfg.h24) { h %= 12; if (!h) h = 12; }
    char hm[12]; snprintf(hm, sizeof hm, cfg.h24 ? "%02d:%02d" : "%d:%02d", h, tm.tm_min);
    if (!long_form) return snprintf(out, (size_t)n, "%s%s", hm, cfg.h24 || cfg.ampm_off ? "" : tm.tm_hour < 12 ? " AM" : " PM");
    return snprintf(out, (size_t)n, "%s, %s %d, %s%s", day[tm.tm_wday], mon[tm.tm_mon], tm.tm_mday, hm, cfg.h24 ? "" : tm.tm_hour < 12 ? " AM" : " PM");
}
