#ifndef SF_PORT_HUD_H
#define SF_PORT_HUD_H

#include <stddef.h>
#include <stdint.h>

/* Performance HUD, offline input history, and unified overlay composition (src/port/hud.c). */

enum {
    SF_HUD_OFF = 0,
    SF_HUD_FPS = 1,
    SF_HUD_FPS_NET = 2,
};

enum {
    SF_INHIST_MAX = 12,
    SF_INHIST_UP = 1 << 0,
    SF_INHIST_DOWN = 1 << 1,
    SF_INHIST_LEFT = 1 << 2,
    SF_INHIST_RIGHT = 1 << 3,
};

enum {
    SF_INHIST_LP = 1 << 0,
    SF_INHIST_MP = 1 << 1,
    SF_INHIST_HP = 1 << 2,
    SF_INHIST_LK = 1 << 3,
    SF_INHIST_MK = 1 << 4,
    SF_INHIST_HK = 1 << 5,
};

typedef struct SfFpsMeter {
    uint64_t last_ns;
    double ema_dt_s;
    double fps;
    uint64_t last_pub_ns;
    double pub_fps;
} SfFpsMeter;

typedef struct SfInputHistEntry {
    uint8_t dir;
    uint8_t btns;
    uint16_t frames;
} SfInputHistEntry;

typedef struct SfInputHistory {
    SfInputHistEntry items[SF_INHIST_MAX];
    int count;
} SfInputHistory;

/* Pure testable FPS, netplay delay, and input history helpers (no SDL dependency). */
void sf_fps_meter_tick(SfFpsMeter *m, uint64_t now_ns);
int sf_hud_format_perf(char *out, size_t n, int mode, double fps, int net_active, int rtt_ms, int delay, int rollbacks);
int sf_net_suggested_delay(int rtt_ms);

void sf_inhist_push(SfInputHistory *h, uint8_t dir, uint8_t btns);
int sf_inhist_format_entry(const SfInputHistEntry *e, char *out, size_t n);

#ifndef SF_HUD_PURE_TEST
int sf_hud_mode(void);
void sf_hud_set_mode(int mode);
int sf_hud_cycle(void);

int sf_hud_inhist_on(void);
void sf_hud_set_inhist(int on);
void sf_hud_reset_defaults(void);

void sf_hud_toast(const char *msg, uint32_t ms);
void sf_hud_tick_frame(uint64_t now_ns);
void sf_hud_inhist_record_sw(uint32_t sw);
void sf_hud_shutdown(void);

/* Composites touch controls, perf HUD, input history, and toast into SfDrawList's overlay. */
void sf_overlay_frame(void);
#endif

#endif
