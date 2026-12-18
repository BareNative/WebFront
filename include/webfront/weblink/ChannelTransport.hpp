// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — weblink
// Role: A transport of the bridge over the message channel of a web view, without socket: the direct path of ADR-017.
// Thread: thread-safe | Alloc: unrestricted
// LLM: the engine calls receive()/closed() from its own thread; every handler of the bridge runs on the bridge's context

#pragma once
#include "../http/BuffersPolicy.hpp"
#include "Transport.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace webfront::weblink {

/// What the adapter of a web view gives to carry the bridge over its own message channel.
struct Channel {
    /// Called once per write with the outcome: an empty error code once the view took the message.
    using Done = std::function<void(std::error_code)>;

    /// Runs `work` on the context of the bridge, from any thread; false when it is refused (the application shuts down).
    std::function<bool(std::function<void()>)> post;
    /// Hands one whole message to the page. Called on the context of the bridge, one message at a time: the next one
    /// waits for `done`, which the adapter calls from any thread, during this call or later. The adapter moves the bytes
    /// to the thread its engine requires.
    std::function<void(std::vector<std::byte>, Done)> send;
    /// Told once that the transport no longer sends nor accepts anything, from the thread that ended it; may be empty.
    std::function<void()> stopped;
    /// A message of the page larger than this closes the transport, as an oversized WebSocket message does.
    std::size_t maxMessageSize = http::maxMessageSize<http::DefaultBuffersPolicy>();
};

/**
 * @brief The bridge over the message channel of an embedded view (ADR-017): no socket, no HTTP, the same messages.
 *
 * The adapter calls receive() with each message of the page and closed() when the page or its view goes away, from any
 * thread, usually the interface thread of its toolkit. Both are handed to the context of the bridge before anything is
 * decoded: no callback of the application runs on the interface thread. Messages from C++ leave through Channel::send.
 * The contracts are those of Transport; a page cannot tell this transport from a WebSocket.
 */
template <typename Net>
class ChannelTransport final : public Transport<Net>, public std::enable_shared_from_this<ChannelTransport<Net>> {
public:
    using typename Transport<Net>::Frame;
    using typename Transport<Net>::SharedFrame;
    using Transport<Net>::write;

    /// Heap-allocated and shared: the adapter and the link both hold it, and work posted to the bridge keeps it alive.
    [[nodiscard]] static std::shared_ptr<ChannelTransport> create(Channel channel) {
        if (!channel.post || !channel.send)
            throw std::invalid_argument("A channel transport needs its post and send functions");
        return std::shared_ptr<ChannelTransport>(new ChannelTransport(std::move(channel)));
    }

    /// A message of the page, whole. Thread-safe; delivered in order on the context of the bridge, after start().
    void receive(std::vector<std::byte> message) {
        // Checked before anything is queued: an oversized message closes the transport, as on a WebSocket.
        if (message.size() > channel.maxMessageSize)
            return closed(failure(std::make_error_code(std::errc::message_size)));
        bool schedule = false;
        {
            std::lock_guard lock(mutex);
            if (closing)
                return;
            inbox.push_back(std::move(message));
            schedule = started && !std::exchange(draining, true);
        }
        if (schedule)
            postDrain();
    }
    void receive(std::span<const std::byte> message) {
        receive(std::vector<std::byte>(message.begin(), message.end()));
    }

    /// The page or its view is gone. Thread-safe; reported once to the bridge, never after stop(). A closure that comes
    /// before start() is reported when the transport starts.
    void closed(CloseEvent event = {}) {
        const auto posted = channel.post([self = this->shared_from_this(), event]() mutable {
            self->close(std::move(event));
        });
        if (!posted)
            static_cast<void>(claimClose());  // the application shuts down: nobody is told, nothing more is sent
    }

    void onMessage(std::function<void(std::span<const std::byte>)> handler) override {
        messageHandler = std::move(handler);
    }
    void onClose(std::function<void(CloseEvent)> handler) override {
        closeHandler = std::move(handler);
    }
    void onWriteError(std::function<void(std::error_code)> handler) override {
        writeErrorHandler = std::move(handler);
    }
    void onWritten(std::function<void()> handler) override {
        writtenHandler = std::move(handler);
    }

