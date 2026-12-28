// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — examples
// Role: The textures a Vulkan engine gives an interface on Windows: a D3D11 texture lent by the browser, or pixels in memory, copied to an image of its own.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a UiTextureFactory; the lent texture is read on its own adapter only, and until copy() returned; CEF hands over no synchronization
// (docs/CEF_OFFSCREEN.md)

#pragma once

#include <webfront/components/graphics/UiTexture.hpp>
#include <webfront/system/WindowsCompat.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_win32.h>
#include <wrl/client.h>

namespace nativerender {

/// The Vulkan device of the engine, and Direct3D on the same adapter, which says what a lent texture is. Textures keep both alive.
class VulkanD3D11Device {
public:
    static constexpr auto handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;

    VkInstance                              instance{VK_NULL_HANDLE};
    VkPhysicalDevice                        physical{VK_NULL_HANDLE};
    VkDevice                                handle{VK_NULL_HANDLE};
    VkQueue                                 queue{VK_NULL_HANDLE};
    std::uint32_t                           family{0};
    std::mutex                              submission;      ///< A queue is used by one thread at a time.
    std::atomic<bool>                       lost{false};     ///< The device answered VK_ERROR_DEVICE_LOST: nothing more is given to it.
    std::atomic<bool>                       losing{false};   ///< A check asks for that answer at the next submission.
    VkSurfaceKHR                            surface{VK_NULL_HANDLE};
    bool                                    imports{false};  ///< Whether the driver takes a BGRA texture of Direct3D.
    std::string                             name;
    PFN_vkGetMemoryWin32HandlePropertiesKHR handleProperties{nullptr};
    Microsoft::WRL::ComPtr<ID3D11Device1>   opener;

    VulkanD3D11Device()                                    = default;
    VulkanD3D11Device(const VulkanD3D11Device&)            = delete;
    VulkanD3D11Device& operator=(const VulkanD3D11Device&) = delete;
    ~VulkanD3D11Device() {
        if (handle)
            vkDestroyDevice(handle, nullptr);
        if (surface)
            vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance)
            vkDestroyInstance(instance, nullptr);
    }

    /// Opens a device, a discrete GPU first, that presents into `window` when there is one. Empty when done, else why not. One that does
    /// not import the textures of Direct3D is taken too: it draws, reads pixels in memory, and refuses a lent texture with that reason.
    /// `elsewhere` opens Direct3D on the software adapter instead: what an engine sees when the browser paints on another GPU.
    [[nodiscard]] std::string open(bool elsewhere = false, HWND window = nullptr) {
        VkApplicationInfo application{};
        application.sType      = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        application.apiVersion = VK_API_VERSION_1_2;
        static constexpr std::array presenting{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        VkInstanceCreateInfo        info{};
        info.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo        = &application;
        info.enabledExtensionCount   = window ? static_cast<std::uint32_t>(presenting.size()) : 0;
        info.ppEnabledExtensionNames = presenting.data();
        if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS)
            return window ? "no Vulkan 1.2 instance that presents into windows" : "no Vulkan 1.2 instance";
        if (window) {
            VkWin32SurfaceCreateInfoKHR target{};
            target.sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
            target.hinstance = GetModuleHandleW(nullptr);
            target.hwnd      = window;
            if (vkCreateWin32SurfaceKHR(instance, &target, nullptr, &surface) != VK_SUCCESS)
                return "no Vulkan surface for the window";
        }
        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        LUID adapter{};
        for (const auto candidate : devices) {
            VkPhysicalDeviceIDProperties identity{};
            identity.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
            VkPhysicalDeviceProperties2 described{};
            described.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            described.pNext = &identity;
            vkGetPhysicalDeviceProperties2(candidate, &described);
            const bool discrete = described.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            const auto found    = queueFamily(candidate);
            if (!found || (physical && !discrete) || (window && !offers(candidate, VK_KHR_SWAPCHAIN_EXTENSION_NAME)))
                continue;
            physical = candidate;
            family   = *found;
            name     = described.properties.deviceName;
            imports  = identity.deviceLUIDValid && importsTextures(candidate);
            std::memcpy(&adapter, identity.deviceLUID, sizeof adapter);
            if (discrete)
                break;
        }
        if (!physical)
            return window ? "no Vulkan device presents into the window" : "no Vulkan device draws";
        std::vector<const char*> extensions;
        if (window)
            extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (imports)
            extensions.push_back(importing);
        const float             priority = 1.0F;
        VkDeviceQueueCreateInfo queues{};
        queues.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queues.queueFamilyIndex = family;
        queues.queueCount       = 1;
        queues.pQueuePriorities = &priority;
        VkDeviceCreateInfo device{};
        device.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        device.queueCreateInfoCount    = 1;
        device.pQueueCreateInfos       = &queues;
        device.enabledExtensionCount   = static_cast<std::uint32_t>(extensions.size());
        device.ppEnabledExtensionNames = extensions.data();
        if (vkCreateDevice(physical, &device, nullptr, &handle) != VK_SUCCESS)
            return "vkCreateDevice failed on " + name;
        vkGetDeviceQueue(handle, family, 0, &queue);
        if (!imports)
            return {};
        handleProperties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            reinterpret_cast<void*>(vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR")));
        if (!handleProperties)
            return name + " cannot describe a shared handle";

        Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
        Microsoft::WRL::ComPtr<IDXGIAdapter>  same;
        Microsoft::WRL::ComPtr<ID3D11Device>  direct3d;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))
            || FAILED(elsewhere ? factory->EnumWarpAdapter(IID_PPV_ARGS(&same)) : factory->EnumAdapterByLuid(adapter, IID_PPV_ARGS(&same)))
            || FAILED(D3D11CreateDevice(same.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &direct3d, nullptr, nullptr))
            || FAILED(direct3d.As(&opener)))
            return "Direct3D 11.1 does not open the adapter of " + name;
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

