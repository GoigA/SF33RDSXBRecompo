#include "port/touch.h"

#include <math.h>
#include <stdio.h>

static int g_fail;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        g_fail++;
    } else {
        printf("ok %s\n", msg);
    }
}

static int nearf(float a, float b)
{
    return fabsf(a - b) < 1e-4f;
}

static const SfTouchCtl *find_ctl(const SfTouchLayout *l, int kind, unsigned bit)
{
    int i;
    for (i = 0; i < l->count; i++) {
        if (l->ctl[i].kind == kind && l->ctl[i].bit == bit) {
            return &l->ctl[i];
        }
    }
    return NULL;
}

static void test_clamping(void)
{
    SfTouchLayout l;

    expect(nearf(sf_touch_clamp_scale(-1.0f), SF_TOUCH_SCALE_MIN), "scale clamps negative to min");
    expect(nearf(sf_touch_clamp_scale(0.59f), SF_TOUCH_SCALE_MIN), "scale clamps below min");
    expect(nearf(sf_touch_clamp_scale(0.6f), 0.6f), "scale keeps min boundary");
    expect(nearf(sf_touch_clamp_scale(1.0f), 1.0f), "scale keeps default");
    expect(nearf(sf_touch_clamp_scale(1.5f), 1.5f), "scale keeps max boundary");
    expect(nearf(sf_touch_clamp_scale(2.5f), SF_TOUCH_SCALE_MAX), "scale clamps above max");
    expect(nearf(sf_touch_clamp_scale(NAN), 1.0f), "scale resets NaN to default");

    expect(nearf(sf_touch_clamp_alpha(0.0f), SF_TOUCH_ALPHA_MIN), "alpha clamps zero to min");
    expect(nearf(sf_touch_clamp_alpha(0.14f), SF_TOUCH_ALPHA_MIN), "alpha clamps below min");
    expect(nearf(sf_touch_clamp_alpha(0.15f), 0.15f), "alpha keeps min boundary");
    expect(nearf(sf_touch_clamp_alpha(0.55f), 0.55f), "alpha keeps in-range value");
    expect(nearf(sf_touch_clamp_alpha(1.0f), 1.0f), "alpha keeps max boundary");
    expect(nearf(sf_touch_clamp_alpha(1.8f), SF_TOUCH_ALPHA_MAX), "alpha clamps above max");
    expect(nearf(sf_touch_clamp_alpha(NAN), 1.0f), "alpha resets NaN to default");

    sf_touch_compute_layout(&l, 1280, 720, 0.1f, 1);
    expect(nearf(l.scale, SF_TOUCH_SCALE_MIN), "layout clamps low scale");
    sf_touch_compute_layout(&l, 1280, 720, 5.0f, 1);
    expect(nearf(l.scale, SF_TOUCH_SCALE_MAX), "layout clamps high scale");
}

static void check_bounds(const SfTouchLayout *l, const char *label)
{
    int i;
    int ok = 1;
    for (i = 0; i < l->count; i++) {
        const SfTouchCtl *c = &l->ctl[i];
        if (c->x <= 0.f || c->x >= (float)l->w || c->y <= 0.f || c->y >= (float)l->h || c->r <= 0.f) {
            ok = 0;
        }
    }
    expect(ok, label);
}

