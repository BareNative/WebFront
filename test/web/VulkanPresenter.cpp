// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: The Vulkan presenter, driven by a small engine of its own: into a simulated sink, then into the common scene window (ADR-034, #1192).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes sink (Linux, no toolkit), window, window-copy (Linux); the engine lends its device and never presents; exit 77 without a Vulkan device, unless
// WEBFRONT_TEST_VULKAN=require

#include "../driver/TestFrontend.hpp"
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/components/graphics/VulkanPresenter.hpp>
#include <webfront/frontend/SceneWindow.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/WebFront.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if WEBFRONT_TARGET_LINUX
    #include <dlfcn.h>
#endif

namespace {

namespace gfx   = webfront::graphics;
namespace scene = webfront::scene;
using App       = webfront::WebFrontWithFrontend<webfront::frontend::ServerOnlyFrontend>;
using namespace std::chrono_literals;

struct Skip {
    std::string why;
};

void require(bool condition, const std::string& what) {
    if (!condition)
        throw std::runtime_error(what);
}

template <typename Turn, typename Done>
bool until(Turn&& turn, Done&& done, std::chrono::milliseconds within = 10s) {
    for (const auto limit = std::chrono::steady_clock::now() + within; !done();) {
        if (std::chrono::steady_clock::now() >= limit)
            return false;
        turn();
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

template <typename Structure>
Structure vk(VkStructureType type) {
    return gfx::detail::vulkanStructure<Structure>(type);
}
void ok(VkResult result, const char* what) {
    require(result == VK_SUCCESS, std::string(what) + " failed (" + std::to_string(result) + ")");
}

PFN_vkGetInstanceProcAddr loader() {
#if WEBFRONT_TARGET_WINDOWS
    const auto library = LoadLibraryW(L"vulkan-1.dll");
    return library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(library, "vkGetInstanceProcAddr"))) : nullptr;
#else
    void* const library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    return library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr")) : nullptr;
#endif
}

/// 0xRRGGBB of the four quarters of a frame: a copy that turns, crops or swaps anything shows.
constexpr std::array<std::uint32_t, 4> quarters{0xE02020, 0x20C040, 0x2040E0, 0xE0C020};

/// An engine that knows nothing of windows: its device, and frames made of four quarters.
class Engine {
public:
    PFN_vkGetInstanceProcAddr get{loader()};
    VkInstance                instance{nullptr};
    VkPhysicalDevice          physical{nullptr};
    VkDevice                  device{nullptr};
    VkQueue                   queue{nullptr};
    std::uint32_t             family{0};
    std::vector<std::string>  extensions{};
    std::mutex                queueLock{};

