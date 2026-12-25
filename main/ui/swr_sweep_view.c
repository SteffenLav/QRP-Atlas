// SWR graph window (F47). Draws swr_sweep.c's points; it sends no CAT itself.

#include "swr_sweep_view.h"

#include <stdio.h>

#include "lvgl.h"

#include "cat/cat.h"
#include "swr_sweep.h"
#include "ui.h"
#include "ui_theme.h"

#define SCR_W   1280
#define SCR_H   720
#define PLOT_X  90
#define PLOT_Y  110
#define PLOT_W  1150
#define PLOT_H  440
#define SWR_TOP 3.0f
#define NYLAB   5
#define NXLAB   5

static lv_obj_t *s_root, *s_title, *s_summary, *s_plot, *s_dial_lbl, *s_point_lbl;
static lv_obj_t *s_xlab[NXLAB];
static lv_obj_t *s_band_btn, *s_band_lbl, *s_step_lbl, *s_go_btn, *s_go_lbl;

static int       s_band = -1;
static uint32_t  s_lo, s_hi, s_step;
static const char *s_name = "";
static swr_sweep_t s_s;              /* last snapshot drawn */
static int       s_sel = -1;         /* tapped point */
static uint32_t  s_seen_seq;

/* The snapshot belongs to the band on screen? */
static bool has_data(void)
{
    return s_s.n > 0 && s_s.lo_hz > s_lo && s_s.hi_hz < s_hi;
}

static int x_of(uint32_t f)
{
    if (s_hi <= s_lo) return 0;
    return (int)((uint64_t)(f - s_lo) * (PLOT_W - 1) / (s_hi - s_lo));
}

static int y_of(float swr)
{
    if (swr > SWR_TOP) swr = SWR_TOP;
    if (swr < 1.0f) swr = 1.0f;
    return (int)((SWR_TOP - swr) / (SWR_TOP - 1.0f) * (PLOT_H - 1));
}

static void draw_line(lv_layer_t *layer, const lv_area_t *a, int x1, int y1,
                      int x2, int y2, uint32_t color, int width, bool dashed)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.width = width;
    if (dashed) { d.dash_width = 10; d.dash_gap = 8; }
    d.p1.x = a->x1 + x1; d.p1.y = a->y1 + y1;
    d.p2.x = a->x1 + x2; d.p2.y = a->y1 + y2;
    lv_draw_line(layer, &d);
}

static void draw_dot(lv_layer_t *layer, const lv_area_t *a, int x, int y, int r,
                     uint32_t color, bool ring)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(color);
    if (ring) {
        d.bg_opa = LV_OPA_TRANSP;
        d.border_color = lv_color_hex(color);
        d.border_width = 3;
    }
    lv_area_t box = { a->x1 + x - r, a->y1 + y - r, a->x1 + x + r, a->y1 + y + r };
    lv_draw_rect(layer, &d, &box);
}

static void plot_draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s_plot, &a);

    for (int i = 0; i < NYLAB; i++) {
        const float v = 1.0f + 0.5f * i;
        const bool two = (i == 2);
        draw_line(layer, &a, 0, y_of(v), PLOT_W - 1, y_of(v),
                  two ? UI_COLOR_BT_RESTART : UI_COLOR_BORDER, two ? 2 : 1, two);
    }
    for (int i = 0; i < NXLAB; i++) {
        const int x = i * (PLOT_W - 1) / (NXLAB - 1);
        draw_line(layer, &a, x, 0, x, PLOT_H - 1, UI_COLOR_BORDER, 1, false);
    }

    const uint32_t dial = cat_get_frequency();
    if (!s_s.keyed && dial >= s_lo && dial <= s_hi)
        draw_line(layer, &a, x_of(dial), 0, x_of(dial), PLOT_H - 1,
                  UI_COLOR_ACCENT_GOLD, 2, true);

    if (!has_data()) return;
    int px = 0, py = 0;
    bool have_prev = false;
    for (int i = 0; i < s_s.done; i++) {
        if (!s_s.swr_x100[i]) { have_prev = false; continue; }  /* gap, not a guess */
        const int x = x_of(swr_sweep_freq_at(&s_s, i));
        const int y = y_of(s_s.swr_x100[i] / 100.0f);
        if (have_prev) draw_line(layer, &a, px, py, x, y, UI_COLOR_POINTER_HOT, 4, false);
        draw_dot(layer, &a, x, y, 5, UI_COLOR_POINTER_HOT, false);
        px = x; py = y; have_prev = true;
    }
    if (s_sel >= 0 && s_sel < s_s.done && s_s.swr_x100[s_sel])
        draw_dot(layer, &a, x_of(swr_sweep_freq_at(&s_s, s_sel)),
                 y_of(s_s.swr_x100[s_sel] / 100.0f), 14, UI_COLOR_TEXT, true);
}

