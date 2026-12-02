/*
 * xemu Pure Vulkan Swapchain & Display Presenter (Android)
 *
 * Copyright (C) 2026 xemu contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef XEMU_VK_H
#define XEMU_VK_H

#include <stdbool.h>
#include <stdint.h>
#include <SDL3/SDL.h>
#include <volk.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct XemuVkExternalImageInfo {
    int fd;
    uint32_t width;
    uint32_t height;
    VkFormat format;
    VkDeviceSize allocation_size;
    bool optimal_tiling;
    uint64_t generation;
} XemuVkExternalImageInfo;

bool xemu_vk_init(SDL_Window *window);
void xemu_vk_cleanup(void);
void xemu_vk_suspend_surface(void);
bool xemu_vk_resume_surface(SDL_Window *window);
void xemu_vk_request_resize(int width, int height);

/* Frame lifecycle */
bool xemu_vk_begin_frame(void);
void xemu_vk_blit_vga_pixels(const void *pixels, int width, int height,
                             int pitch, bool flip);
bool xemu_vk_import_and_blit_external(const XemuVkExternalImageInfo *info,
                                      bool flip);
void xemu_vk_begin_ui_render_pass(void);
void xemu_vk_end_ui_render_pass_and_present(void);

/* Accessors for ImGui_ImplVulkan */
VkInstance xemu_vk_get_instance(void);
VkPhysicalDevice xemu_vk_get_physical_device(void);
VkDevice xemu_vk_get_device(void);
uint32_t xemu_vk_get_queue_family(void);
VkQueue xemu_vk_get_queue(void);
VkDescriptorPool xemu_vk_get_descriptor_pool(void);
VkRenderPass xemu_vk_get_render_pass(void);
uint32_t xemu_vk_get_min_image_count(void);
uint32_t xemu_vk_get_image_count(void);
VkCommandBuffer xemu_vk_get_current_cmd(void);
VkExtent2D xemu_vk_get_swapchain_extent(void);
bool xemu_vk_get_device_uuid(uint8_t uuid[16]);
void xemu_vk_wait_idle(void);

/* Hook called by NV2A Vulkan display backend to publish its exported image */
void xemu_vk_set_nv2a_external_image(int fd, uint32_t width, uint32_t height,
                                     VkFormat format,
                                     VkDeviceSize allocation_size,
                                     bool optimal_tiling);
void xemu_vk_clear_nv2a_external_image(void);
bool xemu_vk_blit_nv2a_framebuffer(bool flip);

#ifdef __cplusplus
}
#endif

#endif /* XEMU_VK_H */
