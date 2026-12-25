// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — components/graphics
// Role: Shows the final image of a Vulkan engine in a borrowed surface by a copy on the GPU: a swapchain, or DMA-BUF images on Linux (ADR-034).
// Thread: worker-safe | Alloc: unrestricted
// LLM: needs the Vulkan headers and never its library: every function comes from the engine's vkGetInstanceProcAddr; the device and the queue stay the
// engine's, so no vkDeviceWaitIdle here, and the queue is only used under its lock

// The engine lends its device and draws where it wants. For each frame it borrows the surface and gives its final image:
//
//     auto presenter = graphics::VulkanPresenter::create({.getInstanceProcAddr = ..., .instance = ..., ...});
//     ...
//     if (auto lease = surface.borrow())
//         if (const auto shown = presenter->present(std::move(*lease), {.image = image, .width = w, .height = h, .layout = layout}, done); !shown)
//             // shown.error().transient: the window was resized, hidden or replaced meanwhile; draw the next frame
//
// `present()` submits a copy on the engine's queue, after what the engine submitted before it, and returns. `done` runs when the
// image is the engine's again. The surface goes back to the host by itself, also when the host asks for it between two frames.
//
// The bytes are copied, never converted: B, G, R, A or R, G, B, A of 8 bits, UNORM or SRGB (`Options::format`), as they must be
// shown, with an alpha of 1. The windows of Android take R, G, B, A, those of Windows B, G, R, A. Vulkan 1.2; nothing is chosen in place of the application:
// where the host shows images, they are imported, or copied by the CPU once `presentAs()` says that this is what the session was given.

#pragma once

#include "../../Platform.hpp"
#include "Capabilities.hpp"
#include "Host.hpp"
#include "ImageSink.hpp"
#include "NotPresented.hpp"
#include "Surface.hpp"

#if WEBFRONT_TARGET_WINDOWS || WEBFRONT_TARGET_ANDROID
    #define WEBFRONT_VK_SWAPCHAIN 1  // the surface is a window of the system, which takes the images of a swapchain
#else
    #define WEBFRONT_VK_SWAPCHAIN 0
#endif

#if WEBFRONT_TARGET_WINDOWS
    #include "../../frontend/Win32Dpi.hpp"

    #include <vulkan/vulkan_core.h>
    // After the types of the core and of windows.h:
    #include <vulkan/vulkan_win32.h>
#elif WEBFRONT_TARGET_ANDROID
    #include <android/native_window.h>
    #include <vulkan/vulkan_core.h>
    // After the types of the core:
    #include <vulkan/vulkan_android.h>
#elif WEBFRONT_TARGET_LINUX
    #include <unistd.h>
    #include <vulkan/vulkan_core.h>
#else
    #error "webfront/components/graphics/VulkanPresenter.hpp presents on Windows, Linux and Android"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::graphics {

/// @brief What the engine lends to a presenter. All of it outlives the presenter.
struct VulkanDevice {
    PFN_vkGetInstanceProcAddr getInstanceProcAddr{nullptr};
    VkInstance                instance{nullptr};
    VkPhysicalDevice          physicalDevice{nullptr};
    VkDevice                  device{nullptr};
    /// A queue of `queueFamily`, which draws or computes, and which the final images belong to.
    VkQueue       queue{nullptr};
    std::uint32_t queueFamily{0};
    /// The extensions the device was created with: those of `VulkanPresenter::deviceExtensions()` among them.
    std::vector<std::string> extensions{};
    /// Taken around each use of `queue`, from the thread that calls `present()`, which must not hold it then, and from the one of the
    /// presenter. Null when nothing but the presenter uses this queue.
    std::mutex* queueLock{nullptr};
};

/// @brief The final image of a frame, made with `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`: one sample, optimal tiling, its first level and layer.
struct VulkanImage {
    VkImage       image{nullptr};
    std::uint32_t width{0};
    std::uint32_t height{0};
    /// The layout it is in once the engine's commands ran, and in which it comes back.
    VkImageLayout layout{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    /// A binary semaphore to wait for, when the engine drew on another queue. Left as it is when the frame is refused.
    VkSemaphore ready{nullptr};
};

/// @brief A final image that a shader wrote in a buffer, made with `VK_BUFFER_USAGE_TRANSFER_SRC_BIT`: 4 bytes a pixel.
struct VulkanBuffer {
    VkBuffer      buffer{nullptr};
    VkDeviceSize  offset{0};
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::uint32_t rowLength{0};  ///< Pixels from one row to the next; 0: `width`.
    VkSemaphore   ready{nullptr};
};

namespace detail {

#define WEBFRONT_VK_INSTANCE_FUNCTIONS(X)                                                                                                                      \
    X(vkGetDeviceProcAddr)                                                                                                                                     \
    X(vkGetPhysicalDeviceMemoryProperties)                                                                                                                     \
    X(vkGetPhysicalDeviceQueueFamilyProperties)                                                                                                                \
    X(vkEnumerateDeviceExtensionProperties)

#define WEBFRONT_VK_DEVICE_FUNCTIONS(X)                                                                                                                        \
    X(vkQueueSubmit)                                                                                                                                           \
    X(vkQueueWaitIdle)                                                                                                                                         \
    X(vkCreateCommandPool)                                                                                                                                     \
    X(vkDestroyCommandPool)                                                                                                                                    \
    X(vkAllocateCommandBuffers)                                                                                                                                \
    X(vkResetCommandBuffer)                                                                                                                                    \
    X(vkBeginCommandBuffer)                                                                                                                                    \
    X(vkEndCommandBuffer)                                                                                                                                      \
    X(vkCmdPipelineBarrier)                                                                                                                                    \
    X(vkCmdCopyImage)                                                                                                                                          \
    X(vkCmdBlitImage)                                                                                                                                          \
    X(vkCmdCopyBuffer)                                                                                                                                         \
    X(vkCmdCopyBufferToImage)                                                                                                                                  \
    X(vkCmdCopyImageToBuffer)                                                                                                                                  \
    X(vkCmdClearColorImage)                                                                                                                                    \
    X(vkCreateFence)                                                                                                                                           \
    X(vkDestroyFence)                                                                                                                                          \
    X(vkWaitForFences)                                                                                                                                         \
    X(vkResetFences)                                                                                                                                           \
    X(vkCreateSemaphore)                                                                                                                                       \
    X(vkDestroySemaphore)                                                                                                                                      \
    X(vkCreateBuffer)                                                                                                                                          \
    X(vkDestroyBuffer)                                                                                                                                         \
    X(vkGetBufferMemoryRequirements)                                                                                                                           \
    X(vkBindBufferMemory)                                                                                                                                      \
    X(vkCreateImage)                                                                                                                                           \
    X(vkDestroyImage)                                                                                                                                          \
    X(vkGetImageMemoryRequirements)                                                                                                                            \
    X(vkBindImageMemory)                                                                                                                                       \
    X(vkGetImageSubresourceLayout)                                                                                                                             \
    X(vkAllocateMemory)                                                                                                                                        \
    X(vkFreeMemory)                                                                                                                                            \
    X(vkMapMemory)                                                                                                                                             \
    X(vkInvalidateMappedMemoryRanges)

#if WEBFRONT_VK_SWAPCHAIN
    #if WEBFRONT_TARGET_WINDOWS
        #define WEBFRONT_VK_WINDOW_FUNCTIONS(X) X(vkCreateWin32SurfaceKHR)
    #else
        #define WEBFRONT_VK_WINDOW_FUNCTIONS(X) X(vkCreateAndroidSurfaceKHR)
    #endif
    #define WEBFRONT_VK_TARGET_INSTANCE_FUNCTIONS(X)                                                                                                           \
        WEBFRONT_VK_WINDOW_FUNCTIONS(X)                                                                                                                        \
        X(vkDestroySurfaceKHR)                                                                                                                                 \
        X(vkGetPhysicalDeviceFormatProperties)                                                                                                                 \
        X(vkGetPhysicalDeviceSurfaceSupportKHR)                                                                                                                \
        X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)                                                                                                           \
        X(vkGetPhysicalDeviceSurfaceFormatsKHR)
    #define WEBFRONT_VK_TARGET_DEVICE_FUNCTIONS(X)                                                                                                             \
        X(vkCreateSwapchainKHR)                                                                                                                                \
        X(vkDestroySwapchainKHR)                                                                                                                               \
        X(vkGetSwapchainImagesKHR)                                                                                                                             \
        X(vkAcquireNextImageKHR)                                                                                                                               \
        X(vkQueuePresentKHR)
#else
    #define WEBFRONT_VK_TARGET_INSTANCE_FUNCTIONS(X)                                                                                                           \
        X(vkGetPhysicalDeviceFormatProperties2)                                                                                                                \
        X(vkGetPhysicalDeviceImageFormatProperties2)
    #define WEBFRONT_VK_TARGET_DEVICE_FUNCTIONS(X)                                                                                                             \
        X(vkGetMemoryFdKHR)                                                                                                                                    \
        X(vkGetImageDrmFormatModifierPropertiesEXT)
#endif

/// @brief The functions of Vulkan the presenter calls, asked of the engine's loader.
struct VulkanApi {
#define WEBFRONT_VK_DECLARE(name) PFN_##name name{nullptr};
    WEBFRONT_VK_INSTANCE_FUNCTIONS(WEBFRONT_VK_DECLARE)
    WEBFRONT_VK_TARGET_INSTANCE_FUNCTIONS(WEBFRONT_VK_DECLARE)
    WEBFRONT_VK_DEVICE_FUNCTIONS(WEBFRONT_VK_DECLARE)
    WEBFRONT_VK_TARGET_DEVICE_FUNCTIONS(WEBFRONT_VK_DECLARE)
#undef WEBFRONT_VK_DECLARE

