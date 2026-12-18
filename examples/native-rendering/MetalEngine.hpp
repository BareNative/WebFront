// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The Metal engine of the example: the Boing Ball of a frame presented into a CAMetalLayer lent by the macOS adapter.
// Thread: worker-safe | Alloc: unrestricted
// LLM: Metal through the Objective-C runtime (no header, no link); a compute shader ray traces, or the CPU when asked; done() runs when the command
// buffer completes

// What this engine does on the GPU, and what it does not (docs/NATIVE_RENDERING_MACOS.md):
//  - the frame's pixels are ray traced at the drawable size of the layer, by a compute shader (MetalShader.hpp) into a private buffer
//    of the GPU (`Shading::gpu`), or on the CPU as in the host-loop example (`boing::pixel`, `Shading::cpu`);
//  - they are copied into the drawable of the layer by a blit command of its own MTLCommandQueue, which then presents the drawable.
// So the swapchain, the command queue, the drawable lifetime and the presentation are Metal's and the engine's, with no pixel through
// the bridge and no copy through the window. `done` runs when the command buffer completed, which
// is when the drawable no longer needs the layer from this engine; the presented handler counts the frames the display really took.

#pragma once

#include "Engine.hpp"
#include "MetalShader.hpp"
#include "SceneControls.hpp"

#if defined(__APPLE__)

    #include <algorithm>
    #include <atomic>
    #include <chrono>
    #include <condition_variable>
    #include <cstddef>
    #include <cstdint>
    #include <cstring>
    #include <expected>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <string>
    #include <thread>
    #include <vector>

    #include <Block.h>
    #include <CoreGraphics/CGGeometry.h>
    #include <objc/message.h>
    #include <objc/runtime.h>

namespace nativerender {

namespace metal {

template <typename Result = id, typename... Args>
Result send(id object, const char* selector, Args... args) {
    return reinterpret_cast<Result (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}
inline id classNamed(const char* name) {
    return reinterpret_cast<id>(objc_getClass(name));
}
struct Size {
    unsigned long width, height, depth;
};
struct Origin {
    unsigned long x, y, z;
};

}  // namespace metal

/// @brief Presents the scene into the CAMetalLayer it is lent (`SurfaceKind::cocoaLayer`): the `target` of `submit()`.
class MetalEngine final : public Engine {
public:
    /// Where the pixels of a frame are ray traced.
    enum class Shading : std::uint8_t { gpu, cpu };

    struct Options {
        Shading  shading{Shading::gpu};
        unsigned threads{std::max(1U, std::thread::hardware_concurrency())};  ///< For the CPU ray tracing of a frame.
        unsigned maxInFlight{2};  ///< Frames whose command buffer has not completed: at most the layer's drawables minus one.
        /// Told when the display showed a frame, with `MTLDrawable.presentedTime` (seconds of mach_absolute_time), on a thread of
        /// Metal and possibly after the engine is gone: what it captures must own what it writes to. Never for a dropped drawable.
        std::function<void(std::uint64_t sequence, double presentedSeconds)> displayed{};
        /// Told how long the GPU ran the command buffer of a completed frame (`GPUStartTime` to `GPUEndTime`), on a thread of Metal,
        /// with the same ownership rule as `displayed`.
        std::function<void(std::uint64_t sequence, double gpuSeconds)> timed{};
    };

    MetalEngine() : MetalEngine(Options{}) { }
    explicit MetalEngine(Options options) : settings(options), shared(std::make_shared<Shared>()) { }
    MetalEngine(const MetalEngine&)            = delete;
    MetalEngine& operator=(const MetalEngine&) = delete;
    ~MetalEngine() override {
        interrupt();
        // The handlers of Metal own the shared state, so a command buffer that outlives this wait touches nothing that is gone; the wait
        // is for the polite case, where the queue is empty when the engine goes.
        std::unique_lock lock{shared->mutex};
        shared->changed.wait_for(lock, std::chrono::seconds(5), [&] {
            return shared->inFlightFrames == 0;
        });
        lock.unlock();
        if (queue)
            metal::send<void>(queue, "release");
        if (gate)
            metal::send<void>(gate, "release");
        if (pipeline)
            metal::send<void>(pipeline, "release");
    }

