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
#include "hw/xbox/nv2a/pgraph/pgraph.h"
#include "hw/xbox/nv2a/pgraph/prim_rewrite.h"
#include "vsh.h"
#include "vsh-ff.h"
#include "vsh-prog.h"

DEF_UNIFORM_INFO_ARR(VshUniform, VSH_UNIFORM_DECL_X)

static enum MaterialColorSource get_back_color_material_src(uint32_t csv0_c,
                                                            uint32_t mask)
{
    unsigned int src = GET_MASK(csv0_c, mask);
    assert(src <= MATERIAL_COLOR_SRC_SPECULAR);
    return (enum MaterialColorSource)src;
}

static void set_fixed_function_vsh_state(PGRAPHState *pg,
                                         FixedFunctionVshState *state)
{
    state->skinning = (enum VshSkinning)GET_MASK(
        pgraph_reg_r(pg, NV_PGRAPH_CSV0_D), NV_PGRAPH_CSV0_D_SKIN);
    state->normalization = pgraph_reg_r(pg, NV_PGRAPH_CSV0_C) &
                           NV_PGRAPH_CSV0_C_NORMALIZATION_ENABLE;
    state->local_eye =
        GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C), NV_PGRAPH_CSV0_C_LOCALEYE);

    state->emission_src = (enum MaterialColorSource)GET_MASK(
        pgraph_reg_r(pg, NV_PGRAPH_CSV0_C), NV_PGRAPH_CSV0_C_EMISSION);
    state->ambient_src = (enum MaterialColorSource)GET_MASK(
        pgraph_reg_r(pg, NV_PGRAPH_CSV0_C), NV_PGRAPH_CSV0_C_AMBIENT);
    state->diffuse_src = (enum MaterialColorSource)GET_MASK(
        pgraph_reg_r(pg, NV_PGRAPH_CSV0_C), NV_PGRAPH_CSV0_C_DIFFUSE);
    state->specular_src = (enum MaterialColorSource)GET_MASK(
        pgraph_reg_r(pg, NV_PGRAPH_CSV0_C), NV_PGRAPH_CSV0_C_SPECULAR);

    for (int i = 0; i < 4; i++) {
        state->texture_matrix_enable[i] = pg->texture_matrix_enable[i];
    }

    for (int i = 0; i < 4; i++) {
        unsigned int reg = (i < 2) ? NV_PGRAPH_CSV1_A : NV_PGRAPH_CSV1_B;
        for (int j = 0; j < 4; j++) {
            unsigned int masks[] = {
                (i % 2) ? NV_PGRAPH_CSV1_A_T1_S : NV_PGRAPH_CSV1_A_T0_S,
                (i % 2) ? NV_PGRAPH_CSV1_A_T1_T : NV_PGRAPH_CSV1_A_T0_T,
                (i % 2) ? NV_PGRAPH_CSV1_A_T1_R : NV_PGRAPH_CSV1_A_T0_R,
                (i % 2) ? NV_PGRAPH_CSV1_A_T1_Q : NV_PGRAPH_CSV1_A_T0_Q
            };
            state->texgen[i][j] =
                (enum VshTexgen)GET_MASK(pgraph_reg_r(pg, reg), masks[j]);
        }
    }

    state->texgen_infinite_viewer =
        GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_D),
                 NV_PGRAPH_CSV0_D_TEXGEN_REF) ==
        NV_PGRAPH_CSV0_D_TEXGEN_REF_INFINITE_VIEWER;

    state->lighting =
        GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C), NV_PGRAPH_CSV0_C_LIGHTING);
    state->light_two_side = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C),
                                     NV_PGRAPH_CSV0_C_LIGHT_TWO_SIDE_ENABLE);
    if (state->lighting && state->light_two_side) {
        uint32_t csv0_c = pgraph_reg_r(pg, NV_PGRAPH_CSV0_C);
        state->back_emission_src =
            get_back_color_material_src(csv0_c, NV_PGRAPH_CSV0_C_BACK_EMISSION);
        state->back_ambient_src =
            get_back_color_material_src(csv0_c, NV_PGRAPH_CSV0_C_BACK_AMBIENT);
        state->back_diffuse_src =
            get_back_color_material_src(csv0_c, NV_PGRAPH_CSV0_C_BACK_DIFFUSE);
        state->back_specular_src =
            get_back_color_material_src(csv0_c, NV_PGRAPH_CSV0_C_BACK_SPECULAR);
    }
    if (state->lighting) {
        for (int i = 0; i < NV2A_MAX_LIGHTS; i++) {
            state->light[i] =
                (enum VshLight)GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_D),
                                        NV_PGRAPH_CSV0_D_LIGHT0 << (i * 2));
        }
    }

    if (pgraph_reg_r(pg, NV_PGRAPH_CONTROL_3) & NV_PGRAPH_CONTROL_3_FOGENABLE) {
        state->foggen = (enum VshFoggen)GET_MASK(
            pgraph_reg_r(pg, NV_PGRAPH_CSV0_D), NV_PGRAPH_CSV0_D_FOGGENMODE);
    }
}