    void start() override {
        bool                      schedule = false;
        std::optional<CloseEvent> missed;
        {
            std::lock_guard lock(mutex);
            started  = true;
            schedule = !closing && !inbox.empty() && !std::exchange(draining, true);
            missed.swap(closedEarly);
        }
        // The view went away before anybody listened: the bridge learns it now, as its first and only event.
        if (missed)
            static_cast<void>(channel.post([self = this->shared_from_this(), event = std::move(*missed)]() mutable {
                if (self->closeHandler)
                    self->closeHandler(std::move(event));
            }));
        if (schedule)
            postDrain();
    }

    void stop() override {
        bool wake = false;
        {
            std::lock_guard lock(mutex);
            closedEarly.reset();  // whoever stops a transport is not told that it closed
            if (closing)
                return;
            wake = !writeQueue.empty();
        }
        if (!claimClose())
            return;
        // Those waiting for the queue to shrink are told that it did: nothing will be written any more.
        if (wake)
            static_cast<void>(channel.post([self = this->shared_from_this()] {
                if (self->writtenHandler)
                    self->writtenHandler();
            }));
    }

    void write(SharedFrame frame) override {
        static_cast<void>(enqueue(std::move(frame), std::numeric_limits<std::size_t>::max()));
    }
    [[nodiscard]] bool tryWrite(SharedFrame frame, std::size_t maxPending) override {
        return enqueue(std::move(frame), maxPending);
    }
    void writeLatest(SharedFrame frame, std::string_view key, std::size_t maxPending) override {
        {
            std::lock_guard lock(mutex);
            if (closing)
                return;
            auto group = latestGroups.find(key);
            if (group == latestGroups.end())
                group = latestGroups.emplace(std::string(key), LatestGroup{}).first;
            auto& latest = group->second;
            latest.limit = maxPending;
            if (latest.queued >= maxPending) {
                latest.held = std::move(frame);
                return;
            }
            latest.held = nullptr;  // superseded, if a smaller limit held it back
            ++latest.queued;
            writeQueue.push_back({std::move(frame), group});
            if (sending || std::exchange(pumpPosted, true))
                return;  // the write in flight, or the pump already posted, gets to it
        }
        postPump();
    }
    void releaseLatest(std::string_view key) override {
        std::lock_guard lock(mutex);
        const auto      group = latestGroups.find(key);
        if (closing || group == latestGroups.end() || !group->second.held)
            return;
        ++group->second.queued;
        writeQueue.push_back({std::move(group->second.held), group});  // frames of the key are queued: a write is in flight
    }
    [[nodiscard]] std::size_t pendingWrites() const override {
        std::lock_guard lock(mutex);
        return writeQueue.size();
    }

private:
    struct LatestGroup {
        std::size_t queued = 0;
        std::size_t limit  = 0;
        SharedFrame held;
    };
    using LatestGroups = std::map<std::string, LatestGroup, std::less<>>;
    struct PendingFrame {
        SharedFrame                                    frame;
        std::optional<typename LatestGroups::iterator> group{};  // for writeLatest(): valid while the frame is queued
    };

    Channel                                         channel;
    std::function<void(std::span<const std::byte>)> messageHandler;
    std::function<void(CloseEvent)>                 closeHandler;
    std::function<void(std::error_code)>            writeErrorHandler;
    std::function<void()>                           writtenHandler;
    mutable std::mutex                              mutex;
    bool                                            started    = false;
    bool                                            closing    = false;  // claimed once, by stop() or by the closure
    bool                                            draining   = false;  // a drain of the inbox is posted or running
    bool                                            sending    = false;  // the first frame of the queue is with the adapter
    bool                                            pumpPosted = false;
    std::optional<CloseEvent>                       closedEarly;         // a closure of the view that preceded start()
    std::deque<std::vector<std::byte>>              inbox;
    LatestGroups                                    latestGroups;        // a key is forgotten once nothing is queued for it
    std::deque<PendingFrame>                        writeQueue;          // the first frame is the one being written

    explicit ChannelTransport(Channel given) : channel(std::move(given)) { }

