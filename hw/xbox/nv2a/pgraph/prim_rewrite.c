/*
 * Geforce NV2A PGRAPH Primitive Rewrite
 *
 * Rewrites NV2A primitives as indexed lists of points, lines or triangles,
 * with a record per output primitive. The host assembles the list as usual;
 * the vertex shader reads the record to compute what is constant across the
 * primitive (depth plane, flat colors).
 *
 * Copyright (c) 2026 Matt Borgerson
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
#include "qemu/host-utils.h"
#include "prim_rewrite.h"

void pgraph_prim_rewrite_init(PrimRewriteBuf *buf)
{
    memset(buf, 0, sizeof(*buf));
}

void pgraph_prim_rewrite_finalize(PrimRewriteBuf *buf)
{
    g_free(buf->records);
    g_free(buf->indices);
    g_free(buf->leads);
    pgraph_prim_rewrite_init(buf);
}

static void ensure_capacity(PrimRewriteBuf *buf, unsigned int needed)
{
    if (needed <= buf->capacity) {
        return;
    }
    buf->capacity = MAX(needed, buf->capacity * 2);
    buf->records =
        g_realloc(buf->records,
                  (size_t)buf->capacity * PRIM_RECORD_WORDS * sizeof(uint32_t));
    buf->indices =
        g_realloc(buf->indices, (size_t)buf->capacity * 3 * sizeof(uint32_t));
}

enum ShaderPrimitiveMode
pgraph_prim_rewrite_get_output_mode(enum ShaderPrimitiveMode primitive_mode,
                                    enum ShaderPolygonMode polygon_mode)
{
    switch (primitive_mode) {
    case PRIM_TYPE_POINTS:
        return PRIM_TYPE_POINTS;
    case PRIM_TYPE_LINES:
    case PRIM_TYPE_LINE_STRIP:
    case PRIM_TYPE_LINE_LOOP:
        return PRIM_TYPE_LINES;
    case PRIM_TYPE_TRIANGLES:
    case PRIM_TYPE_TRIANGLE_STRIP:
    case PRIM_TYPE_TRIANGLE_FAN:
    case PRIM_TYPE_QUADS:
    case PRIM_TYPE_QUAD_STRIP:
    case PRIM_TYPE_POLYGON:
        switch (polygon_mode) {
        case POLY_MODE_POINT:
            return PRIM_TYPE_POINTS;
        case POLY_MODE_LINE:
            return PRIM_TYPE_LINES;
        default:
            return PRIM_TYPE_TRIANGLES;
        }
    default:
        assert(!"Unexpected primitive mode");
        return primitive_mode;
    }
}

static unsigned int max_output_prims(const PrimAssemblyState *mode,
                                     unsigned int count)
{
    /* Polygons become 1 triangle, or 3 lines or points, per triangle */
    unsigned int per_tri = mode->polygon_mode == POLY_MODE_FILL ? 1 : 3;
    unsigned int per_quad = mode->polygon_mode == POLY_MODE_FILL ? 2 : 4;

    switch (mode->primitive_mode) {
    case PRIM_TYPE_POINTS:
        return count;
    case PRIM_TYPE_LINES:
        return count / 2;
    case PRIM_TYPE_LINE_STRIP:
        return count >= 2 ? count - 1 : 0;
    case PRIM_TYPE_LINE_LOOP:
        return count >= 2 ? count : 0;
    case PRIM_TYPE_TRIANGLES:
        return (count / 3) * per_tri;
    case PRIM_TYPE_TRIANGLE_STRIP:
    case PRIM_TYPE_TRIANGLE_FAN:
        return count >= 3 ? (count - 2) * per_tri : 0;
    case PRIM_TYPE_POLYGON:
        if (mode->polygon_mode == POLY_MODE_FILL) {
            return count >= 3 ? count - 2 : 0;
        }
        return count >= 3 ? count : 0;
    case PRIM_TYPE_QUADS:
        return (count / 4) * per_quad;
    case PRIM_TYPE_QUAD_STRIP:
        return count >= 4 ? ((count - 2) / 2) * per_quad : 0;
    default:
        return 0;
    }
}

