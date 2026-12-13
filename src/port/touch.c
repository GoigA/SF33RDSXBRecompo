/* On-screen controls for a phone: the Xbox pad's d-pad, A, B, X, Y,
 * Black, White, L, R, Start, and Back, pressed with the fingers.
 *
 * In landscape the 4:3 game leaves a band on each side: the d-pad sits in
 * the left one, the six face buttons in the right (X Y White over A B Black,
 * as the Xbox pad's face reads), Back and Start at the top of each band, and
 * optional L and R triggers below them. In portrait they sit below the game.
 * The controls press what the keyboard would (src/port/input.c reads them
 * with it, so they are recorded and replayed like any input), and BUTTON
 * CONFIG decides what each button does.
 *
 * They are drawn into a picture at half the window's size, redrawn only
 * when the layout or what is held changes, which the renderer lays over
 * the game (SfDrawList's overlay). SCREEN ADJUST's TOUCH PAD turns them
 * off (src/port/display.c). Android only; on a computer they are never on. */

#include "port/touch.h"

#include <math.h>
#include <stddef.h>

float sf_touch_clamp_scale(float scale)
{
    if (isnan(scale)) {
        return 1.0f;
    }
    if (scale < SF_TOUCH_SCALE_MIN) {
        return SF_TOUCH_SCALE_MIN;
    }
    if (scale > SF_TOUCH_SCALE_MAX) {
        return SF_TOUCH_SCALE_MAX;
    }
    return scale;
}

float sf_touch_clamp_alpha(float alpha)
{
    if (isnan(alpha)) {
        return 1.0f;
    }
    if (alpha < SF_TOUCH_ALPHA_MIN) {
        return SF_TOUCH_ALPHA_MIN;
    }
    if (alpha > SF_TOUCH_ALPHA_MAX) {
        return SF_TOUCH_ALPHA_MAX;
    }
    return alpha;
}

static void add_ctl(SfTouchLayout *out, int kind, unsigned bit, const char *label, uint8_t r, uint8_t g, uint8_t b,
                    float x, float y, float rad)
{
    SfTouchCtl *c;
    if (out->count >= SF_TOUCH_MAX_CTLS) {
        return;
    }
    c = &out->ctl[out->count++];
    c->kind = kind;
    c->bit = bit;
    c->label = label;
    c->rgb[0] = r;
    c->rgb[1] = g;
    c->rgb[2] = b;
    c->x = x;
    c->y = y;
    c->r = rad;
}

void sf_touch_compute_layout_ex(SfTouchLayout *out, int w, int h, float scale, int include_lr, int macros)
{
    float band;
    float br;
    float sr;
    sf_touch_compute_layout(out, w, h, scale, include_lr);
    if (!out || out->count == 0) {
        return;
    }
    out->macros = macros;
    if (macros == SF_TOUCH_MACROS_OFF) {
        return;
    }
    scale = out->scale;
    if (w >= h) {
        float bx;
        band = ((float)w - (float)h * 4.f / 3.f) / 2.f;
        if (band < (float)w * 0.2f) {
            band = (float)w * 0.2f;
        }
        br = fminf(band * 0.14f, (float)h * 0.085f) * scale;
        sr = br * 0.66f;
        bx = (float)w - band;
        if (macros == SF_TOUCH_MACROS_EX || macros == SF_TOUCH_MACROS_ALL) {
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_X | TOUCH_Y | TOUCH_WHITE, "3P", 220, 120, 40,
                    bx + band * 0.22f, (float)h * 0.90f, sr);
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_A | TOUCH_B | TOUCH_BLACK, "3K", 190, 70, 210,
                    bx + band * 0.50f, (float)h * 0.90f, sr);
        }
        if (macros == SF_TOUCH_MACROS_TECH || macros == SF_TOUCH_MACROS_ALL) {
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_X | TOUCH_A, "TH", 80, 190, 200,
                    bx + band * 0.78f, (float)h * 0.90f, sr);
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_Y | TOUCH_B, "OH", 210, 175, 70,
                    band * 0.25f, (float)h * 0.25f, sr);
        }
    } else {
        float top = (float)h / 2.f + ((float)w * 3.f / 4.f) / 2.f;
        float area = (float)h - top;
        float br_base = fminf((float)w * 0.075f, area * 0.11f);
        float y_bot;
        sr = br_base * 0.66f * scale;
        y_bot = fminf((float)h - sr * 1.15f, top + area * 0.91f);
        if (y_bot <= top + sr) {
            return;
        }
        if (macros == SF_TOUCH_MACROS_EX || macros == SF_TOUCH_MACROS_ALL) {
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_X | TOUCH_Y | TOUCH_WHITE, "3P", 220, 120, 40,
                    (float)w * 0.54f, y_bot, sr);
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_A | TOUCH_B | TOUCH_BLACK, "3K", 190, 70, 210,
                    (float)w * 0.70f, y_bot, sr);
        }
        if (macros == SF_TOUCH_MACROS_TECH || macros == SF_TOUCH_MACROS_ALL) {
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_X | TOUCH_A, "TH", 80, 190, 200,
                    (float)w * 0.86f, y_bot, sr);
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_Y | TOUCH_B, "OH", 210, 175, 70,
                    (float)w * 0.12f, y_bot, sr);
        }
    }
}

