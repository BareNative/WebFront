// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: A frontend that only serves: the window of the native rendering example belongs to the example, not to the application.
// Thread: thread-safe | Alloc: unrestricted
// LLM: example; shared by the macOS and Windows stages, which load the page in the web view their window mounts

#pragma once

#include <webfront/frontend/Action.hpp>

#include <mutex>
#include <string>
#include <string_view>

namespace nativerender {

/// A frontend that only serves: the window belongs to the example, and the page is loaded by the web view the session mounts.
struct ServerOnlyFrontend {
    static constexpr webfront::frontend::Action action = webfront::frontend::Action::keepServerRunning;
    static void                                 initialize() { }
    static void                                 open(std::string_view, std::string_view) { }
    static void                                 launch(std::string_view, std::string_view port, std::string_view) {
        const std::scoped_lock lock{mutex};
        bound = std::string(port);
    }
    static inline std::mutex  mutex;
    static inline std::string bound;
    static std::string        port() {
        const std::scoped_lock lock{mutex};
        return bound;
    }
};

}  // namespace nativerender
