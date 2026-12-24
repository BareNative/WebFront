// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — components/graphics
// Role: Shows the final texture of a Metal engine in a borrowed CAMetalLayer, by a copy on the GPU (ADR-034).
// Thread: worker-safe | Alloc: unrestricted
// LLM: Metal through the Objective-C runtime, no header and no link: the objects of the engine are pointers, as metal-cpp and a __bridge cast give
// them; the handlers of Metal own the state, never the presenter

// The engine keeps its device and draws where it wants. For each frame it borrows the surface and gives its final texture:
//
//     auto presenter = graphics::MetalPresenter::create(queue);  // an MTLCommandQueue
//     ...
//     if (auto lease = surface.borrow())
//         if (const auto shown = presenter->present(std::move(*lease), graphics::MetalTexture{.texture = texture}, done); !shown)
//             // shown.error().transient: the window was hidden or closed meanwhile; draw the next frame
//
// `present()` commits a command buffer of its own on the engine's queue, after those the engine committed, and returns. `done`
// runs when the texture is the engine's again. The bytes are copied, never converted: B, G, R, A of 8 bits, with or without
// sRGB, as they must be shown, with an alpha of 1. A frame of another size than the window is scaled by the compositor.

#pragma once

#include "../../Platform.hpp"
#include "Host.hpp"
#include "NotPresented.hpp"
#include "Surface.hpp"

#if !WEBFRONT_TARGET_MACOS && !WEBFRONT_TARGET_IOS
    #error "webfront/components/graphics/MetalPresenter.hpp presents on macOS and iOS"
#endif
#if !defined(__BLOCKS__)  // Clang enables them by itself for the targets of Apple
    #error "webfront/components/graphics/MetalPresenter.hpp gives Metal its handlers as Blocks: use Clang, without -fno-blocks"
#endif

#include "../../frontend/ObjCRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <Block.h>
#include <CoreGraphics/CGGeometry.h>

namespace webfront::graphics {

/// @brief The final texture of a frame: two dimensions, one sample, `MTLPixelFormatBGRA8Unorm` or its sRGB form.
struct MetalTexture {
    void* texture{nullptr};  ///< An `MTLTexture` of the device of the queue. The command buffer retains it.
    /// An `MTLEvent` and its value to wait for, when the engine drew on another queue.
    void*         ready{nullptr};
    std::uint64_t readyValue{0};
};

/// @brief A final image that a shader wrote in a buffer: B, G, R, A of 8 bits.
struct MetalBuffer {
    void*         buffer{nullptr};  ///< An `MTLBuffer`.
    std::size_t   offset{0};
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::uint32_t rowLength{0};  ///< Pixels from one row to the next; 0: `width`.
    void*         ready{nullptr};
    std::uint64_t readyValue{0};
};

/// @brief Presents the final images of an engine in the layers it borrows. Movable; `present()` is called by one thread at a time.
/// Destroy it on any thread but one that runs a `done`: it waits for its own frames on the GPU.
class MetalPresenter {
public:
    struct Options {
        /// Frames committed and not finished: `present()` waits beyond. At most the drawables of a layer minus the one shown.
        unsigned framesInFlight{2};
    };
    using Statistics = PresenterStatistics;

    /// A presenter on the engine's `MTLCommandQueue`, which it retains, or why it cannot be one.
    [[nodiscard]] static std::expected<MetalPresenter, std::string> create(void* queue, Options options) {
        if (!queue)
            return std::unexpected("the engine lends no command queue");
        if (!send(static_cast<id>(queue), "device"))
            return std::unexpected("the queue of the engine has no Metal device");
        options.framesInFlight = std::clamp(options.framesInFlight, 1U, 2U);
        return MetalPresenter{std::make_unique<Core>(static_cast<id>(queue), options)};
    }
    [[nodiscard]] static std::expected<MetalPresenter, std::string> create(void* queue) {
        return create(queue, Options{});
    }

