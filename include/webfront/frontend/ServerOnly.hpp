// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — frontend
// Role: The frontend of an application that serves its pages and has a window of its own to show them in.
// Thread: thread-safe | Alloc: zero-hot-path
// LLM: opens nothing; used with frontend/SceneWindow.hpp or any view the application mounts itself (ADR-034)

#pragma once

#include "Action.hpp"

#include <string_view>

namespace webfront::frontend {

/// @brief A frontend that only serves: the application opens a view on the address itself, with `scene::Window` for example. Use it
/// with `start()`; `port()` then gives the port, the one the system chose for `"0"` included.
struct ServerOnlyFrontend {
    static constexpr Action action = Action::keepServerRunning;
    static void             initialize() { }
    static void             open(std::string_view, std::string_view) { }
    static void             launch(std::string_view, std::string_view, std::string_view) { }
};

}  // namespace webfront::frontend