static int best_point(void)
{
    int best = -1;
    for (int i = 0; has_data() && i < s_s.done; i++)
        if (s_s.swr_x100[i] && (best < 0 || s_s.swr_x100[i] < s_s.swr_x100[best]))
            best = i;
    return best;
}

static void fmt_mhz(char *out, size_t n, uint32_t hz)
{
    snprintf(out, n, "%lu.%03lu", (unsigned long)(hz / 1000000u),
             (unsigned long)((hz % 1000000u) / 1000u));
}

static void refresh(void)
{
    char buf[160], f1[16], f2[16];

    snprintf(buf, sizeof buf, "SWR sweep - %s", s_name);
    lv_label_set_text(s_title, buf);

    const int best = best_point();
    if (s_s.state == SWR_SWEEP_FAILED && s_s.msg[0]) {
        snprintf(buf, sizeof buf, "%s", s_s.msg);
    } else if (s_s.state == SWR_SWEEP_RUNNING) {
        snprintf(buf, sizeof buf, "%s  %d of %d", s_s.keyed ? "Transmitting" : "Sweeping",
                 s_s.done, s_s.n);
    } else if (best >= 0) {
        fmt_mhz(f1, sizeof f1, swr_sweep_freq_at(&s_s, best));
        /* The run of points under 2.0 around the best one. */
        int a = best, b = best;
        if (s_s.swr_x100[best] < 200) {
            while (a > 0 && s_s.swr_x100[a - 1] && s_s.swr_x100[a - 1] < 200) a--;
            while (b < s_s.done - 1 && s_s.swr_x100[b + 1] && s_s.swr_x100[b + 1] < 200) b++;
        }
        const int len = snprintf(buf, sizeof buf, "Best %.2f at %s",
                                 s_s.swr_x100[best] / 100.0, f1);
        if (b > a) {
            fmt_mhz(f1, sizeof f1, swr_sweep_freq_at(&s_s, a));
            fmt_mhz(f2, sizeof f2, swr_sweep_freq_at(&s_s, b));
            snprintf(buf + len, sizeof buf - len, " - under 2.0 from %s to %s", f1, f2);
        }
    } else {
        snprintf(buf, sizeof buf, "Press Start sweep");
    }
    lv_label_set_text(s_summary, buf);

    for (int i = 0; i < NXLAB; i++) {
        fmt_mhz(f1, sizeof f1, s_lo + (s_hi - s_lo) / (NXLAB - 1) * i);
        lv_label_set_text(s_xlab[i], f1);
    }

    const uint32_t dial = cat_get_frequency();
    if (!s_s.keyed && dial >= s_lo && dial <= s_hi && s_s.state != SWR_SWEEP_RUNNING) {
        fmt_mhz(f1, sizeof f1, dial);
        snprintf(buf, sizeof buf, "dial %s", f1);
        lv_label_set_text(s_dial_lbl, buf);
        int x = x_of(dial) + 8;
        if (x > PLOT_W - 160) x -= 176;
        lv_obj_set_pos(s_dial_lbl, x, 6);
        lv_obj_clear_flag(s_dial_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_dial_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    if (has_data() && s_sel >= 0 && s_sel < s_s.done && s_s.swr_x100[s_sel]) {
        fmt_mhz(f1, sizeof f1, swr_sweep_freq_at(&s_s, s_sel));
        snprintf(buf, sizeof buf, "%s   SWR %.2f", f1, s_s.swr_x100[s_sel] / 100.0);
        lv_label_set_text(s_point_lbl, buf);
        int x = x_of(swr_sweep_freq_at(&s_s, s_sel)) - 120;
        if (x < 0) x = 0;
        if (x > PLOT_W - 260) x = PLOT_W - 260;
        int y = y_of(s_s.swr_x100[s_sel] / 100.0f) - 52;
        if (y < 36) y += 76;
        lv_obj_set_pos(s_point_lbl, x, y);
        lv_obj_clear_flag(s_point_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_point_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    snprintf(buf, sizeof buf, "Band: %s", s_name);
    lv_label_set_text(s_band_lbl, buf);
    snprintf(buf, sizeof buf, "Step: %lu kHz", (unsigned long)(s_step / 1000u));
    lv_label_set_text(s_step_lbl, buf);
    const bool run = (s_s.state == SWR_SWEEP_RUNNING);
    lv_label_set_text(s_go_lbl, run ? "Stop" : "Start sweep");
    lv_obj_set_style_bg_color(s_go_btn,
        lv_color_hex(run ? UI_COLOR_TX_ACTIVE : UI_COLOR_PRIMARY), 0);
    lv_obj_invalidate(s_plot);
}

static void set_band(int idx)
{
    uint32_t lo, hi;
    const char *name;
    const int got = swr_sweep_band(idx, &lo, &hi, &name);
    if (got < 0) return;
    s_band = got; s_lo = lo; s_hi = hi; s_name = name;
    s_step = swr_sweep_default_step(lo, hi);
    s_sel = -1;
}

/* Show the band of the sweep in s_s - it may have been started from the web. */
static void follow_sweep(void)
{
    const int n = swr_sweep_band_count();
    for (int i = 0; i < n; i++) {
        uint32_t lo, hi;
        const char *name;
        if (swr_sweep_band(i, &lo, &hi, &name) < 0) continue;
        if (s_s.lo_hz > lo && s_s.hi_hz < hi) {
            s_band = i; s_lo = lo; s_hi = hi; s_name = name;
            s_step = s_s.step_hz;
            return;
        }
    }
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    swr_sweep_get(&s_s);
    if (s_s.seq != s_seen_seq) {
        s_seen_seq = s_s.seq;
        s_sel = -1;
        follow_sweep();
        lv_obj_clear_flag(s_root, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_root);
    }
    if (!lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN)) refresh();
}

static void plot_click_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev || !has_data()) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(s_plot, &a);
    int best = -1, dist = 1 << 30;
    for (int i = 0; i < s_s.done; i++) {
        if (!s_s.swr_x100[i]) continue;
        int d = x_of(swr_sweep_freq_at(&s_s, i)) - (p.x - a.x1);
        if (d < 0) d = -d;
        if (d < dist) { dist = d; best = i; }
    }
    s_sel = best;
    refresh();
}

static void close_cb(lv_event_t *e)
{
    (void)e;
    swr_sweep_stop();   /* never leave it transmitting behind a closed window */
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);
}

