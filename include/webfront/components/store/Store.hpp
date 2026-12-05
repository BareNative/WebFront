// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-27
//
// WebFront — components/store
// Role: Optional per-browser snapshots for any UI library, coalesced on the server context (last snapshot wins within a 1 ms cycle).
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional component; see docs/STORE.md, the value type must be a bridge value

#pragma once
#include "../../dom/Document.hpp"
#include "../../tooling/Logger.hpp"

#include <chrono>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace webfront::store {
/** @brief Last snapshot wins within a 1 ms cycle. T must be a bridge value (a tuple for several fields).
 * Construct after the page has installed its named store. Copies share pending state.
 * All access follows the DOM document's server-thread and connection lifetime rules.
 */
template <typename UI, typename T>
class Store {
    struct State {
        UI                                      ui;
        dom::Document<UI>                       document;
        std::string                             function;
        std::optional<T>                        pending;
        bool                                    scheduled{}, closed{};
        std::function<void(std::exception_ptr)> onError;

        bool valid() const noexcept {
            return document.valid() && !closed;
        }
        void check() const {
            if (!valid())
                throw std::runtime_error("Store is closed or used off the server thread");
        }
        void flush() {
            check();
            if (!pending)
                return;
            ui.jsFunction(function)(*pending);
            pending.reset();
        }
    };
    std::shared_ptr<State> state;

    // Returns the checked state by reference: after `check(); state->...`, GCC 16 at -O2/-O3 still reported the
    // moved-from path, where check() throws, as a null `this` (-Wnonnull, #429).
    State& checked() const {
        if (!state)
            throw std::runtime_error("Store was moved from");
        state->check();
        return *state;
    }

    static Task sendAfter(std::shared_ptr<State> state) {
        co_await state->ui.resumeAfter(std::chrono::milliseconds(1));
        state->scheduled = false;
        if (!state->valid())
            co_return;
        try {
            state->flush();
        } catch (...) {
            state->closed = true;
            state->pending.reset();
            auto callback = std::exchange(state->onError, nullptr);
            try {
                if (callback)
                    callback(std::current_exception());
            } catch (...) {
                try {
                    log::error("Store onError callback threw");
                } catch (...) {
                    // A custom log sink must not let the user's error escape the coroutine either.
                }
            }
        }
    }

public:
    Store(UI ui, std::string name) {
        if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
            throw std::invalid_argument("Invalid store name");
        // The namespace keeps its first name: pages built with @webfront/react 0.1.0 still receive.
        state = std::make_shared<State>(State{ui, ui.document(), "webfrontReactStores." + name, {}, false, false, {}});
    }
    bool valid() const noexcept {
        return state && state->valid();
    }
    void set(T value) const {
        auto& current   = checked();
        current.pending = std::move(value);
        if (!current.scheduled) {
            current.scheduled = true;
            try {
                static_cast<void>(current.ui.spawn(sendAfter(state)));
            } catch (...) {
                current.scheduled = false;
                throw;
            }
        }
    }
    /// Queues the last snapshot immediately; it does not acknowledge browser rendering.
    void flush() const {
        checked().flush();
    }
    void onError(std::function<void(std::exception_ptr)> callback) const {
        checked().onError = std::move(callback);
    }
    void close() const {
        auto& current  = checked();
        current.closed = true;
        current.pending.reset();
        current.onError = nullptr;
    }
};
}  // namespace webfront::store