static void test_landscape_layout(void)
{
    SfTouchLayout l;
    SfTouchLayout l_scaled;
    SfTouchLayout l_nolr;
    const SfTouchCtl *dpad;
    const SfTouchCtl *btn_x;
    const SfTouchCtl *btn_start;
    const SfTouchCtl *btn_back;
    const SfTouchCtl *btn_l;
    const SfTouchCtl *btn_r;
    const SfTouchCtl *dpad_scaled;

    sf_touch_compute_layout(&l, 1920, 1080, 1.0f, 1);
    expect(l.count == 11, "landscape with L/R has 11 controls");
    check_bounds(&l, "landscape controls stay inside window");

    dpad = find_ctl(&l, SF_TOUCH_CTL_DPAD, 0);
    btn_x = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_X);
    btn_start = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_START);
    btn_back = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_BACK);
    btn_l = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_L);
    btn_r = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_R);

    expect(dpad != NULL && dpad->x < 960.f, "landscape d-pad sits on left");
    expect(btn_x != NULL && btn_x->x > 960.f, "landscape face buttons sit on right");
    expect(btn_back != NULL && btn_back->x < 960.f && btn_back->y < dpad->y, "landscape back sits above d-pad");
    expect(btn_start != NULL && btn_start->x > 960.f && btn_start->y < btn_x->y,
           "landscape start sits above face buttons");
    expect(btn_l != NULL && btn_l->x < 960.f && btn_l->y > btn_back->y && btn_l->y < dpad->y,
           "landscape L sits between back and d-pad");
    expect(btn_r != NULL && btn_r->x > 960.f && btn_r->y > btn_start->y && btn_r->y < btn_x->y,
           "landscape R sits between start and face buttons");

    sf_touch_compute_layout(&l_scaled, 1920, 1080, 1.25f, 1);
    dpad_scaled = find_ctl(&l_scaled, SF_TOUCH_CTL_DPAD, 0);
    expect(dpad_scaled != NULL && nearf(dpad_scaled->r, dpad->r * 1.25f), "landscape scale adjusts control radius");

    sf_touch_compute_layout(&l_nolr, 1920, 1080, 1.0f, 0);
    expect(l_nolr.count == 9, "landscape without L/R has 9 controls");
    expect(find_ctl(&l_nolr, SF_TOUCH_CTL_BUTTON, TOUCH_L) == NULL &&
               find_ctl(&l_nolr, SF_TOUCH_CTL_BUTTON, TOUCH_R) == NULL,
           "landscape omits L and R when disabled");

    sf_touch_compute_layout(&l, 0, 720, 1.0f, 1);
    expect(l.count == 0, "zero width yields empty layout");
    sf_touch_compute_layout(&l, 1280, -1, 1.0f, 1);
    expect(l.count == 0, "negative height yields empty layout");
}

static void test_portrait_layout(void)
{
    SfTouchLayout l;
    SfTouchLayout l_nolr;
    const SfTouchCtl *dpad;
    const SfTouchCtl *btn_a;
    const SfTouchCtl *btn_l;
    const SfTouchCtl *btn_r;
    float game_bottom;
    int i;
    int below_game = 1;

    sf_touch_compute_layout(&l, 1080, 1920, 1.0f, 1);
    expect(l.count == 11, "portrait with L/R has 11 controls");
    check_bounds(&l, "portrait controls stay inside window");

    game_bottom = 1920.f / 2.f + (1080.f * 3.f / 4.f) / 2.f;
    for (i = 0; i < l.count; i++) {
        if (l.ctl[i].y <= game_bottom) {
            below_game = 0;
        }
    }
    expect(below_game, "portrait controls sit below 4:3 game area");

    dpad = find_ctl(&l, SF_TOUCH_CTL_DPAD, 0);
    btn_a = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_A);
    btn_l = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_L);
    btn_r = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_R);
    expect(dpad != NULL && dpad->x < 540.f, "portrait d-pad sits on left");
    expect(btn_a != NULL && btn_a->x > 540.f, "portrait face buttons sit on right");
    expect(btn_l != NULL && btn_r != NULL && btn_l->x < btn_r->x, "portrait places L left of R");

    sf_touch_compute_layout(&l_nolr, 600, 800, 1.0f, 0);
    expect(l_nolr.count == 9, "portrait without L/R has 9 controls");
    check_bounds(&l_nolr, "narrow portrait controls stay inside window");
}

static void check_dpad_for_layout(const SfTouchLayout *l, const char *prefix)
{
    const SfTouchCtl *d = find_ctl(l, SF_TOUCH_CTL_DPAD, 0);
    float s;
    float diag;
    char msg[96];

    expect(d != NULL, prefix);
    if (!d) {
        return;
    }
    s = d->r * 0.65f;
    diag = d->r * 0.50f;

    snprintf(msg, sizeof msg, "%s center deadzone", prefix);
    expect(sf_touch_hit_test(l, d->x, d->y) == 0, msg);

    snprintf(msg, sizeof msg, "%s inner deadzone", prefix);
    expect(sf_touch_hit_test(l, d->x + d->r * 0.12f, d->y) == 0, msg);

    snprintf(msg, sizeof msg, "%s outside outer limit", prefix);
    expect(sf_touch_hit_test(l, d->x, d->y + d->r * 1.45f) == 0, msg);

    snprintf(msg, sizeof msg, "%s cardinal up", prefix);
    expect(sf_touch_hit_test(l, d->x, d->y - s) == TOUCH_UP, msg);

    snprintf(msg, sizeof msg, "%s cardinal down", prefix);
    expect(sf_touch_hit_test(l, d->x, d->y + s) == TOUCH_DOWN, msg);

    snprintf(msg, sizeof msg, "%s cardinal left", prefix);
    expect(sf_touch_hit_test(l, d->x - s, d->y) == TOUCH_LEFT, msg);

    snprintf(msg, sizeof msg, "%s cardinal right", prefix);
    expect(sf_touch_hit_test(l, d->x + s, d->y) == TOUCH_RIGHT, msg);

    snprintf(msg, sizeof msg, "%s diagonal up-left", prefix);
    expect(sf_touch_hit_test(l, d->x - diag, d->y - diag) == (TOUCH_UP | TOUCH_LEFT), msg);

    snprintf(msg, sizeof msg, "%s diagonal up-right", prefix);
    expect(sf_touch_hit_test(l, d->x + diag, d->y - diag) == (TOUCH_UP | TOUCH_RIGHT), msg);

    snprintf(msg, sizeof msg, "%s diagonal down-left", prefix);
    expect(sf_touch_hit_test(l, d->x - diag, d->y + diag) == (TOUCH_DOWN | TOUCH_LEFT), msg);

    snprintf(msg, sizeof msg, "%s diagonal down-right", prefix);
    expect(sf_touch_hit_test(l, d->x + diag, d->y + diag) == (TOUCH_DOWN | TOUCH_RIGHT), msg);
}