static void set_programmable_vsh_state(PGRAPHState *pg,
                                       ProgrammableVshState *prog)
{
    int program_start = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C),
                                 NV_PGRAPH_CSV0_C_CHEOPS_PROGRAM_START);

    prog->program_length = 0;
    for (int i = program_start; i < NV2A_MAX_TRANSFORM_PROGRAM_LENGTH; i++) {
        uint32_t *cur_token = (uint32_t *)&pg->program_data[i];
        memcpy(&prog->program_data[prog->program_length], cur_token,
               VSH_TOKEN_SIZE * sizeof(uint32_t));
        prog->program_length++;

        if (vsh_get_field(cur_token, FLD_FINAL)) {
            break;
        }
    }
}

void pgraph_glsl_set_vsh_state(PGRAPHState *pg, VshState *vsh)
{
    bool vertex_program = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_D),
                                   NV_PGRAPH_CSV0_D_MODE) == 2;

    bool fixed_function = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_D),
                                   NV_PGRAPH_CSV0_D_MODE) == 0;

    assert(vertex_program || fixed_function);

    vsh->surface_scale_factor = pg->surface_scale_factor; // FIXME

    /* FIXME: Missing support for 2-sided-poly mode */
    vsh->primitive_mode = pgraph_prim_rewrite_get_output_mode(
        (enum ShaderPrimitiveMode)pg->primitive_mode,
        (enum ShaderPolygonMode)GET_MASK(
            pgraph_reg_r(pg, NV_PGRAPH_SETUPRASTER),
            NV_PGRAPH_SETUPRASTER_FRONTFACEMODE));

    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        vsh->attr_count[i] = pg->vertex_fetch.count[i];
        if (vsh->attr_count[i]) {
            vsh->attr_format[i] = pg->vertex_fetch.format[i];
            vsh->attr_stride[i] = pg->vertex_fetch.stride[i];
        } else {
            vsh->uniform_attrs |= 1 << i;
        }
    }

    vsh->specular_enable = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C),
                                    NV_PGRAPH_CSV0_C_SPECULAR_ENABLE);
    vsh->separate_specular = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C),
                                      NV_PGRAPH_CSV0_C_SEPARATE_SPECULAR);
    vsh->ignore_specular_alpha =
        !GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_C),
                  NV_PGRAPH_CSV0_C_ALPHA_FROM_MATERIAL_SPECULAR);

    vsh->z_perspective = pgraph_reg_r(pg, NV_PGRAPH_CONTROL_0) &
                         NV_PGRAPH_CONTROL_0_Z_PERSPECTIVE_ENABLE;

    vsh->point_params_enable = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CSV0_D),
                                        NV_PGRAPH_CSV0_D_POINTPARAMSENABLE);
    vsh->point_size = pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE) / 8.0f;
    if (vsh->point_params_enable) {
        for (int i = 0; i < 8; i++) {
            vsh->point_params[i] = pg->point_params[i];
        }
    }

    vsh->smooth_shading = GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CONTROL_3),
                                   NV_PGRAPH_CONTROL_3_SHADEMODE) ==
                          NV_PGRAPH_CONTROL_3_SHADEMODE_SMOOTH;

    vsh->fog_enable =
        pgraph_reg_r(pg, NV_PGRAPH_CONTROL_3) & NV_PGRAPH_CONTROL_3_FOGENABLE;
    if (vsh->fog_enable) {
        /*FIXME: Use CSV0_D? */
        vsh->fog_mode =
            (enum VshFogMode)GET_MASK(pgraph_reg_r(pg, NV_PGRAPH_CONTROL_3),
                                      NV_PGRAPH_CONTROL_3_FOG_MODE);
    }

    vsh->is_fixed_function = fixed_function;
    if (fixed_function) {
        set_fixed_function_vsh_state(pg, &vsh->fixed_function);
    } else {
        set_programmable_vsh_state(pg, &vsh->programmable);
    }
}

