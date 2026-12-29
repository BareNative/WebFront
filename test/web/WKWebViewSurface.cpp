// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: A real AppKit window with a CAMetalLayer scene and a WKWebView lends a Metal surface to the graphics contract (ADR-031, #928).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes conformance, present, present-covered, present-covered-late, present-refused, resize, zero-size, close-in-flight, target-lost, page, scale,
// window-controls, command, command-covered, absent; exit 77 when the machine lacks what a mode proves

#include "../../examples/native-rendering/MacWindow.hpp"
#include "../../examples/native-rendering/MetalEngine.hpp"
#include "../driver/TestFrontend.hpp"
#include "../driver/TestPort.hpp"
#include "InputRegression.hpp"
#include "WKWebViewInputLatency.hpp"
#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/frontend/WKWebViewSurface.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include <CoreGraphics/CoreGraphics.h>

namespace {

namespace gfx   = webfront::graphics;
namespace cocoa = webfront::frontend::cocoasurface;
namespace cw    = webfront::frontend::detail::cocoawindow;
using namespace std::chrono_literals;

struct Skip {
    std::string why;
};
struct Failure {
    std::string why;
};

void require(bool condition, const std::string& what) {
    if (!condition)
        throw Failure{what};
}

/// Whether this session shows no window: a locked screen, a sleeping display or a runner nobody sees makes AppKit report every
/// window occluded. The tests then make their windows count as visible and cannot say that the display took a frame: they say so
/// instead of passing silently. Decided once, from a window of the test that is shown and turned for a moment.
bool& showsNothing() {
    static bool nothing = false;
    return nothing;
}

cocoa::Options testOptions();

/// Shows `window` and gives AppKit a moment to call it visible; a window that stays occluded is then counted as visible.
void settle(cocoa::Window& window) {
    window.show();
    const auto limit = std::chrono::steady_clock::now() + 2s;
    while (window.environment().occluded && std::chrono::steady_clock::now() < limit)
        window.pumpFor(20ms);
    if (window.environment().occluded) {
        showsNothing() = true;
        window.ignoreOcclusion(true);
    }
}

cocoa::Options testOptions() {
    cocoa::Options options;
    options.ignoreOcclusion = showsNothing();
    options.discreet        = webfront::testdriver::discreetWindows();
    return options;
}

/// Turns the loop until `done` holds or `within` has passed.
template <typename Done>
bool pumpUntil(cocoa::Window& window, Done&& done, std::chrono::milliseconds within = 10s) {
    const auto limit = std::chrono::steady_clock::now() + within;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= limit)
            return false;
        window.pumpFor(10ms);
    }
    return true;
}

/// The positive control of the overlay: a test applies the non-public setting that makes a WKWebView transparent, so that the proof can
/// be seen to pass on a view that really is. The product never does this (docs/NATIVE_RENDERING_MACOS_OVERLAY.md).
void transparentByKvc(void* webView) {
    // A WebKit that no longer has the key would raise: the control is then absent, and the tests that need it skip.
    if (!cocoa::msg<BOOL>(static_cast<id>(webView), "respondsToSelector:", sel_registerName("_setDrawsBackground:")))
        return;
    const auto no = cocoa::msg(cocoa::classNamed("NSNumber"), "numberWithBool:", static_cast<BOOL>(false));
    cw::Owned  key(cw::string("drawsBackground"));
    cocoa::msg<void>(static_cast<id>(webView), "setValue:forKey:", no, key.value);
}

/// Qualifies the overlay of a window made transparent by the positive control. Only a measured opaque view is a platform limitation (the
/// control does not work on this system): the test then skips. Any other refusal is a defect of the proof, and fails.
void qualifyControlOrSkip(cocoa::Window& window) {
    const auto proof = window.qualifyOverlay();
    if (proof)
        return;
    // A platform limitation is an opacity and nothing else: the control was drawn and the page owns the input.
    const auto& kept = window.overlayProof();
    if (kept && kept->controlDrawn && kept->pageOwnsInput && !kept->transparent)
        throw Skip{"the positive control is not transparent on this machine: " + proof.error()};
    throw Failure{"the overlay proof failed on the positive control: " + proof.error()};
}

/// The window of the contract, as the conformance fixture turns it.
class CocoaDriver final : public gfx::AdapterDriver {
public:
    explicit CocoaDriver(gfx::AdapterKind wanted, bool over = false) : kind(wanted), overlay(over) {
        auto options = testOptions();
        if (overlay) {
            options.layout        = cocoa::Layout::overlay;
            options.configureView = transparentByKvc;
        }
        if (kind == gfx::AdapterKind::noGraphics)
            options.refuseSurface = "the test asks for a window that cannot present";
        window = cocoa::Window::create(std::move(options));
        window->holdSurface(true);  // the fixture decides when the surface is made
        settle(*window);
        if (overlay && kind == gfx::AdapterKind::full)
            qualifyControlOrSkip(*window);
    }
    [[nodiscard]] gfx::Request request() const override {
        if (overlay)
            return {
                .preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page},
                .fallbacks = {}
            };
        return {
            .preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
            .fallbacks = {}
        };
    }
    [[nodiscard]] std::shared_ptr<gfx::SurfaceContainer> container() override {
        return window;
    }
    [[nodiscard]] webfront::frontend::UIExecutor loop() override {
        return window->interfaceLoop().executor();
    }
    void pump() override {
        window->pump();
    }
    void deferSurface() override {
        window->deferSurface();
    }
    void completeSurface() override {
        window->completeSurface();
    }
    void refuseSurface(std::string why) override {
        window->failPendingSurface(std::move(why));
    }
    void loseTarget() override {
        window->dropTarget("the target was destroyed");
        window->holdSurface(true);
    }
    void resize(int width, int height) override {
        window->resize(width, height);
        pumpUntil(
            *window,
            [&] {
                const auto& now = window->publishedGeometry();
                return now && static_cast<int>(now->bounds.width) == width && static_cast<int>(now->bounds.height) == height;
            },
            5s);
    }
    void closeWindow() override {
        window->close();
    }
    void endLoop() override {
        window->interfaceLoop().close();
    }
    gfx::AdapterResources resources() override {
        gfx::AdapterResources result;
        const auto&           counts = *window->counters();
        result.views                 = counts.views.load();
        result.surfaces              = counts.surfaces.load();
        result.released              = counts.released.load();
        result.releasedTwice         = counts.releasedTwice.load();
        result.releasedAbroad        = counts.releasedAbroad.load();
        return result;
    }

private:
    gfx::AdapterKind               kind;
    bool                           overlay{false};
    std::shared_ptr<cocoa::Window> window;
};

gfx::AttachOptions attachOptions() {
    return {
        .capabilities = {.preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}, .fallbacks = {}},
        .url          = webfront::testdriver::unservedPage,
        .proofs       = {},
        .listener     = {}
    };
}

/// A window shown, a session attached and a surface announced and presentable: what an engine starts from.
struct Running {
    std::shared_ptr<cocoa::Window> window;
    gfx::Session                   session;
};

Running start(cocoa::Options options = testOptions()) {
    if (!pthread_main_np())
        throw Failure{"the test runs on the main thread"};
    auto window = cocoa::Window::create(std::move(options));
    settle(*window);
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, attachOptions());
    require(pumpUntil(*window,
                      [&] {
                          return attached.wait_for(0s) == std::future_status::ready;
                      }),
            "the attachment never completed");
    auto outcome = attached.get();
    require(outcome.has_value(), "the attachment failed: " + (outcome ? std::string{} : outcome.error().message));
    auto session = std::move(*outcome);
    require(pumpUntil(*window,
                      [&] {
                          return session.surface().snapshot().presentable();
                      }),
            "the surface never became presentable (the window may be hidden or occluded)");
    return {std::move(window), std::move(session)};
}

nativerender::Frame frameOf(std::uint64_t sequence, int width, int height) {
    return nativerender::frameAt(sequence, sequence, nativerender::Settings{}, width, height);
}

/// Submits a frame into the lease's layer and hands the lease back when the command buffer completed.
void submitLeased(nativerender::MetalEngine& engine, std::shared_ptr<gfx::Lease> lease, std::uint64_t sequence) {
    const auto size = cocoa::msg<CGSize>(static_cast<id>(lease->native()), "drawableSize");
    engine.submit(frameOf(sequence, static_cast<int>(size.width), static_cast<int>(size.height)), lease->native(), [lease] {
        lease->release();
    });
}