    static CloseEvent failure(std::error_code error) {
        return CloseEvent{static_cast<std::uint16_t>(error.value()), error.message()};
    }

    /// True for the caller that ends the transport; everything queued is dropped and the adapter is told, once.
    bool claimClose() {
        {
            std::lock_guard lock(mutex);
            if (std::exchange(closing, true))
                return false;
            inbox.clear();
            writeQueue.clear();
            latestGroups.clear();
        }
        if (channel.stopped)
            channel.stopped();
        return true;
    }

    /// On the context of the bridge: the closure is reported before those waiting for the queue resume. Before start()
    /// nobody listens yet (the link that will own this transport may not exist): the closure is kept for start().
    void close(CloseEvent event) {
        {
            std::lock_guard lock(mutex);
            if (!closing && !started)
                closedEarly = event;
        }
        if (!claimClose())
            return;
        if (closeHandler)
            closeHandler(std::move(event));
        if (writtenHandler)
            writtenHandler();
    }

    void postDrain() {
        const auto posted = channel.post([self = this->shared_from_this()] {
            self->drain();
        });
        if (!posted) {
            std::lock_guard lock(mutex);
            draining = false;
        }
    }

    void drain() {
        for (;;) {
            std::vector<std::byte> message;
            {
                std::lock_guard lock(mutex);
                if (closing || inbox.empty()) {
                    draining = false;
                    return;
                }
                message = std::move(inbox.front());
                inbox.pop_front();
            }
            if (messageHandler)
                messageHandler(message);
        }
    }

    bool enqueue(SharedFrame frame, std::size_t maxPending) {
        {
            std::lock_guard lock(mutex);
            if (closing || writeQueue.size() >= maxPending)
                return false;
            writeQueue.push_back({std::move(frame)});
            if (sending || std::exchange(pumpPosted, true))
                return true;
        }
        postPump();
        return true;
    }

    void postPump() {
        const auto posted = channel.post([self = this->shared_from_this()] {
            self->pump();
        });
        if (!posted) {
            std::lock_guard lock(mutex);
            pumpPosted = false;
        }
    }

    /// On the context of the bridge: hands the first frame of the queue to the adapter, unless one is already with it.
    void pump() {
        SharedFrame frame;
        {
            std::lock_guard lock(mutex);
            pumpPosted = false;
            if (closing || sending || writeQueue.empty())
                return;
            sending = true;
            frame   = writeQueue.front().frame;
        }
        std::vector<std::byte> message;
        message.reserve(frame->size());
        frame->visitPayload([&message](std::span<const std::byte> buffer) {
            message.insert(message.end(), buffer.begin(), buffer.end());
        });
        // The adapter may answer during the call, later, or more than once by mistake: only its first answer counts.
        auto answered = std::make_shared<std::atomic_bool>(false);
        channel.send(std::move(message), [weak = this->weak_from_this(), answered](std::error_code error) {
            if (answered->exchange(true))
                return;
            if (const auto self = weak.lock())
                static_cast<void>(self->channel.post([self, error] {
                    self->written(error);
                }));
        });
    }

    /// On the context of the bridge: the adapter took the first frame of the queue, or failed to.
    void written(std::error_code error) {
        if (error)
            return writeFailed(error);
        bool more = false;
        {
            std::lock_guard lock(mutex);
            if (closing)
                return;
            sending          = false;
            const auto group = writeQueue.front().group;
            writeQueue.pop_front();
            if (group) {
                auto& latest = (*group)->second;
                --latest.queued;
                if (latest.held && latest.queued < latest.limit) {
                    ++latest.queued;
                    writeQueue.push_back({std::move(latest.held), group});
                } else if (latest.queued == 0)
                    latestGroups.erase(*group);
            }
            more = !writeQueue.empty();
        }
        if (writtenHandler)
            writtenHandler();
        if (more)
            pump();
    }

    /// The producer is detached before the closure is reported, as on a WebSocket whose write failed.
    void writeFailed(std::error_code error) {
        if (writeErrorHandler)
            writeErrorHandler(error);
        if (claimClose() && closeHandler)
            closeHandler(failure(error));
        if (writtenHandler)
            writtenHandler();
    }
};

}  // namespace webfront::weblink