static void append_vertex_fetch(const VshState *state, GenVshGlslOptions opts,
                                MString *out)
{
    if (opts.storage_buffers) {
        mstring_append_fmt(
            out,
            "layout(binding = %d, std430) readonly buffer VertexData {\n"
            "  uint vertexData[];\n"
            "};\n"
            "layout(binding = %d, std430) readonly buffer PrimData {\n"
            "  uint primData[];\n"
            "};\n"
            "#define VERTEX_WORD(i) "
            "vertexData[min(i, uint(vertexData.length()) - 1u)]\n"
            "#define PRIM_WORD(i) "
            "primData[min(i, uint(primData.length()) - 1u)]\n",
            opts.vertex_data_binding, opts.prim_data_binding);
    } else {
        mstring_append(
            out,
            "uniform usamplerBuffer vertexData;\n"
            "uniform usamplerBuffer primData;\n"
            "#define VERTEX_WORD(i) texelFetch(vertexData, int(i)).x\n"
            "#define PRIM_WORD(i) texelFetch(primData, int(i)).x\n");
    }
    mstring_append_fmt(out, "#define VERTEX_ID uint(%s)\n",
                       opts.vulkan ? "gl_VertexIndex" : "gl_VertexID");

    mstring_append(
        out,
        "\n"
        "uint fetchWord(uint addr) {\n"
        "  uint shift = (addr & 3u) * 8u;\n"
        "  uint word = VERTEX_WORD(addr >> 2);\n"
        "  if (shift != 0u) {\n"
        "    word = (word >> shift) |\n"
        "           (VERTEX_WORD((addr >> 2) + 1u) << (32u - shift));\n"
        "  }\n"
        "  return word;\n"
        "}\n"
        "\n"
        "vec2 fetchShorts(uint addr) {\n"
        "  int word = int(fetchWord(addr));\n"
        "  return vec2(bitfieldExtract(word, 0, 16),\n"
        "              bitfieldExtract(word, 16, 16));\n"
        "}\n"
        "\n");

    int num_fetched = 0;
    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        int count = state->attr_count[i];
        if (!count) {
            continue;
        }

        mstring_append_fmt(
            out,
            "vec4 fetchAttr%d(uint vertex) {\n"
            "  uint addr = drawParams[%d] + vertex * %uu;\n"
            "  vec4 v = vec4(0.0, 0.0, 0.0, 1.0);\n",
            i, num_fetched++, state->attr_stride[i]);

        switch (state->attr_format[i]) {
        case NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_D3D:
            mstring_append(
                out, "  v = unpackUnorm4x8(fetchWord(addr)).bgra;\n");
            break;
        case NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_OGL:
            mstring_append_fmt(
                out, "  v.%.*s = unpackUnorm4x8(fetchWord(addr)).%.*s;\n",
                count, "xyzw", count, "xyzw");
            break;
        case NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_S1:
        case NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_S32K: {
            bool normalized = state->attr_format[i] ==
                              NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_S1;
            mstring_append(out, "  vec4 s = vec4(0.0);\n"
                                "  s.xy = fetchShorts(addr);\n");
            if (count > 2) {
                mstring_append(out, "  s.zw = fetchShorts(addr + 4u);\n");
            }
            mstring_append_fmt(out, "  v.%.*s = %s.%.*s;\n", count, "xyzw",
                               normalized ? "max(s / 32767.0, -1.0)" : "s",
                               count, "xyzw");
            break;
        }
        case NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F:
            for (int j = 0; j < count; j++) {
                mstring_append_fmt(
                    out, "  v.%c = uintBitsToFloat(fetchWord(addr + %du));\n",
                    "xyzw"[j], j * 4);
            }
            break;
        case NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_CMP:
            mstring_append(
                out, "  v = decompress_11_11_10(int(fetchWord(addr)));\n");
            break;
        default:
            assert(!"Unknown vertex type");
            break;
        }

        mstring_append(out, "  return v;\n"
                            "}\n");
    }

    mstring_append(out, "\n");
}