void sf_touch_compute_layout(SfTouchLayout *out, int w, int h, float scale, int include_lr)
{
    float pad;
    float br;
    float sr;
    if (!out) {
        return;
    }
    scale = sf_touch_clamp_scale(scale);
    out->w = w;
    out->h = h;
    out->scale = scale;
    out->include_lr = include_lr != 0;
    out->macros = SF_TOUCH_MACROS_OFF;
    out->count = 0;
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w >= h) {
        /* the band beside the 4:3 game, or a fifth of the width at least */
        float band = ((float)w - (float)h * 4.f / 3.f) / 2.f;
        float bx;
        if (band < (float)w * 0.2f) {
            band = (float)w * 0.2f;
        }
        pad = fminf(band * 0.40f, (float)h * 0.24f) * scale;
        br = fminf(band * 0.14f, (float)h * 0.085f) * scale;
        sr = br * 0.7f;
        add_ctl(out, SF_TOUCH_CTL_DPAD, 0, NULL, 230, 230, 230, band / 2.f, (float)h * 0.62f, pad);
        bx = (float)w - band;
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_X, "X", 60, 120, 230, bx + band * 0.22f, (float)h * 0.50f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_Y, "Y", 230, 200, 40, bx + band * 0.50f, (float)h * 0.44f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_WHITE, "WH", 235, 235, 235, bx + band * 0.78f, (float)h * 0.38f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_A, "A", 60, 190, 80, bx + band * 0.22f, (float)h * 0.76f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_B, "B", 220, 60, 60, bx + band * 0.50f, (float)h * 0.70f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_BLACK, "BK", 70, 70, 70, bx + band * 0.78f, (float)h * 0.64f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_BACK, "BACK", 180, 180, 180, band / 2.f, (float)h * 0.12f, sr);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_START, "START", 180, 180, 180, (float)w - band / 2.f, (float)h * 0.12f,
                sr);
        if (out->include_lr) {
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_L, "L", 160, 160, 180, band * 0.75f, (float)h * 0.25f, sr);
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_R, "R", 160, 160, 180, bx + band * 0.25f, (float)h * 0.25f, sr);
        }
    } else {
        /* below the 4:3 game centered vertically */
        float top = (float)h / 2.f + ((float)w * 3.f / 4.f) / 2.f;
        float area = (float)h - top;
        float cy = top + area * 0.62f;
        float br_base = fminf((float)w * 0.075f, area * 0.11f);
        float sr_base = br_base * 0.7f;
        float y_top = top + area * 0.06f + sr_base;
        pad = fminf((float)w * 0.18f, area * 0.32f) * scale;
        br = br_base * scale;
        sr = sr_base * scale;
        add_ctl(out, SF_TOUCH_CTL_DPAD, 0, NULL, 230, 230, 230, (float)w * 0.24f, cy, pad);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_X, "X", 60, 120, 230, (float)w * 0.60f, cy - br_base * 1.3f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_Y, "Y", 230, 200, 40, (float)w * 0.75f, cy - br_base * 1.7f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_WHITE, "WH", 235, 235, 235, (float)w * 0.90f, cy - br_base * 2.1f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_A, "A", 60, 190, 80, (float)w * 0.60f, cy + br_base * 1.3f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_B, "B", 220, 60, 60, (float)w * 0.75f, cy + br_base * 0.9f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_BLACK, "BK", 70, 70, 70, (float)w * 0.90f, cy + br_base * 0.5f, br);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_BACK, "BACK", 180, 180, 180, (float)w * 0.37f, y_top, sr);
        add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_START, "START", 180, 180, 180, (float)w * 0.63f, y_top, sr);
        if (out->include_lr) {
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_L, "L", 160, 160, 180, (float)w * 0.12f, y_top, sr);
            add_ctl(out, SF_TOUCH_CTL_BUTTON, TOUCH_R, "R", 160, 160, 180, (float)w * 0.88f, y_top, sr);
        }
    }
}

