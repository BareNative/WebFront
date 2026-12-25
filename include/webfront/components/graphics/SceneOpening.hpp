// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — components/graphics
// Role: The order in which a scene window is opened, proved and attached, with the fallbacks the application allowed (ADR-034).
// Thread: ui-loop | Alloc: unrestricted
// LLM: written once over a description of the platform, so that a fake one tests it; frontend/SceneWindow.hpp has the real descriptions

#pragma once

#include "../../frontend/UIExecutor.hpp"
#include "Capabilities.hpp"
#include "Desktop.hpp"
#include "Session.hpp"

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <exception>
#include <expected>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webfront::scene {

/// @brief How the page sits with the scene.
enum class Layout : std::uint8_t {
    panel,    ///< A column beside the scene: what every platform offers.
    overlay,  ///< Over the scene, with a transparent page, once this machine proved that it composites it.
};

/// @brief A step of the opening of a window.
enum class Step : std::uint8_t {
    window,        ///< The window was made, shown and drawn.
    presentation,  ///< The way the images of the engine reach it.
    overlay,       ///< The proof that the page is drawn over the scene.
    attachment,    ///< The session, its view and its surface.
};

[[nodiscard]] constexpr std::string_view toString(Step step) noexcept {
    switch (step) {
        case Step::window:
            return "window";
        case Step::presentation:
            return "presentation";
        case Step::overlay:
            return "overlay";
        case Step::attachment:
            return "attachment";
    }
    return "unknown";
}

/// @brief What the platform refused, and why: the failure of an opening, or what a fallback replaced.
struct Refused {
    Step        step{Step::window};
    std::string reason{};
};

/// @brief What the application asks of the opening.
struct OpeningPlan {
    Layout layout{Layout::panel};
    /// Who takes the inputs of an overlay: `InputRouting::page` or `InputRouting::regions`. The toolkit does beside a panel.
    graphics::InputRouting overlayInput{graphics::InputRouting::page};
    bool                   panelFallback{false};    ///< The panel where the overlay is refused.
    bool                   cpuCopyFallback{false};  ///< A copy of each image by the CPU where nothing better is proved.
    /// Bounds each wait of the opening, not their sum.
    std::chrono::milliseconds within{std::chrono::seconds(10)};
};

/// @brief An opened window: its session, its layout and what was refused on the way.
struct Opened {
    graphics::Session    session{};
    Layout               layout{Layout::panel};
    std::vector<Refused> refused{};
};

/// @brief What `openScene()` needs of a platform: facts and effects, never a decision. Interface thread.
template <typename Platform>
concept ScenePlatform = requires(Platform& platform, Layout layout, std::chrono::milliseconds duration) {
    /// Makes and shows a window of this layout which announces no surface yet. The reason when it cannot.
    { platform.make(layout) } -> std::same_as<std::expected<void, std::string>>;
    /// Whether the toolkit has drawn the window, so that what follows can be measured.
    { platform.drawn() } -> std::same_as<bool>;
    /// The presentation without a copy by the CPU that this window was seen to accept. The reason when there is none.
    { platform.presentation() } -> std::same_as<std::expected<graphics::Presentation, std::string>>;
    { platform.qualifyOverlay() } -> std::same_as<std::expected<void, std::string>>;
    /// Lets the window announce its surface to a session.
    { platform.releaseSurface() } -> std::same_as<void>;
    { platform.container() } -> std::convertible_to<std::shared_ptr<graphics::SurfaceContainer>>;
    { platform.executor() } -> std::same_as<frontend::UIExecutor>;
    { platform.pumpFor(duration) } -> std::same_as<void>;
    { platform.closed() } -> std::same_as<bool>;
    /// Closes and lets go of the window, if there is one.
    { platform.discard() } -> std::same_as<void>;
};

/// @brief Opens a window and attaches a session to it: make and show, choose the presentation, prove the overlay, fall back where
/// `plan` allows it, attach. Every wait is bounded and turns the loop of the window. A failure says its step and its reason, and
/// leaves no window behind. `attach.capabilities` is replaced by what was proved.
template <ScenePlatform Platform>
[[nodiscard]] std::expected<Opened, Refused> openScene(Platform& platform, const OpeningPlan& plan, graphics::AttachOptions attach) {
    struct Undo {
        Platform* target;
        ~Undo() {
            if (target)
                target->discard();
        }
    } undo{&platform};
    std::vector<Refused> refused;
    Step                 step = Step::window;
    const auto           fail = [&](std::string reason) {
        // Someone who closed the window during a proof made it fail: that is the reason, and no fallback opens another one.
        if (platform.closed())
            reason = "the window was closed while it opened";
        return std::unexpected(Refused{step, std::move(reason)});
    };
    const auto note = [&](std::string reason) {
        if (std::ranges::none_of(refused, [&](const Refused& known) {
                return known.step == step;
            }))
            refused.push_back({step, std::move(reason)});
    };
    const auto wait = [&](auto&& done) {
        for (const auto limit = std::chrono::steady_clock::now() + plan.within; !done();) {
            if (platform.closed() || std::chrono::steady_clock::now() >= limit)
                return false;
            platform.pumpFor(std::chrono::milliseconds(5));
        }
        return true;
    };

    if (plan.layout == Layout::overlay && plan.overlayInput == graphics::InputRouting::toolkit)
        return std::unexpected(Refused{Step::overlay, "over the scene the page or its regions take the inputs, not the toolkit"});
    auto                   layout = plan.layout;
    graphics::Presentation presentation{};
    for (;;) {
        step = Step::window;
        if (auto made = platform.make(layout); !made)
            return std::unexpected(Refused{step, std::move(made.error())});
        if (!wait([&] {
                return platform.drawn();
            }))
            return fail("the window was not drawn in time");

        step = Step::presentation;
        if (auto chosen = platform.presentation())
            presentation = *chosen;
        else if (plan.cpuCopyFallback && !platform.closed()) {
            note(std::move(chosen.error()));
            presentation = graphics::Presentation::cpuImageCopy;
        } else
            return fail(std::move(chosen.error()));

        if (layout == Layout::panel)
            break;
        step       = Step::overlay;
        auto proof = platform.qualifyOverlay();
        if (proof)
            break;
        if (!plan.panelFallback || platform.closed())
            return fail(std::move(proof.error()));
        note(std::move(proof.error()));
        platform.discard();  // the layout is fixed when a window is made
        layout = Layout::panel;
    }

    step = Step::attachment;
    platform.releaseSurface();
    const bool panel    = layout == Layout::panel;
    attach.capabilities = {
        .preferred = {panel ? graphics::Composition::adjacentViewport : graphics::Composition::overlay,
                      presentation, panel ? graphics::InputRouting::toolkit : plan.overlayInput},
        .fallbacks = {}
    };
    auto attaching = graphics::attachDesktop(platform.executor(), platform.container(), std::move(attach));
    if (!wait([&] {
            return attaching.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }))
        return fail("the session was not attached in time");
    auto attached = attaching.get();
    if (!attached)
        return fail(std::move(attached.error().message));
    undo.target = nullptr;
    return Opened{std::move(*attached), layout, std::move(refused)};
}

}  // namespace webfront::scene