static void append_main(const VshState *state, MString *out)
{
    bool flat = !state->smooth_shading;
    bool lines = state->primitive_mode == PRIM_TYPE_LINES;
    int num_fetched =
        NV2A_VERTEXSHADER_ATTRIBUTES - __builtin_popcount(state->uniform_attrs);

    mstring_append(
        out,
        // Kahan's algorithm for computing a*b - c*d using FMA for higher
        // precision. See e.g.:
        // Muller et al, "Handbook of Floating-Point Arithmetic", 2nd ed.
        // or
        // Claude-Pierre Jeannerod, Nicolas Louvet, and Jean-Michel Muller,
        // Further analysis of Kahan's algorithm for the accurate
        // computation of 2x2 determinants,
        // Mathematics of Computation 82(284), October 2013.
        "float kahan_det(float a, float b, float c, float d) {\n"
        "  precise float cd = c*d;\n"
        "  precise float err = fma(-c, d, cd);\n"
        "  precise float res = fma(a, b, -cd) + err;\n"
        "  return res;\n"
        "}\n"
        "\n"
        "float calcSlope(vec4 p0, vec4 p1, vec4 p2) {\n"
        "  mat2 m = mat2(p1.xy - p0.xy, p2.xy - p0.xy);\n");
    if (state->z_perspective) {
        mstring_append(
            out,
            "  precise vec2 b = vec2(p0.w - p1.w, p0.w - p2.w);\n"
            "  b /= vec2(p1.w, p2.w) * p0.w;\n");
    } else {
        mstring_append(
            out, "  precise vec2 b = vec2(p1.z - p0.z, p2.z - p0.z);\n");
    }
    mstring_append(
        out,
        // The following computes dzx and dzy same as
        // vec2 dz = b * inverse(m);
        "  float det = kahan_det(m[0].x, m[1].y, m[1].x, m[0].y);\n"
        "  float dzx = kahan_det(b.x, m[1].y, b.y, m[0].y) / det;\n"
        "  float dzy = kahan_det(b.y, m[0].x, b.x, m[1].x) / det;\n"
        "  float dz = max(abs(dzx), abs(dzy));\n"
        "  return (isnan(dz) || isinf(dz)) ? 0.0 : dz;\n"
        "}\n"
        "\n");

    /*
     * Flat outputs are taken from the first vertex of each primitive, which is
     * always a lead index, so only lead indices need to know about the rest of
     * the primitive. They run the vertices they depend on first, then their
     * own.
     */
    enum { PLANE0, PLANE1, PLANE2, PROVOKING, OTHER_END, SELF, NUM_DEPS };

    mstring_append_fmt(
        out,
        "void main() {\n"
        "  uint self = VERTEX_ID;\n"
        "  uint dep[%d];\n"
        "  vec4 pos[%d];\n"
        "  bool plane = false;\n"
        "  if (self >= drawParams[%d]) {\n"
        "    uint record = (self - drawParams[%d] + drawParams[%d]) * %du;\n"
        "    self = PRIM_WORD(record);\n"
        "    for (int i = 0; i < %d; i++) {\n"
        "      dep[i] = self;\n"
        "    }\n"
        "    uint plane0 = PRIM_WORD(record + %du);\n"
        "    plane = plane0 != 0x%Xu;\n"
        "    if (plane) {\n"
        "      dep[%d] = plane0;\n"
        "      dep[%d] = PRIM_WORD(record + %du);\n"
        "      dep[%d] = PRIM_WORD(record + %du);\n"
        "    }\n",
        NUM_DEPS, NUM_DEPS, num_fetched, num_fetched, num_fetched + 1,
        PRIM_RECORD_WORDS, NUM_DEPS, PRIM_RECORD_PLANE, PRIM_RECORD_NO_PLANE,
        PLANE0, PLANE1, PRIM_RECORD_PLANE + 1, PLANE2, PRIM_RECORD_PLANE + 2);
    if (flat) {
        mstring_append_fmt(out, "    dep[%d] = PRIM_WORD(record + %du);\n",
                           PROVOKING, PRIM_RECORD_PROVOKING);
    }
    if (lines) {
        mstring_append_fmt(out, "    dep[%d] = PRIM_WORD(record + 1u);\n",
                           OTHER_END);
    }
    mstring_append_fmt(
        out,
        "  } else {\n"
        "    for (int i = 0; i < %d; i++) {\n"
        "      dep[i] = self;\n"
        "    }\n"
        "  }\n"
        "  vec4 flatD0, flatD1, flatB0, flatB1;\n"
        "  for (int i = 0; i < %d; i++) {\n"
        "    if (i < %d && dep[i] == self) {\n"
        "      continue;\n"
        "    }\n"
        "    runVertex(dep[i], i == %d || i == %d);\n"
        "    pos[i] = screenPos;\n"
        "    if (i == %d) {\n"
        "      flatD0 = vtxD0;\n"
        "      flatD1 = vtxD1;\n"
        "      flatB0 = vtxB0;\n"
        "      flatB1 = vtxB1;\n"
        "    }\n"
        "  }\n"
        "  for (int i = 0; i < %d; i++) {\n"
        "    if (dep[i] == self) {\n"
        "      pos[i] = screenPos;\n"
        "    }\n"
        "  }\n"
        "  if (dep[%d] != self) {\n"
        "    vtxD0 = flatD0;\n"
        "    vtxD1 = flatD1;\n"
        "    vtxB0 = flatB0;\n"
        "    vtxB1 = flatB1;\n"
        "  }\n"
        "  triMZ = plane ? calcSlope(pos[%d], pos[%d], pos[%d]) : 0.0;\n",
        NUM_DEPS, NUM_DEPS, SELF, PROVOKING, SELF, PROVOKING, SELF, PROVOKING,
        PLANE0, PLANE1, PLANE2);

    /*
     * NV2A draws nothing for a triangle or line with coincident screen space
     * vertices, whatever the signs of their w. Host clippers sometimes draw
     * one when the signs differ, so the fragment shader discards it.
     */
    switch (state->primitive_mode) {
    case PRIM_TYPE_TRIANGLES:
        mstring_append_fmt(out,
                           "  vtxPos0 = pos[%d];\n"
                           "  vtxPos1 = pos[%d];\n"
                           "  vtxPos2 = pos[%d];\n"
                           "  primDegenerate = float(vtxPos0.xy == vtxPos1.xy ||\n"
                           "                         vtxPos1.xy == vtxPos2.xy ||\n"
                           "                         vtxPos2.xy == vtxPos0.xy);\n",
                           PLANE0, PLANE1, PLANE2);
        break;
    case PRIM_TYPE_LINES:
        // Calculate a third vertex by rotating 90 degrees so that triangle
        // interpolation in fragment shader can be used as is for lines.
        mstring_append_fmt(
            out,
            "  vec2 delta = pos[%d].xy - screenPos.xy;\n"
            "  vtxPos0 = screenPos;\n"
            "  vtxPos1 = pos[%d];\n"
            "  vtxPos2 = vec4(vec2(-delta.y, delta.x) + screenPos.xy,\n"
            "                 screenPos.zw);\n"
            "  primDegenerate = float(vtxPos0.xy == vtxPos1.xy);\n",
            OTHER_END, OTHER_END);
        break;
    case PRIM_TYPE_POINTS:
        mstring_append(out, "  vtxPos0 = screenPos;\n"
                            "  vtxPos1 = screenPos;\n"
                            "  vtxPos2 = screenPos;\n"
                            "  primDegenerate = 0.0;\n");
        break;
    default:
        assert(!"Invalid primitive mode");
        break;
    }

    mstring_append(out, "}\n");
}

