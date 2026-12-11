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
#include "common.h"
#include "vsh-ff.h"

static void append_skinning_code(MString *str, bool mix, unsigned int count,
                                 const char *type, const char *output,
                                 const char *input, const char *matrix,
                                 const char *swizzle)
{
    if (count == 0) {
        mstring_append_fmt(str, "%s %s = (%s * %s0).%s;\n",
                           type, output, input, matrix, swizzle);
    } else {
        mstring_append_fmt(str, "%s %s = %s(0.0);\n", type, output, type);
        if (mix) {
            /* Generated final weight (like GL_WEIGHT_SUM_UNITY_ARB) */
            mstring_append(str, "{\n"
                                "  float weight_i;\n"
                                "  float weight_n = 1.0;\n");
            int i;
            for (i = 0; i < count; i++) {
                if (i < (count - 1)) {
                    char c = "xyzw"[i];
                    mstring_append_fmt(str, "  weight_i = weight.%c;\n"
                                            "  weight_n -= weight_i;\n",
                                       c);
                } else {
                    mstring_append(str, "  weight_i = weight_n;\n");
                }
                mstring_append_fmt(str, "  %s += (%s * %s%d).%s * weight_i;\n",
                                   output, input, matrix, i, swizzle);
            }
            mstring_append(str, "}\n");
        } else {
            /* Individual weights */
            int i;
            for (i = 0; i < count; i++) {
                char c = "xyzw"[i];
                mstring_append_fmt(str, "%s += (%s * %s%d).%s * weight.%c;\n",
                                   output, input, matrix, i, swizzle, c);
            }
        }
    }
}

/* Returns the multiplier applied to a lighting term for the given color
 * material source. */
static const char *vertex_color_factor(enum MaterialColorSource src)
{
    switch (src) {
    case MATERIAL_COLOR_SRC_DIFFUSE:
        return "diffuse.rgb * ";
    case MATERIAL_COLOR_SRC_SPECULAR:
        return "specular.rgb * ";
    case MATERIAL_COLOR_SRC_MATERIAL:
    default:
        return "";
    }
}