unsigned sf_touch_hit_test(const SfTouchLayout *layout, float x, float y)
{
    unsigned held = 0;
    int i;
    if (!layout) {
        return 0;
    }
    for (i = 0; i < layout->count; i++) {
        const SfTouchCtl *c = &layout->ctl[i];
        float dx = x - c->x;
        float dy = y - c->y;
        float d = sqrtf(dx * dx + dy * dy);
        if (c->kind == SF_TOUCH_CTL_DPAD) {
            /* eight ways: an axis counts once the finger is 0.38 of the
             * way along it, so a diagonal is about 45 degrees wide */
            if (d < c->r * 1.35f && d > c->r * 0.18f) {
                if (dx < -0.38f * d) {
                    held |= TOUCH_LEFT;
                } else if (dx > 0.38f * d) {
                    held |= TOUCH_RIGHT;
                }
                if (dy < -0.38f * d) {
                    held |= TOUCH_UP;
                } else if (dy > 0.38f * d) {
                    held |= TOUCH_DOWN;
                }
            }
        } else if (d < c->r * 1.25f) {
            held |= c->bit;
        }
    }
    return held;
}

unsigned sf_touch_rising_edge(unsigned prev_held, unsigned now_held)
{
    return now_held & ~prev_held;
}

int sf_touch_should_haptic(unsigned prev_held, unsigned now_held, int enabled)
{
    return enabled && sf_touch_rising_edge(prev_held, now_held) != 0;
}

int sf_touch_rescue_tick(SfTouchRescue *r, int finger_count, uint64_t now_ms, uint64_t threshold_ms)
{
    if (!r) {
        return 0;
    }
    if (finger_count < 3) {
        r->hold_start_ms = 0;
        r->triggered = 0;
        return 0;
    }
    if (r->hold_start_ms == 0) {
        r->hold_start_ms = now_ms;
        return 0;
    }
    if (!r->triggered && now_ms - r->hold_start_ms >= threshold_ms) {
        r->triggered = 1;
        return 1;
    }
    return 0;
}

#ifndef SF_TOUCH_PURE_TEST

#include "port/hud.h"
#include "port/port.h"
#include "ui/ui.h"

#include <SDL3/SDL.h>

#ifdef __ANDROID__
#include <jni.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    int inited;
    int mode;
    int auto_hide;
    int lr;
    int haptics;
    int macros;
    float scale;
    float alpha;
    SfTouchLayout layout;
    SfTouchRescue rescue;
    uint64_t restore_until_ms;
    int restore_prev_down;
    unsigned held;      /* TOUCH_* held now */
    unsigned prev_held; /* TOUCH_* held on previous read */
    uint8_t *pic;       /* borrowed during sf_touch_overlay_draw */
    int pic_w;
    int pic_h;
    uint32_t cfg_ver;
} s_t = {
#ifdef __ANDROID__
    .mode = SF_TOUCH_MODE_AUTO,
#else
    .mode = SF_TOUCH_MODE_OFF,
#endif
    .auto_hide = 1,
    .lr = 1,
    .haptics = 0,
    .macros = SF_TOUCH_MACROS_OFF,
    .scale = 1.0f,
    .alpha = 1.0f,
};

static int parse_env_flag(const char *name, int def)
{
    const char *v = getenv(name);
    if (!v || !*v) {
        return def;
    }
    if (strcmp(v, "0") == 0) {
        return 0;
    }
    if (strcmp(v, "1") == 0) {
        return 1;
    }
    return def;
}

