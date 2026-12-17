// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/cmake
// Role: The graphics contract used from outside the tree, with a host and a loop written by the application itself.
// Thread: ui-loop | Alloc: unrestricted
// LLM: ADR-031; public headers only, not TestHost.hpp; a failed expectation exits with a nonzero status

#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/components/graphics/Desktop.hpp>
#include <webfront/components/graphics/RegionChannel.hpp>
#include <webfront/components/graphics/Routing.hpp>
#include <webfront/components/graphics/Session.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <source_location>
#include <thread>

namespace {

using namespace webfront::graphics;
using namespace std::chrono_literals;

void expect(bool holds, std::source_location where = std::source_location::current()) {
    if (!holds) {
        std::cerr << "host.cpp:" << where.line() << ": expectation failed\n";
        std::exit(EXIT_FAILURE);
    }
}

struct Counts {
    int views{0};
    int subscriptions{0};
    int released{0};
};

struct View final : MountedView {
    Counts& counts;
    explicit View(Counts& held) : counts(held) {
        ++counts.views;
    }
    ~View() override {
        --counts.views;
    }
};

struct Watch final : Subscription {
    Counts& counts;
    explicit Watch(Counts& held) : counts(held) {
        ++counts.subscriptions;
    }
    ~Watch() override {
        --counts.subscriptions;
    }
};

/// A container as a toolkit's adapter would write it: it shows the scene beside the page and nothing else.
struct Container final : SurfaceContainer {
    Counts                         counts;
    std::weak_ptr<ContainerEvents> events;

    Offer offer() override {
        return Offer::combining({Composition::adjacentViewport}, {Presentation::nativeTarget}, {InputRouting::toolkit});
    }
    std::unique_ptr<MountedView> mountView(const ViewRequest&) override {
        return std::make_unique<View>(counts);
    }
    std::unique_ptr<Subscription> watch(std::weak_ptr<ContainerEvents> receiver) override {
        events = std::move(receiver);
        return std::make_unique<Watch>(counts);
    }
};

}  // namespace

int main() {
    // The application's own loop: the thread that attaches it is the interface thread.
    webfront::frontend::UIExecutorHost loop;
    std::atomic<bool>                  woken{false};
    loop.attach([&] {
        woken = true;
    });
    const auto turn = [&] {
        while (woken.exchange(false))
            loop.drain();
    };

    auto container = std::make_shared<Container>();

    AttachOptions overlay;
    overlay.capabilities.preferred = {Composition::overlay, Presentation::nativeTarget, InputRouting::regions};
    const auto refused             = Session::attach(loop.executor(), container, overlay);
    expect(!refused && refused.error().error == AttachError::capabilities);
    expect(!refused.error().message.empty() && container->counts.views == 0);

    auto session = Session::attach(loop.executor(), container, {});
    expect(session.has_value());
    expect(container->counts.views == 1 && container->counts.subscriptions == 1);
    const auto surface = session->surface();
    expect(surface.borrow().error() == BorrowError::noSurface);

    const auto events = container->events.lock();
    expect(events != nullptr);
    int           target = 0;
    NativeSurface offered;
    offered.handle  = &target;
    offered.release = [&] {
        ++container->counts.released;
    };
    offered.geometry.bounds = {.x = 0, .y = 0, .width = 640, .height = 360};
    const auto generation   = events->surfaceAvailable(std::move(offered));
    expect(generation.has_value());

    // The engine, on its own thread, borrows, draws and returns.
    std::thread engine([surface, &target] {
        const auto lease = surface.borrow();
        expect(lease.has_value() && lease->current() && lease->native() == &target);
    });
    engine.join();

    auto lease = surface.borrow();
    expect(lease.has_value());
    expect(events->surfaceLost(*generation, "the window was resized").has_value());
    expect(session->awaitIdle(1ms) == IdleStatus::timedOut && container->counts.released == 0);
    lease->release();
    expect(session->awaitIdle(1s) == IdleStatus::idle && container->counts.released == 1);

    // Detach asked from another thread: carried out by the loop.
    std::thread closer([&] {
        session->requestDetach();
    });
    closer.join();
    turn();
    expect(!session->attached());
    expect(surface.borrow().error() == BorrowError::detached);
    expect(container->counts.views == 0 && container->counts.subscriptions == 0 && container->counts.released == 1);
    // The desktop path of an adapter (#923): the plan of a view and a non-blocking attachment, still without any SDK.
    ViewRequest request;
    request.url = "http://127.0.0.1:9002/";
    expect(planViewLoad(request, webfront::detail::BoundContentPolicy{"http://127.0.0.1:9002/"}).has_value());
    // The session keeps the container weakly: this owner outlives it, so its release writes into live counters.
    const auto owner   = std::make_shared<Container>();
    auto       desktop = attachDesktop(loop.executor(), owner, {});
    expect(desktop.wait_for(0s) != std::future_status::ready);  // posted, not run by the caller
    turn();
    expect(desktop.wait_for(0s) == std::future_status::ready && desktop.get().has_value());
    loop.close();
    return EXIT_SUCCESS;
}