static void test_dpad_8way(void)
{
    SfTouchLayout land;
    SfTouchLayout port;
    sf_touch_compute_layout(&land, 1920, 1080, 1.0f, 1);
    sf_touch_compute_layout(&port, 1080, 1920, 1.0f, 1);
    check_dpad_for_layout(&land, "landscape d-pad");
    check_dpad_for_layout(&port, "portrait d-pad");
}

static void check_all_buttons(const SfTouchLayout *l, const char *prefix)
{
    static const unsigned bits[10] = {
        TOUCH_A, TOUCH_B, TOUCH_X, TOUCH_Y, TOUCH_BLACK, TOUCH_WHITE, TOUCH_L, TOUCH_R, TOUCH_START, TOUCH_BACK,
    };
    int i;
    char msg[96];

    for (i = 0; i < 10; i++) {
        const SfTouchCtl *c = find_ctl(l, SF_TOUCH_CTL_BUTTON, bits[i]);
        snprintf(msg, sizeof msg, "%s button %s center hit", prefix, c ? c->label : "?");
        expect(c != NULL && sf_touch_hit_test(l, c->x, c->y) == bits[i], msg);
        if (c) {
            snprintf(msg, sizeof msg, "%s button %s rim hit", prefix, c->label);
            expect((sf_touch_hit_test(l, c->x + c->r * 1.15f, c->y) & bits[i]) != 0, msg);
        }
    }
}

static void test_buttons_hit(void)
{
    SfTouchLayout land;
    SfTouchLayout port;
    SfTouchLayout small_port;
    SfTouchLayout nolr;
    const SfTouchCtl *btn_l;
    const SfTouchCtl *btn_r;

    sf_touch_compute_layout(&land, 1920, 1080, 1.0f, 1);
    sf_touch_compute_layout(&port, 1080, 1920, 1.0f, 1);
    sf_touch_compute_layout(&small_port, 600, 800, 1.0f, 1);

    check_all_buttons(&land, "landscape");
    check_all_buttons(&port, "portrait");
    check_all_buttons(&small_port, "small portrait");

    expect(sf_touch_hit_test(&land, 960.f, 540.f) == 0, "center of landscape game screen hits nothing");
    expect(sf_touch_hit_test(&port, 540.f, 540.f) == 0, "center of portrait game screen hits nothing");
    expect(sf_touch_hit_test(NULL, 100.f, 100.f) == 0, "null layout hit test returns 0");

    btn_l = find_ctl(&land, SF_TOUCH_CTL_BUTTON, TOUCH_L);
    btn_r = find_ctl(&land, SF_TOUCH_CTL_BUTTON, TOUCH_R);
    sf_touch_compute_layout(&nolr, 1920, 1080, 1.0f, 0);
    expect(btn_l != NULL && sf_touch_hit_test(&nolr, btn_l->x, btn_l->y) == 0, "disabled L position hits nothing");
    expect(btn_r != NULL && sf_touch_hit_test(&nolr, btn_r->x, btn_r->y) == 0, "disabled R position hits nothing");
}