static float parse_env_float(const char *name, float def)
{
    const char *v = getenv(name);
    char *end;
    float x;
    if (!v || !*v) {
        return def;
    }
    x = strtof(v, &end);
    while (*end == ' ' || *end == '\t') {
        end++;
    }
    if (end == v || *end != '\0' || !isfinite(x)) {
        return def;
    }
    return x;
}

static void init_config(void)
{
    char v[32];
    if (s_t.inited) {
        return;
    }
    s_t.inited = 1;
    if (sf_setting_read("touch_lr", v, sizeof v) == 0 && (v[0] == '0' || v[0] == '1')) {
        s_t.lr = v[0] - '0';
    }
    if (sf_setting_read("touch_haptics", v, sizeof v) == 0 && (v[0] == '0' || v[0] == '1')) {
        s_t.haptics = v[0] - '0';
    }
    if (sf_setting_read("touch_macros", v, sizeof v) == 0 && v[0] >= '0' && v[0] <= '3') {
        s_t.macros = v[0] - '0';
    }
    if (sf_setting_read("touch_scale", v, sizeof v) == 0) {
        float x = strtof(v, NULL);
        if (isfinite(x) && x > 0.f) {
            s_t.scale = sf_touch_clamp_scale(x);
        }
    }
    if (sf_setting_read("touch_alpha", v, sizeof v) == 0) {
        float x = strtof(v, NULL);
        if (isfinite(x) && x > 0.f) {
            s_t.alpha = sf_touch_clamp_alpha(x);
        }
    }
    s_t.auto_hide = parse_env_flag("SF_TOUCH_AUTOHIDE", s_t.auto_hide);
    s_t.lr = parse_env_flag("SF_TOUCH_LR", s_t.lr);
    s_t.haptics = parse_env_flag("SF_TOUCH_HAPTICS", s_t.haptics);
    s_t.scale = sf_touch_clamp_scale(parse_env_float("SF_TOUCH_SCALE", s_t.scale));
    s_t.alpha = sf_touch_clamp_alpha(parse_env_float("SF_TOUCH_ALPHA", s_t.alpha));
}

int sf_touch_mode(void)
{
    init_config();
    return s_t.mode;
}

void sf_touch_set_mode(int mode)
{
    init_config();
#ifdef __ANDROID__
    if (mode < SF_TOUCH_MODE_AUTO || mode > SF_TOUCH_MODE_OFF) {
        mode = SF_TOUCH_MODE_AUTO;
    }
    s_t.mode = mode;
    s_t.cfg_ver++;
#else
    (void)mode;
#endif
}

int sf_touch_on(void)
{
    init_config();
    return s_t.mode != SF_TOUCH_MODE_OFF;
}

void sf_touch_set_on(int on)
{
    sf_touch_set_mode(on ? SF_TOUCH_MODE_AUTO : SF_TOUCH_MODE_OFF);
}

int sf_touch_auto_hide(void)
{
    init_config();
    return s_t.auto_hide;
}

void sf_touch_set_auto_hide(int on)
{
    init_config();
    s_t.auto_hide = on != 0;
}

float sf_touch_scale(void)
{
    init_config();
    return s_t.scale;
}

void sf_touch_set_scale(float scale)
{
    init_config();
    s_t.scale = sf_touch_clamp_scale(scale);
    s_t.layout.w = 0;
    s_t.cfg_ver++;
}

float sf_touch_alpha(void)
{
    init_config();
    return s_t.alpha;
}

void sf_touch_set_alpha(float alpha)
{
    init_config();
    s_t.alpha = sf_touch_clamp_alpha(alpha);
    s_t.cfg_ver++;
}

int sf_touch_haptics(void)
{
    init_config();
    return s_t.haptics;
}

void sf_touch_set_haptics(int on)
{
    init_config();
    s_t.haptics = on != 0;
}

int sf_touch_lr(void)
{
    init_config();
    return s_t.lr;
}

void sf_touch_set_lr(int on)
{
    init_config();
    s_t.lr = on != 0;
    s_t.layout.w = 0;
    s_t.cfg_ver++;
}