    /// Empty, or the function this Vulkan has not. Those of the target may be missing: what needs them says so.
    [[nodiscard]] std::string load(const VulkanDevice& lent) {
        std::string missing;
#define WEBFRONT_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(lent.getInstanceProcAddr(lent.instance, #name));
#define WEBFRONT_VK_CHECK(name)                                                                                                                                \
    if (!name && missing.empty())                                                                                                                              \
        missing = #name;
        WEBFRONT_VK_INSTANCE_FUNCTIONS(WEBFRONT_VK_LOAD)
        WEBFRONT_VK_INSTANCE_FUNCTIONS(WEBFRONT_VK_CHECK)
        WEBFRONT_VK_TARGET_INSTANCE_FUNCTIONS(WEBFRONT_VK_LOAD)
#undef WEBFRONT_VK_LOAD
        if (!missing.empty())
            return missing;
#define WEBFRONT_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(lent.device, #name));
        WEBFRONT_VK_DEVICE_FUNCTIONS(WEBFRONT_VK_LOAD)
        WEBFRONT_VK_DEVICE_FUNCTIONS(WEBFRONT_VK_CHECK)
        WEBFRONT_VK_TARGET_DEVICE_FUNCTIONS(WEBFRONT_VK_LOAD)
#undef WEBFRONT_VK_LOAD
#undef WEBFRONT_VK_CHECK
        return missing;
    }
};
#undef WEBFRONT_VK_INSTANCE_FUNCTIONS
#undef WEBFRONT_VK_TARGET_INSTANCE_FUNCTIONS
#undef WEBFRONT_VK_DEVICE_FUNCTIONS
#undef WEBFRONT_VK_TARGET_DEVICE_FUNCTIONS
#undef WEBFRONT_VK_WINDOW_FUNCTIONS

/// @brief A Vulkan structure of one kind, every other member zero.
template <typename Structure>
[[nodiscard]] Structure vulkanStructure(VkStructureType type) noexcept {
    Structure value{};
    value.sType = type;
    return value;
}

}  // namespace detail

/// @brief Presents the final images of an engine in the surfaces it borrows. Movable; `present()` is called by one thread at a time.
/// Destroy it before the device, on any thread: it waits for its own frames on the GPU.
class VulkanPresenter {
public:
    struct Options {
        /// Of the engine's images: B8G8R8A8 or R8G8B8A8, UNORM or SRGB. A buffer has the bytes of that format.
        VkFormat format{VK_FORMAT_B8G8R8A8_UNORM};
        /// Frames submitted and not finished: `present()` waits beyond.
        unsigned framesInFlight{2};
    };
    using Statistics = PresenterStatistics;

