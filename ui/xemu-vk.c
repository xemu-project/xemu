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

#include "qemu/osdep.h"
#include "xemu-vk.h"
#include "xemu-settings.h"

#include <SDL3/SDL_vulkan.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#define VK_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "xemu-vk", __VA_ARGS__)
#define VK_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "xemu-vk", __VA_ARGS__)
#else
#define VK_LOGE(...) fprintf(stderr, "[xemu-vk] " __VA_ARGS__)
#define VK_LOGI(...) fprintf(stderr, "[xemu-vk] " __VA_ARGS__)
#endif

#define MAX_FRAMES_IN_FLIGHT 2
#define MAX_SWAPCHAIN_IMAGES 8

typedef struct XemuVkState {
    bool initialized;
    bool surface_suspended;
    bool resize_pending;
    bool frame_active;
    bool ui_pass_active;

    SDL_Window *window;
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    uint32_t queue_family;
    VkQueue queue;
    VkSurfaceKHR surface;

    VkSurfaceFormatKHR surface_format;
    VkPresentModeKHR present_mode;
    VkExtent2D swapchain_extent;
    VkSwapchainKHR swapchain;
    uint32_t min_image_count;
    uint32_t image_count;
    VkImage swapchain_images[MAX_SWAPCHAIN_IMAGES];
    VkImageView swapchain_views[MAX_SWAPCHAIN_IMAGES];
    VkFramebuffer framebuffers[MAX_SWAPCHAIN_IMAGES];

    VkRenderPass render_pass;
    VkDescriptorPool descriptor_pool;
    VkCommandPool command_pool;
    VkCommandBuffer command_buffers[MAX_FRAMES_IN_FLIGHT];
    VkSemaphore image_available_sems[MAX_FRAMES_IN_FLIGHT];
    VkSemaphore render_finished_sems[MAX_FRAMES_IN_FLIGHT];
    VkFence in_flight_fences[MAX_FRAMES_IN_FLIGHT];

    uint32_t current_frame;
    uint32_t current_image_index;

    /* Staging buffer + image for early VGA software console */
    VkBuffer vga_staging_buf;
    VkDeviceMemory vga_staging_mem;
    VkDeviceSize vga_staging_size;
    VkImage vga_image;
    VkDeviceMemory vga_image_mem;
    uint32_t vga_width;
    uint32_t vga_height;

    /* Imported NV2A external-memory display image */
    pthread_mutex_t nv2a_lock;
    XemuVkExternalImageInfo pending_nv2a;
    uint64_t pending_generation;
    uint64_t imported_generation;
    VkImage nv2a_image;
    VkDeviceMemory nv2a_mem;
    uint32_t nv2a_width;
    uint32_t nv2a_height;

    /* Private volk dispatch tables so pgraph_vk's global volkLoadInstance()
     * never clobbers swapchain/surface function pointers used by the UI. */
    struct VolkInstanceTable it;
    struct VolkDeviceTable dt;
} XemuVkState;

static XemuVkState g_vk = {
    .nv2a_lock = PTHREAD_MUTEX_INITIALIZER,
    .pending_nv2a = { .fd = -1 },
};

/* Instance-level Vulkan calls routed through g_vk.it */
#define vkCreateDevice                           (g_vk.it.vkCreateDevice)
#define vkDestroyInstance                        (g_vk.it.vkDestroyInstance)
#define vkDestroySurfaceKHR                      (g_vk.it.vkDestroySurfaceKHR)
#define vkEnumerateDeviceExtensionProperties     (g_vk.it.vkEnumerateDeviceExtensionProperties)
#define vkEnumeratePhysicalDevices               (g_vk.it.vkEnumeratePhysicalDevices)
#define vkGetPhysicalDeviceMemoryProperties      (g_vk.it.vkGetPhysicalDeviceMemoryProperties)
#define vkGetPhysicalDeviceProperties2           (g_vk.it.vkGetPhysicalDeviceProperties2)
#define vkGetPhysicalDeviceQueueFamilyProperties (g_vk.it.vkGetPhysicalDeviceQueueFamilyProperties)
#define vkGetPhysicalDeviceSurfaceCapabilitiesKHR (g_vk.it.vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
#define vkGetPhysicalDeviceSurfaceFormatsKHR     (g_vk.it.vkGetPhysicalDeviceSurfaceFormatsKHR)
#define vkGetPhysicalDeviceSurfaceSupportKHR     (g_vk.it.vkGetPhysicalDeviceSurfaceSupportKHR)