    /// The pixels the compute shader draws for `frame` (B, G, R, A in memory order), read back: to compare it with the reference.
    /// `layer` gives the device. Not while frames are submitted: it uses the pipeline of the engine.
    [[nodiscard]] std::expected<std::vector<std::uint32_t>, std::string> renderToMemory(const Frame& frame, void* layer) {
        using namespace metal;
        const auto pool = send(classNamed("NSAutoreleasePool"), "new");
        struct Drain {
            id pool;
            ~Drain() {
                send<void>(pool, "release");
            }
        } drain{pool};
        const auto device = send(static_cast<id>(layer), "device");
        if (!device || !prepare(device))
            return std::unexpected(!device ? std::string("the layer has no Metal device") : lastFailure());
        const int  width = frame.ball.width, height = frame.ball.height;
        const auto count  = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        const auto buffer = send(device, "newBufferWithLength:options:", count * sizeof(std::uint32_t), 0UL);
        if (!buffer)
            return std::unexpected(std::string("the device gave no buffer for the frame"));
        const auto commands = send(queue, "commandBuffer");
        draw(commands, buffer, frame, width, height);
        send<void>(commands, "commit");
        send<void>(commands, "waitUntilCompleted");
        const bool                 ok = send<long>(commands, "status") == 4;
        std::vector<std::uint32_t> pixels(count);
        if (ok)
            std::memcpy(pixels.data(), send<void*>(buffer, "contents"), count * sizeof(std::uint32_t));
        send<void>(buffer, "release");
        if (!ok)
            return std::unexpected(std::string("the command buffer ended with an error"));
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
        if (!present(frame, static_cast<id>(target), done, cancelled))
            Shared::finish(shared, false, std::move(done), cancelled);  // a cancelled frame is neither shown nor a failure
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{shared->mutex};
            shared->interrupted = true;
        }
        shared->changed.notify_all();
    }

    /// Frames submitted from now on wait on the GPU, inside their command buffer, until `releaseFrames()`: a command in flight that a
    /// test or a diagnostic can hold as long as it needs.
    void holdFrames() {
        const std::scoped_lock lock{shared->mutex};
        ++gateTarget;
        gated = true;
    }
    void releaseFrames() {
        const std::scoped_lock lock{shared->mutex};
        gated = false;
        if (gate)
            metal::send<void, unsigned long long>(gate, "setSignaledValue:", gateTarget);
    }
    /// Frames the display really showed (the presented handler saw a presentation time), frames whose command buffer completed, and
    /// frames that did not reach the GPU (no drawable, no size) or ended with an error.
    [[nodiscard]] std::uint64_t presentedFrames() const noexcept {
        return shared->presented.load();
    }
    [[nodiscard]] std::uint64_t completedFrames() const noexcept {
        return shared->completed.load();
    }
    [[nodiscard]] std::uint64_t failedFrames() const noexcept {
        return shared->failed.load();
    }
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->failure;
    }

private:
    /// What the handlers of Metal use: owned by them as well, so it outlives the engine when a command buffer does.
    struct Shared {
        mutable std::mutex         mutex;
        std::condition_variable    changed;
        unsigned                   inFlightFrames{0};
        bool                       interrupted{false};
        std::string                failure;
        std::atomic<std::uint64_t> presented{0};
        std::atomic<std::uint64_t> completed{0};
        std::atomic<std::uint64_t> failed{0};

        static void finish(const std::shared_ptr<Shared>& state, bool ok, const std::function<void()>& done, bool cancelled = false) {
            if (!cancelled)
                ++(ok ? state->completed : state->failed);
            {
                const std::scoped_lock lock{state->mutex};
                --state->inFlightFrames;
            }
            state->changed.notify_all();
            done();
        }
        void fail(std::string why) {
            const std::scoped_lock lock{mutex};
            failure = std::move(why);
        }
    };

