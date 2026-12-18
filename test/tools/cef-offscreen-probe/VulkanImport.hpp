// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — test tools
// Role: Imports the DMA-BUF of a CEF paint into Vulkan, copies it and waits for the copy to be readable.
// Thread: ui-loop | Alloc: unrestricted
// LLM: probe only (docs/CEF_OFFSCREEN.md): it waits on the GPU inside the callback, which an engine must not do

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <linux/dma-buf.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

namespace probe {

struct Plane {
    int           fd     = -1;
    std::uint32_t stride = 0;
    std::uint64_t offset = 0;
    std::uint64_t size   = 0;
};

struct Frame {
    int                width    = 0;
    int                height   = 0;
    int                format   = 0;  // cef_color_type_t: 0 RGBA, 1 BGRA
    std::uint64_t      modifier = 0;
    std::vector<Plane> planes;
};

/// What the implicit fence of the dma-buf's writer was when the callback came, after waiting for it: nothing may read the
/// image before. `ready` is false when the fence did not signal in time, or could not be asked for.
struct WriteFence {
    bool        ready = false;
    std::string state;
};
inline WriteFence awaitWriteFence(int fd) {
#if defined(DMA_BUF_IOCTL_EXPORT_SYNC_FILE)
    dma_buf_export_sync_file request{};
    request.flags = DMA_BUF_SYNC_READ;  // what a reader must wait for: the write fences
    request.fd    = -1;
    if (ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &request) != 0 || request.fd < 0)
        return {false, std::string("no sync file exported (errno ") + std::to_string(errno) + ")"};
    pollfd     waited{request.fd, POLLIN, 0};
    int        polled    = poll(&waited, 1, 0);
    const bool signalled = polled == 1 && waited.revents == POLLIN;
    if (polled == 0)
        polled = poll(&waited, 1, 1000);
    // A fence in error reports POLLERR, not readiness: the writer did not finish.
    const bool ready = polled == 1 && waited.revents == POLLIN;
    close(request.fd);
    if (signalled)
        return {true, "implicit write fence already signalled"};
    return {ready, ready ? "implicit write fence still pending, then signalled" : "implicit write fence not signalled (error or one second)"};
#else
    static_cast<void>(fd);
    return {false, "not observable: this kernel header has no DMA_BUF_IOCTL_EXPORT_SYNC_FILE"};
#endif
}

class VulkanImport {
public:
    VulkanImport()                               = default;
    VulkanImport(const VulkanImport&)            = delete;
    VulkanImport& operator=(const VulkanImport&) = delete;
    ~VulkanImport() {
        if (handle) {
            vkDeviceWaitIdle(handle);
            vkDestroyBuffer(handle, staging, nullptr);
            vkFreeMemory(handle, stagingMemory, nullptr);
            vkDestroyFence(handle, fence, nullptr);
            vkDestroyCommandPool(handle, pool, nullptr);
            vkDestroyDevice(handle, nullptr);
        }
        if (instance)
            vkDestroyInstance(instance, nullptr);
    }

    [[nodiscard]] std::string device() const {
        return name.empty() ? "none" : name;
    }

    /// Imports the frame, copies it to a host buffer and waits; the bytes live until the next copy.
    [[nodiscard]] std::expected<std::span<const std::uint8_t>, std::string> copy(const Frame& frame) {
        if (!attempted)
            failure = open();
        if (!failure.empty())
            return std::unexpected(failure);
        const auto format = frame.format == 0 ? VK_FORMAT_R8G8B8A8_UNORM : frame.format == 1 ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_UNDEFINED;
        if (format == VK_FORMAT_UNDEFINED)
            return std::unexpected("unknown CEF colour type " + std::to_string(frame.format));
        if (frame.planes.empty() || frame.width <= 0 || frame.height <= 0)
            return std::unexpected("an empty frame");
        // "Invalid" is DRM's word for a layout the exporter does not state: Vulkan has no explicit import of it.
        constexpr std::uint64_t modifierInvalid = 0x00ff'ffff'ffff'ffffULL;
        if (frame.modifier == modifierInvalid)
            return std::unexpected("DRM_FORMAT_MOD_INVALID: the description does not state the layout");
        // One import and one fence serve one dma-buf: planes backed by several would each need their own.
        struct stat first{};
        for (const auto& plane : frame.planes) {
            struct stat status{};
            if (fstat(plane.fd, &status) != 0 || (&plane != &frame.planes.front() && status.st_ino != first.st_ino))
                return std::unexpected("the planes are not backed by one dma-buf");
            if (&plane == &frame.planes.front())
                first = status;
        }
        if (const auto text = staged(static_cast<VkDeviceSize>(frame.width) * frame.height * 4); !text.empty())
            return std::unexpected(text);

        std::vector<VkSubresourceLayout> layouts;
        for (const auto& plane : frame.planes)
            layouts.push_back({.offset = plane.offset, .size = 0, .rowPitch = plane.stride, .arrayPitch = 0, .depthPitch = 0});
        VkImageDrmFormatModifierExplicitCreateInfoEXT modifier{VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT};
        modifier.drmFormatModifier           = frame.modifier;
        modifier.drmFormatModifierPlaneCount = static_cast<std::uint32_t>(layouts.size());
        modifier.pPlaneLayouts               = layouts.data();
        VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &modifier};
        external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
        info.imageType     = VK_IMAGE_TYPE_2D;
        info.format        = format;
        info.extent        = {static_cast<std::uint32_t>(frame.width), static_cast<std::uint32_t>(frame.height), 1};
        info.mipLevels     = 1;
        info.arrayLayers   = 1;
        info.samples       = VK_SAMPLE_COUNT_1_BIT;
        info.tiling        = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
        info.usage         = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image      = VK_NULL_HANDLE;
        if (const auto result = vkCreateImage(handle, &info, nullptr, &image); result != VK_SUCCESS)
            return std::unexpected("vkCreateImage with the DRM modifier failed (" + std::to_string(result) + ")");
        VkDeviceMemory memory = VK_NULL_HANDLE;
        auto           result = copyFrom(image, memory, frame);
        vkDestroyImage(handle, image, nullptr);
        vkFreeMemory(handle, memory, nullptr);
        return result;
    }