/* Device-level Vulkan calls routed through g_vk.dt */
#define vkAcquireNextImageKHR                    (g_vk.dt.vkAcquireNextImageKHR)
#define vkAllocateCommandBuffers                 (g_vk.dt.vkAllocateCommandBuffers)
#define vkAllocateMemory                         (g_vk.dt.vkAllocateMemory)
#define vkBeginCommandBuffer                     (g_vk.dt.vkBeginCommandBuffer)
#define vkBindBufferMemory                       (g_vk.dt.vkBindBufferMemory)
#define vkBindImageMemory                        (g_vk.dt.vkBindImageMemory)
#define vkCmdBeginRenderPass                     (g_vk.dt.vkCmdBeginRenderPass)
#define vkCmdBlitImage                           (g_vk.dt.vkCmdBlitImage)
#define vkCmdClearColorImage                     (g_vk.dt.vkCmdClearColorImage)
#define vkCmdCopyBufferToImage                   (g_vk.dt.vkCmdCopyBufferToImage)
#define vkCmdEndRenderPass                       (g_vk.dt.vkCmdEndRenderPass)
#define vkCmdPipelineBarrier                     (g_vk.dt.vkCmdPipelineBarrier)
#define vkCreateBuffer                           (g_vk.dt.vkCreateBuffer)
#define vkCreateCommandPool                      (g_vk.dt.vkCreateCommandPool)
#define vkCreateDescriptorPool                   (g_vk.dt.vkCreateDescriptorPool)
#define vkCreateFence                            (g_vk.dt.vkCreateFence)
#define vkCreateFramebuffer                      (g_vk.dt.vkCreateFramebuffer)
#define vkCreateImage                            (g_vk.dt.vkCreateImage)
#define vkCreateImageView                        (g_vk.dt.vkCreateImageView)
#define vkCreateRenderPass                       (g_vk.dt.vkCreateRenderPass)
#define vkCreateSemaphore                        (g_vk.dt.vkCreateSemaphore)
#define vkCreateSwapchainKHR                     (g_vk.dt.vkCreateSwapchainKHR)
#define vkDestroyBuffer                          (g_vk.dt.vkDestroyBuffer)
#define vkDestroyCommandPool                     (g_vk.dt.vkDestroyCommandPool)
#define vkDestroyDescriptorPool                  (g_vk.dt.vkDestroyDescriptorPool)
#define vkDestroyDevice                          (g_vk.dt.vkDestroyDevice)
#define vkDestroyFence                           (g_vk.dt.vkDestroyFence)
#define vkDestroyFramebuffer                     (g_vk.dt.vkDestroyFramebuffer)
#define vkDestroyImage                           (g_vk.dt.vkDestroyImage)
#define vkDestroyImageView                       (g_vk.dt.vkDestroyImageView)
#define vkDestroyRenderPass                      (g_vk.dt.vkDestroyRenderPass)
#define vkDestroySemaphore                       (g_vk.dt.vkDestroySemaphore)
#define vkDestroySwapchainKHR                    (g_vk.dt.vkDestroySwapchainKHR)
#define vkDeviceWaitIdle                         (g_vk.dt.vkDeviceWaitIdle)
#define vkEndCommandBuffer                       (g_vk.dt.vkEndCommandBuffer)
#define vkFreeMemory                             (g_vk.dt.vkFreeMemory)
#define vkGetBufferMemoryRequirements            (g_vk.dt.vkGetBufferMemoryRequirements)
#define vkGetDeviceQueue                         (g_vk.dt.vkGetDeviceQueue)
#define vkGetImageMemoryRequirements             (g_vk.dt.vkGetImageMemoryRequirements)
#define vkGetSwapchainImagesKHR                  (g_vk.dt.vkGetSwapchainImagesKHR)
#define vkMapMemory                              (g_vk.dt.vkMapMemory)
#define vkQueuePresentKHR                        (g_vk.dt.vkQueuePresentKHR)
#define vkQueueSubmit                            (g_vk.dt.vkQueueSubmit)
#define vkResetCommandBuffer                     (g_vk.dt.vkResetCommandBuffer)
#define vkResetFences                            (g_vk.dt.vkResetFences)
#define vkUnmapMemory                            (g_vk.dt.vkUnmapMemory)
#define vkWaitForFences                          (g_vk.dt.vkWaitForFences)

static uint32_t find_memory_type(uint32_t type_filter,
                                 VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties mem_props;
    vkGetPhysicalDeviceMemoryProperties(g_vk.physical_device, &mem_props);
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; i++) {
        if ((type_filter & (1u << i)) &&
            (mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return UINT32_MAX;
}

static void cmd_transition_image(VkCommandBuffer cmd, VkImage image,
                                 VkImageLayout old_layout,
                                 VkImageLayout new_layout,
                                 VkAccessFlags src_access,
                                 VkAccessFlags dst_access,
                                 VkPipelineStageFlags src_stage,
                                 VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static void destroy_imported_nv2a_locked(void)
{
    if (g_vk.device == VK_NULL_HANDLE) {
        return;
    }
    if (g_vk.nv2a_image != VK_NULL_HANDLE) {
        vkDestroyImage(g_vk.device, g_vk.nv2a_image, NULL);
        g_vk.nv2a_image = VK_NULL_HANDLE;
    }
    if (g_vk.nv2a_mem != VK_NULL_HANDLE) {
        vkFreeMemory(g_vk.device, g_vk.nv2a_mem, NULL);
        g_vk.nv2a_mem = VK_NULL_HANDLE;
    }
    g_vk.nv2a_width = 0;
    g_vk.nv2a_height = 0;
    g_vk.imported_generation = 0;
}

static void destroy_vga_resources(void)
{
    if (g_vk.device == VK_NULL_HANDLE) {
        return;
    }
    if (g_vk.vga_image != VK_NULL_HANDLE) {
        vkDestroyImage(g_vk.device, g_vk.vga_image, NULL);
        g_vk.vga_image = VK_NULL_HANDLE;
    }
    if (g_vk.vga_image_mem != VK_NULL_HANDLE) {
        vkFreeMemory(g_vk.device, g_vk.vga_image_mem, NULL);
        g_vk.vga_image_mem = VK_NULL_HANDLE;
    }
    if (g_vk.vga_staging_buf != VK_NULL_HANDLE) {
        vkDestroyBuffer(g_vk.device, g_vk.vga_staging_buf, NULL);
        g_vk.vga_staging_buf = VK_NULL_HANDLE;
    }
    if (g_vk.vga_staging_mem != VK_NULL_HANDLE) {
        vkFreeMemory(g_vk.device, g_vk.vga_staging_mem, NULL);
        g_vk.vga_staging_mem = VK_NULL_HANDLE;
    }
    g_vk.vga_staging_size = 0;
    g_vk.vga_width = 0;
    g_vk.vga_height = 0;
}

static void destroy_swapchain(void)
{
    if (g_vk.device == VK_NULL_HANDLE) {
        return;
    }
    vkDeviceWaitIdle(g_vk.device);
    for (uint32_t i = 0; i < g_vk.image_count; i++) {
        if (g_vk.framebuffers[i] != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(g_vk.device, g_vk.framebuffers[i], NULL);
            g_vk.framebuffers[i] = VK_NULL_HANDLE;
        }
        if (g_vk.swapchain_views[i] != VK_NULL_HANDLE) {
            vkDestroyImageView(g_vk.device, g_vk.swapchain_views[i], NULL);
            g_vk.swapchain_views[i] = VK_NULL_HANDLE;
        }
    }
    if (g_vk.swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(g_vk.device, g_vk.swapchain, NULL);
        g_vk.swapchain = VK_NULL_HANDLE;
    }
    g_vk.image_count = 0;
}

static bool create_render_pass(void)
{
    if (g_vk.render_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(g_vk.device, g_vk.render_pass, NULL);
        g_vk.render_pass = VK_NULL_HANDLE;
    }

    VkAttachmentDescription color_attachment = {
        .format = g_vk.surface_format.format,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
    };

    VkAttachmentReference color_ref = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };

    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref,
    };

    VkSubpassDependency dep = {
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };

    VkRenderPassCreateInfo rp_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &color_attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = 1,
        .pDependencies = &dep,
    };

    if (vkCreateRenderPass(g_vk.device, &rp_info, NULL, &g_vk.render_pass) !=
        VK_SUCCESS) {
        VK_LOGE("Failed to create Vulkan render pass\n");
        return false;
    }
    return true;
}

