// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: Draws the Boing Ball, composes the interface texture over it on the GPU and presents both into an X11 window (Linux).
// Thread: worker-safe | Alloc: unrestricted
// LLM: docs/NATIVE_RENDERING_EXAMPLE.md; copies on the interface thread, submit() on the engine's; one frame at a time: a
// texture is read only until its fence signalled, and a lent DMA-BUF only until copy() returns

#pragma once

#include "BoingShaderSpirv.hpp"
#include "Engine.hpp"
#include "InterfaceComposeSpirv.hpp"
#include <webfront/components/graphics/UiTexture.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <linux/dma-buf.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <X11/Xlib.h>
#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>

// The members a Vulkan structure does not name here are meant to be zero.
#if defined(__GNUC__)
    #pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

namespace nativerender {

/// The device the scene, the copies of the interface and the composition share. Textures keep it alive.
class VulkanInterfaceDevice {
public:
    VkInstance                     instance{VK_NULL_HANDLE};
    VkPhysicalDevice               physical{VK_NULL_HANDLE};
    VkDevice                       handle{VK_NULL_HANDLE};
    VkQueue                        queue{VK_NULL_HANDLE};
    std::uint32_t                  family{0};
    std::mutex                     submission;     ///< A queue is used by one thread at a time.
    std::atomic<bool>              lost{false};    ///< The device answered VK_ERROR_DEVICE_LOST: nothing more is given to it.
    std::atomic<bool>              losing{false};  ///< A check asks for that answer at the next submission.
    VkSurfaceKHR                   surface{VK_NULL_HANDLE};
    std::string                    name;
    bool                           imports{false};  ///< Whether the extensions that import a DMA-BUF are enabled.
    PFN_vkGetMemoryFdPropertiesKHR fdProperties{nullptr};

    VulkanInterfaceDevice()                                        = default;
    VulkanInterfaceDevice(const VulkanInterfaceDevice&)            = delete;
    VulkanInterfaceDevice& operator=(const VulkanInterfaceDevice&) = delete;
    ~VulkanInterfaceDevice() {
        if (handle)
            vkDestroyDevice(handle, nullptr);
        if (surface)
            vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance)
            vkDestroyInstance(instance, nullptr);
    }

    /// Opens a device that presents into `window`; `wanted` is a part of its name, empty for a discrete GPU first. Empty when
    /// done, else why not.
    [[nodiscard]] std::string open(::Display* display, ::Window window, const std::string& wanted) {
        static constexpr std::array instanceExtensions{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
        VkApplicationInfo           application{.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
        VkInstanceCreateInfo        info{.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                         .pApplicationInfo        = &application,
                                         .enabledExtensionCount   = static_cast<std::uint32_t>(instanceExtensions.size()),
                                         .ppEnabledExtensionNames = instanceExtensions.data()};
        if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS)
            return "no Vulkan 1.2 instance that presents into X11 windows";
        VkXlibSurfaceCreateInfoKHR surfaceInfo{.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, .dpy = display, .window = window};
        if (vkCreateXlibSurfaceKHR(instance, &surfaceInfo, nullptr, &surface) != VK_SUCCESS)
            return "no Vulkan surface for the window";
        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        static constexpr std::array importing{VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
                                              VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
                                              VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
                                              VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME};
        bool                        discrete = false;
        for (const auto candidate : devices) {
            VkPhysicalDeviceProperties described{};
            vkGetPhysicalDeviceProperties(candidate, &described);
            if (!wanted.empty() && std::string_view(described.deviceName).find(wanted) == std::string_view::npos)
                continue;
            std::uint32_t available = 0;
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, nullptr);
            std::vector<VkExtensionProperties> listed(available);
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, listed.data());
            const auto has = [&](const char* extension) {
                return std::ranges::any_of(listed, [&](const auto& item) {
                    return std::strcmp(item.extensionName, extension) == 0;
                });
            };
            std::uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
            std::vector<VkQueueFamilyProperties> properties(families);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, properties.data());
            std::uint32_t found = 0;
            for (; found < families; ++found) {
                VkBool32 presents = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(candidate, found, surface, &presents);
                if (presents && (properties[found].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (properties[found].queueFlags & VK_QUEUE_COMPUTE_BIT))
                    break;
            }
            if (found == families || !has(VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                continue;
            const bool isDiscrete = described.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            if (physical && (discrete || !isDiscrete))
                continue;
            physical = candidate;
            family   = found;
            name     = described.deviceName;
            discrete = isDiscrete;
            imports  = std::ranges::all_of(importing, has);
        }
        if (!physical)
            return wanted.empty() ? "no Vulkan device presents into the window" : "no Vulkan device of that name presents into the window";
        std::vector<const char*> extensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        if (imports)
            extensions.insert(extensions.end(), importing.begin(), importing.end());
        const float             priority = 1.0F;
        VkDeviceQueueCreateInfo queues{.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                       .queueFamilyIndex = family,
                                       .queueCount       = 1,
                                       .pQueuePriorities = &priority};
        VkDeviceCreateInfo      device{.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                       .queueCreateInfoCount    = 1,
                                       .pQueueCreateInfos       = &queues,
                                       .enabledExtensionCount   = static_cast<std::uint32_t>(extensions.size()),
                                       .ppEnabledExtensionNames = extensions.data()};
        if (vkCreateDevice(physical, &device, nullptr, &handle) != VK_SUCCESS)
            return "vkCreateDevice failed on " + name;
        vkGetDeviceQueue(handle, family, 0, &queue);
        if (imports)
            fdProperties = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(vkGetDeviceProcAddr(handle, "vkGetMemoryFdPropertiesKHR"));
        return {};
    }

    /// The answer of a call, remembered when it says that the device is gone.
    VkResult heard(VkResult answer) noexcept {
        if (answer == VK_ERROR_DEVICE_LOST)
            lost = true;
        return answer;
    }
    VkResult submit(const VkSubmitInfo& work, VkFence fence) {
        const std::scoped_lock lock{submission};
        return heard(lost || losing ? VK_ERROR_DEVICE_LOST : vkQueueSubmit(queue, 1, &work, fence));
    }

    [[nodiscard]] std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags wanted) const {
        VkPhysicalDeviceMemoryProperties properties{};
        vkGetPhysicalDeviceMemoryProperties(physical, &properties);
        for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i)
            if ((bits & (1U << i)) && (properties.memoryTypes[i].propertyFlags & wanted) == wanted)
                return i;
        return UINT32_MAX;
    }
};

