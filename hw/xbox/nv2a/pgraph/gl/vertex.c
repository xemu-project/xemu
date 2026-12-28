/*
 * Geforce NV2A PGRAPH OpenGL Renderer
 *
 * Copyright (c) 2012 espes
 * Copyright (c) 2015 Jannik Vogel
 * Copyright (c) 2018-2024 Matt Borgerson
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

#include "qemu/units.h"
#include "hw/xbox/nv2a/nv2a_regs.h"
#include "hw/xbox/nv2a/debug_gl.h"
#include <hw/xbox/nv2a/nv2a_int.h>
#include "debug.h"
#include "renderer.h"

static void update_memory_buffer(NV2AState *d, hwaddr addr, hwaddr size,
                                 bool quick)
{
    PGRAPHState *pg = &d->pgraph;
    PGRAPHGLState *r = pg->gl_renderer_state;

    glBindBuffer(GL_ARRAY_BUFFER, r->gl_memory_buffer);

    hwaddr end = TARGET_PAGE_ALIGN(addr + size);
    addr &= TARGET_PAGE_MASK;
    assert(end < memory_region_size(d->vram));

    pgraph_gl_download_surfaces_in_range_if_dirty(pg, addr, end - addr);

    static hwaddr last_addr, last_end;
    if (quick && (addr >= last_addr) && (end <= last_end)) {
        return;
    }
    last_addr = addr;
    last_end = end;

    size = end - addr;
    if (memory_region_test_and_clear_dirty(d->vram, addr, size,
                                           DIRTY_MEMORY_NV2A)) {
        glBufferSubData(GL_ARRAY_BUFFER, addr, size,
                        d->vram_ptr + addr);
        nv2a_profile_inc_counter(NV2A_PROF_GEOM_BUFFER_UPDATE_1);
    }
}

void pgraph_gl_update_entire_memory_buffer(NV2AState *d)
{
    PGRAPHState *pg = &d->pgraph;
    PGRAPHGLState *r = pg->gl_renderer_state;

    glBindBuffer(GL_ARRAY_BUFFER, r->gl_memory_buffer);
    glBufferSubData(GL_ARRAY_BUFFER, 0, memory_region_size(d->vram), d->vram_ptr);
}

static void bind_vertex_data(PGRAPHGLState *r, GLuint buffer, GLuint texture,
                             size_t offset)
{
    if (r->supported_extensions.shader_storage_buffer_object) {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,
                         PGRAPH_GL_VERTEX_DATA_BINDING, buffer);
    } else {
        glActiveTexture(GL_TEXTURE0 + PGRAPH_GL_VERTEX_DATA_TEXTURE_UNIT);
        glBindTexture(GL_TEXTURE_BUFFER, texture);
        glActiveTexture(GL_TEXTURE0);
    }
    r->vertex_data_offset = offset;
}

static void stream_buffer_respecify(PGRAPHGLState *r, StreamBuffer *stream,
                                    size_t size)
{
    stream->size = size;
    stream->offset = 0;

    if (!r->supported_extensions.buffer_storage) {
        glBindBuffer(GL_ARRAY_BUFFER, stream->gl_buffer);
        glBufferData(GL_ARRAY_BUFFER, size, NULL, GL_STREAM_DRAW);
        return;
    }

    /* Storage is immutable, so replace the buffer */
    const GLbitfield flags =
        GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glDeleteBuffers(1, &stream->gl_buffer);
    glGenBuffers(1, &stream->gl_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, stream->gl_buffer);
    glBufferStorage(GL_ARRAY_BUFFER, size, NULL, flags);
    stream->mapping = glMapBufferRange(GL_ARRAY_BUFFER, 0, size, flags);

    if (stream->gl_texture) {
        glBindTexture(GL_TEXTURE_BUFFER, stream->gl_texture);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_R32UI, stream->gl_buffer);
    }
}