int sf_touch_macros(void)
{
    init_config();
    return s_t.macros;
}

void sf_touch_set_macros(int macros)
{
    init_config();
    if (macros < SF_TOUCH_MACROS_OFF || macros > SF_TOUCH_MACROS_ALL) {
        macros = SF_TOUCH_MACROS_OFF;
    }
    s_t.macros = macros;
    s_t.layout.w = 0;
    s_t.cfg_ver++;
}

void sf_touch_save_settings(void)
{
    char buf[32];
    init_config();
    snprintf(buf, sizeof buf, "%.2f", (double)s_t.scale);
    sf_setting_write("touch_scale", buf);
    snprintf(buf, sizeof buf, "%.2f", (double)s_t.alpha);
    sf_setting_write("touch_alpha", buf);
    sf_setting_write("touch_haptics", s_t.haptics ? "1" : "0");
    sf_setting_write("touch_lr", s_t.lr ? "1" : "0");
    snprintf(buf, sizeof buf, "%d", s_t.macros);
    sf_setting_write("touch_macros", buf);
}

void sf_touch_reset_defaults(void)
{
    init_config();
    s_t.mode =
#ifdef __ANDROID__
        SF_TOUCH_MODE_AUTO;
#else
        SF_TOUCH_MODE_OFF;
#endif
    s_t.lr = 1;
    s_t.haptics = 0;
    s_t.macros = SF_TOUCH_MACROS_OFF;
    s_t.scale = 1.0f;
    s_t.alpha = 1.0f;
    s_t.layout.w = 0;
    s_t.cfg_ver++;
    sf_touch_save_settings();
}

static int has_gamepad(void)
{
    return !getenv("SF_NO_GAMEPADS") && SDL_HasGamepad();
}

static int touch_visible(void)
{
    if (s_t.mode == SF_TOUCH_MODE_OFF) {
        return 0;
    }
    if (s_t.mode == SF_TOUCH_MODE_AUTO && s_t.auto_hide && has_gamepad()) {
        return 0;
    }
    return 1;
}

static int restore_pill_visible(void)
{
#ifdef __ANDROID__
    return s_t.mode == SF_TOUCH_MODE_OFF && !has_gamepad() && s_t.restore_until_ms > SDL_GetTicks();
#else
    return 0;
#endif
}

static void vibrate(int ms)
{
#ifdef __ANDROID__
    JNIEnv *env;
    jobject act;
    jclass cls;
    jmethodID m;
    if (ms <= 0) {
        return;
    }
    env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    act = (jobject)SDL_GetAndroidActivity();
    if (!env || !act) {
        return;
    }
    cls = (*env)->GetObjectClass(env, act);
    m = (*env)->GetMethodID(env, cls, "vibrate", "(I)V");
    if (m) {
        (*env)->CallVoidMethod(env, act, m, (jint)ms);
    }
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
#else
    (void)ms;
#endif
}

