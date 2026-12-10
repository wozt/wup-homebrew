/* LVGL on the GamePad (app.cfg: lvgl = yes). The standard GUI library, with the pad's screen, touch screen and
 * buttons wired in: after wup_lvgl_init(), everything in <lvgl.h> works as in its documentation (docs.lvgl.io).
 *
 *     wup_lvgl_init();
 *     lv_obj_t *b = lv_button_create(lv_screen_active());  ...
 *     for (;;) wup_lvgl_run(5);
 *
 * Screen: 854x480, RGB565, drawn straight into the framebuffer. Touch: a pointer. Buttons: a keypad in the default
 * group (lv_group_get_default()): up/down move the focus (inside a keyboard, list of choices or text box all four
 * directions go to it), A = LV_KEY_ENTER, B = LV_KEY_ESC. The other buttons: wup_buttons().
 * Fonts: inter_16, inter_20 (default), inter_24, inter_32, with LV_SYMBOL_* icons (and inter_hud: button letters). Files: "A:/apps/x/icon.png". */
#pragma once
#include <lvgl.h>
#include "wup.h"

/* Font Awesome symbols in the fonts beside LVGL's own LV_SYMBOL_* */
#define WUP_SYMBOL_SUN       "\xEF\x86\x85"     /* f185 a sun */
#define WUP_SYMBOL_CLOCK     "\xEF\x80\x97"     /* f017 a clock */
#define WUP_SYMBOL_TERMINAL  "\xEF\x84\xA0"     /* f120 a terminal prompt */
#define WUP_SYMBOL_CHIP      "\xEF\x8B\x9B"     /* f2db a microchip */
#define WUP_SYMBOL_DRIVE     "\xEF\x82\xA0"     /* f0a0 a drive */
#define WUP_SYMBOL_GLOBE     "\xEF\x82\xAC"     /* f0ac a globe (a web address) */

lv_display_t *wup_lvgl_init(void);
/* an app's icon (an image, WUP_ICON square) with the menu's rounded corners (WUP_ICON_RADIUS): drawn through a rounded,
   smoothed mask, so the corners show whatever is behind it (a white row, the blue selected one). LVGL's own image
   radius is drawn by GPUs only; this works in software */
void wup_round_icon(lv_obj_t *image);
/* the same corners made once, in the icon's own alpha: an image source to give lv_image_set_src (free with
   wup_icon_free). Much faster to draw, a list of them scrolls smoothly. From WUP_ICON x WUP_ICON RGB565 pixels, or from
   any image LVGL can open ("A:/path/icon.png"), centred and laid over the colour bg (0xRRGGBB) */
const void *wup_icon_rounded(const uint16_t *rgb565);
const void *wup_icon_rounded_src(const void *src, uint32_t bg);
void wup_icon_free(const void *icon);
void wup_lvgl_run(int ms);                 /* draw and handle input for about ms milliseconds (the system runs too) */
int wup_lvgl_hold(int on);                 /* 1: stop writing screen 1 (it is the staged-app image being filled); 0: resume */
lv_indev_t *wup_lvgl_touch(void);
lv_indev_t *wup_lvgl_keys(void);
void wup_lvgl_touch_enable(int on);        /* the touch screen for LVGL (on at the start; the kit turns it off: buttons) */
/* a screen in place of the one showing (which is deleted). dir 0: at once (the same screen built again); 1: going on,
   -1: going back: slide (its content: the part between its bars) fades in and slides in from that side (NULL: the
   whole screen fades in over the old one); 2: slide fades in where it is */
void wup_lvgl_load(lv_obj_t *scr, lv_obj_t *slide, int dir);
/* a list row (lv_list_add_button): selected or pressed, a rounded pill a little wider than the row */
void wup_lvgl_row(lv_obj_t *b);

/* An alert, where one is needed: something failed that the user must know about, or a step that destroys wants a yes.
   The screen dims a little and a card fades in over it: a title, a quieter line (or NULL), and "OK", or two choices
   (cancel != NULL). chosen() is called when the action is taken (A on it, or a tap); B, or Cancel, just closes. destroys: the
   action shows red and Cancel is the first choice. Call wup_alert_step() in the loop with the buttons newly pressed:
   while it returns 1 an alert is up and has them (handle nothing else). Not for progress or states: those are screens. */
void wup_alert(const char *title, const char *message, const char *ok, const char *cancel, void (*chosen)(void), int destroys);
int wup_alert_step(unsigned pressed);
int wup_alert_shown(void);
void wup_alert_close(void);                /* closes it, as B does (what it waited for has come) */
/* A notice: good news (good = 1: a checkmark, e.g. Connected to "Home") or a small "could not" (0: a warning sign):
   a dark pill above the button hints, there for a moment and gone by itself. Nothing to press; nothing stops. */
void wup_notice(const char *text, int good);
void wup_notice_icon(const char *icon, const char *text);   /* the same with an icon of its own (an LV_SYMBOL_*), longer: news */
extern void (*wup_alert_sound)(int notice);        /* called when one appears (0 an alert, 1 a notice): the caller's sound */