static void band_cb(lv_event_t *e)
{
    (void)e;
    if (swr_sweep_running()) return;
    const int n = swr_sweep_band_count();
    if (n <= 0) return;
    set_band((s_band + 1) % n);
    refresh();
}

static void step_cb(lv_event_t *e)
{
    (void)e;
    if (swr_sweep_running()) return;
    s_step = swr_sweep_next_step(s_lo, s_hi, s_step);
    refresh();
}

static void tune_here_cb(lv_event_t *e)
{
    (void)e;
    if (swr_sweep_running()) return;
    const int i = (s_sel >= 0) ? s_sel : best_point();
    if (!has_data() || i < 0) { ui_toast("Run a sweep first"); return; }
    if (swr_sweep_tune_to(swr_sweep_freq_at(&s_s, i))) lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);
    else ui_toast("The radio is not available");
}

static void go_cb(lv_event_t *e)
{
    (void)e;
    if (swr_sweep_running()) { swr_sweep_stop(); return; }
    char err[160];
    if (!swr_sweep_start(s_lo, s_hi, s_step, err, sizeof err)) {
        ui_toast_alert_ms(err, 10000);
        return;
    }
    swr_sweep_get(&s_s);
    s_seen_seq = s_s.seq;
    s_sel = -1;
    refresh();
}

static lv_obj_t *mk_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *mk_btn(int x, int y, int w, int h, uint32_t bg, uint32_t border,
                        const char *text, lv_event_cb_t cb, lv_obj_t **label)
{
    lv_obj_t *b = lv_btn_create(s_root);
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(border), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = mk_label(b, &lv_font_montserrat_28, UI_COLOR_TEXT);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    if (label) *label = l;
    return b;
}