/// The compute shader of the engine draws what boing::pixel(), its reference, computes: the opaque ball, and the glass one with
/// its beams under load.
int gpuFrame() {
    auto                      run = start();
    nativerender::MetalEngine engine;
    int                       status = 0;
    for (const bool glass : {false, true}) {
        const auto frame  = nativerender::frameAt(1, 100, nativerender::Settings{.load = glass ? 8U : 1U}, 320, 240);
        const auto pixels = engine.renderToMemory(frame, run.window->sceneLayer());
        require(pixels.has_value(), pixels ? std::string() : pixels.error());
        int wrong = 0;
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 320; ++x) {
                const auto rgba     = boing::pixel(frame.ball, x, y);
                const auto expected = 0xFF000000U | ((rgba & 0xFFU) << 16) | (rgba & 0xFF00U) | ((rgba >> 16) & 0xFFU);
                const auto found    = (*pixels)[static_cast<std::size_t>(y) * 320 + static_cast<std::size_t>(x)];
                for (int shift = 0; shift < 24; shift += 8)
                    if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF)) > 12) {
                        ++wrong;
                        break;
                    }
            }
        std::cout << (glass ? "glass" : "opaque") << " ball: " << wrong << " of " << 320 * 240 << " pixels differ\n";
        // Edges and the noisy haze of the glass ball round differently; a wrong port differs over whole areas.
        if (wrong > 320 * 240 / 50)
            status = 1;
    }
    return status;
}

int conformance(bool overlay = false) {
    const auto failures = gfx::adapterConformance([overlay](gfx::AdapterKind kind) {
        return std::make_unique<CocoaDriver>(kind, overlay);
    });
    for (const auto& failure : failures)
        std::cerr << failure << '\n';
    return failures.empty() ? 0 : 1;
}

/// What happens to the window while present() runs: nothing, or what its tests provoke.
enum class During : std::uint8_t {
    nothing,
    covered,      ///< covered half way through the frames
    coveredLate,  ///< covered after the last borrow, and no frame counted as shown
    refused       ///< a surface that refuses its borrows in a window that is seen
};

/// Makes AppKit answer that the window is occluded and tell its delegate, as when the person at this Mac goes to a full screen space.
/// The answer is a double: covering the window for real would put an opaque one on their screen.
void cover(cocoa::Window& window) {
    const auto native = window.nativeWindow();
    const auto nobody = +[](id, SEL) -> unsigned long {
        return 0;
    };
    class_replaceMethod(object_getClass(native), sel_registerName("occlusionState"), reinterpret_cast<IMP>(nobody), "Q@:");
    cw::Owned name(cw::string("NSWindowDidChangeOcclusionStateNotification"));
    cocoa::msg<void>(cocoa::msg(cocoa::classNamed("NSNotificationCenter"), "defaultCenter"), "postNotificationName:object:", name.value, native);
    require(window.environment().occluded, "the window does not count as occluded");
}

/// A real Metal engine presents the scene into the layer the window lent: frames complete, the display takes them, and the lease
/// goes back only after the command buffer. Someone may use this Mac meanwhile: a window covered during the run (a change of space)
/// refuses its borrows and shows no frame. The frames are then completed all the same, and the display is said not to be verified.
int present(nativerender::MetalEngine::Shading shading = nativerender::MetalEngine::Shading::gpu, During during = During::nothing) {
    auto run     = start();
    bool covered = false;
    // Whether the window is, or has been, covered: a refusal in a window that is seen stays a failure.
    const auto isCovered = [&] {
        covered = covered || (!showsNothing() && run.window->environment().occluded);
        return covered;
    };
    nativerender::MetalEngine engine{nativerender::MetalEngine::Options{.shading = shading}};
    const auto                env = run.window->environment();
    std::cout << "Metal device " << env.device << ", scale " << env.scale << ", up to " << env.maxFramesPerSecond << " Hz\n";
    require(env.metal, "no Metal device: " + env.diagnostic);
    const auto first = run.session.surface().snapshot();
    require(first.geometry && first.geometry->scale == env.scale, "the geometry does not carry the scale factor of the window");
    // One frame per refresh, as an engine presents. The system may show none of twelve frames sent in one burst: 16 times out of 106
    // on an Apple M2 in a visible window, never out of 106 at this rate (#1115).
    const auto interval = std::chrono::milliseconds(1000 / std::clamp(static_cast<int>(env.maxFramesPerSecond), 30, 240) + 1);
    if (during == During::refused) {
        run.window->resize(0, 300);
        require(pumpUntil(*run.window,
                          [&] {
                              return !run.session.surface().snapshot().presentable();
                          }),
                "a scene of no width stayed presentable");
    }
    for (std::uint64_t sequence = 1; sequence <= 12; ++sequence) {
        if (during == During::covered && sequence == 7)
            cover(*run.window);
        auto lease = run.session.surface().borrow();
        if (!lease && isCovered()) {
            if (during == During::refused)
                throw Skip{"the window was covered during the run, so a refusal in a window that is seen is not verified"};
            run.window->ignoreOcclusion(true);
            require(pumpUntil(*run.window,
                              [&] {
                                  return run.session.surface().snapshot().presentable();
                              }),
                    "the surface of a covered window is not presentable once its occlusion is ignored");
            lease = run.session.surface().borrow();
        }
        require(lease.has_value(), "no borrow of a presentable surface");
        require(lease->current(), "the borrow is not of the current generation");
        submitLeased(engine, std::make_shared<gfx::Lease>(std::move(*lease)), sequence);
        run.window->pumpFor(interval);
    }
    require(pumpUntil(*run.window,
                      [&] {
                          return engine.completedFrames() == 12;
                      }),
            "the command buffers did not all complete: " + engine.lastFailure());
    require(engine.failedFrames() == 0, "a frame failed: " + engine.lastFailure());
    if (during == During::coveredLate)
        cover(*run.window);
    const auto shown = [&] {
        return during == During::coveredLate ? 0 : engine.presentedFrames();
    };
    pumpUntil(
        *run.window,
        [&] {
            return isCovered() || shown() > 0;
        },
        5s);
    std::cout << engine.completedFrames() << " frames completed, " << shown() << " shown by the display\n";
    // A virtual machine's paravirtual GPU has no display that reports presentation times: frames complete, none is "shown".
    const bool virtualGpu = env.device.find("Paravirtual") != std::string::npos;
    if (showsNothing() || virtualGpu)
        std::cout << "NOT VERIFIED: "
                  << (virtualGpu ? "this machine has a paravirtual GPU" : "this session shows no window (a locked screen, a sleeping display)")
                  << ", so no display frame is counted\n";
    else if (covered)
        std::cout << "NOT VERIFIED: the window was covered during the run, so the frames shown by the display are not required\n";
    else if (shown() == 0) {
        const auto dropped = engine.unshownFrames();
        throw Failure{"the display took no frame in 5 s: " + std::to_string(dropped) + " answered for but not shown, "
                      + std::to_string(engine.completedFrames() - dropped) + " without an answer; window "
                      + (run.window->environment().occluded ? "occluded" : "visible")};
    }
    require(covered || showsNothing() || during == During::nothing, "the window was covered and the run did not see it");
    // The layer is the one the session lent, and its drawable size is the scene in pixels.
    const auto size                      = cocoa::msg<CGSize>(run.window->sceneLayer(), "drawableSize");
    const auto [sceneWidth, sceneHeight] = run.window->sceneSize();
    require(static_cast<int>(size.width) == static_cast<int>(sceneWidth * env.scale + 0.5)
                && static_cast<int>(size.height) == static_cast<int>(sceneHeight * env.scale + 0.5),
            "the drawable size is not the scene in pixels");
    return 0;
}

/// A refusal in a window that is seen is not excused: present() fails with its own message.
int presentRefused() {
    try {
        present(nativerender::MetalEngine::Shading::gpu, During::refused);
    } catch (const Failure& failure) {
        require(failure.why == "no borrow of a presentable surface", "present() failed for another reason: " + failure.why);
        return 0;
    }
    throw Failure{"present() accepted a refused borrow in a window that is seen"};
}