namespace detail {

inline void barrier(VkCommandBuffer      commands,
                    VkImage              image,
                    VkImageLayout        from,
                    VkImageLayout        to,
                    VkAccessFlags        wrote,
                    VkAccessFlags        reads,
                    VkPipelineStageFlags after,
                    VkPipelineStageFlags before,
                    std::uint32_t        fromFamily = VK_QUEUE_FAMILY_IGNORED,
                    std::uint32_t        toFamily   = VK_QUEUE_FAMILY_IGNORED) {
    VkImageMemoryBarrier change{
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask       = wrote,
        .dstAccessMask       = reads,
        .oldLayout           = from,
        .newLayout           = to,
        .srcQueueFamilyIndex = fromFamily,
        .dstQueueFamilyIndex = toFamily,
        .image               = image,
        .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
    };
    vkCmdPipelineBarrier(commands, after, before, 0, 0, nullptr, 0, nullptr, 1, &change);
}

struct Buffer {
    VkBuffer       handle{VK_NULL_HANDLE};
    VkDeviceMemory memory{VK_NULL_HANDLE};
    VkDeviceSize   size{0};
    void*          mapped{nullptr};

    [[nodiscard]] bool make(const VulkanInterfaceDevice& device, VkDeviceSize wanted, VkBufferUsageFlags usage, bool host) {
        destroy(device);
        VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = wanted, .usage = usage};
        if (vkCreateBuffer(device.handle, &info, nullptr, &handle) != VK_SUCCESS)
            return false;
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device.handle, handle, &requirements);
        const VkMemoryPropertyFlags kind = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                                : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        VkMemoryAllocateInfo        allocation{.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                               .allocationSize  = requirements.size,
                                               .memoryTypeIndex = device.memoryType(requirements.memoryTypeBits, kind)};
        if (allocation.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device.handle, &allocation, nullptr, &memory) != VK_SUCCESS
            || vkBindBufferMemory(device.handle, handle, memory, 0) != VK_SUCCESS
            || (host && vkMapMemory(device.handle, memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)) {
            destroy(device);
            return false;
        }
        size = wanted;
        return true;
    }
    void destroy(const VulkanInterfaceDevice& device) noexcept {
        vkDestroyBuffer(device.handle, handle, nullptr);
        vkFreeMemory(device.handle, memory, nullptr);  // unmaps it too
        *this = {};
    }
};

/// A command buffer of its own pool and the fence that says the GPU is done with it.
struct Commands {
    VkCommandPool   pool{VK_NULL_HANDLE};
    VkCommandBuffer buffer{VK_NULL_HANDLE};
    VkFence         fence{VK_NULL_HANDLE};

    [[nodiscard]] bool make(const VulkanInterfaceDevice& device) {
        VkCommandPoolCreateInfo info{.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                     .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                     .queueFamilyIndex = device.family};
        if (vkCreateCommandPool(device.handle, &info, nullptr, &pool) != VK_SUCCESS)
            return false;
        VkCommandBufferAllocateInfo allocation{.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                               .commandPool        = pool,
                                               .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                               .commandBufferCount = 1};
        VkFenceCreateInfo           done{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        return vkAllocateCommandBuffers(device.handle, &allocation, &buffer) == VK_SUCCESS
               && vkCreateFence(device.handle, &done, nullptr, &fence) == VK_SUCCESS;
    }
    void begin() {
        VkCommandBufferBeginInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vkResetCommandBuffer(buffer, 0);
        vkBeginCommandBuffer(buffer, &info);
    }
    /// Submits and waits: what the commands read and wrote is free when this returns. No time limit, so nothing is freed
    /// under the GPU; a lost device ends the wait with an error.
    [[nodiscard]] bool run(VulkanInterfaceDevice& device, VkSemaphore wait = VK_NULL_HANDLE, VkSemaphore signal = VK_NULL_HANDLE) {
        vkEndCommandBuffer(buffer);
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo               submit{.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                          .waitSemaphoreCount   = wait ? 1U : 0U,
                                          .pWaitSemaphores      = &wait,
                                          .pWaitDstStageMask    = &stage,
                                          .commandBufferCount   = 1,
                                          .pCommandBuffers      = &buffer,
                                          .signalSemaphoreCount = signal ? 1U : 0U,
                                          .pSignalSemaphores    = &signal};
        vkResetFences(device.handle, 1, &fence);
        return device.submit(submit, fence) == VK_SUCCESS && device.heard(vkWaitForFences(device.handle, 1, &fence, VK_TRUE, UINT64_MAX)) == VK_SUCCESS;
    }
    void destroy(const VulkanInterfaceDevice& device) noexcept {
        vkDestroyFence(device.handle, fence, nullptr);
        vkDestroyCommandPool(device.handle, pool, nullptr);
        *this = {};
    }
};

/// Waits for the implicit write fence of a DMA-BUF: nothing may read the image before. Empty when it may, else why not.
inline std::string awaitWriter(int fd) {
#if defined(DMA_BUF_IOCTL_EXPORT_SYNC_FILE)
    dma_buf_export_sync_file request{};
    request.flags = DMA_BUF_SYNC_READ;  // what a reader must wait for
    request.fd    = -1;
    if (ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &request) != 0 || request.fd < 0)
        return std::format("the DMA-BUF gives no fence of its writer (errno {})", errno);
    pollfd     waited{request.fd, POLLIN, 0};
    const int  polled = poll(&waited, 1, 1000);
    const bool ready  = polled == 1 && waited.revents == POLLIN;  // a fence in error reports POLLERR
    close(request.fd);
    return ready ? std::string{} : "the writer of the DMA-BUF did not finish";
#else
    static_cast<void>(fd);
    return "this build cannot ask a DMA-BUF for the fence of its writer";
#endif
}