    /// Commits a copy of `source` to the layer of `lease`, and keeps the lease until the copy is done. Waits while
    /// `Options::framesInFlight` frames are unfinished or the layer has no free drawable, which gives the pace of the display. `done` runs
    /// exactly once, on a thread of Metal, when the engine may write `source` again; never when this fails. It may present the next frame.
    [[nodiscard]] std::expected<void, NotPresented> present(Lease lease, const MetalTexture& source, std::function<void()> done) {
        const auto texture = static_cast<id>(source.texture);
        if (!texture)
            return std::unexpected(core->state->failure("the frame has no texture"));
        const auto format = send<unsigned long>(texture, "pixelFormat");
        if (format != bgra8Unorm && format != bgra8UnormSrgb)
            return std::unexpected(
                core->state->failure("the texture of the engine must be BGRA8Unorm or BGRA8Unorm_sRGB (its pixel format is " + std::to_string(format) + ")"));
        return core->present(std::move(lease),
                             {.texture = texture,
                              .buffer  = nullptr,
                              .offset  = 0,
                              .row     = 0,
                              .width   = send<unsigned long>(texture, "width"),
                              .height  = send<unsigned long>(texture, "height"),
                              .format  = format,
                              .ready   = static_cast<id>(source.ready),
                              .value   = source.readyValue},
                             std::move(done));
    }
    [[nodiscard]] std::expected<void, NotPresented> present(Lease lease, const MetalBuffer& source, std::function<void()> done) {
        if (!source.buffer || (source.rowLength != 0 && source.rowLength < source.width))
            return std::unexpected(core->state->failure("the frame has no buffer, or rows shorter than its width"));
        return core->present(std::move(lease),
                             {.texture = nullptr,
                              .buffer  = static_cast<id>(source.buffer),
                              .offset  = source.offset,
                              .row     = source.rowLength == 0 ? source.width : source.rowLength,
                              .width   = source.width,
                              .height  = source.height,
                              .format  = bgra8Unorm,
                              .ready   = static_cast<id>(source.ready),
                              .value   = source.readyValue},
                             std::move(done));
    }

    /// Ends a `present()` that waits and refuses the next ones, from any thread: before the engine's own thread is joined. A layer
    /// that has no free drawable is waited for at most one second.
    void stop() noexcept {
        core->stop();
    }
    [[nodiscard]] Statistics statistics() const noexcept {
        return {.presented = core->state->presented, .dropped = core->state->dropped, .failed = core->state->failed, .surfaces = 0};
    }
    /// What last went wrong, transient or not; empty when nothing did.
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{core->state->mutex};
        return core->state->why;
    }

private:
    static constexpr unsigned long bgra8Unorm = 80, bgra8UnormSrgb = 81;

    template <typename Result = id, typename... Args>
    static Result send(id object, const char* selector, Args... args) {
        return frontend::detail::objc::send<Result>(object, selector, args...);
    }

    struct Extent {  // MTLSize
        unsigned long width, height, depth;
    };
    struct Origin {  // MTLOrigin
        unsigned long x, y, z;
    };

    struct Source {
        id            texture{nullptr};
        id            buffer{nullptr};
        unsigned long offset{0}, row{0}, width{0}, height{0};
        unsigned long format{bgra8Unorm};
        id            ready{nullptr};
        std::uint64_t value{0};
    };

    /// What the handlers of Metal use.
    struct State {
        mutable std::mutex         mutex;
        std::condition_variable    changed;
        unsigned                   inFlight{0};     // on the GPU: what `present()` waits for
        unsigned                   outstanding{0};  // whose `done` has not returned: what the end waits for
        bool                       stopped{false};
        std::string                why;
        std::atomic<std::uint64_t> presented{0}, dropped{0}, failed{0};

        [[nodiscard]] NotPresented refused(bool transient, std::string reason) {
            ++(transient ? dropped : failed);
            const std::scoped_lock lock{mutex};
            why = reason;
            return {.transient = transient, .reason = std::move(reason)};
        }
        [[nodiscard]] NotPresented failure(std::string reason) {
            return refused(false, std::move(reason));
        }
    };
    /// One frame, owned by the completion handler of its command buffer.
    struct Flight {
        std::shared_ptr<State> state;
        Lease                  lease;
        std::function<void()>  done;

        void end(bool completed) {
            if (completed)
                ++state->presented;
            else
                static_cast<void>(state->failure("the command buffer of a frame ended with an error"));
            lease.release();
            {
                const std::scoped_lock lock{state->mutex};
                --state->inFlight;
            }
            state->changed.notify_all();
            if (done)  // it may present the next frame
                std::exchange(done, nullptr)();
            {
                const std::scoped_lock lock{state->mutex};
                --state->outstanding;
                state->changed.notify_all();  // under the lock: the presenter may go as soon as it is free
            }
        }
    };
    struct Pool {
        id value{send(send(frontend::detail::objc::type("NSAutoreleasePool"), "alloc"), "init")};
        Pool()                       = default;
        Pool(const Pool&)            = delete;
        Pool& operator=(const Pool&) = delete;
        ~Pool() {
            send<void>(value, "release");
        }
    };

    class Core {
    public:
        const std::shared_ptr<State> state = std::make_shared<State>();

        Core(id commandQueue, Options wanted) : queue(send(commandQueue, "retain")), options(wanted) { }
        Core(const Core&)            = delete;
        Core& operator=(const Core&) = delete;
        ~Core() {
            stop();
            {
                std::unique_lock lock{state->mutex};
                state->changed.wait(lock, [&] {
                    return state->outstanding == 0;  // a committed command buffer always completes, with or without an error
                });
            }
            send<void>(queue, "release");
        }

