// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — test tools
// Role: Describes the D3D11 texture of a CEF paint, imports it into Vulkan on the same adapter, copies it and waits for the copy.
// Thread: ui-loop | Alloc: unrestricted
// LLM: probe only (docs/CEF_OFFSCREEN.md): it waits on the GPU inside the callback, which an engine must not do

#pragma once

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef VK_USE_PLATFORM_WIN32_KHR
    #define VK_USE_PLATFORM_WIN32_KHR
#endif

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <vulkan/vulkan.h>
#include <windows.h>
#include <wrl/client.h>

namespace probe {

/// What Direct3D says of the shared texture, and the adapter that opened it.
struct SharedTexture {
    std::uint32_t width       = 0;
    std::uint32_t height      = 0;
    DXGI_FORMAT   format      = DXGI_FORMAT_UNKNOWN;
    UINT          misc        = 0;
    UINT          bind        = 0;
    bool          keyedMutex  = false;
    LUID          adapter     = {};
    std::string   adapterName = {};
};

class D3D11Import {
public:
    D3D11Import()                              = default;
    D3D11Import(const D3D11Import&)            = delete;
    D3D11Import& operator=(const D3D11Import&) = delete;
    ~D3D11Import() {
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

    /// Opens the handle with Direct3D, on whichever adapter takes it: a shared texture belongs to one.
    [[nodiscard]] std::expected<SharedTexture, std::string> describe(HANDLE shared) {
        if (opener)
            return described(shared);
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            return std::unexpected(std::string("no DXGI factory"));
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        std::string                           refusals;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 text{};
            adapter->GetDesc1(&text);
            Microsoft::WRL::ComPtr<ID3D11Device> candidate;
            if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &candidate, nullptr, nullptr))
                || FAILED(candidate.As(&opener)))
                continue;
            adapterLuid = text.AdapterLuid;
            adapterName = narrow(text.Description);
            if (auto result = described(shared))
                return result;
            else
                refusals += (refusals.empty() ? "" : "; ") + adapterName + ": " + result.error();
            opener.Reset();
        }
        return std::unexpected("no adapter opens the shared texture (" + refusals + ")");
    }

    /// Imports the texture, copies it to a host buffer and waits; the bytes live until the next copy.
    [[nodiscard]] std::expected<std::span<const std::uint8_t>, std::string> copy(HANDLE shared, const SharedTexture& texture) {
        if (!attempted)
            failure = open(texture.adapter);
        if (!failure.empty())
            return std::unexpected(failure);
        const auto format = texture.format == DXGI_FORMAT_R8G8B8A8_UNORM   ? VK_FORMAT_R8G8B8A8_UNORM
                            : texture.format == DXGI_FORMAT_B8G8R8A8_UNORM ? VK_FORMAT_B8G8R8A8_UNORM
                                                                           : VK_FORMAT_UNDEFINED;
        if (format == VK_FORMAT_UNDEFINED)
            return std::unexpected("DXGI format " + std::to_string(texture.format));
        if (texture.keyedMutex)
            return std::unexpected(std::string("the texture has a keyed mutex, whose key CEF does not document"));
        if (const auto text = importable(format); !text.empty())
            return std::unexpected(text);
        if (const auto text = staged(static_cast<VkDeviceSize>(texture.width) * texture.height * 4); !text.empty())
            return std::unexpected(text);

        VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external.handleTypes = handleType;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
        info.imageType     = VK_IMAGE_TYPE_2D;
        info.format        = format;
        info.extent        = {texture.width, texture.height, 1};
        info.mipLevels     = 1;
        info.arrayLayers   = 1;
        info.samples       = VK_SAMPLE_COUNT_1_BIT;
        info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        info.usage         = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image      = VK_NULL_HANDLE;
        if (const auto result = vkCreateImage(handle, &info, nullptr, &image); result != VK_SUCCESS)
            return std::unexpected("vkCreateImage for a D3D11 texture failed (" + std::to_string(result) + ")");
        VkDeviceMemory memory = VK_NULL_HANDLE;
        auto           result = copyFrom(shared, image, memory, texture);
        vkDestroyImage(handle, image, nullptr);
        vkFreeMemory(handle, memory, nullptr);
        return result;
    }

