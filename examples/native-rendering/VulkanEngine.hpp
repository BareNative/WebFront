// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The Vulkan engine of the example on Windows: the Boing Ball of a frame presented through a swapchain made on the HWND the adapter lends.
// Thread: worker-safe | Alloc: unrestricted
// LLM: Vulkan loaded from vulkan-1.dll at run time (headers only, nothing linked); a compute shader ray traces, or the CPU when asked; done() runs when the
// fence signaled

// What this engine does on the GPU, and what it does not (docs/NATIVE_RENDERING_WINDOWS.md):
//  - the frame's pixels are ray traced at the size of the surface, by a compute shader (BoingScene.comp, as SPIR-V) into a buffer of
//    the GPU (`Shading::gpu`), or on the CPU as in the host-loop example (`boing::pixel`, `Shading::cpu`);
//  - they are copied into the image the swapchain gave by a transfer command of the engine's own queue, which then presents it.
// So the instance, the device, the surface of the HWND, the swapchain, the images, the synchronization and the presentation are Vulkan's
// and the engine's, with no pixel through the bridge. The engine never changes path by itself: a pipeline the device refuses fails its
// frames with the reason. `done` runs when the fence of the command
// signaled, which is when the image no longer needs the window from this engine. The swapchain and the surface of a window are
// destroyed, after the device went idle, when the engine is given another window, at `retire()` and at destruction: never while a
// frame still uses them. A presentation counts as "presented" when the swapchain accepted it, which is not a frame seen on a screen.

#pragma once

#include "Engine.hpp"
#include "SceneControls.hpp"

#if defined(_WIN32) && defined(WEBFRONT_VULKAN_ENGINE)

    #include "../../include/webfront/frontend/Win32Dpi.hpp"
    #include "../../include/webfront/system/WindowsCompat.hpp"
    #include "BoingShaderSpirv.hpp"
    #include "FrameMarker.hpp"

    #include <algorithm>
    #include <array>
    #include <atomic>
    #include <chrono>
    #include <condition_variable>
    #include <cstdint>
    #include <cstring>
    #include <expected>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <string>
    #include <thread>
    #include <vector>

    #define VK_NO_PROTOTYPES
    #define VK_USE_PLATFORM_WIN32_KHR
    #include <vulkan/vulkan.h>

namespace nativerender {

namespace vulkan {

// The functions the engine calls, loaded by name. The X-lists keep the table, the loader and the checks in one place.
    #define WF_VK_INSTANCE_FUNCTIONS(X)                                                                                                                        \
        X(vkDestroyInstance)                                                                                                                                   \
        X(vkEnumeratePhysicalDevices)                                                                                                                          \
        X(vkGetPhysicalDeviceProperties)                                                                                                                       \
        X(vkGetPhysicalDeviceQueueFamilyProperties)                                                                                                            \
        X(vkGetPhysicalDeviceMemoryProperties)                                                                                                                 \
        X(vkEnumerateDeviceExtensionProperties)                                                                                                                \
        X(vkCreateDevice)                                                                                                                                      \
        X(vkGetDeviceProcAddr)                                                                                                                                 \
        X(vkDestroySurfaceKHR)                                                                                                                                 \
        X(vkGetPhysicalDeviceSurfaceSupportKHR)                                                                                                                \
        X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)                                                                                                           \
        X(vkGetPhysicalDeviceSurfaceFormatsKHR)                                                                                                                \
        X(vkGetPhysicalDeviceSurfacePresentModesKHR)                                                                                                           \
        X(vkCreateWin32SurfaceKHR)                                                                                                                             \
        X(vkGetPhysicalDeviceWin32PresentationSupportKHR)

    #define WF_VK_DEVICE_FUNCTIONS(X)                                                                                                                          \
        X(vkDestroyDevice)                                                                                                                                     \
        X(vkGetDeviceQueue)                                                                                                                                    \
        X(vkDeviceWaitIdle)                                                                                                                                    \
        X(vkCreateSwapchainKHR)                                                                                                                                \
        X(vkDestroySwapchainKHR)                                                                                                                               \
        X(vkGetSwapchainImagesKHR)                                                                                                                             \
        X(vkAcquireNextImageKHR)                                                                                                                               \
        X(vkQueuePresentKHR)                                                                                                                                   \
        X(vkQueueSubmit)                                                                                                                                       \
        X(vkQueueWaitIdle)                                                                                                                                     \
        X(vkCreateCommandPool)                                                                                                                                 \
        X(vkDestroyCommandPool)                                                                                                                                \
        X(vkAllocateCommandBuffers)                                                                                                                            \
        X(vkResetCommandBuffer)                                                                                                                                \
        X(vkBeginCommandBuffer)                                                                                                                                \
        X(vkEndCommandBuffer)                                                                                                                                  \
        X(vkCmdPipelineBarrier)                                                                                                                                \
        X(vkCmdCopyBufferToImage)                                                                                                                              \
        X(vkCmdWaitEvents)                                                                                                                                     \
        X(vkCreateFence)                                                                                                                                       \
        X(vkDestroyFence)                                                                                                                                      \
        X(vkWaitForFences)                                                                                                                                     \
        X(vkResetFences)                                                                                                                                       \
        X(vkCreateSemaphore)                                                                                                                                   \
        X(vkDestroySemaphore)                                                                                                                                  \
        X(vkCreateEvent)                                                                                                                                       \
        X(vkDestroyEvent)                                                                                                                                      \
        X(vkSetEvent)                                                                                                                                          \
        X(vkResetEvent)                                                                                                                                        \
        X(vkCreateBuffer)                                                                                                                                      \
        X(vkDestroyBuffer)                                                                                                                                     \
        X(vkGetBufferMemoryRequirements)                                                                                                                       \
        X(vkAllocateMemory)                                                                                                                                    \
        X(vkFreeMemory)                                                                                                                                        \
        X(vkBindBufferMemory)                                                                                                                                  \
        X(vkMapMemory)                                                                                                                                         \
        X(vkUnmapMemory)                                                                                                                                       \
        X(vkCreateShaderModule)                                                                                                                                \
        X(vkDestroyShaderModule)                                                                                                                               \
        X(vkCreateDescriptorSetLayout)                                                                                                                         \
        X(vkDestroyDescriptorSetLayout)                                                                                                                        \
        X(vkCreatePipelineLayout)                                                                                                                              \
        X(vkDestroyPipelineLayout)                                                                                                                             \
        X(vkCreateComputePipelines)                                                                                                                            \
        X(vkDestroyPipeline)                                                                                                                                   \
        X(vkCreateDescriptorPool)                                                                                                                              \
        X(vkDestroyDescriptorPool)                                                                                                                             \
        X(vkAllocateDescriptorSets)                                                                                                                            \
        X(vkUpdateDescriptorSets)                                                                                                                              \
        X(vkCmdBindPipeline)                                                                                                                                   \
        X(vkCmdBindDescriptorSets)                                                                                                                             \
        X(vkCmdPushConstants)                                                                                                                                  \
        X(vkCmdDispatch)                                                                                                                                       \
        X(vkCreateQueryPool)                                                                                                                                   \
        X(vkDestroyQueryPool)                                                                                                                                  \
        X(vkCmdResetQueryPool)                                                                                                                                 \
        X(vkCmdWriteTimestamp)                                                                                                                                 \
        X(vkCmdFillBuffer)                                                                                                                                     \
        X(vkGetQueryPoolResults)

/// @brief The loader of Vulkan on this machine, or why there is none.
struct Loader {
    HMODULE                        module{nullptr};
    PFN_vkGetInstanceProcAddr      getInstanceProcAddr{nullptr};
    PFN_vkCreateInstance           createInstance{nullptr};
    PFN_vkEnumerateInstanceVersion enumerateVersion{nullptr};
    std::string                    why;