void swr_sweep_view_init(void)
{
    if (s_root) return;
    swr_sweep_init();

    s_root = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_root, SCR_W, SCR_H);
    lv_obj_set_pos(s_root, 0, 0);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(UI_COLOR_SURFACE), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_root, 0, 0);
    lv_obj_set_style_radius(s_root, 0, 0);
    lv_obj_set_style_pad_all(s_root, 0, 0);
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);

    s_title = mk_label(s_root, &lv_font_montserrat_32, UI_COLOR_TEXT);
    lv_obj_set_pos(s_title, 30, 28);
    s_summary = mk_label(s_root, &lv_font_montserrat_24, UI_COLOR_TEXT_SECONDARY);
    lv_obj_set_pos(s_summary, 380, 34);
    lv_obj_set_width(s_summary, 730);
    lv_label_set_long_mode(s_summary, LV_LABEL_LONG_WRAP);

    mk_btn(1120, 14, 140, 72, UI_COLOR_SURFACE_RAISED, UI_COLOR_BORDER, "Close", close_cb, NULL);
    lv_obj_t *close_btn = lv_obj_get_child(s_root, -1);

    s_plot = lv_obj_create(s_root);
    lv_obj_set_size(s_plot, PLOT_W, PLOT_H);
    lv_obj_set_pos(s_plot, PLOT_X, PLOT_Y);
    lv_obj_set_style_bg_opa(s_plot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_plot, 0, 0);
    lv_obj_set_style_radius(s_plot, 0, 0);
    lv_obj_set_style_pad_all(s_plot, 0, 0);
    lv_obj_clear_flag(s_plot, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_plot, LV_OBJ_FLAG_OVERFLOW_VISIBLE);  /* dots on the edges */
    lv_obj_add_event_cb(s_plot, plot_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_plot, plot_click_cb, LV_EVENT_CLICKED, NULL);

    s_dial_lbl = mk_label(s_plot, &lv_font_montserrat_24, UI_COLOR_ACCENT_GOLD);
    s_point_lbl = mk_label(s_plot, &lv_font_montserrat_24, UI_COLOR_TEXT);
    lv_obj_set_style_bg_color(s_point_lbl, lv_color_hex(UI_COLOR_SURFACE_RAISED), 0);
    lv_obj_set_style_bg_opa(s_point_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_point_lbl, 6, 0);

    for (int i = 0; i < NYLAB; i++) {
        char t[8];
        const float v = 1.0f + 0.5f * i;
        snprintf(t, sizeof t, "%.1f", (double)v);
        lv_obj_t *l = mk_label(s_root, &lv_font_montserrat_24, UI_COLOR_TEXT_SECONDARY);
        lv_label_set_text(l, t);
        lv_obj_set_pos(l, 30, PLOT_Y + y_of(v) - 13);
    }
    for (int i = 0; i < NXLAB; i++) {
        s_xlab[i] = mk_label(s_root, &lv_font_montserrat_24, UI_COLOR_TEXT_SECONDARY);
        lv_obj_set_width(s_xlab[i], 120);
        lv_obj_set_style_text_align(s_xlab[i], LV_TEXT_ALIGN_CENTER, 0);
        int x = PLOT_X + i * (PLOT_W - 1) / (NXLAB - 1) - 60;
        if (x > SCR_W - 120) x = SCR_W - 120;
        lv_obj_set_pos(s_xlab[i], x, PLOT_Y + PLOT_H + 12);
    }

    s_band_btn = mk_btn(30, 610, 220, 90, UI_COLOR_SURFACE_RAISED, UI_COLOR_BORDER,
                        "Band", band_cb, &s_band_lbl);
    mk_btn(270, 610, 260, 90, UI_COLOR_SURFACE_RAISED, UI_COLOR_BORDER,
           "Step", step_cb, &s_step_lbl);
    lv_obj_t *warn = mk_label(s_root, &lv_font_montserrat_24, UI_COLOR_TEXT_SECONDARY);
    lv_label_set_text(warn, LV_SYMBOL_WARNING " Transmits at\nevery point");
    lv_obj_set_width(warn, 210);
    lv_obj_set_style_text_align(warn, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(warn, 540, 625);
    mk_btn(760, 610, 230, 90, UI_COLOR_SURFACE_RAISED, UI_COLOR_BORDER,
           "Tune here", tune_here_cb, NULL);
    s_go_btn = mk_btn(1010, 610, 240, 90, UI_COLOR_PRIMARY, UI_COLOR_PRIMARY_BORDER,
                      "Start sweep", go_cb, &s_go_lbl);

    /* Esc closes (and stops). No Enter: nothing here may start by a keypress. */
    ui_kbd_set_buttons(NULL, close_btn);

    lv_timer_create(timer_cb, 250, NULL);
}

void swr_sweep_view_show(void)
{
    swr_sweep_view_init();
    if (swr_sweep_band_count() <= 0) {
        ui_toast("Set the IARU region first (Settings)");
        return;
    }
    swr_sweep_get(&s_s);
    s_seen_seq = s_s.seq;
    uint32_t lo, hi;
    const char *name;
    const int cur = swr_sweep_band(-1, &lo, &hi, &name);
    if (cur >= 0 && cur != s_band) set_band(cur);
    else if (s_band < 0) set_band(0);
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_root);
    refresh();
}