/// The scene and the panel stay usable when the window is resized: the panel keeps its width, the scene takes the rest, the
/// geometry is republished, the layer follows and the page is laid out in the panel.
int resize() {
    auto  run  = start();
    auto  page = run.window->mountHtml("<!doctype html><body style='margin:0'><input id='box'><button id='go'>go</button></body>");
    auto& view = static_cast<cocoa::View&>(*page);
    require(pumpUntil(*run.window,
                      [&] {
                          return !view.loading();
                      }),
            "the page never loaded");
    nativerender::MetalEngine engine;
    for (const auto [width, height] : {
             std::pair{700, 420},
             std::pair{900, 500},
             std::pair{520, 360}
    }) {
        run.window->resize(width, height);
        require(pumpUntil(*run.window,
                          [&] {
                              const auto g = run.session.surface().snapshot().geometry;
                              return g && static_cast<int>(g->bounds.width) == width && static_cast<int>(g->bounds.height) == height;
                          }),
                "the geometry of " + std::to_string(width) + "x" + std::to_string(height) + " was never published");
        const auto [scene, panel] = run.window->paneFrames();
        require(static_cast<int>(scene.size.width) == width && static_cast<int>(panel.size.width) == 360, "the panel does not keep its width");
        require(panel.origin.x == scene.size.width, "the panel is not beside the scene");
        const auto size  = cocoa::msg<CGSize>(run.window->sceneLayer(), "drawableSize");
        const auto scale = run.session.surface().snapshot().geometry->scale;
        require(static_cast<int>(size.width) == static_cast<int>(width * scale + 0.5), "the drawable did not follow the resize");
        // A frame still goes to the new size, and the page still answers with the panel's width.
        auto lease = run.session.surface().borrow();
        require(lease.has_value(), "no borrow after the resize");
        submitLeased(engine, std::make_shared<gfx::Lease>(std::move(*lease)), 1);
        const auto inner = view.evaluate("String(window.innerWidth)");
        require(inner && *inner == "360", "the page is not laid out in the panel: " + inner.value_or("no answer"));
    }
    require(pumpUntil(*run.window,
                      [&] {
                          return engine.completedFrames() == 3;
                      }),
            "a frame after a resize did not complete");
    require(run.window->viewAt(100, 100) == "scene" && run.window->viewAt(static_cast<double>(run.window->paneFrames().second.origin.x + 50), 100) == "web",
            "AppKit does not give the point of each pane to its view");
    return 0;
}

/// A scene of no width: not presentable, borrows refused for that reason, the drawable keeps its last pixels, and the same
/// generation presents again once the scene has a size.
int zeroSize() {
    auto                      run = start();
    nativerender::MetalEngine engine;
    const auto                generation = run.session.surface().snapshot().generation;
    run.window->resize(0, 300);
    require(pumpUntil(*run.window,
                      [&] {
                          const auto snapshot = run.session.surface().snapshot();
                          return snapshot.geometry && !snapshot.presentable();
                      }),
            "a scene of no width stayed presentable");
    const auto refused = run.session.surface().borrow();
    require(!refused.has_value() && refused.error() == gfx::BorrowError::notPresentable, "a borrow was lent for a scene of no width");
    require(run.session.surface().snapshot().generation == generation, "a resize replaced the surface");
    const auto size = cocoa::msg<CGSize>(run.window->sceneLayer(), "drawableSize");
    require(size.width >= 1 && size.height >= 1, "the drawable was given a size of zero");
    run.window->resize(640, 400);
    require(pumpUntil(*run.window,
                      [&] {
                          return run.session.surface().snapshot().presentable();
                      }),
            "the surface did not present again");
    require(run.session.surface().snapshot().generation == generation, "the generation changed with the size");
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow after the scene came back");
    submitLeased(engine, std::make_shared<gfx::Lease>(std::move(*lease)), 1);
    require(pumpUntil(*run.window,
                      [&] {
                          return engine.completedFrames() == 1;
                      }),
            "no frame after the scene came back");
    return 0;
}

/// The window is closed while a Metal command still waits on the GPU: the layer is revoked at once, and released only after the
/// command completed and the lease went back, with nothing left behind.
int closeInFlight() {
    auto                      run = start();
    nativerender::MetalEngine engine;
    engine.holdFrames();
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow");
    auto held = std::make_shared<gfx::Lease>(std::move(*lease));
    submitLeased(engine, held, 1);
    const auto& counts = *run.window->counters();
    run.window->close();
    run.window->pump();
    require(run.window->closed(), "the window did not close");
    require(!held->current(), "the lease is still current after the window closed");
    require(run.session.surface().snapshot().state == gfx::SurfaceState::detached, "the session did not detach with the window");
    require(counts.released == 0 && counts.surfaces == 1, "the layer was released while a command still used it");
    require(engine.completedFrames() == 0, "the command did not wait for the GPU event");
    const auto idle = run.session.awaitIdle(300ms);
    require(idle.has_value() && *idle == gfx::IdleStatus::timedOut, "the session reported idle with a command in flight");
    engine.releaseFrames();
    require(pumpUntil(*run.window,
                      [&] {
                          return engine.completedFrames() == 1;
                      }),
            "the held command never completed");
    require(pumpUntil(
                *run.window,
                [&] {
                    return counts.released == 1;
                },
                5s),
            "the layer was not released after the last command");
    const auto done = run.session.awaitIdle(2s);
    require(done.has_value() && *done == gfx::IdleStatus::idle, "the session never became idle");
    require(counts.surfaces == 0 && counts.releasedTwice == 0 && counts.releasedAbroad == 0 && counts.views == 0, "something was left behind");
    return 0;
}

/// The layer is lost: engines stop, a command in flight finishes on the old layer, a new layer of a new generation is made.
/// A second session on the window of a first one: the first loses its surface at once, and only the second serves the window.
int replacedSession() {
    auto run   = start();
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow");
    auto attached = gfx::attachDesktop(run.window->interfaceLoop().executor(), run.window, attachOptions());
    require(pumpUntil(*run.window,
                      [&] {
                          return attached.wait_for(0s) == std::future_status::ready;
                      }),
            "the second attachment never completed");
    auto second = attached.get();
    require(second.has_value(), "the second attachment failed");
    require(!lease->current(), "the lease of the replaced session is still current");
    require(!run.session.surface().snapshot().presentable(), "the replaced session still has a presentable surface");
    require(pumpUntil(*run.window,
                      [&] {
                          return second->surface().snapshot().presentable();
                      }),
            "the second session never got a surface");
    run.window->close();
    run.window->pump();
    require(!second->surface().snapshot().presentable(), "the surface outlived the close of the window");
    return 0;
}

int targetLost() {
    auto                      run = start();
    nativerender::MetalEngine engine;
    const auto                first = run.session.surface().snapshot().generation;
    engine.holdFrames();
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow");
    auto held = std::make_shared<gfx::Lease>(std::move(*lease));
    submitLeased(engine, held, 1);
    run.window->dropTarget("the Metal layer was destroyed");
    run.window->pump();
    require(!held->current(), "the lease of a lost layer is still current");
    require(run.window->counters()->released == 0, "the lost layer was released under a command");
    engine.releaseFrames();
    require(pumpUntil(
                *run.window,
                [&] {
                    return run.window->counters()->released == 1;
                },
                5s),
            "the lost layer was never released");
    require(pumpUntil(*run.window,
                      [&] {
                          return run.session.surface().snapshot().presentable();
                      }),
            "no new surface after the loss");
    require(run.session.surface().snapshot().generation > first, "the new surface has the generation of the lost one");
    auto again = run.session.surface().borrow();
    require(again.has_value(), "no borrow of the new surface");
    submitLeased(engine, std::make_shared<gfx::Lease>(std::move(*again)), 2);
    require(pumpUntil(*run.window,
                      [&] {
                          return engine.completedFrames() == 2;
                      }),
            "the new layer did not present");
    return 0;
}

/// The page of the panel is usable beside the scene: the content policy applies, the page takes the pointer and the keyboard, and
/// the scene view is not under it.
int page() {
    auto run  = start();
    auto html = run.window->mountHtml(
        "<!doctype html><body style='margin:0'><button id='go' style='position:absolute;left:10px;top:10px;width:80px;height:40px'>go</button>"
        "<input id='box' style='position:absolute;left:10px;top:70px;width:120px'>"
        "<script>window.clicks=0;document.getElementById('go').onclick=()=>{window.clicks++};</script></body>");
    auto& view = static_cast<cocoa::View&>(*html);
    require(pumpUntil(*run.window,
                      [&] {
                          return !view.loading();
                      }),
            "the page never loaded");
    const auto [scene, panel] = run.window->paneFrames();
    // A click on the button, as AppKit delivers it to the window: the page counts it.
    auto*         nativeWindow  = run.window->nativeWindow();
    const auto    windowNumber  = cocoa::msg<long>(nativeWindow, "windowNumber");
    const auto    contentHeight = cocoa::rectOf(cocoa::msg(nativeWindow, "contentView"), "bounds").size.height;
    const CGPoint at{panel.origin.x + 50, contentHeight - 30};
    require(run.window->viewAt(at.x, at.y) == "web", "the point of the button is not over the web view");
    for (const unsigned long type : {1UL /* left down */, 2UL /* left up */}) {
        const auto event = cocoa::msg(cocoa::classNamed("NSEvent"),
                                      "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:",
                                      type,
                                      at,
                                      0UL,
                                      0.0,
                                      windowNumber,
                                      static_cast<id>(nullptr),
                                      1L,
                                      1L,
                                      1.0F);
        // A window that is not the key window (a locked screen, an application in the background) would use the first click to become
        // it: the event goes to the view AppKit found under the point, as `sendEvent:` does once the window is key.
        const auto target = cocoa::msg(cocoa::msg(nativeWindow, "contentView"), "hitTest:", at);
        cocoa::msg<void>(target, type == 1UL ? "mouseDown:" : "mouseUp:", event);
        run.window->pumpFor(300ms);
    }
    const auto clicks = view.evaluate("String(window.clicks)");
    require(clicks && *clicks == "1", "the click did not reach the page: " + clicks.value_or("no answer"));
    // A view that cannot be made leaves nothing behind: no view counted, no pane, and the window still takes a good one.
    {
        const auto       viewsBefore = run.window->counters()->views.load();
        const auto       paneBefore  = run.window->paneFrames().second;
        gfx::ViewRequest request;
        request.url = "http://[::1";
        bool thrown = false;
        try {
            static_cast<void>(run.window->mountView(request));
        } catch (const std::exception&) {
            thrown = true;
        }
        require(thrown, "a view of an invalid URL was mounted");
        require(run.window->counters()->views == viewsBefore, "a failed mount left a view counted");
        const auto paneAfter = run.window->paneFrames().second;
        require(paneAfter.origin.x == paneBefore.origin.x && paneAfter.size.width == paneBefore.size.width,
                "a failed mount changed the pane of the view that was there");
    }
    // The page cannot leave its origin.
    const auto before = view.refused();
    static_cast<void>(view.evaluate("location.href = 'https://example.invalid/'", 2s));
    pumpUntil(
        *run.window,
        [&] {
            return view.refused() > before;
        },
        5s);
    require(view.refused() > before, "a navigation outside the application's origin was not refused");
    // A page mounted over the session's view hides it, and the window is resized meanwhile: when the page goes, the view below is
    // laid out again for the new size.
    {
        run.window->resize(900, 560);
        run.window->pumpFor(300ms);
        const auto sizedOver = run.window->paneFrames().second;
        html.reset();
        run.window->pumpFor(100ms);
        const auto restored = run.window->paneFrames().second;
        require(restored.size.width > 0 && restored.size.width == sizedOver.size.width && restored.size.height == sizedOver.size.height,
                "the view restored below a page was not laid out again for the new size");
        require(run.window->viewAt(restored.origin.x + 5, 100) == "web", "the restored view of the session is not under the point");
        run.window->resize(1100, 640);
    }
    return 0;
}

