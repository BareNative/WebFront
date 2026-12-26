// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — examples
// Role: The Vulkan engine of the example on Linux: the Boing Ball ray traced on the GPU and handed to the image sink of the window.
// Thread: worker-safe | Alloc: unrestricted
// LLM: Vulkan loaded from libvulkan.so.1 at run time (headers only); a DMA-BUF image is reused only after the host released it

// What this engine does (docs/NATIVE_RENDERING_LINUX.md):
//  - a compute shader (BoingScene.comp) ray traces the frame into a buffer of the GPU;
//  - `imageImport`: the buffer is copied into an image whose memory is exported as a DMA-BUF, released to the foreign queue, and
//    handed to the sink once the fence of the command signaled: no pixel is read or written by the CPU;
//  - `cpuImageCopy`: the shader writes into memory the CPU can read, and the sink copies the pixels. It is the fallback the
//    application lists, never one the engine takes by itself.
// The wait for the fence is the synchronization between the engine and the compositor: GTK takes no fence with a DMA-BUF. An image
// is written again only after the sink ran its `released` callback. `done` runs when the frame was handed over (or refused): the
// sink of the lease is not used after.

#pragma once

#include "Engine.hpp"
#include "SceneControls.hpp"

#if defined(__linux__) && defined(WEBFRONT_VULKAN_ENGINE)

    #include "BoingShaderSpirv.hpp"
    #include <webfront/components/graphics/ImageSink.hpp>

    #include <algorithm>
    #include <array>
    #include <atomic>
    #include <chrono>
    #include <condition_variable>
    #include <cstdint>
    #include <cstring>
    #include <deque>
    #include <expected>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <string>
    #include <thread>
    #include <utility>
    #include <vector>

    #include <dlfcn.h>
    #include <unistd.h>

    #define VK_NO_PROTOTYPES
    #include <vulkan/vulkan.h>

namespace nativerender {

namespace vulkan {

    #define WF_VK_INSTANCE_FUNCTIONS(X)                                                                                                                        \
        X(vkDestroyInstance)                                                                                                                                   \
        X(vkEnumeratePhysicalDevices)                                                                                                                          \
        X(vkGetPhysicalDeviceProperties)                                                                                                                       \
        X(vkGetPhysicalDeviceQueueFamilyProperties)                                                                                                            \
        X(vkGetPhysicalDeviceMemoryProperties)                                                                                                                 \
        X(vkGetPhysicalDeviceFormatProperties2)                                                                                                                \
        X(vkGetPhysicalDeviceImageFormatProperties2)                                                                                                           \
        X(vkEnumerateDeviceExtensionProperties)                                                                                                                \
        X(vkCreateDevice)                                                                                                                                      \
        X(vkGetDeviceProcAddr)

    #define WF_VK_DEVICE_FUNCTIONS(X)                                                                                                                          \
        X(vkDestroyDevice)                                                                                                                                     \
        X(vkGetDeviceQueue)                                                                                                                                    \
        X(vkDeviceWaitIdle)                                                                                                                                    \
        X(vkQueueSubmit)                                                                                                                                       \
        X(vkCreateCommandPool)                                                                                                                                 \
        X(vkDestroyCommandPool)                                                                                                                                \
        X(vkAllocateCommandBuffers)                                                                                                                            \
        X(vkFreeCommandBuffers)                                                                                                                                \
        X(vkResetCommandBuffer)                                                                                                                                \
        X(vkBeginCommandBuffer)                                                                                                                                \
        X(vkEndCommandBuffer)                                                                                                                                  \
        X(vkCmdPipelineBarrier)                                                                                                                                \
        X(vkCmdBindPipeline)                                                                                                                                   \
        X(vkCmdBindDescriptorSets)                                                                                                                             \
        X(vkCmdPushConstants)                                                                                                                                  \
        X(vkCmdDispatch)                                                                                                                                       \
        X(vkCmdCopyBufferToImage)                                                                                                                              \
        X(vkCmdClearColorImage)                                                                                                                                \
        X(vkCreateFence)                                                                                                                                       \
        X(vkDestroyFence)                                                                                                                                      \
        X(vkWaitForFences)                                                                                                                                     \
        X(vkResetFences)                                                                                                                                       \
        X(vkCreateBuffer)                                                                                                                                      \
        X(vkDestroyBuffer)                                                                                                                                     \
        X(vkGetBufferMemoryRequirements)                                                                                                                       \
        X(vkCreateImage)                                                                                                                                       \
        X(vkDestroyImage)                                                                                                                                      \
        X(vkGetImageMemoryRequirements)                                                                                                                        \
        X(vkBindImageMemory)                                                                                                                                   \
        X(vkGetImageSubresourceLayout)                                                                                                                         \
        X(vkAllocateMemory)                                                                                                                                    \
        X(vkFreeMemory)                                                                                                                                        \
        X(vkBindBufferMemory)                                                                                                                                  \
        X(vkMapMemory)                                                                                                                                         \
        X(vkUnmapMemory)                                                                                                                                       \
        X(vkInvalidateMappedMemoryRanges)                                                                                                                      \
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
        X(vkFreeDescriptorSets)                                                                                                                                \
        X(vkUpdateDescriptorSets)

}  // namespace vulkan

/// @brief Draws the scene with a compute shader into the images of an `ImageSink` (`SurfaceKind::imageSink`): the `target` of
/// `submit()`. Loads Vulkan 1.2 at run time; `probe()` says why it cannot.
class VulkanDmabufEngine final : public TargetEngine {
public:
    using Format = webfront::graphics::DmabufFormat;

