// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: Runs the shared Jasmine specs in the main document of a direct view, with no socket, and prints their report (#1105).
// Thread: thread-safe | Alloc: unrestricted
// LLM: the C++ side of suite/direct/runner.mjs; the page decides what passed, this class prints it and bounds the run

#pragma once

#include "../driver/DriverDeadline.hpp"
#include <webfront/WebFront.hpp>

#include <chrono>
#include <mutex>
#include <ostream>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

namespace webfront::test {

/// The configuration of an application whose only page is a direct view: nothing listens, on any address.
[[nodiscard]] inline WebFrontConfig directOnly() {
    WebFrontConfig config{.port = "0"};
    config.directView = true;
    config.listen     = false;
    return config;
}

/// One run of the specs: the callbacks of the runner page, the delay of the run and its verdict.
class DirectSuite {
public:
    static constexpr const char* page = "direct/index.html";

    explicit DirectSuite(std::chrono::seconds limit) : deadline(limit) { }

    template <typename App>
    void configure(App& app) {
        app.cppFunction("direct.stage", [this](std::string spec) {
            const std::scoped_lock lock{mutex};
            current = std::move(spec);
        });
        app.cppFunction("direct.finished", [this](bool succeeded, std::string text) {
            {
                const std::scoped_lock lock{mutex};
                passed = succeeded;
                report = std::move(text);
            }
            deadline.finish();
        });
    }

    /// Waits until the page reported or the delay elapsed; false when `stop` was requested first.
    bool wait(std::stop_token stop) {
        static_cast<void>(deadline.expired(stop));
        return !stop.stop_requested();
    }

    /// Closes the window of `app` once the page reported or the delay elapsed; stop it once show() returned.
    template <typename App>
    [[nodiscard]] std::jthread closeWhenDone(App& app) {
        return std::jthread([this, &app](std::stop_token shown) {
            for (wait(shown); !shown.stop_requested(); std::this_thread::sleep_for(std::chrono::milliseconds(20)))
                app.requestClose();
        });
    }

    /// Writes the report; whether the specs passed. A run without a report names the spec that was running.
    [[nodiscard]] bool conclude(std::ostream& output) const {
        const std::scoped_lock lock{mutex};
        if (report.empty())
            output << "The specs did not report in time; the last one started: " << (current.empty() ? "none" : current) << '\n';
        else
            output << report << '\n';
        return passed;
    }

private:
    testdriver::DriverDeadline deadline;
    mutable std::mutex         mutex;
    std::string                current, report;
    bool                       passed{false};
};

}  // namespace webfront::test
