/* Performance HUD, offline input history, and unified overlay composition.
 *
 * Everything here lives outside the game's rollback state (sfport_bss /
 * sfport_data) and draws into SfDrawList's half-resolution RGBA overlay,
 * so enabling the FPS counter or input history never alters sf_sync_hash(). */

#include "port/hud.h"

#include <stdio.h>
#include <string.h>

void sf_fps_meter_tick(SfFpsMeter *m, uint64_t now_ns)
{
    double dt;
    if (!m || now_ns == 0) {
        return;
    }
    if (m->last_ns == 0 || now_ns <= m->last_ns) {
        m->last_ns = now_ns;
        m->last_pub_ns = now_ns;
        return;
    }
    dt = (double)(now_ns - m->last_ns) / 1e9;
    m->last_ns = now_ns;
    /* Ignore long pauses (alt-tab, backgrounding, loading stalls) so the EMA stays stable. */
    if (dt > 0.25 || dt < 0.001) {
        return;
    }
    if (m->ema_dt_s <= 0.0) {
        m->ema_dt_s = dt;
    } else {
        m->ema_dt_s = m->ema_dt_s * 0.90 + dt * 0.10;
    }
    m->fps = m->ema_dt_s > 0.0 ? 1.0 / m->ema_dt_s : 0.0;
    if (m->pub_fps <= 0.0 || now_ns - m->last_pub_ns >= 250000000ULL) {
        m->pub_fps = m->fps;
        m->last_pub_ns = now_ns;
    }
}

int sf_hud_format_perf(char *out, size_t n, int mode, double fps, int net_active, int rtt_ms, int delay, int rollbacks)
{
    if (!out || n == 0) {
        return 0;
    }
    if (mode <= SF_HUD_OFF) {
        out[0] = 0;
        return 0;
    }
    if (fps < 0.0) {
        fps = 0.0;
    }
    if (fps > 999.9) {
        fps = 999.9;
    }
    if (mode == SF_HUD_FPS_NET && net_active) {
        if (rtt_ms > 0) {
            return snprintf(out, n, "%5.1f FPS  %3dMS  D%d  RB%d", fps, rtt_ms, delay, rollbacks);
        }
        return snprintf(out, n, "%5.1f FPS  LAN  D%d  RB%d", fps, delay, rollbacks);
    }
    return snprintf(out, n, "%5.1f FPS", fps);
}

int sf_net_suggested_delay(int rtt_ms)
{
    if (rtt_ms <= 0) {
        return 2;
    }
    if (rtt_ms <= 25) {
        return 1;
    }
    if (rtt_ms <= 55) {
        return 2;
    }
    if (rtt_ms <= 90) {
        return 3;
    }
    if (rtt_ms <= 130) {
        return 4;
    }
    if (rtt_ms <= 170) {
        return 5;
    }
    return 6;
}

static uint8_t clean_dir(uint8_t d)
{
    if ((d & (SF_INHIST_UP | SF_INHIST_DOWN)) == (SF_INHIST_UP | SF_INHIST_DOWN)) {
        d &= (uint8_t)~(SF_INHIST_UP | SF_INHIST_DOWN);
    }
    if ((d & (SF_INHIST_LEFT | SF_INHIST_RIGHT)) == (SF_INHIST_LEFT | SF_INHIST_RIGHT)) {
        d &= (uint8_t)~(SF_INHIST_LEFT | SF_INHIST_RIGHT);
    }
    return (uint8_t)(d & 0x0F);
}

void sf_inhist_push(SfInputHistory *h, uint8_t dir, uint8_t btns)
{
    int i;
    int cap;
    if (!h) {
        return;
    }
    dir = clean_dir(dir);
    btns &= 0x3F;
    if (h->count > 0 && h->items[0].dir == dir && h->items[0].btns == btns) {
        if (h->items[0].frames < 999) {
            h->items[0].frames++;
        }
        return;
    }
    if (dir == 0 && btns == 0) {
        return;
    }
    cap = h->count < SF_INHIST_MAX ? h->count : SF_INHIST_MAX - 1;
    for (i = cap; i > 0; i--) {
        h->items[i] = h->items[i - 1];
    }
    h->items[0].dir = dir;
    h->items[0].btns = btns;
    h->items[0].frames = 1;
    if (h->count < SF_INHIST_MAX) {
        h->count++;
    }
}