typedef struct Plane {
    uint32_t v[3];
} Plane;

static const Plane no_plane = { { PRIM_RECORD_NO_PLANE, 0, 0 } };

static inline uint32_t idx_at(const uint32_t *idx, unsigned int i,
                              uint32_t base)
{
    return idx ? idx[i] : base + i;
}

static inline void emit(PrimRewrite *r, uint32_t v0, uint32_t v1, uint32_t v2,
                        uint32_t pv, Plane plane)
{
    uint32_t *rec = &r->records[r->num_prims++ * PRIM_RECORD_WORDS];

    rec[0] = v0;
    rec[1] = v1;
    rec[2] = v2;
    rec[PRIM_RECORD_PROVOKING] = pv;
    rec[PRIM_RECORD_PLANE + 0] = plane.v[0];
    rec[PRIM_RECORD_PLANE + 1] = plane.v[1];
    rec[PRIM_RECORD_PLANE + 2] = plane.v[2];
    rec[7] = 0;
}

static inline void emit_point(PrimRewrite *r, uint32_t v, uint32_t pv,
                              Plane plane)
{
    emit(r, v, 0, 0, pv, plane);
}

static inline void emit_line(PrimRewrite *r, uint32_t a, uint32_t b,
                             uint32_t pv, Plane plane)
{
    emit(r, a, b, 0, pv, plane);
}

static void emit_polygon_tri(PrimRewrite *r, const PrimAssemblyState *mode,
                             uint32_t a, uint32_t b, uint32_t c, uint32_t pv)
{
    Plane plane = { { a, b, c } };

    switch (mode->polygon_mode) {
    case POLY_MODE_FILL:
        emit(r, a, b, c, pv, plane);
        break;
    case POLY_MODE_LINE:
        emit_line(r, a, b, pv, plane);
        emit_line(r, b, c, pv, plane);
        emit_line(r, c, a, pv, plane);
        break;
    case POLY_MODE_POINT:
        emit_point(r, a, pv, plane);
        emit_point(r, b, pv, plane);
        emit_point(r, c, pv, plane);
        break;
    }
}

static void rewrite_points(PrimRewrite *r, const uint32_t *idx, uint32_t base,
                           unsigned int count)
{
    for (unsigned int i = 0; i < count; i++) {
        uint32_t v = idx_at(idx, i, base);

        emit_point(r, v, v, no_plane);
    }
}

static void rewrite_lines(PrimRewrite *r, const PrimAssemblyState *mode,
                          const uint32_t *idx, uint32_t base,
                          unsigned int count, unsigned int step, bool loop)
{
    if (count < 2) {
        return;
    }

    for (unsigned int i = 0; i + 1 < count; i += step) {
        uint32_t v0 = idx_at(idx, i, base);
        uint32_t v1 = idx_at(idx, i + 1, base);

        emit_line(r, v0, v1, mode->last_provoking ? v1 : v0, no_plane);
    }

    if (loop) {
        uint32_t v0 = idx_at(idx, count - 1, base);
        uint32_t v1 = idx_at(idx, 0, base);

        emit_line(r, v0, v1, mode->last_provoking ? v1 : v0, no_plane);
    }
}

static void rewrite_triangles(PrimRewrite *r, const PrimAssemblyState *mode,
                              const uint32_t *idx, uint32_t base,
                              unsigned int count)
{
    for (unsigned int i = 0; i + 2 < count; i += 3) {
        uint32_t v0 = idx_at(idx, i, base);
        uint32_t v1 = idx_at(idx, i + 1, base);
        uint32_t v2 = idx_at(idx, i + 2, base);

        emit_polygon_tri(r, mode, v0, v1, v2, mode->last_provoking ? v2 : v0);
    }
}