    static const Loader& get() {
        static const Loader loader = [] {
            Loader result;
            result.module = LoadLibraryW(L"vulkan-1.dll");
            if (!result.module) {
                result.why = "vulkan-1.dll is not installed: no Vulkan loader on this machine";
                return result;
            }
            result.getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                reinterpret_cast<void*>(GetProcAddress(result.module, "vkGetInstanceProcAddr")));
            if (!result.getInstanceProcAddr) {
                result.why = "vulkan-1.dll has no vkGetInstanceProcAddr";
                return result;
            }
            result.createInstance = reinterpret_cast<PFN_vkCreateInstance>(result.getInstanceProcAddr(nullptr, "vkCreateInstance"));
            if (!result.createInstance)
                result.why = "the Vulkan loader cannot create an instance";
            return result;
        }();
        return loader;
    }
};

/// Whether this machine has a Vulkan loader and a device that can present to a window; the reason when it has not. Makes and destroys an instance.
inline std::string unavailableReason();

}  // namespace vulkan

/// @brief Presents the scene into a swapchain made on the HWND it is lent (`SurfaceKind::win32Window`): the `target` of `submit()`.
class VulkanEngine final : public TargetEngine {
public:
    /// Where the pixels of a frame are ray traced.
    enum class Shading : std::uint8_t { gpu, cpu };

    struct Options {
        Shading  shading{Shading::gpu};
        unsigned threads{std::max(1U, std::thread::hardware_concurrency())};  ///< For the CPU ray tracing of a frame.
        unsigned maxInFlight{2};                                              ///< Frames whose fence has not signaled.
        /// Draws, at the top left of each frame, `frameMarkerWidth` x `frameMarkerHeight` pixels that spell its sequence: what a
        /// capture of the desktop reads to say which frame the display shows (DesktopCapture.hpp). A measured run only.
        bool marker{false};
        /// Told how long the GPU ran the command buffer of a completed frame (timestamps at its start and end), on a thread of the engine.
        std::function<void(std::uint64_t sequence, double gpuSeconds)> timed{};
    };

    VulkanEngine() : VulkanEngine(Options{}) { }
    explicit VulkanEngine(Options options) : settings(options), shared(std::make_shared<Shared>()) {
        if (settings.maxInFlight < 1)
            settings.maxInFlight = 1;
        if (settings.maxInFlight > slots.size())
            settings.maxInFlight = static_cast<unsigned>(slots.size());
    }
    VulkanEngine(const VulkanEngine&)            = delete;
    VulkanEngine& operator=(const VulkanEngine&) = delete;
    ~VulkanEngine() override {
        interrupt();
        releaseFrames();
        {
            std::unique_lock lock{shared->mutex};
            shared->changed.wait_for(lock, std::chrono::seconds(5), [&] {
                return shared->inFlightFrames == 0;
            });
            shared->stopWaiter = true;
        }
        shared->changed.notify_all();
        if (waiter.joinable())
            waiter.join();
        destroyAll();
    }