static bool create_swapchain(void)
{
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_vk.physical_device,
                                                  g_vk.surface, &caps) !=
        VK_SUCCESS) {
        VK_LOGE("Failed to query surface capabilities\n");
        return false;
    }

    uint32_t fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_vk.physical_device, g_vk.surface,
                                         &fmt_count, NULL);
    if (fmt_count == 0) {
        VK_LOGE("No Vulkan surface formats available\n");
        return false;
    }
    VkSurfaceFormatKHR *fmts = g_malloc_n(fmt_count, sizeof(*fmts));
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_vk.physical_device, g_vk.surface,
                                         &fmt_count, fmts);

    g_vk.surface_format = fmts[0];
    for (uint32_t i = 0; i < fmt_count; i++) {
        if ((fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM ||
             fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM) &&
            fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            g_vk.surface_format = fmts[i];
            break;
        }
    }
    g_free(fmts);

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX || extent.height == UINT32_MAX) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(g_vk.window, &w, &h);
        if (w <= 0 || h <= 0) {
            return false;
        }
        extent.width = (uint32_t)w;
        extent.height = (uint32_t)h;
    }
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    g_vk.swapchain_extent = extent;

    uint32_t req_images = (caps.minImageCount < 3) ? (caps.minImageCount + 1)
                                                   : caps.minImageCount;
    if (caps.maxImageCount > 0 && req_images > caps.maxImageCount) {
        req_images = caps.maxImageCount;
    }
    if (req_images > MAX_SWAPCHAIN_IMAGES) {
        req_images = MAX_SWAPCHAIN_IMAGES;
    }
    g_vk.min_image_count = caps.minImageCount > 2 ? caps.minImageCount : 2;

    VkCompositeAlphaFlagBitsKHR composite_alpha =
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & composite_alpha)) {
        composite_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }

    VkSwapchainCreateInfoKHR sc_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = g_vk.surface,
        .minImageCount = req_images,
        .imageFormat = g_vk.surface_format.format,
        .imageColorSpace = g_vk.surface_format.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = (caps.supportedTransforms &
                         VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                            : caps.currentTransform,
        .compositeAlpha = composite_alpha,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
        .oldSwapchain = VK_NULL_HANDLE,
    };

    if (vkCreateSwapchainKHR(g_vk.device, &sc_info, NULL, &g_vk.swapchain) !=
        VK_SUCCESS) {
        VK_LOGE("Failed to create swapchain\n");
        return false;
    }

    uint32_t count = MAX_SWAPCHAIN_IMAGES;
    vkGetSwapchainImagesKHR(g_vk.device, g_vk.swapchain, &count,
                            g_vk.swapchain_images);
    g_vk.image_count = count;

    if (g_vk.render_pass == VK_NULL_HANDLE && !create_render_pass()) {
        return false;
    }

    for (uint32_t i = 0; i < g_vk.image_count; i++) {
        VkImageViewCreateInfo iv_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = g_vk.swapchain_images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = g_vk.surface_format.format,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        if (vkCreateImageView(g_vk.device, &iv_info, NULL,
                              &g_vk.swapchain_views[i]) != VK_SUCCESS) {
            VK_LOGE("Failed to create swapchain image view %u\n", i);
            return false;
        }

        VkFramebufferCreateInfo fb_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = g_vk.render_pass,
            .attachmentCount = 1,
            .pAttachments = &g_vk.swapchain_views[i],
            .width = extent.width,
            .height = extent.height,
            .layers = 1,
        };
        if (vkCreateFramebuffer(g_vk.device, &fb_info, NULL,
                                &g_vk.framebuffers[i]) != VK_SUCCESS) {
            VK_LOGE("Failed to create swapchain framebuffer %u\n", i);
            return false;
        }
    }

    g_vk.resize_pending = false;
    VK_LOGI("Swapchain created: %ux%u (%u images)\n", extent.width,
            extent.height, g_vk.image_count);
    return true;
}