    /// An image rendered to prove an import: the pixel at its centre is `centre` (B, G, R, A of a little-endian word).
    struct ProbeImage {
        webfront::graphics::DmabufImage image{};
        std::uint32_t                   centre{0};
        std::function<void()>           released{};  ///< Must run exactly once, when nothing reads the image any more.
    };

    static constexpr unsigned maxInFlight = 2;
    static constexpr unsigned maxImages   = 8;  ///< Images the host may keep: the one it shows, its renderer's and the frames in flight.

    VulkanDmabufEngine() : shared(std::make_shared<Shared>()) { }
    VulkanDmabufEngine(const VulkanDmabufEngine&)            = delete;
    VulkanDmabufEngine& operator=(const VulkanDmabufEngine&) = delete;
    ~VulkanDmabufEngine() override {
        interrupt();
        {
            std::unique_lock lock{shared->mutex};
            shared->changed.wait(lock, [&] {
                return shared->inFlight == 0;  // the fence of a submitted command always signals, or the device is lost
            });
            shared->stopWaiter = true;
        }
        shared->changed.notify_all();
        if (waiter.joinable())
            waiter.join();
        destroyAll();
    }

    /// Makes the instance, the device and the pipeline, so that a machine that cannot run the engine is known before a frame:
    /// empty when it can, else why.
    [[nodiscard]] std::string probe() {
        const std::scoped_lock lock{gpu};
        return ensureDevice() ? std::string{} : lastFailure();
    }
    /// Whether this device can export images as DMA-BUF; `why` says what it lacks when not.
    [[nodiscard]] bool canExport(std::string* why = nullptr) {
        const std::scoped_lock lock{gpu};
        const bool             can = ensureDevice() && exportable;
        if (!can && why)
            *why = device ? exportRefusal : lastFailure();
        return can;
    }
    /// The (fourcc, modifier) pairs of `accepted` this device can export, tiled ones first.
    [[nodiscard]] std::vector<Format> exportableFormats(const std::vector<Format>& accepted) {
        const std::scoped_lock lock{gpu};
        std::vector<Format>    result;
        if (!ensureDevice() || !exportable)
            return result;
        const auto own = modifiers();
        for (const auto fourcc : {webfront::graphics::fourccArgb8888, webfront::graphics::fourccXrgb8888})
            for (const auto& [modifier, planes] : own)
                if (std::ranges::find(accepted, Format{fourcc, modifier}) != accepted.end())
                    result.push_back({fourcc, modifier});
        std::ranges::stable_partition(result, [](const Format& format) {
            return format.modifier != 0;  // DRM_FORMAT_MOD_LINEAR last
        });
        return result;
    }
    /// Renders a small image of one colour into an exported image of `format`: what `Window::validateImport()` is given.
    [[nodiscard]] std::expected<ProbeImage, std::string> renderProbe(const Format& format) {
        const std::scoped_lock lock{gpu};
        if (!ensureDevice() || !exportable)
            return std::unexpected(exportable ? lastFailure() : exportRefusal);
        constexpr std::uint32_t side = 64, colour = 0xFF3366CC;
        auto                    image = makeImage(format, side, side);
        if (!image)
            return std::unexpected(lastFailure());
        const bool drawn = runNow([&](VkCommandBuffer commands) {
            transition(commands, image->handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
            const VkClearColorValue value{
                {0x33 / 255.F, 0x66 / 255.F, 0xCC / 255.F, 1.F}
            };
            const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(commands, image->handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &whole);
            handOver(commands, image->handle);
        });
        if (!drawn)
            return std::unexpected(lastFailure());
        ProbeImage result;
        result.image    = describe(*image);
        result.centre   = colour;
        result.released = [held = image->held] {
            held->inUse = false;  // the descriptor goes with the last reference
        };
        image->held->inUse = true;
        return result;  // the Vulkan objects go now: the descriptor keeps the buffer
    }
    /// What the next frames are presented as: `format` imports a DMA-BUF, none copies the pixels. Set from the configuration the
    /// session was given, before the first frame.
    void presentAs(std::optional<Format> format) {
        const std::scoped_lock lock{gpu};
        chosen = format;
    }
    /// The pixels of one frame, B, G, R, A, as the shader draws them: for a test that compares them with `boing::pixel()`.
    [[nodiscard]] std::expected<std::vector<std::uint32_t>, std::string> renderToMemory(const Frame& frame) {
        const std::scoped_lock lock{gpu};
        if (!ensureDevice())
            return std::unexpected(lastFailure());
        const auto width = static_cast<std::uint32_t>(frame.ball.width), height = static_cast<std::uint32_t>(frame.ball.height);
        Slot       slot;
        if (!makeSlot(slot) || !makeBuffer(slot, static_cast<VkDeviceSize>(width) * height * 4, true)) {
            destroySlot(slot);
            return std::unexpected(std::string{"the buffer of the frame could not be made"});
        }
        const bool                 drawn = runNow([&](VkCommandBuffer commands) {
            draw(commands, slot, frame);
            toHost(commands);
        });
        std::vector<std::uint32_t> pixels;
        if (drawn) {
            invalidate(slot);
            pixels.resize(static_cast<std::size_t>(width) * height);
            std::memcpy(pixels.data(), slot.mapped, pixels.size() * 4);
        }
        destroySlot(slot);
        if (!drawn)
            return std::unexpected(lastFailure());
        return pixels;
    }

    void submit(const Frame& frame, void* target, std::function<void()> done) override {
        {
            std::unique_lock lock{shared->mutex};
            shared->changed.wait(lock, [&] {
                return shared->interrupted || shared->inFlight < maxInFlight;
            });
            if (shared->interrupted) {
                lock.unlock();
                done();
                return;
            }
            ++shared->inFlight;
        }
        if (!start(frame, static_cast<webfront::graphics::ImageSink*>(target), done))
            finish(std::move(done));
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{shared->mutex};
            shared->interrupted = true;
        }
        shared->changed.notify_all();
    }

