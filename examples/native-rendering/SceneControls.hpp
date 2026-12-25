// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The Boing Ball scene of the native rendering example: reproducible frames, validated commands and coalesced telemetry.
// Thread: worker-safe | Alloc: unrestricted
// LLM: pure C++, no GPU, no WebFront server header; the engines and the page are elsewhere

#pragma once

// A frame is a pure function of its tick and of the settings: the same tick gives the same frame on every engine and platform,
// so that two presentation paths can be compared at equal load. The commands of the page are checked before they
// are accepted, and applied by the engine thread at a frame boundary; what the engine tells the page is coalesced, the
// last value winning, so that a slow page never slows the engine. No pixel is part of any of it.

#include "../host-loop/BoingScene.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace nativerender {

/// How the web interface sits with the scene.
enum class Mode : std::uint8_t {
    engineOnly,   ///< The scene alone: no web view visible.
    panel,        ///< The web interface beside the scene.
    staticHud,    ///< The web interface above the scene, not changing.
    animatedHud,  ///< The web interface above the scene, animating every frame.
};

inline constexpr Mode lastMode = Mode::animatedHud;

[[nodiscard]] constexpr std::string_view toString(Mode mode) noexcept {
    switch (mode) {
        case Mode::engineOnly:
            return "engine-only";
        case Mode::panel:
            return "panel";
        case Mode::staticHud:
            return "static-hud";
        case Mode::animatedHud:
            return "animated-hud";
    }
    return "unknown";
}

[[nodiscard]] inline std::optional<Mode> parseMode(std::string_view text) noexcept {
    for (auto mode : {Mode::engineOnly, Mode::panel, Mode::staticHud, Mode::animatedHud})
        if (toString(mode) == text)
            return mode;
    return std::nullopt;
}

struct Camera {
    double azimuth{0.6};     ///< Radians around the vertical axis, -pi to pi.
    double elevation{0.35};  ///< Radians above the floor, 0.05 to 1.4.
    double distance{6.0};    ///< From the centre of the scene, 2 to 20.

    bool operator==(const Camera&) const = default;
};

inline constexpr std::uint32_t maxLoad = 64;

/// @brief A finite number read from the whole of `text`, for the command lines of the example and its bench: no sign of a partial
/// parse, no "nan" or "inf", which would reach a conversion to an integer that is not defined for them. A template
/// for the engines alone: the system library of iOS 16.4 has no std::from_chars for it, and an application there reads no command line.
template <typename Number = double>
[[nodiscard]] std::optional<Number> parseFinite(std::string_view text) noexcept {
    Number     value{};
    const auto end           = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || stop != end || !std::isfinite(value))
        return std::nullopt;
    return value;
}
/// @brief A whole number from the whole of `text`, at most `limit`.
[[nodiscard]] inline std::optional<std::uint32_t> parseCount(std::string_view text, std::uint32_t limit) noexcept {
    std::uint32_t value{};
    const auto    end        = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || stop != end || value > limit)
        return std::nullopt;
    return value;
}

struct Settings {
    Camera        camera{};
    std::uint32_t load{1};  ///< Shading passes asked of the engine for each frame, 1 to maxLoad.
    Mode          mode{Mode::panel};
    bool          paused{false};

    bool operator==(const Settings&) const = default;
};

/// @brief Why settings are refused, empty when they are valid.
[[nodiscard]] inline std::string refusal(const Settings& settings) {
    const auto& camera = settings.camera;
    if (!std::isfinite(camera.azimuth) || std::fabs(camera.azimuth) > std::numbers::pi)
        return "the azimuth must be between -pi and pi";
    if (!std::isfinite(camera.elevation) || camera.elevation < 0.05 || camera.elevation > 1.4)
        return "the elevation must be between 0.05 and 1.4 radians";
    if (!std::isfinite(camera.distance) || camera.distance < 2 || camera.distance > 20)
        return "the distance must be between 2 and 20";
    if (settings.load < 1 || settings.load > maxLoad)
        return "the load must be between 1 and " + std::to_string(maxLoad);
    if (static_cast<unsigned>(settings.mode) > static_cast<unsigned>(lastMode))
        return "unknown mode";
    return {};
}

struct SetCamera {
    Camera camera;
};
struct SetLoad {
    std::uint32_t load;
};
struct SetMode {
    Mode mode;
};
struct SetPaused {
    bool paused;
};
using Command = std::variant<SetCamera, SetLoad, SetMode, SetPaused>;

