/*
 * Tests for the walks of MCPX APU voice lists
 *
 * Copyright (c) 2026 xemu contributors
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

/* The walks under test are static, so build them in this file. */
#include "hw/xbox/mcpx/apu/vp/vp.c"

/* Voice memory, read and written through the address_space_* stubs below. */
#define VOICE_MEMORY_SIZE (MCPX_HW_MAX_VOICES * NV_PAVS_SIZE)
static uint8_t *voice_memory;

AddressSpace address_space_memory;
struct config g_config;
struct McpxApuDebug g_dbg, g_dbg_cache;
int g_dbg_voice_monitor = -1;
uint16_t _TRACE_MCPX_APU_METHOD_DSTATE;

static uint8_t *voice_memory_at(hwaddr addr, size_t size)
{
    g_assert_nonnull(voice_memory);
    g_assert_cmpuint(addr + size, <=, VOICE_MEMORY_SIZE);
    return &voice_memory[addr];
}

uint8_t address_space_ldub(AddressSpace *as, hwaddr addr, MemTxAttrs attrs,
                           MemTxResult *result)
{
    return *voice_memory_at(addr, 1);
}

uint16_t address_space_lduw_le(AddressSpace *as, hwaddr addr, MemTxAttrs attrs,
                               MemTxResult *result)
{
    return lduw_le_p(voice_memory_at(addr, 2));
}

uint32_t address_space_ldl_le(AddressSpace *as, hwaddr addr, MemTxAttrs attrs,
                              MemTxResult *result)
{
    return ldl_le_p(voice_memory_at(addr, 4));
}

void address_space_stb(AddressSpace *as, hwaddr addr, uint8_t val,
                       MemTxAttrs attrs, MemTxResult *result)
{
    *voice_memory_at(addr, 1) = val;
}

void address_space_stl_le(AddressSpace *as, hwaddr addr, uint32_t val,
                          MemTxAttrs attrs, MemTxResult *result)
{
    stl_le_p(voice_memory_at(addr, 4), val);
}

bool mcpx_apu_debug_is_muted(uint16_t v)
{
    return false;
}

int64_t qemu_clock_get_ns(QEMUClockType type)
{
    return 0;
}

int SDL_GetNumLogicalCPUCores(void)
{
    return 1;
}

static MCPXAPUState *new_state(void)
{
    MCPXAPUState *d = g_new0(MCPXAPUState, 1);
    g_free(voice_memory);
    voice_memory = g_malloc0(VOICE_MEMORY_SIZE);
    d->regs[NV_PAPU_VPVADDR] = 0;
    return d;
}

static void link_voice(MCPXAPUState *d, uint16_t v, uint16_t next)
{
    voice_set_mask(d, v, NV_PAVS_VOICE_TAR_PITCH_LINK,
                   NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE, next);
}

static void set_multipass(MCPXAPUState *d, uint16_t v, int bin)
{
    voice_set_mask(d, v, NV_PAVS_VOICE_CFG_FMT, NV_PAVS_VOICE_CFG_FMT_MULTIPASS,
                   1);
    voice_set_mask(d, v, NV_PAVS_VOICE_CFG_FMT,
                   NV_PAVS_VOICE_CFG_FMT_MULTIPASS_BIN, bin);
}

static void test_peek_ahead_finds_destination(void)
{
    MCPXAPUState *d = new_state();
    link_voice(d, 3, 7);
    link_voice(d, 7, 9);
    link_voice(d, 9, 0xFFFF);
    set_multipass(d, 9, 5);

    uint16_t dst = 0;
    g_assert_cmpint(peek_ahead_multipass_bin(d, 3, &dst), ==, 5);
    g_assert_cmpuint(dst, ==, 9);
    g_free(d);
}

static void test_peek_ahead_ends_at_terminator(void)
{
    MCPXAPUState *d = new_state();
    link_voice(d, 3, 7);
    link_voice(d, 7, 0xFFFF);

    uint16_t dst = 0;
    g_assert_cmpint(peek_ahead_multipass_bin(d, 3, &dst), ==, -1);
    g_assert_cmpuint(dst, ==, 0xFFFF);
    g_free(d);
}

static void test_peek_ahead_stops_on_cycle(void)
{
    /* A guest list that loops back without a multipass voice or the 0xFFFF
     * terminator used to keep the voice worker in this walk forever. */
    MCPXAPUState *d = new_state();
    link_voice(d, 3, 7);
    link_voice(d, 7, 3);

    uint16_t dst = 0;
    g_assert_cmpint(peek_ahead_multipass_bin(d, 3, &dst), ==, -1);
    g_assert_cmpuint(dst, ==, 0xFFFF);
    g_free(d);
}

static void test_peek_ahead_stops_on_self_link(void)
{
    MCPXAPUState *d = new_state();
    link_voice(d, 3, 3);

    uint16_t dst = 0;
    g_assert_cmpint(peek_ahead_multipass_bin(d, 3, &dst), ==, -1);
    g_assert_cmpuint(dst, ==, 0xFFFF);
    g_free(d);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/mcpx-apu/vp/peek-ahead/finds-destination",
                    test_peek_ahead_finds_destination);
    g_test_add_func("/mcpx-apu/vp/peek-ahead/ends-at-terminator",
                    test_peek_ahead_ends_at_terminator);
    g_test_add_func("/mcpx-apu/vp/peek-ahead/stops-on-cycle",
                    test_peek_ahead_stops_on_cycle);
    g_test_add_func("/mcpx-apu/vp/peek-ahead/stops-on-self-link",
                    test_peek_ahead_stops_on_self_link);
    return g_test_run();
}