    Engine() {
        if (!get)
            throw Skip{"no Vulkan loader on this machine"};
        auto application             = vk<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        application.apiVersion       = VK_API_VERSION_1_2;
        const auto instanceNames     = gfx::VulkanPresenter::instanceExtensions();
        auto       info              = vk<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        info.pApplicationInfo        = &application;
        info.enabledExtensionCount   = static_cast<std::uint32_t>(instanceNames.size());
        info.ppEnabledExtensionNames = instanceNames.data();
        const auto create            = reinterpret_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance"));
        if (!create || create(&info, nullptr, &instance) != VK_SUCCESS)
            throw Skip{"no Vulkan 1.2 driver on this machine"};
        std::uint32_t count = 0;
        call<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices")(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        call<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices")(instance, &count, devices.data());
        for (const auto candidate : devices)
            for (std::uint32_t index = 0; index < 4 && !physical; ++index)
                if (gfx::VulkanPresenter::canPresent(get, instance, candidate, index)) {
                    physical = candidate;
                    family   = index;
                }
        if (!physical)
            throw Skip{"no Vulkan device can present on this machine"};
        VkPhysicalDeviceProperties properties{};
        call<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(physical, &properties);
        std::cout << "device " << properties.deviceName << '\n';
        const auto  names            = gfx::VulkanPresenter::deviceExtensions(get, instance, physical);
        const float priority         = 1.F;
        auto        queueInfo        = vk<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        queueInfo.queueFamilyIndex   = family;
        queueInfo.queueCount         = 1;
        queueInfo.pQueuePriorities   = &priority;
        auto made                    = vk<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        made.queueCreateInfoCount    = 1;
        made.pQueueCreateInfos       = &queueInfo;
        made.enabledExtensionCount   = static_cast<std::uint32_t>(names.size());
        made.ppEnabledExtensionNames = names.data();
        ok(call<PFN_vkCreateDevice>("vkCreateDevice")(physical, &made, nullptr, &device), "vkCreateDevice");
        extensions.assign(names.begin(), names.end());
        on<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(device, family, 0, &queue);
        auto pools             = vk<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pools.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pools.queueFamilyIndex = family;
        ok(on<PFN_vkCreateCommandPool>("vkCreateCommandPool")(device, &pools, nullptr, &pool), "vkCreateCommandPool");
    }
    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;
    ~Engine() {
        if (device) {
            on<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(device);
            frames.clear();
            on<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(device, pool, nullptr);
            on<PFN_vkDestroyDevice>("vkDestroyDevice")(device, nullptr);
        }
        if (instance)
            call<PFN_vkDestroyInstance>("vkDestroyInstance")(instance, nullptr);
    }