static bool recreate_swapchain(void)
{
    if (g_vk.surface_suspended || g_vk.surface == VK_NULL_HANDLE) {
        return false;
    }
    destroy_swapchain();
    return create_swapchain();
}

bool xemu_vk_init(SDL_Window *window)
{
    if (g_vk.initialized) {
        return true;
    }

    if (volkInitialize() != VK_SUCCESS) {
        VK_LOGE("volkInitialize failed\n");
        return false;
    }

    g_vk.window = window;

    uint32_t sdl_ext_count = 0;
    const char *const *sdl_exts =
        SDL_Vulkan_GetInstanceExtensions(&sdl_ext_count);
    if (!sdl_exts || sdl_ext_count == 0) {
        VK_LOGE("SDL_Vulkan_GetInstanceExtensions failed: %s\n", SDL_GetError());
        return false;
    }

    VkApplicationInfo app_info = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "xemu",
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName = "xemu",
        .engineVersion = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion = VK_API_VERSION_1_1,
    };

    VkInstanceCreateInfo inst_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app_info,
        .enabledExtensionCount = sdl_ext_count,
        .ppEnabledExtensionNames = sdl_exts,
    };

    if (vkCreateInstance(&inst_info, NULL, &g_vk.instance) != VK_SUCCESS) {
        VK_LOGE("vkCreateInstance failed\n");
        return false;
    }
    volkLoadInstanceTable(&g_vk.it, g_vk.instance);

    if (!SDL_Vulkan_CreateSurface(window, g_vk.instance, NULL, &g_vk.surface)) {
        VK_LOGE("SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
        return false;
    }

    uint32_t gpu_count = 0;
    vkEnumeratePhysicalDevices(g_vk.instance, &gpu_count, NULL);
    if (gpu_count == 0) {
        VK_LOGE("No Vulkan physical devices found\n");
        return false;
    }
    VkPhysicalDevice *gpus = g_malloc_n(gpu_count, sizeof(*gpus));
    vkEnumeratePhysicalDevices(g_vk.instance, &gpu_count, gpus);

    g_vk.physical_device = VK_NULL_HANDLE;
    g_vk.queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < gpu_count; i++) {
        uint32_t q_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &q_count, NULL);
        VkQueueFamilyProperties *q_props = g_malloc_n(q_count, sizeof(*q_props));
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &q_count, q_props);
        for (uint32_t q = 0; q < q_count; q++) {
            VkBool32 present_support = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpus[i], q, g_vk.surface,
                                                 &present_support);
            if ((q_props[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                present_support) {
                g_vk.physical_device = gpus[i];
                g_vk.queue_family = q;
                break;
            }
        }
        g_free(q_props);
        if (g_vk.physical_device != VK_NULL_HANDLE) {
            break;
        }
    }
    g_free(gpus);

    if (g_vk.physical_device == VK_NULL_HANDLE) {
        VK_LOGE("No graphics+present queue family found\n");
        return false;
    }

    float queue_prio = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = g_vk.queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_prio,
    };

    uint32_t avail_ext_count = 0;
    vkEnumerateDeviceExtensionProperties(g_vk.physical_device, NULL,
                                         &avail_ext_count, NULL);
    VkExtensionProperties *avail_exts =
        avail_ext_count ? g_malloc_n(avail_ext_count, sizeof(*avail_exts)) : NULL;
    if (avail_exts) {
        vkEnumerateDeviceExtensionProperties(g_vk.physical_device, NULL,
                                             &avail_ext_count, avail_exts);
    }

    const char *device_exts[3];
    uint32_t device_ext_count = 0;
    device_exts[device_ext_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;

    const char *optional_exts[] = {
        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
    };
    for (uint32_t o = 0; o < ARRAY_SIZE(optional_exts); o++) {
        for (uint32_t a = 0; a < avail_ext_count; a++) {
            if (strcmp(avail_exts[a].extensionName, optional_exts[o]) == 0) {
                device_exts[device_ext_count++] = optional_exts[o];
                break;
            }
        }
    }
    g_free(avail_exts);

    VkDeviceCreateInfo dev_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = device_ext_count,
        .ppEnabledExtensionNames = device_exts,
    };

    if (vkCreateDevice(g_vk.physical_device, &dev_info, NULL, &g_vk.device) !=
        VK_SUCCESS) {
        VK_LOGE("vkCreateDevice failed\n");
        return false;
    }
    volkLoadDeviceTable(&g_vk.dt, g_vk.device);
    vkGetDeviceQueue(g_vk.device, g_vk.queue_family, 0, &g_vk.queue);

    VkDescriptorPoolSize pool_sizes[] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64 },
    };
    VkDescriptorPoolCreateInfo dp_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 64,
        .poolSizeCount = ARRAY_SIZE(pool_sizes),
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(g_vk.device, &dp_info, NULL,
                               &g_vk.descriptor_pool) != VK_SUCCESS) {
        VK_LOGE("vkCreateDescriptorPool failed\n");
        return false;
    }

    VkCommandPoolCreateInfo cp_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = g_vk.queue_family,
    };
    if (vkCreateCommandPool(g_vk.device, &cp_info, NULL, &g_vk.command_pool) !=
        VK_SUCCESS) {
        VK_LOGE("vkCreateCommandPool failed\n");
        return false;
    }

    VkCommandBufferAllocateInfo cb_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = g_vk.command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = MAX_FRAMES_IN_FLIGHT,
    };
    if (vkAllocateCommandBuffers(g_vk.device, &cb_info,
                                 g_vk.command_buffers) != VK_SUCCESS) {
        VK_LOGE("vkAllocateCommandBuffers failed\n");
        return false;
    }

    VkSemaphoreCreateInfo sem_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    VkFenceCreateInfo fence_info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        vkCreateSemaphore(g_vk.device, &sem_info, NULL,
                          &g_vk.image_available_sems[i]);
        vkCreateSemaphore(g_vk.device, &sem_info, NULL,
                          &g_vk.render_finished_sems[i]);
        vkCreateFence(g_vk.device, &fence_info, NULL, &g_vk.in_flight_fences[i]);
    }

    if (!create_swapchain()) {
        return false;
    }

    g_vk.initialized = true;
    VK_LOGI("xemu Pure Vulkan presenter initialized\n");
    return true;
}

