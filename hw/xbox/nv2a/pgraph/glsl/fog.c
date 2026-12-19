/*
 * Geforce NV2A PGRAPH GLSL Shader Generator
 *
 * Copyright (c) 2015 espes
 * Copyright (c) 2015 Jannik Vogel
 * Copyright (c) 2020-2025 Matt Borgerson
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "fog.h"

void pgraph_glsl_append_fog_factor(bool fog_enable, enum VshFogMode fog_mode,
                                   MString *out)
{
    if (!fog_enable) {
        mstring_append(out, "float fogFactor = 1.0;\n");
        return;
    }

    float infinite_fogdistance_result = 0.0f;
    float nan_fogfactor_result = 0.0f;

    mstring_append(out, "float fogDistance = vtxFog;\n");

    switch (fog_mode) {
    case FOG_MODE_LINEAR:
    case FOG_MODE_LINEAR_ABS:
        /* f = (end - d) / (end - start)
         *    fogParam.y = -1 / (end - start)
         *    fogParam.x = 1 - end * fogParam.y;
         */
        infinite_fogdistance_result = 1.0f;
        nan_fogfactor_result = 1.0f;
        if (fog_mode == FOG_MODE_LINEAR_ABS) {
            mstring_append(out, "fogDistance = abs(fogDistance);\n");
        }
        mstring_append(
            out, "float fogFactor = fogParam.x + fogDistance * fogParam.y;\n"
                 "fogFactor -= 1.0;\n");
        break;
    case FOG_MODE_EXP:
    case FOG_MODE_EXP_ABS:
        /* f = 1 / (e^(d * density))
         *    fogParam.y = -density / (2 * ln(256))
         *    fogParam.x = 1.5
         */
        if (fog_mode == FOG_MODE_EXP) {
            infinite_fogdistance_result = 1.0f;
            nan_fogfactor_result = 1.0f;
        }
        if (fog_mode == FOG_MODE_EXP_ABS) {
            /* EXP_ABS uses 0.0 for exceptional values on hardware. */
            mstring_append(out, "fogDistance = abs(fogDistance);\n");
        }
        mstring_append(out, "float fogFactor = fogParam.x + exp2(fogDistance * "
                            "fogParam.y * 16.0);\n"
                            "fogFactor -= 1.5;\n");
        break;
    case FOG_MODE_EXP2:
    case FOG_MODE_EXP2_ABS:
        /* f = 1 / (e^((d * density)^2))
         *    fogParam.y = -density / (2 * sqrt(ln(256)))
         *    fogParam.x = 1.5
         */
        if (fog_mode == FOG_MODE_EXP2_ABS) {
            mstring_append(out, "fogDistance = abs(fogDistance);\n");
        }
        mstring_append(out, "float fogFactor = fogParam.x + exp2(-fogDistance "
                            "* fogDistance * fogParam.y * fogParam.y * 32.0);\n"
                            "fogFactor -= 1.5;\n");
        break;
    default:
        assert(!"Invalid fog mode");
        break;
    }

    mstring_append_fmt(out,
                       "if (isinf(fogDistance)) {\n"
                       "  fogFactor = %f;\n"
                       "}\n"
                       "fogFactor = isnan(fogFactor) ? %f : fogFactor;\n",
                       infinite_fogdistance_result, nan_fogfactor_result);
}