    [[nodiscard]] gfx::VulkanDevice lend() {
        return {.getInstanceProcAddr = get,
                .instance            = instance,
                .physicalDevice      = physical,
                .device              = device,
                .queue               = queue,
                .queueFamily         = family,
                .extensions          = extensions,
                .queueLock           = &queueLock};
    }
    template <typename Function>
    [[nodiscard]] Function call(const char* name) const {
        return reinterpret_cast<Function>(get(instance, name));
    }
    template <typename Function>
    [[nodiscard]] Function on(const char* name) const {
        return reinterpret_cast<Function>(call<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr")(device, name));
    }

    /// A frame of the engine: its pixels in a buffer, and copied by its own commands in an image.
    struct Frame {
        Engine&           engine;
        std::uint32_t     width, height, row;
        VkBuffer          buffer{nullptr};
        VkDeviceMemory    bufferMemory{nullptr};
        VkImage           image{nullptr};
        VkDeviceMemory    imageMemory{nullptr};
        VkCommandBuffer   commands{nullptr};
        VkSemaphore       ready{nullptr};
        std::atomic<bool> lent{false};

        Frame(Engine& owner, VkFormat format, std::uint32_t w, std::uint32_t h) : engine(owner), width(w), height(h), row(w + 16) {
            auto bufferInfo  = vk<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
            bufferInfo.size  = VkDeviceSize{row} * height * 4;
            bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            ok(engine.on<PFN_vkCreateBuffer>("vkCreateBuffer")(engine.device, &bufferInfo, nullptr, &buffer), "vkCreateBuffer");
            VkMemoryRequirements needs{};
            engine.on<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(engine.device, buffer, &needs);
            bufferMemory = engine.allocate(needs, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            ok(engine.on<PFN_vkBindBufferMemory>("vkBindBufferMemory")(engine.device, buffer, bufferMemory, 0), "vkBindBufferMemory");
            void* mapped = nullptr;
            ok(engine.on<PFN_vkMapMemory>("vkMapMemory")(engine.device, bufferMemory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
            const bool red = format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB;
            const auto to  = static_cast<std::uint32_t*>(mapped);
            if (!to)
                throw std::runtime_error("vkMapMemory gave no address");
            for (std::uint32_t y = 0; y < height; ++y)
                for (std::uint32_t x = 0; x < row; ++x) {
                    const auto rgb               = x >= width ? 0xFF00FFU : quarters[(y * 2 / height) * 2 + x * 2 / width];
                    to[std::size_t{y} * row + x] = 0xFF000000U | (red ? ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | (rgb >> 16) : rgb);
                }
            engine.on<PFN_vkUnmapMemory>("vkUnmapMemory")(engine.device, bufferMemory);

            auto imageInfo        = vk<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
            imageInfo.imageType   = VK_IMAGE_TYPE_2D;
            imageInfo.format      = format;
            imageInfo.extent      = {width, height, 1};
            imageInfo.mipLevels   = 1;
            imageInfo.arrayLayers = 1;
            imageInfo.samples     = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.usage       = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            ok(engine.on<PFN_vkCreateImage>("vkCreateImage")(engine.device, &imageInfo, nullptr, &image), "vkCreateImage");
            engine.on<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(engine.device, image, &needs);
            imageMemory = engine.allocate(needs, 0);
            ok(engine.on<PFN_vkBindImageMemory>("vkBindImageMemory")(engine.device, image, imageMemory, 0), "vkBindImageMemory");
            auto allocate               = vk<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
            allocate.commandPool        = engine.pool;
            allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1;
            ok(engine.on<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(engine.device, &allocate, &commands), "vkAllocateCommandBuffers");
            const auto semaphore = vk<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
            ok(engine.on<PFN_vkCreateSemaphore>("vkCreateSemaphore")(engine.device, &semaphore, nullptr, &ready), "vkCreateSemaphore");
        }
        Frame(const Frame&)            = delete;
        Frame& operator=(const Frame&) = delete;
        ~Frame() {
            engine.on<PFN_vkDestroySemaphore>("vkDestroySemaphore")(engine.device, ready, nullptr);
            engine.on<PFN_vkDestroyImage>("vkDestroyImage")(engine.device, image, nullptr);
            engine.on<PFN_vkFreeMemory>("vkFreeMemory")(engine.device, imageMemory, nullptr);
            engine.on<PFN_vkDestroyBuffer>("vkDestroyBuffer")(engine.device, buffer, nullptr);
            engine.on<PFN_vkFreeMemory>("vkFreeMemory")(engine.device, bufferMemory, nullptr);
        }

        /// Submits the drawing of the image, which ends in the layout the engine works in, signaling `ready` when asked.
        void draw(bool signal) {
            engine.settle();  // a test has the time: its commands are never recorded while they run
            engine.on<PFN_vkResetCommandBuffer>("vkResetCommandBuffer")(commands, 0);
            auto begin  = vk<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            engine.on<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(commands, &begin);
            const auto transition = [&](VkImageLayout from, VkImageLayout to) {
                auto barrier                = vk<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
                barrier.srcAccessMask       = VK_ACCESS_MEMORY_WRITE_BIT;
                barrier.dstAccessMask       = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
                barrier.oldLayout           = from;
                barrier.newLayout           = to;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image               = image;
                barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                engine.on<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(commands,
                                                                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                                                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                                                            0,
                                                                            0,
                                                                            nullptr,
                                                                            0,
                                                                            nullptr,
                                                                            1,
                                                                            &barrier);
            };
            transition(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkBufferImageCopy region{};
            region.bufferRowLength  = row;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent      = {width, height, 1};
            engine.on<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(commands, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            ok(engine.on<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(commands), "vkEndCommandBuffer");
            auto submit                 = vk<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
            submit.commandBufferCount   = 1;
            submit.pCommandBuffers      = &commands;
            submit.signalSemaphoreCount = signal ? 1U : 0U;
            submit.pSignalSemaphores    = &ready;
            const std::scoped_lock lock{engine.queueLock};
            ok(engine.on<PFN_vkQueueSubmit>("vkQueueSubmit")(engine.queue, 1, &submit, nullptr), "vkQueueSubmit");
        }
        [[nodiscard]] gfx::VulkanImage asImage(bool signaled = false) const {
            return {.image = image, .width = width, .height = height, .layout = VK_IMAGE_LAYOUT_GENERAL, .ready = signaled ? ready : nullptr};
        }
        [[nodiscard]] gfx::VulkanBuffer asBuffer() const {
            return {.buffer = buffer, .offset = 0, .width = width, .height = height, .rowLength = row, .ready = nullptr};
        }
    };
    /// Waits for the engine's own commands: a frame that was refused is drawn again.
    void settle() {
        const std::scoped_lock lock{queueLock};
        on<PFN_vkQueueWaitIdle>("vkQueueWaitIdle")(queue);
    }
    /// A frame that the presenter does not read, of this size: it stays the engine's until the end.
    Frame& frame(VkFormat format, std::uint32_t width, std::uint32_t height) {
        for (auto& [of, made] : frames)
            if (of == format && made->width == width && made->height == height && !made->lent)
                return *made;
        frames.emplace_back(format, std::make_unique<Frame>(*this, format, width, height));
        return *frames.back().second;
    }

private:
    VkDeviceMemory allocate(const VkMemoryRequirements& needs, VkMemoryPropertyFlags wanted) {
        VkPhysicalDeviceMemoryProperties memory{};
        call<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(physical, &memory);
        std::uint32_t type = 0;
        while (type < memory.memoryTypeCount && (!(needs.memoryTypeBits & (1U << type)) || (memory.memoryTypes[type].propertyFlags & wanted) != wanted))
            ++type;
        require(type < memory.memoryTypeCount, "the engine found no memory of the type it needs");
        auto info            = vk<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        info.allocationSize  = needs.size;
        info.memoryTypeIndex = type;
        VkDeviceMemory made  = nullptr;
        ok(on<PFN_vkAllocateMemory>("vkAllocateMemory")(device, &info, nullptr, &made), "vkAllocateMemory");
        return made;
    }

    VkCommandPool                                           pool{nullptr};
    std::deque<std::pair<VkFormat, std::unique_ptr<Frame>>> frames;
};

gfx::VulkanPresenter presenterOf(Engine& engine, gfx::VulkanPresenter::Options options = {}) {
    auto made = gfx::VulkanPresenter::create(engine.lend(), options);
    require(made.has_value(), made ? "" : "no presenter: " + made.error());
    return std::move(*made);
}

bool sameColour(std::uint32_t found, std::uint32_t wanted) {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 24)
            return false;
    return true;
}

#if WEBFRONT_TARGET_LINUX
/// A host that keeps what it is given.
class KeepingSink final : public gfx::ImageSink {
public:
    std::vector<gfx::DmabufFormat>     formats{};
    std::mutex                         mutex{};
    std::vector<std::uint32_t>         pixels{};
    std::uint32_t                      width{0}, height{0};
    std::vector<std::function<void()>> reading{};
    std::uint64_t                      modifier{0};
    bool                               refuses{false};

    [[nodiscard]] std::vector<gfx::DmabufFormat> dmabufFormats() const override {
        return formats;
    }
    [[nodiscard]] std::expected<void, std::string> presentDmabuf(const gfx::DmabufImage& image, std::function<void()> released) override {
        const std::scoped_lock lock{mutex};
        require(!image.planes.empty() && image.planes.front().fd >= 0, "an image without a descriptor");
        width    = image.width;
        height   = image.height;
        modifier = image.modifier;
        reading.push_back(std::move(released));
        return {};
    }
    [[nodiscard]] std::expected<void, std::string> presentCpu(const gfx::CpuImage& image) override {
        const std::scoped_lock lock{mutex};
        if (refuses)
            return std::unexpected("the sink refuses");
        width  = image.width;
        height = image.height;
        pixels.resize(std::size_t{width} * height);
        for (std::uint32_t y = 0; y < height; ++y)
            std::memcpy(pixels.data() + std::size_t{y} * width, image.pixels + y * image.stride, std::size_t{width} * 4);
        return {};
    }
    [[nodiscard]] std::string lastFailure() override {
        return {};
    }
};

/// No toolkit: what the presenter copies, refuses and gives back.
int sink() {
    Engine                 engine;
    KeepingSink            shown;
    gfx::testing::TestLoop loop;
    const auto             container = gfx::testing::TestContainer::make();
    gfx::AttachOptions     wanted;
    auto                   attached = gfx::Session::attach(loop.executor(), container, std::move(wanted));
    require(attached.has_value(), "the session was not attached");
    const auto announce = [&](gfx::SurfaceKind kind) {
        auto surface      = container->makeSurface();
        surface.kind      = kind;
        surface.handle    = &shown;
        const auto events = container->events();
        require(events != nullptr, "nothing watches the container");
        const auto generation = events->surfaceAvailable(std::move(surface));
        require(generation.has_value(), "the surface was refused");
        return *generation;
    };
    auto       generation = announce(gfx::SurfaceKind::imageSink);
    const auto surface    = attached->surface();
    const auto borrow     = [&] {
        auto lease = surface.borrow();
        require(lease.has_value(), "the surface could not be borrowed");
        return std::move(*lease);
    };
    const auto idle = [&] {
        loop.runUntilIdle();
    };

    for (const auto format : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB}) {
        auto  presenter = presenterOf(engine, {.format = format});
        auto& frame     = engine.frame(format, 33, 20);
        int   done      = 0;
        // Nothing was negotiated: the presenter does not copy by the CPU by itself.
        frame.draw(false);
        const auto unasked = presenter.present(borrow(), frame.asImage(), [&] {
            ++done;
        });
        require(!unasked && !unasked.error().transient && unasked.error().reason.find("presentAs") != std::string::npos,
                "a host that imports nothing was given a copy unasked");
        presenter.presentAs(gfx::Presentation::cpuImageCopy);
        for (const int way : {0, 1, 2}) {
            std::atomic<int> ended{0};
            {
                const std::scoped_lock lock{shown.mutex};
                shown.pixels.clear();
            }
            frame.draw(way == 1);
            const auto finished = [&] {
                ++ended;
            };
            const auto given = way == 2 ? presenter.present(borrow(), frame.asBuffer(), finished)
                                        : presenter.present(borrow(), frame.asImage(way == 1), finished);
            require(given.has_value(), given ? "" : "refused: " + given.error().reason);
            require(until(idle,
                          [&] {
                              return ended == 1;
                          }),
                    "the engine did not get its image back");
            const std::scoped_lock lock{shown.mutex};
            require(shown.width == 33 && shown.height == 20 && shown.pixels.size() == 33 * 20, "the size changed on the way");
            for (std::uint32_t y = 0; y < 20; ++y)
                for (std::uint32_t x = 0; x < 33; ++x) {
                    const auto read = shown.pixels[std::size_t{y} * 33 + x];
                    require(read == (0xFF000000U | quarters[(y * 2 / 20) * 2 + x * 2 / 33]),
                            "way " + std::to_string(way) + ", pixel " + std::to_string(x) + "," + std::to_string(y) + " is " + std::to_string(read));
                }
        }
        require(done == 0 && presenter.statistics().presented == 3 && presenter.statistics().failed == 1, "the frames are not counted as they went");
        require(!presenter.present(borrow(), gfx::VulkanImage{}, {}) && !presenter.present(borrow(), gfx::VulkanBuffer{}, {}), "a frame of nothing was taken");
    }

    // A host that holds every image: the frame is dropped, not waited for, and shown again once one comes back.
    {
        auto                           presenter = presenterOf(engine);
        std::vector<gfx::DmabufFormat> accepted;
        for (const auto fourcc : {gfx::fourccXrgb8888, gfx::fourccArgb8888})
            accepted.push_back({fourcc, 0});
        const auto probe = presenter.importProbe();
        const auto first = probe(accepted, 0);
        if (!first || !*first)
            std::cout << "NOT VERIFIED: this device exports no linear DMA-BUF: " << (first ? "none is accepted" : first.error()) << '\n';
        else {
            require((*first)->image.width > 0 && (*first)->centre == 0xFF3366CC && (*first)->released, "the proof is not an image");
            (*first)->released();
            require(probe(accepted, 99).has_value() && !*probe(accepted, 99), "there is no hundredth format");
            shown.formats = {
                {(*first)->image.fourcc, (*first)->image.modifier}
            };
            auto&             frame = engine.frame(VK_FORMAT_B8G8R8A8_UNORM, 64, 48);
            std::size_t       taken = 0;
            gfx::NotPresented why;
            for (; taken < 40; ++taken) {
                std::atomic<bool> ended{false};
                frame.draw(false);
                const auto given = presenter.present(borrow(), frame.asImage(), [&] {
                    ended = true;
                });
                if (!given) {
                    why = given.error();
                    break;
                }
                require(until(idle,
                              [&] {
                                  return ended.load();
                              }),
                        "an imported frame never ended");
            }
            require(taken >= 3 && taken < 40 && why.transient, "a host that holds every image does not drop the next frame: " + why.reason);
            std::vector<std::function<void()>> back;
            {
                const std::scoped_lock lock{shown.mutex};
                back.swap(shown.reading);
            }
            back.front()();
            back.erase(back.begin());
            frame.draw(false);
            require(presenter.present(borrow(), frame.asImage(), {}).has_value(), "an image that came back is not used again");
            presenter = presenterOf(engine);  // the host still reads images of the one that goes
            for (const auto& released : back)
                released();
            require(!probe(accepted, 0), "the proof outlived its presenter");
        }
    }

    // A frame presented by the end of the previous one, with a single frame in flight.
    {
        auto  presenter = presenterOf(engine, {.framesInFlight = 1});
        auto& frame     = engine.frame(VK_FORMAT_B8G8R8A8_UNORM, 64, 48);
        presenter.presentAs(gfx::Presentation::cpuImageCopy);
        std::atomic<int>      chained{0};
        std::function<void()> next = [&] {
            if (++chained < 4) {
                frame.draw(false);
                if (!presenter.present(borrow(), frame.asImage(), next))
                    chained = -100;
            }
        };
        frame.draw(false);
        require(presenter.present(borrow(), frame.asImage(), next).has_value(), "the first frame of a chain was refused");
        require(until(idle,
                      [&] {
                          return chained == 4;
                      }),
                "the end of a frame cannot present the next one");
    }

    // What the host takes back, and the end.
    {
        auto  presenter = presenterOf(engine);
        auto& frame     = engine.frame(VK_FORMAT_B8G8R8A8_UNORM, 64, 48);
        presenter.presentAs(gfx::Presentation::cpuImageCopy);
        auto stale = borrow();
        require(container->loseSurface(generation), "the surface was not lost");
        frame.draw(false);
        const auto late = presenter.present(std::move(stale), frame.asImage(), {});
        require(!late && late.error().transient, "a revoked surface was drawn into");
        require(until(idle,
                      [&] {
                          return container->resources().surfaces == 0;
                      }),
                "the lease of the revoked surface did not come back");
        generation    = announce(gfx::SurfaceKind::win32Window);
        const auto no = presenter.present(borrow(), frame.asImage(), {});
        require(!no && !no.error().transient, "a surface of another system was drawn into");
        require(container->loseSurface(generation), "the surface was not lost");
        generation    = announce(gfx::SurfaceKind::imageSink);
        shown.refuses = true;
        std::atomic<bool> ended{false};
        require(presenter
                    .present(borrow(),
                             frame.asImage(),
                             [&] {
                                 ended = true;
                             })
                    .has_value(),
                "a frame was refused before the host was asked");
        require(until(idle,
                      [&] {
                          return ended.load();
                      })
                    && presenter.statistics().dropped >= 1 && presenter.lastFailure() == "the sink refuses",
                "the refusal of the host is lost");
        presenter.stop();
        const auto stopped = presenter.present(borrow(), frame.asImage(), {});
        require(!stopped && stopped.error().transient, "a stopped presenter presents");
    }
    require(container->loseSurface(generation), "the surface was not lost");
    require(until(idle,
                  [&] {
                      return container->resources().surfaces == 0;
                  }),
            "a lease did not come back");
    const auto unfit = gfx::VulkanPresenter::create(engine.lend(), {.format = VK_FORMAT_R16G16B16A16_SFLOAT});
    require(!unfit && !gfx::VulkanPresenter::create({}), "a presenter was made of nothing");
    return 0;
}
#endif

/// The window of the system, with the images imported where that is proved, or copied when `copy`.
int window(bool copy) {
    Engine           engine;
    auto             presenter = presenterOf(engine);
    std::atomic<int> embedded{0};
    App              app{webfront::WebFrontConfig{.port = "0"}};
    app.onUIStarted([&](App::UI ui) {
        if (ui.isEmbeddedView())
            ++embedded;
        ui.addScript("document.body.innerHTML = ''; document.documentElement.style.background = document.body.style.background = '#101010';");
    });
    app.start();

    scene::Options options;
    options.width           = 900;
    options.height          = 520;
    options.panelWidth      = 300;
    options.url             = "http://127.0.0.1:" + std::string(app.port()) + "/";
    options.proofs          = app.viewProofs();
    options.cpuCopyFallback = true;
    if (!copy)
        options.importProbe = presenter.importProbe();
    auto opened = scene::Window::open(std::move(options));
    if (!opened) {
        if (opened.error().reason.find("WebView2 runtime") != std::string::npos)
            throw Skip{opened.error().reason};
        throw std::runtime_error("the window was not opened, step " + std::string(toString(opened.error().step)) + ": " + opened.error().reason);
    }
    auto& view = *opened;
    for (const auto& refused : view.refused())
        std::cout << toString(refused.step) << ": " << refused.reason << '\n';
    presenter.presentAs(view.configuration().presentation);
    std::cout << "presentation " << toString(view.configuration().presentation) << '\n';

    // The loop of an engine: it borrows, draws at the size of the surface and gives its image.
    std::atomic<bool>          stop{false};
    std::atomic<std::uint64_t> given{0}, back{0};
    std::string                broken;
    std::thread                loop{[&, surface = view.surface()] {
        const scene::EngineThread scope;
        try {
            for (std::uint64_t seen = 0; !stop;) {
                auto lease = surface.borrow();
                if (!lease) {
                    seen = surface.wait(seen, 20ms).revision;
                    continue;
                }
                const auto pixels = surface.snapshot().geometry.value_or(gfx::Geometry{}).pixels();
                if (pixels.width <= 0 || pixels.height <= 0)
                    continue;
                auto& frame = engine.frame(VK_FORMAT_B8G8R8A8_UNORM, static_cast<std::uint32_t>(pixels.width), static_cast<std::uint32_t>(pixels.height));
                frame.lent  = true;
                frame.draw(false);
                const auto shown = presenter.present(std::move(*lease), frame.asImage(), [&] {
                    frame.lent = false;
                    ++back;
                });
                if (shown)
                    ++given;
                else {
                    frame.lent = false;
                    if (!shown.error().transient)
                        throw std::runtime_error("a frame failed: " + shown.error().reason);
                }
                std::this_thread::sleep_for(4ms);
            }
        } catch (const std::exception& error) {
            broken = error.what();
            stop   = true;
        }
    }};
    const auto                 turn = [&] {
        view.pump();
    };
    std::string found;
    const auto  drawn = [&] {
        const auto content  = view.renderContent(1s);
        const auto geometry = view.surface().snapshot().geometry;
        if (!content || !geometry) {
            found = content ? "no geometry" : content.error();
            return false;
        }
        const int  width = static_cast<int>(geometry->bounds.width), height = static_cast<int>(geometry->bounds.height);
        const auto at = [&](int x, int y) {
            return content->at(x, y);
        };
        const std::array read{at(width / 4, height / 4), at(width * 3 / 4, height / 4), at(width / 4, height * 3 / 4), at(width * 3 / 4, height * 3 / 4)};
        found     = std::to_string(width) + "x" + std::to_string(height);
        bool same = true;
        for (std::size_t quarter = 0; quarter < read.size(); ++quarter) {
            found += " " + std::to_string(read[quarter] & 0xFFFFFF);
            same   = same && sameColour(read[quarter], quarters[quarter]);
        }
        return same;
    };
    std::exception_ptr failure;
    try {
        require(until(turn, drawn), "the frame of the engine is not in the window: " + found + "; " + presenter.lastFailure() + broken);
        std::cout << "frame of " << found << '\n';
        const auto before = view.surface().snapshot().geometry->bounds;
        view.native().resize(static_cast<int>(before.width) - 140, static_cast<int>(before.height) - 90);
        require(until(turn,
                      [&] {
                          const auto now = view.surface().snapshot().geometry;
                          return now && now->bounds.width < before.width && now->bounds.height < before.height;
                      }),
                "the window was not resized");
        require(until(turn, drawn), "the frame of the engine is not in the window once resized: " + found + "; " + presenter.lastFailure() + broken);
        std::cout << "then of " << found << '\n';

        // The surface goes and another comes, with frames in flight.
        const auto lost = view.surface().snapshot().generation;
        view.native().dropTarget("the target was destroyed");
        require(until(turn,
                      [&] {
                          const auto now = view.surface().snapshot();
                          return now.generation > lost && now.presentable();
                      }),
                "the surface did not come back");
        const auto shown = presenter.statistics().presented;
        require(until(turn,
                      [&] {
                          return presenter.statistics().presented > shown + 3;
                      }),
                "the presenter did not follow the new surface: " + presenter.lastFailure() + broken);
        require(until(turn, drawn), "the frame of the engine is not in the new surface: " + found + "; " + presenter.lastFailure() + broken);

        // The window closes under an engine that draws. The presenter gives back by itself what it kept between two frames.
        view.close();
        stop = true;
        presenter.stop();
        loop.join();
        require(view.shutdown(5s), "the surface did not come back from the presenter");
        require(until(turn,
                      [&] {
                          return back == given;
                      }),
                "an image did not come back to the engine");
        require(broken.empty(), broken);
    } catch (...) {
        failure = std::current_exception();
    }
    stop = true;
    presenter.stop();
    if (loop.joinable())
        loop.join();
    const auto counts = presenter.statistics();
    std::cout << counts.presented << " presented, " << counts.dropped << " dropped, " << counts.failed << " failed, " << counts.surfaces << " swapchains\n";
    if (failure)
        std::rethrow_exception(failure);
    require(counts.failed == 0 && counts.presented > 0, "a frame failed: " + presenter.lastFailure());
    return 0;
}

bool vulkanRequired() {
#if defined(_MSC_VER)
    char*       value = nullptr;
    std::size_t size  = 0;
    if (_dupenv_s(&value, &size, "WEBFRONT_TEST_VULKAN") != 0 || !value)
        return false;
    const bool asked = std::string_view(value) == "require";
    std::free(value);
    return asked;
#else
    const char* value = std::getenv("WEBFRONT_TEST_VULKAN");
    return value && std::string_view(value) == "require";
#endif
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    try {
#if WEBFRONT_TARGET_LINUX
        if (mode == "sink")
            return sink();
#endif
        if (mode == "window")
            return window(false);
        if (mode == "window-copy")
            return window(true);
        std::cerr << "usage: vulkan_presenter <sink|window|window-copy>\n";
        return 2;
    } catch (const Skip& skip) {
        std::cout << "skipped: " << skip.why << '\n';
        return vulkanRequired() ? 1 : 77;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
}
