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

#ifndef HW_XBOX_NV2A_PGRAPH_PRIM_REWRITE_H
#define HW_XBOX_NV2A_PGRAPH_PRIM_REWRITE_H

#include <stdbool.h>
#include <stdint.h>
#include "vsh_regs.h"

/*
 * Primitives are drawn as indexed lists. The first index of each primitive is
 * a lead index, numbered from PrimAssemblyState.lead_index, that selects the
 * record describing the primitive. A vertex that leads a primitive is always
 * referred to by that lead index, so that it is only shaded once. The
 * remaining indices are plain vertices.
 *
 * Records are:
 *
 *   [0..2] vertices to rasterize, starting with the one the lead index stands
 *          for (1 for points, 2 for lines, 3 for triangles)
 *   [3]    provoking vertex for flat shading
 *   [4..6] vertices of the triangle that defines the depth plane, or
 *          PRIM_RECORD_NO_PLANE in [4] for points and lines that are not part
 *          of a polygon
 */
#define PRIM_RECORD_WORDS 8
#define PRIM_RECORD_PROVOKING 3
#define PRIM_RECORD_PLANE 4
#define PRIM_RECORD_NO_PLANE 0xFFFFFFFF

typedef struct PrimRewriteBuf {
    uint32_t *records;
    uint32_t *indices;
    unsigned int capacity; /* in primitives */

    /* Primitive led by each vertex, valid where the stamp is current */
    struct {
        uint32_t stamp;
        uint32_t prim;
    } *leads;
    unsigned int leads_capacity;
    uint32_t stamp;
} PrimRewriteBuf;

/* Arrays point into PrimRewriteBuf; do NOT free */
typedef struct PrimRewrite {
    uint32_t *records;
    uint32_t *indices;
    unsigned int num_prims;
    unsigned int num_indices;
    uint32_t lead_index;
} PrimRewrite;

typedef struct PrimAssemblyState {
    enum ShaderPrimitiveMode primitive_mode;
    enum ShaderPolygonMode polygon_mode;
    bool last_provoking;
    bool flat_shading;
    /* Must be greater than every vertex index of the draw */
    uint32_t lead_index;
} PrimAssemblyState;

void pgraph_prim_rewrite_init(PrimRewriteBuf *buf);
void pgraph_prim_rewrite_finalize(PrimRewriteBuf *buf);

/* Returns PRIM_TYPE_POINTS, PRIM_TYPE_LINES or PRIM_TYPE_TRIANGLES */
enum ShaderPrimitiveMode
pgraph_prim_rewrite_get_output_mode(enum ShaderPrimitiveMode primitive_mode,
                                    enum ShaderPolygonMode polygon_mode);

PrimRewrite pgraph_prim_rewrite_indexed(PrimRewriteBuf *buf,
                                        PrimAssemblyState mode,
                                        const uint32_t *input_indices,
                                        unsigned int num_input_indices);

PrimRewrite pgraph_prim_rewrite_ranges(PrimRewriteBuf *buf,
                                       PrimAssemblyState mode,
                                       const int32_t *starts,
                                       const int32_t *counts,
                                       unsigned int num_ranges);

static inline PrimRewrite pgraph_prim_rewrite_sequential(PrimRewriteBuf *buf,
                                                         PrimAssemblyState mode,
                                                         int32_t start,
                                                         int32_t count)
{
    return pgraph_prim_rewrite_ranges(buf, mode, &start, &count, 1);
}

#endif
