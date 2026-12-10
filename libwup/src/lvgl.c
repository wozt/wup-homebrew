/* LVGL's display and input drivers for the GamePad (wup_lvgl.h) */
#include <stdlib.h>
#include <string.h>
#include "wup_lvgl.h"
#include "src/draw/lv_image_decoder_private.h"   /* (the decoded image: wup_icon_rounded_src) */
#include "src/display/lv_display_private.h"      /* (prev_scr: the screen left, drawn under one fading in) */

static uint32_t ms_, last_us, frac;
static uint32_t tick(void) { uint32_t c = wup_us(); frac += c - last_us; last_us = c; ms_ += frac / 997; frac %= 997; return ms_; }

/* LVGL draws each changed area complete in a buffer of its own, then it is copied to the screen: drawn straight
   into the screen ("direct" mode), the screen showed every step (the background, then the text on it) and flickered
   while a list scrolled. Flushing is the copy, then writing it out of the D-cache. */
static px_t *fb;
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    int w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
    const px_t *s = (const px_t *)px;
    for (int y = 0; y < h; y++) memcpy(fb + (a->y1 + y) * GFX_W + a->x1, s + y * w, (size_t)w * sizeof(px_t));
    if (lv_display_flush_is_last(d)) gfx_present(a->x1, a->y1, w, h);
    else {                                             /* (libwup fades the app in at its first present: only once the */
        void (*hook)(void) = gfx_present_hook;         /*  whole first frame is on the screen, not its first part) */
        gfx_present_hook = 0; gfx_present(a->x1, a->y1, w, h); gfx_present_hook = hook;
    }
    lv_display_flush_ready(d);
}
static void flush_direct(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    (void)px;
    gfx_present(a->x1, a->y1, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
    lv_display_flush_ready(d);
}
#define BUF_ROWS 80                                    /* a sixth of the screen (133 KB): a whole list row and more at once */
/* On the wup-homebrew kernel: LVGL draws straight into the screen not shown (both screens are its buffers: direct
   mode, double buffered), only what changed, and keeps the two alike itself (LVGL 9's sync areas); at the end of a
   frame the kernel shows it from the next refresh on. No half-drawn frame, no tearing, no copying. */
#include "wup_ram.h"
void gfx__show(px_t *buf, int y0, int y1);
static int hold;                                     /* wup_lvgl_hold: screen 1 is the stage (an app's image streaming in) */
static void flush_double(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    static int y0 = GFX_H, y1 = -1;                   /* the rows changed this frame */
    if (hold) { y0 = GFX_H; y1 = -1; lv_display_flush_ready(d); return; }   /* screen 1 is the stage: only screen 0 is drawn */
    if (a->y1 < y0) y0 = a->y1; if (a->y2 > y1) y1 = a->y2;
    if (lv_display_flush_is_last(d)) { gfx__show((px_t *)px, y0, y1); y0 = GFX_H; y1 = -1; }
    lv_display_flush_ready(d);
}
static int touch_on = 1;                               /* (wup_lvgl_touch_enable: off, the screen is not touched) */
void wup_lvgl_touch_enable(int on) { touch_on = on; }
static void touch_read(lv_indev_t *i, lv_indev_data_t *d) {
    static int x, y;
    (void)i;
    d->state = touch_on && wup_touch(&x, &y) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    d->point.x = x; d->point.y = y;
}
/* does the focused object want the four directions itself? */
static int wants_arrows(void) {
    lv_obj_t *o = lv_group_get_focused(lv_group_get_default());
    if (!o) return 0;
    return lv_obj_check_type(o, &lv_buttonmatrix_class) || lv_obj_check_type(o, &lv_keyboard_class) || lv_obj_check_type(o, &lv_roller_class)
        || (lv_obj_check_type(o, &lv_dropdown_class) && lv_dropdown_is_open(o)) || lv_group_get_editing(lv_group_get_default());
}
static void keys_read(lv_indev_t *i, lv_indev_data_t *d) {
    static const struct { unsigned b; uint32_t key, nav; } map[] = {
        { WUP_A, LV_KEY_ENTER, 0 }, { WUP_B, LV_KEY_ESC, 0 }, { WUP_UP, LV_KEY_UP, LV_KEY_PREV }, { WUP_DOWN, LV_KEY_DOWN, LV_KEY_NEXT },
        { WUP_LEFT, LV_KEY_LEFT, 0 }, { WUP_RIGHT, LV_KEY_RIGHT, 0 } };
    static uint32_t last = LV_KEY_ENTER;
    static int armed;                                  /* (not a button still held from before the app started) */
    unsigned b = wup_buttons();
    if (!armed) { if (b & (WUP_A | WUP_B)) b = 0; else armed = 1; }
    int sx = wup_stick(0, 0), sy = wup_stick(0, 1);    /* the left stick is the D-pad too, all four ways */
    if (sy > 600) b |= WUP_UP; else if (sy < -600) b |= WUP_DOWN;
    else if (sx > 600) b |= WUP_RIGHT; else if (sx < -600) b |= WUP_LEFT;
    (void)i;
    /* A is reported as a tap (pressed for one reading, then released, however long it is held): held, LVGL sends
       "pressing" events, and its button grids (the keyboard) take those as a finger sliding off the key and drop
       their selection, so the next direction starts from the first key again. */
    static unsigned a_was;
    unsigned a_now = b & WUP_A;
    if (a_now && a_was) b &= ~WUP_A;
    a_was = a_now;
    d->state = LV_INDEV_STATE_RELEASED;
    for (unsigned k = 0; k < sizeof map / sizeof *map; k++) if (b & map[k].b) {
        last = map[k].nav && !wants_arrows() ? map[k].nav : map[k].key;
        d->state = LV_INDEV_STATE_PRESSED;
        break;
    }
    d->key = last;
}

static lv_indev_t *touch_, *keys_;
static lv_display_t *disp;                           /* for wup_lvgl_hold: the buffers to give back */
static px_t *buf_a, *buf_b;
int wup_lvgl_hold(int on) {
    int was = hold; hold = on;
    if (disp) lv_display_set_buffers(disp, on ? (px_t *)WUP_FB0 : buf_a, on ? (px_t *)WUP_FB0 : buf_b,
                                     GFX_W * GFX_H * sizeof(px_t), LV_DISPLAY_RENDER_MODE_DIRECT);
    return was;
}
lv_display_t *wup_lvgl_init(void) {
    last_us = wup_us();
    lv_init();
    lv_tick_set_cb(tick);
    fb = wup_screen();
    lv_display_t *d = lv_display_create(GFX_W, GFX_H);
    (void)flush; (void)flush_direct; (void)fb;
    px_t *back = gfx_fb(), *front = back == (px_t *)WUP_FB0 ? (px_t *)WUP_FB1 : (px_t *)WUP_FB0;
    buf_a = back; buf_b = front;
    lv_display_set_flush_cb(d, flush_double);
    lv_display_set_buffers(d, back, front, GFX_W * GFX_H * sizeof(px_t), LV_DISPLAY_RENDER_MODE_DIRECT);
    disp = d;
    touch_ = lv_indev_create(); lv_indev_set_type(touch_, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(touch_, touch_read);
    lv_group_set_default(lv_group_create());
    keys_ = lv_indev_create(); lv_indev_set_type(keys_, LV_INDEV_TYPE_KEYPAD); lv_indev_set_read_cb(keys_, keys_read);
    lv_indev_set_group(keys_, lv_group_get_default());
    return d;
}
lv_indev_t *wup_lvgl_touch(void) { return touch_; }
lv_indev_t *wup_lvgl_keys(void) { return keys_; }
void wup_lvgl_run(int ms) {
    uint32_t t0 = tick();
    do { lv_timer_handler(); wup_sleep(2); } while ((int)(tick() - t0) < ms);
}

/* the rounded mask for icons (wup_round_icon): A8, WUP_ICON square, its corners smoothed over a pixel */
#include "wupfmt.h"
static uint8_t round_px[WUP_ICON * WUP_ICON];      /* the corners' alpha (0 outside, 255 inside, smoothed) */
static const uint8_t *round_alpha(void) {
    static int made;
    if (!made) {
        const float r = WUP_ICON_RADIUS, s = WUP_ICON;
        for (int y = 0; y < WUP_ICON; y++) for (int x = 0; x < WUP_ICON; x++) {
            float fx = x + 0.5f, fy = y + 0.5f;
            float cx = fx < r ? r : fx > s - r ? s - r : fx, cy = fy < r ? r : fy > s - r ? s - r : fy;
            float d = __builtin_sqrtf((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy));
            float a = r + 0.5f - d; a = a < 0 ? 0 : a > 1 ? 1 : a;
            round_px[y * WUP_ICON + x] = (uint8_t)(a * 255 + 0.5f);
        }
        made = 1;
    }
    return round_px;
}
/* an icon made once with the rounded corners in its own alpha (RGB565A8: the RGB565 pixels, then an alpha byte each).
   Drawn through a mask instead (wup_round_icon), LVGL drew every icon into a 32-bit layer on every frame, and a list
   of them scrolled slowly. -> an image source (malloc'd; wup_icon_free), or NULL */
static lv_image_dsc_t *icon_new(void) {
    lv_image_dsc_t *d = calloc(1, sizeof *d + WUP_ICON * WUP_ICON * 3);
    if (!d) return 0;
    d->header.magic = LV_IMAGE_HEADER_MAGIC; d->header.cf = LV_COLOR_FORMAT_RGB565A8;
    d->header.w = d->header.h = WUP_ICON; d->header.stride = WUP_ICON * 2;
    d->data = (const uint8_t *)(d + 1); d->data_size = WUP_ICON * WUP_ICON * 3;
    memcpy((uint8_t *)(d + 1) + WUP_ICON * WUP_ICON * 2, round_alpha(), WUP_ICON * WUP_ICON);
    return d;
}
const void *wup_icon_rounded(const uint16_t *rgb565) {
    lv_image_dsc_t *d = icon_new();
    if (d) memcpy((void *)d->data, rgb565, WUP_ICON * WUP_ICON * 2);
    return d;
}
const void *wup_icon_rounded_src(const void *src, uint32_t bg) {
    lv_image_decoder_dsc_t dec;
    if (lv_image_decoder_open(&dec, src, NULL) != LV_RESULT_OK) return 0;
    const lv_draw_buf_t *b = dec.decoded;
    lv_image_dsc_t *d = 0;
    if (b && b->data && (b->header.cf == LV_COLOR_FORMAT_ARGB8888 || b->header.cf == LV_COLOR_FORMAT_XRGB8888) && (d = icon_new())) {
        uint16_t *o = (uint16_t *)d->data;
        int w = b->header.w, h = b->header.h, ox = (w - WUP_ICON) / 2, oy = (h - WUP_ICON) / 2;   /* (centred, as before) */
        uint32_t br = bg >> 16 & 255, bgc = bg >> 8 & 255, bb = bg & 255;
        for (int y = 0; y < WUP_ICON; y++) for (int x = 0; x < WUP_ICON; x++) {
            int sx = x + ox, sy = y + oy;
            uint32_t r = br, g = bgc, bl = bb;
            if (sx >= 0 && sy >= 0 && sx < w && sy < h) {
                const uint8_t *p = b->data + sy * b->header.stride + sx * 4;    /* B G R A */
                uint32_t a = b->header.cf == LV_COLOR_FORMAT_ARGB8888 ? p[3] : 255;
                r = (p[2] * a + br * (255 - a)) / 255; g = (p[1] * a + bgc * (255 - a)) / 255; bl = (p[0] * a + bb * (255 - a)) / 255;
            }
            o[y * WUP_ICON + x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | bl >> 3);
        }
    }
    lv_image_decoder_close(&dec);
    return d;
}
void wup_icon_free(const void *icon) { free((void *)icon); }

void wup_round_icon(lv_obj_t *im) {                /* (apps' API: the mask; the menu uses wup_icon_rounded) */
    static lv_image_dsc_t mask;
    if (!mask.data) {
        mask.header.magic = LV_IMAGE_HEADER_MAGIC; mask.header.cf = LV_COLOR_FORMAT_A8;
        mask.header.w = mask.header.h = WUP_ICON; mask.header.stride = WUP_ICON;
        mask.data = round_alpha(); mask.data_size = WUP_ICON * WUP_ICON;
    }
    lv_obj_set_style_bitmap_mask_src(im, &mask, 0);
}

/* wup_lvgl_load: a screen in place of the one showing. Going on or back, its content (the part between the bars)
   fades in over the empty page while it slides in a little from the side it comes from; the bars are there at once.
   (Only the content is drawn again each frame: a crossfade of whole screens draws both, too slow for smooth steps.)
   Without a content part the whole screen fades in over the old one (drawn under it: LVGL's prev_scr). The new
   screen has the input at once; the old one is deleted after, never inside an event (a widget's may be running). */
static lv_obj_t *fading, *fading_old;
static void fade_step(void *o, int32_t v) {
    lv_obj_set_style_opa(o, (lv_opa_t)(v < 0 ? 0 : v > 255 ? 255 : v), 0);
}
static void slide_step(void *o, int32_t v) { lv_obj_set_style_translate_x(o, v, 0); }
static void fade_done(lv_anim_t *a) {
    (void)a;
    lv_display_t *d = lv_display_get_default();
    if (fading) { lv_obj_remove_local_style_prop(fading, LV_STYLE_OPA, 0); lv_obj_set_style_translate_x(fading, 0, 0); lv_obj_invalidate(fading); }
    if (fading_old) { if (d->prev_scr == fading_old) d->prev_scr = NULL; lv_obj_delete_async(fading_old); }
    fading = fading_old = NULL;
}
static void fade_finish(void) {                       /* a transition still running: finished at once */
    if (fading) { lv_anim_delete(fading, fade_step); lv_anim_delete(fading, slide_step); }
    if (fading || fading_old) fade_done(NULL);
}
void wup_lvgl_load(lv_obj_t *scr, lv_obj_t *slide, int dir) {
    lv_display_t *d = lv_display_get_default();
    fade_finish();
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);   /* (a screen never scrolls as a whole: content sliding in
                                                                 past its edge showed a scrollbar along the bottom) */
    lv_obj_t *old = lv_screen_active();
    lv_screen_load(scr);                               /* (at once, nothing deleted: the input is the new screen's) */
    if (!old || old == scr) return;
    if (!dir || slide) lv_obj_delete_async(old);
    if (!dir) return;
    lv_anim_t a; lv_anim_init(&a);
    if (slide) {
        fading = slide;
        int x = dir == 2 ? 0 : dir > 0 ? 40 : -40;    /* (2: in place, fading only) */
        lv_obj_set_style_opa(slide, LV_OPA_TRANSP, 0); lv_obj_set_style_translate_x(slide, x, 0);
        lv_anim_set_var(&a, slide); lv_anim_set_exec_cb(&a, slide_step); lv_anim_set_values(&a, x, 0);
        lv_anim_set_duration(&a, 240); lv_anim_set_path_cb(&a, lv_anim_path_ease_out); lv_anim_start(&a);
    } else {
        fading = scr; fading_old = old; d->prev_scr = old;
        lv_obj_set_style_opa(scr, LV_OPA_TRANSP, 0);
    }
    lv_anim_init(&a); lv_anim_set_var(&a, fading); lv_anim_set_exec_cb(&a, fade_step);
    lv_anim_set_values(&a, 0, 255); lv_anim_set_duration(&a, slide ? 220 : 200); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, fade_done); lv_anim_start(&a);
}

/* wup_lvgl_row: a list row (lv_list_add_button) selected or pressed: a rounded pill a little wider than the row (the
   theme's was square and reached the screen's edges), no separator line through it */
void wup_lvgl_row(lv_obj_t *b) {
    static const lv_style_selector_t on[] = { LV_STATE_FOCUS_KEY, LV_STATE_FOCUSED, LV_STATE_PRESSED };
    for (unsigned i = 0; i < sizeof on / sizeof on[0]; i++) {
        lv_obj_set_style_radius(b, 12, on[i]);
        lv_obj_set_style_transform_width(b, 8, on[i]);
        lv_obj_set_style_border_width(b, 0, on[i]);
    }
}