/// @brief The settings after `command`, or why it is refused.
[[nodiscard]] inline std::expected<Settings, std::string> apply(Settings settings, const Command& command) {
    std::visit(
        [&](const auto& what) {
            using What = std::decay_t<decltype(what)>;
            if constexpr (std::is_same_v<What, SetCamera>)
                settings.camera = what.camera;
            else if constexpr (std::is_same_v<What, SetLoad>)
                settings.load = what.load;
            else if constexpr (std::is_same_v<What, SetMode>)
                settings.mode = what.mode;
            else
                settings.paused = what.paused;
        },
        command);
    if (auto why = refusal(settings); !why.empty())
        return std::unexpected(std::move(why));
    return settings;
}

/// @brief The settings every thread agrees on. A command is checked against the latest ones, so two valid commands never
/// combine into invalid settings.
class Controls {
    mutable std::mutex mutex;
    Settings           current;
    std::uint64_t      revisionValue{1};

public:
    explicit Controls(Settings initial = {}) : current(initial) { }

    /// Checks `command` against the current settings without changing them: the answer a page's call gets at once.
    [[nodiscard]] std::expected<void, std::string> check(const Command& command) const {
        const std::scoped_lock lock{mutex};
        if (auto result = apply(current, command); !result)
            return std::unexpected(result.error());
        return {};
    }
    /// Applies `command`; the revision of the new settings, or why they were refused.
    std::expected<std::uint64_t, std::string> post(const Command& command) {
        const std::scoped_lock lock{mutex};
        auto                   result = apply(current, command);
        if (!result)
            return std::unexpected(result.error());
        if (!(*result == current)) {
            current = *result;
            ++revisionValue;
        }
        return revisionValue;
    }
    [[nodiscard]] std::pair<Settings, std::uint64_t> snapshot() const {
        const std::scoped_lock lock{mutex};
        return {current, revisionValue};
    }
};

/// @brief One frame the engine draws.
struct Frame {
    std::uint64_t sequence{};  ///< Counts submissions.
    std::uint64_t tick{};      ///< Counts animation steps: frozen while paused.
    Settings      settings{};
    boing::Scene  ball{};
    std::uint32_t passes{1};
};

inline constexpr double tickSeconds = 1. / 60.;

/// @brief The frame of `tick`: the same for the same arguments, whatever the engine and the machine.
[[nodiscard]] inline Frame frameAt(std::uint64_t sequence, std::uint64_t tick, const Settings& settings, int width, int height) {
    Frame frame;
    frame.sequence = sequence;
    frame.tick     = tick;
    frame.settings = settings;
    frame.passes   = settings.load;
    frame.ball     = boing::sceneAt(static_cast<float>(static_cast<double>(tick) * tickSeconds), settings.load >= 8, width, height, 1);
    return frame;
}

/// @brief What the engine tells the page, about itself only.
struct Telemetry {
    std::uint32_t submitted{0};      ///< Frames handed to the engine.
    std::uint32_t completed{0};      ///< Frames the engine reports finished.
    std::uint32_t droppedOnLoss{0};  ///< Frames not submitted because the surface was gone or not presentable.
    std::uint32_t generation{0};     ///< Generation of the surface the last frame went to.
    std::uint32_t inFlight{0};
    double        lastFrameMs{0};    ///< Submission to completion of the latest finished frame.

    bool operator==(const Telemetry&) const = default;
};

/// @brief Keeps the latest value of what is published, handing it out at most once per interval and only if it changed.
class Coalescer {
    mutable std::mutex                    mutex;
    Telemetry                             latest;
    bool                                  changed{false};
    std::chrono::steady_clock::time_point last{};
    std::chrono::milliseconds             interval;
    std::uint32_t                         dropped{0};  ///< Values replaced before anyone took them.

public:
    explicit Coalescer(std::chrono::milliseconds every = std::chrono::milliseconds{100}) : interval(every) { }
    void push(const Telemetry& value) {
        const std::scoped_lock lock{mutex};
        if (changed)
            ++dropped;
        latest  = value;
        changed = true;
    }
    /// The latest value when it changed and `interval` passed since the last one taken.
    [[nodiscard]] std::optional<Telemetry> take(std::chrono::steady_clock::time_point now) {
        const std::scoped_lock lock{mutex};
        if (!changed || (last != std::chrono::steady_clock::time_point{} && now - last < interval))
            return std::nullopt;
        changed = false;
        last    = now;
        return latest;
    }
    [[nodiscard]] std::uint32_t replaced() const {
        const std::scoped_lock lock{mutex};
        return dropped;
    }
};

}  // namespace nativerender
