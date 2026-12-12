/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef HW_XBOX_MCPX_APU_VP_MONITOR_H
#define HW_XBOX_MCPX_APU_VP_MONITOR_H

#include <math.h>
#include <stdbool.h>
#include "hw/xbox/mcpx/apu/apu_regs.h"

/*
 * DirectSound's speaker mixbins are FL, FR, FC, LFE, BL, BR (0..5).
 * The VP-only monitor approximates their stereo downmix; the DSP path
 * executes the game's actual mixing program instead. Keep the loudest
 * send per input/output pair so duplicate sends do not amplify a voice.
 * HRTF and effects-only voices retain the dry stereo monitor fallback.
 */
static inline void vp_monitor_mix(float out[NUM_SAMPLES_PER_FRAME][2],
                                  const float samples[NUM_SAMPLES_PER_FRAME][2],
                                  unsigned int channels, bool spatial,
                                  const int bins[8], const float gains[8])
{
    static const float speakers[6][2] = {
        { 1.0f, 0.0f }, { 0.0f, 1.0f },      { M_SQRT1_2, M_SQRT1_2 },
        { 0.5f, 0.5f }, { M_SQRT1_2, 0.0f }, { 0.0f, M_SQRT1_2 },
    };
    float matrix[2][2] = { 0 };
    float fallback = 0.0f;
    bool routed = false;

    for (int b = 0; b < 8; b++) {
        fallback = fmaxf(fallback, gains[b]);
        if (spatial || bins[b] >= 6 || gains[b] == 0.0f) {
            continue;
        }
        routed = true;
        unsigned int ch = b % channels;
        for (int ear = 0; ear < 2; ear++) {
            matrix[ch][ear] =
                fmaxf(matrix[ch][ear], gains[b] * speakers[bins[b]][ear]);
        }
    }
    if (!routed) {
        matrix[0][0] = matrix[1][1] = fallback;
    }

    for (int i = 0; i < NUM_SAMPLES_PER_FRAME; i++) {
        for (int ear = 0; ear < 2; ear++) {
            out[i][ear] +=
                samples[i][0] * matrix[0][ear] + samples[i][1] * matrix[1][ear];
        }
    }
}

#endif