static void test_haptic_rising_edge(void)
{
    expect(sf_touch_rising_edge(0, TOUCH_A) == TOUCH_A, "new press sets rising edge bit");
    expect(sf_touch_rising_edge(TOUCH_A, TOUCH_A) == 0, "held button produces no rising edge");
    expect(sf_touch_rising_edge(TOUCH_A, TOUCH_A | TOUCH_L) == TOUCH_L, "second button while holding triggers new edge");
    expect(sf_touch_rising_edge(TOUCH_A | TOUCH_L, TOUCH_A) == 0, "releasing button produces no rising edge");
    expect(sf_touch_rising_edge(TOUCH_A, 0) == 0, "releasing all buttons produces no rising edge");

    expect(sf_touch_should_haptic(0, TOUCH_A, 0) == 0, "disabled haptics suppresses pulse");
    expect(sf_touch_should_haptic(0, TOUCH_A, 1) == 1, "enabled haptics fires on new press");
    expect(sf_touch_should_haptic(TOUCH_A, TOUCH_A, 1) == 0, "enabled haptics skips sustained hold");
    expect(sf_touch_should_haptic(TOUCH_A, TOUCH_A | TOUCH_R, 1) == 1, "enabled haptics fires on chorded new press");
    expect(sf_touch_should_haptic(TOUCH_A | TOUCH_R, TOUCH_R, 1) == 0, "enabled haptics skips release");
    expect(sf_touch_should_haptic(0, 0, 1) == 0, "idle touch does not vibrate");
}

static void test_macros_and_rescue(void)
{
    SfTouchLayout l;
    const SfTouchCtl *b3p;
    const SfTouchCtl *b3k;
    const SfTouchCtl *bth;
    const SfTouchCtl *boh;
    SfTouchRescue r = { 0, 0 };

    sf_touch_compute_layout_ex(&l, 1920, 1080, 1.0f, 1, SF_TOUCH_MACROS_ALL);
    expect(l.count == 15, "landscape with L/R and ALL macros has 15 controls");
    check_bounds(&l, "landscape macro controls stay inside window");
    b3p = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_X | TOUCH_Y | TOUCH_WHITE);
    b3k = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_A | TOUCH_B | TOUCH_BLACK);
    bth = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_X | TOUCH_A);
    boh = find_ctl(&l, SF_TOUCH_CTL_BUTTON, TOUCH_Y | TOUCH_B);
    expect(b3p != NULL && sf_touch_hit_test(&l, b3p->x, b3p->y) == (TOUCH_X | TOUCH_Y | TOUCH_WHITE),
           "3P macro hits X|Y|WHITE");
    expect(b3k != NULL && sf_touch_hit_test(&l, b3k->x, b3k->y) == (TOUCH_A | TOUCH_B | TOUCH_BLACK),
           "3K macro hits A|B|BLACK");
    expect(bth != NULL && sf_touch_hit_test(&l, bth->x, bth->y) == (TOUCH_X | TOUCH_A), "TH macro hits X|A");
    expect(boh != NULL && sf_touch_hit_test(&l, boh->x, boh->y) == (TOUCH_Y | TOUCH_B), "OH macro hits Y|B");

    sf_touch_compute_layout_ex(&l, 1080, 1920, 1.0f, 1, SF_TOUCH_MACROS_EX);
    expect(l.count == 13, "portrait with L/R and EX macros has 13 controls");
    check_bounds(&l, "portrait macro controls stay inside window");

    /* 3-finger rescue state machine */
    expect(sf_touch_rescue_tick(&r, 2, 100, 1200) == 0, "2 fingers never triggers rescue");
    expect(sf_touch_rescue_tick(&r, 3, 500, 1200) == 0, "3 fingers starts timer");
    expect(sf_touch_rescue_tick(&r, 3, 1699, 1200) == 0, "3 fingers below threshold does not trigger");
    expect(sf_touch_rescue_tick(&r, 3, 1700, 1200) == 1, "3 fingers at threshold triggers once");
    expect(sf_touch_rescue_tick(&r, 3, 2500, 1200) == 0, "continued hold does not re-trigger");
    expect(sf_touch_rescue_tick(&r, 1, 2600, 1200) == 0, "lifting fingers resets rescue");
    expect(sf_touch_rescue_tick(&r, 3, 3000, 1200) == 0, "new 3-finger hold restarts timer");
    expect(sf_touch_rescue_tick(&r, 3, 4200, 1200) == 1, "new 3-finger hold triggers again");
}

int main(void)
{
    test_clamping();
    test_landscape_layout();
    test_portrait_layout();
    test_dpad_8way();
    test_buttons_hit();
    test_haptic_rising_edge();
    test_macros_and_rescue();
    return g_fail ? 1 : 0;
}
