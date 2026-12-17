// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: The capabilities a native rendering surface offers, asks for and obtains, with explicit fallbacks only (ADR-031).
// Thread: worker-safe | Alloc: unrestricted
// LLM: optional component, no graphics SDK; negotiate() never picks a configuration the application did not list

// Capabilities of a native rendering surface (ADR-031, section 4).
//
// A container offers, an application asks, and negotiate() selects before anything is allocated:
// @code
// using namespace webfront::graphics;
// const Request request{.preferred = {Composition::overlay, Presentation::nativeTarget, InputRouting::regions},
//                       .fallbacks = {{Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}}};
// auto selection = negotiate(container.offer(), request);
// if (!selection)
//     log(selection.error().message());  // why each configuration was refused
// @endcode
// Only the preferred configuration and the fallbacks the application listed can be selected, in that order: a CPU copy,
// a video or an external browser is never chosen for it.

#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webfront::graphics {

/// @brief How the web interface and the scene share the screen.
enum class Composition : std::uint8_t {
    adjacentViewport,  ///< The scene has its own rectangle beside the page.
    overlay,           ///< The page is drawn over the scene.
    uiTexture,         ///< The interface is rendered to a texture that the engine composites into its scene.
    uiTextureUpload,   ///< The same, the interface painted in CPU memory and uploaded: only when the application asks for it.
};

/// @brief Who puts the engine's images on screen.
enum class Presentation : std::uint8_t {
    nativeTarget,  ///< The engine presents into a native surface of the host (a swapchain of its own).
    imageImport,   ///< The host's compositor imports the engine's images, without a CPU copy.
    cpuImageCopy,  ///< The host copies the engine's images through CPU memory. Only when the application asks for it.
};

/// @brief Who decides where an input goes.
enum class InputRouting : std::uint8_t {
    toolkit,  ///< The toolkit delivers each input to the view or widget under it.
    page,     ///< The page receives the inputs over its view and relays the scene's actions.
    regions,  ///< The host routes natively, from the interactive regions the page publishes.
};

/// @brief What an adapter does with one type of pointer under one input routing (ADR-031, section 10.6).
enum class InputSupport : std::uint8_t {
    unverified,   ///< Nothing is claimed: the default.
    routed,       ///< Verified with real or injected events, as the adapter's guide says.
    pageOnly,     ///< Given to the page only.
    unsupported,  ///< Not delivered.
};

/// @brief The limits of an adapter by type of input. It takes no part in the negotiation: it informs the application.
struct InputLimits {
    InputSupport mouse{InputSupport::unverified};
    InputSupport touch{InputSupport::unverified};
    InputSupport pen{InputSupport::unverified};

    friend constexpr bool operator==(const InputLimits&, const InputLimits&) = default;
};

[[nodiscard]] constexpr std::string_view toString(Composition value) noexcept {
    switch (value) {
        case Composition::adjacentViewport:
            return "adjacent viewport";
        case Composition::overlay:
            return "overlay";
        case Composition::uiTexture:
            return "interface texture";
        case Composition::uiTextureUpload:
            return "uploaded interface texture";
    }
    return "unknown composition";
}
[[nodiscard]] constexpr std::string_view toString(Presentation value) noexcept {
    switch (value) {
        case Presentation::nativeTarget:
            return "native target";
        case Presentation::imageImport:
            return "image import";
        case Presentation::cpuImageCopy:
            return "CPU image copy";
    }
    return "unknown presentation";
}
[[nodiscard]] constexpr std::string_view toString(InputRouting value) noexcept {
    switch (value) {
        case InputRouting::toolkit:
            return "toolkit input";
        case InputRouting::page:
            return "page input";
        case InputRouting::regions:
            return "region input";
    }
    return "unknown input routing";
}

/// @brief A complete choice: composition, presentation and input routing.
struct Configuration {
    Composition  composition{Composition::adjacentViewport};
    Presentation presentation{Presentation::nativeTarget};
    InputRouting input{InputRouting::toolkit};

    friend constexpr bool operator==(const Configuration&, const Configuration&) = default;
};

[[nodiscard]] inline std::string toString(const Configuration& value) {
    std::string text{toString(value.composition)};
    text += ", ";
    text += toString(value.presentation);
    text += ", ";
    text += toString(value.input);
    return text;
}

/// @brief Why no host can ever provide this configuration, or nothing when the combination makes sense.
[[nodiscard]] constexpr std::optional<std::string_view> incompatibility(const Configuration& value) noexcept {
    // Which input a host can route is its own business, said by its offer: a page can capture a pointer beside it, and an
    // offscreen view can be fed by a toolkit. Only two compositors on the same interface make no sense anywhere.
    if ((value.composition == Composition::uiTexture || value.composition == Composition::uiTextureUpload) && value.presentation != Presentation::nativeTarget)
        return "the engine composites the interface texture itself, so it presents a native target";
    return std::nullopt;
}

/// @brief What a container can provide to one session: complete configurations, not separate choices, because a host
/// that can do each value of a list may not do every combination of them. A default-constructed offer provides nothing.
struct Offer {
    std::vector<Configuration> configurations{};
    /// Set when there is no graphics support at all, and why.
    std::string unavailable{};

