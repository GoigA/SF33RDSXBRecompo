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
#define SF_TOUCH_MAX_CTLS 11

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
    int count;
    SfTouchCtl ctl[SF_TOUCH_MAX_CTLS];
} SfTouchLayout;

/* Pure layout, clamp, hit-test, and haptic edge helpers (no SDL dependency). */
float sf_touch_clamp_scale(float scale);
float sf_touch_clamp_alpha(float alpha);
void sf_touch_compute_layout(SfTouchLayout *out, int w, int h, float scale, int include_lr);
unsigned sf_touch_hit_test(const SfTouchLayout *layout, float x, float y);
unsigned sf_touch_rising_edge(unsigned prev_held, unsigned now_held);
int sf_touch_should_haptic(unsigned prev_held, unsigned now_held, int enabled);

/* What the fingers hold now (TOUCH_*); 0 when the controls are off or hidden. */
unsigned sf_touch_read(void);

/* Once a frame, before it is drawn: the controls' picture into the list. */
void sf_touch_frame(void);

/* SCREEN ADJUST's TOUCH PAD (on by default on Android, never elsewhere). */
int sf_touch_on(void);
void sf_touch_set_on(int on);

/* Auto-hide when a physical gamepad is connected (SF_TOUCH_AUTOHIDE=0|1, on by default). */
int sf_touch_auto_hide(void);
void sf_touch_set_auto_hide(int on);

#endif