private:
    static constexpr const char* importing = VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;

    [[nodiscard]] static bool offers(VkPhysicalDevice candidate, const char* extension) {
        std::uint32_t available = 0;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, nullptr);
        std::vector<VkExtensionProperties> listed(available);
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, listed.data());
        return std::ranges::any_of(listed, [&](const auto& item) {
            return std::strcmp(item.extensionName, extension) == 0;
        });
    }
    /// A queue that draws, computes and presents into the window, when there is one.
    [[nodiscard]] std::optional<std::uint32_t> queueFamily(VkPhysicalDevice candidate) const {
        std::uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
        std::vector<VkQueueFamilyProperties> properties(families);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, properties.data());
        for (std::uint32_t i = 0; i < families; ++i) {
            VkBool32 presents = VK_TRUE;
            if (surface && vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &presents) != VK_SUCCESS)
                continue;
            if (presents && (properties[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (properties[i].queueFlags & VK_QUEUE_COMPUTE_BIT))
                return i;
        }
        return std::nullopt;
    }
    /// Whether the driver takes a BGRA texture of Direct3D as the source of a copy.
    [[nodiscard]] static bool importsTextures(VkPhysicalDevice candidate) {
        if (!offers(candidate, importing))
            return false;
        VkPhysicalDeviceExternalImageFormatInfo external{};
        external.sType      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
        external.handleType = handleType;
        VkPhysicalDeviceImageFormatInfo2 asked{};
        asked.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
        asked.pNext  = &external;
        asked.format = VK_FORMAT_B8G8R8A8_UNORM;
        asked.type   = VK_IMAGE_TYPE_2D;
        asked.tiling = VK_IMAGE_TILING_OPTIMAL;
        asked.usage  = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VkExternalImageFormatProperties answer{};
        answer.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
        VkImageFormatProperties2 properties{};
        properties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
        properties.pNext = &answer;
        return vkGetPhysicalDeviceImageFormatProperties2(candidate, &asked, &properties) == VK_SUCCESS
               && (answer.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT);
    }
};

/// A BGRA image of the size of the view, premultiplied and sRGB-encoded as the page was painted, ready to be sampled between two copies.
class VulkanD3D11Texture final : public webfront::graphics::UiTexture {
    using UiSize = webfront::graphics::UiSize;

    std::shared_ptr<VulkanD3D11Device> device;
    UiSize                             size;
    VkImage                            image{VK_NULL_HANDLE};
    VkDeviceMemory                     memory{VK_NULL_HANDLE};
    VkImageView                        view{VK_NULL_HANDLE};
    VkBuffer                           staging{VK_NULL_HANDLE};  ///< For pixels in memory and the read-back; made when first needed.
    VkDeviceMemory                     stagingMemory{VK_NULL_HANDLE};
    void*                              mapped{nullptr};
    VkCommandPool                      pool{VK_NULL_HANDLE};
    VkCommandBuffer                    commands{VK_NULL_HANDLE};
    VkFence                            fence{VK_NULL_HANDLE};