private:
    static constexpr auto handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;

    static std::string narrow(const wchar_t* text) {
        std::string result;
        for (; *text; ++text)
            result += *text < 128 ? static_cast<char>(*text) : '?';
        return result;
    }

    static std::string code(HRESULT value) {
        char text[11];
        std::snprintf(text, sizeof text, "0x%08lx", static_cast<unsigned long>(value));
        return text;
    }

    [[nodiscard]] std::expected<SharedTexture, std::string> described(HANDLE shared) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (const auto result = opener->OpenSharedResource1(shared, IID_PPV_ARGS(&texture)); FAILED(result))
            return std::unexpected("OpenSharedResource1 " + code(result));
        D3D11_TEXTURE2D_DESC text{};
        texture->GetDesc(&text);
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> mutex;
        return SharedTexture{.width       = text.Width,
                             .height      = text.Height,
                             .format      = text.Format,
                             .misc        = text.MiscFlags,
                             .bind        = text.BindFlags,
                             .keyedMutex  = SUCCEEDED(texture.As(&mutex)),
                             .adapter     = adapterLuid,
                             .adapterName = adapterName};
    }

    [[nodiscard]] std::string importable(VkFormat format) const {
        VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external.handleType = handleType;
        VkPhysicalDeviceImageFormatInfo2 asked{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &external};
        asked.format = format;
        asked.type   = VK_IMAGE_TYPE_2D;
        asked.tiling = VK_IMAGE_TILING_OPTIMAL;
        asked.usage  = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VkExternalImageFormatProperties answer{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2        properties{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &answer};
        if (const auto result = vkGetPhysicalDeviceImageFormatProperties2(physical, &asked, &properties); result != VK_SUCCESS)
            return "the driver takes no D3D11 texture of this format (" + std::to_string(result) + ")";
        if (!(answer.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT))
            return "the driver does not import a D3D11 texture of this format";
        return {};
    }

    [[nodiscard]] std::expected<std::span<const std::uint8_t>, std::string>
    copyFrom(HANDLE shared, VkImage image, VkDeviceMemory& memory, const SharedTexture& texture) {
        VkMemoryWin32HandlePropertiesKHR properties{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        if (const auto result = handleProperties(handle, handleType, shared, &properties); result != VK_SUCCESS)
            return std::unexpected("vkGetMemoryWin32HandlePropertiesKHR failed (" + std::to_string(result) + ")");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(handle, image, &requirements);
        const auto type = memoryType(requirements.memoryTypeBits & properties.memoryTypeBits, 0);
        if (type == UINT32_MAX)
            return std::unexpected(std::string("no memory type takes this D3D11 texture"));
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = image;
        VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated};
        import.handleType = handleType;
        import.handle     = shared;  // an NT handle stays CEF's: Vulkan takes its own reference
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import};
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = type;
        if (const auto result = vkAllocateMemory(handle, &allocation, nullptr, &memory); result != VK_SUCCESS)
            return std::unexpected("importing the D3D11 texture failed (" + std::to_string(result) + ")");
        if (vkBindImageMemory(handle, image, memory, 0) != VK_SUCCESS)
            return std::unexpected(std::string("binding the imported memory failed"));

        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkResetCommandBuffer(commands, 0);
        vkBeginCommandBuffer(commands, &begin);
        // Acquired from Direct3D (Chromium's GPU process) in GENERAL, which keeps the content.
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = family;
        barrier.image               = image;
        barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent      = {texture.width, texture.height, 1};
        vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);
        // Handed back as it came, for Chromium's next use of the resource.
        VkImageMemoryBarrier back = barrier;
        back.srcAccessMask        = VK_ACCESS_TRANSFER_READ_BIT;
        back.dstAccessMask        = 0;
        back.oldLayout            = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back.newLayout            = VK_IMAGE_LAYOUT_GENERAL;
        back.srcQueueFamilyIndex  = family;
        back.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_EXTERNAL;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &back);
        vkEndCommandBuffer(commands);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers    = &commands;
        vkResetFences(handle, 1, &fence);
        if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
            return std::unexpected(std::string("the copy cannot be submitted"));
        // No time limit: the image and its memory are destroyed on return, so the GPU must be done with them.
        if (vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
            return std::unexpected(std::string("the device was lost during the copy"));
        return std::span(static_cast<const std::uint8_t*>(mapped), static_cast<std::size_t>(texture.width) * texture.height * 4);
    }

    /// The Vulkan device of the adapter that owns the texture: another one cannot read its memory.
    [[nodiscard]] std::string open(const LUID& adapter) {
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
        for (const auto candidate : devices) {
            VkPhysicalDeviceIDProperties identity{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2  text{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &identity};
            vkGetPhysicalDeviceProperties2(candidate, &text);
            if (!identity.deviceLUIDValid || std::memcmp(identity.deviceLUID, &adapter, sizeof adapter) != 0)
                continue;
            physical = candidate;
            name     = std::string(text.properties.deviceName) + ", Vulkan driver 0x" + hexadecimal(text.properties.driverVersion);
            break;
        }
        if (!physical)
            return "no Vulkan device has the LUID of the texture's adapter";
        std::uint32_t available = 0;
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &available, nullptr);
        std::vector<VkExtensionProperties> listed(available);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &available, listed.data());
        const char* extension = VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;
        if (std::ranges::none_of(listed, [&](const auto& item) {
                return std::strcmp(item.extensionName, extension) == 0;
            }))
            return "the device has no VK_KHR_external_memory_win32";
        std::uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
        std::vector<VkQueueFamilyProperties> properties(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, properties.data());
        for (family = 0; family < families && !(properties[family].queueFlags & VK_QUEUE_GRAPHICS_BIT); ++family) { }
        if (family == families)
            return "no graphics queue";
        const float             priority = 1.0F;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount       = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount    = 1;
        deviceInfo.pQueueCreateInfos       = &queueInfo;
        deviceInfo.enabledExtensionCount   = 1;
        deviceInfo.ppEnabledExtensionNames = &extension;
        if (vkCreateDevice(physical, &deviceInfo, nullptr, &handle) != VK_SUCCESS)
            return "vkCreateDevice failed";
        handleProperties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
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
        if (!handleProperties || vkAllocateCommandBuffers(handle, &buffers, &commands) != VK_SUCCESS
            || vkCreateFence(handle, &fenceInfo, nullptr, &fence) != VK_SUCCESS)
            return "the Vulkan device cannot record the copy";
        return {};
    }

    static std::string hexadecimal(std::uint32_t value) {
        char text[9];
        std::snprintf(text, sizeof text, "%x", value);
        return text;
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
        allocation.allocationSize = requirements.size;
        // Cached memory first: the pixels are all read back, and reading write-combined memory would be most of the measure.
        constexpr VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        allocation.memoryTypeIndex              = memoryType(requirements.memoryTypeBits, visible | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (allocation.memoryTypeIndex == UINT32_MAX)
            allocation.memoryTypeIndex = memoryType(requirements.memoryTypeBits, visible);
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

    Microsoft::WRL::ComPtr<ID3D11Device1>   opener;
    LUID                                    adapterLuid{};
    std::string                             adapterName;
    bool                                    attempted = false;
    std::string                             failure;
    std::string                             name;
    VkInstance                              instance         = VK_NULL_HANDLE;
    VkPhysicalDevice                        physical         = VK_NULL_HANDLE;
    VkDevice                                handle           = VK_NULL_HANDLE;
    VkQueue                                 queue            = VK_NULL_HANDLE;
    std::uint32_t                           family           = 0;
    VkCommandPool                           pool             = VK_NULL_HANDLE;
    VkCommandBuffer                         commands         = VK_NULL_HANDLE;
    VkFence                                 fence            = VK_NULL_HANDLE;
    VkBuffer                                staging          = VK_NULL_HANDLE;
    VkDeviceMemory                          stagingMemory    = VK_NULL_HANDLE;
    VkDeviceSize                            stagingSize      = 0;
    void*                                   mapped           = nullptr;
    PFN_vkGetMemoryWin32HandlePropertiesKHR handleProperties = nullptr;
};

}  // namespace probe
