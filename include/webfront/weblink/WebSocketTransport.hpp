// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — weblink
// Role: The WebSocket of the embedded server as a transport of the bridge: the path of every browser.
// Thread: bridge-io | Alloc: unrestricted
// LLM: forwards only; the WebSocket keeps its own lifetime rules (its tasks keep it alive)

#pragma once
#include "../http/WebSocket.hpp"
#include "Transport.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace webfront::weblink {

/// The WebSocket a browser opened to the embedded server (the HTML path, normative: ADR-017).
template <typename Net, http::BuffersPolicyType Policy = http::DefaultBuffersPolicy>
class WebSocketTransport final : public Transport<Net> {
    using Socket = websocket::WebSocket<Net, Policy>;

public:
    using typename Transport<Net>::Frame;
    using typename Transport<Net>::SharedFrame;
    using Transport<Net>::write;

    WebSocketTransport(typename Net::Socket&& socket, networking::TaskScope& scope) : ws(Socket::create(std::move(socket), scope)) {
        // The bridge exchanges binary messages only: a text message is logged and dropped.
        ws->onMessage([](std::string_view text) {
            log::debug("onMessage(text) :{}", text);
        });
    }

    void onMessage(std::function<void(std::span<const std::byte>)> handler) override {
        ws->onMessage(std::move(handler));
    }
    void onClose(std::function<void(CloseEvent)> handler) override {
        ws->onClose(std::move(handler));
    }
    void onWriteError(std::function<void(std::error_code)> handler) override {
        ws->onWriteError(std::move(handler));
    }
    void onWritten(std::function<void()> handler) override {
        ws->onWritten(std::move(handler));
    }
    void start() override {
        ws->start();
    }
    void stop() override {
        ws->stop();
    }
    void write(SharedFrame frame) override {
        ws->write(std::move(frame));
    }
    [[nodiscard]] bool tryWrite(SharedFrame frame, std::size_t maxPending) override {
        return ws->tryWrite(std::move(frame), maxPending);
    }
    void writeLatest(SharedFrame frame, std::string_view key, std::size_t maxPending) override {
        ws->writeLatest(std::move(frame), key, maxPending);
    }
    void releaseLatest(std::string_view key) override {
        ws->releaseLatest(key);
    }
    [[nodiscard]] std::size_t pendingWrites() const override {
        return ws->pendingWrites();
    }

private:
    std::shared_ptr<Socket> ws;
};

template <typename Net, http::BuffersPolicyType Policy>
[[nodiscard]] std::shared_ptr<Transport<Net>> webSocketTransport(typename Net::Socket&& socket, networking::TaskScope& scope) {
    return std::make_shared<WebSocketTransport<Net, Policy>>(std::move(socket), scope);
}

}  // namespace webfront::weblink