    [[nodiscard]] std::size_t stride() const noexcept {
        return std::size_t{size.width} * 4;
    }
    [[nodiscard]] VkImageCreateInfo described(VkImageUsageFlags usage) const {
        VkImageCreateInfo info{};
        info.sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType   = VK_IMAGE_TYPE_2D;
        info.format      = VK_FORMAT_B8G8R8A8_UNORM;
        info.extent      = {size.width, size.height, 1};
        info.mipLevels   = 1;
        info.arrayLayers = 1;
        info.samples     = VK_SAMPLE_COUNT_1_BIT;
        info.usage       = usage;
        return info;
    }
    [[nodiscard]] bool stage() {
        if (mapped)
            return true;
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size  = stride() * size.height;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (!staging && vkCreateBuffer(device->handle, &info, nullptr, &staging) != VK_SUCCESS)
            return false;
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device->handle, staging, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = device->memoryType(requirements.memoryTypeBits,
                                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        // What a failure leaves behind is freed by the destructor: a texture that cannot be staged is not used again.
        return allocation.memoryTypeIndex != UINT32_MAX && !stagingMemory
               && vkAllocateMemory(device->handle, &allocation, nullptr, &stagingMemory) == VK_SUCCESS
               && vkBindBufferMemory(device->handle, staging, stagingMemory, 0) == VK_SUCCESS
               && vkMapMemory(device->handle, stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS;
    }

    void barrier(VkImage       of,
                 VkImageLayout from,
                 VkImageLayout to,
                 VkAccessFlags wrote,
                 VkAccessFlags reads,
                 std::uint32_t fromFamily = VK_QUEUE_FAMILY_IGNORED,
                 std::uint32_t toFamily   = VK_QUEUE_FAMILY_IGNORED) {
        VkImageMemoryBarrier change{};
        change.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        change.srcAccessMask       = wrote;
        change.dstAccessMask       = reads;
        change.oldLayout           = from;
        change.newLayout           = to;
        change.srcQueueFamilyIndex = fromFamily;
        change.dstQueueFamilyIndex = toFamily;
        change.image               = of;
        change.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &change);
    }
    /// Records with `record`, submits and waits: nothing lent is read any more and the texture is complete. No time limit, so
    /// nothing is freed under the GPU; a lost device ends the wait with an error.
    template <typename Record>
    [[nodiscard]] std::expected<void, std::string> run(Record record) {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkResetCommandBuffer(commands, 0);
        vkBeginCommandBuffer(commands, &begin);
        record();
        vkEndCommandBuffer(commands);
        VkSubmitInfo work{};
        work.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        work.commandBufferCount = 1;
        work.pCommandBuffers    = &commands;
        vkResetFences(device->handle, 1, &fence);
        if (device->submit(work, fence) != VK_SUCCESS || device->heard(vkWaitForFences(device->handle, 1, &fence, VK_TRUE, UINT64_MAX)) != VK_SUCCESS)
            return std::unexpected(device->name + " refused the copy of the interface");
        return {};
    }
    void toCopy() {
        barrier(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    }
    void toSample() {
        barrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
    [[nodiscard]] VkBufferImageCopy whole() const {
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent      = {size.width, size.height, 1};
        return region;
    }

    [[nodiscard]] std::expected<void, std::string> upload(const webfront::graphics::CpuImage& pixels) {
        if (!stage())
            return std::unexpected("no host memory for the upload");
        for (std::size_t row = 0; row < size.height; ++row)
            std::memcpy(static_cast<std::uint8_t*>(mapped) + row * stride(), pixels.pixels + row * pixels.stride, stride());
        return run([&] {
            const auto region = whole();
            toCopy();
            vkCmdCopyBufferToImage(commands, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            toSample();
        });
    }

    /// Imports the lent texture, copies it and drops every reference to it before returning.
    [[nodiscard]] std::expected<void, std::string> import(const webfront::graphics::UiSharedImage& lent) {
        if (!device->imports)
            return std::unexpected(device->name + " does not import the textures of Direct3D");
        if (!lent.handle)
            return std::unexpected("an image with no D3D11 handle");
        if (lent.format != webfront::graphics::UiPixelFormat::bgra8)
            return std::unexpected("the D3D11 texture is not in the BGRA order of the engine's texture");
        {
            // Direct3D says what the handle is: Vulkan would take a wrong description of it without a word.
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if (FAILED(device->opener->OpenSharedResource1(lent.handle, IID_PPV_ARGS(&texture))))
                return std::unexpected("the D3D11 texture does not open on the adapter of the engine (" + device->name
                                       + "): the browser paints on another GPU");
            D3D11_TEXTURE2D_DESC text{};
            texture->GetDesc(&text);
            if (text.Width != size.width || text.Height != size.height || text.Format != DXGI_FORMAT_B8G8R8A8_UNORM || text.MipLevels != 1
                || text.ArraySize != 1 || text.SampleDesc.Count != 1)
                return std::unexpected("the D3D11 texture is not the BGRA image it was announced as");
            if (text.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
                return std::unexpected("the D3D11 texture has a keyed mutex, whose key the browser does not give");
        }
        struct Borrowed {
            VkDevice       device;
            VkImage        image{VK_NULL_HANDLE};
            VkDeviceMemory memory{VK_NULL_HANDLE};
            explicit Borrowed(VkDevice from) : device(from) { }
            Borrowed(const Borrowed&)            = delete;
            Borrowed& operator=(const Borrowed&) = delete;
            ~Borrowed() {
                vkDestroyImage(device, image, nullptr);
                vkFreeMemory(device, memory, nullptr);
            }
        } borrowed{device->handle};
        VkExternalMemoryImageCreateInfo external{};
        external.sType       = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
        external.handleTypes = VulkanD3D11Device::handleType;
        auto info            = described(VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        info.pNext           = &external;
        if (vkCreateImage(device->handle, &info, nullptr, &borrowed.image) != VK_SUCCESS)
            return std::unexpected("the image of the D3D11 texture cannot be created");
        VkMemoryWin32HandlePropertiesKHR properties{};
        properties.sType = VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR;
        if (device->handleProperties(device->handle, VulkanD3D11Device::handleType, lent.handle, &properties) != VK_SUCCESS)
            return std::unexpected("the D3D11 texture cannot be described to Vulkan");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device->handle, borrowed.image, &requirements);
        VkMemoryDedicatedAllocateInfo dedicated{};
        dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
        dedicated.image = borrowed.image;
        VkImportMemoryWin32HandleInfoKHR import{};
        import.sType      = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR;
        import.pNext      = &dedicated;
        import.handleType = VulkanD3D11Device::handleType;
        import.handle     = lent.handle;  // the handle stays the browser's: the import takes a reference of its own
        VkMemoryAllocateInfo allocation{};
        allocation.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.pNext           = &import;
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = device->memoryType(requirements.memoryTypeBits & properties.memoryTypeBits, 0);
        if (allocation.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device->handle, &allocation, nullptr, &borrowed.memory) != VK_SUCCESS
            || vkBindImageMemory(device->handle, borrowed.image, borrowed.memory, 0) != VK_SUCCESS)
            return std::unexpected(device->name + " does not import the D3D11 texture");
        return run([&] {
            // Taken from Direct3D (the browser's GPU process) in GENERAL, which keeps the content, and handed back as it came.
            barrier(borrowed.image,
                    VK_IMAGE_LAYOUT_GENERAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    0,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    VK_QUEUE_FAMILY_EXTERNAL,
                    device->family);
            toCopy();
            VkImageCopy region{};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.extent         = {size.width, size.height, 1};
            vkCmdCopyImage(commands, borrowed.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            toSample();
            barrier(borrowed.image,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_GENERAL,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    0,
                    device->family,
                    VK_QUEUE_FAMILY_EXTERNAL);
        });
    }

public:
    VulkanD3D11Texture(std::shared_ptr<VulkanD3D11Device> shared, UiSize wanted) : device(std::move(shared)), size(wanted) { }
    VulkanD3D11Texture(const VulkanD3D11Texture&)            = delete;
    VulkanD3D11Texture& operator=(const VulkanD3D11Texture&) = delete;
    VulkanD3D11Texture(VulkanD3D11Texture&&)                 = delete;
    VulkanD3D11Texture& operator=(VulkanD3D11Texture&&)      = delete;
    ~VulkanD3D11Texture() override {
        vkDestroyFence(device->handle, fence, nullptr);
        vkDestroyCommandPool(device->handle, pool, nullptr);
        vkDestroyBuffer(device->handle, staging, nullptr);
        vkFreeMemory(device->handle, stagingMemory, nullptr);  // unmaps it too
        vkDestroyImageView(device->handle, view, nullptr);
        vkDestroyImage(device->handle, image, nullptr);
        vkFreeMemory(device->handle, memory, nullptr);
    }

    [[nodiscard]] bool make() {
        const auto info = described(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        if (vkCreateImage(device->handle, &info, nullptr, &image) != VK_SUCCESS)
            return false;
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device->handle, image, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = device->memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkCommandPoolCreateInfo pools{};
        pools.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pools.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pools.queueFamilyIndex = device->family;
        VkFenceCreateInfo done{};
        done.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (allocation.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device->handle, &allocation, nullptr, &memory) != VK_SUCCESS
            || vkBindImageMemory(device->handle, image, memory, 0) != VK_SUCCESS || vkCreateCommandPool(device->handle, &pools, nullptr, &pool) != VK_SUCCESS
            || vkCreateFence(device->handle, &done, nullptr, &fence) != VK_SUCCESS)
            return false;
        VkImageViewCreateInfo seen{};
        seen.sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        seen.image            = image;
        seen.viewType         = VK_IMAGE_VIEW_TYPE_2D;
        seen.format           = info.format;
        seen.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device->handle, &seen, nullptr, &view) != VK_SUCCESS)
            return false;
        VkCommandBufferAllocateInfo buffers{};
        buffers.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        buffers.commandPool        = pool;
        buffers.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        buffers.commandBufferCount = 1;
        return vkAllocateCommandBuffers(device->handle, &buffers, &commands) == VK_SUCCESS;
    }

    /// The image to sample, in `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL` once copy() succeeded; owned by this object.
    [[nodiscard]] VkImageView sampled() const noexcept {
        return view;
    }

    std::expected<void, std::string> copy(const webfront::graphics::UiSource& source) override {
        if (webfront::graphics::sizeOf(source) != size)
            return std::unexpected("not an image of this texture's size");
        if (const auto* pixels = std::get_if<webfront::graphics::CpuImage>(&source))
            return upload(*pixels);
        if (const auto* shared = std::get_if<webfront::graphics::UiSharedImage>(&source))
            return import(*shared);
        return std::unexpected("this engine reads a D3D11 texture or pixels in memory, not this image");
    }

    std::expected<webfront::graphics::UiPixels, std::string> read() override {
        if (!stage())
            return std::unexpected("no host memory to read the interface back");
        if (auto copied = run([&] {
                const auto region = whole();
                barrier(image,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_ACCESS_SHADER_READ_BIT,
                        VK_ACCESS_TRANSFER_READ_BIT);
                vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);
                barrier(image,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_TRANSFER_READ_BIT,
                        VK_ACCESS_SHADER_READ_BIT);
            });
            !copied)
            return std::unexpected(copied.error());
        const auto* from = static_cast<const std::uint8_t*>(mapped);
        return webfront::graphics::UiPixels{
            size,
            stride(),
            webfront::graphics::UiPixelFormat::bgra8,
            {from, from + stride() * size.height}
        };
    }
};

class VulkanD3D11TextureFactory final : public webfront::graphics::UiTextureFactory {
    std::shared_ptr<VulkanD3D11Device> device;
    std::string                        failure;

public:
    /// `elsewhere`: see VulkanD3D11Device::open().
    explicit VulkanD3D11TextureFactory(bool elsewhere = false) : device(std::make_shared<VulkanD3D11Device>()), failure(device->open(elsewhere)) { }
    /// Textures of the engine's own device, already open.
    explicit VulkanD3D11TextureFactory(std::shared_ptr<VulkanD3D11Device> shared) : device(std::move(shared)) { }

    std::expected<std::unique_ptr<webfront::graphics::UiTexture>, std::string> create(webfront::graphics::UiSize size) override {
        if (!failure.empty())
            return std::unexpected(failure);
        auto made = std::make_unique<VulkanD3D11Texture>(device, size);
        if (!made->make())
            return std::unexpected(device->name + " made no texture for the interface");
        return made;
    }
    [[nodiscard]] bool deviceLost() const noexcept override {
        return device->lost;
    }
};

}  // namespace nativerender