void pgraph_glsl_gen_vsh_ff(const VshState *state, MString *header,
                            MString *body)
{
    int i, j;
    const bool two_side = state->fixed_function.light_two_side;

    mstring_append(header,
"#define position      v0\n"
"#define weight        v1\n"
"#define normal        v2.xyz\n"
"#define diffuse       v3\n"
"#define specular      v4\n"
"#define fogCoord      v5.x\n"
"#define pointSize     v6\n"
"#define backDiffuse   v7\n"
"#define backSpecular  v8\n"
"#define texture0      v9\n"
"#define texture1      v10\n"
"#define texture2      v11\n"
"#define texture3      v12\n"
"#define reserved1     v13\n"
"#define reserved2     v14\n"
"#define reserved3     v15\n"
"\n");
    mstring_append(header,
"\n"
GLSL_DEFINE(projectionMat, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_PMAT0))
GLSL_DEFINE(compositeMat, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_CMAT0))
"\n"
GLSL_DEFINE(texPlaneS0, GLSL_C(NV_IGRAPH_XF_XFCTX_TG0MAT + 0))
GLSL_DEFINE(texPlaneT0, GLSL_C(NV_IGRAPH_XF_XFCTX_TG0MAT + 1))
GLSL_DEFINE(texPlaneR0, GLSL_C(NV_IGRAPH_XF_XFCTX_TG0MAT + 2))
GLSL_DEFINE(texPlaneQ0, GLSL_C(NV_IGRAPH_XF_XFCTX_TG0MAT + 3))
"\n"
GLSL_DEFINE(texPlaneS1, GLSL_C(NV_IGRAPH_XF_XFCTX_TG1MAT + 0))
GLSL_DEFINE(texPlaneT1, GLSL_C(NV_IGRAPH_XF_XFCTX_TG1MAT + 1))
GLSL_DEFINE(texPlaneR1, GLSL_C(NV_IGRAPH_XF_XFCTX_TG1MAT + 2))
GLSL_DEFINE(texPlaneQ1, GLSL_C(NV_IGRAPH_XF_XFCTX_TG1MAT + 3))
"\n"
GLSL_DEFINE(texPlaneS2, GLSL_C(NV_IGRAPH_XF_XFCTX_TG2MAT + 0))
GLSL_DEFINE(texPlaneT2, GLSL_C(NV_IGRAPH_XF_XFCTX_TG2MAT + 1))
GLSL_DEFINE(texPlaneR2, GLSL_C(NV_IGRAPH_XF_XFCTX_TG2MAT + 2))
GLSL_DEFINE(texPlaneQ2, GLSL_C(NV_IGRAPH_XF_XFCTX_TG2MAT + 3))
"\n"
GLSL_DEFINE(texPlaneS3, GLSL_C(NV_IGRAPH_XF_XFCTX_TG3MAT + 0))
GLSL_DEFINE(texPlaneT3, GLSL_C(NV_IGRAPH_XF_XFCTX_TG3MAT + 1))
GLSL_DEFINE(texPlaneR3, GLSL_C(NV_IGRAPH_XF_XFCTX_TG3MAT + 2))
GLSL_DEFINE(texPlaneQ3, GLSL_C(NV_IGRAPH_XF_XFCTX_TG3MAT + 3))
"\n"
GLSL_DEFINE(modelViewMat0, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_MMAT0))
GLSL_DEFINE(modelViewMat1, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_MMAT1))
GLSL_DEFINE(modelViewMat2, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_MMAT2))
GLSL_DEFINE(modelViewMat3, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_MMAT3))
"\n"
GLSL_DEFINE(invModelViewMat0, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_IMMAT0))
GLSL_DEFINE(invModelViewMat1, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_IMMAT1))
GLSL_DEFINE(invModelViewMat2, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_IMMAT2))
GLSL_DEFINE(invModelViewMat3, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_IMMAT3))
"\n"
GLSL_DEFINE(eyePosition, GLSL_C(NV_IGRAPH_XF_XFCTX_EYEP))
"\n"
"#define lightAmbientColor(i) "
    "ltctxb[" stringify(NV_IGRAPH_XF_LTCTXB_L0_AMB) " + (i)*6].rgb\n"
"#define lightDiffuseColor(i) "
    "ltctxb[" stringify(NV_IGRAPH_XF_LTCTXB_L0_DIF) " + (i)*6].rgb\n"
"#define lightSpecularColor(i) "
    "ltctxb[" stringify(NV_IGRAPH_XF_LTCTXB_L0_SPC) " + (i)*6].rgb\n"
"#define lightBackAmbientColor(i) "
    "ltctxb[" stringify(NV_IGRAPH_XF_LTCTXB_L0_BAMB) " + (i)*6].rgb\n"
"#define lightBackDiffuseColor(i) "
    "ltctxb[" stringify(NV_IGRAPH_XF_LTCTXB_L0_BDIF) " + (i)*6].rgb\n"
"#define lightBackSpecularColor(i) "
    "ltctxb[" stringify(NV_IGRAPH_XF_LTCTXB_L0_BSPC) " + (i)*6].rgb\n"
"\n"
"#define lightSpotFalloff(i) "
    "ltctxa[" stringify(NV_IGRAPH_XF_LTCTXA_L0_K) " + (i)*2].xyz\n"
"#define lightSpotDirection(i) "
    "ltctxa[" stringify(NV_IGRAPH_XF_LTCTXA_L0_SPT) " + (i)*2]\n"
"\n"
"#define lightLocalRange(i) "
    "ltc1[" stringify(NV_IGRAPH_XF_LTC1_r0) " + (i)].x\n"