static void rewrite_triangle_strip(PrimRewrite *r,
                                   const PrimAssemblyState *mode,
                                   const uint32_t *idx, uint32_t base,
                                   unsigned int count)
{
    for (unsigned int i = 0; i + 2 < count; i++) {
        uint32_t v0 = idx_at(idx, i, base);
        uint32_t v1 = idx_at(idx, i + 1, base);
        uint32_t v2 = idx_at(idx, i + 2, base);
        uint32_t pv = mode->last_provoking ? v2 : v0;

        if (i & 1) {
            emit_polygon_tri(r, mode, v0, v2, v1, pv);
        } else {
            emit_polygon_tri(r, mode, v0, v1, v2, pv);
        }
    }
}

static void rewrite_triangle_fan(PrimRewrite *r, const PrimAssemblyState *mode,
                                 const uint32_t *idx, uint32_t base,
                                 unsigned int count)
{
    if (count < 3) {
        return;
    }

    uint32_t hub = idx_at(idx, 0, base);

    for (unsigned int i = 0; i + 2 < count; i++) {
        uint32_t v1 = idx_at(idx, i + 1, base);
        uint32_t v2 = idx_at(idx, i + 2, base);

        emit_polygon_tri(r, mode, v1, v2, hub, mode->last_provoking ? v2 : v1);
    }
}

static void rewrite_polygon(PrimRewrite *r, const PrimAssemblyState *mode,
                            const uint32_t *idx, uint32_t base,
                            unsigned int count)
{
    if (count < 3) {
        return;
    }

    uint32_t hub = idx_at(idx, 0, base);

    if (mode->polygon_mode == POLY_MODE_FILL) {
        for (unsigned int i = 0; i + 2 < count; i++) {
            uint32_t v1 = idx_at(idx, i + 1, base);
            uint32_t v2 = idx_at(idx, i + 2, base);
            Plane plane = { { v1, v2, hub } };

            emit(r, v1, v2, hub, hub, plane);
        }
        return;
    }

    /*
     * Outline only, each edge or vertex taking the plane of the fan triangle
     * it belongs to.
     */
    for (unsigned int i = 0; i < count; i++) {
        unsigned int tri = i < 2 ? 0 : MIN(i - 1, count - 3);
        Plane plane = { { idx_at(idx, tri + 1, base),
                          idx_at(idx, tri + 2, base), hub } };
        uint32_t v0 = idx_at(idx, i, base);

        if (mode->polygon_mode == POLY_MODE_LINE) {
            uint32_t v1 = idx_at(idx, (i + 1) % count, base);

            emit_line(r, v0, v1, hub, plane);
        } else {
            emit_point(r, v0, hub, plane);
        }
    }
}

static void rewrite_quads(PrimRewrite *r, const PrimAssemblyState *mode,
                          const uint32_t *idx, uint32_t base,
                          unsigned int count)
{
    for (unsigned int i = 0; i + 3 < count; i += 4) {
        uint32_t v0 = idx_at(idx, i, base);
        uint32_t v1 = idx_at(idx, i + 1, base);
        uint32_t v2 = idx_at(idx, i + 2, base);
        uint32_t v3 = idx_at(idx, i + 3, base);
        Plane a = { { v0, v1, v2 } };
        Plane b = { { v0, v2, v3 } };

        switch (mode->polygon_mode) {
        case POLY_MODE_FILL:
            emit(r, v1, v2, v0, v3, a);
            emit(r, v2, v3, v0, v3, b);
            break;
        case POLY_MODE_LINE:
            emit_line(r, v0, v1, v3, a);
            emit_line(r, v1, v2, v3, a);
            emit_line(r, v2, v3, v3, b);
            emit_line(r, v3, v0, v3, b);
            break;
        case POLY_MODE_POINT:
            emit_point(r, v0, v3, a);
            emit_point(r, v1, v3, a);
            emit_point(r, v2, v3, a);
            emit_point(r, v3, v3, b);
            break;
        }
    }
}

