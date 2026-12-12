/*
 * Unit tests for Xbox NV2A inline vertex attribute value conversion
 */

#include "qemu/osdep.h"
#include <glib.h>
#include <math.h>
#include "hw/xbox/nv2a/nv2a_int.h"
#include "hw/xbox/nv2a/nv2a_regs.h"

#define EPSILON 0.0001f

static void assert_vec4_near(const float actual[4], float x, float y, float z,
                             float w)
{
    const float expected[4] = { x, y, z, w };

    for (int i = 0; i < 4; i++) {
        g_assert_cmpfloat_with_epsilon(actual[i], expected[i], EPSILON);
    }
}

static void convert(VertexAttribute *attr, uint32_t format, uint32_t count,
                    uint32_t size, const void *data)
{
    memset(attr, 0, sizeof(*attr));
    attr->format = format;
    attr->count = count;
    attr->size = size;
    pgraph_update_inline_value(attr, data);
}

static void test_ub_d3d(void)
{
    VertexAttribute attr;
    const uint8_t bgra[] = { 0x20, 0x80, 0xE0, 0x7F };

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_D3D, 4, 1, bgra);
    assert_vec4_near(attr.inline_value, 0xE0 / 255.0f, 0x80 / 255.0f,
                     0x20 / 255.0f, 0x7F / 255.0f);
}

static void test_ub_ogl(void)
{
    VertexAttribute attr;
    const uint8_t rgba[] = { 0x20, 0x80, 0xE0, 0x7F };

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_OGL, 4, 1, rgba);
    assert_vec4_near(attr.inline_value, 0x20 / 255.0f, 0x80 / 255.0f,
                     0xE0 / 255.0f, 0x7F / 255.0f);

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_OGL, 3, 1, rgba);
    assert_vec4_near(attr.inline_value, 0x20 / 255.0f, 0x80 / 255.0f,
                     0xE0 / 255.0f, 1.0f);
}

static void test_s1(void)
{
    VertexAttribute attr;
    const int16_t data[] = { 32767, -32768, 0 };

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_S1, 3, 2, data);
    assert_vec4_near(attr.inline_value, 1.0f, -1.0f, 0.0f, 1.0f);
}

static void test_f(void)
{
    VertexAttribute attr;
    const float data[] = { 1.5f, -2.25f };

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F, 2, 4, data);
    assert_vec4_near(attr.inline_value, 1.5f, -2.25f, 0.0f, 1.0f);
}

static void test_s32k(void)
{
    VertexAttribute attr;
    const int16_t data[] = { 5, -7, 32767, -32768 };

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_S32K, 4, 2, data);
    assert_vec4_near(attr.inline_value, 5.0f, -7.0f, 32767.0f, -32768.0f);
}

static void test_cmp(void)
{
    VertexAttribute attr;
    const int32_t packed = 0x3FF | (0x401 << 11) | (0x100 << 22);

    convert(&attr, NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_CMP, 1, 4, &packed);
    assert_vec4_near(attr.inline_value, 1.0f, -1.0f, 256.0f / 511.0f, 1.0f);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    g_test_add_func("/xbox/inline_value/ub_d3d", test_ub_d3d);
    g_test_add_func("/xbox/inline_value/ub_ogl", test_ub_ogl);
    g_test_add_func("/xbox/inline_value/s1", test_s1);
    g_test_add_func("/xbox/inline_value/f", test_f);
    g_test_add_func("/xbox/inline_value/s32k", test_s32k);
    g_test_add_func("/xbox/inline_value/cmp", test_cmp);

    return g_test_run();
}
