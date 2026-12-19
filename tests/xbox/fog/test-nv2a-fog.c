/*
 * Unit tests for Xbox NV2A fog factor shader generation
 */

#include "qemu/osdep.h"
#include <glib.h>
#include "hw/xbox/nv2a/pgraph/pgraph.h"
#include "hw/xbox/nv2a/pgraph/glsl/fog.h"
#include "hw/xbox/nv2a/pgraph/glsl/vsh.h"

void pgraph_get_inline_values(PGRAPHState *pg, uint16_t attrs,
                              float values[NV2A_VERTEXSHADER_ATTRIBUTES][4],
                              int *count)
{
    g_assert_not_reached();
}

static MString *generate_fog_factor(bool fog_enable, enum VshFogMode fog_mode)
{
    MString *out = mstring_new();
    pgraph_glsl_append_fog_factor(fog_enable, fog_mode, out);
    return out;
}

static MString *generate_fixed_function_vsh(enum VshFoggen foggen)
{
    VshState state = { 0 };
    state.surface_scale_factor = 1;
    state.fog_enable = true;
    state.is_fixed_function = true;
    state.fixed_function.foggen = foggen;

    GenVshGlslOptions opts = { 0 };
    return pgraph_glsl_gen_vsh(&state, opts);
}

static void test_abs_planar_matches_planar_generation(void)
{
    MString *planar = generate_fixed_function_vsh(FOGGEN_PLANAR);
    MString *abs_planar = generate_fixed_function_vsh(FOGGEN_ABS_PLANAR);
    const char *code = mstring_get_str(planar);

    g_assert_cmpstr(mstring_get_str(abs_planar), ==, code);
    g_assert_nonnull(strstr(
        code,
        "float fogDistance = dot(fogPlane.xyz, tPosition.xyz) + fogPlane.w;"));
    g_assert_null(strstr(code, "fogDistance = abs(fogDistance)"));
    g_assert_null(strstr(code, "fogFactor"));
    g_assert_nonnull(strstr(code, "oFog = vec4(fogDistance);"));

    mstring_unref(planar);
    mstring_unref(abs_planar);
}

static void test_spec_alpha_fog_distance_is_unclamped(void)
{
    MString *out = generate_fixed_function_vsh(FOGGEN_SPEC_ALPHA);
    const char *code = mstring_get_str(out);

    g_assert_nonnull(strstr(code, "float fogDistance = specular.a;"));
    g_assert_null(strstr(code, "float fogDistance = clamp(specular.a"));

    mstring_unref(out);
}

static void test_fog_disabled(void)
{
    MString *out = generate_fog_factor(false, FOG_MODE_LINEAR);

    g_assert_cmpstr(mstring_get_str(out), ==, "float fogFactor = 1.0;\n");

    mstring_unref(out);
}

static void test_fog_abs_applies_to_distance_before_factor(void)
{
    const enum VshFogMode abs_modes[] = {
        FOG_MODE_LINEAR_ABS,
        FOG_MODE_EXP_ABS,
        FOG_MODE_EXP2_ABS,
    };

    for (int i = 0; i < ARRAY_SIZE(abs_modes); i++) {
        MString *out = generate_fog_factor(true, abs_modes[i]);
        const char *code = mstring_get_str(out);
        const char *abs_distance =
            strstr(code, "fogDistance = abs(fogDistance);\n");
        const char *fog_factor = strstr(code, "float fogFactor =");

        g_assert_nonnull(abs_distance);
        g_assert_nonnull(fog_factor);
        g_assert_true(abs_distance < fog_factor);
        g_assert_null(strstr(code, "abs(fogFactor)"));

        mstring_unref(out);
    }
}

static void test_fog_non_abs_modes_do_not_abs_distance(void)
{
    const enum VshFogMode modes[] = {
        FOG_MODE_LINEAR,
        FOG_MODE_EXP,
        FOG_MODE_EXP2,
    };

    for (int i = 0; i < ARRAY_SIZE(modes); i++) {
        MString *out = generate_fog_factor(true, modes[i]);

        g_assert_null(strstr(mstring_get_str(out), "abs(fogDistance)"));
        g_assert_null(strstr(mstring_get_str(out), "abs(fogFactor)"));

        mstring_unref(out);
    }
}

static void assert_exceptional_fog_values(enum VshFogMode fog_mode,
                                          float infinite_result,
                                          float nan_result)
{
    MString *out = generate_fog_factor(true, fog_mode);
    g_autofree gchar *infinite_line =
        g_strdup_printf("  fogFactor = %f;\n", infinite_result);
    g_autofree gchar *nan_line = g_strdup_printf(
        "fogFactor = isnan(fogFactor) ? %f : fogFactor;\n", nan_result);

    g_assert_nonnull(strstr(mstring_get_str(out), infinite_line));
    g_assert_nonnull(strstr(mstring_get_str(out), nan_line));

    mstring_unref(out);
}

static void test_fog_exceptional_values(void)
{
    assert_exceptional_fog_values(FOG_MODE_LINEAR, 1.0f, 1.0f);
    assert_exceptional_fog_values(FOG_MODE_LINEAR_ABS, 1.0f, 1.0f);
    assert_exceptional_fog_values(FOG_MODE_EXP, 1.0f, 1.0f);
    assert_exceptional_fog_values(FOG_MODE_EXP_ABS, 0.0f, 0.0f);
    assert_exceptional_fog_values(FOG_MODE_EXP2, 0.0f, 0.0f);
    assert_exceptional_fog_values(FOG_MODE_EXP2_ABS, 0.0f, 0.0f);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/nv2a/fog/abs-planar-matches-planar-generation",
                    test_abs_planar_matches_planar_generation);
    g_test_add_func("/nv2a/fog/spec-alpha-distance-is-unclamped",
                    test_spec_alpha_fog_distance_is_unclamped);
    g_test_add_func("/nv2a/fog/disabled", test_fog_disabled);
    g_test_add_func("/nv2a/fog/abs-applies-to-distance-before-factor",
                    test_fog_abs_applies_to_distance_before_factor);
    g_test_add_func("/nv2a/fog/non-abs-modes-do-not-abs-distance",
                    test_fog_non_abs_modes_do_not_abs_distance);
    g_test_add_func("/nv2a/fog/exceptional-values",
                    test_fog_exceptional_values);
    return g_test_run();
}