static const char *dir_label(uint8_t d)
{
    switch (clean_dir(d)) {
    case SF_INHIST_DOWN | SF_INHIST_LEFT:
        return "DL";
    case SF_INHIST_DOWN:
        return "D ";
    case SF_INHIST_DOWN | SF_INHIST_RIGHT:
        return "DR";
    case SF_INHIST_LEFT:
        return "L ";
    case SF_INHIST_RIGHT:
        return "R ";
    case SF_INHIST_UP | SF_INHIST_LEFT:
        return "UL";
    case SF_INHIST_UP:
        return "U ";
    case SF_INHIST_UP | SF_INHIST_RIGHT:
        return "UR";
    default:
        return "--";
    }
}

int sf_inhist_format_entry(const SfInputHistEntry *e, char *out, size_t n)
{
    static const char *const names[6] = { "LP", "MP", "HP", "LK", "MK", "HK" };
    char btns[24];
    int pos = 0;
    int i;
    if (!e || !out || n == 0) {
        return 0;
    }
    btns[0] = 0;
    for (i = 0; i < 6; i++) {
        if (e->btns & (1u << i)) {
            if (pos > 0 && (size_t)pos + 1 < sizeof btns) {
                btns[pos++] = '+';
            }
            if ((size_t)pos + 2 < sizeof btns) {
                btns[pos++] = names[i][0];
                btns[pos++] = names[i][1];
            }
        }
    }
    btns[pos] = 0;
    return snprintf(out, n, "%s %-11s %3u", dir_label(e->dir), btns[0] ? btns : "-", (unsigned)e->frames);
}

#ifndef SF_HUD_PURE_TEST

#include "port/gfx.h"
#include "port/port.h"
#include "port/touch.h"
#include "ui/ui.h"

#include <SDL3/SDL.h>

#include <stdlib.h>

static struct {
    int inited;
    int mode;
    int inhist_on;
    SfFpsMeter fps;
    SfInputHistory hist;
    uint32_t hist_ver;
    char toast[64];
    uint64_t toast_until_ms;
    int toast_shown;
    uint8_t *pic;
    int pic_w;
    int pic_h;
    uint32_t version;
    uint32_t last_touch_sig;
    char last_perf[64];
    uint32_t last_hist_ver;
    int last_toast_on;
    char last_toast[64];
} s_hud;

static void hud_init(void)
{
    char v[16];
    if (s_hud.inited) {
        return;
    }
    s_hud.inited = 1;
    if (sf_setting_read("perf_hud", v, sizeof v) == 0 && v[0] >= '0' && v[0] <= '2') {
        s_hud.mode = v[0] - '0';
    }
    if (sf_setting_read("input_history", v, sizeof v) == 0 && v[0] >= '0' && v[0] <= '1') {
        s_hud.inhist_on = v[0] - '0';
    }
}

int sf_hud_mode(void)
{
    hud_init();
    return s_hud.mode;
}

void sf_hud_set_mode(int mode)
{
    char v[4];
    hud_init();
    if (mode < SF_HUD_OFF || mode > SF_HUD_FPS_NET) {
        mode = SF_HUD_OFF;
    }
    s_hud.mode = mode;
    snprintf(v, sizeof v, "%d", mode);
    sf_setting_write("perf_hud", v);
}

int sf_hud_cycle(void)
{
    int next = (sf_hud_mode() + 1) % 3;
    sf_hud_set_mode(next);
    return next;
}

int sf_hud_inhist_on(void)
{
    hud_init();
    return s_hud.inhist_on;
}

void sf_hud_set_inhist(int on)
{
    hud_init();
    s_hud.inhist_on = on != 0;
    sf_setting_write("input_history", s_hud.inhist_on ? "1" : "0");
}

void sf_hud_reset_defaults(void)
{
    sf_hud_set_mode(SF_HUD_OFF);
    sf_hud_set_inhist(0);
}

void sf_hud_toast(const char *msg, uint32_t ms)
{
    if (!msg || !msg[0]) {
        return;
    }
    snprintf(s_hud.toast, sizeof s_hud.toast, "%s", msg);
    s_hud.toast_until_ms = SDL_GetTicks() + ms;
    s_hud.toast_shown = 1;
}

void sf_hud_tick_frame(uint64_t now_ns)
{
    hud_init();
    sf_fps_meter_tick(&s_hud.fps, now_ns);
}

