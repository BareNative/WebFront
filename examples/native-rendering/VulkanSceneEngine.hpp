// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The Vulkan engine of the common stage: it ray traces the Boing Ball in buffers of its own and gives them to the library's presenter.
// Thread: worker-safe | Alloc: unrestricted
// LLM: Windows, Linux and Android with the same code; no window, swapchain nor DMA-BUF here: VulkanPresenter has them (ADR-034)

// What an application writes to show the images of its Vulkan engine: a device made with the extensions the presenter names, and one
// call for each frame. The engines that present by themselves are VulkanEngine.hpp and VulkanDmabufEngine.hpp.

#pragma once

#include "BoingShaderSpirv.hpp"
#include "Engine.hpp"
#include "GlassPanel.hpp"
#include "GlassShaderSpirv.hpp"
#include "SceneControls.hpp"
#include <webfront/components/graphics/VulkanPresenter.hpp>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if !WEBFRONT_TARGET_WINDOWS
    #include <dlfcn.h>
#endif

namespace nativerender {

class VulkanSceneEngine final : public Engine {
public:
    VulkanSceneEngine() = default;
    ~VulkanSceneEngine() override {
        interrupt();
        presenter.reset();  // waits for its frames: nothing reads the buffers any more
        if (device) {
            on<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(device);
            for (auto& slot : slots)
                clear(slot);
            on<PFN_vkDestroyDescriptorPool>("vkDestroyDescriptorPool")(device, descriptors, nullptr);
            on<PFN_vkDestroyPipeline>("vkDestroyPipeline")(device, pipeline, nullptr);
            on<PFN_vkDestroyPipeline>("vkDestroyPipeline")(device, glassPipeline, nullptr);
            on<PFN_vkDestroyPipelineLayout>("vkDestroyPipelineLayout")(device, layout, nullptr);
            on<PFN_vkDestroyDescriptorSetLayout>("vkDestroyDescriptorSetLayout")(device, setLayout, nullptr);
            on<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(device, pool, nullptr);
            on<PFN_vkDestroyDevice>("vkDestroyDevice")(device, nullptr);
        }
        if (instance)
            call<PFN_vkDestroyInstance>("vkDestroyInstance")(instance, nullptr);
    }

    /// Makes the device, the pipeline and the presenter. Why this machine cannot, empty when it can. Once, before anything else.
    [[nodiscard]] std::string prepare() {
        if (auto missing = makeDevice(); !missing.empty())
            return missing;
        if (!makePipeline())
            return "the device refused the compute shaders of the scene";
        auto made = webfront::graphics::VulkanPresenter::create({.getInstanceProcAddr = get,
                                                                 .instance            = instance,
                                                                 .physicalDevice      = physical,
                                                                 .device              = device,
                                                                 .queue               = queue,
                                                                 .queueFamily         = family,
                                                                 .extensions          = extensions,
                                                                 .queueLock           = &queueLock},
                                                                {.format = redFirst ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM});
        if (!made)
            return made.error();
        presenter.emplace(std::move(*made));
        return {};
    }
    [[nodiscard]] std::string deviceName() const {
        return name;
    }
    /// For `scene::Options::importProbe`, then what the window answered.
    [[nodiscard]] webfront::graphics::ImportProbe importProbe() const {
        return presenter->importProbe();
    }
    void presentAs(webfront::graphics::Presentation presentation) {
        presenter->presentAs(presentation);
    }

    /// The panels of the page under which the next frames have frosted glass. Any thread.
    void setGlass(std::vector<GlassPanel> panels) {
        const std::scoped_lock lock{mutex};
        glass = std::move(panels);
    }
    [[nodiscard]] std::vector<GlassPanel> glassUnder() const {
        const std::scoped_lock lock{mutex};
        return glass;
    }