void xemu_vk_suspend_surface(void)
{
    if (!g_vk.initialized || g_vk.surface_suspended) {
        return;
    }
    g_vk.surface_suspended = true;
    destroy_swapchain();
    if (g_vk.surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(g_vk.instance, g_vk.surface, NULL);
        g_vk.surface = VK_NULL_HANDLE;
    }
    VK_LOGI("Vulkan surface suspended\n");
}

bool xemu_vk_resume_surface(SDL_Window *window)
{
    if (!g_vk.initialized) {
        return false;
    }
    g_vk.window = window;
    if (g_vk.surface == VK_NULL_HANDLE) {
        if (!SDL_Vulkan_CreateSurface(window, g_vk.instance, NULL,
                                      &g_vk.surface)) {
            VK_LOGE("Failed to recreate Vulkan surface on resume: %s\n",
                    SDL_GetError());
            return false;
        }
    }
    g_vk.surface_suspended = false;
    return create_swapchain();
}

void xemu_vk_request_resize(int width, int height)
{
    (void)width;
    (void)height;
    g_vk.resize_pending = true;
}

void xemu_vk_cleanup(void)
{
    if (!g_vk.initialized) {
        return;
    }
    vkDeviceWaitIdle(g_vk.device);

    pthread_mutex_lock(&g_vk.nv2a_lock);
    destroy_imported_nv2a_locked();
    if (g_vk.pending_nv2a.fd >= 0) {
        close(g_vk.pending_nv2a.fd);
        g_vk.pending_nv2a.fd = -1;
    }
    pthread_mutex_unlock(&g_vk.nv2a_lock);

    destroy_vga_resources();
    destroy_swapchain();

    for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
        if (g_vk.image_available_sems[i] != VK_NULL_HANDLE) {
            vkDestroySemaphore(g_vk.device, g_vk.image_available_sems[i], NULL);
        }
        if (g_vk.render_finished_sems[i] != VK_NULL_HANDLE) {
            vkDestroySemaphore(g_vk.device, g_vk.render_finished_sems[i], NULL);
        }
        if (g_vk.in_flight_fences[i] != VK_NULL_HANDLE) {
            vkDestroyFence(g_vk.device, g_vk.in_flight_fences[i], NULL);
        }
    }
    if (g_vk.command_pool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(g_vk.device, g_vk.command_pool, NULL);
    }
    if (g_vk.descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(g_vk.device, g_vk.descriptor_pool, NULL);
    }
    if (g_vk.render_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(g_vk.device, g_vk.render_pass, NULL);
    }
    if (g_vk.device != VK_NULL_HANDLE) {
        vkDestroyDevice(g_vk.device, NULL);
    }
    if (g_vk.surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(g_vk.instance, g_vk.surface, NULL);
    }
    if (g_vk.instance != VK_NULL_HANDLE) {
        vkDestroyInstance(g_vk.instance, NULL);
    }

    memset(&g_vk, 0, sizeof(g_vk));
    pthread_mutex_init(&g_vk.nv2a_lock, NULL);
    g_vk.pending_nv2a.fd = -1;
}

bool xemu_vk_begin_frame(void)
{
    if (!g_vk.initialized || g_vk.surface_suspended) {
        return false;
    }

    if (g_vk.resize_pending || g_vk.swapchain == VK_NULL_HANDLE) {
        if (!recreate_swapchain()) {
            return false;
        }
    }

    uint32_t f = g_vk.current_frame;
    vkWaitForFences(g_vk.device, 1, &g_vk.in_flight_fences[f], VK_TRUE,
                    UINT64_MAX);

    VkResult res = vkAcquireNextImageKHR(
        g_vk.device, g_vk.swapchain, UINT64_MAX, g_vk.image_available_sems[f],
        VK_NULL_HANDLE, &g_vk.current_image_index);
    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain();
        return false;
    }
    if (res == VK_ERROR_SURFACE_LOST_KHR) {
        xemu_vk_suspend_surface();
        return false;
    }
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        return false;
    }

    vkResetFences(g_vk.device, 1, &g_vk.in_flight_fences[f]);
    VkCommandBuffer cmd = g_vk.command_buffers[f];
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(cmd, &begin_info);

    /* Clear swapchain image to black via transfer clear */
    VkImage dst = g_vk.swapchain_images[g_vk.current_image_index];
    cmd_transition_image(cmd, dst, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkClearColorValue clear_black = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } };
    VkImageSubresourceRange range = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
    vkCmdClearColorImage(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         &clear_black, 1, &range);

    g_vk.frame_active = true;
    g_vk.ui_pass_active = false;
    return true;
}

