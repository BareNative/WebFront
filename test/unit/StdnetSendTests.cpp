// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests
// Role: Checks that a send goes on after the system ran out of network buffers for a moment.
// Thread: worker-safe | Alloc: unrestricted
// LLM: the system's answers are simulated: ENOBUFS comes from macOS only, and not on demand

#include <webfront/networking/TCPNetworkingStdnet.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace webfront::bdd;
using namespace webfront;
using namespace std::chrono_literals;

namespace {
using ConstBuffer = networking::TCPStdnet::ConstBuffer;

/// A system that answers what the test says: bytes taken, or an error.
struct System {
    struct Answer {
        std::size_t     bytes{0};
        std::error_code error{};
    };
    std::deque<Answer>        answers;  ///< Once they are used up, `always`.
    Answer                    always{1000, {}};
    std::string               sent;
    std::chrono::milliseconds waited{0};
    int                       pauses{0};

    networking::Task attempt(std::span<ConstBuffer> left, std::size_t& count) {
        auto answer = always;
        if (!answers.empty()) {
            answer = answers.front();
            answers.pop_front();
        }
        if (answer.error)
            throw std::system_error(answer.error);
        count = 0;
        for (const auto& buffer : left) {
            const auto part = std::min(answer.bytes - count, buffer.size());
            sent.append(static_cast<const char*>(buffer.data()), part);
            count += part;
        }
        co_return;
    }
    /// Sends the pieces, and says what stopped it.
    std::error_code send(std::initializer_list<std::string_view> pieces) {
        std::vector<ConstBuffer> buffers;
        for (const auto piece : pieces)
            buffers.emplace_back(piece.data(), piece.size());
        try {
            networking::ex::sync_wait(networking::detail::sendAll(
                std::move(buffers),
                [this](std::span<ConstBuffer> left) -> networking::ex::task<std::size_t> {
                    std::size_t count = 0;
                    co_await attempt(left, count);
                    co_return count;
                },
                [this](std::chrono::milliseconds duration) {
                    waited += duration;
                    ++pauses;
                    return networking::ex::just();
                }));
        } catch (const std::system_error& error) {
            return error.code();
        }
        return {};
    }
};

const auto noBuffer = std::make_error_code(std::errc::no_buffer_space);

const Scenario shortOfBuffers{"a send goes on when the system has no network buffer for a moment", {"networking"}, [] {
                                  given("a system that takes a few bytes, has no buffer twice, then takes the rest", [&] {
                                      System system;
                                      system.answers = {
                                          {5,       {}},
                                          {0, noBuffer},
                                          {0, noBuffer},
                                          {3,       {}}
                                      };
                                      const auto stopped = system.send({"", "head", "", "the body of a file", ""});
                                      then("every byte is sent once, in order, after two pauses", [&] {
                                          check(!stopped);
                                          checkEqual(system.sent, std::string("headthe body of a file"));
                                          checkEqual(system.pauses, 2);
                                      });
                                  });
                                  given("a system that never has a buffer again", [&] {
                                      System system;
                                      system.always      = {0, noBuffer};
                                      const auto stopped = system.send({"body"});
                                      then("the send ends with that error once its patience is over", [&] {
                                          check(stopped == std::errc::no_buffer_space);
                                          check(system.sent.empty());
                                          check(system.waited >= networking::detail::sendPatience);
                                          check(system.waited < networking::detail::sendPatience + 2 * networking::detail::sendPauseMax);
                                      });
                                  });
                                  given("a connection the browser closed", [&] {
                                      System system;
                                      system.answers = {
                                          {2,                                           {}},
                                          {0, std::make_error_code(std::errc::broken_pipe)}
                                      };
                                      const auto stopped = system.send({"body"});
                                      then("the error is told at once", [&] {
                                          check(stopped == std::errc::broken_pipe);
                                          checkEqual(system.pauses, 0);
                                      });
                                  });
                                  given("nothing to send", [&] {
                                      System     system;
                                      const auto stopped = system.send({"", ""});
                                      then("the system is not asked", [&] {
                                          check(!stopped);
                                          check(system.sent.empty());
                                      });
                                  });
                              }};
}  // namespace