    void submitTo(const Frame& frame, webfront::graphics::Lease lease, std::function<void()> done) override {
        const auto index = freeSlot();
        if (!index)
            return done();
        auto&      slot  = slots[*index];
        const auto width = static_cast<std::uint32_t>(frame.ball.width), height = static_cast<std::uint32_t>(frame.ball.height);
        if (width == 0 || height == 0 || !record(slot, frame, false)) {
            fail("the frame could not be drawn");
            giveBack(*index);
            return done();
        }
        // The same queue as the presenter's, which copies the buffer after this command.
        const auto shown = presenter->present(std::move(lease),
                                              webfront::graphics::VulkanBuffer{.buffer = slot.image.buffer, .width = width, .height = height},
                                              [this, index = *index, scene = frame.ball, done] {
                                                  {
                                                      const std::scoped_lock lock{mutex};
                                                      latest = scene;
                                                  }
                                                  giveBack(index);
                                                  done();
                                              });
        if (!shown) {  // its reason stays in the presenter
            giveBack(*index);
            done();
        }
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{mutex};
            interrupted = true;
        }
        changed.notify_all();
        if (presenter)
            presenter->stop();
    }

    /// The pixels of `frame` (B, G, R, A in memory order, R, G, B, A on Android) as the shader draws them, to compare them with the reference.
    [[nodiscard]] std::expected<std::vector<std::uint32_t>, std::string> renderToMemory(const Frame& frame) {
        const auto index = freeSlot();
        if (!index)
            return std::unexpected("the engine is stopped");
        auto&                      slot  = slots[*index];
        const auto                 count = static_cast<std::size_t>(frame.ball.width) * static_cast<std::size_t>(frame.ball.height);
        std::vector<std::uint32_t> pixels(count);
        void*                      mapped = nullptr;
        const bool                 read   = record(slot, frame, true) && finished(slot)
                                            && on<PFN_vkMapMemory>("vkMapMemory")(device, slot.image.memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS;
        if (read && mapped) {
            std::memcpy(pixels.data(), mapped, count * sizeof(std::uint32_t));
            on<PFN_vkUnmapMemory>("vkUnmapMemory")(device, slot.image.memory);
        }
        giveBack(*index);
        if (!read)
            return std::unexpected("the frame could not be drawn");
        return pixels;
    }

    [[nodiscard]] webfront::graphics::PresenterStatistics statistics() const {
        return presenter->statistics();
    }
    /// Frames that were neither shown nor dropped for a reason of the window.
    [[nodiscard]] std::uint64_t failedFrames() const {
        const std::scoped_lock lock{mutex};
        return presenter->statistics().failed + failures;
    }
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{mutex};
        return why.empty() ? presenter->lastFailure() : why;
    }
    /// The scene of the latest frame that was shown.
    [[nodiscard]] std::optional<boing::Scene> presentedScene() const {
        const std::scoped_lock lock{mutex};
        return latest;
    }

private:
    /// The bytes that the windows of the system take: those of Android have no swapchain with blue first.
    static constexpr std::uint32_t redFirst = WEBFRONT_TARGET_ANDROID ? 1 : 0;

    /// The push constants of BoingScene.comp. Those of GlassPanel.comp have the same size.
    struct Constants {
        std::array<float, 4>         ball;
        std::array<float, 4>         light;
        std::array<std::uint32_t, 4> size;
    };
    static_assert(sizeof(Constants) == sizeof(GlassPass::Constants));
    struct Storage {
        VkBuffer       buffer{nullptr};
        VkDeviceMemory memory{nullptr};
        VkDeviceSize   bytes{0};
        bool           readable{false};
    };
    struct Slot {
        Storage         image{};
        Storage         copy{};  ///< Of the image, for the glass: only once a panel needs it.
        VkDescriptorSet set{nullptr};
        VkCommandBuffer commands{nullptr};
        VkFence         fence{nullptr};
        bool            pending{false};  ///< Its commands were submitted and not waited for.
        bool            busy{false};     ///< Under `mutex`: lent to the presenter.
    };