/* Returns space for new data. Must be followed by stream_buffer_commit(). */
static void *stream_buffer_reserve(PGRAPHGLState *r, StreamBuffer *stream,
                                   size_t size, size_t alignment,
                                   size_t *offset)
{
    *offset = ROUND_UP(stream->offset, alignment);
    if (*offset + size > stream->size) {
        stream_buffer_respecify(
            r, stream, MAX(stream->size, MAX(4 * MiB, pow2ceil(size))));
        *offset = 0;
    }
    stream->offset = *offset + size;

    if (stream->mapping) {
        return stream->mapping + *offset;
    }

    glBindBuffer(GL_ARRAY_BUFFER, stream->gl_buffer);
    return glMapBufferRange(GL_ARRAY_BUFFER, *offset, size,
                            GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                                GL_MAP_UNSYNCHRONIZED_BIT);
}

static void stream_buffer_commit(StreamBuffer *stream)
{
    if (!stream->mapping) {
        glUnmapBuffer(GL_ARRAY_BUFFER);
    }
}

static size_t stream_buffer_append(PGRAPHGLState *r, StreamBuffer *stream,
                                   const void *data, size_t size,
                                   size_t alignment)
{
    size_t offset;
    void *ptr = stream_buffer_reserve(r, stream, size, alignment, &offset);
    memcpy(ptr, data, size);
    stream_buffer_commit(stream);
    return offset;
}

void pgraph_gl_bind_vertex_attributes(NV2AState *d, unsigned int min_element,
                                   unsigned int max_element, bool inline_data,
                                   unsigned int inline_stride,
                                   unsigned int provoking_element)
{
    PGRAPHState *pg = &d->pgraph;
    PGRAPHGLState *r = pg->gl_renderer_state;

    bool updated_memory_buffer = false;
    unsigned int num_elements = max_element - min_element + 1;

    if (inline_data) {
        NV2A_GL_DGROUP_BEGIN("%s (num_elements: %d inline stride: %d)",
                             __func__, num_elements, inline_stride);
    } else {
        NV2A_GL_DGROUP_BEGIN("%s (num_elements: %d)", __func__, num_elements);
    }

    memset(&pg->vertex_fetch, 0, sizeof(pg->vertex_fetch));

    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        VertexAttribute *attr = &pg->vertex_attributes[i];

        if (!attr->count) {
            continue;
        }

        NV2A_DPRINTF("vertex data array format=%d, count=%d, stride=%d\n",
                     attr->format, attr->count, attr->stride);

        nv2a_profile_inc_counter(NV2A_PROF_ATTR_BIND);
        hwaddr attrib_data_addr;
        size_t stride;

        hwaddr start = 0;
        if (inline_data) {
            attrib_data_addr = attr->inline_array_offset;
            stride = inline_stride;
        } else {
            hwaddr dma_len;
            uint8_t *attr_data = (uint8_t *)nv_dma_map(
                d, attr->dma_select ? pg->dma_vertex_b : pg->dma_vertex_a,
                &dma_len);
            assert(attr->offset < dma_len);
            attrib_data_addr = attr_data + attr->offset - d->vram_ptr;
            stride = attr->stride;
            start = attrib_data_addr + min_element * stride;
            update_memory_buffer(d, start, num_elements * stride,
                                        updated_memory_buffer);
            updated_memory_buffer = true;
        }

        uint32_t provoking_element_index = provoking_element - min_element;
        size_t element_size = attr->size * attr->count;
        assert(element_size <= sizeof(attr->inline_value));
        const uint8_t *last_entry;

        if (inline_data) {
            last_entry = (uint8_t*)pg->inline_array + attr->inline_array_offset;
        } else {
            last_entry = d->vram_ptr + start;
        }
        if (!stride) {
            // Stride of 0 indicates that only the first element should be
            // used.
            pgraph_update_inline_value(attr, last_entry);
            continue;
        }

        pg->vertex_fetch.format[i] = attr->format;
        pg->vertex_fetch.count[i] = attr->count;
        pg->vertex_fetch.offset[i] = attrib_data_addr;
        pg->vertex_fetch.stride[i] = stride;

        last_entry += stride * provoking_element_index;
        pgraph_update_inline_value(attr, last_entry);
    }

    if (!inline_data) {
        bind_vertex_data(r, r->gl_memory_buffer, r->gl_memory_texture, 0);
    }

    NV2A_GL_DGROUP_END();
}