    /// The CPU part: the pixels of the frame at the drawable size, as BGRA.
    /// False when the engine was interrupted meanwhile (the frame is then dropped). The camera of the controls is not applied: the Boing
    /// Ball scene has a fixed one, in every engine of the example.
    bool render(const Frame& frame, int width, int height, std::vector<std::uint32_t>& pixels) const {
        pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        boing::Scene scene = frame.ball;
        scene.width        = width;
        scene.height       = height;
        scene.samples      = 1;
        std::atomic<int> nextRow{0};
        const auto       rows = [&] {
            for (int y = nextRow++; y < height && !stopping(); y = nextRow++)
                for (int x = 0; x < width; ++x) {
                    const std::uint32_t rgba                                                                            = boing::pixel(scene, x, y);
                    pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = (rgba & 0xFF00FF00U)
                                                                                                                          | ((rgba & 0xFFU) << 16)
                                                                                                                          | ((rgba >> 16) & 0xFFU);
                }
        };
        // The load of the frame is how many times the shading is done; the last pass is the one that is shown.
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
    /// The command queue and, for the shader, its pipeline, for this device.
    bool prepare(id device) {
        using namespace metal;
        if (!queue || queueDevice != device) {
            if (queue)
                send<void>(queue, "release");
            if (pipeline)
                send<void>(pipeline, "release");
            pipeline    = nullptr;
            queue       = send(device, "newCommandQueue");
            queueDevice = device;
        }
        if (!queue) {
            shared->fail("the device gave no command queue");
            return false;
        }
        if (settings.shading == Shading::cpu || pipeline)
            return true;
        const std::string code(boingShader);
        const auto        source  = send(classNamed("NSString"), "stringWithUTF8String:", code.c_str());
        id                error   = nullptr;
        const auto        library = send(device, "newLibraryWithSource:options:error:", source, static_cast<id>(nullptr), &error);
        const auto        reason  = [&](const char* what) {
            const auto text = error ? send<const char*>(send(error, "localizedDescription"), "UTF8String") : nullptr;
            return std::string(what) + (text ? std::string(": ") + text : std::string());
        };
        if (!library) {
            shared->fail(reason("the compute shader does not compile"));
            return false;
        }
        const auto function = send(library, "newFunctionWithName:", send(classNamed("NSString"), "stringWithUTF8String:", "boing"));
        if (function) {
            pipeline = send(device, "newComputePipelineStateWithFunction:error:", function, &error);
            send<void>(function, "release");
        }
        send<void>(library, "release");
        if (!pipeline)
            shared->fail(reason("the device gave no compute pipeline"));
        return pipeline != nullptr;
    }

    /// Encodes the shader, once for each pass of the load: the last one is the image.
    void draw(id commands, id buffer, const Frame& frame, int width, int height) const {
        using namespace metal;
        const auto& scene = frame.ball;
        struct Constants {  // `Scene` of the shader
            float         ball[4];
            float         light[4];
            std::uint32_t size[4];
        };
        const Constants constants{
            {                     scene.ball.x,                       scene.ball.y,                            scene.ball.z, scene.spinCos},
            {                    scene.light.x,                      scene.light.y,                           scene.light.z, scene.spinSin},
            {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(scene.glass),             0}
        };
        const auto encoder = send(commands, "computeCommandEncoder");  // serial: a pass is finished before the next writes
        send<void>(encoder, "setComputePipelineState:", pipeline);
        send<void, id, unsigned long, unsigned long>(encoder, "setBuffer:offset:atIndex:", buffer, 0UL, 0UL);
        send<void, const void*, unsigned long, unsigned long>(encoder, "setBytes:length:atIndex:", &constants, sizeof(constants), 1UL);
        const Size groups{(constants.size[0] + 7UL) / 8UL, (constants.size[1] + 7UL) / 8UL, 1};
        for (std::uint32_t pass = 0; pass < std::max(1U, frame.passes); ++pass)
            send<void, Size, Size>(encoder, "dispatchThreadgroups:threadsPerThreadgroup:", groups, Size{8, 8, 1});
        send<void>(encoder, "endEncoding");
    }

    bool stopping() const {
        const std::scoped_lock lock{shared->mutex};
        return shared->interrupted;
    }

    /// Records and commits the frame; false when it could not reach the GPU (the caller then finishes it as failed).
    bool present(const Frame& frame, id layer, const std::function<void()>& done, bool& cancelled) {
        using namespace metal;
        const auto pool = send(classNamed("NSAutoreleasePool"), "new");
        struct Drain {
            id pool;
            ~Drain() {
                send<void>(pool, "release");
            }
        } drain{pool};
        const auto device = send(layer, "device");
        if (!device) {
            shared->fail("the layer has no Metal device");
            return false;
        }
        if (!prepare(device))
            return false;
        if (send<BOOL>(layer, "framebufferOnly"))
            send<void, BOOL>(layer, "setFramebufferOnly:", false);  // the drawable is the target of a copy
        const auto size   = send<CGSize>(layer, "drawableSize");
        int        width  = static_cast<int>(size.width);
        int        height = static_cast<int>(size.height);
        if (width < 1 || height < 1) {
            shared->fail("the layer has no pixel");
            return false;
        }
        const bool                 onCpu = settings.shading == Shading::cpu;
        std::vector<std::uint32_t> pixels;
        if (onCpu ? !render(frame, width, height, pixels) : stopping()) {
            cancelled = true;  // interrupted: the lease goes back, nothing failed
            return false;
        }
        const auto drawable = send(layer, "nextDrawable");
        if (!drawable) {
            shared->fail("the layer gave no drawable");
            return false;
        }
        const auto texture = send(drawable, "texture");
        // The window may have changed size since it was read: the image is made at the size of the drawable, never a corner.
        const auto textureW = static_cast<int>(send<unsigned long>(texture, "width"));
        const auto textureH = static_cast<int>(send<unsigned long>(texture, "height"));
        if (textureW != width || textureH != height) {
            if (textureW < 1 || textureH < 1) {
                shared->fail("the drawable has no pixel");
                return false;
            }
            if (onCpu && !render(frame, textureW, textureH, pixels)) {
                cancelled = true;
                return false;
            }
            width  = textureW;
            height = textureH;
        }
        const auto copyW = static_cast<unsigned long>(width);
        const auto copyH = static_cast<unsigned long>(height);
        // The CPU's pixels in a buffer the GPU reads, or a private buffer the shader writes (MTLResourceStorageModePrivate).
        const auto source = onCpu ? send(device, "newBufferWithBytes:length:options:", pixels.data(), pixels.size() * sizeof(std::uint32_t), 0UL)
                                  : send(device, "newBufferWithLength:options:", copyW * copyH * sizeof(std::uint32_t), 2UL << 4);
        if (!source) {
            shared->fail("the device gave no buffer for the frame");
            return false;
        }
        const auto commands = send(queue, "commandBuffer");
        if (!commands) {
            send<void>(source, "release");
            shared->fail("the queue gave no command buffer");
            return false;
        }
        id                 waitFor   = nullptr;
        unsigned long long waitValue = 0;
        {
            const std::scoped_lock lock{shared->mutex};
            if (gated) {
                if (!gate)
                    gate = send(device, "newSharedEvent");
                waitFor   = gate;
                waitValue = gateTarget;
            }
        }
        if (waitFor)
            send<void, id, unsigned long long>(commands, "encodeWaitForEvent:value:", waitFor, waitValue);
        if (!onCpu)
            draw(commands, source, frame, width, height);
        const auto blit = send(commands, "blitCommandEncoder");
        send<void, id, unsigned long, unsigned long, unsigned long, Size, id, unsigned long, unsigned long, Origin>(
            blit,
            "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:",
            source,
            0UL,
            static_cast<unsigned long>(width) * 4UL,
            0UL,
            Size{copyW, copyH, 1},
            texture,
            0UL,
            0UL,
            Origin{0, 0, 0});
        send<void>(blit, "endEncoding");
        send<void>(commands, "presentDrawable:", drawable);
        const auto state            = shared;  // the blocks own it: they may run after this engine is gone
        const auto observer         = settings.displayed;
        const auto timer            = settings.timed;
        const auto sequence         = frame.sequence;
        auto       presentedHandler = ^(id shown) {
            const auto at = send<double>(shown, "presentedTime");
            if (at <= 0)
                return;
            ++state->presented;
            if (observer)
                observer(sequence, at);
        };
        const auto presentedCopy = Block_copy(presentedHandler);
        send<void>(drawable, "addPresentedHandler:", presentedCopy);
        Block_release(presentedCopy);
        const std::function<void()> finishing  = done;            // the block owns its copy: `done` is the caller's reference
        auto                        completion = ^(id finished) {
            const bool ok = send<long>(finished, "status") == 4;  // MTLCommandBufferStatusCompleted
            if (!ok)
                state->fail("a command buffer ended with an error");
            else if (timer)
                timer(sequence, send<double>(finished, "GPUEndTime") - send<double>(finished, "GPUStartTime"));
            send<void>(source, "release");
            Shared::finish(state, ok, finishing);
        };
        const auto completionCopy = Block_copy(completion);
        send<void>(commands, "addCompletedHandler:", completionCopy);
        Block_release(completionCopy);
        send<void>(commands, "commit");
        return true;
    }

    Options                 settings;
    std::shared_ptr<Shared> shared;
    bool                    gated{false};  ///< Under `shared->mutex`.
    unsigned long long      gateTarget{0};
    id                      gate{nullptr};
    id                      queue{nullptr};
    id                      queueDevice{nullptr};
    id                      pipeline{nullptr};
};

}  // namespace nativerender

#endif
