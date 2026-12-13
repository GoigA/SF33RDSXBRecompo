#include "port/hud.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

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

static void test_fps_meter(void)
{
    SfFpsMeter m;
    uint64_t t = 1000000000ULL;
    const uint64_t frame_ns = 16778667ULL; /* ~59.6 Hz */
    int i;

    memset(&m, 0, sizeof m);
    sf_fps_meter_tick(&m, t);
    expect(m.fps == 0.0 && m.pub_fps == 0.0, "first tick initializes baseline");

    for (i = 0; i < 30; i++) {
        t += frame_ns;
        sf_fps_meter_tick(&m, t);
    }
    expect(fabs(m.fps - 59.6) < 0.2, "steady 59.6 Hz converges to ~59.6 FPS");
    expect(fabs(m.pub_fps - 59.6) < 0.2, "published FPS updates after 250ms cadence");

    /* Long pause (> 250ms) should be ignored without tanking the EMA */
    t += 5000000000ULL;
    sf_fps_meter_tick(&m, t);
    expect(fabs(m.fps - 59.6) < 0.2, "long pause is ignored by EMA");
}

static void test_perf_format(void)
{
    char buf[64];
    int n;

    n = sf_hud_format_perf(buf, sizeof buf, SF_HUD_OFF, 59.6, 0, 0, 0, 0);
    expect(n == 0 && buf[0] == 0, "OFF mode produces empty string");

    n = sf_hud_format_perf(buf, sizeof buf, SF_HUD_FPS, 59.6, 1, 28, 2, 1);
    expect(n > 0 && strcmp(buf, " 59.6 FPS") == 0, "FPS mode formats fixed-width FPS");

    n = sf_hud_format_perf(buf, sizeof buf, SF_HUD_FPS_NET, 59.6, 1, 28, 2, 3);
    expect(n > 0 && strcmp(buf, " 59.6 FPS   28MS  D2  RB3") == 0, "FPS+NET online includes RTT, delay, and rollbacks");

    n = sf_hud_format_perf(buf, sizeof buf, SF_HUD_FPS_NET, 59.6, 1, 0, 1, 0);
    expect(n > 0 && strcmp(buf, " 59.6 FPS  LAN  D1  RB0") == 0, "FPS+NET with 0 RTT shows LAN");

    n = sf_hud_format_perf(buf, sizeof buf, SF_HUD_FPS_NET, 59.6, 0, 28, 2, 3);
    expect(n > 0 && strcmp(buf, " 59.6 FPS") == 0, "FPS+NET offline omits net telemetry");
}

static void test_suggested_delay(void)
{
    expect(sf_net_suggested_delay(0) == 2, "0ms RTT defaults to 2F");
    expect(sf_net_suggested_delay(18) == 1, "18ms RTT suggests 1F");
    expect(sf_net_suggested_delay(45) == 2, "45ms RTT suggests 2F");
    expect(sf_net_suggested_delay(80) == 3, "80ms RTT suggests 3F");
    expect(sf_net_suggested_delay(115) == 4, "115ms RTT suggests 4F");
    expect(sf_net_suggested_delay(150) == 5, "150ms RTT suggests 5F");
    expect(sf_net_suggested_delay(220) == 6, "220ms RTT caps at 6F");
}

static void test_input_history(void)
{
    SfInputHistory h;
    char line[64];
    int i;

    memset(&h, 0, sizeof h);
    sf_inhist_push(&h, 0, 0);
    expect(h.count == 0, "initial neutral input does not add entry");

    /* Opposite directions cancel out */
    sf_inhist_push(&h, SF_INHIST_LEFT | SF_INHIST_RIGHT | SF_INHIST_DOWN, SF_INHIST_LP);
    expect(h.count == 1 && h.items[0].dir == SF_INHIST_DOWN && h.items[0].btns == SF_INHIST_LP && h.items[0].frames == 1,
           "cancels opposite left/right and records down+LP");

    /* Holding identical input increments frame counter */
    sf_inhist_push(&h, SF_INHIST_DOWN, SF_INHIST_LP);
    sf_inhist_push(&h, SF_INHIST_DOWN, SF_INHIST_LP);
    expect(h.count == 1 && h.items[0].frames == 3, "holding identical input increments frame count");

    sf_inhist_format_entry(&h.items[0], line, sizeof line);
    expect(strcmp(line, "D  LP            3") == 0, "formatted history entry aligns direction, buttons, and frames");

    /* Pushing SF_INHIST_MAX + 3 distinct entries caps at SF_INHIST_MAX with newest at index 0 */
    for (i = 0; i < SF_INHIST_MAX + 3; i++) {
        sf_inhist_push(&h, (uint8_t)((i % 2) ? SF_INHIST_RIGHT : SF_INHIST_LEFT), (uint8_t)(1u << (i % 6)));
    }
    expect(h.count == SF_INHIST_MAX, "history caps at SF_INHIST_MAX");
    expect(h.items[0].btns == (uint8_t)(1u << ((SF_INHIST_MAX + 2) % 6)), "newest entry stays at index 0");
}

int main(void)
{
    test_fps_meter();
    test_perf_format();
    test_suggested_delay();
    test_input_history();

    if (g_fail) {
        fprintf(stderr, "%d hud test(s) failed\n", g_fail);
        return 1;
    }
    printf("all hud tests passed\n");
    return 0;
}