void sf_hud_inhist_record_sw(uint32_t sw)
{
    uint8_t dir;
    uint8_t btns;
    uint16_t prev_frames;
    int prev_count;
    uint8_t prev_dir;
    uint8_t prev_btns;
    hud_init();
    if (!s_hud.inhist_on || sf_net_active()) {
        return;
    }
    dir = (uint8_t)(sw & 0x0F);
    btns = 0;
    if (sw & 0x10) {
        btns |= SF_INHIST_LP;
    }
    if (sw & 0x20) {
        btns |= SF_INHIST_MP;
    }
    if (sw & 0x40) {
        btns |= SF_INHIST_HP;
    }
    if (sw & 0x100) {
        btns |= SF_INHIST_LK;
    }
    if (sw & 0x200) {
        btns |= SF_INHIST_MK;
    }
    if (sw & 0x400) {
        btns |= SF_INHIST_HK;
    }
    prev_count = s_hud.hist.count;
    prev_dir = prev_count > 0 ? s_hud.hist.items[0].dir : 0;
    prev_btns = prev_count > 0 ? s_hud.hist.items[0].btns : 0;
    prev_frames = prev_count > 0 ? s_hud.hist.items[0].frames : 0;
    sf_inhist_push(&s_hud.hist, dir, btns);
    if (s_hud.hist.count != prev_count ||
        (s_hud.hist.count > 0 &&
         (s_hud.hist.items[0].dir != prev_dir || s_hud.hist.items[0].btns != prev_btns ||
          s_hud.hist.items[0].frames != prev_frames))) {
        s_hud.hist_ver++;
    }
}

void sf_hud_shutdown(void)
{
    free(s_hud.pic);
    s_hud.pic = NULL;
    s_hud.pic_w = 0;
    s_hud.pic_h = 0;
}

static void blend_px(int x, int y, uint8_t r, uint8_t g, uint8_t b, int a)
{
    uint8_t *p;
    int keep;
    if (x < 0 || y < 0 || x >= s_hud.pic_w || y >= s_hud.pic_h || a <= 0) {
        return;
    }
    p = s_hud.pic + ((size_t)y * (size_t)s_hud.pic_w + (size_t)x) * 4u;
    keep = 255 - a;
    p[0] = (uint8_t)((r * a + p[0] * keep) / 255);
    p[1] = (uint8_t)((g * a + p[1] * keep) / 255);
    p[2] = (uint8_t)((b * a + p[2] * keep) / 255);
    p[3] = (uint8_t)(a + p[3] * keep / 255);
}

static void fill_rect(int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b, int a)
{
    int y;
    int x;
    for (y = y0; y < y0 + h; y++) {
        for (x = x0; x < x0 + w; x++) {
            blend_px(x, y, r, g, b, a);
        }
    }
}

static void stroke_rect(int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b, int a)
{
    int i;
    for (i = 0; i < w; i++) {
        blend_px(x0 + i, y0, r, g, b, a);
        blend_px(x0 + i, y0 + h - 1, r, g, b, a);
    }
    for (i = 1; i < h - 1; i++) {
        blend_px(x0, y0 + i, r, g, b, a);
        blend_px(x0 + w - 1, y0 + i, r, g, b, a);
    }
}

static void draw_str(int x0, int y0, const char *s, int px, uint8_t r, uint8_t g, uint8_t b, int a)
{
    size_t i;
    size_t n = strlen(s);
    for (i = 0; i < n; i++) {
        uint8_t rows[8];
        int row;
        sf_ui_glyph(s[i], rows);
        for (row = 0; row < 8; row++) {
            int col;
            for (col = 0; col < 8; col++) {
                if (rows[row] & (0x80 >> col)) {
                    fill_rect(x0 + (int)(i * 8 + (size_t)col) * px, y0 + row * px, px, px, r, g, b, a);
                }
            }
        }
    }
}

static int glyph_scale(int pic_h)
{
    int px = pic_h / 260;
    if (px < 1) {
        px = 1;
    }
    if (px > 3) {
        px = 3;
    }
    return px;
}

