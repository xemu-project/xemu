/*
 * Unit tests for Xbox NV2A point size state updates
 */

#include "qemu/osdep.h"
#include <glib.h>
#include "hw/xbox/nv2a/nv2a_regs.h"
#include "hw/xbox/nv2a/pgraph/pgraph.h"

static void test_point_size_ignored_inside_begin_end(void)
{
    PGRAPHState *pg = g_new0(PGRAPHState, 1);

    pg->primitive_mode = NV097_SET_BEGIN_END_OP_END;
    pgraph_set_point_size(pg, 4);
    g_assert_cmpuint(pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE), ==, 4);

    pg->primitive_mode = NV097_SET_BEGIN_END_OP_POINTS;
    pgraph_set_point_size(pg, 32);
    g_assert_cmpuint(pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE), ==, 4);

    pg->primitive_mode = NV097_SET_BEGIN_END_OP_TRIANGLES;
    pgraph_set_point_size(pg, 32);
    g_assert_cmpuint(pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE), ==, 4);

    pg->primitive_mode = NV097_SET_BEGIN_END_OP_END;
    pgraph_set_point_size(pg, 16);
    g_assert_cmpuint(pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE), ==, 16);

    g_free(pg);
}

static void test_point_size_maximum(void)
{
    PGRAPHState *pg = g_new0(PGRAPHState, 1);

    pg->primitive_mode = NV097_SET_BEGIN_END_OP_END;
    pgraph_set_point_size(pg, NV097_SET_POINT_SIZE_V_MAX);
    g_assert_cmpuint(pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE), ==,
                     NV097_SET_POINT_SIZE_V_MAX);

    pgraph_set_point_size(pg, NV097_SET_POINT_SIZE_V_MAX + 1);
    g_assert_cmpuint(pgraph_reg_r(pg, NV_PGRAPH_POINTSIZE), ==,
                     NV097_SET_POINT_SIZE_V_MAX);

    g_free(pg);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/nv2a/point-size/ignored-inside-begin-end",
                    test_point_size_ignored_inside_begin_end);
    g_test_add_func("/nv2a/point-size/maximum", test_point_size_maximum);
    return g_test_run();
}