private:
    [[nodiscard]] std::expected<std::span<const std::uint8_t>, std::string> copyFrom(VkImage image, VkDeviceMemory& memory, const Frame& frame) {
        VkMemoryFdPropertiesKHR properties{VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
        if (const auto result = fdProperties(handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, frame.planes.front().fd, &properties);
            result != VK_SUCCESS)
            return std::unexpected("vkGetMemoryFdPropertiesKHR failed (" + std::to_string(result) + ")");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(handle, image, &requirements);
        const auto type = memoryType(requirements.memoryTypeBits & properties.memoryTypeBits, 0);
        if (type == UINT32_MAX)
            return std::unexpected("no memory type takes this DMA-BUF");
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = image;
        VkImportMemoryFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &dedicated};
        import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        import.fd         = dup(frame.planes.front().fd);  // Vulkan owns the duplicate once the allocation succeeds
        if (import.fd < 0)
            return std::unexpected("the DMA-BUF descriptor cannot be duplicated");
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import};
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = type;
        if (const auto result = vkAllocateMemory(handle, &allocation, nullptr, &memory); result != VK_SUCCESS) {
            close(import.fd);
            return std::unexpected("importing the DMA-BUF memory failed (" + std::to_string(result) + ")");
        }
        if (vkBindImageMemory(handle, image, memory, 0) != VK_SUCCESS)
            return std::unexpected("binding the imported memory failed");

        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkResetCommandBuffer(commands, 0);
        vkBeginCommandBuffer(commands, &begin);
        // Acquired from the foreign queue (Chromium's GPU process) in GENERAL, which keeps the content.
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
        barrier.dstQueueFamilyIndex = family;
        barrier.image               = image;
        barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent      = {static_cast<std::uint32_t>(frame.width), static_cast<std::uint32_t>(frame.height), 1};
        vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);
        // Handed back as it came: released to the foreign queue in GENERAL, for Chromium's next use of the resource.
        VkImageMemoryBarrier back = barrier;
        back.srcAccessMask        = VK_ACCESS_TRANSFER_READ_BIT;
        back.dstAccessMask        = 0;
        back.oldLayout            = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back.newLayout            = VK_IMAGE_LAYOUT_GENERAL;
        back.srcQueueFamilyIndex  = family;
        back.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_FOREIGN_EXT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &back);
        vkEndCommandBuffer(commands);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers    = &commands;
        vkResetFences(handle, 1, &fence);
        if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
            return std::unexpected("the copy cannot be submitted");
        // No time limit: the image and its memory are destroyed on return, so the GPU must be done with them (a hung device
        // ends the wait with VK_ERROR_DEVICE_LOST).
        if (vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
            return std::unexpected("the device was lost during the copy");
        return std::span(static_cast<const std::uint8_t*>(mapped), static_cast<std::size_t>(frame.width) * frame.height * 4);
    }

    [[nodiscard]] std::string open() {
        attempted = true;
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo = &application;
        if (vkCreateInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS)
            return "no Vulkan 1.2 instance";
        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        static constexpr std::array extensions{"VK_KHR_external_memory_fd",
                                               "VK_EXT_external_memory_dma_buf",
                                               "VK_EXT_image_drm_format_modifier",
                                               "VK_EXT_queue_family_foreign"};
        for (const auto candidate : devices) {  // a discrete GPU first, then whatever takes a DMA-BUF
            VkPhysicalDeviceProperties described{};
            vkGetPhysicalDeviceProperties(candidate, &described);
            std::uint32_t available = 0;
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, nullptr);
            std::vector<VkExtensionProperties> listed(available);
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, listed.data());
            const bool complete = std::ranges::all_of(extensions, [&](const char* wanted) {
                return std::ranges::any_of(listed, [&](const auto& item) {
                    return std::strcmp(item.extensionName, wanted) == 0;
                });
            });
            if (complete && (!physical || described.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)) {
                physical = candidate;
                name = std::string(described.deviceName) + ", Vulkan driver " + std::to_string(VK_API_VERSION_MAJOR(described.driverVersion)) + "."
                       + std::to_string(VK_API_VERSION_MINOR(described.driverVersion)) + "." + std::to_string(VK_API_VERSION_PATCH(described.driverVersion));
                if (described.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                    break;
            }
        }
        if (!physical)
            return "no Vulkan device imports a DMA-BUF with a DRM modifier";
        const float             priority = 1.0F;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        std::uint32_t           families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
        std::vector<VkQueueFamilyProperties> properties(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, properties.data());
        for (family = 0; family < families && !(properties[family].queueFlags & VK_QUEUE_GRAPHICS_BIT); ++family) { }
        if (family == families)
            return "no graphics queue";
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount       = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount    = 1;
        deviceInfo.pQueueCreateInfos       = &queueInfo;
        deviceInfo.enabledExtensionCount   = static_cast<std::uint32_t>(extensions.size());
        deviceInfo.ppEnabledExtensionNames = extensions.data();
        if (vkCreateDevice(physical, &deviceInfo, nullptr, &handle) != VK_SUCCESS)
            return "vkCreateDevice failed";
        fdProperties = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(vkGetDeviceProcAddr(handle, "vkGetMemoryFdPropertiesKHR"));
        vkGetDeviceQueue(handle, family, 0, &queue);
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = family;
        VkCommandBufferAllocateInfo buffers{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        buffers.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        buffers.commandBufferCount = 1;
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateCommandPool(handle, &poolInfo, nullptr, &pool) != VK_SUCCESS)
            return "no command pool";
        buffers.commandPool = pool;
        if (!fdProperties || vkAllocateCommandBuffers(handle, &buffers, &commands) != VK_SUCCESS
            || vkCreateFence(handle, &fenceInfo, nullptr, &fence) != VK_SUCCESS)
            return "the Vulkan device cannot record the copy";
        return {};
    }

    void dropStaging() {
        vkDestroyBuffer(handle, staging, nullptr);
        vkFreeMemory(handle, stagingMemory, nullptr);  // unmaps it too
        staging       = VK_NULL_HANDLE;
        stagingMemory = VK_NULL_HANDLE;
        mapped        = nullptr;
        stagingSize   = 0;
    }

    [[nodiscard]] std::string staged(VkDeviceSize size) {
        if (size <= stagingSize)
            return {};
        dropStaging();
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size  = size;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(handle, &info, nullptr, &staging) != VK_SUCCESS)
            return "no staging buffer";
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(handle, staging, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (allocation.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(handle, &allocation, nullptr, &stagingMemory) != VK_SUCCESS
            || vkBindBufferMemory(handle, staging, stagingMemory, 0) != VK_SUCCESS
            || vkMapMemory(handle, stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            dropStaging();
            return "no host memory for the copy";
        }
        stagingSize = size;
        return {};
    }

    [[nodiscard]] std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags wanted) const {
        VkPhysicalDeviceMemoryProperties properties{};
        vkGetPhysicalDeviceMemoryProperties(physical, &properties);
        for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i)
            if ((bits & (1U << i)) && (properties.memoryTypes[i].propertyFlags & wanted) == wanted)
                return i;
        return UINT32_MAX;
    }

    bool                           attempted = false;
    std::string                    failure;
    std::string                    name;
    VkInstance                     instance      = VK_NULL_HANDLE;
    VkPhysicalDevice               physical      = VK_NULL_HANDLE;
    VkDevice                       handle        = VK_NULL_HANDLE;
    VkQueue                        queue         = VK_NULL_HANDLE;
    std::uint32_t                  family        = 0;
    VkCommandPool                  pool          = VK_NULL_HANDLE;
    VkCommandBuffer                commands      = VK_NULL_HANDLE;
    VkFence                        fence         = VK_NULL_HANDLE;
    VkBuffer                       staging       = VK_NULL_HANDLE;
    VkDeviceMemory                 stagingMemory = VK_NULL_HANDLE;
    VkDeviceSize                   stagingSize   = 0;
    void*                          mapped        = nullptr;
    PFN_vkGetMemoryFdPropertiesKHR fdProperties  = nullptr;
};

}  // namespace probe