unsigned int pgraph_gl_bind_inline_array(NV2AState *d)
{
    PGRAPHState *pg = &d->pgraph;
    PGRAPHGLState *r = pg->gl_renderer_state;

    unsigned int offset = 0;
    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        VertexAttribute *attr = &pg->vertex_attributes[i];
        if (attr->count == 0) {
            continue;
        }

        /* FIXME: Double check */
        offset = ROUND_UP(offset, attr->size);
        attr->inline_array_offset = offset;
        NV2A_DPRINTF("bind inline attribute %d size=%d, count=%d\n",
            i, attr->size, attr->count);
        offset += attr->size * attr->count;
        offset = ROUND_UP(offset, attr->size);
    }

    unsigned int vertex_size = offset;
    unsigned int index_count = pg->inline_array_length*4 / vertex_size;

    NV2A_DPRINTF("draw inline array %d, %d\n", vertex_size, index_count);

    nv2a_profile_inc_counter(NV2A_PROF_GEOM_BUFFER_UPDATE_2);
    size_t offset_in_stream =
        stream_buffer_append(r, &r->inline_vertex_stream, pg->inline_array,
                             pg->inline_array_length * 4, 4);
    bind_vertex_data(r, r->inline_vertex_stream.gl_buffer,
                     r->inline_vertex_stream.gl_texture, offset_in_stream);
    pgraph_gl_bind_vertex_attributes(d, 0, index_count-1, true, vertex_size,
                                  index_count-1);

    return index_count;
}

void pgraph_gl_bind_inline_buffer(NV2AState *d)
{
    PGRAPHState *pg = &d->pgraph;
    PGRAPHGLState *r = pg->gl_renderer_state;

    size_t attr_size = pg->inline_buffer_length * sizeof(float) * 4;
    int num_populated = 0;
    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        num_populated += pg->vertex_attributes[i].inline_buffer_populated;
    }

    size_t offset_in_stream = 0;
    uint8_t *ptr = NULL;
    if (num_populated) {
        ptr = stream_buffer_reserve(r, &r->inline_vertex_stream,
                                    num_populated * attr_size, 4,
                                    &offset_in_stream);
    }

    memset(&pg->vertex_fetch, 0, sizeof(pg->vertex_fetch));

    size_t offset = 0;
    for (int i = 0; i < NV2A_VERTEXSHADER_ATTRIBUTES; i++) {
        VertexAttribute *attr = &pg->vertex_attributes[i];
        if (!attr->inline_buffer_populated) {
            continue;
        }

        nv2a_profile_inc_counter(NV2A_PROF_GEOM_BUFFER_UPDATE_3);
        memcpy(ptr + offset, attr->inline_buffer, attr_size);

        pg->vertex_fetch.format[i] = NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F;
        pg->vertex_fetch.count[i] = 4;
        pg->vertex_fetch.offset[i] = offset;
        pg->vertex_fetch.stride[i] = sizeof(float) * 4;
        offset += attr_size;

        attr->inline_buffer_populated = false;
        memcpy(attr->inline_value,
               attr->inline_buffer + (pg->inline_buffer_length - 1) * 4,
               sizeof(attr->inline_value));
    }

    if (num_populated) {
        stream_buffer_commit(&r->inline_vertex_stream);
    }
    bind_vertex_data(r, r->inline_vertex_stream.gl_buffer,
                     r->inline_vertex_stream.gl_texture, offset_in_stream);
}