/// The interface texture: filled from pixels in memory or from a lent DMA-BUF, then sampled by the composition.
class InterfaceTexture final : public webfront::graphics::UiTexture {
    std::shared_ptr<VulkanInterfaceDevice> device;
    webfront::graphics::UiSize             size;
    VkImage                                image{VK_NULL_HANDLE};
    VkDeviceMemory                         memory{VK_NULL_HANDLE};
    VkImageView                            view{VK_NULL_HANDLE};
    Commands                               commands{};
    Buffer                                 staging{};

public:
    InterfaceTexture(std::shared_ptr<VulkanInterfaceDevice> shared, webfront::graphics::UiSize wanted) : device(std::move(shared)), size(wanted) { }
    InterfaceTexture(const InterfaceTexture&)            = delete;
    InterfaceTexture& operator=(const InterfaceTexture&) = delete;
    InterfaceTexture(InterfaceTexture&&)                 = delete;
    InterfaceTexture& operator=(InterfaceTexture&&)      = delete;
    ~InterfaceTexture() override {
        vkDestroyImageView(device->handle, view, nullptr);
        vkDestroyImage(device->handle, image, nullptr);
        vkFreeMemory(device->handle, memory, nullptr);
        commands.destroy(*device);
        staging.destroy(*device);
    }

    [[nodiscard]] bool make() {
        VkImageCreateInfo info{
            .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType   = VK_IMAGE_TYPE_2D,
            .format      = VK_FORMAT_B8G8R8A8_UNORM,
            .extent      = {size.width, size.height, 1},
            .mipLevels   = 1,
            .arrayLayers = 1,
            .samples     = VK_SAMPLE_COUNT_1_BIT,
            .usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT  // read back by the proof
        };
        if (vkCreateImage(device->handle, &info, nullptr, &image) != VK_SUCCESS)
            return false;
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device->handle, image, &requirements);
        VkMemoryAllocateInfo allocation{.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                        .allocationSize  = requirements.size,
                                        .memoryTypeIndex = device->memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        if (vkAllocateMemory(device->handle, &allocation, nullptr, &memory) != VK_SUCCESS || vkBindImageMemory(device->handle, image, memory, 0) != VK_SUCCESS)
            return false;
        VkImageViewCreateInfo viewInfo{
            .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image            = image,
            .viewType         = VK_IMAGE_VIEW_TYPE_2D,
            .format           = VK_FORMAT_B8G8R8A8_UNORM,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
        };
        return vkCreateImageView(device->handle, &viewInfo, nullptr, &view) == VK_SUCCESS && commands.make(*device);
    }
    [[nodiscard]] VkImageView sampled() const noexcept {
        return view;
    }

    std::expected<void, std::string> copy(const webfront::graphics::UiSource& source) override {
        if (webfront::graphics::sizeOf(source) != size)
            return std::unexpected("not an image of this texture's size");
        if (const auto* pixels = std::get_if<webfront::graphics::CpuImage>(&source))
            return upload(*pixels);
        if (const auto* shared = std::get_if<webfront::graphics::DmabufImage>(&source))
            return import(*shared);
        return std::unexpected("this engine reads pixels in memory and DMA-BUF only");
    }