    [[nodiscard]] static Offer none(std::string why) {
        Offer offer;
        offer.unavailable = std::move(why);
        return offer;
    }
    /// Every possible combination of these choices, for a host whose values are independent.
    [[nodiscard]] static Offer
    combining(std::initializer_list<Composition> compositions, std::initializer_list<Presentation> presentations, std::initializer_list<InputRouting> inputs) {
        Offer offer;
        for (const auto composition : compositions)
            for (const auto presentation : presentations)
                for (const auto input : inputs)
                    if (const Configuration configuration{composition, presentation, input}; !incompatibility(configuration))
                        offer.configurations.push_back(configuration);
        return offer;
    }
    [[nodiscard]] bool provides(const Configuration& configuration) const noexcept {
        return std::ranges::find(configurations, configuration) != configurations.end();
    }
    [[nodiscard]] bool supportsGraphics() const noexcept {
        return unavailable.empty() && !configurations.empty();
    }
};

/// @brief What the application wants: one configuration, and the others it accepts instead, in order of preference.
struct Request {
    Configuration              preferred{};
    std::vector<Configuration> fallbacks{};
};

/// @brief A configuration that was not provided, and every reason why.
struct Rejection {
    Configuration            configuration{};
    std::vector<std::string> reasons{};
};

enum class CapabilityError : std::uint8_t {
    noGraphicsSupport,  ///< The host has no native surface at all.
    incompatible,       ///< The request lists a combination that no host can provide.
    unsupported,        ///< Nothing listed is offered.
};

/// @brief The selected configuration, known before anything is allocated.
struct Selection {
    Configuration configuration{};
    /// True when it is not the preferred one.
    bool fallback{false};
    /// The preferred and fallback configurations that were refused before this one.
    std::vector<Rejection> rejected{};
};

/// @brief Why a request cannot be provided.
struct Refusal {
    CapabilityError        error{CapabilityError::unsupported};
    std::vector<Rejection> rejected{};

    /// A diagnostic that names each listed configuration and what it lacks.
    [[nodiscard]] std::string message() const {
        std::string text = error == CapabilityError::noGraphicsSupport ? "no native rendering surface"
                           : error == CapabilityError::incompatible    ? "incompatible configuration requested"
                                                                       : "no requested configuration is offered";
        for (std::size_t index = 0; index < rejected.size(); ++index) {
            text += index == 0 ? ": " : "; ";
            text += toString(rejected[index].configuration);
            text += " (";
            for (std::size_t reason = 0; reason < rejected[index].reasons.size(); ++reason) {
                if (reason != 0)
                    text += ", ";
                text += rejected[index].reasons[reason];
            }
            text += ')';
        }
        return text;
    }
};

namespace detail {

[[nodiscard]] inline std::vector<std::string> missingFrom(const Offer& offer, const Configuration& configuration) {
    if (offer.provides(configuration))
        return {};
    std::vector<std::string> reasons;
    const auto               has = [&](auto member) {
        return std::ranges::any_of(offer.configurations, [&](const Configuration& offered) {
            return offered.*member == configuration.*member;
        });
    };
    const auto lacks = [&](std::string_view what) {
        reasons.push_back("the host offers no " + std::string(what));
    };
    if (!has(&Configuration::composition))
        lacks(toString(configuration.composition));
    if (!has(&Configuration::presentation))
        lacks(toString(configuration.presentation));
    if (!has(&Configuration::input))
        lacks(toString(configuration.input));
    if (reasons.empty())
        reasons.emplace_back("the host does not offer this combination");
    return reasons;
}

}  // namespace detail

/// Selects the first listed configuration that the offer provides. A request with an impossible combination is refused
/// whole, wherever it is listed: it is a mistake of the application, not a limit of the host.
[[nodiscard]] inline std::expected<Selection, Refusal> negotiate(const Offer& offer, const Request& request) {
    std::vector<Configuration> listed{request.preferred};
    listed.insert(listed.end(), request.fallbacks.begin(), request.fallbacks.end());

    Refusal impossible{.error = CapabilityError::incompatible, .rejected = {}};
    for (const auto& configuration : listed)
        if (const auto why = incompatibility(configuration))
            impossible.rejected.push_back({configuration, {std::string(*why)}});
    if (!impossible.rejected.empty())
        return std::unexpected(std::move(impossible));

    if (!offer.supportsGraphics()) {
        Refusal refusal{.error = CapabilityError::noGraphicsSupport, .rejected = {}};
        for (const auto& configuration : listed)
            refusal.rejected.push_back({configuration, {offer.unavailable.empty() ? "the host offers no native surface" : offer.unavailable}});
        return std::unexpected(std::move(refusal));
    }

    Selection selection;
    for (std::size_t index = 0; index < listed.size(); ++index) {
        auto reasons = detail::missingFrom(offer, listed[index]);
        if (reasons.empty()) {
            selection.configuration = listed[index];
            selection.fallback      = index != 0;
            return selection;
        }
        selection.rejected.push_back({listed[index], std::move(reasons)});
    }
    return std::unexpected(Refusal{.error = CapabilityError::unsupported, .rejected = std::move(selection.rejected)});
}

/// The offer a frontend declares with `static Offer graphicsOffer()`. A frontend that declares none has no native surface.
template <typename Frontend>
[[nodiscard]] Offer offerOf() {
    if constexpr (requires {
                      { Frontend::graphicsOffer() } -> std::same_as<Offer>;
                  })
        return Frontend::graphicsOffer();
    else
        return Offer::none("this frontend offers no native rendering surface");
}

}  // namespace webfront::graphics
