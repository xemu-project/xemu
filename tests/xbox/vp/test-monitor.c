/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/xbox/mcpx/apu/vp/monitor.h"

static const int speaker_bins[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };

static void check_frame(const float out[NUM_SAMPLES_PER_FRAME][2], float left,
                        float right)
{
    for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
        g_assert_cmpfloat_with_epsilon(out[i][0], left, 1e-6f);
        g_assert_cmpfloat_with_epsilon(out[i][1], right, 1e-6f);
    }
}

static void test_stereo(void)
{
    float samples[NUM_SAMPLES_PER_FRAME][2];
    float out[NUM_SAMPLES_PER_FRAME][2] = { 0 };
    float gains[8] = { 0.5f, 0.25f };
    for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
        samples[i][0] = 0.25f;
        samples[i][1] = -0.5f;
    }
    vp_monitor_mix(out, samples, 2, false, speaker_bins, gains);
    check_frame(out, 0.125f, -0.125f);
}

static void test_mono_pan(void)
{
    float samples[NUM_SAMPLES_PER_FRAME][2];
    float gains[8] = { 0.25f, 0.75f };
    /* Speaker assignment is independent of the send slot. */
    int bins[8] = { 1, 0, 2, 3, 4, 5, 6, 7 };
    for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
        samples[i][0] = samples[i][1] = 0.5f;
    }
    float out[NUM_SAMPLES_PER_FRAME][2] = { 0 };
    vp_monitor_mix(out, samples, 1, false, bins, gains);
    check_frame(out, 0.375f, 0.125f);

    memset(out, 0, sizeof(out));
    gains[0] = 0.0f;
    vp_monitor_mix(out, samples, 1, false, bins, gains);
    check_frame(out, 0.375f, 0.0f);
}

static void test_surround(void)
{
    /* Linked six-channel buffers use three stereo voices. Test each
     * speaker separately, including the center in voice 2's left input. */
    static const float expected[6][2] = {
        { 1.0f, 0.0f }, { 0.0f, 1.0f },      { M_SQRT1_2, M_SQRT1_2 },
        { 0.5f, 0.5f }, { M_SQRT1_2, 0.0f }, { 0.0f, M_SQRT1_2 },
    };
    for (int speaker = 0; speaker < 6; speaker++) {
        float samples[NUM_SAMPLES_PER_FRAME][2] = { 0 };
        float out[NUM_SAMPLES_PER_FRAME][2] = { 0 };
        float gains[8] = { 0 };
        int first = speaker & ~1;
        gains[first] = gains[first + 1] = 1.0f;
        for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
            samples[i][speaker % 2] = 1.0f;
        }
        vp_monitor_mix(out, samples, 2, false, speaker_bins, gains);
        check_frame(out, expected[speaker][0], expected[speaker][1]);
    }
}

static void test_duplicate_sends(void)
{
    float samples[NUM_SAMPLES_PER_FRAME][2];
    float out[NUM_SAMPLES_PER_FRAME][2] = { 0 };
    int bins[8] = { 0, 0, 1, 1, 4, 5, 6, 7 };
    float gains[8] = { 0.25f, 0.5f, 0.5f, 0.25f, 0.5f, 0.5f, 1.0f };
    for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
        samples[i][0] = samples[i][1] = 0.5f;
        out[i][0] = out[i][1] = 0.125f;
    }
    vp_monitor_mix(out, samples, 1, false, bins, gains);
    check_frame(out, 0.375f, 0.375f);
}

static void test_fallback(void)
{
    float samples[NUM_SAMPLES_PER_FRAME][2];
    int bins[8] = { 8, 9, 10, 11, 12, 13, 14, 15 };
    float gains[8] = { 0.25f, 0.5f };
    for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
        samples[i][0] = 0.5f;
        samples[i][1] = -0.25f;
    }
    float out[NUM_SAMPLES_PER_FRAME][2] = { 0 };
    vp_monitor_mix(out, samples, 2, false, bins, gains);
    check_frame(out, 0.25f, -0.125f);

    memset(out, 0, sizeof(out));
    vp_monitor_mix(out, samples, 1, true, speaker_bins, gains);
    check_frame(out, 0.25f, -0.125f);

    memset(out, 0, sizeof(out));
    memset(gains, 0, sizeof(gains));
    vp_monitor_mix(out, samples, 1, false, speaker_bins, gains);
    check_frame(out, 0.0f, 0.0f);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/vp-monitor/stereo", test_stereo);
    g_test_add_func("/vp-monitor/mono-pan", test_mono_pan);
    g_test_add_func("/vp-monitor/surround", test_surround);
    g_test_add_func("/vp-monitor/duplicate-sends", test_duplicate_sends);
    g_test_add_func("/vp-monitor/fallback", test_fallback);
    return g_test_run();
}