unsigned sf_touch_read(void)
{
    SDL_Window *win = sf_video_window();
    SDL_TouchID *devs;
    int nd = 0;
    int w = 0;
    int h = 0;
    int i;
    int total_fingers = 0;
    int vis;
    unsigned held = 0;
    init_config();
    if (!win) {
        s_t.held = 0;
        s_t.prev_held = 0;
        return 0;
    }
    SDL_GetWindowSizeInPixels(win, &w, &h);
    if (w <= 0 || h <= 0) {
        return 0;
    }
    vis = touch_visible();
    if (vis && (w != s_t.layout.w || h != s_t.layout.h)) {
        sf_touch_compute_layout_ex(&s_t.layout, w, h, s_t.scale, s_t.lr, s_t.macros);
    }
    devs = SDL_GetTouchDevices(&nd);
    for (i = 0; devs && i < nd; i++) {
        int nf = 0;
        SDL_Finger **f = SDL_GetTouchFingers(devs[i], &nf);
        int k;
        total_fingers += nf;
        if (vis) {
            for (k = 0; f && k < nf; k++) {
                held |= sf_touch_hit_test(&s_t.layout, f[k]->x * (float)w, f[k]->y * (float)h);
            }
        } else if (s_t.mode == SF_TOUCH_MODE_OFF && !has_gamepad() && nf > 0) {
            uint64_t now = SDL_GetTicks();
            float pill_w = (float)w * 0.14f;
            float pill_h = (float)h * 0.10f;
            if (pill_w < 110.f) {
                pill_w = 110.f;
            }
            if (pill_h < 56.f) {
                pill_h = 56.f;
            }
            for (k = 0; f && k < nf; k++) {
                float fx = f[k]->x * (float)w;
                float fy = f[k]->y * (float)h;
                if (!s_t.restore_prev_down && s_t.restore_until_ms > now && fx >= (float)w - pill_w && fy <= pill_h) {
                    sf_touch_set_mode(SF_TOUCH_MODE_AUTO);
                    sf_display_save();
                    vibrate(20);
                    sf_hud_toast("TOUCH PAD ON", 2500);
                    s_t.restore_until_ms = 0;
                    break;
                }
            }
            if (s_t.mode == SF_TOUCH_MODE_OFF) {
                s_t.restore_until_ms = now + 4000;
            }
        }
        SDL_free(f);
    }
    SDL_free(devs);
    s_t.restore_prev_down = total_fingers > 0;
#ifdef __ANDROID__
    if (s_t.mode == SF_TOUCH_MODE_OFF && sf_touch_rescue_tick(&s_t.rescue, total_fingers, SDL_GetTicks(), 1200)) {
        sf_touch_set_mode(SF_TOUCH_MODE_AUTO);
        sf_display_save();
        vibrate(30);
        sf_hud_toast("TOUCH PAD ON", 2500);
        s_t.restore_until_ms = 0;
    }
#endif
    if (!vis) {
        s_t.held = 0;
        s_t.prev_held = 0;
        return 0;
    }
    if (sf_touch_should_haptic(s_t.prev_held, held, s_t.haptics)) {
        vibrate(15);
    }
    s_t.prev_held = held;
    s_t.held = held;
    return held;
}

/* ---- the picture ---- */

static int scale_alpha(int a, float alpha)
{
    int out = (int)((float)a * alpha + 0.5f);
    if (out < 0) {
        return 0;
    }
    if (out > 255) {
        return 255;
    }
    return out;
}

static void blend(int x, int y, const uint8_t rgb[3], int a)
{
    uint8_t *p;
    int keep;
    if (x < 0 || y < 0 || x >= s_t.pic_w || y >= s_t.pic_h || a <= 0) {
        return;
    }
    p = s_t.pic + ((size_t)y * (size_t)s_t.pic_w + (size_t)x) * 4u;
    /* over what is there, with straight alpha */
    keep = 255 - a;
    p[0] = (uint8_t)((rgb[0] * a + p[0] * keep) / 255);
    p[1] = (uint8_t)((rgb[1] * a + p[1] * keep) / 255);
    p[2] = (uint8_t)((rgb[2] * a + p[2] * keep) / 255);
    p[3] = (uint8_t)(a + p[3] * keep / 255);
}

/* A disc, its rim brighter. */
static void disc(float cx, float cy, float r, const uint8_t rgb[3], int fill_a, int rim_a)
{
    int y;
    for (y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) {
        int x;
        for (x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
            float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
            if (d <= r) {
                blend(x, y, rgb, d > r - fmaxf(2.f, r * 0.08f) ? rim_a : fill_a);
            }
        }
    }
}

static void label(float cx, float cy, const char *s, float px, const uint8_t rgb[3], int a)
{
    size_t n = strlen(s);
    float x0 = cx - (float)n * 8.f * px / 2.f;
    float y0 = cy - 8.f * px / 2.f;
    size_t i;
    for (i = 0; i < n; i++) {
        uint8_t rows[8];
        int row;
        sf_ui_glyph(s[i], rows);
        for (row = 0; row < 8; row++) {
            int col;
            for (col = 0; col < 8; col++) {
                if (rows[row] & (0x80 >> col)) {
                    int y;
                    for (y = (int)(y0 + row * px); y < (int)(y0 + (row + 1) * px); y++) {
                        int x;
                        for (x = (int)(x0 + (i * 8 + col) * px); x < (int)(x0 + (i * 8 + col + 1) * px); x++) {
                            blend(x, y, rgb, a);
                        }
                    }
                }
            }
        }
    }
}

