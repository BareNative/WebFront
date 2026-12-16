// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The commands and the page of the native rendering example: what the view may ask of the scene, and the telemetry it receives.
// Thread: bridge-io | Alloc: unrestricted
// LLM: example UI; every command proves the view with ui.viewGrant() and runs through Session::defer; no pixel crosses the bridge

#pragma once

// The page is a web interface beside or above a scene that the engine draws itself. It asks, with Promises it handles:
//
//   scene.attach()                         -> void; the caller receives the telemetry
//   scene.camera(azimuth, elevation, distance), scene.load(n), scene.mode(m), scene.pause(paused)
//   nativeScene.onTelemetry(submitted, completed, dropped, generation, inFlight, lastFrameMs)   in the page, from the engine
//
// A command is checked at once (a refused value rejects the Promise), then carried out on the interface thread on behalf of
// the view that sent it, and dropped if that view was replaced meanwhile. The telemetry goes to the view that attached, at
// most ten times a second, without waiting for it.

#include "SceneControls.hpp"
#include <webfront/components/graphics/Session.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nativerender {

/// @brief What a view's commands become: checked, then run on the interface thread for the view that sent them.
class SceneCommands {
public:
    /// `layout` runs on the interface thread when the mode changes: the host moves its web view. `session` and `controls`
    /// must outlive the commands.
    SceneCommands(webfront::graphics::Session& viewSession, Controls& sharedControls, std::function<void(Mode)> onLayout, std::vector<Mode> offered = {})
        : SceneCommands(
              [&viewSession] {
                  // Not owned: `viewSession` outlives the commands.
                  return std::shared_ptr<webfront::graphics::Session>{std::shared_ptr<void>{}, &viewSession};
              },
              sharedControls,
              std::move(onLayout),
              std::move(offered)) { }
    /// For an application whose commands are registered before its session exists (the server starts before the window mounts its
    /// view): `source` gives the session, or null while there is none, and a command then fails like one of a replaced view. A command keeps the
    /// session it was given until it returns: an application that lets go of its own reference while a callback runs destroys nothing under it.
    SceneCommands(std::function<std::shared_ptr<webfront::graphics::Session>()> source,
                  Controls&                                                     sharedControls,
                  std::function<void(Mode)>                                     onLayout,
                  std::vector<Mode>                                             offered = {})
        : session(std::move(source)), controls(sharedControls), layout(std::move(onLayout)), modes(std::move(offered)) { }

    /// The refusal, if any, is the text of the rejection the page receives.
    [[nodiscard]] std::expected<void, std::string> submit(const webfront::ViewGrant& grant, const Command& command) const {
        if (auto valid = controls.check(command); !valid)
            return std::unexpected(valid.error());
        // A host that lays the page out in one way only refuses the other modes instead of acknowledging them.
        if (const auto* mode = std::get_if<SetMode>(&command); mode && !modes.empty() && std::ranges::find(modes, mode->mode) == modes.end())
            return std::unexpected("this window does not offer the mode " + std::string(toString(mode->mode)));
        const auto current = session();
        if (!current)
            return std::unexpected("the scene has no session yet");
        const auto allowed = current->defer(grant, [shared = &controls, onLayout = layout, command] {
            if (shared->post(command))
                if (const auto* mode = std::get_if<SetMode>(&command); mode && onLayout)
                    onLayout(mode->mode);
        });
        if (!allowed)
            return std::unexpected(std::string(toString(allowed.error())));
        return {};
    }
    /// Whether the holder of `grant` is the view of the session.
    [[nodiscard]] std::expected<void, std::string> check(const webfront::ViewGrant& grant) const {
        const auto current = session();
        if (!current)
            return std::unexpected("the scene has no session yet");
        if (const auto allowed = current->access(grant); !allowed)
            return std::unexpected(std::string(toString(allowed.error())));
        return {};
    }

private:
    std::function<std::shared_ptr<webfront::graphics::Session>()> session;
    Controls&                                                     controls;
    std::function<void(Mode)>                                     layout;
    std::vector<Mode>                                             modes;  ///< The modes the host lays out; empty: all of them.
};