static void compute_letterbox_rect(uint32_t src_w, uint32_t src_h,
                                   uint32_t dst_w, uint32_t dst_h,
                                   int32_t *out_x0, int32_t *out_y0,
                                   int32_t *out_x1, int32_t *out_y1)
{
    if (g_config.display.ui.fit == CONFIG_DISPLAY_UI_FIT_STRETCH) {
        *out_x0 = 0;
        *out_y0 = 0;
        *out_x1 = (int32_t)dst_w;
        *out_y1 = (int32_t)dst_h;
        return;
    }

    double src_aspect = (double)src_w / (double)src_h;
    switch (g_config.display.ui.aspect_ratio) {
    case CONFIG_DISPLAY_UI_ASPECT_RATIO_4X3:
        src_aspect = 4.0 / 3.0;
        break;
    case CONFIG_DISPLAY_UI_ASPECT_RATIO_16X9:
        src_aspect = 16.0 / 9.0;
        break;
    default:
        break;
    }

    uint32_t draw_w = dst_w;
    uint32_t draw_h = dst_h;

    if (g_config.display.ui.fit == CONFIG_DISPLAY_UI_FIT_CENTER &&
        src_w <= dst_w && src_h <= dst_h) {
        draw_w = src_w;
        draw_h = src_h;
    } else {
        double dst_aspect = (double)dst_w / (double)dst_h;
        if (dst_aspect > src_aspect) {
            draw_w = (uint32_t)(dst_h * src_aspect + 0.5);
        } else {
            draw_h = (uint32_t)(dst_w / src_aspect + 0.5);
        }
    }

    if (draw_w > dst_w) {
        draw_w = dst_w;
    }
    if (draw_h > dst_h) {
        draw_h = dst_h;
    }

    int32_t x0 = (int32_t)((dst_w - draw_w) / 2);
    int32_t y0 = (int32_t)((dst_h - draw_h) / 2);
    *out_x0 = x0;
    *out_y0 = y0;
    *out_x1 = x0 + (int32_t)draw_w;
    *out_y1 = y0 + (int32_t)draw_h;
}