void pgraph_gl_draw_prims(PGRAPHState *pg, PrimRewrite prims)
{
    PGRAPHGLState *r = pg->gl_renderer_state;

    if (!prims.num_prims) {
        return;
    }

    size_t record_size = PRIM_RECORD_WORDS * sizeof(uint32_t);
    size_t record_offset =
        stream_buffer_append(r, &r->prim_record_stream, prims.records,
                             prims.num_prims * record_size, record_size);
    size_t index_offset = stream_buffer_append(
        r, &r->index_stream, prims.indices,
        prims.num_indices * sizeof(uint32_t), sizeof(uint32_t));

    if (r->supported_extensions.shader_storage_buffer_object) {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, PGRAPH_GL_PRIM_DATA_BINDING,
                         r->prim_record_stream.gl_buffer);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r->index_stream.gl_buffer);

    VshDrawParams params;
    int num_params = pgraph_glsl_get_vsh_draw_params(
        pg, &r->shader_binding->state.vsh, r->vertex_data_offset,
        prims.lead_index, record_offset / record_size, params);
    glUniform1uiv(r->shader_binding->draw_params_loc, num_params, params);
    glDrawElements(r->shader_binding->gl_primitive_mode, prims.num_indices,
                   GL_UNSIGNED_INT, (void *)index_offset);

    /*
     * Mesa's iris driver can hang Intel GPUs on a long run of small draws
     * (https://gitlab.freedesktop.org/mesa/mesa/-/issues/11429). Drain the
     * pipeline periodically to avoid it.
     */
    if (r->draw_barrier_needed && ++r->draws_since_barrier >= 16) {
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        r->draws_since_barrier = 0;
    }
}

static GLuint create_buffer_texture(GLuint buffer)
{
    GLuint texture;

    glBindBuffer(GL_TEXTURE_BUFFER, buffer);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_BUFFER, texture);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_R32UI, buffer);

    return texture;
}

static void stream_buffer_init(StreamBuffer *stream, bool with_texture)
{
    memset(stream, 0, sizeof(*stream));
    glGenBuffers(1, &stream->gl_buffer);
    if (with_texture) {
        stream->gl_texture = create_buffer_texture(stream->gl_buffer);
    }
}

static void stream_buffer_finalize(StreamBuffer *stream)
{
    glDeleteTextures(1, &stream->gl_texture);
    glDeleteBuffers(1, &stream->gl_buffer);
    memset(stream, 0, sizeof(*stream));
}

void pgraph_gl_init_buffers(NV2AState *d)
{
    PGRAPHState *pg = &d->pgraph;
    PGRAPHGLState *r = pg->gl_renderer_state;

    /* Vertex shaders read from buffer textures without storage buffers */
    bool with_textures = !r->supported_extensions.shader_storage_buffer_object;

    pgraph_prim_rewrite_init(&r->prim_rewrite_buf);

    glGenBuffers(1, &r->gl_memory_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, r->gl_memory_buffer);
    glBufferData(GL_ARRAY_BUFFER, memory_region_size(d->vram),
                 NULL, GL_DYNAMIC_DRAW);
    if (with_textures) {
        GLint max_texture_buffer_size;
        glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &max_texture_buffer_size);
        assert(max_texture_buffer_size >= memory_region_size(d->vram) / 4);

        r->gl_memory_texture = create_buffer_texture(r->gl_memory_buffer);
    }

    stream_buffer_init(&r->inline_vertex_stream, with_textures);
    stream_buffer_init(&r->index_stream, false);

    glActiveTexture(GL_TEXTURE0 + PGRAPH_GL_PRIM_DATA_TEXTURE_UNIT);
    stream_buffer_init(&r->prim_record_stream, with_textures);
    glActiveTexture(GL_TEXTURE0);

    glGenVertexArrays(1, &r->gl_vertex_array);
    glBindVertexArray(r->gl_vertex_array);

    ASSERT_NO_GL_ERROR();
}

void pgraph_gl_finalize_buffers(PGRAPHState *pg)
{
    PGRAPHGLState *r = pg->gl_renderer_state;

    stream_buffer_finalize(&r->inline_vertex_stream);
    stream_buffer_finalize(&r->prim_record_stream);
    stream_buffer_finalize(&r->index_stream);
    pgraph_prim_rewrite_finalize(&r->prim_rewrite_buf);

    glDeleteTextures(1, &r->gl_memory_texture);
    r->gl_memory_texture = 0;

    glDeleteBuffers(1, &r->gl_memory_buffer);
    r->gl_memory_buffer = 0;

    glDeleteVertexArrays(1, &r->gl_vertex_array);
    r->gl_vertex_array = 0;
}
