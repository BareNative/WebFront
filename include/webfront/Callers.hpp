// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — bridge
// Role: The requirements a registration declares on the browser that calls a C++ function (ADR-008).
// Thread: bridge-io | Alloc: unrestricted
// LLM: security sensitive; WebFront refuses the call before the function runs

#pragma once

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace webfront::callers {

/// What a requirement may decide on: facts WebFront established about the calling connection, never what the page claims.
struct Caller {
    bool             embeddedView = false;  ///< UI::isEmbeddedView(): the view of an embedded frontend, proven.
    bool             localClient  = false;  ///< UI::isLocalClient(): that view, or a loopback peer when trusted.
    std::string_view space{};               ///< The path of the space of the connection ("/s/abc/"), empty outside one.
    std::size_t      browser = 0;           ///< UI::id().
};

/**
 * @brief What a C++ function asks of its caller, declared when it is registered:
 * `app.cppFunction("save", save, webfront::callers::localView)`. WebFront checks it before the function runs and rejects the
 * Promise with `webfront.denied` otherwise. The label is what the registry and the generated declarations show.
 */
class Requirement {
public:
    using Check = std::function<bool(const Caller&)>;

    /// Nothing declared: every caller is admitted, as without a requirement argument.
    Requirement() = default;
    Requirement(std::string label, Check check) : text(std::move(label)), allows(std::move(check)) {
        if (text.empty() || !allows)
            throw std::invalid_argument("A requirement needs a label and a check");
        for (const char c : text)  // it is written into a comment of the generated declarations
            if (static_cast<unsigned char>(c) < 32 || c == 127 || text.find("*/") != std::string::npos)
                throw std::invalid_argument("The label of a requirement is one line of text without \"*/\"");
    }

    [[nodiscard]] const std::string& label() const noexcept {
        return text;
    }
    /// False for a default-constructed requirement.
    [[nodiscard]] bool declared() const noexcept {
        return !text.empty();
    }
    [[nodiscard]] bool admits(const Caller& caller) const {
        return !allows || allows(caller);
    }

    /// Both requirements.
    [[nodiscard]] friend Requirement operator&&(Requirement first, Requirement second) {
        if (!first.declared())
            return second;
        if (!second.declared())
            return first;
        auto label = first.text + " && " + second.text;
        return {std::move(label), [first = std::move(first), second = std::move(second)](const Caller& caller) {
                    return first.admits(caller) && second.admits(caller);
                }};
    }

private:
    std::string text;
    Check       allows;
};

/// Declares on purpose that every browser the bridge admits may call the function.
inline const Requirement anyone{"anyone", [](const Caller&) {
                                    return true;
                                }};
/// The proven view of an embedded frontend: a system browser never qualifies, whatever the trust settings.
inline const Requirement localView{"localView", [](const Caller& caller) {
                                       return caller.embeddedView;
                                   }};
/// A local client: the embedded view, or any loopback peer when WebFrontConfig::trustLoopbackClients is set.
inline const Requirement localClient{"localClient", [](const Caller& caller) {
                                         return caller.localClient;
                                     }};

/// A page of a space whose path starts with `prefix` (such as "/room/").
[[nodiscard]] inline Requirement space(std::string prefix) {
    auto label = "space " + prefix;
    return {std::move(label), [prefix = std::move(prefix)](const Caller& caller) {
                return !caller.space.empty() && caller.space.starts_with(prefix);
            }};
}

/// The application's own rule. It runs on the server context before each call: keep it quick; a throw refuses.
[[nodiscard]] inline Requirement when(std::string label, Requirement::Check check) {
    return {std::move(label), std::move(check)};
}

}  // namespace webfront::callers