bool sameColour(std::uint32_t found, std::uint32_t wanted) {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 24)
            return false;  // the window server converts to the colours of the display
    return true;
}

/// The title, full screen and back, the theme, the background and the captured content of the window: the services the three
/// adapters give under the same names. A discreet window is never put in full screen, nor captured.
int windowControls() {
    auto options       = testOptions();
    options.title      = "caf\xC3\xA9";
    options.darkTheme  = true;
    options.background = 0x204060;
    // Smaller than any screen: AppKit shrinks a window wider than its screen, then gives it the size it asked for when it leaves
    // full screen (1100 points on the 1024 of a hosted machine), so its size before and after would differ.
    options.width       = 900;
    options.height      = 520;
    const bool discreet = options.discreet;
    auto       run      = start(std::move(options));
    auto&      window   = *run.window;
    auto       html     = window.mountHtml("<!doctype html><body style='margin:0;background:#e01010'></body>");
    auto&      view     = static_cast<cocoa::View&>(*html);
    require(pumpUntil(window,
                      [&] {
                          return !view.loading();
                      }),
            "the page never loaded");
    const auto title = [&] {
        return std::string(cocoa::msg<const char*>(cocoa::msg(window.nativeWindow(), "title"), "UTF8String"));
    };
    require(title() == "caf\xC3\xA9", "the title given at the start is not that of the window: " + title());
    window.setTitle("renomm\xC3\xA9");
    require(title() == "renomm\xC3\xA9", "the title did not change: " + title());
    const auto dark = view.evaluate("String(matchMedia('(prefers-color-scheme: dark)').matches)");
    require(dark && *dark == "true", "the page does not see the dark theme: " + dark.value_or("no answer"));

    if (discreet) {
        require(!window.renderContent(100ms), "a discreet window gave a content");
        std::cout << "NOT VERIFIED: the windows of this session are discreet, neither the capture nor full screen is run\n";
    } else {
        // The scene, which no engine has painted yet, and the page beside it.
        std::string found;
        const bool  seen = pumpUntil(window, [&] {
            const auto drawn = window.renderContent(1s);
            if (!drawn) {
                found = drawn.error();
                return false;
            }
            const auto         panel = window.paneFrames().second;
            const auto         scene = drawn->at(40, 40), page = drawn->at(panel.origin.x + panel.size.width / 2, panel.size.height / 2);
            std::ostringstream text;
            text << std::hex << "scene " << scene << ", page " << page << std::dec << " in " << drawn->width << 'x' << drawn->height;
            found = text.str();
            return sameColour(scene, 0x204060) && sameColour(page, 0xE01010);
        });
        if (!seen && showsNothing())
            std::cout << "NOT VERIFIED: this session shows no window, the capture gave: " << found << '\n';
        else
            require(seen, "the captured content is not that of the window: " + found);
        std::cout << "captured " << found << '\n';

        const auto before = window.sceneSize();
        window.setFullscreen(true);
        const bool entered = pumpUntil(window, [&] {
            // On a small screen the window already had the whole width.
            const auto now = window.sceneSize();
            return window.isFullscreen() && (now.first > before.first || now.second > before.second);
        });
        if (!entered) {
            // The window server of a session nobody sees may leave the request without an answer.
            const auto now = window.sceneSize();
            require(showsNothing(),
                    std::format("the window did not go to full screen: {}, scene {} x {}, before {} x {}",
                                window.isFullscreen() ? "it says it did" : "it says it did not",
                                now.first,
                                now.second,
                                before.first,
                                before.second));
            std::cout << "NOT VERIFIED: this session gives no full screen\n";
        } else {
            require(pumpUntil(window,
                              [&] {
                                  const auto geometry = run.session.surface().snapshot().geometry;
                                  return geometry && geometry->pixels().width == static_cast<int>(window.sceneSize().first * geometry->scale + 0.5);
                              }),
                    "full screen did not reach the published geometry");
            window.setFullscreen(false);  // AppKit may still be animating the entry: the request is kept until it ends
            const bool left  = pumpUntil(window, [&] {
                return !window.isFullscreen() && window.sceneSize() == before;
            });
            const auto after = window.sceneSize();
            require(left,
                    std::format("the window did not get its size back: {}, scene {} x {}, before {} x {}",
                                window.isFullscreen() ? "still in full screen" : "out of full screen",
                                after.first,
                                after.second,
                                before.first,
                                before.second));
        }
    }
    html.reset();
    window.close();
    window.pump();
    window.setTitle("gone");
    window.setFullscreen(true);
    require(!window.isFullscreen(), "a closed window is in full screen");
    require(!window.renderContent(100ms), "a closed window gave a content");
    return 0;
}

/// The geometry is what AppKit reports, and it is republished only when it changed; the drawable is the scene times the scale.
int scale() {
    auto       run   = start();
    const auto first = run.session.surface().snapshot();
    require(first.geometry.has_value(), "no geometry");
    const auto revision = first.revision;
    for (int turn = 0; turn < 5; ++turn) {
        run.window->backingChanged();  // what AppKit's notification of a new scale or screen runs; nothing changed
        run.window->pump();
    }
    require(run.session.surface().snapshot().revision == revision, "an unchanged geometry was republished");
    const auto env = run.window->environment();
    require(first.geometry->scale == env.scale && env.scale >= 1, "the scale of the geometry is not the backing scale factor");
    const auto count = cocoa::msg<unsigned long>(cocoa::msg(cocoa::classNamed("NSScreen"), "screens"), "count");
    std::cout << count << " screen(s), scale " << env.scale << (count > 1 ? "" : " (a move between screens is not exercised on one screen)") << '\n';
    if (count > 1) {
        // On another screen the same surface goes on, with the scale and the refresh rate that AppKit gives there.
        const auto other = nativerender::macstage::anotherScreen(*run.window);
        require(other != nullptr, "no screen but that of the window, of several");
        nativerender::macstage::moveToScreen(*run.window, other);
        run.window->pumpFor(300ms);
        require(cocoa::msg<BOOL>(cocoa::msg(run.window->nativeWindow(), "screen"), "isEqual:", other), "the window did not go to the other screen");
        const auto moved = run.session.surface().snapshot();
        require(moved.presentable() && moved.generation == first.generation, "the move to another screen replaced the surface or hid it");
        require(moved.geometry->scale == cocoa::msg<double>(other, "backingScaleFactor"), "the geometry has not the scale of the other screen");
        require(moved.geometry->refreshHz == static_cast<double>(cocoa::msg<long>(other, "maximumFramesPerSecond")),
                "the geometry has not the refresh rate of the other screen");
    }
    return 0;
}