    /// The pixels the compute shader draws for `frame` (B, G, R, A in memory order), read back: to compare it with the reference.
    /// Needs no window. Not while frames are submitted: it uses the pipeline of the engine.
    [[nodiscard]] std::expected<std::vector<std::uint32_t>, std::string> renderToMemory(const Frame& frame) {
        const std::scoped_lock lock{gpu};
        const auto             failed = [&](std::string why = {}) {
            return std::unexpected(why.empty() ? lastFailure() : std::move(why));
        };
        if (!ensureDevice() || !ensurePipeline())
            return failed();
        const auto width  = static_cast<std::uint32_t>(std::max(0, frame.ball.width));
        const auto height = static_cast<std::uint32_t>(std::max(0, frame.ball.height));
        auto&      slot   = slots[0];
        const auto bytes  = static_cast<VkDeviceSize>(width) * height * 4;
        if (bytes == 0 || !makeBuffer(slot, bytes, true))
            return failed("the buffer of the frame could not be made");
        vkResetFences(device, 1, &slot.fence);
        vkResetCommandBuffer(slot.commands, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(slot.commands, &begin);
        draw(slot, frame, width, height);
        shaderWrites(slot.commands, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        vkEndCommandBuffer(slot.commands);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers    = &slot.commands;
        if (vkQueueSubmit(queue, 1, &submit, slot.fence) != VK_SUCCESS)
            return failed("vkQueueSubmit failed");
        if (vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 10'000'000'000ULL) != VK_SUCCESS) {
            vkDeviceWaitIdle(device);  // nothing of a command still in flight may be reused
            return failed("the command of the engine did not complete");
        }
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
        std::memcpy(pixels.data(), slot.mapped, pixels.size() * sizeof(std::uint32_t));
        return pixels;
    }

    void submit(const Frame& frame, void* target, std::function<void()> done) override {
        {
            std::unique_lock lock{shared->mutex};
            shared->changed.wait(lock, [&] {
                return shared->interrupted || shared->inFlightFrames < settings.maxInFlight;
            });
            if (shared->interrupted) {
                lock.unlock();
                done();
                return;
            }
            ++shared->inFlightFrames;
        }
        bool cancelled = false;
        // The thread that presents asks the window its size: it must see pixels, whatever the display's scale (#1170).
        const webfront::frontend::win32surface::DpiScope dpi;
        if (!present(frame, static_cast<HWND>(target), done, cancelled))
            finish(false, std::move(done), cancelled);  // a cancelled frame is neither shown nor a failure
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{shared->mutex};
            shared->interrupted = true;
        }
        shared->changed.notify_all();
    }

    /// Makes the instance and the device now, so that a machine without a Vulkan driver is known before the first frame: empty when
    /// the engine can present, else the reason.
    [[nodiscard]] std::string probe() {
        const std::scoped_lock lock{gpu};
        if (ensureDevice())
            return {};
        return lastFailure();
    }
    /// Destroys the swapchain and the surface of the window the engine presented into, once the device is idle: what an application does
    /// when its window is about to go. Never needed between frames of the same window.
    void retire() {
        const std::scoped_lock lock{gpu};
        if (device)
            vkDeviceWaitIdle(device);
        destroySwapchain();
    }
    /// Frames submitted from now on wait on the GPU, in their command buffer, until `releaseFrames()` sets the event they wait for: a
    /// command in flight that a test or a diagnostic holds as long as it needs.
    void holdFrames() {
        {
            const std::scoped_lock lock{shared->mutex};
            gated = true;
        }
        const std::scoped_lock lock{gpu};
        if (!ensureDevice())
            return;
        if (!gate)
            gate = makeEvent();
        else
            vkResetEvent(device, gate);
    }
    void releaseFrames() {
        {
            const std::scoped_lock lock{shared->mutex};
            gated = false;
        }
        // Not under `gpu`: the thread that waits for the queue to go idle holds it while a held frame waits for this very event. `device` and
        // `gate` are set before any frame can be held, and only destroyed with the engine.
        if (device && gate)
            vkSetEvent(device, gate);
    }
    /// Frames the swapchain accepted for presentation (not frames seen on a screen), frames whose fence signaled, and frames that did not
    /// reach the GPU (no surface, no size) or ended with an error.
    [[nodiscard]] std::uint64_t presentedFrames() const noexcept {
        return shared->presented.load();
    }
    [[nodiscard]] std::uint64_t completedFrames() const noexcept {
        return shared->completed.load();
    }
    [[nodiscard]] std::uint64_t failedFrames() const noexcept {
        return shared->failed.load();
    }
    [[nodiscard]] std::uint64_t swapchainsMade() const noexcept {
        return shared->swapchains.load();
    }
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->failure;
    }
    /// Whether the device the engine uses computes on the processor; false before the first frame.
    [[nodiscard]] bool softwareDevice() const noexcept {
        return shared->software.load();
    }
    /// The name of the physical device the engine uses, empty before the first frame.
    [[nodiscard]] std::string deviceName() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->device;
    }