    /// What the instance needs, to add to the engine's own extensions.
    [[nodiscard]] static std::vector<const char*> instanceExtensions() {
#if WEBFRONT_TARGET_WINDOWS
        return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
#elif WEBFRONT_TARGET_ANDROID
        return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
#else
        return {};
#endif
    }
    /// What the device needs, among what `physicalDevice` has. A device that lacks some of it can still be used, on Linux, to copy
    /// the images by the CPU; `present()` and the import probe say what is missing.
    [[nodiscard]] static std::vector<const char*>
    deviceExtensions(PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance instance, VkPhysicalDevice physicalDevice) {
        const auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
            getInstanceProcAddr(instance, "vkEnumerateDeviceExtensionProperties"));
        std::uint32_t count = 0;
        if (!enumerate || enumerate(physicalDevice, nullptr, &count, nullptr) != VK_SUCCESS)
            return {};
        std::vector<VkExtensionProperties> available(count);
        if (enumerate(physicalDevice, nullptr, &count, available.data()) < VK_SUCCESS)
            return {};
        std::vector<const char*> result;
        for (const char* name : wanted)
            if (std::ranges::any_of(available, [&](const VkExtensionProperties& property) {
                    return std::strcmp(property.extensionName, name) == 0;
                }))
                result.push_back(name);
        return result;
    }
    /// Whether a queue of this family can present: it draws or computes and, on Windows, its device can reach the desktop.
    [[nodiscard]] static bool
    canPresent(PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance instance, VkPhysicalDevice physicalDevice, std::uint32_t queueFamily) {
        const auto families = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
            getInstanceProcAddr(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
        if (!families || (flagsOf(families, physicalDevice, queueFamily) & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == 0)
            return false;
#if WEBFRONT_TARGET_WINDOWS
        const auto reaches = reinterpret_cast<PFN_vkGetPhysicalDeviceWin32PresentationSupportKHR>(
            getInstanceProcAddr(instance, "vkGetPhysicalDeviceWin32PresentationSupportKHR"));
        if (!reaches || !reaches(physicalDevice, queueFamily))
            return false;
#endif
        return true;
    }

    /// A presenter on the engine's device, or why it cannot be one.
    [[nodiscard]] static std::expected<VulkanPresenter, std::string> create(VulkanDevice device, Options options) {
        if (!device.getInstanceProcAddr || !device.instance || !device.physicalDevice || !device.device || !device.queue)
            return std::unexpected("the engine lends no instance, no device or no queue");
        if (options.format != VK_FORMAT_B8G8R8A8_UNORM && options.format != VK_FORMAT_B8G8R8A8_SRGB && options.format != VK_FORMAT_R8G8B8A8_UNORM
            && options.format != VK_FORMAT_R8G8B8A8_SRGB)
            return std::unexpected("the images of the engine must be B8G8R8A8 or R8G8B8A8, UNORM or SRGB");
        options.framesInFlight = std::clamp(options.framesInFlight, 1U, 8U);
        auto made              = std::make_shared<Core>(std::move(device), options);
        if (auto refused = made->prepare(); !refused.empty())
            return std::unexpected(std::move(refused));
        return VulkanPresenter{std::move(made)};
    }
    [[nodiscard]] static std::expected<VulkanPresenter, std::string> create(VulkanDevice device) {
        return create(std::move(device), Options{});
    }

    /// Linux: the proof that a window imports the images of this presenter, for `scene::Options::importProbe` or
    /// `gtksurface::Window::validateImport()`. It may outlive the presenter, and then fails.
    [[nodiscard]] ImportProbe importProbe() const {
        return [weak = std::weak_ptr<Core>(core)](const std::vector<DmabufFormat>& accepted,
                                                  std::size_t                      attempt) -> std::expected<std::optional<ProbeImage>, std::string> {
            const auto alive = weak.lock();
            if (!alive)
                return std::unexpected("the presenter is gone");
#if WEBFRONT_TARGET_LINUX
            return alive->probe(accepted, attempt);
#else
            static_cast<void>(accepted);
            static_cast<void>(attempt);
            return std::unexpected("a window of this system is a native target: it imports no image");
#endif
        };
    }

    /// How the session presents, from its configuration (`Window::configuration().presentation`). `Presentation::cpuImageCopy` is the
    /// only one that changes anything: without it, a host that imports none of the images makes `present()` fail.
    void presentAs(Presentation presentation) noexcept {
        core->copies = presentation == Presentation::cpuImageCopy;
    }

    /// Submits a copy of `source` to the surface of `lease`, and keeps the lease as long as something uses that surface. Waits
    /// while `Options::framesInFlight` frames are unfinished, which gives the pace of the display on Windows. `done` runs exactly once, on
    /// the thread of the presenter, when the engine may write `source` again; never when this fails. It may present the next frame.
    [[nodiscard]] std::expected<void, NotPresented> present(Lease lease, const VulkanImage& source, std::function<void()> done) {
        if (!source.image || source.layout == VK_IMAGE_LAYOUT_UNDEFINED || source.layout == VK_IMAGE_LAYOUT_PREINITIALIZED)
            return std::unexpected(core->failure("the frame has no image, or an image with no content"));
        return core->present(std::move(lease),
                             {.image  = source.image,
                              .layout = source.layout,
                              .buffer = nullptr,
                              .offset = 0,
                              .row    = source.width,
                              .width  = source.width,
                              .height = source.height,
                              .ready  = source.ready},
                             std::move(done));
    }
    [[nodiscard]] std::expected<void, NotPresented> present(Lease lease, const VulkanBuffer& source, std::function<void()> done) {
        if (!source.buffer || (source.rowLength != 0 && source.rowLength < source.width))
            return std::unexpected(core->failure("the frame has no buffer, or rows shorter than its width"));
        return core->present(std::move(lease),
                             {.image  = nullptr,
                              .layout = VK_IMAGE_LAYOUT_UNDEFINED,
                              .buffer = source.buffer,
                              .offset = source.offset,
                              .row    = source.rowLength == 0 ? source.width : source.rowLength,
                              .width  = source.width,
                              .height = source.height,
                              .ready  = source.ready},
                             std::move(done));
    }

    /// Ends a `present()` that waits and refuses the next ones, from any thread: before the engine's own thread is joined.
    void stop() noexcept {
        core->stop();
    }
    [[nodiscard]] Statistics statistics() const noexcept {
        return {.presented = core->state->presented, .dropped = core->state->dropped, .failed = core->state->failed, .surfaces = core->state->surfaces};
    }
    /// What last went wrong, transient or not; empty when nothing did.
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{core->state->mutex};
        return core->state->failure;
    }

private:
#if WEBFRONT_VK_SWAPCHAIN
    static constexpr std::array<const char*, 1> wanted{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
#else
    static constexpr std::array<const char*, 4> wanted{VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
                                                       VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
                                                       VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
                                                       VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME};
#endif
#if WEBFRONT_TARGET_WINDOWS
    using ThreadScope = frontend::win32surface::DpiScope;  // the size of the window is asked in its real pixels
#else
    struct ThreadScope {
        ThreadScope() noexcept { }
        ThreadScope(const ThreadScope&)            = delete;
        ThreadScope& operator=(const ThreadScope&) = delete;
        ~ThreadScope() { }
    };
#endif

    static VkQueueFlags flagsOf(PFN_vkGetPhysicalDeviceQueueFamilyProperties families, VkPhysicalDevice physicalDevice, std::uint32_t family) {
        std::uint32_t count = 0;
        families(physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> properties(count);
        families(physicalDevice, &count, properties.data());
        return family < count ? properties[family].queueFlags : VkQueueFlags{0};
    }

    template <typename Structure>
    static Structure structure(VkStructureType type) noexcept {
        return detail::vulkanStructure<Structure>(type);
    }

    struct Source {
        VkImage       image{nullptr};
        VkImageLayout layout{VK_IMAGE_LAYOUT_UNDEFINED};
        VkBuffer      buffer{nullptr};
        VkDeviceSize  offset{0};
        std::uint32_t row{0}, width{0}, height{0};
        VkSemaphore   ready{nullptr};
    };

    /// What the callbacks of a host may still reach once the presenter is gone.
    struct State {
        mutable std::mutex         mutex;
        std::condition_variable    changed;
        unsigned                   inFlight{0};
        bool                       stopped{false};
        std::string                failure;
        std::atomic<std::uint64_t> presented{0}, dropped{0}, failed{0}, surfaces{0};

        void note(std::string why) {
            const std::scoped_lock lock{mutex};
            failure = std::move(why);
        }
    };

    /// One frame in flight.
    struct Slot {
        VkCommandBuffer commands{nullptr};
        VkFence         fence{nullptr};
        VkSemaphore     acquired{nullptr};  // a swapchain: its image is ready
        VkBuffer        buffer{nullptr};    // Linux: the pixels for a host that copies them
        VkDeviceMemory  memory{nullptr};
        VkDeviceSize    capacity{0};
        void*           mapped{nullptr};
        bool            coherent{true};
        bool            busy{false};
    };

#if WEBFRONT_TARGET_LINUX
    /// The descriptor of an exported image: a host may still read it once the presenter is gone.
    struct Held {
        explicit Held(int descriptor) : fd(descriptor) { }
        Held(const Held&)            = delete;
        Held& operator=(const Held&) = delete;
        ~Held() {
            if (fd >= 0)
                close(fd);
        }
        int               fd;
        std::atomic<bool> inUse{false};  // by the host: not to be written
    };
    struct Exported {
        VkImage               handle{nullptr};
        VkDeviceMemory        memory{nullptr};
        std::shared_ptr<Held> held{};
        DmabufImage           description{};
        bool                  writing{false};
    };
#endif

    struct Pending {
        std::size_t           slot{0};
        Lease                 lease{};
        std::uint32_t         width{0}, height{0};
        bool                  shown{true};  // the swapchain took it
        std::function<void()> done{};
#if WEBFRONT_TARGET_LINUX
        std::shared_ptr<Exported> image{};  // null: copied by the CPU
#endif
    };

    /// Everything the presenter owns. `gpu` guards the Vulkan objects, and is never held while waiting for the thread of the presenter.
    class Core {
    public:
        const std::shared_ptr<State> state = std::make_shared<State>();
        std::atomic<bool>            copies{false};

        Core(VulkanDevice device, Options wantedOptions) : lent(std::move(device)), options(wantedOptions), slots(wantedOptions.framesInFlight + 1) { }
        Core(const Core&)            = delete;
        Core& operator=(const Core&) = delete;
        ~Core() {
            stop();
            {
                std::unique_lock lock{state->mutex};
                state->changed.wait(lock, [&] {
                    return state->inFlight == 0;  // the fence of a submitted command always signals, or the device is lost
                });
                finishing = true;
            }
            state->changed.notify_all();
            if (worker.joinable())
                worker.join();
            const std::scoped_lock lock{gpu};
            destroyTarget();
            for (auto& slot : slots) {
                destroyBuffer(slot);
                if (slot.acquired)
                    vk.vkDestroySemaphore(lent.device, slot.acquired, nullptr);
                if (slot.fence)
                    vk.vkDestroyFence(lent.device, slot.fence, nullptr);
            }
            if (pool)
                vk.vkDestroyCommandPool(lent.device, pool, nullptr);
        }

        /// Empty, or why nothing can be presented on this device.
        [[nodiscard]] std::string prepare() {
            if (const auto missing = vk.load(lent); !missing.empty())
                return "this Vulkan has no " + missing;
            flags = flagsOf(vk.vkGetPhysicalDeviceQueueFamilyProperties, lent.physicalDevice, lent.queueFamily);
            if ((flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == 0)
                return "the queue of the engine neither draws nor computes";
#if WEBFRONT_VK_SWAPCHAIN
            if (!enabled(VK_KHR_SWAPCHAIN_EXTENSION_NAME) || !vk.vkCreateSwapchainKHR || !createsSurfaces())
                return "the device was made without VK_KHR_swapchain, or the instance without the surfaces of the system: see instanceExtensions() and "
                       "deviceExtensions()";
#endif
            auto commands             = structure<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
            commands.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            commands.queueFamilyIndex = lent.queueFamily;
            if (vk.vkCreateCommandPool(lent.device, &commands, nullptr, &pool) != VK_SUCCESS) {
                pool = nullptr;
                return "the command pool of the presenter could not be made";
            }
            for (auto& slot : slots) {
                auto allocate               = structure<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
                allocate.commandPool        = pool;
                allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                allocate.commandBufferCount = 1;
                const auto fence            = structure<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
                if (vk.vkAllocateCommandBuffers(lent.device, &allocate, &slot.commands) != VK_SUCCESS
                    || vk.vkCreateFence(lent.device, &fence, nullptr, &slot.fence) != VK_SUCCESS)
                    return "the frame resources of the presenter could not be made";
            }
            worker = std::thread([this] {
                run();
            });
            return {};
        }

        void stop() noexcept {
            {
                const std::scoped_lock lock{state->mutex};
                state->stopped = true;
            }
            state->changed.notify_all();
        }

        [[nodiscard]] NotPresented failure(std::string why) {
            ++state->failed;
            state->note(why);
            return {.transient = false, .reason = std::move(why)};
        }
        [[nodiscard]] NotPresented dropped(std::string why) {
            ++state->dropped;
            state->note(why);
            return {.transient = true, .reason = std::move(why)};
        }

        [[nodiscard]] std::expected<void, NotPresented> present(Lease lease, const Source& source, std::function<void()> done) {
            if (source.width == 0 || source.height == 0)
                return std::unexpected(failure("the frame has no pixel"));
            {
                std::unique_lock lock{state->mutex};
                state->changed.wait(lock, [&] {
                    return state->stopped || state->inFlight < options.framesInFlight;
                });
                if (!state->stopped)
                    ++state->inFlight;
                else {
                    lock.unlock();
                    return std::unexpected(dropped("the presenter is stopped"));
                }
            }
            const ThreadScope scope;
            Pending frame{.slot = 0, .lease = std::move(lease), .width = source.width, .height = source.height, .shown = true, .done = std::move(done)};
            auto    submitted = submit(frame, source);
            {
                const std::scoped_lock lock{state->mutex};
                if (submitted)
                    queued.push_back(std::move(frame));
                else
                    --state->inFlight;
            }
            state->changed.notify_all();
            return submitted;
        }

#if WEBFRONT_TARGET_LINUX
        /// A small image of one colour in the `attempt`-th format that this device exports among those the display accepts.
        [[nodiscard]] std::expected<std::optional<ProbeImage>, std::string> probe(const std::vector<DmabufFormat>& accepted, std::size_t attempt) {
            const std::scoped_lock lock{gpu};
            if (const auto why = exportRefusal(); !why.empty())
                return std::unexpected(why);
            const auto usable = exportable(accepted);
            if (attempt >= usable.size())
                return std::optional<ProbeImage>{};
            constexpr std::uint32_t side = 64;
            auto                    made = makeImage(usable[attempt], side, side);
            if (!made)
                return std::unexpected(made.error());
            const auto image = *made;
            const auto drawn = runNow([&](VkCommandBuffer commands) {
                barrier(commands, image->handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
                const VkClearColorValue colour{
                    {0x33 / 255.F, 0x66 / 255.F, 0xCC / 255.F, 1.F}
                };
                vk.vkCmdClearColorImage(commands, image->handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &whole);
                handOver(commands, image->handle);
            });
            ProbeImage result;
            result.image    = image->description;
            result.centre   = 0xFF3366CC;
            result.released = [held = image->held] { };  // the descriptor goes with the last reference
            destroyImage(*image);                        // the descriptor keeps the memory
            if (!drawn)
                return std::unexpected("the image of the proof could not be drawn");
            return std::optional<ProbeImage>{std::move(result)};
        }
#endif

    private:
        static constexpr VkImageSubresourceRange  whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        static constexpr VkImageSubresourceLayers layers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

        [[nodiscard]] bool enabled(std::string_view extension) const {
            return std::ranges::find(lent.extensions, extension) != lent.extensions.end();
        }
        [[nodiscard]] bool stopping() const {
            const std::scoped_lock lock{state->mutex};
            return state->stopped;
        }
        template <typename Use>
        auto withQueue(Use&& use) {
            if (!lent.queueLock)
                return use();
            const std::scoped_lock lock{*lent.queueLock};
            return use();
        }

        // ---- one frame ----

        /// Records and submits the copy: `frame` then belongs to the thread of the presenter.
        [[nodiscard]] std::expected<void, NotPresented> submit(Pending& frame, const Source& source) {
            if (!frame.lease.current())
                return std::unexpected(dropped("the surface was revoked, suspended or hidden"));
            std::unique_lock lock{gpu};
            std::size_t      index = 0;
            while (index < slots.size() && slots[index].busy)
                ++index;
            if (index == slots.size())
                return std::unexpected(failure("no frame slot is free"));
            frame.slot = index;
            switch (frame.lease.kind()) {
#if WEBFRONT_VK_SWAPCHAIN
                case windowKind:
                    return toWindow(frame, source);
#else
                case SurfaceKind::imageSink:
                    return toSink(frame, source, lock);
#endif
                default:
                    return std::unexpected(failure("this presenter has no way to present in a surface of this kind"));
            }
        }

        void begin(const Slot& slot) {
            vk.vkResetCommandBuffer(slot.commands, 0);
            auto info  = structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
            info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vk.vkBeginCommandBuffer(slot.commands, &info);
        }
        /// Ends and submits the commands of the slot, after `waits` and before `signals`.
        [[nodiscard]] VkResult end(Slot& slot, const std::vector<VkSemaphore>& waits, VkSemaphore signals) {
            if (const auto recorded = vk.vkEndCommandBuffer(slot.commands); recorded != VK_SUCCESS)
                return recorded;
            vk.vkResetFences(lent.device, 1, &slot.fence);
            const std::vector<VkPipelineStageFlags> stages(waits.size(), VK_PIPELINE_STAGE_TRANSFER_BIT);
            auto                                    info = structure<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
            info.waitSemaphoreCount                      = static_cast<std::uint32_t>(waits.size());
            info.pWaitSemaphores                         = waits.data();
            info.pWaitDstStageMask                       = stages.data();
            info.commandBufferCount                      = 1;
            info.pCommandBuffers                         = &slot.commands;
            info.signalSemaphoreCount                    = signals ? 1U : 0U;
            info.pSignalSemaphores                       = &signals;
            const auto sent                              = withQueue([&] {
                return vk.vkQueueSubmit(lent.queue, 1, &info, slot.fence);
            });
            slot.busy                                    = sent == VK_SUCCESS;
            return sent;
        }

        void barrier(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags before, VkAccessFlags after) {
            auto info                = structure<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
            info.srcAccessMask       = before;
            info.dstAccessMask       = after;
            info.oldLayout           = from;
            info.newLayout           = to;
            info.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            info.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            info.image               = image;
            info.subresourceRange    = whole;
            vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &info);
        }
        void barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkPipelineStageFlags to, VkAccessFlags before, VkAccessFlags after) {
            auto info          = structure<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
            info.srcAccessMask = before;
            info.dstAccessMask = after;
            vk.vkCmdPipelineBarrier(commands, from, to, 0, 1, &info, 0, nullptr, 0, nullptr);
        }
        /// What the engine wrote is visible to the copy; the image is given back in the layout it came in.
        void take(VkCommandBuffer commands, const Source& source) {
            if (source.image)
                barrier(commands, source.image, source.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            else
                barrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        }
        void giveBack(VkCommandBuffer commands, const Source& source) {
            if (source.image)
                barrier(commands, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, source.layout, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
        }
        /// The top left of the frame, as large as both are, into an image in `TRANSFER_DST_OPTIMAL`.
        void copy(VkCommandBuffer commands, const Source& source, VkImage to, std::uint32_t width, std::uint32_t height) {
            const VkExtent3D size{std::min(source.width, width), std::min(source.height, height), 1};
            if (source.image) {
                const VkImageCopy region{layers, {}, layers, {}, size};
                vk.vkCmdCopyImage(commands, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            } else {
                const VkBufferImageCopy region{source.offset, source.row, 0, layers, {}, size};
                vk.vkCmdCopyBufferToImage(commands, source.buffer, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }

        [[nodiscard]] std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags properties, VkMemoryPropertyFlags* found = nullptr) const {
            VkPhysicalDeviceMemoryProperties memory{};
            vk.vkGetPhysicalDeviceMemoryProperties(lent.physicalDevice, &memory);
            for (std::uint32_t type = 0; type < memory.memoryTypeCount; ++type)
                if ((bits & (1U << type)) && (memory.memoryTypes[type].propertyFlags & properties) == properties) {
                    if (found)
                        *found = memory.memoryTypes[type].propertyFlags;
                    return type;
                }
            return VK_MAX_MEMORY_TYPES;
        }
        void destroyBuffer(Slot& slot) {
            if (slot.buffer)
                vk.vkDestroyBuffer(lent.device, slot.buffer, nullptr);
            if (slot.memory)
                vk.vkFreeMemory(lent.device, slot.memory, nullptr);  // which unmaps it
            slot.buffer   = nullptr;
            slot.memory   = nullptr;
            slot.mapped   = nullptr;
            slot.capacity = 0;
        }

        // ---- the thread of the presenter ----

        /// Ends each frame in the order of the submissions, and gives the surface back when the host asks for it.
        void run() {
            const ThreadScope scope;
            for (;;) {
                std::optional<Pending> next;
                {
                    std::unique_lock lock{state->mutex};
                    const auto       due = [&] {
                        return finishing || !queued.empty();
                    };
                    // A window keeps its swapchain, and its lease, between two frames: only then is the revocation looked for.
                    if (kept.native())
                        state->changed.wait_for(lock, std::chrono::milliseconds(20), due);
                    else
                        state->changed.wait(lock, due);
                    if (!queued.empty()) {
                        next.emplace(std::move(queued.front()));
                        queued.pop_front();
                    } else if (finishing) {
                        lock.unlock();
                        retire();
                        return;
                    }
                }
                if (next)
                    finish(*next);
                if (kept.native() && !kept.current())
                    retire();
            }
        }
        void finish(Pending& frame) {
            VkResult waited = VK_TIMEOUT;
            while (waited == VK_TIMEOUT)
                waited = vk.vkWaitForFences(lent.device, 1, &slots[frame.slot].fence, VK_TRUE, 100'000'000ULL);
            if (waited == VK_SUCCESS)
                arrived(frame);
            else {
                ++state->failed;
                state->note("a frame never completed on the GPU (" + std::to_string(waited) + ")");
            }
            {
                const std::scoped_lock lock{gpu};
                slots[frame.slot].busy = false;
#if WEBFRONT_TARGET_LINUX
                if (frame.image)
                    frame.image->writing = false;
#endif
            }
#if WEBFRONT_VK_SWAPCHAIN
            // The fence says that the copy ended, not the presentation: the window stays borrowed as long as its swapchain lives.
            kept = std::move(frame.lease);
#else
            frame.lease.release();
#endif
            {
                const std::scoped_lock lock{state->mutex};
                --state->inFlight;
            }
            state->changed.notify_all();
            if (frame.done)  // last: it may present the next frame
                frame.done();
        }
        /// Destroys what is tied to the window of `kept`, unless a frame of it is on its way, and gives the lease back.
        void retire() {
            {
                const std::scoped_lock lock{gpu};
                if (std::ranges::any_of(slots, &Slot::busy))
                    return;  // its end comes back here
                destroyTarget();
            }
            kept.release();
        }

#if WEBFRONT_VK_SWAPCHAIN
    #if WEBFRONT_TARGET_WINDOWS
        using Window                            = HWND;
        static constexpr SurfaceKind windowKind = SurfaceKind::win32Window;
        [[nodiscard]] bool           createsSurfaces() const noexcept {
            return vk.vkCreateWin32SurfaceKHR != nullptr;
        }
        [[nodiscard]] VkResult createSurface(Window target) {
            auto info      = structure<VkWin32SurfaceCreateInfoKHR>(VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR);
            info.hinstance = GetModuleHandleW(nullptr);
            info.hwnd      = target;
            return vk.vkCreateWin32SurfaceKHR(lent.instance, &info, nullptr, &surface);
        }
        /// The size of the window, for a system whose surface leaves it to the swapchain.
        [[nodiscard]] static VkExtent2D sizeOf(Window target) {
            RECT area{};
            GetClientRect(target, &area);
            return {static_cast<std::uint32_t>(area.right - area.left), static_cast<std::uint32_t>(area.bottom - area.top)};
        }
        /// The system says that a swapchain it still takes no longer fits: another one is made.
        static constexpr bool                              remakesSuboptimal = true;
        [[nodiscard]] static VkSurfaceTransformFlagBitsKHR transformOf(const VkSurfaceCapabilitiesKHR& can) noexcept {
            return can.currentTransform;
        }
    #else
        using Window                            = ANativeWindow*;
        static constexpr SurfaceKind windowKind = SurfaceKind::androidNativeWindow;
        [[nodiscard]] bool           createsSurfaces() const noexcept {
            return vk.vkCreateAndroidSurfaceKHR != nullptr;
        }
        [[nodiscard]] VkResult createSurface(Window target) {
            auto info   = structure<VkAndroidSurfaceCreateInfoKHR>(VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR);
            info.window = target;
            return vk.vkCreateAndroidSurfaceKHR(lent.instance, &info, nullptr, &surface);
        }
        [[nodiscard]] static VkExtent2D sizeOf(Window target) {
            return {static_cast<std::uint32_t>(std::max(0, ANativeWindow_getWidth(target))),
                    static_cast<std::uint32_t>(std::max(0, ANativeWindow_getHeight(target)))};
        }
        // The engine draws upright, whatever the panel's own orientation, and the system turns the image when the two differ. It then calls
        // the swapchain suboptimal for as long as the device is held that way: another one would be too.
        static constexpr bool                              remakesSuboptimal = false;
        [[nodiscard]] static VkSurfaceTransformFlagBitsKHR transformOf(const VkSurfaceCapabilitiesKHR& can) noexcept {
            return (can.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : can.currentTransform;
        }
    #endif

        void arrived(const Pending& frame) {
            ++(frame.shown ? state->presented : state->dropped);
        }

        /// Under `gpu`, with no command of the presenter in flight. The presentations still in the queue end first.
        void destroyTarget() {
            if (swapchain || surface)
                withQueue([&] {
                    return vk.vkQueueWaitIdle(lent.queue);
                });
            destroySwapchain();
            if (surface)
                vk.vkDestroySurfaceKHR(lent.instance, surface, nullptr);
            surface = nullptr;
            window  = nullptr;
        }
        void destroySwapchain() {
            for (const auto semaphore : drawn)
                vk.vkDestroySemaphore(lent.device, semaphore, nullptr);
            drawn.clear();
            images.clear();
            if (swapchain)
                vk.vkDestroySwapchainKHR(lent.device, swapchain, nullptr);
            swapchain = nullptr;
        }
        /// Waits for the commands of the presenter, not for those of the engine. The thread of the presenter waits for them too.
        void settle() {
            for (const auto& slot : slots)
                if (slot.busy)
                    vk.vkWaitForFences(lent.device, 1, &slot.fence, VK_TRUE, ~0ULL);
        }

        /// The surface and the swapchain of the window as it is now.
        [[nodiscard]] std::expected<void, NotPresented> aim(const Lease& lease) {
            const auto target = static_cast<Window>(lease.native());
            if (window != target || generation != lease.generation() || lost) {
                settle();
                destroyTarget();
                lost = false;
                if (const auto made = createSurface(target); made != VK_SUCCESS) {
                    surface = nullptr;
                    return std::unexpected(failure("the system made no Vulkan surface of the window (" + std::to_string(made) + ")"));
                }
                window             = target;
                generation         = lease.generation();
                VkBool32 supported = VK_FALSE;
                vk.vkGetPhysicalDeviceSurfaceSupportKHR(lent.physicalDevice, lent.queueFamily, surface, &supported);
                if (!supported) {
                    destroyTarget();
                    return std::unexpected(failure("the queue of the engine cannot present in this window: see canPresent()"));
                }
            }
            VkSurfaceCapabilitiesKHR can{};
            if (const auto asked = vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(lent.physicalDevice, surface, &can); asked != VK_SUCCESS) {
                lost = true;
                return std::unexpected(dropped("the window gave no surface (" + std::to_string(asked) + ")"));
            }
            VkExtent2D size = can.currentExtent;
            if (size.width == 0xFFFFFFFFU)
                size = sizeOf(window);
            if (size.width == 0 || size.height == 0 || can.maxImageExtent.width == 0 || can.maxImageExtent.height == 0)
                return std::unexpected(dropped("the window has no pixel"));
            size.width  = std::clamp(size.width, can.minImageExtent.width, can.maxImageExtent.width);
            size.height = std::clamp(size.height, can.minImageExtent.height, can.maxImageExtent.height);
            if (swapchain && !stale && size.width == extent.width && size.height == extent.height)
                return {};
            settle();
            withQueue([&] {
                return vk.vkQueueWaitIdle(lent.queue);
            });
            return makeSwapchain(can, size);
        }
        [[nodiscard]] std::expected<void, NotPresented> makeSwapchain(const VkSurfaceCapabilitiesKHR& can, VkExtent2D size) {
            std::uint32_t count = 0;
            vk.vkGetPhysicalDeviceSurfaceFormatsKHR(lent.physicalDevice, surface, &count, nullptr);
            std::vector<VkSurfaceFormatKHR> formats(count);
            vk.vkGetPhysicalDeviceSurfaceFormatsKHR(lent.physicalDevice, surface, &count, formats.data());
            // The format of the engine, else the one of the same bytes: UNORM and SRGB are shown alike, since nothing is converted.
            const auto twin   = options.format == VK_FORMAT_B8G8R8A8_UNORM   ? VK_FORMAT_B8G8R8A8_SRGB
                                : options.format == VK_FORMAT_B8G8R8A8_SRGB  ? VK_FORMAT_B8G8R8A8_UNORM
                                : options.format == VK_FORMAT_R8G8B8A8_UNORM ? VK_FORMAT_R8G8B8A8_SRGB
                                                                             : VK_FORMAT_R8G8B8A8_UNORM;
            auto       chosen = formats.end();
            for (const auto wantedFormat : {options.format, twin})
                if (chosen == formats.end())
                    chosen = std::ranges::find_if(formats, [&](const VkSurfaceFormatKHR& offered) {
                        return offered.format == wantedFormat && offered.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
                    });
            if (chosen == formats.end())
                return std::unexpected(failure("the window offers no swapchain with the bytes of the engine's format"));
            if (!(can.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
                return std::unexpected(failure("the swapchain of the window cannot be the target of a copy"));
            auto info          = structure<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
            info.surface       = surface;
            info.minImageCount = std::max(can.minImageCount, 3U);
            if (can.maxImageCount > 0)
                info.minImageCount = std::min(info.minImageCount, can.maxImageCount);
            info.imageFormat      = chosen->format;
            info.imageColorSpace  = chosen->colorSpace;
            info.imageExtent      = size;
            info.imageArrayLayers = 1;
            info.imageUsage       = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
            info.preTransform     = transformOf(can);
            info.compositeAlpha   = (can.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                                                                                      : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
            info.presentMode      = VK_PRESENT_MODE_FIFO_KHR;  // always there: the pace of the display
            info.clipped          = VK_TRUE;
            info.oldSwapchain     = swapchain;
            VkSwapchainKHR made   = nullptr;
            const auto     result = vk.vkCreateSwapchainKHR(lent.device, &info, nullptr, &made);
            destroySwapchain();
            if (result != VK_SUCCESS) {
                lost = true;
                return std::unexpected(failure("vkCreateSwapchainKHR failed (" + std::to_string(result) + ")"));
            }
            swapchain = made;
            extent    = size;
            stale     = false;
            vk.vkGetSwapchainImagesKHR(lent.device, swapchain, &count, nullptr);
            images.assign(count, nullptr);
            vk.vkGetSwapchainImagesKHR(lent.device, swapchain, &count, images.data());
            for (std::uint32_t index = 0; index < count; ++index) {
                const auto  semaphore = structure<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
                VkSemaphore created   = nullptr;
                if (vk.vkCreateSemaphore(lent.device, &semaphore, nullptr, &created) != VK_SUCCESS) {
                    destroySwapchain();
                    return std::unexpected(failure("a semaphore of the swapchain could not be made"));
                }
                drawn.push_back(created);
            }
            // A frame of another size, as the one that a resize overtakes, is scaled when both images have the very same format.
            VkFormatProperties format{};
            vk.vkGetPhysicalDeviceFormatProperties(lent.physicalDevice, chosen->format, &format);
            constexpr VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            scales = (flags & VK_QUEUE_GRAPHICS_BIT) && chosen->format == options.format && (format.optimalTilingFeatures & blit) == blit;
            filter = (format.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
            ++state->surfaces;
            return {};
        }

        [[nodiscard]] std::expected<void, NotPresented> toWindow(Pending& frame, const Source& source) {
            if (auto aimed = aim(frame.lease); !aimed)
                return aimed;
            auto& slot = slots[frame.slot];
            if (!slot.acquired) {
                const auto semaphore = structure<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
                if (vk.vkCreateSemaphore(lent.device, &semaphore, nullptr, &slot.acquired) != VK_SUCCESS) {
                    slot.acquired = nullptr;
                    return std::unexpected(failure("a semaphore of the frame could not be made"));
                }
            }
            std::uint32_t image    = 0;
            VkResult      acquired = VK_TIMEOUT;
            for (unsigned tries = 0; tries < 40 && acquired == VK_TIMEOUT; ++tries) {
                if (stopping() || !frame.lease.current())
                    return std::unexpected(dropped("the surface was revoked, suspended or hidden"));
                acquired = vk.vkAcquireNextImageKHR(lent.device, swapchain, 50'000'000ULL, slot.acquired, nullptr, &image);
            }
            if (acquired == VK_ERROR_OUT_OF_DATE_KHR || acquired == VK_ERROR_SURFACE_LOST_KHR || acquired == VK_TIMEOUT) {
                stale = true;
                lost  = acquired == VK_ERROR_SURFACE_LOST_KHR;
                return std::unexpected(dropped("the window changed under the frame"));
            }
            if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR)
                return std::unexpected(failure("vkAcquireNextImageKHR failed (" + std::to_string(acquired) + ")"));

            begin(slot);
            const auto to       = images[image];
            const bool sameSize = source.width == extent.width && source.height == extent.height;
            take(slot.commands, source);
            barrier(slot.commands, to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
            if (!sameSize && source.image && scales) {
                const VkOffset3D  from{static_cast<std::int32_t>(source.width), static_cast<std::int32_t>(source.height), 1};
                const VkOffset3D  onto{static_cast<std::int32_t>(extent.width), static_cast<std::int32_t>(extent.height), 1};
                const VkImageBlit region{
                    layers,
                    {{}, from},
                    layers,
                    {{}, onto}
                };
                vk.vkCmdBlitImage(slot.commands,
                                  source.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  to,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  1,
                                  &region,
                                  filter);
            } else {
                if (source.width < extent.width || source.height < extent.height) {
                    const VkClearColorValue black{
                        {0.F, 0.F, 0.F, 1.F}
                    };
                    vk.vkCmdClearColorImage(slot.commands, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &whole);
                    barrier(slot.commands,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT);
                }
                copy(slot.commands, source, to, extent.width, extent.height);
            }
            giveBack(slot.commands, source);
            barrier(slot.commands, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
            std::vector<VkSemaphore> waits{slot.acquired};
            if (source.ready)
                waits.push_back(source.ready);
            if (const auto sent = end(slot, waits, drawn[image]); sent != VK_SUCCESS) {
                // The image was acquired and will not be presented, and its semaphore is signaled for nobody: neither is used again.
                stale = true;
                withQueue([&] {
                    return vk.vkQueueWaitIdle(lent.queue);
                });
                vk.vkDestroySemaphore(lent.device, std::exchange(slot.acquired, nullptr), nullptr);
                return std::unexpected(failure("the copy of the frame could not be submitted (" + std::to_string(sent) + ")"));
            }
            auto info               = structure<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
            info.waitSemaphoreCount = 1;
            info.pWaitSemaphores    = &drawn[image];
            info.swapchainCount     = 1;
            info.pSwapchains        = &swapchain;
            info.pImageIndices      = &image;
            const auto shown        = withQueue([&] {
                return vk.vkQueuePresentKHR(lent.queue, &info);
            });
            frame.shown             = shown == VK_SUCCESS || shown == VK_SUBOPTIMAL_KHR;
            stale                   = !frame.shown || (remakesSuboptimal && (shown == VK_SUBOPTIMAL_KHR || acquired == VK_SUBOPTIMAL_KHR));
            lost                    = shown == VK_ERROR_SURFACE_LOST_KHR;
            if (!frame.shown)
                state->note("vkQueuePresentKHR refused the frame (" + std::to_string(shown) + ")");
            return {};
        }
#else
        /// Without `gpu`: the host may run the `released` of an earlier image here.
        void arrived(Pending& frame) {
            auto&                            sink = *static_cast<ImageSink*>(frame.lease.native());
            std::expected<void, std::string> accepted;
            if (frame.image) {
                const auto held = frame.image->held;
                held->inUse     = true;
                accepted        = sink.presentDmabuf(frame.image->description, [held, kept = state] {
                    held->inUse = false;
                    kept->changed.notify_all();
                });
                if (!accepted)
                    held->inUse = false;
            } else {
                auto& slot = slots[frame.slot];
                if (!slot.coherent) {
                    auto range   = structure<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
                    range.memory = slot.memory;
                    range.size   = VK_WHOLE_SIZE;
                    vk.vkInvalidateMappedMemoryRanges(lent.device, 1, &range);
                }
                const auto pixels = static_cast<std::uint8_t*>(slot.mapped);
                const auto bytes  = static_cast<std::size_t>(frame.width) * frame.height * 4;
                if (!blueFirst())
                    for (std::size_t at = 0; at < bytes; at += 4)
                        std::swap(pixels[at], pixels[at + 2]);
                accepted = sink.presentCpu({frame.width, frame.height, static_cast<std::size_t>(frame.width) * 4, pixels});
            }
            if (accepted)
                ++state->presented;
            else {  // the window closed or changed while the GPU was copying
                ++state->dropped;
                state->note(accepted.error());
            }
        }

        [[nodiscard]] bool blueFirst() const noexcept {
            return options.format == VK_FORMAT_B8G8R8A8_UNORM || options.format == VK_FORMAT_B8G8R8A8_SRGB;
        }
        /// The formats of the images of the engine for the host: opaque first, as a scene is.
        [[nodiscard]] std::array<std::uint32_t, 2> fourccs() const noexcept {
            constexpr std::uint32_t abgr8888 = 0x34324241, xbgr8888 = 0x34324258;  // 'AB24', 'XB24': R, G, B, A in memory
            return blueFirst() ? std::array{fourccXrgb8888, fourccArgb8888} : std::array{xbgr8888, abgr8888};
        }
        /// The exported images are UNORM whatever the engine's are: the bytes are the same, and so is what the host reads.
        [[nodiscard]] VkFormat exportFormat() const noexcept {
            return blueFirst() ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
        }
        /// Empty, or why this device exports nothing.
        [[nodiscard]] std::string exportRefusal() const {
            for (const std::string_view name :
                 {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME})
                if (!enabled(name))
                    return "the device was made without " + std::string(name) + " (see deviceExtensions()): it exports no DMA-BUF image";
            if (!vk.vkGetMemoryFdKHR || !vk.vkGetPhysicalDeviceFormatProperties2 || !vk.vkGetPhysicalDeviceImageFormatProperties2)
                return "this Vulkan is older than 1.2: it exports no DMA-BUF image";
            return {};
        }

        /// The modifiers this device exports as the destination of a copy, with their number of memory planes. Asked once.
        [[nodiscard]] const std::vector<std::pair<std::uint64_t, std::uint32_t>>& modifiers() {
            if (exports)
                return *exports;
            auto& result     = exports.emplace();
            auto  list       = structure<VkDrmFormatModifierPropertiesListEXT>(VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT);
            auto  properties = structure<VkFormatProperties2>(VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2);
            properties.pNext = &list;
            vk.vkGetPhysicalDeviceFormatProperties2(lent.physicalDevice, exportFormat(), &properties);
            std::vector<VkDrmFormatModifierPropertiesEXT> entries(list.drmFormatModifierCount);
            list.pDrmFormatModifierProperties = entries.data();
            vk.vkGetPhysicalDeviceFormatProperties2(lent.physicalDevice, exportFormat(), &properties);
            for (const auto& entry : entries) {
                if (!(entry.drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT) || entry.drmFormatModifierPlaneCount > 4)
                    continue;
                auto modifier = structure<VkPhysicalDeviceImageDrmFormatModifierInfoEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT);
                modifier.drmFormatModifier = entry.drmFormatModifier;
                modifier.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
                auto external              = structure<VkPhysicalDeviceExternalImageFormatInfo>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO);
                external.pNext             = &modifier;
                external.handleType        = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
                auto info                  = structure<VkPhysicalDeviceImageFormatInfo2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2);
                info.pNext                 = &external;
                info.format                = exportFormat();
                info.type                  = VK_IMAGE_TYPE_2D;
                info.tiling                = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
                info.usage                 = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                auto memory                = structure<VkExternalImageFormatProperties>(VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES);
                auto image                 = structure<VkImageFormatProperties2>(VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2);
                image.pNext                = &memory;
                if (vk.vkGetPhysicalDeviceImageFormatProperties2(lent.physicalDevice, &info, &image) == VK_SUCCESS
                    && (memory.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT))
                    result.emplace_back(entry.drmFormatModifier, entry.drmFormatModifierPlaneCount);
            }
            return result;
        }
        /// Those of `accepted` that this device exports, tiled ones first.
        [[nodiscard]] std::vector<DmabufFormat> exportable(const std::vector<DmabufFormat>& accepted) {
            std::vector<DmabufFormat> result;
            for (const auto fourcc : fourccs())
                for (const auto& [modifier, planes] : modifiers())
                    if (std::ranges::find(accepted, DmabufFormat{fourcc, modifier}) != accepted.end())
                        result.push_back({fourcc, modifier});
            std::ranges::stable_partition(result, [](const DmabufFormat& format) {
                return format.modifier != 0;  // DRM_FORMAT_MOD_LINEAR last
            });
            return result;
        }

        [[nodiscard]] std::expected<std::shared_ptr<Exported>, std::string> makeImage(const DmabufFormat& format, std::uint32_t width, std::uint32_t height) {
            const auto refused = [](const char* what) {
                return std::unexpected(std::string(what));
            };
            const auto known = std::ranges::find(modifiers(), format.modifier, &std::pair<std::uint64_t, std::uint32_t>::first);
            if (known == modifiers().end())
                return refused("the device does not export the format of the host");
            // Destroyed by its owner when it is not returned; the descriptor by its last reader.
            const auto made = std::shared_ptr<Exported>(new Exported, [this](Exported* image) {
                destroyImage(*image);
                delete image;
            });
            auto       list = structure<VkImageDrmFormatModifierListCreateInfoEXT>(VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT);
            list.drmFormatModifierCount = 1;
            list.pDrmFormatModifiers    = &format.modifier;
            auto external               = structure<VkExternalMemoryImageCreateInfo>(VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
            external.pNext              = &list;
            external.handleTypes        = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
            auto info                   = structure<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
            info.pNext                  = &external;
            info.imageType              = VK_IMAGE_TYPE_2D;
            info.format                 = exportFormat();
            info.extent                 = {width, height, 1};
            info.mipLevels              = 1;
            info.arrayLayers            = 1;
            info.samples                = VK_SAMPLE_COUNT_1_BIT;
            info.tiling                 = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
            info.usage                  = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            info.sharingMode            = VK_SHARING_MODE_EXCLUSIVE;
            if (vk.vkCreateImage(lent.device, &info, nullptr, &made->handle) != VK_SUCCESS) {
                made->handle = nullptr;
                return refused("vkCreateImage refused an image to export");
            }
            VkMemoryRequirements needs{};
            vk.vkGetImageMemoryRequirements(lent.device, made->handle, &needs);
            auto dedicated           = structure<VkMemoryDedicatedAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
            dedicated.image          = made->handle;
            auto exported            = structure<VkExportMemoryAllocateInfo>(VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO);
            exported.pNext           = &dedicated;
            exported.handleTypes     = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
            auto allocate            = structure<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
            allocate.pNext           = &exported;
            allocate.allocationSize  = needs.size;
            allocate.memoryTypeIndex = memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (allocate.memoryTypeIndex == VK_MAX_MEMORY_TYPES)
                allocate.memoryTypeIndex = memoryType(needs.memoryTypeBits, 0);
            if (allocate.memoryTypeIndex == VK_MAX_MEMORY_TYPES || vk.vkAllocateMemory(lent.device, &allocate, nullptr, &made->memory) != VK_SUCCESS) {
                made->memory = nullptr;
                return refused("the memory of an image to export could not be allocated");
            }
            int  descriptor = -1;
            auto get        = structure<VkMemoryGetFdInfoKHR>(VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR);
            get.memory      = made->memory;
            get.handleType  = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
            if (vk.vkBindImageMemory(lent.device, made->handle, made->memory, 0) != VK_SUCCESS
                || vk.vkGetMemoryFdKHR(lent.device, &get, &descriptor) != VK_SUCCESS || descriptor < 0)
                return refused("the DMA-BUF of an image could not be exported");
            made->held        = std::make_shared<Held>(descriptor);
            made->description = {.width = width, .height = height, .fourcc = format.fourcc, .modifier = format.modifier, .planes = {}, .premultiplied = true};
            for (std::uint32_t plane = 0; plane < known->second; ++plane) {
                const VkImageSubresource where{static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << plane), 0, 0};
                VkSubresourceLayout      layout{};
                vk.vkGetImageSubresourceLayout(lent.device, made->handle, &where, &layout);
                made->description.planes.push_back({descriptor, static_cast<std::uint32_t>(layout.offset), static_cast<std::uint32_t>(layout.rowPitch)});
            }
            return made;
        }
        void destroyImage(Exported& image) {
            if (image.handle)
                vk.vkDestroyImage(lent.device, image.handle, nullptr);
            if (image.memory)
                vk.vkFreeMemory(lent.device, image.memory, nullptr);
            image.handle = nullptr;
            image.memory = nullptr;
        }
        void destroyTarget() {
            ring.clear();  // no command is in flight; what the host still reads lives by its descriptor
        }

        /// The image goes to the compositor, which is not of this Vulkan.
        void handOver(VkCommandBuffer commands, VkImage image) {
            const bool foreign       = enabled(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
            auto       info          = structure<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
            info.srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
            info.oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            info.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
            info.srcQueueFamilyIndex = foreign ? lent.queueFamily : VK_QUEUE_FAMILY_IGNORED;
            info.dstQueueFamilyIndex = foreign ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_IGNORED;
            info.image               = image;
            info.subresourceRange    = whole;
            vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &info);
        }

        /// Submits and waits, for a proof and not for a frame. Under `gpu`.
        [[nodiscard]] bool runNow(const std::function<void(VkCommandBuffer)>& record) {
            const auto slot = std::ranges::find(slots, false, &Slot::busy);
            if (slot == slots.end())
                return false;
            begin(*slot);
            record(slot->commands);
            if (end(*slot, {}, nullptr) != VK_SUCCESS)
                return false;
            const auto waited = vk.vkWaitForFences(lent.device, 1, &slot->fence, VK_TRUE, ~0ULL);  // signaled, or the device is lost
            slot->busy        = false;
            return waited == VK_SUCCESS;
        }

        /// An image that neither the host nor a command uses, of this size and format; null when the host holds them all.
        [[nodiscard]] std::expected<std::shared_ptr<Exported>, std::string> freeImage(const DmabufFormat& format, std::uint32_t width, std::uint32_t height) {
            const auto fits = [&](const std::shared_ptr<Exported>& image) {
                const auto& is = image->description;
                return is.width == width && is.height == height && is.fourcc == format.fourcc && is.modifier == format.modifier;
            };
            std::erase_if(ring, [&](const std::shared_ptr<Exported>& image) {
                return !image->writing && !fits(image);
            });
            for (const auto& image : ring)
                if (!image->writing && !image->held->inUse && fits(image))
                    return image;
            if (ring.size() >= slots.size() + 5)  // the one shown, those of the renderer, those on their way
                return std::shared_ptr<Exported>{};
            auto made = makeImage(format, width, height);
            if (made)
                ring.push_back(*made);
            return made;
        }

        /// A mapped buffer for the pixels of a frame that the host copies: in cached memory, which the CPU reads fast.
        [[nodiscard]] bool makeBuffer(Slot& slot, VkDeviceSize bytes) {
            if (slot.buffer && slot.capacity >= bytes)
                return true;
            destroyBuffer(slot);
            auto info        = structure<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
            info.size        = bytes;
            info.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (vk.vkCreateBuffer(lent.device, &info, nullptr, &slot.buffer) != VK_SUCCESS) {
                slot.buffer = nullptr;
                return false;
            }
            VkMemoryRequirements needs{};
            vk.vkGetBufferMemoryRequirements(lent.device, slot.buffer, &needs);
            VkMemoryPropertyFlags found = 0;
            auto                  type  = memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, &found);
            if (type == VK_MAX_MEMORY_TYPES)
                type = memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &found);
            auto allocate            = structure<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
            allocate.allocationSize  = needs.size;
            allocate.memoryTypeIndex = type;
            if (type == VK_MAX_MEMORY_TYPES || vk.vkAllocateMemory(lent.device, &allocate, nullptr, &slot.memory) != VK_SUCCESS) {
                slot.memory = nullptr;
                destroyBuffer(slot);
                return false;
            }
            if (vk.vkBindBufferMemory(lent.device, slot.buffer, slot.memory, 0) != VK_SUCCESS
                || vk.vkMapMemory(lent.device, slot.memory, 0, VK_WHOLE_SIZE, 0, &slot.mapped) != VK_SUCCESS) {
                destroyBuffer(slot);
                return false;
            }
            slot.capacity = bytes;
            slot.coherent = (found & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
            return true;
        }

        [[nodiscard]] std::expected<void, NotPresented> toSink(Pending& frame, const Source& source, std::unique_lock<std::mutex>& lock) {
            auto&      slot   = slots[frame.slot];
            const bool copied = copies;
            if (copied) {
                if (!makeBuffer(slot, static_cast<VkDeviceSize>(source.width) * source.height * 4))
                    return std::unexpected(failure("the buffer of a frame copied by the CPU could not be made"));
            } else {
                if (const auto why = exportRefusal(); !why.empty())
                    return std::unexpected(failure(why + "; or say with presentAs() that the session was given cpuImageCopy"));
                const auto* host    = static_cast<const ImageSink*>(frame.lease.native());
                const auto  formats = host ? exportable(host->dmabufFormats()) : std::vector<DmabufFormat>{};
                if (formats.empty())
                    return std::unexpected(failure("the host imports none of the images of this presenter: prove one with importProbe(), or say with "
                                                   "presentAs() that the session was given cpuImageCopy"));
                // The host releases an image once it shows a later one: a short wait, then the frame is dropped.
                const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
                while (!frame.image) {
                    auto found = freeImage(formats.front(), source.width, source.height);
                    if (!found)
                        return std::unexpected(failure(found.error()));
                    if ((frame.image = std::move(*found)))
                        break;
                    lock.unlock();
                    {
                        std::unique_lock waiting{state->mutex};
                        if (!state->stopped)
                            state->changed.wait_until(waiting, std::min(limit, std::chrono::steady_clock::now() + std::chrono::milliseconds(5)));
                    }
                    lock.lock();
                    if (stopping() || std::chrono::steady_clock::now() >= limit)
                        return std::unexpected(dropped("the host still reads every image"));
                }
            }
            begin(slot);
            take(slot.commands, source);
            if (frame.image) {
                // A reused image was released to the foreign queue and is not acquired back: its content is not needed, the transition from
                // UNDEFINED discards it and the copy rewrites all of it. The specification asks to skip the transfer of ownership then
                // (Synchronization, "Queue Family Ownership Transfer": "should be skipped").
                barrier(slot.commands, frame.image->handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
                copy(slot.commands, source, frame.image->handle, source.width, source.height);
                handOver(slot.commands, frame.image->handle);
            } else {
                const VkExtent3D extent{source.width, source.height, 1};
                if (source.image) {
                    const VkBufferImageCopy region{0, 0, 0, layers, {}, extent};
                    vk.vkCmdCopyImageToBuffer(slot.commands, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.buffer, 1, &region);
                } else {
                    std::vector<VkBufferCopy> rows(source.row == source.width ? 1U : source.height);
                    for (std::size_t row = 0; row < rows.size(); ++row)
                        rows[row] = {source.offset + row * source.row * 4,
                                     row * source.width * 4,
                                     static_cast<VkDeviceSize>(source.width) * 4 * (rows.size() == 1 ? source.height : 1U)};
                    vk.vkCmdCopyBuffer(slot.commands, source.buffer, slot.buffer, static_cast<std::uint32_t>(rows.size()), rows.data());
                }
                barrier(slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
            }
            giveBack(slot.commands, source);
            std::vector<VkSemaphore> waits;
            if (source.ready)
                waits.push_back(source.ready);
            if (const auto sent = end(slot, waits, nullptr); sent != VK_SUCCESS)
                return std::unexpected(failure("the copy of the frame could not be submitted (" + std::to_string(sent) + ")"));
            if (frame.image)
                frame.image->writing = true;
            return {};
        }
#endif

        const VulkanDevice  lent;
        const Options       options;
        detail::VulkanApi   vk;
        VkQueueFlags        flags{0};
        std::mutex          gpu;
        VkCommandPool       pool{nullptr};
        std::vector<Slot>   slots;
        std::deque<Pending> queued;            // under `state->mutex`
        bool                finishing{false};  // under `state->mutex`
        Lease               kept;              // of the thread of the presenter
#if WEBFRONT_VK_SWAPCHAIN
        Window                   window{nullptr};
        Generation               generation{0};
        VkSurfaceKHR             surface{nullptr};
        VkSwapchainKHR           swapchain{nullptr};
        VkExtent2D               extent{};
        std::vector<VkImage>     images;
        std::vector<VkSemaphore> drawn;  // one for each image: its copy is done
        bool                     stale{false};
        bool                     lost{false};
        bool                     scales{false};
        VkFilter                 filter{VK_FILTER_NEAREST};
#else
        std::vector<std::shared_ptr<Exported>>                              ring;
        std::optional<std::vector<std::pair<std::uint64_t, std::uint32_t>>> exports;
#endif
        std::thread worker;
    };

    explicit VulkanPresenter(std::shared_ptr<Core> value) : core(std::move(value)) { }

    std::shared_ptr<Core> core;
};

}  // namespace webfront::graphics

#undef WEBFRONT_VK_SWAPCHAIN
