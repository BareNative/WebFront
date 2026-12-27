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
        #native-scene .gestures { position: absolute; inset: 0; pointer-events: auto; touch-action: none; }
        #native-scene .box { position: relative; }
    </style>
    <div class="gestures" id="native-gestures" tabindex="0" role="application" aria-label="3D scene: drag or arrow keys to orbit, wheel, pinch or + and - to zoom"></div>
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
    // The camera as the page asks for it. The sliders only show it: their steps would swallow the small moves of a gesture.
    const names = ["azimuth", "elevation", "distance"], view = {};
    for (const name of names) view[name] = Number(field(name).value);
    let pending = 0, sent = {...view};
    const camera = () => {
        cancelAnimationFrame(pending);  // a slider sends at once what a gesture had queued
        pending = 0;
        sent = {...view};
        call("scene.camera", ...names.map((name) => view[name]));
    };
    for (const name of names) field(name).oninput = () => { view[name] = Number(field(name).value); camera(); };

    // Gestures over the scene: the page receives them and relays the camera, at most once a frame.
    const surface = root.querySelector(".gestures"), contacts = new Map();
    const clamp = (value, low, high) => Math.min(high, Math.max(low, value));
    const moveCamera = (turn, tilt, zoom) => {
        view.azimuth = Math.atan2(Math.sin(view.azimuth + turn), Math.cos(view.azimuth + turn));
        view.elevation = clamp(view.elevation + tilt, 0.05, 1.4);
        view.distance = clamp(view.distance * zoom, 2, 20);
        for (const name of names) field(name).value = view[name];
        pending ||= requestAnimationFrame(camera);
    };
    const spread = () => {
        const [a, b] = [...contacts.values()];
        return Math.hypot(a.x - b.x, a.y - b.y);
    };
    surface.onpointerdown = (event) => {
        // One contact orbits, two pinch: a third one, or another button of the mouse, does nothing.
        if (event.button !== 0 || contacts.size === 2) return;
        surface.setPointerCapture(event.pointerId);
        contacts.set(event.pointerId, {x: event.clientX, y: event.clientY});
        surface.focus({preventScroll: true});
        event.preventDefault();
    };
    surface.onpointermove = (event) => {
        const contact = contacts.get(event.pointerId);
        if (!contact) return;
        const dx = event.clientX - contact.x, dy = event.clientY - contact.y;
        const before = contacts.size === 2 ? spread() : 0;
        Object.assign(contact, {x: event.clientX, y: event.clientY});
        if (contacts.size === 1) moveCamera(-dx * 0.01, dy * 0.005, 1);
        else if (before > 0 && spread() > 0) moveCamera(0, 0, before / spread());
    };
    const release = (event) => contacts.delete(event.pointerId);
    surface.onpointerup = surface.onpointercancel = surface.onlostpointercapture = release;
    surface.addEventListener("wheel", (event) => {
        event.preventDefault();
        moveCamera(0, 0, Math.exp(event.deltaY * (event.deltaMode ? 16 : 1) * 0.001));
    }, {passive: false});
    surface.onkeydown = (event) => {
        const moves = {ArrowLeft: [0.1, 0, 1], ArrowRight: [-0.1, 0, 1], ArrowUp: [0, 0.05, 1], ArrowDown: [0, -0.05, 1],
            "+": [0, 0, 0.9], "-": [0, 0, 1 / 0.9]};
        if (!moves[event.key] || event.ctrlKey || event.metaKey || event.altKey) return;
        event.preventDefault();
        moveCamera(...moves[event.key]);
    };
    // An interruption leaves no gesture behind: what was not sent yet is not sent.
    const interrupt = () => {
        for (const id of contacts.keys()) if (surface.hasPointerCapture(id)) surface.releasePointerCapture(id);
        contacts.clear();
        if (!pending) return;
        // What is not sent is forgotten, or the next gesture would replay it.
        cancelAnimationFrame(pending);
        pending = 0;
        Object.assign(view, sent);
        for (const name of names) field(name).value = view[name];
    };
    addEventListener("blur", interrupt);
    document.addEventListener("visibilitychange", () => { if (document.hidden) interrupt(); });
    webFront.onDisconnect?.(interrupt);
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

/// Added to the page of the commands when it is drawn over the scene: nothing opaque but the controls themselves.
inline const std::string hudPage = R"js(
(() => {
    for (const element of [document.documentElement, document.body]) element.style.background = "transparent";
    document.documentElement.style.colorScheme = "normal";
    for (const child of document.body.children)
        if (child.id !== "native-scene" && child.tagName !== "SCRIPT") child.style.display = "none";
})();
)js";

/// The animated HUD: an element that moves at every frame of the page.
inline const std::string animatedHudPage = R"js(
(() => {
    const mark = document.body.appendChild(document.createElement("div"));
    mark.id = "hud-mark";
    mark.style.cssText = "position:fixed;right:24px;top:24px;width:56px;height:56px;border-radius:50%;background:rgba(255,190,40,.8);pointer-events:none";
    window.hudTicks = 0;
    (function tick() {
        mark.style.transform = `translateX(${-(++window.hudTicks % 120)}px)`;
        requestAnimationFrame(tick);
    })();
})();
)js";

/// Added to the page of a stage that answers `window.fullscreen`: a button and F11 that put the window in full screen and back (#1051).
inline const std::string fullscreenPage = R"js(
(() => {
    const box = document.querySelector("#native-scene .box");
    const button = Object.assign(document.createElement("button"), {type: "button", name: "fullscreen", textContent: "Full screen (F11)"});
    const toggle = () => webFront.cppFunction("window.fullscreen")().catch((error) => {
        document.querySelector("#native-scene [name=error]").textContent = String(error && error.message || error);
    });
    button.onclick = toggle;
    addEventListener("keydown", (event) => {
        if (event.key !== "F11") return;
        event.preventDefault();
        if (!event.repeat) toggle();
    });
    box.append(button);
})();
)js";

/// Added to the page of a stage that serves `ui/glass.mjs` and draws glass under the panel (#1226).
inline const std::string glassPage = R"js(
import("/glass.mjs").catch((error) => { document.querySelector("#native-scene [name=error]").textContent = String(error && error.message || error); });
)js";

/// The page of a stage whose window is laid out for `mode`; `fullscreen`: with the button of a stage that answers `window.fullscreen`.
[[nodiscard]] inline std::string stagePage(Mode mode, bool fullscreen = true) {
    auto script = scenePage + "document.querySelector('#native-scene [name=mode]').selectedIndex = " + std::to_string(static_cast<int>(mode)) + ";";
    if (mode == Mode::staticHud || mode == Mode::animatedHud)
        script += hudPage;
    if (mode == Mode::animatedHud)
        script += animatedHudPage;
    return fullscreen ? script + fullscreenPage : script;
}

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