/// The page of the example, served by a real WebFront application to the web view that the window mounted, proves it is that view
/// and gives a command to the scene that a real Metal engine presents; a refused value rejects the page's Promise. The page relays
/// the gestures from its animation frames, which WebKit stops in a covered window: they are then said not to be verified, while a
/// gesture lost in a window that is seen is a failure. `covering` covers the window before the first gesture.
int command(bool covering = false) {
    bool       notVerified = false;
    const auto drive       = [&](cocoa::Window& window, nativerender::Controls& controls) -> std::string {
        // Whether the gesture came through; one that did not in a covered window ends the test without failing it.
        const auto relayed = [&](const auto& done) {
            bool came = false, covered = false;
            pumpUntil(window, [&] {
                came    = done();
                covered = covered || window.environment().occluded;
                return came || covered;
            });
            notVerified = covered && !came;
            if (notVerified)
                std::cout << "NOT VERIFIED: the window was covered during the run, so the gestures relayed by its page are not required\n";
            return came;
        };
        const auto waitFor = [&](const std::string& expression, const std::string& expected) {
            return pumpUntil(
                window,
                [&] {
                    const auto value = window.evaluate(expression, 2s);
                    return value && *value == expected;
                },
                20s);
        };
        // The page loads from the server of the application, connects, and attaches to the telemetry of the engine.
        if (!waitFor("String(document.querySelector('#native-scene [name=telemetry]') !== null && !document.querySelector('#native-scene "
                     "[name=telemetry]').textContent.startsWith('waiting'))",
                     "true"))
            return "the page of the example never received the telemetry of the engine";
        static_cast<void>(window.evaluate("window.cameraDone = 'pending'; webFront.cppFunction('scene.camera')(0.9, 0.5, 7).then(() => { window.cameraDone = "
                                          "'ok'; }, (e) => { window.cameraDone = String(e); })",
                                          2s));
        const auto changed = pumpUntil(window, [&] {
            const auto camera = controls.snapshot().first.camera;
            return camera.azimuth == 0.9 && camera.elevation == 0.5 && camera.distance == 7;
        });
        if (!changed)
            return "the command of the page did not reach the controls of the engine";
        if (!waitFor("window.cameraDone", "ok"))
            return "the Promise of the camera command did not settle as fulfilled";
        // A value out of range is refused at once, in the page: its Promise rejects and the scene is left as it was.
        static_cast<void>(window.evaluate("globalThis.refusal = 'pending'; webFront.cppFunction('scene.camera')(0.9, 0.5, 1e9).then(() => { globalThis.refusal "
                                          "= 'accepted'; }, () => { globalThis.refusal = 'rejected'; })",
                                          2s));
        if (!waitFor("globalThis.refusal", "rejected"))
            return "a command with a value out of range was not rejected";
        if (controls.snapshot().first.camera.distance != 7)
            return "a refused command changed the scene";
        // A drag over the scene, as AppKit delivers it, orbits the camera; the page relays it by the same command.
        auto*      nativeWindow = window.nativeWindow();
        auto*      content      = cocoa::msg(nativeWindow, "contentView");
        const auto number       = cocoa::msg<long>(nativeWindow, "windowNumber");
        const auto pane         = window.paneFrames().second;
        const auto at           = [&](double x) {
            return CGPoint{pane.origin.x + x, 60};  // below the controls, the panel is the gesture's
        };
        auto*      target = cocoa::msg(content, "hitTest:", at(100));
        const auto mouse  = [&](unsigned long type, double x) {
            const auto event = cocoa::msg(cocoa::classNamed("NSEvent"),
                                          "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:",
                                          type,
                                          at(x),
                                          0UL,
                                          0.0,
                                          number,
                                          static_cast<id>(nullptr),
                                          1L,
                                          1L,
                                          1.0F);
            cocoa::msg<void>(target, type == 1UL ? "mouseDown:" : type == 2UL ? "mouseUp:" : "mouseDragged:", event);
            window.pumpFor(100ms);
        };
        if (covering) {
            cover(window);
            if (!waitFor("document.visibilityState", "hidden"))
                return "the page of a covered window does not find itself hidden";
        }
        mouse(1UL, 100);
        mouse(6UL, 150);
        mouse(6UL, 200);
        mouse(2UL, 200);
        if (!relayed([&] {
                return std::fabs(controls.snapshot().first.camera.azimuth - (0.6 - 1.0)) < 0.05;
            }))
            return notVerified ? "" : "a drag over the scene did not orbit the camera: azimuth " + std::to_string(controls.snapshot().first.camera.azimuth);
        if (controls.snapshot().first.camera.distance != 6)
            return "a drag changed the distance, which the page holds at its own value";
        // A gesture interrupted before its frame is forgotten: the next command does not carry it.
        static_cast<void>(window.evaluate("document.getElementById('native-gestures').dispatchEvent(new WheelEvent('wheel', {deltaY: 500, cancelable: true}));"
                                          "dispatchEvent(new Event('blur'));"
                                          "const slider = document.querySelector('#native-scene [name=azimuth]');"
                                          "slider.value = '0.25'; slider.dispatchEvent(new Event('input')); 'ok'",
                                          2s));
        if (!relayed([&] {
                return controls.snapshot().first.camera.azimuth == 0.25;
            }))
            return notVerified ? "" : "the slider's command did not reach the engine";
        window.pumpFor(300ms);
        if (controls.snapshot().first.camera.distance != 6)
            return "an interrupted zoom was sent later: distance " + std::to_string(controls.snapshot().first.camera.distance);
        return {};
    };
    const auto outcome = nativerender::runMacWindow(0, 1, 60, drive, {}, nativerender::MetalEngine::Shading::gpu, webfront::testdriver::discreetWindows());
    require(outcome != 0 || !covering || notVerified, "the window was covered and its gestures still counted as verified");
    return outcome;
}

int absent() {
    auto options         = testOptions();
    options.withoutMetal = true;
    auto       window    = cocoa::Window::create(options);
    const auto offer     = window->offer();
    require(!offer.supportsGraphics() && offer.unavailable.find("Metal") != std::string::npos,
            "a machine with no Metal offered a surface or did not say why: " + offer.unavailable);
    const auto refusal = gfx::negotiate(offer,
                                        {
                                            .preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
                                            .fallbacks = {}
    });
    require(!refusal.has_value() && refusal.error().message().find("Metal") != std::string::npos, "the refusal does not carry the diagnostic");
    window->show();
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, attachOptions());
    require(pumpUntil(*window,
                      [&] {
                          return attached.wait_for(0s) == std::future_status::ready;
                      }),
            "the attachment never answered");
    const auto outcome = attached.get();
    require(!outcome.has_value() && outcome.error().error == gfx::AttachError::capabilities, "a session attached to a window with no Metal device");
    std::cout << "unavailable: " << offer.unavailable << '\n';
    // The window that cannot even be made refuses as a container, without an exception for the application.
    return 0;
}


const std::string probeHtml =
    "<!doctype html><html style='background:%s'><body style='margin:0;background:%s'>"
    "<button id='go' style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;background:#e01010'></button></body></html>";

std::string probeWith(const std::string& background) {
    std::string html = probeHtml;
    for (auto at = html.find("%s"); at != std::string::npos; at = html.find("%s"))
        html.replace(at, 2, background);
    return html;
}

/// With public API only the overlay is refused, with the measure that shows why, and the explicit fallback (the panel) is offered.
int overlayRefused() {
    auto options      = testOptions();
    options.layout    = cocoa::Layout::overlay;
    auto       window = cocoa::Window::create(options);
    const auto before = window->offer();
    require(!before.supportsGraphics() && !before.unavailable.empty(), "the overlay was offered before any proof");
    settle(*window);
    const auto proof = window->qualifyOverlay();
    if (proof) {
        // A system whose public API makes the view transparent: the whole contract of a qualified overlay then holds.
        std::cout << "overlay qualified with public API only\n";
        const auto offer = window->offer();
        require(offer.provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}), "the qualified overlay is not offered");
        require(!offer.provides({gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}),
                "an overlay window offered the panel");
        return 0;
    }
    std::cout << "overlay refused: " << proof.error() << '\n';
    require(proof.error().find("does not show through") != std::string::npos || proof.error().find("cannot be composited") != std::string::npos,
            "refused for another reason than the opacity: " + proof.error());
    require(!window->offer().supportsGraphics() && window->offer().unavailable == proof.error(), "the offer does not carry the refusal");
    require(window->overlayProof() && !window->overlayProof()->transparent, "the proof does not say that the page is not transparent");
    // The strict refusal: negotiating the overlay alone fails with the reason.
    const auto refusal = gfx::negotiate(window->offer(),
                                        {
                                            .preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page},
                                            .fallbacks = {}
    });
    require(!refusal.has_value() && refusal.error().message().find(proof.error()) != std::string::npos, "the refusal does not carry the proof");
    // The explicit fallback is real: with the panel declared as the fallback, the panel window is negotiated.
    auto       panel  = cocoa::Window::create(testOptions());
    const auto chosen = gfx::negotiate(panel->offer(),
                                       {
                                           .preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page},
                                           .fallbacks = {{gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}}
    });
    require(chosen.has_value(), "the explicit fallback to the panel was not negotiated");
    // A refused window attaches nothing.
    auto attached = gfx::attachDesktop(
        window->interfaceLoop().executor(),
        window,
        {
            .capabilities = {.preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}, .fallbacks = {}},
            .url          = webfront::testdriver::unservedPage,
            .proofs       = {},
            .listener     = {}
    });
    require(pumpUntil(*window,
                      [&] {
                          return attached.wait_for(0s) == std::future_status::ready;
                      }),
            "the attachment never answered");
    require(!attached.get().has_value(), "a refused overlay attached a session");
    return 0;
}

