// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-13
//
// WebFront — networking
// Role: WebFront networking provider backed by stdnet: operations are senders awaited by coroutines.
// Thread: bridge-io | Alloc: unrestricted
// LLM: default provider (TCPStdnet); all socket objects close on the io_context thread

// WebFront networking provider backed by stdnet (prospective C++29 <network>).
//
// Operations are the senders of stdnet, awaited by coroutines.
// Usage:  using NetProvider = webfront::networking::TCPStdnet;
//         BasicWF<NetProvider, MyFS> webFront(port, docRoot);

#pragma once

#include "../Platform.hpp"
#include "BasicNetworking.hpp"
#include "SenderHeaders.hpp"
#include "Tasks.hpp"

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace webfront::networking {

namespace detail {

/// How long a send waits for a system with no buffer left before it gives up, and between two attempts.
inline constexpr std::chrono::milliseconds sendPatience{5000}, sendPauseMax{50};

/// Sends every byte of `buffers`. A system that has no buffer left for the moment (ENOBUFS, which macOS answers on a loopback
/// connection under load although the socket is said writable) is asked again after a pause, for as long as `sendPatience` with no
/// byte sent: the response of a loaded machine would otherwise end in the middle of a file (#1115). `sendSome(buffers)` makes one
/// attempt and gives the bytes sent, `pause(duration)` waits on the context of the socket.
template <typename ConstBuffer, typename SendSome, typename Pause>
Task sendAll(std::vector<ConstBuffer> buffers, SendSome sendSome, Pause pause) {
    std::span<ConstBuffer>    left{buffers};
    std::chrono::milliseconds waited{0}, next{1};
    const auto                skip = [&](std::size_t sent) {
        while (!left.empty() && sent >= left.front().size()) {
            sent -= left.front().size();
            left  = left.subspan(1);
        }
        if (sent > 0)
            left.front() += sent;
    };
    skip(0);  // the empty buffers in front
    while (!left.empty()) {
        bool full = false;
        try {
            skip(co_await sendSome(left));
        } catch (const std::system_error& error) {
            if (error.code() != std::errc::no_buffer_space || waited >= sendPatience)
                throw;
            full = true;
        }
        if (full) {
            co_await pause(next);
            waited += next;
            next    = std::min(next * 2, sendPauseMax);
        } else {
            waited = {};
            next   = std::chrono::milliseconds{1};
        }
    }
}

/// A sender without a value that completes stopped when its receiver's stop was requested before it completes. A timer of stdnet
/// that expired in the same turn of the loop as its stop request completes with a value otherwise, and what follows it would run.
/// A task that awaits it goes back to its own scheduler first, one more turn of the loop: `affine()`, which the task asks for, makes
/// the check after that hop.
template <typename Inner>
struct StoppedFirst {
    using sender_concept        = ::stdnet::ex::sender_t;
    using completion_signatures = ::stdnet::ex::completion_signatures<::stdnet::ex::set_value_t(), ::stdnet::ex::set_stopped_t()>;

    Inner inner;

    template <typename Receiver>
    struct Forward {
        using receiver_concept = ::stdnet::ex::receiver_t;

        Receiver receiver;

        void set_value() noexcept {
            if (::stdnet::ex::get_stop_token(::stdnet::ex::get_env(receiver)).stop_requested())
                ::stdnet::ex::set_stopped(std::move(receiver));
            else
                ::stdnet::ex::set_value(std::move(receiver));
        }
        void set_stopped() noexcept {
            ::stdnet::ex::set_stopped(std::move(receiver));
        }
        auto get_env() const noexcept {
            return ::stdnet::ex::get_env(receiver);
        }
    };

    template <typename Receiver>
    auto connect(Receiver receiver) const {
        return ::stdnet::ex::connect(inner, Forward<Receiver>{std::move(receiver)});
    }
    auto get_env() const noexcept {
        return ::stdnet::ex::get_env(inner);
    }
    auto affine() const {
        return StoppedFirst<decltype(::stdnet::ex::affine(inner))>{::stdnet::ex::affine(inner)};
    }
};

}  // namespace detail

class TCPStdnet : public BasicNetworking<::stdnet::const_buffer, ::stdnet::mutable_buffer> {
public:
    using Acceptor  = ::stdnet::ip::tcp::acceptor;
    using Endpoint  = ::stdnet::ip::tcp::endpoint;
    using IoContext = ::stdnet::io_context;
    using Socket    = ::stdnet::ip::tcp::socket;
    using super::ConstBuffer;
    using super::MutableBuffer;

    static Endpoint Resolve(std::string_view address, std::string_view port) {
        return *::stdnet::ip::resolve<::stdnet::ip::tcp>(std::string(address), std::string(port)).begin();
    }

    /// A socket of `context` over a connected stream descriptor that the caller hands over: one end of a socket pair made
    /// in this process, for a connection that crosses no network (http::Server::openInternalConnection). The descriptor
    /// is switched to non-blocking mode and closed with the socket.
    static Socket Adopt(IoContext& context, Socket::native_handle_type descriptor) {
        return Socket(context, ::stdnet::ip::tcp::v4(), descriptor);
    }

    /// The scheduler running the operations of a socket or an acceptor.
    static auto Scheduler(auto& ioObject) {
        return ioObject.context().get_scheduler();
    }

    /// Completes with the number of bytes read, zero at the end of the stream.
    static auto Receive(Socket& socket, MutableBuffer buffer) {
        return ::stdnet::async_receive(socket, buffer);
    }
    /// Sends every byte.
    static auto Send(Socket& socket, const auto& buffers) {
#if WEBFRONT_TARGET_MACOS || WEBFRONT_TARGET_IOS
        std::vector<ConstBuffer> list;
        if constexpr (std::convertible_to<decltype(buffers), ConstBuffer>)
            list.push_back(buffers);
        else
            list.assign(std::ranges::begin(buffers), std::ranges::end(buffers));
        return detail::sendAll(
            std::move(list),
            [&socket](std::span<ConstBuffer> left) {
                return ::stdnet::async_send(socket, left);
            },
            [&socket](std::chrono::milliseconds duration) {
                return ResumeAfter(socket, duration);
            });
#else
        return ::stdnet::async_write(socket, buffers);
#endif
    }
    /// Completes with an accepted socket whose Nagle algorithm is disabled. The option is a latency optimisation: macOS refuses it
    /// (EINVAL) on a connection that the peer already reset, which is not an accept failure. The socket is delivered anyway and
    /// its first read or write reports the closed connection (#628).
    static auto Accept(Acceptor& acceptor) {
        return ::stdnet::ex::then(::stdnet::async_accept(acceptor), [](Socket socket) {
            try {
                socket.set_option(::stdnet::ip::tcp_no_delay(true));
            } catch (const std::system_error&) { }
            return socket;
        });
    }
    /// Completes on the context of a socket or an acceptor once the duration has elapsed, or stops on a stop request, even one
    /// made while the expired timer waits for its turn on the context.
    template <typename Rep, typename Period>
    static auto ResumeAfter(auto& ioObject, std::chrono::duration<Rep, Period> duration) {
        return detail::StoppedFirst{::stdnet::async_resume_after(Scheduler(ioObject), duration)};
    }
};

}  // namespace webfront::networking