static int get_draw_params_size(const VshState *state)
{
    return NV2A_VERTEXSHADER_ATTRIBUTES + 2 -
           __builtin_popcount(state->uniform_attrs);
}

int pgraph_glsl_get_vsh_draw_params(PGRAPHState *pg, const VshState *state,
                                    uint32_t vertex_data_offset,
                                    uint32_t lead_index, uint32_t record_index,
                                    VshDrawParams params)
{
    int n = 0;

    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        if (state->attr_count[i]) {
            params[n++] = vertex_data_offset + pg->vertex_fetch.offset[i];
        }
    }
    params[n++] = lead_index;
    params[n++] = record_index;

    return n;
}

bool pgraph_glsl_vsh_pushes_inline_values(const VshState *state,
                                          GenVshGlslOptions opts)
{
    int num_uniform_attrs = __builtin_popcount(state->uniform_attrs);
    int size = num_uniform_attrs * 4 * sizeof(float) +
               get_draw_params_size(state) * sizeof(uint32_t);

    return num_uniform_attrs && size <= opts.max_push_constants_size;
}

MString *pgraph_glsl_gen_vsh(const VshState *state, GenVshGlslOptions opts)
{
    bool push_inline_values = pgraph_glsl_vsh_pushes_inline_values(state, opts);
    MString *uniforms = mstring_new();
    const char *u = opts.vulkan ? "" : "uniform ";
    for (int i = 0; i < ARRAY_SIZE(VshUniformInfo); i++) {
        const UniformInfo *info = &VshUniformInfo[i];
        const char *type_str = uniform_element_type_to_str[info->type];
        if (i == VshUniform_inlineValue &&
            (!state->uniform_attrs || push_inline_values)) {
            continue;
        }
        if (info->count == 1) {
            mstring_append_fmt(uniforms, "%s%s %s;\n", u, type_str,
                               info->name);
        } else {
            mstring_append_fmt(uniforms, "%s%s %s[%zd];\n", u, type_str,
                               info->name, info->count);
        }
    }

    MString *header = mstring_from_str(
        GLSL_DEFINE(fogPlane, GLSL_C(NV_IGRAPH_XF_XFCTX_FOG))
        GLSL_DEFINE(texMat0, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_T0MAT))
        GLSL_DEFINE(texMat1, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_T1MAT))
        GLSL_DEFINE(texMat2, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_T2MAT))
        GLSL_DEFINE(texMat3, GLSL_C_MAT4(NV_IGRAPH_XF_XFCTX_T3MAT))

        "\n"
        "#define FLOAT_MAX uintBitsToFloat(0x7F7FFFFFu)\n"
        "\n"
        "vec4 oPos, oD0, oD1, oB0, oB1, oPts, oFog, oT0, oT1, oT2, oT3;\n"
        "vec4 v0, v1, v2, v3, v4, v5, v6, v7;\n"
        "vec4 v8, v9, v10, v11, v12, v13, v14, v15;\n"
        "\n"
        /* Screen space position of the vertex last run */
        "vec4 screenPos;\n"
        "\n"
        "vec4 decompress_11_11_10(int cmp) {\n"
        "    float x = float(bitfieldExtract(cmp, 0,  11)) / 1023.0;\n"
        "    float y = float(bitfieldExtract(cmp, 11, 11)) / 1023.0;\n"
        "    float z = float(bitfieldExtract(cmp, 22, 10)) / 511.0;\n"
        "    return vec4(x, y, z, 1);\n"
        "}\n"
        "\n"
        // Clamp to range [2^(-64), 2^64] or [-2^64, -2^(-64)].
        "float clampAwayZeroInf(float t) {\n"
        "  if (t > 0.0 || floatBitsToUint(t) == 0) {\n"
        "    t = clamp(t, uintBitsToFloat(0x1F800000), uintBitsToFloat(0x5F800000));\n"
        "  } else {\n"
        "    t = clamp(t, uintBitsToFloat(0xDF800000), uintBitsToFloat(0x9F800000));\n"
        "  }\n"
        "  return t;\n"
        "}\n"
        "\n"
        "vec4 NaNToOne(vec4 src) {\n"
        "  return mix(src, vec4(1.0), isnan(src));\n"
        "}\n"
        "vec4 NaNToValue(vec4 src, float replacement) {\n"
        "  return mix(src, vec4(replacement), isnan(src));\n"
        "}\n"
        "\n"
        // Xbox NV2A rasterizer appears to have 4 bit precision fixed-point
        // fractional part and to convert floating-point coordinates by
        // by truncating (not flooring).
        "vec2 roundScreenCoords(vec2 pos) {\n"
        "  return trunc(pos * 16.0f) / 16.0f;\n"
        "}\n");

    pgraph_glsl_get_vtx_header(header, opts.vulkan, state->smooth_shading,
                               false);
    mstring_append(header, "\n");

    append_vertex_fetch(state, opts, header);

    MString *body = mstring_from_str(
        /* With `full` unset only screenPos is required */
        "void runVertex(uint vertex, bool full) {\n"
        "  oPos = oD0 = oD1 = oB0 = oB1 = vec4(0.0, 0.0, 0.0, 1.0);\n"
        "  oPts = oFog = oT0 = oT1 = oT2 = oT3 = vec4(0.0, 0.0, 0.0, 1.0);\n");

    int num_uniform_attrs = 0;

    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        if (state->uniform_attrs & (1 << i)) {
            mstring_append_fmt(body, "  v%d = inlineValue[%d];\n", i,
                               num_uniform_attrs);
            num_uniform_attrs += 1;
        } else {
            mstring_append_fmt(body, "  v%d = fetchAttr%d(vertex);\n", i, i);
        }
    }

    if (state->is_fixed_function) {
        pgraph_glsl_gen_vsh_ff(state, header, body);
    } else {
        mstring_append(body, "  oFog = vshCarryFog;\n");
        pgraph_glsl_gen_vsh_prog(
            VSH_VERSION_XVS, (uint32_t *)state->programmable.program_data,
            state->programmable.program_length, header, body);
        mstring_append(body, "  if (!full) {\n"
                             "    return;\n"
                             "  }\n");
        if (!state->point_params_enable) {
            mstring_append_fmt(body, "  oPts.x = %f * %d;\n",
                               state->point_size <= 0.f ? 1.f :
                                                          state->point_size,
                               state->surface_scale_factor);
        }
    }

    if (!state->fog_enable) {
        /* FIXME: Is the fog still calculated / passed somehow?! */
        mstring_append(body, "  oFog = vec4(1.0);\n");
    } else {
        if (!state->is_fixed_function) {
            /* FIXME: Does foggen do something here? Let's do some tracking..
             *
             *   "RollerCoaster Tycoon" has
             *      state->vertex_program = true; state->foggen == FOGGEN_PLANAR
             *      but expects oFog.x as fogdistance?! Writes oFog.xyzw = v0.z
             */
            mstring_append(body, "  float fogDistance = oFog.x;\n");
        }

        /* FIXME: Do this per pixel? */

        float infinite_fogdistance_result = 0.0f;
        float nan_fogfactor_result = 0.0f;

        switch (state->fog_mode) {
        case FOG_MODE_LINEAR:
        case FOG_MODE_LINEAR_ABS:

            /* f = (end - d) / (end - start)
             *    fogParam.y = -1 / (end - start)
             *    fogParam.x = 1 - end * fogParam.y;
             */
            infinite_fogdistance_result = 1.0f;
            nan_fogfactor_result = 1.0f;
            mstring_append(body, "  float fogFactor = fogParam.x + fogDistance * fogParam.y;\n");
            mstring_append(body, "  fogFactor -= 1.0;\n");
            break;
        case FOG_MODE_EXP:
            infinite_fogdistance_result = 1.0f;
            nan_fogfactor_result = 1.0f;
            /* fallthrough */
        case FOG_MODE_EXP_ABS:

            /* f = 1 / (e^(d * density))
             *    fogParam.y = -density / (2 * ln(256))
             *    fogParam.x = 1.5
             */
            mstring_append(body, "  float fogFactor = fogParam.x + exp2(fogDistance * fogParam.y * 16.0);\n");
            mstring_append(body, "  fogFactor -= 1.5;\n");
            break;
        case FOG_MODE_EXP2:
        case FOG_MODE_EXP2_ABS:

            /* f = 1 / (e^((d * density)^2))
             *    fogParam.y = -density / (2 * sqrt(ln(256)))
             *    fogParam.x = 1.5
             */

            mstring_append(body, "  float fogFactor = fogParam.x + exp2(-fogDistance * fogDistance * fogParam.y * fogParam.y * 32.0);\n");
            mstring_append(body, "  fogFactor -= 1.5;\n");
            break;
        default:
            assert(!"Invalid fog mode");
            break;
        }
        switch (state->fog_mode) {
        case FOG_MODE_LINEAR_ABS:
        case FOG_MODE_EXP_ABS:
        case FOG_MODE_EXP2_ABS:
            mstring_append(body, "  fogFactor = abs(fogFactor);\n");
            break;
        default:
            break;
        }

        /* Fog is clamped to min/max normal float values here to match HW
         * interpolation. It is then clamped to [0,1] in the pixel shader.
         */
        // clang-format off
        mstring_append_fmt(
            body,
            "  if (isinf(fogDistance)) {\n"
            "    oFog = vec4(%f);\n"
            "  } else {\n"
            "    oFog = clamp(NaNToValue(vec4(fogFactor), %f), -FLOAT_MAX, FLOAT_MAX);\n"
            "  }\n",
            infinite_fogdistance_result, nan_fogfactor_result);
        // clang-format on
    }

    mstring_append(body, "\n"
                   "  vtxD0 = clamp(NaNToOne(oD0), 0.0, 1.0);\n"
                   "  vtxB0 = clamp(NaNToOne(oB0), 0.0, 1.0);\n"
                   "  vtxFog = oFog.x;\n"
                   "  vtxT0 = oT0;\n"
                   "  vtxT1 = oT1;\n"
                   "  vtxT2 = oT2;\n"
                   "  vtxT3 = oT3;\n"
                   "  gl_PointSize = oPts.x;\n"
    );

    if (state->specular_enable) {
        mstring_append(body,
                       "  vtxD1 = clamp(NaNToOne(oD1), 0.0, 1.0);\n"
                       "  vtxB1 = clamp(NaNToOne(oB1), 0.0, 1.0);\n"
        );

        if (state->ignore_specular_alpha) {
            mstring_append(body,
                           "  vtxD1.a = 1.0;\n"
                           "  vtxB1.a = 1.0;\n"
            );
        }
    } else {
        mstring_append(body,
                       "  vtxD1 = vec4(0.0, 0.0, 0.0, 1.0);\n"
                       "  vtxB1 = vec4(0.0, 0.0, 0.0, 1.0);\n"
        );
    }

    if (opts.vulkan) {
        mstring_append(body,
                   "  gl_Position = oPos;\n"
        );
    } else {
        mstring_append(body,
                   "  gl_Position = vec4(oPos.x, oPos.y, 2.0*oPos.z - oPos.w, oPos.w);\n"
        );
    }

    mstring_append(body, "}\n\n");

    append_main(state, body);

    /* Return combined header + source */
    MString *output = mstring_from_fmt(
        "#version %d\n\n",
        opts.vulkan ? 450 : (opts.storage_buffers ? 430 : 400));

    if (opts.vulkan) {
        // FIXME: Optimize uniforms
        mstring_append(output,
                       "layout(push_constant) uniform PushConstants {\n");
        if (push_inline_values) {
            mstring_append_fmt(output, "    vec4 inlineValue[%d];\n",
                               num_uniform_attrs);
        }
        mstring_append_fmt(output,
                           "    uint drawParams[%d];\n"
                           "};\n\n",
                           get_draw_params_size(state));
        mstring_append_fmt(
            output,
            "layout(binding = %d, std140) uniform VshUniforms {\n"
            "%s"
            "};\n\n",
            opts.ubo_binding, mstring_get_str(uniforms));
    } else {
        mstring_append_fmt(output, "uniform uint drawParams[%d];\n",
                           get_draw_params_size(state));
        mstring_append(
            output, mstring_get_str(uniforms));
    }

    mstring_append(output, mstring_get_str(header));
    mstring_unref(header);

    mstring_append(output, mstring_get_str(body));
    mstring_unref(body);

    return output;
}