    /// Frames the sink accepted (not frames seen on a screen), frames the GPU finished, frames the sink refused (a surface that was
    /// replaced or closed meanwhile), frames dropped because the host still held every image, and frames that failed.
    [[nodiscard]] std::uint64_t presentedFrames() const noexcept {
        return shared->presented.load();
    }
    [[nodiscard]] std::uint64_t completedFrames() const noexcept {
        return shared->completed.load();
    }
    [[nodiscard]] std::uint64_t refusedFrames() const noexcept {
        return shared->refused.load();
    }
    [[nodiscard]] std::uint64_t skippedFrames() const noexcept {
        return shared->skipped.load();
    }
    [[nodiscard]] std::uint64_t failedFrames() const noexcept {
        return shared->failed.load();
    }
    /// The size in pixels of the last frame the sink accepted.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> presentedSize() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->size;
    }
    /// The scene of the last frame the sink accepted, so that a test can compute what must be on screen.
    [[nodiscard]] std::optional<boing::Scene> presentedScene() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->scene;
    }
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->failure;
    }
    /// The name of the physical device the engine uses, empty before the first use.
    [[nodiscard]] std::string deviceName() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->device;
    }

private:
    /// A Vulkan structure of one kind, every other member zero.
    template <typename Structure>
    static Structure structure(VkStructureType type) noexcept {
        Structure value{};
        value.sType = type;
        return value;
    }

    struct Shared {
        mutable std::mutex                      mutex;
        std::condition_variable                 changed;
        unsigned                                inFlight{0};
        bool                                    interrupted{false};
        bool                                    stopWaiter{false};
        std::string                             failure;
        std::string                             device;
        std::pair<std::uint32_t, std::uint32_t> size{0, 0};
        std::optional<boing::Scene>             scene;
        std::atomic<std::uint64_t>              presented{0};
        std::atomic<std::uint64_t>              completed{0};
        std::atomic<std::uint64_t>              refused{0};
        std::atomic<std::uint64_t>              skipped{0};
        std::atomic<std::uint64_t>              failed{0};
        void                                    fail(std::string why) {
            const std::scoped_lock lock{mutex};
            failure = std::move(why);
        }
    };
    /// What outlives the engine when the host still holds an image: the exported descriptor.
    struct Held {
        explicit Held(int descriptor) : fd(descriptor) { }
        Held(const Held&)            = delete;
        Held& operator=(const Held&) = delete;
        ~Held() {
            if (fd >= 0)
                close(fd);
        }
        int               fd;
        std::atomic<bool> inUse{false};  ///< The host reads it: not to be written.
    };
    /// An image whose memory is exported.
    struct Image {
        VulkanDmabufEngine*                          owner{nullptr};
        VkImage                                      handle{nullptr};
        VkDeviceMemory                               memory{nullptr};
        std::shared_ptr<Held>                        held{};
        Format                                       format{};
        std::uint32_t                                width{0}, height{0};
        std::vector<webfront::graphics::DmabufPlane> planes{};
        bool                                         writing{false};  ///< A command in flight writes it.
        Image()                        = default;
        Image(const Image&)            = delete;
        Image& operator=(const Image&) = delete;
        ~Image() {
            if (handle)
                owner->vkDestroyImage(owner->device, handle, nullptr);
            if (memory)
                owner->vkFreeMemory(owner->device, memory, nullptr);
        }
    };
    /// One frame in flight: its command, its fence and the buffer the shader writes.
    struct Slot {
        VkCommandBuffer commands{nullptr};
        VkFence         fence{nullptr};
        VkDescriptorSet set{nullptr};
        VkBuffer        buffer{nullptr};
        VkDeviceMemory  memory{nullptr};
        VkDeviceSize    capacity{0};
        void*           mapped{nullptr};
        bool            coherent{true};
        bool            host{false};
        bool            busy{false};
    };
    struct Pending {
        std::size_t                    slot;
        std::shared_ptr<Image>         image;  ///< Null for a CPU copy.
        webfront::graphics::ImageSink* sink;
        std::uint32_t                  width, height;
        boing::Scene                   scene;
        std::function<void()>          done;
    };

    void finish(const std::function<void()>& done) {
        {
            const std::scoped_lock lock{shared->mutex};
            --shared->inFlight;
        }
        shared->changed.notify_all();
        done();
    }

    // ---- the device ----

    #define WF_VK_DECLARE(name) PFN_##name name{nullptr};
    WF_VK_INSTANCE_FUNCTIONS(WF_VK_DECLARE)
    WF_VK_DEVICE_FUNCTIONS(WF_VK_DECLARE)
    #undef WF_VK_DECLARE
    PFN_vkGetMemoryFdKHR                         getMemoryFd{nullptr};
    PFN_vkGetImageDrmFormatModifierPropertiesEXT getImageModifier{nullptr};

    bool refuse(std::string why) {
        shared->fail(std::move(why));
        return false;
    }

    /// Under `gpu`. A failure is remembered: a machine that cannot run the engine is not asked again.
    bool ensureDevice() {
        if (device && pipeline)
            return true;
        if (failedOnce)
            return false;
        failedOnce = true;
        module     = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!module)
            return refuse("libvulkan.so.1 is not installed: no Vulkan loader on this machine");
        const auto getProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(module, "vkGetInstanceProcAddr"));
        const auto create  = getProc ? reinterpret_cast<PFN_vkCreateInstance>(getProc(nullptr, "vkCreateInstance")) : nullptr;
        if (!create)
            return refuse("the Vulkan loader cannot create an instance");
        auto application              = structure<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        application.pApplicationName  = "WebFront native rendering";
        application.apiVersion        = VK_API_VERSION_1_2;
        auto instanceInfo             = structure<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        instanceInfo.pApplicationInfo = &application;
        if (const auto made = create(&instanceInfo, nullptr, &instance); made != VK_SUCCESS)
            return refuse("vkCreateInstance failed (" + std::to_string(made) + "): no Vulkan 1.2 driver");
    #define WF_VK_LOAD_INSTANCE(name) name = reinterpret_cast<PFN_##name>(getProc(instance, #name));
        WF_VK_INSTANCE_FUNCTIONS(WF_VK_LOAD_INSTANCE)
    #undef WF_VK_LOAD_INSTANCE

        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        int best = -1;
        for (const auto candidate : devices) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(candidate, &props);
            if (props.apiVersion < VK_API_VERSION_1_2)
                continue;
            std::uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
            std::vector<VkQueueFamilyProperties> properties(families);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, properties.data());
            for (std::uint32_t family = 0; family < families; ++family) {
                if (!(properties[family].queueFlags & VK_QUEUE_COMPUTE_BIT))
                    continue;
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
                }
                break;
            }
        }
        if (!physical)
            return refuse("no Vulkan 1.2 device with a compute queue on this machine");

        std::uint32_t extensionCount = 0;
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> available(extensionCount);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, available.data());
        const auto has = [&](const char* name) {
            return std::ranges::any_of(available, [&](const VkExtensionProperties& property) {
                return std::strcmp(property.extensionName, name) == 0;
            });
        };
        std::vector<const char*> extensions;
        exportable = true;
        for (const char* name : {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf", "VK_EXT_image_drm_format_modifier"}) {
            if (has(name))
                extensions.push_back(name);
            else {
                exportable    = false;
                exportRefusal = std::string("the Vulkan device lacks ") + name + ": it cannot export a DMA-BUF image";
            }
        }
        foreign = has("VK_EXT_queue_family_foreign");
        if (foreign)
            extensions.push_back("VK_EXT_queue_family_foreign");

        const float priority               = 1.0F;
        auto        queueInfo              = structure<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        queueInfo.queueFamilyIndex         = queueFamily;
        queueInfo.queueCount               = 1;
        queueInfo.pQueuePriorities         = &priority;
        auto deviceInfo                    = structure<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        deviceInfo.queueCreateInfoCount    = 1;
        deviceInfo.pQueueCreateInfos       = &queueInfo;
        deviceInfo.enabledExtensionCount   = static_cast<std::uint32_t>(extensions.size());
        deviceInfo.ppEnabledExtensionNames = extensions.data();
        if (const auto made = vkCreateDevice(physical, &deviceInfo, nullptr, &device); made != VK_SUCCESS) {
            device = nullptr;
            return refuse("vkCreateDevice failed (" + std::to_string(made) + ")");
        }
    #define WF_VK_LOAD_DEVICE(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));
        WF_VK_DEVICE_FUNCTIONS(WF_VK_LOAD_DEVICE)
    #undef WF_VK_LOAD_DEVICE
        if (exportable) {
            getMemoryFd      = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR"));
            getImageModifier = reinterpret_cast<PFN_vkGetImageDrmFormatModifierPropertiesEXT>(
                vkGetDeviceProcAddr(device, "vkGetImageDrmFormatModifierPropertiesEXT"));
            exportable = getMemoryFd && getImageModifier;
        }
        vkGetDeviceQueue(device, queueFamily, 0, &queue);
        return makePipeline();
    }

    bool makePipeline() {
        auto moduleInfo     = structure<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        moduleInfo.codeSize = sizeof(shaders::boingScene);
        moduleInfo.pCode    = shaders::boingScene;
        VkShaderModule shader{nullptr};
        if (vkCreateShaderModule(device, &moduleInfo, nullptr, &shader) != VK_SUCCESS)
            return refuse("the shader of the scene could not be loaded");
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        auto                               setInfo = structure<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        setInfo.bindingCount                       = 1;
        setInfo.pBindings                          = &binding;
        const VkPushConstantRange constants{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants)};
        auto                      layoutInfo = structure<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        layoutInfo.setLayoutCount            = 1;
        layoutInfo.pSetLayouts               = &setLayout;
        layoutInfo.pushConstantRangeCount    = 1;
        layoutInfo.pPushConstantRanges       = &constants;
        constexpr std::uint32_t    sets      = maxInFlight + 2;  // the frames, and a probe's or a test's own two
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, sets};
        auto                       poolInfo = structure<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        poolInfo.maxSets                    = sets;
        poolInfo.poolSizeCount              = 1;
        poolInfo.pPoolSizes                 = &size;
        poolInfo.flags                      = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        auto commandInfo                    = structure<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        commandInfo.flags                   = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        commandInfo.queueFamilyIndex        = queueFamily;
        bool made                           = vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout) == VK_SUCCESS
                                              && vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout) == VK_SUCCESS
                                              && vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptors) == VK_SUCCESS
                                              && vkCreateCommandPool(device, &commandInfo, nullptr, &commandPool) == VK_SUCCESS;
        if (made) {
            auto info         = structure<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
            info.stage        = structure<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
            info.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
            info.stage.module = shader;
            info.stage.pName  = "main";
            info.layout       = pipelineLayout;
            made              = vkCreateComputePipelines(device, nullptr, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
        }
        vkDestroyShaderModule(device, shader, nullptr);
        if (!made)
            return refuse("the compute pipeline of the scene could not be made");
        failedOnce = false;
        return true;
    }

    /// The modifiers this device exports for B8G8R8A8 as a destination of a copy, with their number of memory planes.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> modifiers() {
        auto list        = structure<VkDrmFormatModifierPropertiesListEXT>(VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT);
        auto properties  = structure<VkFormatProperties2>(VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2);
        properties.pNext = &list;
        vkGetPhysicalDeviceFormatProperties2(physical, VK_FORMAT_B8G8R8A8_UNORM, &properties);
        std::vector<VkDrmFormatModifierPropertiesEXT> entries(list.drmFormatModifierCount);
        list.pDrmFormatModifierProperties = entries.data();
        vkGetPhysicalDeviceFormatProperties2(physical, VK_FORMAT_B8G8R8A8_UNORM, &properties);
        std::vector<std::pair<std::uint64_t, std::uint32_t>> result;
        for (const auto& entry : entries) {
            if (!(entry.drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT))
                continue;
            auto modifierInfo = structure<VkPhysicalDeviceImageDrmFormatModifierInfoEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT);
            modifierInfo.drmFormatModifier = entry.drmFormatModifier;
            modifierInfo.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
            auto external                  = structure<VkPhysicalDeviceExternalImageFormatInfo>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO);
            external.pNext                 = &modifierInfo;
            external.handleType            = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
            auto info                      = structure<VkPhysicalDeviceImageFormatInfo2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2);
            info.pNext                     = &external;
            info.format                    = VK_FORMAT_B8G8R8A8_UNORM;
            info.type                      = VK_IMAGE_TYPE_2D;
            info.tiling                    = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
            info.usage                     = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            auto externalProperties        = structure<VkExternalImageFormatProperties>(VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES);
            auto imageProperties           = structure<VkImageFormatProperties2>(VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2);
            imageProperties.pNext          = &externalProperties;
            if (vkGetPhysicalDeviceImageFormatProperties2(physical, &info, &imageProperties) != VK_SUCCESS
                || !(externalProperties.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT))
                continue;
            result.emplace_back(entry.drmFormatModifier, entry.drmFormatModifierPlaneCount);
        }
        return result;
    }

    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags wanted, VkMemoryPropertyFlags* found = nullptr) {
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        for (std::uint32_t type = 0; type < memory.memoryTypeCount; ++type)
            if ((bits & (1U << type)) && (memory.memoryTypes[type].propertyFlags & wanted) == wanted) {
                if (found)
                    *found = memory.memoryTypes[type].propertyFlags;
                return type;
            }
        return VK_MAX_MEMORY_TYPES;
    }

    std::shared_ptr<Image> makeImage(const Format& format, std::uint32_t width, std::uint32_t height) {
        std::uint32_t planeCount = 0;
        for (const auto& [modifier, planes] : modifiers())
            if (modifier == format.modifier)
                planeCount = planes;
        if (planeCount == 0 || planeCount > 4) {
            shared->fail("the device does not export the modifier " + std::to_string(format.modifier));
            return nullptr;
        }
        auto image                  = std::make_shared<Image>();
        image->owner                = this;
        image->format               = format;
        image->width                = width;
        image->height               = height;
        auto list                   = structure<VkImageDrmFormatModifierListCreateInfoEXT>(VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT);
        list.drmFormatModifierCount = 1;
        list.pDrmFormatModifiers    = &format.modifier;
        auto external               = structure<VkExternalMemoryImageCreateInfo>(VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
        external.pNext              = &list;
        external.handleTypes        = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        auto info                   = structure<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
        info.pNext                  = &external;
        info.imageType              = VK_IMAGE_TYPE_2D;
        info.format                 = VK_FORMAT_B8G8R8A8_UNORM;
        info.extent                 = {width, height, 1};
        info.mipLevels              = 1;
        info.arrayLayers            = 1;
        info.samples                = VK_SAMPLE_COUNT_1_BIT;
        info.tiling                 = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
        info.usage                  = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.sharingMode            = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateImage(device, &info, nullptr, &image->handle) != VK_SUCCESS) {
            image->handle = nullptr;
            shared->fail("vkCreateImage refused an exportable image of modifier " + std::to_string(format.modifier));
            return nullptr;
        }
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device, image->handle, &requirements);
        auto dedicated           = structure<VkMemoryDedicatedAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
        dedicated.image          = image->handle;
        auto exported            = structure<VkExportMemoryAllocateInfo>(VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO);
        exported.pNext           = &dedicated;
        exported.handleTypes     = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        auto allocate            = structure<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        allocate.pNext           = &exported;
        allocate.allocationSize  = requirements.size;
        allocate.memoryTypeIndex = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (allocate.memoryTypeIndex == VK_MAX_MEMORY_TYPES)
            allocate.memoryTypeIndex = memoryType(requirements.memoryTypeBits, 0);
        if (allocate.memoryTypeIndex == VK_MAX_MEMORY_TYPES || vkAllocateMemory(device, &allocate, nullptr, &image->memory) != VK_SUCCESS) {
            image->memory = nullptr;
            shared->fail("the memory of an exportable image could not be allocated");
            return nullptr;
        }
        int  fd        = -1;
        auto get       = structure<VkMemoryGetFdInfoKHR>(VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR);
        get.memory     = image->memory;
        get.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        if (vkBindImageMemory(device, image->handle, image->memory, 0) != VK_SUCCESS || getMemoryFd(device, &get, &fd) != VK_SUCCESS || fd < 0) {
            shared->fail("the DMA-BUF of an image could not be exported");
            return nullptr;
        }
        image->held = std::make_shared<Held>(fd);
        for (std::uint32_t plane = 0; plane < planeCount; ++plane) {
            const VkImageSubresource where{static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << plane), 0, 0};
            VkSubresourceLayout      layout{};
            vkGetImageSubresourceLayout(device, image->handle, &where, &layout);
            image->planes.push_back({fd, static_cast<std::uint32_t>(layout.offset), static_cast<std::uint32_t>(layout.rowPitch)});
        }
        return image;
    }

    static webfront::graphics::DmabufImage describe(const Image& image) {
        return {.width         = image.width,
                .height        = image.height,
                .fourcc        = image.format.fourcc,
                .modifier      = image.format.modifier,
                .planes        = image.planes,
                .premultiplied = true};
    }

    bool makeSlot(Slot& slot) {
        auto allocate               = structure<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        allocate.commandPool        = commandPool;
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        auto fence                  = structure<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        auto set                    = structure<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        set.descriptorPool          = descriptors;
        set.descriptorSetCount      = 1;
        set.pSetLayouts             = &setLayout;
        return vkAllocateCommandBuffers(device, &allocate, &slot.commands) == VK_SUCCESS && vkCreateFence(device, &fence, nullptr, &slot.fence) == VK_SUCCESS
               && vkAllocateDescriptorSets(device, &set, &slot.set) == VK_SUCCESS;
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
    void destroySlot(Slot& slot) {
        destroyBuffer(slot);
        if (slot.fence)
            vkDestroyFence(device, slot.fence, nullptr);
        if (slot.commands)
            vkFreeCommandBuffers(device, commandPool, 1, &slot.commands);
        if (slot.set)
            vkFreeDescriptorSets(device, descriptors, 1, &slot.set);
        slot = {};
    }
    /// The buffer of the slot, of at least `bytes`: read by the CPU (`host`) or kept on the GPU for the copy into the image.
    bool makeBuffer(Slot& slot, VkDeviceSize bytes, bool host) {
        if (slot.buffer && slot.capacity >= bytes && slot.host == host)
            return true;
        destroyBuffer(slot);
        auto info        = structure<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        info.size        = bytes;
        info.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device, &info, nullptr, &slot.buffer) != VK_SUCCESS) {
            slot.buffer = nullptr;
            return false;
        }
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, slot.buffer, &requirements);
        VkMemoryPropertyFlags found = 0;
        std::uint32_t         type  = VK_MAX_MEMORY_TYPES;
        if (host) {
            // Cached memory is what the CPU reads back fast.
            type = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, &found);
            if (type == VK_MAX_MEMORY_TYPES)
                type = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &found);
        } else {
            type = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &found);
            if (type == VK_MAX_MEMORY_TYPES)
                type = memoryType(requirements.memoryTypeBits, 0, &found);
        }
        auto allocate            = structure<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        allocate.allocationSize  = requirements.size;
        allocate.memoryTypeIndex = type;
        if (type == VK_MAX_MEMORY_TYPES || vkAllocateMemory(device, &allocate, nullptr, &slot.memory) != VK_SUCCESS) {
            slot.memory = nullptr;
            return false;
        }
        if (vkBindBufferMemory(device, slot.buffer, slot.memory, 0) != VK_SUCCESS
            || (host && vkMapMemory(device, slot.memory, 0, VK_WHOLE_SIZE, 0, &slot.mapped) != VK_SUCCESS))
            return false;
        slot.capacity = bytes;
        slot.host     = host;
        slot.coherent = (found & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
        const VkDescriptorBufferInfo where{slot.buffer, 0, VK_WHOLE_SIZE};
        auto                         write = structure<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        write.dstSet                       = slot.set;
        write.descriptorCount              = 1;
        write.descriptorType               = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo                  = &where;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        return true;
    }
    void invalidate(const Slot& slot) {
        if (slot.coherent)
            return;
        auto range   = structure<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
        range.memory = slot.memory;
        range.size   = VK_WHOLE_SIZE;
        vkInvalidateMappedMemoryRanges(device, 1, &range);
    }

    /// The push constants of BoingScene.comp.
    struct Constants {
        std::array<float, 4>         ball;
        std::array<float, 4>         light;
        std::array<std::uint32_t, 4> size;
    };

    /// The shader, once for each pass of the load: the last one is the image.
    void draw(VkCommandBuffer commands, const Slot& slot, const Frame& frame) {
        const auto&     scene = frame.ball;
        const Constants constants{
            {                           scene.ball.x,                             scene.ball.y,                            scene.ball.z, scene.spinCos},
            {                          scene.light.x,                            scene.light.y,                           scene.light.z, scene.spinSin},
            {static_cast<std::uint32_t>(scene.width), static_cast<std::uint32_t>(scene.height), static_cast<std::uint32_t>(scene.glass),             0}
        };
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &slot.set, 0, nullptr);
        vkCmdPushConstants(commands, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
        for (std::uint32_t pass = 0; pass < std::max(1U, frame.passes); ++pass) {
            if (pass > 0)
                memoryBarrier(commands,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              VK_ACCESS_SHADER_WRITE_BIT,
                              VK_ACCESS_SHADER_WRITE_BIT);
            vkCmdDispatch(commands, (constants.size[0] + 7) / 8, (constants.size[1] + 7) / 8, 1);
        }
    }
    void memoryBarrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkPipelineStageFlags to, VkAccessFlags wrote, VkAccessFlags reads) {
        auto barrier          = structure<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        barrier.srcAccessMask = wrote;
        barrier.dstAccessMask = reads;
        vkCmdPipelineBarrier(commands, from, to, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }
    void toHost(VkCommandBuffer commands) {
        memoryBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    }
    void transition(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags before, VkAccessFlags after) {
        auto barrier                = structure<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
        barrier.srcAccessMask       = before;
        barrier.dstAccessMask       = after;
        barrier.oldLayout           = from;
        barrier.newLayout           = to;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image               = image;
        barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    /// The image goes to the compositor, which is not of this Vulkan instance.
    void handOver(VkCommandBuffer commands, VkImage image) {
        auto barrier                = structure<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
        barrier.srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = foreign ? queueFamily : VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = foreign ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_IGNORED;
        barrier.image               = image;
        barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    /// Records, submits and waits, for a probe or a test: not for a frame. Under `gpu`.
    bool runNow(const std::function<void(VkCommandBuffer)>& record) {
        Slot slot;
        bool done = makeSlot(slot);
        if (done) {
            auto begin = structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
            vkBeginCommandBuffer(slot.commands, &begin);
            record(slot.commands);
            vkEndCommandBuffer(slot.commands);
            auto info               = structure<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
            info.commandBufferCount = 1;
            info.pCommandBuffers    = &slot.commands;
            done                    = vkQueueSubmit(queue, 1, &info, slot.fence) == VK_SUCCESS;
            if (done) {
                done = vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 10'000'000'000ULL) == VK_SUCCESS;
                // Nothing of a command still in flight may be destroyed, here or by the caller: a lost device ends this wait too.
                if (!done)
                    vkDeviceWaitIdle(device);
            }
        }
        destroySlot(slot);
        return done || refuse("the command of the engine did not complete");
    }

    /// An image the host does not read and no command writes, of the size and format of the frame; null when the host holds all of
    /// them. Under `gpu`.
    std::shared_ptr<Image> freeImage(const Format& format, std::uint32_t width, std::uint32_t height) {
        std::erase_if(images, [&](const std::shared_ptr<Image>& image) {
            return !image->writing && (image->width != width || image->height != height || image->format != format);
        });
        for (const auto& image : images)
            if (!image->writing && !image->held->inUse && image->width == width && image->height == height && image->format == format)
                return image;
        if (images.size() >= maxImages)
            return nullptr;
        auto made = makeImage(format, width, height);
        if (made)
            images.push_back(made);
        return made;
    }

    /// Submits the frame; false when nothing was submitted (the caller then finishes it).
    bool start(const Frame& frame, webfront::graphics::ImageSink* sink, const std::function<void()>& done) {
        const auto width  = static_cast<std::uint32_t>(std::max(0, frame.ball.width));
        const auto height = static_cast<std::uint32_t>(std::max(0, frame.ball.height));
        if (!sink || width == 0 || height == 0) {
            ++shared->failed;
            shared->fail("a frame with no sink or no size");
            return false;
        }
        std::unique_lock lock{gpu};
        if (!ensureDevice()) {
            ++shared->failed;
            return false;
        }
        std::size_t index = 0;
        while (index < slots.size() && slots[index].busy)
            ++index;
        if (index == slots.size()) {
            ++shared->failed;
            shared->fail("no frame slot is free");
            return false;
        }
        auto& slot = slots[index];
        if (!slot.commands && !makeSlot(slot)) {
            ++shared->failed;
            shared->fail("the frame resources could not be made");
            return false;
        }
        std::shared_ptr<Image> image;
        if (chosen) {
            // The host releases an image when it shows a later one: wait a little for it, and drop the frame rather than block.
            const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
            while (!(image = freeImage(*chosen, width, height))) {
                if (images.size() < maxImages) {
                    ++shared->failed;  // the image could not be made
                    return false;
                }
                lock.unlock();
                {
                    std::unique_lock state{shared->mutex};
                    if (shared->interrupted)
                        return false;
                    shared->changed.wait_until(state, limit);
                }
                lock.lock();
                if (std::chrono::steady_clock::now() >= limit) {
                    ++shared->skipped;
                    return false;
                }
            }
        }
        if (!makeBuffer(slot, static_cast<VkDeviceSize>(width) * height * 4, !chosen)) {
            destroyBuffer(slot);
            ++shared->failed;
            shared->fail("the buffer of the frame could not be made");
            return false;
        }
        vkResetFences(device, 1, &slot.fence);
        vkResetCommandBuffer(slot.commands, 0);
        auto begin  = structure<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(slot.commands, &begin);
        draw(slot.commands, slot, frame);
        if (image) {
            memoryBarrier(slot.commands,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_SHADER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
            // A reused image was released to the foreign queue and is not acquired back: its content is not needed, the transition
            // from UNDEFINED discards it and the copy rewrites all of it. The specification asks to skip the transfer of ownership
            // in that case (Synchronization, "Queue Family Ownership Transfer").
            transition(slot.commands, image->handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent      = {width, height, 1};
            vkCmdCopyBufferToImage(slot.commands, slot.buffer, image->handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            handOver(slot.commands, image->handle);
        } else
            toHost(slot.commands);
        vkEndCommandBuffer(slot.commands);
        auto submitInfo               = structure<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers    = &slot.commands;
        if (const auto sent = vkQueueSubmit(queue, 1, &submitInfo, slot.fence); sent != VK_SUCCESS) {
            ++shared->failed;
            shared->fail("vkQueueSubmit failed (" + std::to_string(sent) + ")");
            return false;
        }
        slot.busy = true;
        if (image)
            image->writing = true;
        {
            const std::scoped_lock state{shared->mutex};
            queued.push_back({index, image, sink, width, height, frame.ball, done});
            if (!waiter.joinable())
                waiter = std::thread([this] {
                    present();
                });
        }
        shared->changed.notify_all();
        return true;
    }

    /// The thread that hands each finished frame to the sink, in the order of the submissions.
    void present() {
        for (;;) {
            Pending next;
            {
                std::unique_lock lock{shared->mutex};
                shared->changed.wait(lock, [&] {
                    return shared->stopWaiter || !queued.empty();
                });
                if (queued.empty())
                    return;
                next = std::move(queued.front());
                queued.pop_front();
            }
            auto&    slot   = slots[next.slot];
            VkResult waited = VK_TIMEOUT;
            while (waited == VK_TIMEOUT)
                waited = vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 100'000'000ULL);
            if (waited == VK_SUCCESS) {
                ++shared->completed;
                hand(next, slot);
            } else {
                ++shared->failed;
                shared->fail("a frame never completed on the GPU (" + std::to_string(waited) + ")");
            }
            {
                const std::scoped_lock lock{gpu};
                slot.busy = false;
                if (next.image)
                    next.image->writing = false;
                next.image.reset();
            }
            finish(next.done);
        }
    }
    /// Without `gpu`: the sink may run `released` callbacks, which take no lock of the engine.
    void hand(const Pending& frame, Slot& slot) {
        std::expected<void, std::string> accepted;
        if (frame.image) {
            const auto held = frame.image->held;
            held->inUse     = true;
            accepted        = frame.sink->presentDmabuf(describe(*frame.image), [held, state = shared] {
                held->inUse = false;
                state->changed.notify_all();
            });
            if (!accepted)
                held->inUse = false;
        } else {
            {
                const std::scoped_lock lock{gpu};
                invalidate(slot);
            }
            accepted = frame.sink->presentCpu(
                {frame.width, frame.height, static_cast<std::size_t>(frame.width) * 4, static_cast<const std::uint8_t*>(slot.mapped)});
        }
        if (accepted) {
            ++shared->presented;
            const std::scoped_lock lock{shared->mutex};
            shared->size  = {frame.width, frame.height};
            shared->scene = frame.scene;
        } else {
            ++shared->refused;
            shared->fail(accepted.error());
        }
    }

    void destroyAll() {
        const std::scoped_lock lock{gpu};
        if (device) {
            vkDeviceWaitIdle(device);
            images.clear();  // the descriptors of the images the host still holds stay open until it releases them
            for (auto& slot : slots)
                destroySlot(slot);
            if (pipeline)
                vkDestroyPipeline(device, pipeline, nullptr);
            if (pipelineLayout)
                vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (descriptors)
                vkDestroyDescriptorPool(device, descriptors, nullptr);
            if (setLayout)
                vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
            if (commandPool)
                vkDestroyCommandPool(device, commandPool, nullptr);
            vkDestroyDevice(device, nullptr);
            device = nullptr;
        }
        if (instance && vkDestroyInstance) {
            vkDestroyInstance(instance, nullptr);
            instance = nullptr;
        }
        // The loader stays loaded: drivers register what must not be unloaded under them.
    }

    std::shared_ptr<Shared>             shared;
    std::mutex                          gpu;  ///< The Vulkan objects below: the submitting thread and the presenting thread.
    void*                               module{nullptr};
    bool                                failedOnce{false};
    bool                                exportable{false};
    bool                                foreign{false};
    std::string                         exportRefusal;
    VkInstance                          instance{nullptr};
    VkPhysicalDevice                    physical{nullptr};
    VkDevice                            device{nullptr};
    VkQueue                             queue{nullptr};
    std::uint32_t                       queueFamily{0};
    VkDescriptorSetLayout               setLayout{nullptr};
    VkPipelineLayout                    pipelineLayout{nullptr};
    VkPipeline                          pipeline{nullptr};
    VkDescriptorPool                    descriptors{nullptr};
    VkCommandPool                       commandPool{nullptr};
    std::array<Slot, maxInFlight>       slots{};
    std::vector<std::shared_ptr<Image>> images;
    std::optional<Format>               chosen;
    std::deque<Pending>                 queued;  ///< Under `shared->mutex`.
    std::thread                         waiter;
};

}  // namespace nativerender

#endif