static void ensure_vga_resources(uint32_t width, uint32_t height)
{
    VkDeviceSize needed = (VkDeviceSize)width * height * 4;
    if (g_vk.vga_width == width && g_vk.vga_height == height &&
        g_vk.vga_image != VK_NULL_HANDLE) {
        return;
    }
    vkDeviceWaitIdle(g_vk.device);
    destroy_vga_resources();

    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = needed,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(g_vk.device, &buf_info, NULL, &g_vk.vga_staging_buf) !=
        VK_SUCCESS) {
        return;
    }
    VkMemoryRequirements mem_req;
    vkGetBufferMemoryRequirements(g_vk.device, g_vk.vga_staging_buf, &mem_req);
    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mem_req.size,
        .memoryTypeIndex = find_memory_type(
            mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
    };
    vkAllocateMemory(g_vk.device, &alloc_info, NULL, &g_vk.vga_staging_mem);
    vkBindBufferMemory(g_vk.device, g_vk.vga_staging_buf, g_vk.vga_staging_mem,
                       0);
    g_vk.vga_staging_size = needed;

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_B8G8R8A8_UNORM,
        .extent = { width, height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    vkCreateImage(g_vk.device, &img_info, NULL, &g_vk.vga_image);
    vkGetImageMemoryRequirements(g_vk.device, g_vk.vga_image, &mem_req);
    alloc_info.allocationSize = mem_req.size;
    alloc_info.memoryTypeIndex = find_memory_type(
        mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(g_vk.device, &alloc_info, NULL, &g_vk.vga_image_mem);
    vkBindImageMemory(g_vk.device, g_vk.vga_image, g_vk.vga_image_mem, 0);

    g_vk.vga_width = width;
    g_vk.vga_height = height;
}

void xemu_vk_blit_vga_pixels(const void *pixels, int width, int height,
                             int pitch, bool flip)
{
    if (!g_vk.frame_active || !pixels || width <= 0 || height <= 0) {
        return;
    }

    ensure_vga_resources((uint32_t)width, (uint32_t)height);
    if (g_vk.vga_image == VK_NULL_HANDLE) {
        return;
    }

    uint8_t *mapped = NULL;
    if (vkMapMemory(g_vk.device, g_vk.vga_staging_mem, 0,
                    g_vk.vga_staging_size, 0, (void **)&mapped) != VK_SUCCESS) {
        return;
    }
    const uint8_t *src_bytes = (const uint8_t *)pixels;
    size_t row_bytes = (size_t)width * 4;
    for (int y = 0; y < height; y++) {
        memcpy(mapped + (size_t)y * row_bytes,
               src_bytes + (size_t)y * (size_t)pitch, row_bytes);
    }
    vkUnmapMemory(g_vk.device, g_vk.vga_staging_mem);

    VkCommandBuffer cmd = g_vk.command_buffers[g_vk.current_frame];
    cmd_transition_image(cmd, g_vk.vga_image, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkBufferImageCopy copy = {
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .imageExtent = { (uint32_t)width, (uint32_t)height, 1 },
    };
    vkCmdCopyBufferToImage(cmd, g_vk.vga_staging_buf, g_vk.vga_image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    cmd_transition_image(cmd, g_vk.vga_image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_ACCESS_TRANSFER_READ_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);

    int32_t dx0, dy0, dx1, dy1;
    compute_letterbox_rect((uint32_t)width, (uint32_t)height,
                           g_vk.swapchain_extent.width,
                           g_vk.swapchain_extent.height, &dx0, &dy0, &dx1,
                           &dy1);

    VkImageBlit blit = {
        .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .srcOffsets = {
            { 0, flip ? height : 0, 0 },
            { width, flip ? 0 : height, 1 },
        },
        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .dstOffsets = { { dx0, dy0, 0 }, { dx1, dy1, 1 } },
    };

    vkCmdBlitImage(cmd, g_vk.vga_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   g_vk.swapchain_images[g_vk.current_image_index],
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);
}

void xemu_vk_set_nv2a_external_image(int fd, uint32_t width, uint32_t height,
                                     VkFormat format,
                                     VkDeviceSize allocation_size,
                                     bool optimal_tiling)
{
    int dup_fd = (fd >= 0) ? dup(fd) : -1;
    pthread_mutex_lock(&g_vk.nv2a_lock);
    if (g_vk.pending_nv2a.fd >= 0) {
        close(g_vk.pending_nv2a.fd);
    }
    g_vk.pending_nv2a.fd = dup_fd;
    g_vk.pending_nv2a.width = width;
    g_vk.pending_nv2a.height = height;
    g_vk.pending_nv2a.format = format;
    g_vk.pending_nv2a.allocation_size = allocation_size;
    g_vk.pending_nv2a.optimal_tiling = optimal_tiling;
    g_vk.pending_generation++;
    g_vk.pending_nv2a.generation = g_vk.pending_generation;
    pthread_mutex_unlock(&g_vk.nv2a_lock);
}

void xemu_vk_clear_nv2a_external_image(void)
{
    pthread_mutex_lock(&g_vk.nv2a_lock);
    if (g_vk.pending_nv2a.fd >= 0) {
        close(g_vk.pending_nv2a.fd);
        g_vk.pending_nv2a.fd = -1;
    }
    g_vk.pending_generation++;
    pthread_mutex_unlock(&g_vk.nv2a_lock);
}

bool xemu_vk_import_and_blit_external(const XemuVkExternalImageInfo *info,
                                      bool flip)
{
    (void)info;
    return xemu_vk_blit_nv2a_framebuffer(flip);
}

bool xemu_vk_blit_nv2a_framebuffer(bool flip)
{
    if (!g_vk.frame_active) {
        return false;
    }

    pthread_mutex_lock(&g_vk.nv2a_lock);
    if (g_vk.imported_generation != g_vk.pending_generation) {
        vkDeviceWaitIdle(g_vk.device);
        destroy_imported_nv2a_locked();
        g_vk.imported_generation = g_vk.pending_generation;

        if (g_vk.pending_nv2a.fd >= 0 && g_vk.pending_nv2a.width > 0 &&
            g_vk.pending_nv2a.height > 0) {
            VkExternalMemoryImageCreateInfo ext_img = {
                .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
            };
            VkImageCreateInfo img_info = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .pNext = &ext_img,
                .imageType = VK_IMAGE_TYPE_2D,
                .format = g_vk.pending_nv2a.format,
                .extent = { g_vk.pending_nv2a.width, g_vk.pending_nv2a.height,
                            1 },
                .mipLevels = 1,
                .arrayLayers = 1,
                .samples = VK_SAMPLE_COUNT_1_BIT,
                .tiling = g_vk.pending_nv2a.optimal_tiling
                              ? VK_IMAGE_TILING_OPTIMAL
                              : VK_IMAGE_TILING_LINEAR,
                .usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            };

            VkResult img_res =
                vkCreateImage(g_vk.device, &img_info, NULL, &g_vk.nv2a_image);
            if (img_res == VK_SUCCESS) {
                VkMemoryRequirements mem_req;
                vkGetImageMemoryRequirements(g_vk.device, g_vk.nv2a_image,
                                             &mem_req);

                VkMemoryDedicatedAllocateInfo ded_info = {
                    .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                    .image = g_vk.nv2a_image,
                };
                int import_fd = dup(g_vk.pending_nv2a.fd);
                VkImportMemoryFdInfoKHR import_info = {
                    .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
                    .pNext = &ded_info,
                    .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                    .fd = import_fd,
                };
                VkMemoryAllocateInfo alloc_info = {
                    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                    .pNext = &import_info,
                    .allocationSize = g_vk.pending_nv2a.allocation_size
                                          ? g_vk.pending_nv2a.allocation_size
                                          : mem_req.size,
                    .memoryTypeIndex = find_memory_type(
                        mem_req.memoryTypeBits,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
                };

                VkResult alloc_res = vkAllocateMemory(g_vk.device, &alloc_info,
                                                      NULL, &g_vk.nv2a_mem);
                if (alloc_res == VK_SUCCESS) {
                    VkResult bind_res = vkBindImageMemory(
                        g_vk.device, g_vk.nv2a_image, g_vk.nv2a_mem, 0);
                    if (bind_res == VK_SUCCESS) {
                        g_vk.nv2a_width = g_vk.pending_nv2a.width;
                        g_vk.nv2a_height = g_vk.pending_nv2a.height;
                    } else {
                        VK_LOGE("NV2A external vkBindImageMemory failed: %d\n",
                                bind_res);
                        destroy_imported_nv2a_locked();
                    }
                } else {
                    VK_LOGE("NV2A external vkAllocateMemory failed: %d "
                            "(size=%llu, type=%u)\n",
                            alloc_res,
                            (unsigned long long)alloc_info.allocationSize,
                            alloc_info.memoryTypeIndex);
                    if (import_fd >= 0) {
                        close(import_fd);
                    }
                    vkDestroyImage(g_vk.device, g_vk.nv2a_image, NULL);
                    g_vk.nv2a_image = VK_NULL_HANDLE;
                }
            } else {
                VK_LOGE("NV2A external vkCreateImage failed: %d\n", img_res);
            }
        }
    }

    if (g_vk.nv2a_image == VK_NULL_HANDLE || g_vk.nv2a_width == 0 ||
        g_vk.nv2a_height == 0) {
        pthread_mutex_unlock(&g_vk.nv2a_lock);
        return false;
    }

    VkCommandBuffer cmd = g_vk.command_buffers[g_vk.current_frame];
    cmd_transition_image(cmd, g_vk.nv2a_image, VK_IMAGE_LAYOUT_GENERAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_ACCESS_MEMORY_WRITE_BIT,
                         VK_ACCESS_TRANSFER_READ_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);

    int32_t dx0, dy0, dx1, dy1;
    compute_letterbox_rect(g_vk.nv2a_width, g_vk.nv2a_height,
                           g_vk.swapchain_extent.width,
                           g_vk.swapchain_extent.height, &dx0, &dy0, &dx1,
                           &dy1);

    VkImageBlit blit = {
        .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .srcOffsets = {
            { 0, flip ? (int32_t)g_vk.nv2a_height : 0, 0 },
            { (int32_t)g_vk.nv2a_width, flip ? 0 : (int32_t)g_vk.nv2a_height,
              1 },
        },
        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .dstOffsets = { { dx0, dy0, 0 }, { dx1, dy1, 1 } },
    };

    vkCmdBlitImage(cmd, g_vk.nv2a_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   g_vk.swapchain_images[g_vk.current_image_index],
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);

    cmd_transition_image(cmd, g_vk.nv2a_image,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT,
                         VK_ACCESS_MEMORY_WRITE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);

    pthread_mutex_unlock(&g_vk.nv2a_lock);
    return true;
}

void xemu_vk_begin_ui_render_pass(void)
{
    if (!g_vk.frame_active || g_vk.ui_pass_active) {
        return;
    }

    VkCommandBuffer cmd = g_vk.command_buffers[g_vk.current_frame];
    VkImage dst = g_vk.swapchain_images[g_vk.current_image_index];

    cmd_transition_image(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo rp_begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = g_vk.render_pass,
        .framebuffer = g_vk.framebuffers[g_vk.current_image_index],
        .renderArea = { { 0, 0 }, g_vk.swapchain_extent },
    };
    vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);
    g_vk.ui_pass_active = true;
}

void xemu_vk_end_ui_render_pass_and_present(void)
{
    if (!g_vk.frame_active) {
        return;
    }

    uint32_t f = g_vk.current_frame;
    VkCommandBuffer cmd = g_vk.command_buffers[f];

    if (!g_vk.ui_pass_active) {
        xemu_vk_begin_ui_render_pass();
    }
    vkCmdEndRenderPass(cmd);
    g_vk.ui_pass_active = false;

    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags wait_stage =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &g_vk.image_available_sems[f],
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &g_vk.render_finished_sems[f],
    };
    vkQueueSubmit(g_vk.queue, 1, &submit_info, g_vk.in_flight_fences[f]);

    VkPresentInfoKHR present_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &g_vk.render_finished_sems[f],
        .swapchainCount = 1,
        .pSwapchains = &g_vk.swapchain,
        .pImageIndices = &g_vk.current_image_index,
    };
    VkResult res = vkQueuePresentKHR(g_vk.queue, &present_info);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        g_vk.resize_pending = true;
    }

    g_vk.current_frame = (f + 1) % MAX_FRAMES_IN_FLIGHT;
    g_vk.frame_active = false;
}

