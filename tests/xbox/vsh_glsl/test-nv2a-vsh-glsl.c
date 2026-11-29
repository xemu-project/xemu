/*
 * Unit tests for Xbox NV2A vertex shader GLSL generation
 */

#include "qemu/osdep.h"
#include <glib.h>
#include "hw/xbox/nv2a/pgraph/glsl/vsh.h"

#define OUTPUT_REG_POS 0
#define OUTPUT_REG_PTS 6
#define TEST_SCALE_FACTOR 3
#define TEST_POINT_SIZE 2.5f

void pgraph_get_inline_values(PGRAPHState *pg, uint16_t attrs,
                              float values[NV2A_VERTEXSHADER_ATTRIBUTES][4],
                              int *count);
void pgraph_get_inline_values(PGRAPHState *pg, uint16_t attrs,
                              float values[NV2A_VERTEXSHADER_ATTRIBUTES][4],
                              int *count)
{
    if (count) {
        *count = 0;
    }
}

static void make_mov_output(uint32_t token[4], uint32_t out_idx,
                            uint32_t writemask, uint32_t in_v_idx, bool final)
{
    token[0] = 0;
    token[1] = (1 << 21) | ((in_v_idx & 0xF) << 9) | 0x1B;
    token[2] = (2 << 26) | (2 << 11);
    token[3] = (final ? 1 : 0) | (2 << 28) | ((out_idx & 0xFF) << 3) |
               (1 << 11) | ((writemask & 0xF) << 12);
}

static char *generate_shader(const VshState *state)
{
    GenVshGlslOptions opts = { 0 };
    MString *generated = pgraph_glsl_gen_vsh(state, opts);
    char *shader = g_strdup(mstring_get_str(generated));
    mstring_unref(generated);
    return shader;
}

static unsigned int count_occurrences(const char *haystack, const char *needle)
{
    unsigned int count = 0;
    const char *pos = haystack;

    while ((pos = strstr(pos, needle)) != NULL) {
        count++;
        pos += strlen(needle);
    }

    return count;
}

static void assert_point_size_scaled_once(const char *shader)
{
    g_assert_nonnull(strstr(shader, "  gl_PointSize = oPts.x * 3;\n"));
    g_assert_cmpuint(count_occurrences(shader, "oPts.x * 3"), ==, 1);
}

static VshState make_test_state(void)
{
    VshState state = { 0 };

    state.surface_scale_factor = TEST_SCALE_FACTOR;
    state.point_size = TEST_POINT_SIZE;

    return state;
}

static void make_programmable_state(VshState *state, uint32_t out_idx)
{
    state->is_fixed_function = false;
    state->programmable.program_length = 1;
    make_mov_output(state->programmable.program_data[0], out_idx, 0xF, 0, true);
}

static void test_programmable_point_size_scaled_once(void)
{
    VshState state = make_test_state();
    make_programmable_state(&state, OUTPUT_REG_PTS);
    state.point_params_enable = true;

    char *shader = generate_shader(&state);

    assert_point_size_scaled_once(shader);
    g_free(shader);
}

static void test_programmable_fixed_point_size_scaled_once(void)
{
    VshState state = make_test_state();
    make_programmable_state(&state, OUTPUT_REG_POS);
    state.point_params_enable = false;

    char *shader = generate_shader(&state);

    g_assert_nonnull(strstr(shader, "  oPts.x = 2.500000;\n"));
    assert_point_size_scaled_once(shader);
    g_free(shader);
}

static void test_fixed_function_fixed_point_size_scaled_once(void)
{
    VshState state = make_test_state();
    state.is_fixed_function = true;
    state.point_params_enable = false;

    char *shader = generate_shader(&state);

    g_assert_nonnull(strstr(shader, "  oPts.x = 2.500000;\n"));
    assert_point_size_scaled_once(shader);
    g_free(shader);
}

static void test_fixed_function_point_params_scaled_once(void)
{
    VshState state = make_test_state();
    state.is_fixed_function = true;
    state.point_params_enable = true;

    char *shader = generate_shader(&state);

    g_assert_nonnull(strstr(shader,
                            "  oPts.x = clamp(oPts.x * pointParams[3] + "
                            "pointParams[7], ptMinSize, ptMaxSize);\n"));
    assert_point_size_scaled_once(shader);
    g_free(shader);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    g_test_add_func("/nv2a/vsh/programmable-point-size-scaled-once",
                    test_programmable_point_size_scaled_once);
    g_test_add_func("/nv2a/vsh/programmable-fixed-point-size-scaled-once",
                    test_programmable_fixed_point_size_scaled_once);
    g_test_add_func("/nv2a/vsh/fixed-function-fixed-point-size-scaled-once",
                    test_fixed_function_fixed_point_size_scaled_once);
    g_test_add_func("/nv2a/vsh/fixed-function-point-params-scaled-once",
                    test_fixed_function_point_params_scaled_once);

    return g_test_run();
}