static void rewrite_quad_strip(PrimRewrite *r, const PrimAssemblyState *mode,
                               const uint32_t *idx, uint32_t base,
                               unsigned int count)
{
    for (unsigned int i = 0; i + 3 < count; i += 2) {
        uint32_t v0 = idx_at(idx, i, base);
        uint32_t v1 = idx_at(idx, i + 1, base);
        uint32_t v2 = idx_at(idx, i + 2, base);
        uint32_t v3 = idx_at(idx, i + 3, base);
        Plane a = { { v2, v0, v1 } };
        Plane b = { { v2, v1, v3 } };

        switch (mode->polygon_mode) {
        case POLY_MODE_FILL:
            emit(r, v0, v1, v2, v3, a);
            emit(r, v2, v1, v3, v3, b);
            break;
        case POLY_MODE_LINE:
            emit_line(r, v0, v1, v3, a);
            emit_line(r, v1, v3, v3, b);
            emit_line(r, v3, v2, v3, b);
            emit_line(r, v2, v0, v3, a);
            break;
        case POLY_MODE_POINT:
            emit_point(r, v0, v3, a);
            emit_point(r, v1, v3, a);
            emit_point(r, v2, v3, a);
            emit_point(r, v3, v3, b);
            break;
        }
    }
}

static void rewrite(PrimRewrite *r, const PrimAssemblyState *mode,
                    const uint32_t *idx, uint32_t base, unsigned int count)
{
    switch (mode->primitive_mode) {
    case PRIM_TYPE_POINTS:
        rewrite_points(r, idx, base, count);
        break;
    case PRIM_TYPE_LINES:
        rewrite_lines(r, mode, idx, base, count, 2, false);
        break;
    case PRIM_TYPE_LINE_STRIP:
        rewrite_lines(r, mode, idx, base, count, 1, false);
        break;
    case PRIM_TYPE_LINE_LOOP:
        rewrite_lines(r, mode, idx, base, count, 1, true);
        break;
    case PRIM_TYPE_TRIANGLES:
        rewrite_triangles(r, mode, idx, base, count);
        break;
    case PRIM_TYPE_TRIANGLE_STRIP:
        rewrite_triangle_strip(r, mode, idx, base, count);
        break;
    case PRIM_TYPE_TRIANGLE_FAN:
        rewrite_triangle_fan(r, mode, idx, base, count);
        break;
    case PRIM_TYPE_QUADS:
        rewrite_quads(r, mode, idx, base, count);
        break;
    case PRIM_TYPE_QUAD_STRIP:
        rewrite_quad_strip(r, mode, idx, base, count);
        break;
    case PRIM_TYPE_POLYGON:
        rewrite_polygon(r, mode, idx, base, count);
        break;
    default:
        assert(!"Unexpected primitive mode");
        break;
    }
}

/* Limits the size of PrimRewriteBuf.leads */
#define MAX_LEAD_VERTICES (1 << 20)

static bool try_lead(PrimRewriteBuf *buf, uint32_t num_vertices,
                     uint32_t vertex, uint32_t prim)
{
    if (vertex >= num_vertices || buf->leads[vertex].stamp == buf->stamp) {
        return false;
    }
    buf->leads[vertex].stamp = buf->stamp;
    buf->leads[vertex].prim = prim;
    return true;
}

static void rotate(uint32_t *rec, unsigned int first)
{
    uint32_t v[3] = { rec[0], rec[1], rec[2] };

    for (unsigned int i = 0; i < 3; i++) {
        rec[i] = v[(first + i) % 3];
    }
}