"\n"
GLSL_DEFINE(sceneAmbientColor, GLSL_LTCTXA(NV_IGRAPH_XF_LTCTXA_FR_AMB) ".rgb")
GLSL_DEFINE(materialEmissionColor, GLSL_LTCTXA(NV_IGRAPH_XF_LTCTXA_CM_COL) ".rgb")
GLSL_DEFINE(materialAlpha, GLSL_LTCTXA(NV_IGRAPH_XF_LTCTXA_CM_COL) ".a")
GLSL_DEFINE(backSceneAmbientColor, GLSL_LTCTXA(NV_IGRAPH_XF_LTCTXA_BR_AMB) ".rgb")
GLSL_DEFINE(backMaterialEmissionColor, GLSL_LTCTXA(NV_IGRAPH_XF_LTCTXA_BCM_COL) ".rgb")
GLSL_DEFINE(backMaterialAlpha, GLSL_LTCTXA(NV_IGRAPH_XF_LTCTXA_BCM_COL) ".a")
"\n"
);

    unsigned int count;
    bool mix;
    switch (state->fixed_function.skinning) {
    case SKINNING_OFF:
        mix = false; count = 0; break;
    case SKINNING_1WEIGHTS:
        mix = true; count = 2; break;
    case SKINNING_2WEIGHTS2MATRICES:
        mix = false; count = 2; break;
    case SKINNING_2WEIGHTS:
        mix = true; count = 3; break;
    case SKINNING_3WEIGHTS3MATRICES:
        mix = false; count = 3; break;
    case SKINNING_3WEIGHTS:
        mix = true; count = 4; break;
    case SKINNING_4WEIGHTS4MATRICES:
        mix = false; count = 4; break;
    default:
        assert(!"Invalid skinning weight");
        break;
    }
    mstring_append_fmt(body, "/* Skinning mode %d */\n",
                       state->fixed_function.skinning);

    append_skinning_code(body, mix, count, "vec4",
                         "tPosition", "position",
                         "modelViewMat", "xyzw");

    /* If skinning is off the composite matrix already includes the MV matrix */
    mstring_append_fmt(
        body,
        "  oPos = %s * compositeMat;\n"
        "  oPos.w = clampAwayZeroInf(oPos.w);\n"
        "  oPos.xy /= oPos.w;\n"
        "  oPos.xy += c[" stringify(NV_IGRAPH_XF_XFCTX_VPOFF) "].xy;\n"
        "  oPos.xy = roundScreenCoords(oPos.xy);\n"
        "  screenPos = vec4(oPos.xy, oPos.z / oPos.w, oPos.w);\n"
        "  oPos.z = oPos.z / clipRange.y;\n"
        "  oPos.xy = (2.0f * oPos.xy - surfaceSize) / surfaceSize;\n"
        "  oPos.xy *= oPos.w;\n"
        "  if (!full) {\n"
        "    return;\n"
        "  }\n",
        state->fixed_function.skinning == SKINNING_OFF ? "position" :
                                                         "tPosition");

    append_skinning_code(body, mix, count, "vec3",
                         "tNormal", "vec4(normal, 0.0)",
                         "invModelViewMat", "xyz");

    if (state->fixed_function.normalization) {
        mstring_append(body, "tNormal = normalize(tNormal);\n");
    }

    for (i = 0; i < NV2A_MAX_TEXTURES; i++) {
        mstring_append_fmt(body, "/* Texgen for stage %d */\n",
                           i);
        /* Set each component individually */
        /* FIXME: could be nicer if some channels share the same texgen */
        for (j = 0; j < 4; j++) {
            char c = "xyzw"[j];
            char cSuffix = "STRQ"[j];
            switch (state->fixed_function.texgen[i][j]) {
            case TEXGEN_DISABLE:
                mstring_append_fmt(body, "oT%d.%c = texture%d.%c;\n",
                                   i, c, i, c);
                break;
            case TEXGEN_EYE_LINEAR:
                mstring_append_fmt(body, "oT%d.%c = dot(texPlane%c%d, tPosition);\n",
                                   i, c, cSuffix, i);
                break;
            case TEXGEN_OBJECT_LINEAR:
                mstring_append_fmt(body, "oT%d.%c = dot(texPlane%c%d, position);\n",
                                   i, c, cSuffix, i);
                break;
            case TEXGEN_SPHERE_MAP:
                assert(j < 2);  /* Channels S,T only! */
                mstring_append(body, "{\n");
                /* FIXME: u, r and m only have to be calculated once */
                if (state->fixed_function.texgen_infinite_viewer) {
                    mstring_append(body, "  vec3 u = vec3(0.0, 0.0, 1.0);\n");
                } else {
                    mstring_append(body, "  vec3 u = normalize(tPosition.xyz);\n");
                }
                //FIXME: tNormal before or after normalization? Always normalize?
                mstring_append(body, "  vec3 r = reflect(u, tNormal);\n");

                /* FIXME: This would consume 1 division fewer and *might* be
                 *        faster than length:
                 *   // [z=1/(2*x) => z=1/x*0.5]
                 *   vec3 ro = r + vec3(0.0, 0.0, 1.0);
                 *   float m = inversesqrt(dot(ro,ro))*0.5;
                 */

                mstring_append(body, "  float invM = 1.0 / (2.0 * length(r + vec3(0.0, 0.0, 1.0)));\n");
                mstring_append_fmt(body, "  oT%d.%c = r.%c * invM + 0.5;\n",
                                   i, c, c);
                mstring_append(body, "}\n");
                break;
            case TEXGEN_REFLECTION_MAP:
                assert(j < 3); /* Channels S,T,R only! */
                mstring_append(body, "{\n");
                /* FIXME: u and r only have to be calculated once, can share the one from SPHERE_MAP */
                if (state->fixed_function.texgen_infinite_viewer) {
                    mstring_append(body, "  vec3 u = vec3(0.0, 0.0, 1.0);\n");
                } else {
                    mstring_append(body, "  vec3 u = normalize(tPosition.xyz);\n");
                }
                mstring_append(body, "  vec3 r = reflect(u, tNormal);\n");
                mstring_append_fmt(body, "  oT%d.%c = r.%c;\n",
                                   i, c, c);
                mstring_append(body, "}\n");
                break;
            case TEXGEN_NORMAL_MAP:
                assert(j < 3); /* Channels S,T,R only! */
                mstring_append_fmt(body, "oT%d.%c = tNormal.%c;\n",
                                   i, c, c);
                break;
            default:
                assert(!"Unrecognized Texgen map mode - could be unimplemented or invalid");
                break;
            }
        }
    }

    for (i = 0; i < NV2A_MAX_TEXTURES; i++) {
        if (state->fixed_function.texture_matrix_enable[i]) {
            mstring_append_fmt(body,
                               "oT%d = oT%d * texMat%d;\n",
                               i, i, i);
        }
    }

    if (!state->fixed_function.lighting) {
        mstring_append(body, "  oD0 = diffuse;\n");
        mstring_append(body, "  oD1 = specular;\n");
        if (two_side) {
            /* Back facing colors are not passed through when lighting is
             * disabled. */
            mstring_append(body, "  oB0 = vec4(0.0, 0.0, 0.0, 1.0);\n"
                                 "  oB1 = vec4(0.0, 0.0, 0.0, 1.0);\n");
        } else {
            mstring_append(body, "  oB0 = backDiffuse;\n");
            mstring_append(body, "  oB1 = backSpecular;\n");
        }
    } else {
        static const char alpha_source_diffuse[] = "diffuse.a";
        static const char alpha_source_specular[] = "specular.a";
        static const char alpha_source_material[] = "materialAlpha";
        const char *alpha_source = alpha_source_diffuse;
        if (state->fixed_function.diffuse_src == MATERIAL_COLOR_SRC_MATERIAL) {
            alpha_source = alpha_source_material;
        } else if (state->fixed_function.diffuse_src == MATERIAL_COLOR_SRC_SPECULAR) {
            alpha_source = alpha_source_specular;
        }

        const char *emission_src =
            state->fixed_function.emission_src == MATERIAL_COLOR_SRC_DIFFUSE ?
                "diffuse.rgb" :
                "specular.rgb";
        const char *ambient_src =
            state->fixed_function.ambient_src == MATERIAL_COLOR_SRC_DIFFUSE ?
                "diffuse.rgb" :
                "specular.rgb";

        bool use_scene_ambient =
            state->fixed_function.emission_src == MATERIAL_COLOR_SRC_MATERIAL ||
            state->fixed_function.ambient_src == MATERIAL_COLOR_SRC_MATERIAL;
        if (use_scene_ambient) {
            mstring_append_fmt(body, "oD0 = vec4(sceneAmbientColor, %s);\n",
                               alpha_source);

            const char *added_src = NULL;
            if (state->fixed_function.emission_src !=
                MATERIAL_COLOR_SRC_MATERIAL) {
                added_src = emission_src;
            } else if (state->fixed_function.ambient_src !=
                       MATERIAL_COLOR_SRC_MATERIAL) {
                added_src = ambient_src;
            }
            if (added_src) {
                mstring_append_fmt(body,
                                   "oD0.rgb += %s * materialEmissionColor;\n",
                                   added_src);
            }
        } else {
            // If emission and ambient sources are both taken from vertex
            // colors, the scene ambient color must be reconstructed. The
            // materialEmissionColor modifies the vertex color assigned as the
            // ambient source and this is added to the vertex color assigned as
            // the emissive source.
            mstring_append_fmt(
                body, "oD0 = vec4(%s + %s * materialEmissionColor, %s);\n",
                emission_src, ambient_src, alpha_source);
        }

        mstring_append(body, "oD1 = vec4(0.0, 0.0, 0.0, specular.a);\n");

        if (two_side) {
            /* Back facing colors are lit with the negated normal, the back
             * light colors and the back material. Back color material sources
             * select the front vertex diffuse and specular colors. */
            const enum MaterialColorSource b_emission =
                state->fixed_function.back_emission_src;
            const enum MaterialColorSource b_ambient =
                state->fixed_function.back_ambient_src;

            const char *b_alpha_source = "backMaterialAlpha";
            if (state->fixed_function.back_diffuse_src ==
                MATERIAL_COLOR_SRC_DIFFUSE) {
                b_alpha_source = alpha_source_diffuse;
            } else if (state->fixed_function.back_diffuse_src ==
                       MATERIAL_COLOR_SRC_SPECULAR) {
                b_alpha_source = alpha_source_specular;
            }

            if (b_emission == MATERIAL_COLOR_SRC_MATERIAL ||
                b_ambient == MATERIAL_COLOR_SRC_MATERIAL) {
                mstring_append_fmt(body,
                                   "oB0 = vec4(backSceneAmbientColor, %s);\n",
                                   b_alpha_source);

                enum MaterialColorSource added_src =
                    MATERIAL_COLOR_SRC_MATERIAL;
                if (b_emission != MATERIAL_COLOR_SRC_MATERIAL) {
                    added_src = b_emission;
                } else if (b_ambient != MATERIAL_COLOR_SRC_MATERIAL) {
                    added_src = b_ambient;
                }
                if (added_src != MATERIAL_COLOR_SRC_MATERIAL) {
                    mstring_append_fmt(
                        body, "oB0.rgb += %sbackMaterialEmissionColor;\n",
                        vertex_color_factor(added_src));
                }
            } else {
                mstring_append_fmt(
                    body,
                    "oB0 = vec4(%s.rgb + %sbackMaterialEmissionColor, %s);\n",
                    b_emission == MATERIAL_COLOR_SRC_DIFFUSE ? "diffuse" :
                                                               "specular",
                    vertex_color_factor(b_ambient), b_alpha_source);
            }

            mstring_append(body, "oB1 = vec4(0.0, 0.0, 0.0, specular.a);\n");
        }

        if (state->fixed_function.local_eye) {
            mstring_append(body,
                "vec3 VPeye = normalize(eyePosition.xyz / eyePosition.w - tPosition.xyz / tPosition.w);\n"
            );
        }

        for (i = 0; i < NV2A_MAX_LIGHTS; i++) {
            if (state->fixed_function.light[i] == LIGHT_OFF) {
                continue;
            }

            mstring_append_fmt(body, "/* Light %d */ {\n", i);

            if (state->fixed_function.light[i] == LIGHT_LOCAL
                    || state->fixed_function.light[i] == LIGHT_SPOT) {

                mstring_append_fmt(body,
                    "  vec3 tPos = tPosition.xyz/tPosition.w;\n"
                    "  vec3 VP = lightLocalPosition[%d] - tPos;\n"
                    "  float d = length(VP);\n"
                    "  if (d <= lightLocalRange(%d)) {\n"  /* FIXME: Double check that range is inclusive */
                    "    VP = normalize(VP);\n"
                    "    float attenuation = 1.0 / (lightLocalAttenuation[%d].x\n"
                    "                                 + lightLocalAttenuation[%d].y * d\n"
                    "                                 + lightLocalAttenuation[%d].z * d * d);\n"
                    "    vec3 halfVector = normalize(VP + %s);\n"
                    "    float nDotVP = max(0.0, dot(tNormal, VP));\n"
                    "    float nDotHV = max(0.0, dot(tNormal, halfVector));\n",
                    i, i, i, i, i,
                    state->fixed_function.local_eye ? "VPeye" : "vec3(0.0, 0.0, 0.0)"
                );
                if (two_side) {
                    // clang-format off
                    mstring_append(
                        body,
                        "    float bNDotVP = max(0.0, dot(-tNormal, VP));\n"
                        "    float bNDotHV = max(0.0, dot(-tNormal, halfVector));\n");
                    // clang-format on
                }
            }

            switch(state->fixed_function.light[i]) {
            case LIGHT_INFINITE:

                /* lightLocalRange will be 1e+30 here */

                mstring_append_fmt(body,
                    "  {\n"
                    "    float attenuation = 1.0;\n"
                    "    vec3 lightDirection = normalize(lightInfiniteDirection[%d]);\n"
                    "    float nDotVP = max(0.0, dot(tNormal, lightDirection));\n",
                    i);
                if (state->fixed_function.local_eye) {
                    mstring_append(body,
                        "    vec3 halfVector = normalize(lightDirection + VPeye);\n"
                    );
                } else {
                    mstring_append_fmt(body,
                        "    vec3 halfVector = lightInfiniteHalfVector[%d];\n",
                        i
                    );
                }
                mstring_append(body,
                    "    float nDotHV = max(0.0, dot(tNormal, halfVector));\n");
                if (two_side) {
                    mstring_append(
                        body,
                        "    float bNDotVP = max(0.0, dot(-tNormal, lightDirection));\n"
                        "    float bNDotHV = max(0.0, dot(-tNormal, halfVector));\n");
                }
                break;
            case LIGHT_LOCAL:
                /* Everything done already */
                break;
            case LIGHT_SPOT:
                /* From https://patents.google.com/patent/US6417851B1/en the
                 * factor s = dot(spotDir.xyz, VP) + spotDir.w is evaluated
                 * with the rational approximation: (s + L) / (M * s + N)
                 * where lightSpotFalloff(i) = (L, M, N).
                 * When s >= 1.0, the vertex is inside the inner cone (1.0).
                 * When s <= 0.0 or s <= -L, the factor is clamped to 0.0.
                 */
                mstring_append_fmt(body,
                    "    vec4 spotDir = lightSpotDirection(%d);\n"
                    "    float spotDirDotVP = dot(spotDir.xyz, VP);\n"
                    "    float s = spotDirDotVP + spotDir.w;\n"
                    "    if (s <= 0.0) {\n"
                    "      attenuation = 0.0;\n"
                    "    } else if (s < 1.0) {\n"
                    "      vec3 spotFalloff = lightSpotFalloff(%d);\n"
                    "      float spotFactor = 0.0;\n"
                    "      if (s > -spotFalloff.x) {\n"
                    "        float denom = spotFalloff.y * s + spotFalloff.z;\n"
                    "        if (denom == 0.0) {\n"
                    "          spotFactor = 1.0;\n"
                    "        } else if (denom > 0.0) {\n"
                    "          float num = s + spotFalloff.x;\n"
                    "          spotFactor = clamp(num / denom, 0.0, 1.0);\n"
                    "        }\n"
                    "      }\n"
                    "      attenuation *= spotFactor;\n"
                    "    }\n",
                    i, i);
                break;
            default:
                assert(!"Invalid light type");
                break;
            }

            /* From https://patents.google.com/patent/US6417851B1/en the
             * coefficients are used to calculate
             *    (x + L) / (M x + N)
             *  where x is the dot product of the normal and half angle vector.
             *  specularParams = (L, M , N)
             */
            mstring_append_fmt(body,
                "    float pf = 0.0;\n"
                "    if (nDotVP > 0.0 && nDotHV > -specularParams.x) {\n"
                "      float denom = specularParams.y * nDotHV + specularParams.z;\n"
                "      if (denom == 0.0) {\n"
                "        pf = 10000.0;\n"
                "      } else if (denom > 0.0) {\n"
                "        pf = clamp((nDotHV + specularParams.x) / denom, 0.0, 10000.0);\n"
                "      }\n"
                "    }\n"
                "    vec3 lightAmbient = lightAmbientColor(%d) * attenuation;\n"
                "    vec3 lightDiffuse = lightDiffuseColor(%d) * attenuation * nDotVP;\n"
                "    vec3 lightSpecular = lightSpecularColor(%d) * attenuation * pf;\n",
                i, i, i);

            switch (state->fixed_function.ambient_src) {
            case MATERIAL_COLOR_SRC_MATERIAL:
                mstring_append(body, "    oD0.rgb += lightAmbient;\n");
                break;
            case MATERIAL_COLOR_SRC_DIFFUSE:
                mstring_append(body,
                               "    oD0.rgb += diffuse.rgb * lightAmbient;\n");
                break;
            case MATERIAL_COLOR_SRC_SPECULAR:
                mstring_append(body,
                               "    oD0.rgb += specular.rgb * lightAmbient;\n");
                break;
            }

            switch (state->fixed_function.diffuse_src) {
            case MATERIAL_COLOR_SRC_MATERIAL:
                mstring_append(body,
                               "    oD0.rgb += lightDiffuse;\n");
                break;
            case MATERIAL_COLOR_SRC_DIFFUSE:
                mstring_append(body,
                               "    oD0.rgb += diffuse.rgb * lightDiffuse;\n");
                break;
            case MATERIAL_COLOR_SRC_SPECULAR:
                mstring_append(body,
                               "    oD0.rgb += specular.rgb * lightDiffuse;\n");
                break;
            }

            switch (state->fixed_function.specular_src) {
            case MATERIAL_COLOR_SRC_MATERIAL:
                mstring_append(body,
                               "    oD1.rgb += lightSpecular;\n");
                break;
            case MATERIAL_COLOR_SRC_DIFFUSE:
                mstring_append(body,
                               "    oD1.rgb += diffuse.rgb * lightSpecular;\n");
                break;
            case MATERIAL_COLOR_SRC_SPECULAR:
                mstring_append(body,
                               "    oD1.rgb += specular.rgb * lightSpecular;\n");
                break;
            }

            if (two_side) {
                // clang-format off
                mstring_append_fmt(
                    body,
                    "    float bPf = 0.0;\n"
                    "    if (bNDotVP > 0.0 && bNDotHV > -specularParamsBack.x) {\n"
                    "      float denom = specularParamsBack.y * bNDotHV + specularParamsBack.z;\n"
                    "      if (denom == 0.0) {\n"
                    "        bPf = 10000.0;\n"
                    "      } else if (denom > 0.0) {\n"
                    "        bPf = clamp((bNDotHV + specularParamsBack.x) / denom, 0.0, 10000.0);\n"
                    "      }\n"
                    "    }\n"
                    "    oB0.rgb += %slightBackAmbientColor(%d) * attenuation;\n"
                    "    oB0.rgb += %slightBackDiffuseColor(%d) * attenuation * bNDotVP;\n"
                    "    oB1.rgb += %slightBackSpecularColor(%d) * attenuation * bPf;\n",
                    vertex_color_factor(state->fixed_function.back_ambient_src), i,
                    vertex_color_factor(state->fixed_function.back_diffuse_src), i,
                    vertex_color_factor(state->fixed_function.back_specular_src), i);
                // clang-format on
            }

            mstring_append(body, "  }\n"
                                 "}\n");
        }

        if (!two_side) {
            mstring_append(body, "  oB0 = backDiffuse;\n");
            mstring_append(body, "  oB1 = backSpecular;\n");
        }
    }

    if (!state->specular_enable) {
        mstring_append(body, "  oD1 = vec4(0.0, 0.0, 0.0, 1.0);\n");
        mstring_append(body, "  oB1 = vec4(0.0, 0.0, 0.0, 1.0);\n");
    } else {
        if (!state->separate_specular) {
            if (state->fixed_function.lighting) {
				mstring_append(body,
				               "  oD0.rgb += oD1.rgb;\n"
				               "  oB0.rgb += oB1.rgb;\n"
				);
            }
            mstring_append(body, "  oD1 = specular;\n");
            if (!two_side) {
                mstring_append(body, "  oB1 = backSpecular;\n");
            } else if (state->fixed_function.lighting) {
                /* The front vertex specular color is passed through. */
                mstring_append(body, "  oB1 = specular;\n");
            }
        }
        if (state->ignore_specular_alpha) {
            mstring_append(body,
                           "  oD1.a = 1.0;\n"
                           "  oB1.a = 1.0;\n"
            );
        }
    }

    if (state->fog_enable) {
        /* From: https://www.opengl.org/registry/specs/NV/fog_distance.txt */
        switch(state->fixed_function.foggen) {
        case FOGGEN_SPEC_ALPHA:
            /* FIXME: Do we have to clamp here? */
            mstring_append(body, "  float fogDistance = clamp(specular.a, 0.0, 1.0);\n");
            break;
        case FOGGEN_RADIAL:
            mstring_append(body, "  float fogDistance = length(tPosition.xyz);\n");
            break;
        case FOGGEN_PLANAR:
        case FOGGEN_ABS_PLANAR:
            mstring_append(body, "  float fogDistance = dot(fogPlane.xyz, tPosition.xyz) + fogPlane.w;\n");
            if (state->fixed_function.foggen == FOGGEN_ABS_PLANAR) {
                mstring_append(body, "  fogDistance = abs(fogDistance);\n");
            }
            break;
        case FOGGEN_FOG_X:
            mstring_append(body, "  float fogDistance = fogCoord;\n");
            break;
        default:
            assert(!"Invalid foggen mode");
            break;
        }

    }

    if (state->point_params_enable) {
        mstring_append(
            body,
            "  float d_e = length(position * modelViewMat0);\n"
            "  float ptMinSize = min(pointParams[7], 63.875);\n"
            "  float ptMaxSize = min(pointParams[3] + ptMinSize, 63.875);\n"
            "  oPts.x = 1/sqrt(pointParams[0] + pointParams[1] * d_e + pointParams[2] * d_e * d_e) + pointParams[6];\n");
        mstring_append_fmt(body,
                           "  oPts.x = clamp(oPts.x * pointParams[3] + pointParams[7], ptMinSize, ptMaxSize) * %d;\n",
                           state->surface_scale_factor);
    } else {
        mstring_append_fmt(body, "  oPts.x = %f * %d;\n",
                           MAX(1.f, state->point_size),
                           state->surface_scale_factor);
    }
}