/// The page: controls and a read-out, with every call's rejection shown, never left unhandled.
inline const std::string scenePage = R"js(
(() => {
    const root = document.body.appendChild(Object.assign(document.createElement("div"), {id: "native-scene"}));
    root.innerHTML = `<style>
        #native-scene { position: fixed; inset: 0; margin: 0; padding: 14px; box-sizing: border-box; color: #f2f4f8;
                        font: 14px/1.4 sans-serif; text-align: left; pointer-events: none; }
        #native-scene .box { display: inline-block; pointer-events: auto; background: rgba(14, 16, 22, .72);
                             border: 1px solid rgba(255, 255, 255, .16); border-radius: 12px; padding: 10px 14px; }
        #native-scene label { display: block; margin: 4px 0; }
        #native-scene output { font: 12px monospace; white-space: pre; display: block; margin-top: 6px; }
        #native-scene .error { color: #ffb4a8; }
    </style>
    <div class="box">
        <label>Azimuth <input type="range" name="azimuth" min="-3.14" max="3.14" step="0.01" value="0.6"></label>
        <label>Elevation <input type="range" name="elevation" min="0.05" max="1.4" step="0.01" value="0.35"></label>
        <label>Distance <input type="range" name="distance" min="2" max="20" step="0.1" value="6"></label>
        <label>Load <input type="range" name="load" min="1" max="64" step="1" value="1"></label>
        <label>Mode <select name="mode"><option>engine-only</option><option selected>panel</option><option>static-hud</option><option>animated-hud</option></select></label>
        <label><input type="checkbox" name="paused"> Pause</label>
        <output name="telemetry">waiting for the engine</output>
        <output name="error" class="error"></output>
    </div>`;
    const field = (name) => root.querySelector(`[name=${name}]`);
    const fail = (error) => { field("error").textContent = String(error && error.message || error); };
    const call = (name, ...args) => webFront.cppFunction(name)(...args).then(() => { field("error").textContent = ""; }, fail);
    const camera = () => call("scene.camera", ...["azimuth", "elevation", "distance"].map((name) => Number(field(name).value)));
    for (const name of ["azimuth", "elevation", "distance"]) field(name).oninput = camera;
    field("load").oninput = () => call("scene.load", Number(field("load").value));
    field("mode").onchange = () => call("scene.mode", field("mode").selectedIndex);
    field("paused").onchange = () => call("scene.pause", field("paused").checked);
    globalThis.nativeScene = {
        onTelemetry: (submitted, completed, dropped, generation, inFlight, lastFrameMs) => {
            field("telemetry").textContent =
                `frames ${completed}/${submitted}  in flight ${inFlight}\ndropped ${dropped}  surface #${generation}\nlast ${lastFrameMs.toFixed(2)} ms`;
        },
    };
    webFront.ready.then(() => call("scene.attach"), fail);
})();
)js";

/// @brief Sends the telemetry of the engine to the view that attached; nothing waits for the page to answer.
template <typename App>
class TelemetryHub {
public:
    using UI = typename App::UI;

    /// `valid` says whether the page still is the view of the session: it is asked at every publication, and a page that is not
    /// any more stops receiving (the link of a replaced or revoked view may stay open).
    void attach(UI ui, std::function<bool()> valid) {
        const std::scoped_lock lock{mutex};
        receiver   = std::move(ui);
        stillValid = std::move(valid);
        ++attachments;
    }
    /// The function to give to the presenter: its calls are fire-and-forget and ignore a page that is gone.
    [[nodiscard]] std::function<void(const Telemetry&)> publisher() {
        return [this](const Telemetry& value) {
            std::optional<UI>     target;
            std::function<bool()> valid;
            std::uint64_t         revision = 0;
            {
                const std::scoped_lock lock{mutex};
                target   = receiver;
                valid    = stillValid;
                revision = attachments;
            }
            if (!target)
                return;
            if (valid && !valid()) {
                const std::scoped_lock lock{mutex};
                if (attachments == revision) {  // a view attached meanwhile is not the one that was checked
                    receiver.reset();
                    stillValid = nullptr;
                }
                return;
            }
            try {
                target->jsFunction(
                    "nativeScene.onTelemetry")(value.submitted, value.completed, value.droppedOnLoss, value.generation, value.inFlight, value.lastFrameMs);
            } catch (...) {
                // A page that closed meanwhile has nothing to receive; the engine goes on.
            }
        };
    }

private:
    std::mutex            mutex;
    std::optional<UI>     receiver;
    std::function<bool()> stillValid;
    std::uint64_t         attachments{0};
};

/// A whole number of the page, checked before it becomes an integer: the bridge would truncate a typed parameter (64.9 would be 64).
/// Throws `std::invalid_argument`, which rejects the page's Promise.
inline std::uint32_t wholeNumber(double value, double most, const char* what) {
    if (!std::isfinite(value) || value != std::floor(value) || value < 0 || value > most)
        throw std::invalid_argument(std::string(what) + " must be a whole number in range");
    return static_cast<std::uint32_t>(value);
}

/// Registers the commands. `commands` and `hub` must outlive `app`.
template <typename App>
void install(App& app, SceneCommands& commands, TelemetryHub<App>& hub) {
    using UI         = typename App::UI;
    const auto carry = [&commands](const UI& ui, const Command& command) {
        if (const auto done = commands.submit(ui.viewGrant(), command); !done)
            throw std::invalid_argument(done.error());
    };
    app.cppFunction("scene.attach", [&commands, &hub](UI ui) {
        if (const auto allowed = commands.check(ui.viewGrant()); !allowed)
            throw std::runtime_error(allowed.error());
        hub.attach(ui, [&commands, grant = ui.viewGrant()] {
            return commands.check(grant).has_value();
        });
    });
    app.cppFunction("scene.camera", [carry](UI ui, double azimuth, double elevation, double distance) {
        carry(ui,
              SetCamera{
                  {azimuth, elevation, distance}
        });
    });
    app.cppFunction("scene.load", [carry](UI ui, double load) {
        carry(ui, SetLoad{wholeNumber(load, 4294967295.0, "load")});
    });
    app.cppFunction("scene.mode", [carry](UI ui, double mode) {
        carry(ui, SetMode{static_cast<Mode>(wholeNumber(mode, static_cast<double>(lastMode), "mode"))});
    });
    app.cppFunction("scene.pause", [carry](UI ui, bool paused) {
        carry(ui, SetPaused{paused});
    });
}

}  // namespace nativerender