/// The positive control: a view made transparent by the non-public setting qualifies, and the proof refuses the pages that would fool a
/// colour check. Skipped where even that setting does not work.
int overlayControl() {
    auto options          = testOptions();
    options.layout        = cocoa::Layout::overlay;
    options.configureView = transparentByKvc;
    auto window           = cocoa::Window::create(options);
    settle(*window);
    qualifyControlOrSkip(*window);
    const auto proof = window->overlayProof();
    require(proof.has_value(), "no proof was kept");
    std::cout << "positive control qualified: scene alone " << std::hex << proof->sceneAlone << " through " << proof->sceneThrough << ", control "
              << proof->controlAlone << " -> " << proof->controlOver << std::dec << '\n';
    require(proof->transparent && proof->controlDrawn && proof->pageOwnsInput, "an incomplete proof was accepted");
    const auto offer = window->offer();
    require(offer.provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}), "the qualified overlay is not offered");
    require(!offer.provides({gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}),
            "an overlay window offered the panel");
    require(!offer.provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}),
            "toolkit input offered over a page that covers the scene");
    // An opaque page hides the scene: the proof fails on the transparency, not on the control.
    const auto hidden = window->qualifyOverlay(probeWith("#00ff00"));
    require(!hidden.has_value() && hidden.error().find("does not show through") != std::string::npos, "an opaque page was qualified as an overlay");
    require(hidden.error().find("control is not drawn") == std::string::npos, "the control was not rendered by the probe: " + hidden.error());
    require(!window->offer().supportsGraphics(), "the overlay stayed offered after a failed proof");
    // An opaque page with no control: nothing proves that the page was drawn, and the control is refused.
    const auto bare = window->qualifyOverlay("<!doctype html><html style='background:#00ff00'><body style='margin:0;background:#00ff00'></body></html>");
    require(!bare.has_value(), "an opaque page without a control was qualified as an overlay");
    require(bare.error().find("control is not drawn") != std::string::npos, "the missing control was not reported: " + bare.error());
    // An opaque page painted with the colour of the scene matches a colour check: only a scene that changes shows it.
    const auto camouflaged = window->qualifyOverlay(probeWith("#2040c0"));
    require(!camouflaged.has_value() && camouflaged.error().find("does not show through") != std::string::npos,
            "an opaque page of the colour of the scene was qualified as an overlay");
    require(window->qualifyOverlay().has_value(), "the overlay did not qualify again");
    return 0;
}

/// The overlay under a live surface and a session is not measured again, and a qualification under a mounted view is declined.
int overlayDeclined() {
    auto options          = testOptions();
    options.layout        = cocoa::Layout::overlay;
    options.configureView = transparentByKvc;
    auto window           = cocoa::Window::create(options);
    settle(*window);
    qualifyControlOrSkip(*window);
    auto attached = gfx::attachDesktop(
        window->interfaceLoop().executor(),
        window,
        {
            .capabilities = {.preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}, .fallbacks = {}},
            .url          = webfront::testdriver::unservedPage,
            .proofs       = {},
            .listener     = {}
    });
    require(pumpUntil(*window,
                      [&] {
                          return attached.wait_for(0s) == std::future_status::ready;
                      }),
            "the attachment never answered");
    auto session = attached.get();
    require(session.has_value(), "the qualified overlay did not attach");
    require(!window->qualifyOverlay().has_value(), "the overlay was qualified under an attached session");
    require(window->offer().supportsGraphics(), "a declined qualification withdrew the overlay");
    return 0;
}

/// A real Metal engine under a transparent HUD page: input reaches the page, frames keep completing while the page's script blocks, and the
/// scene is shown behind the page. The panel layout of the same machine and the same engine is the reference.
struct HudRun {
    std::uint32_t frames{0};
    std::uint64_t shown{0};
    std::uint32_t duringBlock{0};
    bool          virtualGpu{false};
    std::string   inputs;
};