void sf_overlay_frame(void)
{
    SfDrawList *l = sf_gfx_list();
    SDL_Window *win = sf_video_window();
    int w = 0;
    int h = 0;
    int pw;
    int ph;
    uint32_t touch_sig = 0;
    int touch_active;
    char perf[64];
    int perf_on;
    int hist_on;
    int toast_on;
    uint64_t now_ms;
    int dirty = 0;

    hud_init();
    if (!win) {
        l->overlay = NULL;
        return;
    }
    SDL_GetWindowSizeInPixels(win, &w, &h);
    pw = w / 2;
    ph = h / 2;
    if (pw <= 0 || ph <= 0) {
        l->overlay = NULL;
        return;
    }

    now_ms = SDL_GetTicks();
    if (s_hud.toast_shown && now_ms >= s_hud.toast_until_ms) {
        s_hud.toast_shown = 0;
    }
    toast_on = s_hud.toast_shown;
    touch_active = sf_touch_overlay_state(&touch_sig);
    perf_on = s_hud.mode != SF_HUD_OFF;
    hist_on = s_hud.inhist_on && !sf_net_active() && s_hud.hist.count > 0;

    if (!touch_active && !perf_on && !hist_on && !toast_on) {
        l->overlay = NULL;
        return;
    }

    if (perf_on) {
        sf_hud_format_perf(perf, sizeof perf, s_hud.mode, s_hud.fps.pub_fps, sf_net_active(), sf_net_rtt_ms(),
                           sf_net_delay(), sf_net_rollbacks());
    } else {
        perf[0] = 0;
    }

    if (pw != s_hud.pic_w || ph != s_hud.pic_h) {
        uint8_t *nb = realloc(s_hud.pic, (size_t)pw * (size_t)ph * 4u);
        if (!nb) {
            l->overlay = NULL;
            return;
        }
        s_hud.pic = nb;
        s_hud.pic_w = pw;
        s_hud.pic_h = ph;
        dirty = 1;
    }

    if (touch_sig != s_hud.last_touch_sig || strcmp(perf, s_hud.last_perf) != 0 ||
        (hist_on && s_hud.hist_ver != s_hud.last_hist_ver) || (!hist_on && s_hud.last_hist_ver != 0) ||
        toast_on != s_hud.last_toast_on || (toast_on && strcmp(s_hud.toast, s_hud.last_toast) != 0)) {
        dirty = 1;
    }

    if (dirty) {
        int px = glyph_scale(ph);
        int pad_x = 5 * px;
        int pad_y = 4 * px;
        int cur_y = 6 * px;

        memset(s_hud.pic, 0, (size_t)pw * (size_t)ph * 4u);

        if (touch_active) {
            sf_touch_overlay_draw(s_hud.pic, pw, ph);
        }

        if (perf_on && perf[0]) {
            int tw = (int)strlen(perf) * 8 * px;
            int bw = tw + pad_x * 2;
            int bh = 8 * px + pad_y * 2;
            int bx = 6 * px;
            fill_rect(bx, cur_y, bw, bh, 12, 16, 24, 185);
            stroke_rect(bx, cur_y, bw, bh, 120, 150, 210, 140);
            draw_str(bx + pad_x, cur_y + pad_y, perf, px, 235, 245, 255, 245);
            cur_y += bh + 4 * px;
        }

        if (hist_on) {
            int max_rows = s_hud.hist.count < 8 ? s_hud.hist.count : 8;
            int row_h = 10 * px;
            int bw = 18 * 8 * px + pad_x * 2;
            int bh = max_rows * row_h + pad_y * 2;
            int bx = 6 * px;
            int i;
            fill_rect(bx, cur_y, bw, bh, 12, 16, 24, 175);
            stroke_rect(bx, cur_y, bw, bh, 100, 125, 170, 120);
            for (i = 0; i < max_rows; i++) {
                char line[32];
                uint8_t cr = i == 0 ? 255 : 205;
                uint8_t cg = i == 0 ? 225 : 215;
                uint8_t cb = i == 0 ? 110 : 230;
                sf_inhist_format_entry(&s_hud.hist.items[i], line, sizeof line);
                draw_str(bx + pad_x, cur_y + pad_y + i * row_h, line, px, cr, cg, cb, 235);
            }
        }

        if (toast_on) {
            int tw = (int)strlen(s_hud.toast) * 8 * px;
            int bw = tw + pad_x * 2;
            int bh = 8 * px + pad_y * 2;
            int bx = (pw - bw) / 2;
            int by = ph - bh - 10 * px;
            fill_rect(bx, by, bw, bh, 16, 22, 34, 215);
            stroke_rect(bx, by, bw, bh, 140, 200, 255, 200);
            draw_str(bx + pad_x, by + pad_y, s_hud.toast, px, 255, 255, 255, 255);
        }

        s_hud.last_touch_sig = touch_sig;
        snprintf(s_hud.last_perf, sizeof s_hud.last_perf, "%s", perf);
        s_hud.last_hist_ver = hist_on ? s_hud.hist_ver : 0;
        s_hud.last_toast_on = toast_on;
        snprintf(s_hud.last_toast, sizeof s_hud.last_toast, "%s", toast_on ? s_hud.toast : "");
        s_hud.version++;
    }

    l->overlay = s_hud.pic;
    l->overlay_w = s_hud.pic_w;
    l->overlay_h = s_hud.pic_h;
    l->overlay_version = s_hud.version;
}
#endif
