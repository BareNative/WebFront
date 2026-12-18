// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — weblink
// Role: The transport of a WebLink: what carries the messages of the bridge between a page and the application.
// Thread: bridge-io | Alloc: unrestricted
// LLM: contract of ADR-017; a WebSocket and a frontend's direct channel implement it, the bridge sees no difference

#pragma once
#include "../http/BuffersPolicy.hpp"
#include "../http/WebSocketFrame.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace webfront::networking {
class TaskScope;
}  // namespace webfront::networking

namespace webfront::weblink {

/// Why a transport closed: a status and a reason, both empty for an orderly closure.
using CloseEvent = websocket::CloseEvent;

/**
 * @brief Carries whole messages of the bridge (ADR-003) in both directions, in order, for one page.
 *
 * A WebLink owns one and knows nothing else of what carries its messages: the WebSocket of the embedded server
 * (WebSocketTransport) or the direct channel of a frontend (ChannelTransport, ADR-017). The contracts of the bridge do
 * not depend on the implementation:
 *
 * - The handlers are set before start() and are called on the context of the bridge, never concurrently with each other.
 *   No message is delivered before start().
 * - A message is delivered whole to onMessage, however the transport fragments it; one larger than the buffers policy
 *   allows closes the transport instead.
 * - write() and its variants are callable from any thread and keep the order of their calls. A frame is the message
 *   container of the bridge; only its payload is the message (Frame::visitPayload), its WebSocket header belongs to the
 *   implementation that wants one.
 * - onClose is called once when the other side closes or the transport fails, and never after stop(): whoever stops a
 *   transport releases what it held without being told.
 * - onWriteError is called for every failed write, before the closure it causes and even after stop().
 * - onWritten is called, outside any lock of the transport, each time pendingWrites() decreases.
 */
template <typename Net>
class Transport {
public:
    using Frame       = websocket::Frame<Net>;
    using SharedFrame = std::shared_ptr<const Frame>;

    Transport()                            = default;
    Transport(const Transport&)            = delete;
    Transport(Transport&&)                 = delete;
    Transport& operator=(const Transport&) = delete;
    Transport& operator=(Transport&&)      = delete;
    virtual ~Transport()                   = default;

    virtual void onMessage(std::function<void(std::span<const std::byte>)> handler) = 0;
    virtual void onClose(std::function<void(CloseEvent)> handler)                   = 0;
    virtual void onWriteError(std::function<void(std::error_code)> handler)         = 0;
    virtual void onWritten(std::function<void()> handler)                           = 0;

    /// Starts delivering messages, once the handlers are set.
    virtual void start() = 0;
    /// Thread-safe. Closes from this side: pending writes are dropped and no closed event follows.
    virtual void stop() = 0;

    /// Queues a frame made by Frame::share(), without copying it.
    virtual void write(SharedFrame frame) = 0;
    /// Queues a droppable frame (a diagnostic) only while fewer than `maxPending` frames await the other side, which may
    /// stop reading; false when refused. Other writes are never refused.
    [[nodiscard]] virtual bool tryWrite(SharedFrame frame, std::size_t maxPending) = 0;
    /// Queues a shared frame while fewer than `maxPending` frames of the same `key` await the other side. Otherwise it
    /// replaces the frame held back for that key, which is queued as soon as fewer do: intermediate frames of a key are
    /// skipped, the latest is always sent, and the frames of a key keep their order. `maxPending` is at least 1.
    virtual void writeLatest(SharedFrame frame, std::string_view key, std::size_t maxPending) = 0;
    /// Queues now the frame writeLatest() holds back for `key`, if any, beyond its limit.
    virtual void releaseLatest(std::string_view key) = 0;
    /// Frames queued and not yet taken by the other side, including the one being written.
    [[nodiscard]] virtual std::size_t pendingWrites() const = 0;

    /// Owns the payload of `frame`, then queues it.
    void write(Frame frame) {
        write(std::move(frame).share());
    }
};

/// The transport of a connection the embedded server upgraded to a WebSocket; its tasks run in `scope`. Declared here for
/// the code that builds a link from a socket, and defined by WebSocketTransport.hpp, which that code includes.
template <typename Net, http::BuffersPolicyType Policy>
[[nodiscard]] std::shared_ptr<Transport<Net>> webSocketTransport(typename Net::Socket&& socket, networking::TaskScope& scope);

}  // namespace webfront::weblink