static void build_indices(PrimRewriteBuf *buf, PrimRewrite *r,
                          const PrimAssemblyState *mode)
{
    unsigned int verts_per_prim;
    switch (pgraph_prim_rewrite_get_output_mode(mode->primitive_mode,
                                                mode->polygon_mode)) {
    case PRIM_TYPE_POINTS:
        verts_per_prim = 1;
        break;
    case PRIM_TYPE_LINES:
        verts_per_prim = 2;
        break;
    default:
        verts_per_prim = 3;
        break;
    }

    uint32_t num_vertices = MIN(mode->lead_index, MAX_LEAD_VERTICES);
    if (num_vertices > buf->leads_capacity) {
        buf->leads_capacity = pow2ceil(num_vertices);
        buf->leads =
            g_realloc(buf->leads, buf->leads_capacity * sizeof(buf->leads[0]));
        memset(buf->leads, 0, buf->leads_capacity * sizeof(buf->leads[0]));
        buf->stamp = 0;
    }
    if (++buf->stamp == 0) {
        memset(buf->leads, 0, buf->leads_capacity * sizeof(buf->leads[0]));
        buf->stamp = 1;
    }

    for (unsigned int i = 0; i < r->num_prims; i++) {
        uint32_t *rec = &r->records[i * PRIM_RECORD_WORDS];

        if (verts_per_prim < 3) {
            /* Reversing a line could change which pixels it covers */
            try_lead(buf, num_vertices, rec[0], i);
            continue;
        }

        if (mode->flat_shading) {
            /* Lead with the provoking vertex, as its colors are needed */
            for (unsigned int j = 0; j < 3; j++) {
                if (rec[j] == rec[PRIM_RECORD_PROVOKING]) {
                    rotate(rec, j);
                    break;
                }
            }
            try_lead(buf, num_vertices, rec[0], i);
            continue;
        }

        for (unsigned int j = 0; j < 3; j++) {
            if (try_lead(buf, num_vertices, rec[j], i)) {
                rotate(rec, j);
                break;
            }
        }
    }

    for (unsigned int i = 0; i < r->num_prims; i++) {
        uint32_t *rec = &r->records[i * PRIM_RECORD_WORDS];

        r->indices[r->num_indices++] = mode->lead_index + i;
        for (unsigned int j = 1; j < verts_per_prim; j++) {
            uint32_t v = rec[j];
            if (v < num_vertices && buf->leads[v].stamp == buf->stamp) {
                v = mode->lead_index + buf->leads[v].prim;
            }
            r->indices[r->num_indices++] = v;
        }
    }
}

PrimRewrite pgraph_prim_rewrite_ranges(PrimRewriteBuf *buf,
                                       PrimAssemblyState mode,
                                       const int32_t *starts,
                                       const int32_t *counts,
                                       unsigned int num_ranges)
{
    PrimRewrite result = { .lead_index = mode.lead_index };

    unsigned int max_prims = 0;
    for (unsigned int i = 0; i < num_ranges; i++) {
        max_prims += max_output_prims(&mode, counts[i]);
    }

    ensure_capacity(buf, max_prims);
    result.records = buf->records;
    result.indices = buf->indices;

    for (unsigned int i = 0; i < num_ranges; i++) {
        rewrite(&result, &mode, NULL, starts[i], counts[i]);
    }

    assert(result.num_prims <= max_prims);
    build_indices(buf, &result, &mode);
    return result;
}

PrimRewrite pgraph_prim_rewrite_indexed(PrimRewriteBuf *buf,
                                        PrimAssemblyState mode,
                                        const uint32_t *input_indices,
                                        unsigned int num_input_indices)
{
    PrimRewrite result = { .lead_index = mode.lead_index };

    unsigned int max_prims = max_output_prims(&mode, num_input_indices);

    ensure_capacity(buf, max_prims);
    result.records = buf->records;
    result.indices = buf->indices;

    rewrite(&result, &mode, input_indices, 0, num_input_indices);

    assert(result.num_prims <= max_prims);
    build_indices(buf, &result, &mode);
    return result;
}
