// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/unit
// Role: Negotiation of the capabilities of a native rendering surface, without any graphics SDK.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 4; nothing the application did not list is ever selected

// Negotiation of the capabilities of a native rendering surface (#906, ADR-031).

#include <webfront/components/graphics/Capabilities.hpp>
#include <webfront/frontend/Frontend.hpp>
#include <webfront/testing/Bdd.hpp>

#include <string>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;

namespace {
constexpr Configuration overlayByRegions{Composition::overlay, Presentation::nativeTarget, InputRouting::regions};
constexpr Configuration viewport{Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit};

Offer desktopOffer() {
    return Offer::combining({Composition::adjacentViewport, Composition::overlay},
                            {Presentation::nativeTarget, Presentation::cpuImageCopy},
                            {InputRouting::toolkit, InputRouting::page, InputRouting::regions});
}
Offer viewportOnlyOffer() {
    return {.configurations = {viewport}};
}

struct SurfaceFrontend {
    static Offer graphicsOffer() {
        return desktopOffer();
    }
};
struct PlainFrontend { };
}  // namespace

const Scenario capabilitiesNegotiation{
    "Graphics capabilities are selected before anything is allocated",
    {"graphics"},
    [] {
        given("a host that offers overlays and viewports", [&] {
            const auto offer = desktopOffer();
            when("the preferred configuration is offered", [&] {
                const auto selection = negotiate(offer, {.preferred = overlayByRegions, .fallbacks = {viewport}});
                then("it is selected and reported as not a fallback", [&] {
                    require(selection.has_value());
                    require(selection->configuration == overlayByRegions);
                    require(!selection->fallback);
                    require(selection->rejected.empty());
                });
            });
            when("the application asks for an imported image and lists no fallback", [&] {
                const auto selection = negotiate(offer,
                                                 {
                                                     .preferred = {Composition::overlay, Presentation::imageImport, InputRouting::regions},
                                                     .fallbacks = {}
                });
                then("it is refused although a CPU copy is offered", [&] {
                    require(!selection.has_value());
                    require(selection.error().error == CapabilityError::unsupported);
                    check(selection.error().message().find("no image import") != std::string::npos);
                });
            });
            when("the application lists the CPU copy as a fallback", [&] {
                const Configuration copied{Composition::overlay, Presentation::cpuImageCopy, InputRouting::regions};
                const auto          selection = negotiate(offer,
                                                          {
                                                              .preferred = {Composition::overlay, Presentation::imageImport, InputRouting::regions},
                                                              .fallbacks = {copied}
                });
                then("the fallback is selected, and said so", [&] {
                    require(selection.has_value());
                    require(selection->configuration == copied);
                    require(selection->fallback);
                    require(selection->rejected.size() == 1);
                    check(selection->rejected.front().reasons.front().find("image import") != std::string::npos);
                });
            });
            when("the fallbacks are listed in order", [&] {
                const Configuration first{Composition::adjacentViewport, Presentation::cpuImageCopy, InputRouting::toolkit};
                const auto          selection = negotiate(offer,
                                                          {
                                                              .preferred = {Composition::uiTexture, Presentation::nativeTarget, InputRouting::regions},
                                                              .fallbacks = {first, viewport}
                });
                then("the first one offered wins", [&] {
                    require(selection.has_value());
                    require(selection->configuration == first);
                });
            });
        });
        given("combinations that make no sense", [&] {
            const std::vector<Configuration> impossible{
                {Composition::adjacentViewport, Presentation::nativeTarget,    InputRouting::page},
                {       Composition::uiTexture,  Presentation::imageImport, InputRouting::regions},
                {       Composition::uiTexture, Presentation::cpuImageCopy, InputRouting::regions},
                {       Composition::uiTexture, Presentation::nativeTarget,    InputRouting::page},
                {       Composition::uiTexture, Presentation::nativeTarget, InputRouting::toolkit},
            };
            then("a host that renders the page offscreen and injects the input may offer a texture with page input", [&] {
                const Configuration offscreen{Composition::uiTexture, Presentation::nativeTarget, InputRouting::page};
                const auto          selection = negotiate({.configurations = {offscreen}}, {.preferred = offscreen, .fallbacks = {}});
                require(selection.has_value());
                require(selection->configuration == offscreen);
            });
            then("each one has a reason", [&] {
                for (const auto& configuration : impossible)
                    check(incompatibility(configuration).has_value());
                check(!incompatibility(viewport).has_value());
                check(!incompatibility(overlayByRegions).has_value());
            });
            then("a request that lists one is refused whole, even as a fallback of an offered configuration", [&] {
                const auto selection = negotiate(desktopOffer(), {.preferred = viewport, .fallbacks = {impossible.front()}});
                require(!selection.has_value());
                require(selection.error().error == CapabilityError::incompatible);
                require(selection.error().rejected.size() == 1);
            });
        });
        given("two sessions on different hosts", [&] {
            const Request request{.preferred = overlayByRegions, .fallbacks = {viewport}};
            const auto    desktop = negotiate(desktopOffer(), request);
            const auto    phone   = negotiate(viewportOnlyOffer(), request);
            then("each obtains what its host offers", [&] {
                require(desktop.has_value());
                require(phone.has_value());
                require(desktop->configuration == overlayByRegions);
                require(phone->configuration == viewport);
                require(phone->fallback);
            });
        });
        given("a frontend without graphics support", [&] {
            const auto selection = negotiate(offerOf<webfront::frontend::DefaultBrowserFrontend>(), {.preferred = viewport, .fallbacks = {}});
            then("the refusal says why", [&] {
                require(!selection.has_value());
                require(selection.error().error == CapabilityError::noGraphicsSupport);
                check(selection.error().message().find("no native rendering surface") != std::string::npos);
            });
            then("a frontend that declares an offer gives it", [&] {
                require(offerOf<SurfaceFrontend>().supportsGraphics());
                require(!offerOf<PlainFrontend>().supportsGraphics());
            });
        });
        given("a host whose viewport is native but whose overlay only imports images", [&] {
            const Configuration importedOverlay{Composition::overlay, Presentation::imageImport, InputRouting::page};
            const Offer         offer{
                .configurations = {viewport, importedOverlay}
            };
            then("a combination it does not offer is refused, although each of its choices appears", [&] {
                const auto selection = negotiate(offer,
                                                 {
                                                     .preferred = {Composition::overlay, Presentation::nativeTarget, InputRouting::page},
                                                     .fallbacks = {}
                });
                require(!selection.has_value());
                check(selection.error().message().find("does not offer this combination") != std::string::npos);
            });
        });
        given("an offer with no configuration", [&] {
            then("it offers no graphics at all", [&] {
                require(!Offer{}.supportsGraphics());
            });
        });
    }};