VkInstance xemu_vk_get_instance(void) { return g_vk.instance; }
VkPhysicalDevice xemu_vk_get_physical_device(void) { return g_vk.physical_device; }
VkDevice xemu_vk_get_device(void) { return g_vk.device; }
uint32_t xemu_vk_get_queue_family(void) { return g_vk.queue_family; }
VkQueue xemu_vk_get_queue(void) { return g_vk.queue; }
VkDescriptorPool xemu_vk_get_descriptor_pool(void) { return g_vk.descriptor_pool; }
VkRenderPass xemu_vk_get_render_pass(void) { return g_vk.render_pass; }
uint32_t xemu_vk_get_min_image_count(void) { return g_vk.min_image_count; }
uint32_t xemu_vk_get_image_count(void) { return g_vk.image_count; }
VkCommandBuffer xemu_vk_get_current_cmd(void)
{
    return g_vk.command_buffers[g_vk.current_frame];
}
VkExtent2D xemu_vk_get_swapchain_extent(void) { return g_vk.swapchain_extent; }

bool xemu_vk_get_device_uuid(uint8_t uuid[16])
{
    if (!g_vk.initialized || g_vk.physical_device == VK_NULL_HANDLE ||
        !vkGetPhysicalDeviceProperties2) {
        return false;
    }
    VkPhysicalDeviceIDProperties id_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 props2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &id_props,
    };
    vkGetPhysicalDeviceProperties2(g_vk.physical_device, &props2);
    memcpy(uuid, id_props.deviceUUID, VK_UUID_SIZE);
    return true;
}

void xemu_vk_wait_idle(void)
{
    if (g_vk.initialized && g_vk.device != VK_NULL_HANDLE && vkDeviceWaitIdle) {
        vkDeviceWaitIdle(g_vk.device);
    }
}
