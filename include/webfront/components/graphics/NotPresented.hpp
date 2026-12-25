// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — components/graphics
// Role: What the presenters of Vulkan and Metal have in common: why a frame is not shown, and how many were (ADR-034).
// Thread: thread-safe | Alloc: unrestricted
// LLM: values only, no graphics SDK

#pragma once

#include <cstdint>
#include <string>

namespace webfront::graphics {

/// @brief Why a frame is not shown. The image never left the engine: `done` does not run.
struct NotPresented {
    /// Nothing is wrong: the surface was resized, hidden, revoked, or the host still reads every image. Draw the next frame.
    bool        transient{false};
    std::string reason{};
};

/// @brief What became of the frames given to a presenter.
struct PresenterStatistics {
    std::uint64_t presented{0};  ///< Given to the window or to the host, which is not a frame seen on a screen.
    std::uint64_t dropped{0};    ///< Refused with `NotPresented::transient`, or lost to a resize after the copy.
    std::uint64_t failed{0};
    std::uint64_t surfaces{0};   ///< Swapchains made on Windows and Android; 0 elsewhere.
};

}  // namespace webfront::graphics