/* An arrow head at (cx, cy) pointing (dx, dy). */
static void arrow(float cx, float cy, float dx, float dy, float size, const uint8_t rgb[3], int a)
{
    int y;
    for (y = (int)(cy - size); y <= (int)(cy + size); y++) {
        int x;
        for (x = (int)(cx - size); x <= (int)(cx + size); x++) {
            float u = (x + 0.5f - cx) * dx + (y + 0.5f - cy) * dy;  /* along */
            float v = -(x + 0.5f - cx) * dy + (y + 0.5f - cy) * dx; /* across */
            if (u <= size * 0.5f && u >= -size * 0.5f && fabsf(v) <= (size * 0.5f - u) * 0.9f) {
                blend(x, y, rgb, a);
            }
        }
    }
}

int sf_touch_overlay_state(uint32_t *sig_out)
{
    int vis;
    int pill;
    uint32_t sig = 0;
    init_config();
    vis = touch_visible() && s_t.layout.count > 0;
    pill = !vis && restore_pill_visible();
    if (vis) {
        sig = 0x10000000u ^ s_t.held ^ (s_t.cfg_ver << 16);
    } else if (pill) {
        sig = 0x20000000u ^ (s_t.cfg_ver << 16);
    }
    if (sig_out) {
        *sig_out = sig;
    }
    return vis || pill;
}

void sf_touch_overlay_draw(uint8_t *rgba, int pic_w, int pic_h)
{
    static const uint8_t white[3] = { 255, 255, 255 };
    static const uint8_t pill_rgb[3] = { 70, 140, 230 };
    float k = 0.5f;
    int i;
    if (!rgba || pic_w <= 0 || pic_h <= 0) {
        return;
    }
    s_t.pic = rgba;
    s_t.pic_w = pic_w;
    s_t.pic_h = pic_h;
    if (touch_visible() && s_t.layout.count > 0) {
        for (i = 0; i < s_t.layout.count; i++) {
            const SfTouchCtl *c = &s_t.layout.ctl[i];
            float x = c->x * k;
            float y = c->y * k;
            float r = c->r * k;
            if (c->kind == SF_TOUCH_CTL_DPAD) {
                static const int dirs[4][3] = { { 0, -1, TOUCH_UP }, { 0, 1, TOUCH_DOWN }, { -1, 0, TOUCH_LEFT },
                                                { 1, 0, TOUCH_RIGHT } };
                int d;
                disc(x, y, r, c->rgb, scale_alpha(40, s_t.alpha), scale_alpha(110, s_t.alpha));
                for (d = 0; d < 4; d++) {
                    int held = (s_t.held & (unsigned)dirs[d][2]) != 0;
                    arrow(x + dirs[d][0] * r * 0.62f, y + dirs[d][1] * r * 0.62f, (float)dirs[d][0],
                          (float)dirs[d][1], r * 0.36f, white, scale_alpha(held ? 230 : 120, s_t.alpha));
                }
            } else {
                int held = (s_t.held & c->bit) != 0;
                float dr = held ? r * 0.94f : r;
                float px = fmaxf(1.f, fminf(dr * 0.1f, dr * 1.5f / (8.f * (float)strlen(c->label))));
                disc(x, y, dr, c->rgb, scale_alpha(held ? 170 : 70, s_t.alpha),
                     scale_alpha(held ? 240 : 150, s_t.alpha));
                label(x, y, c->label, px, white, scale_alpha(held ? 255 : 200, s_t.alpha));
            }
        }
    } else if (restore_pill_visible()) {
        float r = fmaxf(16.f, fminf((float)pic_w, (float)pic_h) * 0.05f);
        float x = (float)pic_w - r - 8.f;
        float y = r + 8.f;
        float px = fmaxf(1.f, r * 1.5f / (8.f * 5.f));
        disc(x, y, r, pill_rgb, 150, 220);
        label(x, y, "TOUCH", px, white, 240);
    }
    s_t.pic = NULL;
    s_t.pic_w = 0;
    s_t.pic_h = 0;
}

void sf_touch_frame(void)
{
    sf_overlay_frame();
}

#endif /* SF_TOUCH_PURE_TEST */
