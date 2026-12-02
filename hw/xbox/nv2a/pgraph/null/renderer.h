/*
 * Geforce NV2A PGRAPH NULL Renderer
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

#ifndef HW_XBOX_NV2A_PGRAPH_NULL_RENDERER_H
#define HW_XBOX_NV2A_PGRAPH_NULL_RENDERER_H

#include "qemu/osdep.h"
#ifdef CONFIG_OPENGL
#include <epoxy/gl.h>
#endif

struct PGRAPHNullState {
#ifdef CONFIG_OPENGL
    GLuint blank_texture;
#else
    uint32_t blank_texture;
#endif
};

#endif // HW_XBOX_NV2A_PGRAPH_NULL_RENDERER_H
