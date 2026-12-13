#ifndef SF_PORT_TOUCH_H
#define SF_PORT_TOUCH_H

#include <stdint.h>

/* On-screen controls for a phone (src/port/touch.c). */

enum {
    TOUCH_UP = 1 << 0,
    TOUCH_DOWN = 1 << 1,
    TOUCH_LEFT = 1 << 2,
    TOUCH_RIGHT = 1 << 3,
    TOUCH_START = 1 << 4,
    TOUCH_BACK = 1 << 5,
    TOUCH_A = 1 << 6,
    TOUCH_B = 1 << 7,
    TOUCH_X = 1 << 8,
    TOUCH_Y = 1 << 9,
    TOUCH_BLACK = 1 << 10,
    TOUCH_WHITE = 1 << 11,
    TOUCH_L = 1 << 12,
    TOUCH_R = 1 << 13,
};

#define SF_TOUCH_SCALE_MIN 0.6f
#define SF_TOUCH_SCALE_MAX 1.5f
#define SF_TOUCH_ALPHA_MIN 0.15f
#define SF_TOUCH_ALPHA_MAX 1.0f
#define SF_TOUCH_MAX_CTLS 16

enum {
    SF_TOUCH_MODE_AUTO = 0,
    SF_TOUCH_MODE_ON = 1,
    SF_TOUCH_MODE_OFF = 2,
};

enum {
    SF_TOUCH_MACROS_OFF = 0,
    SF_TOUCH_MACROS_EX = 1,
    SF_TOUCH_MACROS_TECH = 2,
    SF_TOUCH_MACROS_ALL = 3,
};

typedef struct SfTouchRescue {
    uint64_t hold_start_ms;
    int triggered;
} SfTouchRescue;

enum {
    SF_TOUCH_CTL_DPAD = 0,
    SF_TOUCH_CTL_BUTTON = 1,
};

typedef struct SfTouchCtl {
    int kind;
    unsigned bit; /* TOUCH_* */
    const char *label;
    uint8_t rgb[3];
    float x;
    float y;
    float r; /* in window pixels */
} SfTouchCtl;

typedef struct SfTouchLayout {
    int w;
    int h;
    float scale;
    int include_lr;
    int macros;
    int count;
    SfTouchCtl ctl[SF_TOUCH_MAX_CTLS];
} SfTouchLayout;

/* Pure layout, clamp, hit-test, rescue, and haptic edge helpers (no SDL dependency). */
float sf_touch_clamp_scale(float scale);
float sf_touch_clamp_alpha(float alpha);
void sf_touch_compute_layout(SfTouchLayout *out, int w, int h, float scale, int include_lr);
void sf_touch_compute_layout_ex(SfTouchLayout *out, int w, int h, float scale, int include_lr, int macros);
unsigned sf_touch_hit_test(const SfTouchLayout *layout, float x, float y);
unsigned sf_touch_rising_edge(unsigned prev_held, unsigned now_held);
int sf_touch_should_haptic(unsigned prev_held, unsigned now_held, int enabled);
int sf_touch_rescue_tick(SfTouchRescue *r, int finger_count, uint64_t now_ms, uint64_t threshold_ms);

/* What the fingers hold now (TOUCH_*); 0 when the controls are off or hidden. */
unsigned sf_touch_read(void);

/* Once a frame, before it is drawn: the controls' picture into the list. */
void sf_touch_frame(void);

/* Shared overlay state & drawing into caller-owned half-resolution RGBA buffer. */
int sf_touch_overlay_state(uint32_t *sig_out);
void sf_touch_overlay_draw(uint8_t *rgba, int pic_w, int pic_h);

/* SCREEN ADJUST's TOUCH PAD (AUTO on Android by default, never elsewhere). */
int sf_touch_mode(void);
void sf_touch_set_mode(int mode);
int sf_touch_on(void);
void sf_touch_set_on(int on);

/* Auto-hide when a physical gamepad is connected (SF_TOUCH_AUTOHIDE=0|1, on by default). */
int sf_touch_auto_hide(void);
void sf_touch_set_auto_hide(int on);

/* Touch customization settings persisted in config/host.sqlite. */
float sf_touch_scale(void);
void sf_touch_set_scale(float scale);
float sf_touch_alpha(void);
void sf_touch_set_alpha(float alpha);
int sf_touch_haptics(void);
void sf_touch_set_haptics(int on);
int sf_touch_lr(void);
void sf_touch_set_lr(int on);
int sf_touch_macros(void);
void sf_touch_set_macros(int macros);
void sf_touch_save_settings(void);
void sf_touch_reset_defaults(void);

#endif