HudRun hudRun(bool overlay, bool animated) {
    auto options   = testOptions();
    options.layout = overlay ? cocoa::Layout::overlay : cocoa::Layout::panel;
    if (overlay)
        options.configureView = transparentByKvc;
    else
        options.width += options.panelWidth;  // the same scene size in both layouts: the engine shades the same pixels
    auto window = cocoa::Window::create(options);
    settle(*window);
    if (overlay)
        qualifyControlOrSkip(*window);
    auto attached = gfx::attachDesktop(
        window->interfaceLoop().executor(),
        window,
        {
            .capabilities = {.preferred =
                                 overlay ? gfx::Configuration{gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}
                                         : gfx::Configuration{gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
                             .fallbacks = {}},
            .url          = webfront::testdriver::unservedPage,
            .proofs       = {},
            .listener     = {}
    });
    require(pumpUntil(*window,
                      [&] {
                          return attached.wait_for(0s) == std::future_status::ready;
                      }),
            "the attachment never completed");
    auto outcome = attached.get();
    require(outcome.has_value(), "the attachment failed: " + (outcome ? std::string{} : outcome.error().message));
    auto session = std::move(*outcome);
    require(pumpUntil(*window,
                      [&] {
                          return session.surface().snapshot().presentable();
                      }),
            "the surface never became presentable");
    // The HUD: transparent, a control, a field, a scroller, and (animated) a counter that moves every frame of the page.
    std::string hud =
        "<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
        "<button id='go' style='position:absolute;left:10px;top:10px;width:80px;height:40px'>go</button>"
        "<input id='box' style='position:absolute;left:10px;top:70px;width:120px'>"
        "<div id='tick' style='position:absolute;right:60px;top:10px;color:#fff;font:20px monospace'>0</div>"
        "<div id='box2' style='position:absolute;left:10px;top:110px;width:120px;height:60px;overflow:auto'><div style='height:600px'>x</div></div>"
        "<script>window.clicks=0;window.ticks=0;document.getElementById('go').onclick=()=>{window.clicks++};";
    if (animated)
        hud += "(function t(){window.ticks++;document.getElementById('tick').textContent=window.ticks;"
               "document.getElementById('tick').style.transform='translateX('+(window.ticks%50)+'px)';requestAnimationFrame(t)})();";
    hud       += "</script></body>";
    auto  html = window->mountHtml(hud);
    auto& view = static_cast<cocoa::View&>(*html);
    require(pumpUntil(*window,
                      [&] {
                          return !view.loading();
                      }),
            "the HUD never loaded");
    nativerender::MetalEngine        engine;
    nativerender::Controls           controls{nativerender::Settings{.load = 2}};
    nativerender::Presenter::Options presenting;
    presenting.frameInterval = std::chrono::microseconds{16667};
    nativerender::Presenter presenter{session.surface(), engine, controls, presenting};
    presenter.start();
    HudRun result;
    window->pumpFor(1500ms);
    if (animated) {
        // The visible counter of the page moves while the engine presents under it.
        const auto first = view.evaluate("String(window.ticks)");
        window->pumpFor(500ms);
        const auto later    = view.evaluate("String(window.ticks)");
        const bool advanced = first && later && std::stol(*later) > std::stol(*first);
        if (!advanced && showsNothing())
            std::cout << "NOT VERIFIED: WebKit does not run animation frames of a window nobody can see (" << first.value_or("?") << " -> "
                      << later.value_or("?") << ")\n";
        else
            require(advanced, "the animation of the HUD did not advance: " + first.value_or("?") + " -> " + later.value_or("?"));
    }
    // Input: a click on the control, typing in the field and a scroll of the scroller, delivered as AppKit does, to the view under the point.
    auto*      nativeWindow  = window->nativeWindow();
    const auto windowNumber  = cocoa::msg<long>(nativeWindow, "windowNumber");
    const auto contentHeight = cocoa::rectOf(cocoa::msg(nativeWindow, "contentView"), "bounds").size.height;
    const auto point         = [&](double x, double y) {
        return CGPoint{x, contentHeight - y};
    };
    const auto click = [&](CGPoint at) {
        for (const unsigned long type : {1UL, 2UL}) {
            const auto event  = cocoa::msg(cocoa::classNamed("NSEvent"),
                                           "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:",
                                           type,
                                           at,
                                           0UL,
                                           0.0,
                                           windowNumber,
                                           static_cast<id>(nullptr),
                                           1L,
                                           1L,
                                           1.0F);
            const auto target = cocoa::msg(cocoa::msg(nativeWindow, "contentView"), "hitTest:", at);
            cocoa::msg<void>(target, type == 1UL ? "mouseDown:" : "mouseUp:", event);
            window->pumpFor(250ms);
        }
    };
    // The HUD covers the scene in the overlay: a point over a transparent area belongs to the page.
    if (overlay)
        require(window->viewAt(300, 300) == "web", "a transparent point of the overlay is not the page's");
    const double buttonX = overlay ? 50 : window->paneFrames().second.origin.x + 50;
    click(point(buttonX, 30));
    const auto clicks = view.evaluate("String(window.clicks)");
    result.inputs    += "click:" + clicks.value_or("none");
    // Focus and typing: the field takes the focus on a click and the keys reach it.
    click(point(buttonX, 80));
    static_cast<void>(view.evaluate("document.getElementById('box').focus()"));
    for (const char key : std::string("abc")) {
        const auto text = cw::Owned(cw::string(std::string(1, key)));
        for (const unsigned long type : {10UL, 11UL}) {  // key down, key up
            const auto event = cocoa::msg(
                cocoa::classNamed("NSEvent"),
                "keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:",
                type,
                CGPoint{0, 0},
                0UL,
                0.0,
                windowNumber,
                static_cast<id>(nullptr),
                text.value,
                text.value,
                static_cast<BOOL>(false),
                static_cast<unsigned short>(0));
            const auto responder = cocoa::msg(nativeWindow, "firstResponder");
            cocoa::msg<void>(responder, type == 10UL ? "keyDown:" : "keyUp:", event);
        }
        window->pumpFor(100ms);
    }
    const auto typed = view.evaluate("document.getElementById('box').value");
    result.inputs   += " typed:" + typed.value_or("none");
    // The JS block: the page's script holds its process for a second; the call returns only once it ran, and frames of the engine
    // completed meanwhile.
    const auto blockStart = engine.completedFrames();
    const auto blocked    = view.evaluate("(()=>{const t=Date.now();while(Date.now()<t+1000);return 'blocked'})()", 10s);
    require(blocked && *blocked == "blocked", "the blocking script did not run: " + blocked.value_or("no answer"));
    result.duringBlock = static_cast<std::uint32_t>(engine.completedFrames() - blockStart);
    // A resize keeps both the scene and the HUD usable.
    window->resize(900, 560);
    window->pumpFor(700ms);
    const auto resized = window->sceneSize();
    require(resized.first >= 1 && resized.second >= 1, "the scene has no size after the resize");
    if (overlay)
        require(window->paneFrames().second.size.width >= 900 - 1, "the HUD does not follow the window");
    // The scene behind the page: with the web view hidden and shown, a point the page leaves transparent reads the same. AppKit may
    // not composite a CAMetalLayer into this readback: a blank scene is then reported, not counted as a pass.
    if (overlay) {
        const auto   bounds = cocoa::rectOf(cocoa::msg(nativeWindow, "contentView"), "bounds");
        const double x = bounds.size.width - 40, y = bounds.size.height / 2;
        const auto   alone = window->colourAt(x, y, false);
        const auto   shown = window->colourAt(x, y, true);
        require(alone && shown, "the window could not be composited");
        result.inputs += " scene:" + std::to_string(*alone) + "/" + std::to_string(*shown);
        if (*alone == 0xFFFFFF || *alone == 0)
            std::cout << "NOT VERIFIED: AppKit does not composite the Metal layer into this readback (blank scene); the pixels behind the page are proven with "
                         "the probe\n";
        else
            require(cocoa::detail::sameColour(*alone, *shown, 20),
                    "the page hides the scene: alone " + std::to_string(*alone) + ", with the page " + std::to_string(*shown));
    }
    const auto done = presenter.telemetry();
    result.frames   = done.completed;
    window->pumpFor(1000ms);
    presenter.stop();
    require(session.awaitIdle(5s).has_value(), "the engine did not give the layer back");
    result.shown = engine.presentedFrames();
    require(engine.failedFrames() == 0, "a frame of the engine failed under the HUD: " + engine.lastFailure());
    // The display took frames, except where it cannot (a locked screen, a paravirtual GPU).
    const bool virtualGpu = window->environment().device.find("Paravirtual") != std::string::npos;
    result.virtualGpu     = virtualGpu;
    if (showsNothing() || virtualGpu)
        std::cout << "NOT VERIFIED: no display frame is counted here (" << (virtualGpu ? "paravirtual GPU" : "no window can be seen") << ")\n";
    else
        require(result.shown > 0, "the display took no frame under the HUD");
    return result;
}

int overlayHud(bool animated) {
    const auto over  = hudRun(true, animated);
    const auto panel = hudRun(false, animated);
    std::cout << (animated ? "animated" : "static") << " HUD: overlay " << over.frames << " frames (" << over.shown << " shown, " << over.duringBlock
              << " during the script block, " << over.inputs << "), panel " << panel.frames << " frames (" << panel.shown << " shown)\n";
    require(over.inputs.find("click:1") != std::string::npos, "the click did not reach the HUD: " + over.inputs);
    require(over.inputs.find("typed:abc") != std::string::npos, "the typing did not reach the field of the HUD: " + over.inputs);
    require(over.frames > 0, "the engine under the HUD completed no frame");
    require(over.duringBlock > 0, "the engine stopped while the script of the page blocked");
    // The frames are a measure of the GPU: on a paravirtual one (the macOS runner) the hypervisor draws them, and the overlay once
    // gave 79 frames against 211 for the panel there (#1067) while the engine went on during the block of the script. The
    // comparison is asserted where the GPU is the machine's own, and only reported where it is not, as the frames the display took
    // already are.
    const std::string frames = "overlay " + std::to_string(over.frames) + " frames, panel " + std::to_string(panel.frames) + " frames";
    if (over.virtualGpu || panel.virtualGpu)
        std::cout << "NOT VERIFIED: the cost of the overlay is not compared on a paravirtual GPU (" << frames << ")\n";
    else
        require(over.frames * 2 >= panel.frames, "the overlay costs the engine more than half of its frames compared with the panel: " + frames);
    return 0;
}


/// The common regression page (#999) with the events AppKit delivers: in the panel, beside the scene, or over it.
int inputRegression(bool overlay, bool regions = false, bool byHand = false) {
    auto options = testOptions();
    if (overlay) {
        options.layout        = cocoa::Layout::overlay;
        options.configureView = transparentByKvc;  // the product refuses the overlay on this system: the test's positive control
    }
    auto window = cocoa::Window::create(std::move(options));
    settle(*window);
    if (overlay)
        qualifyControlOrSkip(*window);
    auto  html = window->mountHtml(inputregression::page(overlay));
    auto& view = static_cast<cocoa::View&>(*html);
    require(pumpUntil(*window,
                      [&] {
                          return !view.loading();
                      }),
            "the page never loaded");
    window->pumpFor(500ms);

    if (byHand) {
        inputregression::Desktop hand;
        hand.evaluate = [&](const std::string& expression) {
            return view.evaluate(expression);
        };
        hand.pump = [&](std::chrono::milliseconds time) {
            window->pumpFor(time);
        };
        auto             queue = std::make_shared<gfx::SceneInputQueue>();
        gfx::InputRouter router{queue};
        if (regions) {
            inputregression::publishHole(router, hand);
            window->routeInputs({.router = &router, .synchronize = {}});
        }
        const int code = inputregression::byHand(
            hand,
            [&] {
                return queue->drain();
            },
            [&] {
                return window->closed();
            });
        window->routeInputs({});
        return code;
    }

    auto*      nativeWindow  = window->nativeWindow();
    auto*      content       = cocoa::msg(nativeWindow, "contentView");
    const auto windowNumber  = cocoa::msg<long>(nativeWindow, "windowNumber");
    const auto contentHeight = cocoa::rectOf(content, "bounds").size.height;
    const auto left          = overlay ? 0.0 : window->paneFrames().second.origin.x;
    const auto point         = [=](double x, double y) {
        return CGPoint{left + x, contentHeight - y};
    };
    // A window that is not the key window would use the first click to become it: the event goes to the view under the point.
    const auto mouse = [&](unsigned long type, CGPoint at, id target, unsigned long flags = 0UL) {
        const auto event = cocoa::msg(cocoa::classNamed("NSEvent"),
                                      "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:",
                                      type,
                                      at,
                                      flags,
                                      0.0,
                                      windowNumber,
                                      static_cast<id>(nullptr),
                                      1L,
                                      1L,
                                      1.0F);
        cocoa::msg<void>(target, type == 1UL ? "mouseDown:" : type == 2UL ? "mouseUp:" : "mouseDragged:", event);
        window->pumpFor(60ms);
    };
    const auto key = [&](const char* characters, unsigned short code, unsigned long modifiers) {
        const auto text = cw::Owned(cw::string(characters));
        for (const unsigned long type : {10UL, 11UL}) {  // key down, key up
            const auto event = cocoa::msg(
                cocoa::classNamed("NSEvent"),
                "keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:",
                type,
                CGPoint{0, 0},
                modifiers,
                0.0,
                windowNumber,
                static_cast<id>(nullptr),
                text.value,
                text.value,
                static_cast<BOOL>(false),
                code);
            cocoa::msg<void>(cocoa::msg(nativeWindow, "firstResponder"), type == 10UL ? "keyDown:" : "keyUp:", event);
        }
        window->pumpFor(100ms);
    };

    inputregression::Desktop desktop;
    desktop.evaluate = [&](const std::string& expression) {
        return view.evaluate(expression);
    };
    desktop.pump = [&](std::chrono::milliseconds time) {
        window->pumpFor(time);
    };
    desktop.click = [&](double x, double y) {
        const auto at     = point(x, y);
        const auto target = cocoa::msg(content, "hitTest:", at);
        mouse(1UL, at, target);
        mouse(2UL, at, target);
    };
    desktop.drag = [&](double x, double y, double toX, double toY) {
        const auto target = cocoa::msg(content, "hitTest:", point(x, y));
        mouse(1UL, point(x, y), target);
        for (int step = 1; step <= 4; ++step)
            mouse(6UL, point(x + (toX - x) * step / 4, y + (toY - y) * step / 4), target);
        mouse(2UL, point(toX, toY), target);
    };
    desktop.wheelDown = [&](double x, double y) {
        // A CGEvent's global coordinates have their origin at the top left: AppKit reads this one back at the window's point.
        const auto at     = point(x, y);
        const auto height = CGDisplayBounds(CGMainDisplayID()).size.height;
        for (int notch = 0; notch < 3; ++notch) {
            const auto scroll = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 1, -40);
            CGEventSetLocation(scroll, CGPoint{at.x, height - at.y});
            const auto event = cocoa::msg(cocoa::classNamed("NSEvent"), "eventWithCGEvent:", scroll);
            cocoa::msg<void>(cocoa::msg(content, "hitTest:", at), "scrollWheel:", event);
            CFRelease(scroll);
            window->pumpFor(60ms);
        }
    };
    desktop.type = [&](char letter) {
        const char text[2]{letter, 0};
        key(text, 0, 0UL);
    };
    desktop.tab = [&] {
        key("\t", 48, 0UL);
    };
    desktop.arrowRight = [&] {
        key("\uF703", 124, 1UL << 23 | 1UL << 21);  // function and numeric pad, as the arrow keys say
    };
    desktop.shortcut = [&] {
        key("k", 40, 1UL << 20);  // Command
    };
    int failures = 0;
    if (!regions)
        failures = inputregression::run(desktop, overlay ? "page routing over the scene" : "panel beside the scene");
    else {
        require(window->offer().provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::regions}),
                "the qualified overlay does not offer regions");
        auto             queue = std::make_shared<gfx::SceneInputQueue>();
        gfx::InputRouter router{queue};
        const auto       bounds = cocoa::rectOf(content, "bounds").size;
        router.surface(1,
                       {
                           .bounds = {.x = 0, .y = 0, .width = bounds.width, .height = bounds.height}
        });
        router.view(1);
        std::istringstream values{view.evaluate("String(" + inputregression::sceneHole + ")").value_or("")};
        double             width = 0, height = 0, x = 0, y = 0, w = 0, h = 0;
        values >> width >> height >> x >> y >> w >> h;
        require(width > 0 && w > 0, "the page did not say where its scene is");
        gfx::RegionSet published{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = width, .viewportHeight = height};
        published.epoch   = router.epoch();
        published.regions = {
            {.x = 0, .y = 0, .width = width, .height = height,  .kind = gfx::RegionKind::page},
            {.x = x, .y = y,     .width = w,      .height = h, .kind = gfx::RegionKind::scene}
        };
        require(router.publish(published) == gfx::RegionsVerdict::accepted, "the regions of the page were refused");
        window->routeInputs({.router = &router, .synchronize = {}});
        desktop.press = [&](double px, double py) {
            mouse(1UL, point(px, py), cocoa::msg(content, "hitTest:", point(px, py)));
        };
        // The window stops being the key window, as AppKit tells its delegate.
        desktop.interrupt = [&] {
            cocoa::msg<void>(cocoa::msg(nativeWindow, "delegate"), "windowDidResignKey:", static_cast<id>(nullptr));
        };
        failures = inputregression::runRegions(
            desktop,
            [&] {
                return queue->drain();
            },
            "regions over the scene");
        // The keys an event says are held come with the contact (#1169).
        static_cast<void>(queue->drain());
        const auto at     = point(100, 270);
        const auto target = cocoa::msg(content, "hitTest:", at);
        mouse(1UL, at, target, 1UL << 17 | 1UL << 20);  // Shift and Command
        mouse(2UL, at, target);
        const auto keyed = queue->drain();
        require(std::ranges::any_of(keyed,
                                    [](const gfx::SceneInput& input) {
                                        const auto* pointer = std::get_if<gfx::ScenePointer>(&input);
                                        return pointer && pointer->event.phase == gfx::PointerPhase::began
                                               && pointer->event.modifiers == (gfx::modifier::shift | gfx::modifier::meta);
                                    }),
                "a press with Shift and Command did not say so to the scene");
        // Closing during a gesture ends it for the scene: nothing stays held by a window that is gone.
        static_cast<void>(queue->drain());
        desktop.press(100, 270);
        window->close();
        window->pumpFor(500ms);
        const auto ended = queue->drain();
        require(std::ranges::any_of(ended,
                                    [](const gfx::SceneInput& input) {
                                        const auto* pointer = std::get_if<gfx::ScenePointer>(&input);
                                        return pointer && pointer->event.phase == gfx::PointerPhase::cancelled;
                                    }),
                "closing the window during a gesture left it unfinished");
        window->routeInputs({});
    }
    require(failures == 0, std::to_string(failures) + " input regression scenarios failed");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    try {
        if (mode != "absent" && !cocoa::detail::metalAvailable())
            throw Skip{"this machine has no Metal device"};
        if (mode == "conformance")
            return conformance();
        if (mode == "conformance-overlay")
            return conformance(true);
        if (mode == "overlay-refused")
            return overlayRefused();
        if (mode == "overlay-control")
            return overlayControl();
        if (mode == "overlay-declined")
            return overlayDeclined();
        if (mode == "overlay-static-hud")
            return overlayHud(false);
        if (mode == "overlay-animated-hud")
            return overlayHud(true);
        if (mode == "present")
            return present();
        if (mode == "present-cpu")
            return present(nativerender::MetalEngine::Shading::cpu);
        if (mode == "present-covered")
            return present(nativerender::MetalEngine::Shading::gpu, During::covered);
        if (mode == "present-covered-late")
            return present(nativerender::MetalEngine::Shading::gpu, During::coveredLate);
        if (mode == "present-refused")
            return presentRefused();
        if (mode == "gpu-frame")
            return gpuFrame();
        if (mode == "window-controls")
            return windowControls();
        if (mode == "resize")
            return resize();
        if (mode == "zero-size")
            return zeroSize();
        if (mode == "close-in-flight")
            return closeInFlight();
        if (mode == "replaced-session")
            return replacedSession();
        if (mode == "target-lost")
            return targetLost();
        if (mode == "page")
            return page();
        if (mode == "scale")
            return scale();
        if (mode == "input-regression")
            return inputRegression(false);
        if (mode == "input-regression-overlay")
            return inputRegression(true);
        if (mode == "input-latency")                                     // a measure run by hand: docs/INPUT_ROUTING_MEASURE.md
            return inputlatency::run(100, transparentByKvc);
        if (mode == "input-by-hand" || mode == "input-by-hand-regions")  // docs/INPUT_DEVICE_QUALIFICATION.md
            return inputRegression(true, mode == "input-by-hand-regions", true);
        if (mode == "input-regression-regions")
            return inputRegression(true, true);
        if (mode == "command")
            return command();
        if (mode == "command-covered")
            return command(true);
        if (mode == "absent")
            return absent();
        std::cerr << "usage: wkwebview_surface "
                     "conformance|conformance-overlay|overlay-refused|overlay-control|overlay-declined|overlay-static-hud|overlay-animated-hud|window-controls|"
                     "present|present-cpu|present-covered|present-covered-late|present-refused|resize|"
                     "zero-size|close-in-flight|target-lost|replaced-session|page|scale|command|command-covered|input-regression|input-regression-overlay|"
                     "input-regression-regions|"
                     "absent\n";
        return 2;
    } catch (const Skip& skip) {
        std::cout << "Skipped: " << skip.why << '\n';
        return 77;
    } catch (const Failure& failure) {
        std::cerr << failure.why << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
