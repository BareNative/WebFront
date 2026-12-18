// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — frontend
// Role: Answers the resource requests of a direct view from the application's server, off the interface thread (ADR-017).
// Thread: thread-safe | Alloc: unrestricted
// LLM: toolkit-independent; an adapter gives it each request of its engine's scheme and finishes it on its own thread

#pragma once

#include "../ApplicationOrigin.hpp"
#include "../ViewAssociation.hpp"

#if !defined(_WIN32)

    #include "../http/InternalExchange.hpp"

    #include <condition_variable>
    #include <cstddef>
    #include <deque>
    #include <exception>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <string>
    #include <string_view>
    #include <thread>
    #include <utility>
    #include <vector>

namespace webfront::frontend::detail {

/**
 * @brief What the adapter of a direct view asks for each request of its engine's scheme (ADR-017).
 *
 * A request is answered by the application's server over a connection that crosses no network (DirectAccess::connect):
 * the routes, the files, the ranges and the headers are those a browser gets over HTTP. The exchange blocks, so it runs on
 * one of a few threads of this object; the answer is then given on the interface thread, through the function the adapter
 * supplied. A request that cannot be answered gets nothing: the adapter fails it as its engine expects.
 */
class DirectResources {
public:
    /// The answer of the server, or nothing when there is none (the application shut down, the exchange failed).
    using Answer = std::function<void(std::optional<http::InternalResponse>)>;
    /// Runs its argument on the interface thread of the adapter, from any thread.
    using ToInterfaceThread = std::function<void(std::function<void()>)>;

    DirectResources(std::shared_ptr<const DirectAccess> way, ToInterfaceThread toInterfaceThread, unsigned workers = 4)
        : access(std::move(way)), deliver(std::move(toInterfaceThread)) {
        if (!access || !access->connect || !deliver)
            throw std::invalid_argument("Direct resources need the access of the application and the interface thread of the adapter");
        threads.reserve(workers);
        for (unsigned index = 0; index < workers; ++index)
            threads.emplace_back([this] {
                work();
            });
    }
    DirectResources(const DirectResources&)            = delete;
    DirectResources& operator=(const DirectResources&) = delete;

    ~DirectResources() {
        close();
    }

    /// Stops answering: the requests not yet started get no answer at once, on the calling thread (the interface thread
    /// of the adapter), and those running end with the application's server. Safe to repeat.
    void close() {
        std::deque<Job> dropped;
        {
            std::lock_guard lock(mutex);
            if (std::exchange(closed, true))
                return;
            dropped.swap(queue);
        }
        ready.notify_all();
        for (auto& job : dropped)
            job.answer(std::nullopt);
        for (auto& thread : threads)
            thread.join();
    }

    /// Answers `request` later, on the interface thread. Callable from the interface thread; `answer` is called exactly once.
    void ask(http::InternalRequest request, Answer answer) {
        {
            std::lock_guard lock(mutex);
            if (!closed) {
                queue.push_back({std::move(request), std::move(answer)});
                ready.notify_one();
                return;
            }
        }
        answer(std::nullopt);
    }

    /// The `Host` of the requests, as the application gave it.
    [[nodiscard]] const std::string& host() const noexcept {
        return access->host;
    }

    /// The request target of a URL of the direct origin: its path and its query, without the fragment ("/" for the bare
    /// origin). Nothing for a URL of another origin: the adapter refuses it.
    [[nodiscard]] static std::optional<std::string> targetOf(std::string_view url) {
        const auto origin = webfront::detail::directOrigin;
        if (url.size() < origin.size())
            return {};
        for (std::size_t index = 0; index < origin.size(); ++index) {
            const char given = url[index];
            if ((given >= 'A' && given <= 'Z' ? static_cast<char>(given - 'A' + 'a') : given) != origin[index])
                return {};
        }
        auto rest = url.substr(origin.size());
        rest      = rest.substr(0, rest.find('#'));
        if (rest.empty() || rest.front() == '?')
            return "/" + std::string(rest);
        if (rest.front() != '/')
            return {};  // "webfront://application" is another authority
        return std::string(rest);
    }

private:
    struct Job {
        http::InternalRequest request;
        Answer                answer;
    };

    std::shared_ptr<const DirectAccess> access;
    ToInterfaceThread                   deliver;
    std::mutex                          mutex;
    std::condition_variable             ready;
    std::deque<Job>                     queue;
    bool                                closed = false;
    std::vector<std::thread>            threads;

    void work() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [this] {
                    return closed || !queue.empty();
                });
                if (closed)
                    return;
                job = std::move(queue.front());
                queue.pop_front();
            }
            std::optional<http::InternalResponse> response;
            try {
                if (job.request.host.empty() || job.request.host == "app")
                    job.request.host = access->host;
                response = http::exchange(access->connect(), job.request);
            } catch (const std::exception&) {
                response.reset();  // no connection (shutdown) or a broken exchange: the request fails in the view
            }
            // The answer owns what the adapter must release on its own thread: it is moved there whatever happens.
            deliver([answer = std::move(job.answer), response = std::move(response)]() mutable {
                answer(std::move(response));
            });
        }
    }
};

}  // namespace webfront::frontend::detail

#endif  // !defined(_WIN32)