void pgraph_glsl_set_vsh_uniform_values(PGRAPHState *pg, const VshState *state,
                                        const VshUniformLocs locs,
                                        VshUniformValues *values)
{
    if (locs[VshUniform_c] != -1) {
        QEMU_BUILD_BUG_MSG(sizeof(values->c) != sizeof(pg->vsh_constants),
                           "Uniform value size inconsistency");
        memcpy(values->c, pg->vsh_constants, sizeof(pg->vsh_constants));
    }

    if (locs[VshUniform_clipRange] != -1) {
        pgraph_glsl_set_clip_range_uniform_value(pg, values->clipRange[0]);
    }

    if (locs[VshUniform_fogParam] != -1) {
        uint32_t param_0 = pgraph_reg_r(pg, NV_PGRAPH_FOGPARAM0);
        uint32_t param_1 = pgraph_reg_r(pg, NV_PGRAPH_FOGPARAM1);
        values->fogParam[0][0] = *(float *)&param_0;
        values->fogParam[0][1] = *(float *)&param_1;
    }

    if (locs[VshUniform_pointParams] != -1) {
        QEMU_BUILD_BUG_MSG(sizeof(values->pointParams) !=
                               sizeof(pg->point_params),
                           "Uniform value size inconsistency");
        memcpy(values->pointParams, pg->point_params, sizeof(pg->point_params));
    }

    if (locs[VshUniform_inlineValue] != -1) {
        pgraph_get_inline_values(pg, state->uniform_attrs, values->inlineValue,
                                 NULL);
    }

    if (locs[VshUniform_surfaceSize] != -1) {
        unsigned int aa_width = 1, aa_height = 1;
        pgraph_apply_anti_aliasing_factor(pg, &aa_width, &aa_height);
        float width = (float)pg->surface_binding_dim.width / aa_width;
        float height = (float)pg->surface_binding_dim.height / aa_height;
        values->surfaceSize[0][0] = width;
        values->surfaceSize[0][1] = height;
    }

    if (locs[VshUniform_vshCarryFog] != -1) {
        memcpy(values->vshCarryFog, pg->vsh_carry_fog,
               sizeof(values->vshCarryFog));
    }

    if (state->is_fixed_function) {
        if (locs[VshUniform_ltctxa] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->ltctxa) != sizeof(pg->ltctxa),
                               "Uniform value size inconsistency");
            memcpy(values->ltctxa, pg->ltctxa, sizeof(pg->ltctxa));
        }

        if (locs[VshUniform_ltctxb] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->ltctxb) != sizeof(pg->ltctxb),
                               "Uniform value size inconsistency");
            memcpy(values->ltctxb, pg->ltctxb, sizeof(pg->ltctxb));
        }

        if (locs[VshUniform_ltc1] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->ltc1) != sizeof(pg->ltc1),
                               "Uniform value size inconsistency");
            memcpy(values->ltc1, pg->ltc1, sizeof(pg->ltc1));
        }

        if (locs[VshUniform_lightInfiniteHalfVector] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->lightInfiniteHalfVector) !=
                                   sizeof(pg->light_infinite_half_vector),
                               "Uniform value size inconsistency");
            memcpy(values->lightInfiniteHalfVector,
                   pg->light_infinite_half_vector,
                   sizeof(pg->light_infinite_half_vector));
        }

        if (locs[VshUniform_lightInfiniteDirection] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->lightInfiniteDirection) !=
                                   sizeof(pg->light_infinite_direction),
                               "Uniform value size inconsistency");
            memcpy(values->lightInfiniteDirection, pg->light_infinite_direction,
                   sizeof(pg->light_infinite_direction));
        }

        if (locs[VshUniform_lightLocalPosition] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->lightLocalPosition) !=
                                   sizeof(pg->light_local_position),
                               "Uniform value size inconsistency");
            memcpy(values->lightLocalPosition, pg->light_local_position,
                   sizeof(pg->light_local_position));
        }

        if (locs[VshUniform_lightLocalAttenuation] != -1) {
            QEMU_BUILD_BUG_MSG(sizeof(values->lightLocalAttenuation) !=
                                   sizeof(pg->light_local_attenuation),
                               "Uniform value size inconsistency");
            memcpy(values->lightLocalAttenuation, pg->light_local_attenuation,
                   sizeof(pg->light_local_attenuation));
        }

        if (locs[VshUniform_specularParams] != -1) {
            values->specularParams[0][0] = pg->specular_params[0];
            values->specularParams[0][1] = pg->specular_params[1];
            values->specularParams[0][2] = pg->specular_params[2];
        }

        if (locs[VshUniform_specularParamsBack] != -1) {
            values->specularParamsBack[0][0] = pg->specular_params_back[0];
            values->specularParamsBack[0][1] = pg->specular_params_back[1];
            values->specularParamsBack[0][2] = pg->specular_params_back[2];
        }
    }
}