        void stop() noexcept {
            {
                const std::scoped_lock lock{state->mutex};
                state->stopped = true;
            }
            state->changed.notify_all();
        }

        [[nodiscard]] std::expected<void, NotPresented> present(Lease lease, const Source& source, std::function<void()> done) {
            if (source.width == 0 || source.height == 0)
                return std::unexpected(state->failure("the frame has no pixel"));
            {
                std::unique_lock lock{state->mutex};
                state->changed.wait(lock, [&] {
                    return state->stopped || state->inFlight < options.framesInFlight;
                });
                if (state->stopped) {
                    lock.unlock();
                    return std::unexpected(state->refused(true, "the presenter is stopped"));
                }
                ++state->inFlight;
                ++state->outstanding;
            }
            auto submitted = submit(std::move(lease), source, std::move(done));
            if (!submitted) {
                const std::scoped_lock lock{state->mutex};
                --state->inFlight;
                --state->outstanding;
                state->changed.notify_all();
            }
            return submitted;
        }

    private:
        [[nodiscard]] std::expected<void, NotPresented> submit(Lease lease, const Source& source, std::function<void()> done) {
            if (!lease.current())
                return std::unexpected(state->refused(true, "the surface was revoked, suspended or hidden"));
            if (lease.kind() != SurfaceKind::cocoaLayer && lease.kind() != SurfaceKind::uiKitLayer)
                return std::unexpected(state->failure("this presenter has no way to present in a surface of this kind"));
            const Pool pool;
            const auto layer = static_cast<id>(lease.native());
            // The layer follows the engine, whose texture is copied as it is: its device, its format, its size.
            if (const auto device = send(queue, "device"); send(layer, "device") != device)
                send<void>(layer, "setDevice:", device);
            if (send<unsigned long>(layer, "pixelFormat") != source.format)
                send<void, unsigned long>(layer, "setPixelFormat:", source.format);
            if (send<BOOL>(layer, "framebufferOnly"))
                send<void, BOOL>(layer, "setFramebufferOnly:", false);
            const CGSize wanted{static_cast<CGFloat>(source.width), static_cast<CGFloat>(source.height)};
            if (const auto size = send<CGSize>(layer, "drawableSize"); size.width != wanted.width || size.height != wanted.height)
                send<void, CGSize>(layer, "setDrawableSize:", wanted);
            const auto drawable = send(layer, "nextDrawable");
            if (!drawable)
                return std::unexpected(state->refused(true, "the layer gave no drawable: the window is hidden, or shows none of its frames"));
            const auto target = send(drawable, "texture");
            // The host sets the size of its layer when the window is resized: that drawable is not the one asked for.
            if (send<unsigned long>(target, "width") != source.width || send<unsigned long>(target, "height") != source.height
                || send<unsigned long>(target, "pixelFormat") != source.format)
                return std::unexpected(state->refused(true, "the window was resized under the frame"));
            const auto commands = send(queue, "commandBuffer");
            if (!commands)
                return std::unexpected(state->failure("the queue of the engine gave no command buffer"));
            if (source.ready)
                send<void, id, std::uint64_t>(commands, "encodeWaitForEvent:value:", source.ready, source.value);
            const auto   blit = send(commands, "blitCommandEncoder");
            const Extent extent{source.width, source.height, 1};
            if (source.texture)
                send<void, id, unsigned long, unsigned long, Origin, Extent, id, unsigned long, unsigned long, Origin>(
                    blit,
                    "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:",
                    source.texture,
                    0UL,
                    0UL,
                    Origin{0, 0, 0},
                    extent,
                    target,
                    0UL,
                    0UL,
                    Origin{0, 0, 0});
            else
                send<void, id, unsigned long, unsigned long, unsigned long, Extent, id, unsigned long, unsigned long, Origin>(
                    blit,
                    "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:"
                    "destinationOrigin:",
                    source.buffer,
                    source.offset,
                    source.row * 4UL,
                    0UL,
                    extent,
                    target,
                    0UL,
                    0UL,
                    Origin{0, 0, 0});
            send<void>(blit, "endEncoding");
            send<void>(commands, "presentDrawable:", drawable);
            // The block owns the frame: it may run once the presenter only waits for it.
            const auto flight     = std::make_shared<Flight>(Flight{.state = state, .lease = std::move(lease), .done = std::move(done)});
            auto       completion = ^(id finished) {
                flight->end(send<unsigned long>(finished, "status") == 4UL);  // MTLCommandBufferStatusCompleted
            };
            const auto copied = Block_copy(completion);
            send<void>(commands, "addCompletedHandler:", copied);
            Block_release(copied);
            send<void>(commands, "commit");
            return {};
        }

        const id      queue;
        const Options options;
    };

    explicit MetalPresenter(std::unique_ptr<Core> value) : core(std::move(value)) { }

    std::unique_ptr<Core> core;
};

}  // namespace webfront::graphics