    template <typename Function>
    [[nodiscard]] Function call(const char* function) const {
        return reinterpret_cast<Function>(get(instance, function));
    }
    template <typename Function>
    [[nodiscard]] Function on(const char* function) const {
        return reinterpret_cast<Function>(deviceProc(device, function));
    }

    static PFN_vkGetInstanceProcAddr loader() {
#if WEBFRONT_TARGET_WINDOWS
        const auto module = LoadLibraryW(L"vulkan-1.dll");
        return module ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(module, "vkGetInstanceProcAddr"))) : nullptr;
#else
    #if WEBFRONT_TARGET_ANDROID
        void* module = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    #else
        void* module = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    #endif
        return module ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(module, "vkGetInstanceProcAddr")) : nullptr;
#endif
    }

    [[nodiscard]] std::string makeDevice() {
        using webfront::graphics::VulkanPresenter;
        get = loader();
        if (!get)
            return "there is no Vulkan loader on this machine";
        VkApplicationInfo application{};
        application.sType               = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        application.pApplicationName    = "WebFront native rendering";
        application.apiVersion          = VK_API_VERSION_1_2;
        const auto           ofInstance = VulkanPresenter::instanceExtensions();
        VkInstanceCreateInfo wanted{};
        wanted.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        wanted.pApplicationInfo        = &application;
        wanted.enabledExtensionCount   = static_cast<std::uint32_t>(ofInstance.size());
        wanted.ppEnabledExtensionNames = ofInstance.data();
        const auto create              = reinterpret_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance"));
        if (!create || create(&wanted, nullptr, &instance) != VK_SUCCESS)
            return "there is no Vulkan 1.2 driver on this machine";
        std::uint32_t count     = 0;
        const auto    enumerate = call<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices");
        enumerate(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        enumerate(instance, &count, devices.data());
        int best = -1;
        for (const auto candidate : devices) {
            VkPhysicalDeviceProperties properties{};
            call<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(candidate, &properties);
            // A discrete GPU first, whatever order the loader lists them in.
            const int rank = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                             : properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                                               : 1;
            if (const auto computes = computeFamily(candidate); computes && rank > best && properties.apiVersion >= VK_API_VERSION_1_2) {
                best     = rank;
                physical = candidate;
                family   = *computes;
                name     = properties.deviceName;
            }
        }
        if (!physical)
            return "no Vulkan device of this machine can compute the scene and show it";
        const auto              ofDevice = VulkanPresenter::deviceExtensions(get, instance, physical);
        const float             priority = 1.0F;
        VkDeviceQueueCreateInfo queues{};
        queues.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queues.queueFamilyIndex = family;
        queues.queueCount       = 1;
        queues.pQueuePriorities = &priority;
        VkDeviceCreateInfo info{};
        info.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.queueCreateInfoCount    = 1;
        info.pQueueCreateInfos       = &queues;
        info.enabledExtensionCount   = static_cast<std::uint32_t>(ofDevice.size());
        info.ppEnabledExtensionNames = ofDevice.data();
        if (call<PFN_vkCreateDevice>("vkCreateDevice")(physical, &info, nullptr, &device) != VK_SUCCESS) {
            device = nullptr;
            return "the Vulkan device " + name + " could not be opened";
        }
        deviceProc = call<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
        extensions.assign(ofDevice.begin(), ofDevice.end());
        on<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(device, family, 0, &queue);
        return {};
    }
    [[nodiscard]] std::optional<std::uint32_t> computeFamily(VkPhysicalDevice candidate) const {
        const auto    families = call<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
        std::uint32_t count    = 0;
        families(candidate, &count, nullptr);
        std::vector<VkQueueFamilyProperties> properties(count);
        families(candidate, &count, properties.data());
        for (std::uint32_t index = 0; index < count; ++index)
            if ((properties[index].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0 && webfront::graphics::VulkanPresenter::canPresent(get, instance, candidate, index))
                return index;
        return std::nullopt;
    }

    /// The pipeline of a shader, null when the device refuses it.
    [[nodiscard]] VkPipeline compile(const std::uint32_t* words, std::size_t bytes) const {
        VkShaderModuleCreateInfo code{};
        code.sType            = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        code.codeSize         = bytes;
        code.pCode            = words;
        VkShaderModule module = nullptr;
        if (on<PFN_vkCreateShaderModule>("vkCreateShaderModule")(device, &code, nullptr, &module) != VK_SUCCESS)
            return nullptr;
        VkComputePipelineCreateInfo compute{};
        compute.sType        = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        compute.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        compute.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
        compute.stage.module = module;
        compute.stage.pName  = "main";
        compute.layout       = layout;
        VkPipeline result    = nullptr;
        const auto made      = on<PFN_vkCreateComputePipelines>("vkCreateComputePipelines")(device, nullptr, 1, &compute, nullptr, &result);
        on<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(device, module, nullptr);
        return made == VK_SUCCESS ? result : nullptr;
    }
    [[nodiscard]] bool makePipeline() {
        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};  // the image, and its copy that the glass reads
        for (std::uint32_t index = 0; index < bindings.size(); ++index) {
            bindings[index].binding         = index;
            bindings[index].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[index].descriptorCount = 1;
            bindings[index].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo sets{};
        sets.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        sets.bindingCount = static_cast<std::uint32_t>(bindings.size());
        sets.pBindings    = bindings.data();
        const VkPushConstantRange  constants{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants)};
        VkPipelineLayoutCreateInfo layouts{};
        layouts.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layouts.setLayoutCount         = 1;
        layouts.pSetLayouts            = &setLayout;
        layouts.pushConstantRangeCount = 1;
        layouts.pPushConstantRanges    = &constants;
        VkDescriptorPoolSize const size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(slots.size() * bindings.size())};
        VkDescriptorPoolCreateInfo ofSets{};
        ofSets.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        ofSets.maxSets       = static_cast<std::uint32_t>(slots.size());
        ofSets.poolSizeCount = 1;
        ofSets.pPoolSizes    = &size;
        VkCommandPoolCreateInfo ofCommands{};
        ofCommands.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        ofCommands.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        ofCommands.queueFamilyIndex = family;
        if (on<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(device, &sets, nullptr, &setLayout) != VK_SUCCESS
            || on<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(device, &layouts, nullptr, &layout) != VK_SUCCESS
            || on<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool")(device, &ofSets, nullptr, &descriptors) != VK_SUCCESS
            || on<PFN_vkCreateCommandPool>("vkCreateCommandPool")(device, &ofCommands, nullptr, &pool) != VK_SUCCESS)
            return false;
        pipeline      = compile(shaders::boingScene, sizeof(shaders::boingScene));
        glassPipeline = compile(shaders::glassPanel, sizeof(shaders::glassPanel));
        if (!pipeline || !glassPipeline)
            return false;
        for (auto& slot : slots) {
            VkDescriptorSetAllocateInfo set{};
            set.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            set.descriptorPool     = descriptors;
            set.descriptorSetCount = 1;
            set.pSetLayouts        = &setLayout;
            VkCommandBufferAllocateInfo commands{};
            commands.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            commands.commandPool        = pool;
            commands.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            commands.commandBufferCount = 1;
            VkFenceCreateInfo fence{};
            fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            if (on<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(device, &set, &slot.set) != VK_SUCCESS
                || on<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(device, &commands, &slot.commands) != VK_SUCCESS
                || on<PFN_vkCreateFence>("vkCreateFence")(device, &fence, nullptr, &slot.fence) != VK_SUCCESS)
                return false;
        }
        return true;
    }

    /// A slot nobody uses, waited for; nothing once the engine is interrupted.
    [[nodiscard]] std::optional<std::size_t> freeSlot() {
        std::unique_lock           lock{mutex};
        std::optional<std::size_t> found;
        changed.wait(lock, [&] {
            for (std::size_t index = 0; index < slots.size() && !found; ++index)
                if (!slots[index].busy)
                    found = index;
            return interrupted || found.has_value();
        });
        if (interrupted)
            return std::nullopt;
        slots[*found].busy = true;
        return found;
    }
    void giveBack(std::size_t index) {
        {
            const std::scoped_lock lock{mutex};
            slots[index].busy = false;
        }
        changed.notify_all();
    }
    void fail(std::string reason) {
        const std::scoped_lock lock{mutex};
        ++failures;
        why = std::move(reason);
    }

    void clear(Slot& slot) {
        on<PFN_vkDestroyFence>("vkDestroyFence")(device, slot.fence, nullptr);
        for (const auto& storage : {slot.image, slot.copy}) {
            on<PFN_vkDestroyBuffer>("vkDestroyBuffer")(device, storage.buffer, nullptr);
            on<PFN_vkFreeMemory>("vkFreeMemory")(device, storage.memory, nullptr);
        }
    }
    /// Waits for the commands of the slot: a frame that the presenter refused may still be drawn.
    [[nodiscard]] bool finished(Slot& slot) {
        if (slot.pending && on<PFN_vkWaitForFences>("vkWaitForFences")(device, 1, &slot.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
            return false;
        slot.pending = false;
        return true;
    }
    /// The buffer behind `binding` of the shaders of the slot.
    [[nodiscard]] bool makeBuffer(const Slot& slot, Storage& storage, std::uint32_t binding, VkDeviceSize bytes, bool readable) {
        if (storage.buffer && storage.bytes == bytes && storage.readable == readable)
            return true;
        on<PFN_vkDestroyBuffer>("vkDestroyBuffer")(device, std::exchange(storage.buffer, nullptr), nullptr);
        on<PFN_vkFreeMemory>("vkFreeMemory")(device, std::exchange(storage.memory, nullptr), nullptr);
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size  = bytes;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (on<PFN_vkCreateBuffer>("vkCreateBuffer")(device, &info, nullptr, &storage.buffer) != VK_SUCCESS)
            return false;
        VkMemoryRequirements needs{};
        on<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(device, storage.buffer, &needs);
        VkPhysicalDeviceMemoryProperties memory{};
        call<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(physical, &memory);
        const VkMemoryPropertyFlags wanted = readable ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        std::uint32_t               type   = 0;
        while (type < memory.memoryTypeCount && ((needs.memoryTypeBits & (1U << type)) == 0 || (memory.memoryTypes[type].propertyFlags & wanted) != wanted))
            ++type;
        VkMemoryAllocateInfo allocate{};
        allocate.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize  = needs.size;
        allocate.memoryTypeIndex = type;
        if (type == memory.memoryTypeCount || on<PFN_vkAllocateMemory>("vkAllocateMemory")(device, &allocate, nullptr, &storage.memory) != VK_SUCCESS
            || on<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device, storage.buffer, storage.memory, 0) != VK_SUCCESS)
            return false;
        storage.bytes    = bytes;
        storage.readable = readable;
        const VkDescriptorBufferInfo whole{storage.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet         write{};
        write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet          = slot.set;
        write.dstBinding      = binding;
        write.descriptorCount = 1;
        write.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo     = &whole;
        on<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets")(device, 1, &write, 0, nullptr);
        return true;
    }

    /// Submits the drawing of `frame` in the buffer of the slot.
    [[nodiscard]] bool record(Slot& slot, const Frame& frame, bool readable) {
        const auto width = static_cast<std::uint32_t>(frame.ball.width), height = static_cast<std::uint32_t>(frame.ball.height);
        const auto bytes = VkDeviceSize{width} * height * 4;
        if (!finished(slot) || !makeBuffer(slot, slot.image, 0, bytes, readable))
            return false;
        std::vector<GlassPass> panels;
        for (const auto& panel : glassUnder())
            if (const auto pass = glassPass(panel, width, height); pass.across > 0)
                panels.push_back(pass);
        if (!panels.empty() && !makeBuffer(slot, slot.copy, 1, bytes, false))
            return false;
        on<PFN_vkResetFences>("vkResetFences")(device, 1, &slot.fence);
        on<PFN_vkResetCommandBuffer>("vkResetCommandBuffer")(slot.commands, 0);
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (on<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(slot.commands, &begin) != VK_SUCCESS)
            return false;
        const auto&     scene = frame.ball;
        const Constants constants{
            { scene.ball.x,  scene.ball.y,                            scene.ball.z, scene.spinCos},
            {scene.light.x, scene.light.y,                           scene.light.z, scene.spinSin},
            {        width,        height, static_cast<std::uint32_t>(scene.glass),      redFirst}
        };
        on<PFN_vkCmdBindPipeline>("vkCmdBindPipeline")(slot.commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        on<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(slot.commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &slot.set, 0, nullptr);
        on<PFN_vkCmdPushConstants>("vkCmdPushConstants")(slot.commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
        const auto after = [&](VkPipelineStageFlags from, VkAccessFlags wrote, VkPipelineStageFlags to, VkAccessFlags access) {
            VkMemoryBarrier barrier{};
            barrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            barrier.srcAccessMask = wrote;
            barrier.dstAccessMask = access;
            on<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(slot.commands, from, to, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        };
        const auto written = [&](VkPipelineStageFlags to, VkAccessFlags access) {
            after(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, to, access);
        };
        // The load of the frame is how many times the shading is done: the last pass is the image.
        for (std::uint32_t pass = 0; pass < std::max(1U, frame.passes); ++pass) {
            if (pass > 0)
                written(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
            on<PFN_vkCmdDispatch>("vkCmdDispatch")(slot.commands, (width + 7) / 8, (height + 7) / 8, 1);
        }
        if (!panels.empty()) {  // each panel reads the scene without any
            written(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            const VkBufferCopy whole{0, 0, bytes};
            on<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer")(slot.commands, slot.image.buffer, slot.copy.buffer, 1, &whole);
            after(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
            on<PFN_vkCmdBindPipeline>("vkCmdBindPipeline")(slot.commands, VK_PIPELINE_BIND_POINT_COMPUTE, glassPipeline);
        }
        for (const auto& panel : panels) {
            written(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            on<PFN_vkCmdPushConstants>("vkCmdPushConstants")(slot.commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(panel.constants), &panel.constants);
            on<PFN_vkCmdDispatch>("vkCmdDispatch")(slot.commands, panel.across, panel.down, 1);
        }
        if (readable)
            written(VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        else
            written(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        if (on<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(slot.commands) != VK_SUCCESS)
            return false;
        VkSubmitInfo submit{};
        submit.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers    = &slot.commands;
        const std::scoped_lock lock{queueLock};
        slot.pending = on<PFN_vkQueueSubmit>("vkQueueSubmit")(queue, 1, &submit, slot.fence) == VK_SUCCESS;
        return slot.pending;
    }

    PFN_vkGetInstanceProcAddr get{nullptr};
    PFN_vkGetDeviceProcAddr   deviceProc{nullptr};
    VkInstance                instance{nullptr};
    VkPhysicalDevice          physical{nullptr};
    VkDevice                  device{nullptr};
    VkQueue                   queue{nullptr};
    std::uint32_t             family{0};
    std::vector<std::string>  extensions{};
    std::string               name{};
    std::mutex                queueLock{};
    VkDescriptorSetLayout     setLayout{nullptr};
    VkPipelineLayout          layout{nullptr};
    VkPipeline                pipeline{nullptr};
    VkPipeline                glassPipeline{nullptr};
    VkDescriptorPool          descriptors{nullptr};
    VkCommandPool             pool{nullptr};
    std::array<Slot, 3>       slots{};

    mutable std::mutex          mutex{};
    std::condition_variable     changed{};
    bool                        interrupted{false};
    std::uint64_t               failures{0};
    std::string                 why{};
    std::optional<boing::Scene> latest{};
    std::vector<GlassPanel>     glass{};

    std::optional<webfront::graphics::VulkanPresenter> presenter{};
};

}  // namespace nativerender