private:
    struct Shared {
        mutable std::mutex         mutex;
        std::condition_variable    changed;
        unsigned                   inFlightFrames{0};
        bool                       interrupted{false};
        bool                       stopWaiter{false};
        std::string                failure;
        std::string                device;
        std::atomic<std::uint64_t> presented{0};
        std::atomic<std::uint64_t> completed{0};
        std::atomic<std::uint64_t> failed{0};
        std::atomic<std::uint64_t> swapchains{0};
        std::atomic<bool>          software{false};
        void                       fail(std::string why) {
            const std::scoped_lock lock{mutex};
            failure = std::move(why);
        }
    };
    /// One frame in flight: its command, its fence, and the buffer the pixels are copied from.
    struct Slot {
        VkCommandBuffer commands{nullptr};
        VkFence         fence{nullptr};
        VkSemaphore     acquired{nullptr};
        VkBuffer        buffer{nullptr};
        VkDeviceMemory  memory{nullptr};
        VkDeviceSize    capacity{0};
        void*           mapped{nullptr};
        bool            host{false};  ///< The memory of the buffer is mapped for the CPU.
        VkDescriptorSet set{nullptr};
        bool            busy{false};
    };
    struct Pending {
        std::size_t           slot;
        std::uint64_t         sequence;
        std::function<void()> done;
    };

    void finish(bool ok, const std::function<void()>& done, bool cancelled = false) {
        if (!cancelled)
            ++(ok ? shared->completed : shared->failed);
        {
            const std::scoped_lock lock{shared->mutex};
            --shared->inFlightFrames;
        }
        shared->changed.notify_all();
        done();
    }

    /// The CPU part: the pixels of the frame at the size of the surface, in the byte order of the swapchain format. False when the
    /// engine was interrupted meanwhile (the frame is then dropped).
    bool render(const Frame& frame, int width, int height, std::uint32_t* pixels, bool swapRedBlue) const {
        boing::Scene scene = frame.ball;
        scene.width        = width;
        scene.height       = height;
        scene.samples      = 1;
        std::atomic<int> nextRow{0};
        const auto       rows = [&] {
            for (int y = nextRow++; y < height && !stopping(); y = nextRow++)
                for (int x = 0; x < width; ++x) {
                    const std::uint32_t rgba                                                                            = boing::pixel(scene, x, y);
                    pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = swapRedBlue
                                                                                                                              ? (rgba & 0xFF00FF00U)
                                                                                                                                    | ((rgba & 0xFFU) << 16)
                                                                                                                                    | ((rgba >> 16) & 0xFFU)
                                                                                                                              : rgba;
                }
        };
        for (std::uint32_t pass = 0; pass < std::max(1U, frame.passes); ++pass) {
            nextRow = 0;
            std::vector<std::jthread> workers;
            for (unsigned worker = 1; worker < std::max(1U, settings.threads); ++worker)
                workers.emplace_back(rows);
            rows();
            if (stopping())
                return false;
        }
        return true;
    }
    bool stopping() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->interrupted;
    }

    // ---- Vulkan objects ----

    #define WF_VK_DECLARE(name) PFN_##name name{nullptr};
    WF_VK_INSTANCE_FUNCTIONS(WF_VK_DECLARE)
    WF_VK_DEVICE_FUNCTIONS(WF_VK_DECLARE)
    #undef WF_VK_DECLARE

    bool ensureDevice() {
        if (device)
            return true;
        const auto& loader = vulkan::Loader::get();
        if (!loader.createInstance) {
            shared->fail(loader.why);
            return false;
        }
        const char*       extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.pApplicationName = "WebFront native rendering";
        application.apiVersion       = VK_API_VERSION_1_0;
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo        = &application;
        instanceInfo.enabledExtensionCount   = 2;
        instanceInfo.ppEnabledExtensionNames = extensions;
        if (const auto made = loader.createInstance(&instanceInfo, nullptr, &instance); made != VK_SUCCESS) {
            shared->fail("vkCreateInstance failed (" + std::to_string(made) + "): no Vulkan driver, or no VK_KHR_win32_surface");
            return false;
        }
    #define WF_VK_LOAD_INSTANCE(name) name = reinterpret_cast<PFN_##name>(loader.getInstanceProcAddr(instance, #name));
        WF_VK_INSTANCE_FUNCTIONS(WF_VK_LOAD_INSTANCE)
    #undef WF_VK_LOAD_INSTANCE
        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        int best = -1;
        for (const auto candidate : devices) {
            std::uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
            std::vector<VkQueueFamilyProperties> properties(families);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, properties.data());
            std::uint32_t extensionCount = 0;
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, nullptr);
            std::vector<VkExtensionProperties> available(extensionCount);
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, available.data());
            const bool swapchainAvailable = std::ranges::any_of(available, [](const VkExtensionProperties& property) {
                return std::strcmp(property.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
            });
            if (!swapchainAvailable)
                continue;
            for (std::uint32_t family = 0; family < families; ++family) {
                const VkQueueFlags wanted = settings.shading == Shading::gpu ? VkQueueFlags{VK_QUEUE_COMPUTE_BIT}
                                                                             : VkQueueFlags{VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT};
                if (!(properties[family].queueFlags & wanted) || !vkGetPhysicalDeviceWin32PresentationSupportKHR(candidate, family))
                    continue;
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(candidate, &props);
                // A discrete GPU first, whatever order the loader lists them in.
                const int rank = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                                 : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                                              : 1;
                if (rank > best) {
                    best        = rank;
                    physical    = candidate;
                    queueFamily = family;
                    const std::scoped_lock lock{shared->mutex};
                    shared->device = props.deviceName;
                    shared->software.store(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU);
                }
                break;
            }
        }
        if (!physical) {
            shared->fail("no Vulkan device can present to a window of this machine");
            return false;
        }
        const float             priority = 1.0F;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex            = queueFamily;
        queueInfo.queueCount                  = 1;
        queueInfo.pQueuePriorities            = &priority;
        const char*        deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount    = 1;
        deviceInfo.pQueueCreateInfos       = &queueInfo;
        deviceInfo.enabledExtensionCount   = 1;
        deviceInfo.ppEnabledExtensionNames = deviceExtensions;
        if (const auto made = vkCreateDevice(physical, &deviceInfo, nullptr, &device); made != VK_SUCCESS) {
            shared->fail("vkCreateDevice failed (" + std::to_string(made) + ")");
            device = nullptr;
            return false;
        }
    #define WF_VK_LOAD_DEVICE(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));
        WF_VK_DEVICE_FUNCTIONS(WF_VK_LOAD_DEVICE)
    #undef WF_VK_LOAD_DEVICE
        vkGetDeviceQueue(device, queueFamily, 0, &queue);
        if (settings.timed)
            makeTimestamps();
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = queueFamily;
        if (vkCreateCommandPool(device, &poolInfo, nullptr, &pool) != VK_SUCCESS) {
            shared->fail("vkCreateCommandPool failed");
            return false;
        }
        for (std::size_t index = 0; index < settings.maxInFlight; ++index) {
            auto&                       slot = slots[index];
            VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocate.commandPool        = pool;
            allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1;
            VkFenceCreateInfo     fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            if (vkAllocateCommandBuffers(device, &allocate, &slot.commands) != VK_SUCCESS || vkCreateFence(device, &fence, nullptr, &slot.fence) != VK_SUCCESS
                || vkCreateSemaphore(device, &semaphore, nullptr, &slot.acquired) != VK_SUCCESS) {
                shared->fail("the frame resources could not be made");
                return false;
            }
        }
        return true;
    }

    /// The pipeline of BoingScene.comp and a descriptor set for each slot. Under `gpu`; nothing is left half made.
    bool ensurePipeline() {
        if (pipeline)
            return true;
        const auto refuse = [&](const char* what) {
            destroyPipeline();
            shared->fail(what);
            return false;
        };
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo    setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = 1;
        setInfo.pBindings    = &binding;
        if (vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout) != VK_SUCCESS)
            return refuse("the descriptor set layout of the compute shader could not be made");
        const VkPushConstantRange  constants{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount         = 1;
        layoutInfo.pSetLayouts            = &setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges    = &constants;
        if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS)
            return refuse("the pipeline layout of the compute shader could not be made");
        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = sizeof(shaders::boingScene);
        moduleInfo.pCode    = shaders::boingScene;
        VkShaderModule code = nullptr;
        if (vkCreateShaderModule(device, &moduleInfo, nullptr, &code) != VK_SUCCESS)
            return refuse("the device refused the compute shader");
        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.stage        = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipelineInfo.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = code;
        pipelineInfo.stage.pName  = "main";
        pipelineInfo.layout       = pipelineLayout;
        const auto made           = vkCreateComputePipelines(device, nullptr, 1, &pipelineInfo, nullptr, &pipeline);
        vkDestroyShaderModule(device, code, nullptr);
        if (made != VK_SUCCESS) {
            pipeline = nullptr;
            return refuse("the device gave no compute pipeline");
        }
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(settings.maxInFlight)};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets       = size.descriptorCount;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes    = &size;
        if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptors) != VK_SUCCESS)
            return refuse("the descriptor pool of the compute shader could not be made");
        for (std::size_t index = 0; index < settings.maxInFlight; ++index) {
            VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocate.descriptorPool     = descriptors;
            allocate.descriptorSetCount = 1;
            allocate.pSetLayouts        = &setLayout;
            if (vkAllocateDescriptorSets(device, &allocate, &slots[index].set) != VK_SUCCESS)
                return refuse("the descriptor sets of the compute shader could not be made");
        }
        return true;
    }
    void destroyPipeline() {
        if (descriptors)
            vkDestroyDescriptorPool(device, descriptors, nullptr);  // the sets go with it
        if (pipeline)
            vkDestroyPipeline(device, pipeline, nullptr);
        if (pipelineLayout)
            vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        if (setLayout)
            vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
        descriptors    = nullptr;
        pipeline       = nullptr;
        pipelineLayout = nullptr;
        setLayout      = nullptr;
        for (auto& slot : slots)
            slot.set = nullptr;
    }

    /// The push constants of BoingScene.comp.
    struct Constants {
        std::array<float, 4>         ball;
        std::array<float, 4>         light;
        std::array<std::uint32_t, 4> size;
    };

    /// Records the shader, once for each pass of the load: the last one is the image.
    void draw(const Slot& slot, const Frame& frame, std::uint32_t width, std::uint32_t height) {
        const auto&     scene = frame.ball;
        const Constants constants{
            { scene.ball.x,  scene.ball.y,                            scene.ball.z, scene.spinCos},
            {scene.light.x, scene.light.y,                           scene.light.z, scene.spinSin},
            {        width,        height, static_cast<std::uint32_t>(scene.glass),             0}
        };
        vkCmdBindPipeline(slot.commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(slot.commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &slot.set, 0, nullptr);
        vkCmdPushConstants(slot.commands, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
        for (std::uint32_t pass = 0; pass < std::max(1U, frame.passes); ++pass) {
            if (pass > 0)
                shaderWrites(slot.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
            vkCmdDispatch(slot.commands, (width + 7) / 8, (height + 7) / 8, 1);
        }
    }
    /// Writes the marker of `sequence` over the top left of the frame in the buffer of the slot.
    void mark(const Slot& slot, std::uint64_t sequence, std::uint32_t width, bool onCpu) {
        const auto code = frameMarker(sequence);
        for (std::uint32_t row = 0; row < frameMarkerHeight; ++row)
            for (std::uint32_t bit = 0; bit < frameMarkerBits; ++bit) {
                const std::uint32_t colour = (code >> bit) & 1U ? 0xFFFFFFFFU : 0xFF000000U;
                const auto          first  = static_cast<VkDeviceSize>(row) * width + static_cast<VkDeviceSize>(bit) * frameMarkerCell;
                if (onCpu)
                    std::fill_n(static_cast<std::uint32_t*>(slot.mapped) + first, frameMarkerCell, colour);
                else
                    vkCmdFillBuffer(slot.commands, slot.buffer, first * 4, frameMarkerCell * 4, colour);
            }
        if (!onCpu) {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
    }
    /// Makes what the shader wrote visible to the stage that uses it next.
    void shaderWrites(VkCommandBuffer commands, VkPipelineStageFlags to, VkAccessFlags access) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = access;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, to, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }

    /// Two timestamps a slot, when the queue keeps any: without them `Options::timed` is never called.
    void makeTimestamps() {
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        const auto bits = families[queueFamily].timestampValidBits;
        if (bits == 0)
            return;
        timestampMask   = bits >= 64 ? ~0ULL : (1ULL << bits) - 1;
        timestampPeriod = properties.limits.timestampPeriod;
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType  = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = static_cast<std::uint32_t>(slots.size() * 2);
        if (vkCreateQueryPool(device, &info, nullptr, &timestamps) != VK_SUCCESS)
            timestamps = nullptr;
    }
    VkEvent makeEvent() {
        VkEventCreateInfo info{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
        VkEvent           made = nullptr;
        vkCreateEvent(device, &info, nullptr, &made);
        return made;
    }

    void destroyBuffer(Slot& slot) {
        if (slot.mapped)
            vkUnmapMemory(device, slot.memory);
        if (slot.buffer)
            vkDestroyBuffer(device, slot.buffer, nullptr);
        if (slot.memory)
            vkFreeMemory(device, slot.memory, nullptr);
        slot.mapped   = nullptr;
        slot.buffer   = nullptr;
        slot.memory   = nullptr;
        slot.capacity = 0;
    }

    /// The buffer of the slot, of at least `bytes`, which the frame is copied from: written by the CPU (`host`) or by the shader on
    /// the GPU. With a pipeline, the slot's descriptor set is pointed at it.
    bool makeBuffer(Slot& slot, VkDeviceSize bytes, bool host) {
        if (!slot.buffer || slot.capacity < bytes || slot.host != host) {
            destroyBuffer(slot);
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size  = bytes;
            info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            if (settings.marker)
                info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            if (settings.shading == Shading::gpu)
                info.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (vkCreateBuffer(device, &info, nullptr, &slot.buffer) != VK_SUCCESS) {
                slot.buffer = nullptr;
                return false;
            }
            VkMemoryRequirements requirements{};
            vkGetBufferMemoryRequirements(device, slot.buffer, &requirements);
            VkPhysicalDeviceMemoryProperties memory{};
            vkGetPhysicalDeviceMemoryProperties(physical, &memory);
            const VkMemoryPropertyFlags wanted = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            std::uint32_t               type   = 0;
            while (type < memory.memoryTypeCount
                   && (!(requirements.memoryTypeBits & (1U << type)) || (memory.memoryTypes[type].propertyFlags & wanted) != wanted))
                ++type;
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize  = requirements.size;
            allocate.memoryTypeIndex = type;
            if (type == memory.memoryTypeCount || vkAllocateMemory(device, &allocate, nullptr, &slot.memory) != VK_SUCCESS) {
                slot.memory = nullptr;
                destroyBuffer(slot);
                return false;
            }
            if (vkBindBufferMemory(device, slot.buffer, slot.memory, 0) != VK_SUCCESS
                || (host && vkMapMemory(device, slot.memory, 0, VK_WHOLE_SIZE, 0, &slot.mapped) != VK_SUCCESS)) {
                slot.mapped = nullptr;
                destroyBuffer(slot);
                return false;
            }
            slot.capacity = bytes;
            slot.host     = host;
        }
        if (slot.set) {
            const VkDescriptorBufferInfo where{slot.buffer, 0, VK_WHOLE_SIZE};
            VkWriteDescriptorSet         write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet          = slot.set;
            write.descriptorCount = 1;
            write.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo     = &where;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        return true;
    }

    void destroySwapchain() {
        if (!device)
            return;
        for (const auto semaphore : renderDone)
            vkDestroySemaphore(device, semaphore, nullptr);
        renderDone.clear();
        images.clear();
        if (swapchain) {
            vkDestroySwapchainKHR(device, swapchain, nullptr);
            swapchain = nullptr;
        }
        if (surface) {
            vkDestroySurfaceKHR(instance, surface, nullptr);
            surface = nullptr;
        }
        window = nullptr;
    }

    void destroyAll() {
        const std::scoped_lock lock{gpu};
        if (device) {
            vkDeviceWaitIdle(device);
            destroySwapchain();
            for (std::size_t index = 0; index < settings.maxInFlight; ++index) {
                auto& slot = slots[index];
                destroyBuffer(slot);
                if (slot.acquired)
                    vkDestroySemaphore(device, slot.acquired, nullptr);
                if (slot.fence)
                    vkDestroyFence(device, slot.fence, nullptr);
            }
            destroyPipeline();
            if (timestamps)
                vkDestroyQueryPool(device, timestamps, nullptr);
            if (gate)
                vkDestroyEvent(device, gate, nullptr);
            if (pool)
                vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyDevice(device, nullptr);
            device = nullptr;
        }
        if (instance && vkDestroyInstance) {
            vkDestroyInstance(instance, nullptr);
            instance = nullptr;
        }
    }

    /// The size of the surface now, in pixels: its swapchain extent when Windows gives one, else the client area of the window. False
    /// when it has no pixel, or with the reason in `failure` when Vulkan does not say.
    bool surfaceExtent(VkSurfaceCapabilitiesKHR& caps, VkExtent2D& size, bool& empty) {
        if (const auto asked = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps); asked != VK_SUCCESS) {
            shared->fail("vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (" + std::to_string(asked) + ")");
            return false;
        }
        size = caps.currentExtent;
        if (size.width == 0xFFFFFFFFU) {
            RECT area{};
            GetClientRect(window, &area);
            size = {static_cast<std::uint32_t>(area.right - area.left), static_cast<std::uint32_t>(area.bottom - area.top)};
        }
        empty = size.width < 1 || size.height < 1;  // before the bounds below, which would give an empty window a size
        if (empty)
            return false;
        size.width  = std::clamp(size.width, caps.minImageExtent.width, std::max(caps.minImageExtent.width, caps.maxImageExtent.width));
        size.height = std::clamp(size.height, caps.minImageExtent.height, std::max(caps.minImageExtent.height, caps.maxImageExtent.height));
        return true;
    }

    /// Makes the swapchain for the window at its current size, replacing the one that is stale. Called with the device idle.
    bool makeSwapchain(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D wanted) {
        std::uint32_t formatCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(formatCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, formats.data());
        VkSurfaceFormatKHR chosen{};
        for (const auto& candidate : formats)
            if (candidate.format == VK_FORMAT_B8G8R8A8_UNORM || (chosen.format == VK_FORMAT_UNDEFINED && candidate.format == VK_FORMAT_R8G8B8A8_UNORM))
                chosen = candidate;
        if (chosen.format == VK_FORMAT_UNDEFINED) {
            shared->fail("the surface offers neither B8G8R8A8_UNORM nor R8G8B8A8_UNORM");
            return false;
        }
        if (settings.shading == Shading::gpu && chosen.format != VK_FORMAT_B8G8R8A8_UNORM) {
            shared->fail("the compute shader writes B8G8R8A8_UNORM, which the surface does not offer");
            return false;
        }
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            shared->fail("the surface cannot be the target of a copy");
            return false;
        }
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface       = surface;
        info.minImageCount = std::max(caps.minImageCount, 3U);
        if (caps.maxImageCount > 0)
            info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
        info.imageFormat      = chosen.format;
        info.imageColorSpace  = chosen.colorSpace;
        info.imageExtent      = wanted;
        info.imageArrayLayers = 1;
        info.imageUsage       = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform     = caps.currentTransform;
        info.compositeAlpha   = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                                                                                   : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        info.presentMode      = VK_PRESENT_MODE_FIFO_KHR;  // always available: the display's own pace
        info.clipped          = VK_TRUE;
        info.oldSwapchain     = swapchain;
        VkSwapchainKHR made   = nullptr;
        const auto     result = vkCreateSwapchainKHR(device, &info, nullptr, &made);
        if (swapchain) {
            vkDestroySwapchainKHR(device, swapchain, nullptr);
            swapchain = nullptr;
        }
        for (const auto semaphore : renderDone)
            vkDestroySemaphore(device, semaphore, nullptr);
        renderDone.clear();
        if (result != VK_SUCCESS) {
            shared->fail("vkCreateSwapchainKHR failed (" + std::to_string(result) + ")");
            return false;
        }
        swapchain           = made;
        format              = chosen.format;
        extent              = wanted;
        std::uint32_t count = 0;
        vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
        images.assign(count, nullptr);
        vkGetSwapchainImagesKHR(device, swapchain, &count, images.data());
        for (std::uint32_t index = 0; index < count; ++index) {
            VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkSemaphore           created = nullptr;
            vkCreateSemaphore(device, &semaphore, nullptr, &created);
            renderDone.push_back(created);
        }
        ++shared->swapchains;
        return true;
    }

    /// The swapchain of `target` at its present size: makes the surface when the window is a new one, the swapchain when the size changed
    /// or the last present said it was stale. False with the reason in `failure`, or with `cancelled` when there is nothing to draw on.
    bool prepare(HWND target, VkExtent2D& size, bool& cancelled) {
        if (!ensureDevice() || (settings.shading == Shading::gpu && !ensurePipeline()))
            return false;
        if (window != target || surfaceLost) {  // a window that is another one, or a surface the system took back: the surface is made again
            surfaceLost = false;
            vkDeviceWaitIdle(device);
            destroySwapchain();
            VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
            info.hinstance = GetModuleHandleW(nullptr);
            info.hwnd      = target;
            if (const auto made = vkCreateWin32SurfaceKHR(instance, &info, nullptr, &surface); made != VK_SUCCESS) {
                surface = nullptr;
                shared->fail("vkCreateWin32SurfaceKHR failed (" + std::to_string(made) + "): the window is gone");
                return false;
            }
            window             = target;
            VkBool32 supported = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(physical, queueFamily, surface, &supported);
            if (!supported) {
                shared->fail("the queue family cannot present to this window");
                return false;
            }
        }
        VkSurfaceCapabilitiesKHR caps{};
        // Minimized (or emptied) between the borrow and this frame: the frame is dropped, neither shown nor a failure.
        if (!surfaceExtent(caps, size, cancelled))
            return false;
        if (!swapchain || stale || size.width != extent.width || size.height != extent.height) {
            vkDeviceWaitIdle(device);
            stale = false;
            if (!makeSwapchain(caps, size))
                return false;
        }
        size = extent;
        return !stopping() || (cancelled = true, false);
    }

    /// Records and submits the frame; false when it could not reach the GPU (the caller then finishes it as failed).
    bool present(const Frame& frame, HWND target, const std::function<void()>& done, bool& cancelled) {
        std::size_t slotIndex = 0;
        VkExtent2D  size{};
        {
            const std::scoped_lock lock{gpu};
            if (!prepare(target, size, cancelled))
                return false;
            // A slot is free when its frame completed: the in-flight count ahead of this call leaves at least one.
            bool found = false;
            for (std::size_t index = 0; index < settings.maxInFlight; ++index)
                if (!slots[index].busy) {
                    slotIndex = index;
                    found     = true;
                    break;
                }
            if (!found) {
                shared->fail("no frame slot is free");
                return false;
            }
            slots[slotIndex].busy = true;
        }
        auto&      slot    = slots[slotIndex];
        const auto release = [&](bool freeSlot = true) {
            const std::scoped_lock lock{gpu};
            if (freeSlot)
                slot.busy = false;
        };
        const bool onCpu = settings.shading == Shading::cpu;
        const bool swap  = format == VK_FORMAT_B8G8R8A8_UNORM;
        const auto bytes = static_cast<VkDeviceSize>(size.width) * size.height * 4;
        {
            const std::scoped_lock lock{gpu};
            if (!makeBuffer(slot, bytes, onCpu)) {
                slot.busy = false;
                shared->fail("the buffer of the frame could not be made");
                return false;
            }
        }
        if (onCpu && !render(frame, static_cast<int>(size.width), static_cast<int>(size.height), static_cast<std::uint32_t*>(slot.mapped), swap)) {
            release();
            cancelled = true;  // interrupted: the lease goes back, nothing failed
            return false;
        }
        const std::scoped_lock lock{gpu};
        std::uint32_t          image    = 0;
        const auto             acquired = vkAcquireNextImageKHR(device, swapchain, 1'000'000'000ULL, slot.acquired, nullptr, &image);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR || acquired == VK_ERROR_SURFACE_LOST_KHR) {
            // A resize between the size check and the acquisition is normal: the frame is dropped, neither shown nor a failure, and the next
            // one makes another swapchain.
            stale       = true;
            surfaceLost = surfaceLost || acquired == VK_ERROR_SURFACE_LOST_KHR;
            slot.busy   = false;
            cancelled   = true;
            return false;
        }
        if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
            slot.busy = false;
            shared->fail("vkAcquireNextImageKHR failed (" + std::to_string(acquired) + ")");
            return false;
        }
        vkResetFences(device, 1, &slot.fence);
        vkResetCommandBuffer(slot.commands, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(slot.commands, &begin);
        const auto firstQuery = static_cast<std::uint32_t>(slotIndex * 2);
        if (timestamps) {
            vkCmdResetQueryPool(slot.commands, timestamps, firstQuery, 2);
            vkCmdWriteTimestamp(slot.commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, firstQuery);
        }
        VkEvent waitFor = nullptr;
        {
            const std::scoped_lock state{shared->mutex};
            if (gated)
                waitFor = gate;
        }
        if (waitFor)  // a command the host holds on the GPU: it waits for an event that the host sets
            vkCmdWaitEvents(slot.commands, 1, &waitFor, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, nullptr, 0, nullptr, 0, nullptr);
        if (!onCpu) {
            draw(slot, frame, size.width, size.height);
            shaderWrites(slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        }
        if (settings.marker && size.width >= frameMarkerWidth && size.height >= frameMarkerHeight)
            mark(slot, frame.sequence, size.width, onCpu);
        VkImageMemoryBarrier toTransfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        toTransfer.srcAccessMask       = 0;
        toTransfer.dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
        toTransfer.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
        toTransfer.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toTransfer.image               = images[image];
        toTransfer.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toTransfer);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent      = {size.width, size.height, 1};
        vkCmdCopyBufferToImage(slot.commands, slot.buffer, images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        VkImageMemoryBarrier toPresent = toTransfer;
        toPresent.srcAccessMask        = VK_ACCESS_TRANSFER_WRITE_BIT;
        toPresent.dstAccessMask        = 0;
        toPresent.oldLayout            = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toPresent.newLayout            = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &toPresent);
        if (timestamps)
            vkCmdWriteTimestamp(slot.commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, firstQuery + 1);
        vkEndCommandBuffer(slot.commands);
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo               submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount   = 1;
        submit.pWaitSemaphores      = &slot.acquired;
        submit.pWaitDstStageMask    = &waitStage;
        submit.commandBufferCount   = 1;
        submit.pCommandBuffers      = &slot.commands;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores    = &renderDone[image];
        if (const auto sent = vkQueueSubmit(queue, 1, &submit, slot.fence); sent != VK_SUCCESS) {
            slot.busy = false;
            stale     = true;
            shared->fail("vkQueueSubmit failed (" + std::to_string(sent) + ")");
            return false;
        }
        VkPresentInfoKHR presenting{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        presenting.waitSemaphoreCount = 1;
        presenting.pWaitSemaphores    = &renderDone[image];
        presenting.swapchainCount     = 1;
        presenting.pSwapchains        = &swapchain;
        presenting.pImageIndices      = &image;
        const auto shown              = vkQueuePresentKHR(queue, &presenting);
        if (shown == VK_SUCCESS || shown == VK_SUBOPTIMAL_KHR)
            ++shared->presented;
        else if (shown == VK_ERROR_OUT_OF_DATE_KHR || shown == VK_ERROR_SURFACE_LOST_KHR) {
            stale       = true;  // the frame was copied but not shown: the swapchain is made again for the next one
            surfaceLost = surfaceLost || shown == VK_ERROR_SURFACE_LOST_KHR;
        } else
            shared->fail("vkQueuePresentKHR failed (" + std::to_string(shown) + ")");
        if (shown == VK_SUBOPTIMAL_KHR)
            stale = true;
        // The fence of this slot is what the waiter thread waits for: `done` runs when it signaled.
        {
            const std::scoped_lock pending{shared->mutex};
            queued.push_back({slotIndex, frame.sequence, done});
            if (!waiter.joinable())
                waiter = std::thread([this] {
                    waitFences();
                });
        }
        shared->changed.notify_all();
        return true;
    }

    /// The thread that turns a fence into the end of a frame, in the order the frames were submitted.
    void waitFences() {
        for (;;) {
            Pending next;
            {
                std::unique_lock lock{shared->mutex};
                shared->changed.wait(lock, [&] {
                    return shared->stopWaiter || !queued.empty();
                });
                if (queued.empty())
                    return;  // stopped, with nothing left to wait for
                next = std::move(queued.front());
                queued.erase(queued.begin());
            }
            VkResult waited = VK_TIMEOUT;
            VkFence  fence  = slots[next.slot].fence;
            // A timeout is not an answer: the command may still use the image, the staging buffer and the window. Only a signaled fence or an
            // error of the device (lost, out of memory) ends a frame; when the engine itself is going away the frame is abandoned unreleased.
            for (;;) {
                waited = vkWaitForFences(device, 1, &fence, VK_TRUE, 100'000'000ULL);
                if (waited != VK_TIMEOUT)
                    break;
                const std::scoped_lock lock{shared->mutex};
                if (shared->stopWaiter)
                    return;
            }
            if (waited != VK_SUCCESS)
                shared->fail("a frame never completed on the GPU (" + std::to_string(waited) + ")");
            // The fence says the copy ended, not that the presentation did: the queue goes idle before the lease can go back, so that the
            // window is never destroyed under a presentation still in the queue (no present-wait extension is assumed).
            if (waited == VK_SUCCESS) {
                const std::scoped_lock lock{gpu};
                vkQueueWaitIdle(queue);
                if (timestamps) {
                    std::array<std::uint64_t, 2> at{};
                    if (vkGetQueryPoolResults(device,
                                              timestamps,
                                              static_cast<std::uint32_t>(next.slot * 2),
                                              2,
                                              sizeof(at),
                                              at.data(),
                                              sizeof(std::uint64_t),
                                              VK_QUERY_RESULT_64_BIT)
                        == VK_SUCCESS)
                        settings.timed(next.sequence, static_cast<double>((at[1] - at[0]) & timestampMask) * timestampPeriod * 1e-9);
                }
            }
            {
                const std::scoped_lock lock{gpu};
                slots[next.slot].busy = false;
            }
            finish(waited == VK_SUCCESS, next.done);
        }
    }

    Options                  settings;
    std::shared_ptr<Shared>  shared;
    std::mutex               gpu;           ///< The Vulkan objects below: the submitting thread and the waiter share the queue and the slots.
    bool                     gated{false};  ///< Under `shared->mutex`.
    VkEvent                  gate{nullptr};
    VkInstance               instance{nullptr};
    VkPhysicalDevice         physical{nullptr};
    VkDevice                 device{nullptr};
    VkQueue                  queue{nullptr};
    std::uint32_t            queueFamily{0};
    VkCommandPool            pool{nullptr};
    std::array<Slot, 4>      slots{};
    std::vector<Pending>     queued;  ///< Under `shared->mutex`.
    std::thread              waiter;
    HWND                     window{nullptr};
    VkSurfaceKHR             surface{nullptr};
    VkSwapchainKHR           swapchain{nullptr};
    VkDescriptorSetLayout    setLayout{nullptr};
    VkPipelineLayout         pipelineLayout{nullptr};
    VkPipeline               pipeline{nullptr};
    VkDescriptorPool         descriptors{nullptr};
    VkQueryPool              timestamps{nullptr};
    std::uint64_t            timestampMask{0};
    double                   timestampPeriod{1};
    VkFormat                 format{VK_FORMAT_UNDEFINED};
    VkExtent2D               extent{};
    std::vector<VkImage>     images;
    std::vector<VkSemaphore> renderDone;
    bool                     stale{false};
    bool                     surfaceLost{false};
};

namespace vulkan {

inline std::string unavailableReason() {
    const auto& loader = Loader::get();
    if (!loader.createInstance)
        return loader.why;
    return {};
}

}  // namespace vulkan

}  // namespace nativerender

#endif
