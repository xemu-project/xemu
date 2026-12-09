/*
 * Unit tests for Xbox NV2A DRAW_ARRAYS batch tracking
 */

#include "qemu/osdep.h"
#include <glib.h>
#include "hw/xbox/nv2a/nv2a_int.h"

static void add_draw(PGRAPHState *pg, int32_t start, int32_t count)
{
    pg->draw_arrays_start[pg->draw_arrays_length] = start;
    pg->draw_arrays_count[pg->draw_arrays_length] = count;
    pg->draw_arrays_length++;
}

static void test_single_draw(void)
{
    PGRAPHState *pg = g_new0(PGRAPHState, 1);
    pgraph_reset_draw_arrays(pg);

    add_draw(pg, 4, 3);

    g_assert_cmpuint(pgraph_get_draw_arrays_last_element(pg), ==, 6);
    g_free(pg);
}

static void test_out_of_order_draws(void)
{
    PGRAPHState *pg = g_new0(PGRAPHState, 1);
    pgraph_reset_draw_arrays(pg);

    /* Vertices 3-5 are drawn before vertices 0-2, so the last vertex
     * submitted is 2 even though the highest index referenced is 5. */
    add_draw(pg, 3, 3);
    add_draw(pg, 0, 3);

    g_assert_cmpuint(pgraph_get_draw_arrays_last_element(pg), ==, 2);
    g_free(pg);
}

static void test_in_order_draws(void)
{
    PGRAPHState *pg = g_new0(PGRAPHState, 1);
    pgraph_reset_draw_arrays(pg);

    add_draw(pg, 0, 3);
    add_draw(pg, 10, 4);

    g_assert_cmpuint(pgraph_get_draw_arrays_last_element(pg), ==, 13);
    g_free(pg);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    g_test_add_func("/xbox/draw_arrays/single_draw", test_single_draw);
    g_test_add_func("/xbox/draw_arrays/out_of_order_draws",
                    test_out_of_order_draws);
    g_test_add_func("/xbox/draw_arrays/in_order_draws", test_in_order_draws);

    return g_test_run();
}