    /// The proof of shared images (graphics/UiProof.hpp) reads the imported test image back: once, never during composition.
    /// The texture is in the layout the composition samples it in before and after.
    std::expected<webfront::graphics::UiPixels, std::string> read() override {
        const std::size_t row = std::size_t{size.width} * 4;
        Buffer            back;
        if (!back.make(*device, row * size.height, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true))
            return std::unexpected("no host memory to read the texture back");
        commands.begin();
        barrier(commands.buffer,
                image,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_SHADER_READ_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        const VkBufferImageCopy region{
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent      = {size.width, size.height, 1}
        };
        vkCmdCopyImageToBuffer(commands.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &region);
        barrier(commands.buffer,
                image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        if (!commands.run(*device)) {
            back.destroy(*device);
            return std::unexpected("the device refused the read-back");
        }
        webfront::graphics::UiPixels pixels{.size = size, .stride = row, .format = webfront::graphics::UiPixelFormat::bgra8, .bytes = {}};
        const auto*                  bytes = static_cast<const std::uint8_t*>(back.mapped);
        pixels.bytes.assign(bytes, bytes + row * size.height);
        back.destroy(*device);
        return pixels;
    }

private:
    void toCopy() {
        barrier(commands.buffer,
                image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                0,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
    }
    void toSample() {
        barrier(commands.buffer,
                image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    }

    std::expected<void, std::string> upload(const webfront::graphics::CpuImage& pixels) {
        const std::size_t row = std::size_t{size.width} * 4;
        if (staging.size < row * size.height && !staging.make(*device, row * size.height, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true))
            return std::unexpected("no host memory for the upload");
        for (std::uint32_t line = 0; line < size.height; ++line)
            std::memcpy(static_cast<std::uint8_t*>(staging.mapped) + line * row, pixels.pixels + line * pixels.stride, row);
        commands.begin();
        toCopy();
        VkBufferImageCopy region{
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent      = {size.width, size.height, 1}
        };
        vkCmdCopyBufferToImage(commands.buffer, staging.handle, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        toSample();
        if (!commands.run(*device))
            return std::unexpected("the device refused the upload");
        return {};
    }

    /// Imports the lent buffer, copies it into the texture and drops every reference to it before returning.
    std::expected<void, std::string> import(const webfront::graphics::DmabufImage& lent) {
        if (!device->imports || !device->fdProperties)
            return std::unexpected(device->name + " cannot import a DMA-BUF");
        const auto format = lent.fourcc == webfront::graphics::fourccArgb8888 ? VK_FORMAT_B8G8R8A8_UNORM
                            : lent.fourcc == 0x34324241                       ? VK_FORMAT_R8G8B8A8_UNORM  // 'AB24'
                                                                              : VK_FORMAT_UNDEFINED;
        if (format == VK_FORMAT_UNDEFINED)
            return std::unexpected(std::format("unknown DRM format {:#x}", lent.fourcc));
        constexpr std::uint64_t modifierInvalid = 0x00ff'ffff'ffff'ffffULL;
        if (lent.modifier == modifierInvalid)
            return std::unexpected("DRM_FORMAT_MOD_INVALID: the layout of the image is not stated");
        if (lent.planes.empty())
            return std::unexpected("an image with no plane");
        struct stat first{};
        for (std::size_t i = 0; i < lent.planes.size(); ++i) {
            struct stat status{};
            if (fstat(lent.planes[i].fd, &status) != 0 || (i != 0 && status.st_ino != first.st_ino))
                return std::unexpected("the planes are not backed by one DMA-BUF");
            if (i == 0)
                first = status;
        }
        if (!supports(format, lent.modifier))
            return std::unexpected(std::format("{} does not import the DRM modifier {:#x}: the browser paints on another GPU, or with a layout this "
                                               "one cannot read",
                                               device->name,
                                               lent.modifier));
        if (format != VK_FORMAT_B8G8R8A8_UNORM && !blits(format, lent.modifier))
            return std::unexpected(std::format("{} cannot convert an image of the DRM modifier {:#x}", device->name, lent.modifier));
        if (auto why = awaitWriter(lent.planes.front().fd); !why.empty())
            return std::unexpected(why);

        std::vector<VkSubresourceLayout> layouts;
        for (const auto& plane : lent.planes)
            layouts.push_back({.offset = plane.offset, .size = 0, .rowPitch = plane.stride, .arrayPitch = 0, .depthPitch = 0});
        VkImageDrmFormatModifierExplicitCreateInfoEXT modifier{.sType             = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
                                                               .drmFormatModifier = lent.modifier,
                                                               .drmFormatModifierPlaneCount = static_cast<std::uint32_t>(layouts.size()),
                                                               .pPlaneLayouts               = layouts.data()};
        VkExternalMemoryImageCreateInfo               external{.sType       = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
                                                               .pNext       = &modifier,
                                                               .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
        VkImageCreateInfo                             info{
            .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext       = &external,
            .imageType   = VK_IMAGE_TYPE_2D,
            .format      = format,
            .extent      = {size.width, size.height, 1},
            .mipLevels   = 1,
            .arrayLayers = 1,
            .samples     = VK_SAMPLE_COUNT_1_BIT,
            .tiling      = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
            .usage       = VK_IMAGE_USAGE_TRANSFER_SRC_BIT
        };
        struct Borrowed {
            VkDevice       device;
            VkImage        image{VK_NULL_HANDLE};
            VkDeviceMemory memory{VK_NULL_HANDLE};
            ~Borrowed() {
                vkDestroyImage(device, image, nullptr);
                vkFreeMemory(device, memory, nullptr);
            }
        } borrowed{device->handle};
        if (vkCreateImage(device->handle, &info, nullptr, &borrowed.image) != VK_SUCCESS)
            return std::unexpected("the image of the DMA-BUF cannot be created");
        VkMemoryFdPropertiesKHR properties{.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
        if (device->fdProperties(device->handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, lent.planes.front().fd, &properties) != VK_SUCCESS)
            return std::unexpected("the DMA-BUF cannot be described");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device->handle, borrowed.image, &requirements);
        VkMemoryDedicatedAllocateInfo dedicated{.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = borrowed.image};
        VkImportMemoryFdInfoKHR       importing{.sType      = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
                                                .pNext      = &dedicated,
                                                .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                                                .fd         = dup(lent.planes.front().fd)};  // Vulkan's once allocated
        if (importing.fd < 0)
            return std::unexpected("the DMA-BUF descriptor cannot be duplicated");
        VkMemoryAllocateInfo allocation{.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                        .pNext           = &importing,
                                        .allocationSize  = requirements.size,
                                        .memoryTypeIndex = device->memoryType(requirements.memoryTypeBits & properties.memoryTypeBits, 0)};
        if (allocation.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device->handle, &allocation, nullptr, &borrowed.memory) != VK_SUCCESS) {
            close(importing.fd);
            return std::unexpected("the DMA-BUF memory cannot be imported on " + device->name + ": the browser paints on another GPU");
        }
        if (vkBindImageMemory(device->handle, borrowed.image, borrowed.memory, 0) != VK_SUCCESS)
            return std::unexpected("the DMA-BUF memory cannot be bound");

        commands.begin();
        toCopy();
        // Acquired from the foreign queue (the browser's GPU process) in GENERAL, which keeps the content, and released to it.
        barrier(commands.buffer,
                borrowed.image,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                0,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_QUEUE_FAMILY_FOREIGN_EXT,
                device->family);
        const VkImageSubresourceLayers whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        if (format == VK_FORMAT_B8G8R8A8_UNORM) {  // the texture's own format: a copy, which every modifier gives
            const VkImageCopy region{
                .srcSubresource = whole,
                .srcOffset      = {},
                .dstSubresource = whole,
                .dstOffset      = {},
                .extent         = {size.width, size.height, 1}
            };
            vkCmdCopyImage(commands.buffer, borrowed.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        } else {  // a blit converts red, green, blue, alpha images to the texture's order
            VkImageBlit region{.srcSubresource = whole, .srcOffsets = {}, .dstSubresource = whole, .dstOffsets = {}};
            region.srcOffsets[1] = region.dstOffsets[1] = {static_cast<std::int32_t>(size.width), static_cast<std::int32_t>(size.height), 1};
            vkCmdBlitImage(commands.buffer,
                           borrowed.image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1,
                           &region,
                           VK_FILTER_NEAREST);
        }
        barrier(commands.buffer,
                borrowed.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_READ_BIT,
                0,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                device->family,
                VK_QUEUE_FAMILY_FOREIGN_EXT);
        toSample();
        if (!commands.run(*device))
            return std::unexpected("the device refused the copy");
        return {};
    }

    /// Whether an image of `format` with this modifier may be the source of a blit into the texture.
    [[nodiscard]] bool blits(VkFormat format, std::uint64_t wanted) const {
        VkDrmFormatModifierPropertiesListEXT list{.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT};
        VkFormatProperties2                  properties{.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &list};
        vkGetPhysicalDeviceFormatProperties2(device->physical, format, &properties);
        std::vector<VkDrmFormatModifierPropertiesEXT> modifiers(list.drmFormatModifierCount);
        list.pDrmFormatModifierProperties = modifiers.data();
        vkGetPhysicalDeviceFormatProperties2(device->physical, format, &properties);
        VkFormatProperties destination{};
        vkGetPhysicalDeviceFormatProperties(device->physical, VK_FORMAT_B8G8R8A8_UNORM, &destination);
        return (destination.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0 && std::ranges::any_of(modifiers, [&](const auto& each) {
                   return each.drmFormatModifier == wanted && (each.drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) != 0;
               });
    }
    [[nodiscard]] bool supports(VkFormat format, std::uint64_t wanted) const {
        VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifier{.sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
                                                               .drmFormatModifier = wanted};
        VkPhysicalDeviceExternalImageFormatInfo       external{.sType      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
                                                               .pNext      = &modifier,
                                                               .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
        VkPhysicalDeviceImageFormatInfo2              info{.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
                                                           .pNext  = &external,
                                                           .format = format,
                                                           .type   = VK_IMAGE_TYPE_2D,
                                                           .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
                                                           .usage  = VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
        VkExternalImageFormatProperties               answer{.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2                      properties{.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, .pNext = &answer};
        return vkGetPhysicalDeviceImageFormatProperties2(device->physical, &info, &properties) == VK_SUCCESS
               && (answer.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT);
    }
};

class InterfaceTextureFactory final : public webfront::graphics::UiTextureFactory {
    std::shared_ptr<VulkanInterfaceDevice> device;

public:
    explicit InterfaceTextureFactory(std::shared_ptr<VulkanInterfaceDevice> shared) : device(std::move(shared)) { }
    std::expected<std::unique_ptr<webfront::graphics::UiTexture>, std::string> create(webfront::graphics::UiSize size) override {
        auto texture = std::make_unique<InterfaceTexture>(device, size);
        if (!texture->make())
            return std::unexpected("the interface texture cannot be created on " + device->name);
        return texture;
    }
    [[nodiscard]] bool deviceLost() const noexcept override {
        return device->lost;
    }
};

}  // namespace detail

/// The pixels of a composed frame and of its scene alone, B, G, R, A, to check the composition.
struct ComposedCapture {
    std::uint32_t              width{0};
    std::uint32_t              height{0};
    std::vector<std::uint32_t> composed;
    std::vector<std::uint32_t> scene;
    webfront::graphics::UiSize interface{};
    webfront::graphics::UiRect popup{};  ///< Where a drop-down list was composed; empty without one.
};

/// The engine of the example: scene and interface in one GPU frame. The `target` of submit() is the X11 window it was opened
/// on, which the engine presents into itself (`Presentation::nativeTarget`).
class VulkanInterfaceEngine final : public TargetEngine {
public:
    explicit VulkanInterfaceEngine(std::shared_ptr<VulkanInterfaceDevice> shared) : device(std::move(shared)) { }
    VulkanInterfaceEngine(const VulkanInterfaceEngine&)            = delete;
    VulkanInterfaceEngine& operator=(const VulkanInterfaceEngine&) = delete;
    VulkanInterfaceEngine(VulkanInterfaceEngine&&)                 = delete;
    VulkanInterfaceEngine& operator=(VulkanInterfaceEngine&&)      = delete;
    ~VulkanInterfaceEngine() override {
        if (!device->handle)
            return;
        {
            const std::scoped_lock lock{device->submission};
            vkQueueWaitIdle(device->queue);
        }
        dropSwapchain();
        commands.destroy(*device);
        pixels.destroy(*device);
        sceneCopy.destroy(*device);
        composedCopy.destroy(*device);
        vkDestroySemaphore(device->handle, acquired, nullptr);
        vkDestroySampler(device->handle, sampler, nullptr);
        vkDestroyPipeline(device->handle, scenePipeline, nullptr);
        vkDestroyPipeline(device->handle, composePipeline, nullptr);
        vkDestroyPipelineLayout(device->handle, layout, nullptr);
        vkDestroyDescriptorPool(device->handle, descriptors, nullptr);
        vkDestroyDescriptorSetLayout(device->handle, setLayout, nullptr);
    }

    /// The factory of the textures this engine composes, for the UiTextureExchange it reads.
    [[nodiscard]] std::shared_ptr<webfront::graphics::UiTextureFactory> textures() const {
        return std::make_shared<detail::InterfaceTextureFactory>(device);
    }
    /// Makes the pipelines. Empty when done, else why not.
    [[nodiscard]] std::string prepare() {
        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        bindings[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        bindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sets{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = bindings.data()};
        VkPushConstantRange             constants{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SceneConstants)};
        if (vkCreateDescriptorSetLayout(device->handle, &sets, nullptr, &setLayout) != VK_SUCCESS)
            return "no descriptor layout";
        VkPipelineLayoutCreateInfo layouts{.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                           .setLayoutCount         = 1,
                                           .pSetLayouts            = &setLayout,
                                           .pushConstantRangeCount = 1,
                                           .pPushConstantRanges    = &constants};
        if (vkCreatePipelineLayout(device->handle, &layouts, nullptr, &layout) != VK_SUCCESS)
            return "no pipeline layout";
        scenePipeline   = pipeline(shaders::boingScene, sizeof(shaders::boingScene));
        composePipeline = pipeline(shaders::interfaceCompose, sizeof(shaders::interfaceCompose));
        const std::array<VkDescriptorPoolSize, 2> sizes{
            {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}}
        };
        VkDescriptorPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 2, .pPoolSizes = sizes.data()};
        VkSamplerCreateInfo        samplerInfo{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        VkSemaphoreCreateInfo      semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (!scenePipeline || !composePipeline || vkCreateDescriptorPool(device->handle, &pool, nullptr, &descriptors) != VK_SUCCESS
            || vkCreateSampler(device->handle, &samplerInfo, nullptr, &sampler) != VK_SUCCESS
            || vkCreateSemaphore(device->handle, &semaphore, nullptr, &acquired) != VK_SUCCESS || !commands.make(*device))
            return "the pipelines cannot be made on " + device->name;
        const std::array<VkDescriptorSetLayout, 2> each{setLayout, setLayout};  // the page's and the popup's
        VkDescriptorSetAllocateInfo                allocation{.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                              .descriptorPool     = descriptors,
                                                              .descriptorSetCount = 2,
                                                              .pSetLayouts        = each.data()};
        return vkAllocateDescriptorSets(device->handle, &allocation, descriptorSets.data()) == VK_SUCCESS ? std::string{} : "no descriptor set";
    }
    /// The interface to compose; empty, the scene is presented alone.
    void compose(std::optional<webfront::graphics::UiTextureExchange> interface) {
        const std::scoped_lock lock{mutex};
        exchange = std::move(interface);
    }
    /// Keeps a copy of the next frames that composed an interface, for capture().
    void keepCaptures(bool keep) noexcept {
        capturing = keep;
    }
    [[nodiscard]] ComposedCapture capture() const {
        const std::scoped_lock lock{mutex};
        return last;
    }
    /// Frames presented, and those of them that had an interface.
    [[nodiscard]] std::uint64_t presented() const noexcept {
        return frames.load();
    }
    /// When the GPU said the last frame was done, before it was given to the presentation; on the steady clock.
    [[nodiscard]] std::int64_t drawnAt() const noexcept {
        return drawn.load();
    }
    /// The number of the interface's image the last frame chose; 0 before one.
    [[nodiscard]] std::uint64_t shownImage() const noexcept {
        return composedImage.load();
    }
    [[nodiscard]] std::uint64_t composedFrames() const noexcept {
        return withInterface.load();
    }
    [[nodiscard]] std::string failure() const {
        const std::scoped_lock lock{mutex};
        return problem;
    }
    /// The device is gone: this engine draws no more. The host destroys it and makes another, on a device opened anew.
    [[nodiscard]] bool deviceLost() const noexcept {
        return device->lost;
    }
    /// Has the next submission answered VK_ERROR_DEVICE_LOST, and every one after it, as after a reset of the GPU. A real reset
    /// would take the desktop with it.
    void loseDevice() noexcept {
        device->losing = true;
    }

    void submit(const Frame& frame, void* target, std::function<void()> done) override {
        static_cast<void>(target);  // the window the device's surface was made for
        if (!interrupted)
            draw(frame);
        done();
    }
    void interrupt() noexcept override {
        interrupted = true;
    }

private:
    struct SceneConstants {
        float         ball[4];
        float         light[4];
        std::uint32_t size[4];
    };

    VkPipeline pipeline(const std::uint32_t* code, std::size_t bytes) {
        VkShaderModuleCreateInfo info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
        VkShaderModule           module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device->handle, &info, nullptr, &module) != VK_SUCCESS)
            return VK_NULL_HANDLE;
        VkComputePipelineCreateInfo create{
            .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage  = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
            .layout = layout
        };
        VkPipeline made = VK_NULL_HANDLE;
        if (vkCreateComputePipelines(device->handle, VK_NULL_HANDLE, 1, &create, nullptr, &made) != VK_SUCCESS)
            made = VK_NULL_HANDLE;
        vkDestroyShaderModule(device->handle, module, nullptr);
        return made;
    }

    void fail(std::string why) {
        const std::scoped_lock lock{mutex};
        problem = std::move(why);
    }

    void dropSwapchain() noexcept {
        for (const auto semaphore : rendered)
            vkDestroySemaphore(device->handle, semaphore, nullptr);
        rendered.clear();
        images.clear();
        vkDestroySwapchainKHR(device->handle, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }

    bool makeSwapchain() {
        {
            const std::scoped_lock lock{device->submission};
            vkQueueWaitIdle(device->queue);  // the presentations of the old one
        }
        dropSwapchain();
        VkSurfaceCapabilitiesKHR capabilities{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physical, device->surface, &capabilities) != VK_SUCCESS || capabilities.currentExtent.width == 0
            || capabilities.currentExtent.height == 0 || !(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
            return false;
        extent = capabilities.currentExtent;
        VkSwapchainCreateInfoKHR info{.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                      .surface          = device->surface,
                                      .minImageCount    = std::max(2U, capabilities.minImageCount),
                                      .imageFormat      = VK_FORMAT_B8G8R8A8_UNORM,
                                      .imageColorSpace  = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                      .imageExtent      = extent,
                                      .imageArrayLayers = 1,
                                      .imageUsage       = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                      .preTransform     = capabilities.currentTransform,
                                      .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                      .presentMode      = VK_PRESENT_MODE_FIFO_KHR,
                                      .clipped          = VK_TRUE};
        if (vkCreateSwapchainKHR(device->handle, &info, nullptr, &swapchain) != VK_SUCCESS)
            return false;
        std::uint32_t count = 0;
        vkGetSwapchainImagesKHR(device->handle, swapchain, &count, nullptr);
        images.resize(count);
        vkGetSwapchainImagesKHR(device->handle, swapchain, &count, images.data());
        rendered.resize(count);
        VkSemaphoreCreateInfo semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (auto& each : rendered)
            if (vkCreateSemaphore(device->handle, &semaphore, nullptr, &each) != VK_SUCCESS)
                return false;
        return true;
    }

    void draw(const Frame& frame) {
        const auto& scene = frame.ball;
        if (scene.width <= 0 || scene.height <= 0 || device->lost)
            return;
        const auto width = static_cast<std::uint32_t>(scene.width), height = static_cast<std::uint32_t>(scene.height);
        if ((!swapchain || stale) && !makeSwapchain())
            return fail("no swapchain can be made for the window");
        stale                    = false;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
        if (pixels.size != bytes
            && (!pixels.make(*device, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false)
                || !sceneCopy.make(*device, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)
                || !composedCopy.make(*device, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)))
            return fail("no memory for the frame");

        std::uint32_t at    = 0;
        const auto    taken = device->heard(vkAcquireNextImageKHR(device->handle, swapchain, 100'000'000, acquired, VK_NULL_HANDLE, &at));
        if (taken == VK_ERROR_OUT_OF_DATE_KHR) {
            stale = true;
            return;
        }
        if (taken != VK_SUCCESS && taken != VK_SUBOPTIMAL_KHR)
            return;  // no image in time: the frame is dropped
        stale = taken == VK_SUBOPTIMAL_KHR;

        // The last complete image of the interface, the same as long as the page does not change: nothing is copied for it.
        // It is held until the fence of this frame signalled, so the exchange cannot rewrite it under the composition.
        std::optional<webfront::graphics::UiTextureExchange> source;
        {
            const std::scoped_lock lock{mutex};
            source = exchange;
        }
        std::optional<webfront::graphics::UiFrame> interface;
        if (source)
            if (auto latest = source->acquire(); latest && latest->validity() != webfront::graphics::UiValidity::stale)
                interface.emplace(std::move(*latest));
        if (interface)
            composedImage = interface->id().number;
        const auto* texture = interface ? static_cast<const detail::InterfaceTexture*>(interface->page()) : nullptr;

        const auto* popup = interface ? static_cast<const detail::InterfaceTexture*>(interface->popup()) : nullptr;
        const auto  place = popup ? interface->popupRect() : webfront::graphics::UiRect{};

        describe(descriptorSets[0], texture);
        describe(descriptorSets[1], popup);

        commands.begin();
        const SceneConstants constants{
            { scene.ball.x,  scene.ball.y,                            scene.ball.z, scene.spinCos},
            {scene.light.x, scene.light.y,                           scene.light.z, scene.spinSin},
            {        width,        height, static_cast<std::uint32_t>(scene.glass),             0}
        };
        vkCmdBindPipeline(commands.buffer, VK_PIPELINE_BIND_POINT_COMPUTE, scenePipeline);
        vkCmdBindDescriptorSets(commands.buffer, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &descriptorSets[0], 0, nullptr);
        vkCmdPushConstants(commands.buffer, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
        vkCmdDispatch(commands.buffer, (width + 7) / 8, (height + 7) / 8, 1);
        const bool         keep = capturing && texture;
        const VkBufferCopy whole{0, 0, bytes};
        memory(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
               VK_ACCESS_SHADER_WRITE_BIT,
               VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT);
        if (texture) {
            if (keep) {
                vkCmdCopyBuffer(commands.buffer, pixels.handle, sceneCopy.handle, 1, &whole);
                memory(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, VK_ACCESS_SHADER_WRITE_BIT);
            }
            vkCmdBindPipeline(commands.buffer, VK_PIPELINE_BIND_POINT_COMPUTE, composePipeline);
            blend(descriptorSets[0], width, height, 0, 0);
            if (popup) {  // above the page, at its place
                memory(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                       VK_ACCESS_SHADER_WRITE_BIT,
                       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
                blend(descriptorSets[1], width, height, place.x, place.y);
            }
            memory(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            if (keep)
                vkCmdCopyBuffer(commands.buffer, pixels.handle, composedCopy.handle, 1, &whole);
        }
        if (keep)
            memory(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        detail::barrier(commands.buffer,
                        images[at],
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        0,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,  // the stage the acquisition is waited at
                        VK_PIPELINE_STAGE_TRANSFER_BIT);
        // A window just enlarged has a swapchain larger than this frame for a moment: nothing undefined is shown around it.
        if (extent.width > width || extent.height > height) {
            const VkClearColorValue       black{};
            const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(commands.buffer, images[at], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
            memory(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        }
        VkBufferImageCopy region{
            .bufferRowLength  = width,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent      = {std::min(width, extent.width), std::min(height, extent.height), 1}
        };
        vkCmdCopyBufferToImage(commands.buffer, pixels.handle, images[at], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        detail::barrier(commands.buffer,
                        images[at],
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        0,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        if (!commands.run(*device, acquired, rendered[at]))
            return fail("the device refused the frame");
        drawn = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (keep) {
            const std::scoped_lock lock{mutex};
            last.width     = width;
            last.height    = height;
            last.interface = interface->size();
            last.popup     = place;
            last.composed.assign(static_cast<const std::uint32_t*>(composedCopy.mapped),
                                 static_cast<const std::uint32_t*>(composedCopy.mapped) + std::size_t{width} * height);
            last.scene.assign(static_cast<const std::uint32_t*>(sceneCopy.mapped),
                              static_cast<const std::uint32_t*>(sceneCopy.mapped) + std::size_t{width} * height);
        }
        interface.reset();  // the GPU is done with the texture
        VkPresentInfoKHR present{.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                 .waitSemaphoreCount = 1,
                                 .pWaitSemaphores    = &rendered[at],
                                 .swapchainCount     = 1,
                                 .pSwapchains        = &swapchain,
                                 .pImageIndices      = &at};
        VkResult         shown{};
        {
            const std::scoped_lock lock{device->submission};
            shown = device->heard(vkQueuePresentKHR(device->queue, &present));
        }
        if (shown == VK_ERROR_OUT_OF_DATE_KHR || shown == VK_SUBOPTIMAL_KHR)
            stale = true;
        if (shown == VK_SUCCESS || shown == VK_SUBOPTIMAL_KHR) {
            ++frames;
            if (texture)
                ++withInterface;
        }
    }

    /// The frame's buffer and, when there is one, the texture a dispatch composes over it.
    void describe(VkDescriptorSet set, const detail::InterfaceTexture* texture) {
        const VkDescriptorBufferInfo        buffer{pixels.handle, 0, VK_WHOLE_SIZE};
        const VkDescriptorImageInfo         sampled{sampler, texture ? texture->sampled() : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0] = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstSet          = set,
                     .dstBinding      = 0,
                     .descriptorCount = 1,
                     .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                     .pBufferInfo     = &buffer};
        writes[1] = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstSet          = set,
                     .dstBinding      = 1,
                     .descriptorCount = 1,
                     .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo      = &sampled};
        vkUpdateDescriptorSets(device->handle, texture ? 2U : 1U, writes.data(), 0, nullptr);
    }
    /// Composes the texture of `set` over the frame's buffer, its top left at (x, y).
    void blend(VkDescriptorSet set, std::uint32_t width, std::uint32_t height, std::int32_t x, std::int32_t y) {
        const std::int32_t target[4]{static_cast<std::int32_t>(width), static_cast<std::int32_t>(height), x, y};
        vkCmdBindDescriptorSets(commands.buffer, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(commands.buffer, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(target), target);
        vkCmdDispatch(commands.buffer, (width + 7) / 8, (height + 7) / 8, 1);
    }
    void memory(VkPipelineStageFlags after, VkPipelineStageFlags before, VkAccessFlags wrote, VkAccessFlags reads) {
        VkMemoryBarrier change{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = wrote, .dstAccessMask = reads};
        vkCmdPipelineBarrier(commands.buffer, after, before, 0, 1, &change, 0, nullptr, 0, nullptr);
    }

    std::shared_ptr<VulkanInterfaceDevice>               device;
    VkDescriptorSetLayout                                setLayout{VK_NULL_HANDLE};
    VkPipelineLayout                                     layout{VK_NULL_HANDLE};
    VkPipeline                                           scenePipeline{VK_NULL_HANDLE};
    VkPipeline                                           composePipeline{VK_NULL_HANDLE};
    VkDescriptorPool                                     descriptors{VK_NULL_HANDLE};
    std::array<VkDescriptorSet, 2>                       descriptorSets{};
    VkSampler                                            sampler{VK_NULL_HANDLE};
    VkSemaphore                                          acquired{VK_NULL_HANDLE};
    detail::Commands                                     commands{};
    detail::Buffer                                       pixels{}, sceneCopy{}, composedCopy{};
    VkSwapchainKHR                                       swapchain{VK_NULL_HANDLE};
    std::vector<VkImage>                                 images;
    std::vector<VkSemaphore>                             rendered;  ///< One per image: a presentation may still wait on it.
    VkExtent2D                                           extent{};
    bool                                                 stale{false};
    std::atomic<bool>                                    interrupted{false};
    std::atomic<bool>                                    capturing{false};
    std::atomic<std::uint64_t>                           frames{0}, withInterface{0}, composedImage{0};
    std::atomic<std::int64_t>                            drawn{0};
    mutable std::mutex                                   mutex;
    std::optional<webfront::graphics::UiTextureExchange> exchange;
    ComposedCapture                                      last;
    std::string                                          problem;
};

}  // namespace nativerender
