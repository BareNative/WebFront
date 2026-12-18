// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/unit
// Role: The choice of the view that runs an agent's script, and the refusal without one (ADR-032, #949).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the views themselves are real (test/web/CodeSandboxTest.cpp); here the application has none, as a headless one does

#include <webfront/mcp/CodeRunner.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>

using namespace webfront::bdd;
namespace mcp  = webfront::mcp;
namespace code = webfront::mcp::code;
using namespace std::chrono_literals;

namespace {

struct Headless {
    webfront::WebFront            app{webfront::WebFrontConfig{.port = "0"}};
    std::unique_ptr<mcp::Service> service;
    std::thread                   server;

    Headless() {
        app.mcpTool(
            "measure",
            [] {
                return 2;
            },
            mcp::expose{.model = true, .readOnly = true, .description = "Measure a pin"});
        service = mcp::serve(app, {.name = "headless"});
        server  = std::thread([this] {
            app.run();
        });
    }
    ~Headless() {
        service.reset();
        app.stop();
        if (server.joinable())
            server.join();
    }
    [[nodiscard]] code::Execution::Request request() const {
        return {
            .script  = "return 1",
            .reach   = code::Reach::run,
            .limits  = {},
            .context = mcp::Call{.tool = "code_run", .session = 1, .client = "agent", .visibility = {}}
        };
    }
    /// Runs and waits for the end, up to a few seconds.
    template <typename Runner>
    code::Outcome run(Runner& runner) {
        auto promise = std::make_shared<std::promise<code::Outcome>>();
        auto future  = promise->get_future();
        runner.run(request(), [promise](code::Outcome outcome) {
            promise->set_value(std::move(outcome));
        });
        require(future.wait_for(5s) == std::future_status::ready);
        return future.get();
    }
};

}  // namespace

const Scenario codeWithoutView{"A script without a view is refused at once, with a reason a model can read", [] {
                                   Headless                               headless;
                                   code::ScriptRunner<webfront::WebFront> runner{headless.app, headless.service->shared()};
                                   then("no view is picked, and the refusal has its code and tells nothing ran", [&] {
                                       check(!runner.pick().has_value());
                                       const auto outcome = headless.run(runner);
                                       check(!outcome.succeeded);
                                       checkEqual(outcome.code, std::string(code::codes::noView));
                                       check(outcome.message.find("Nothing was executed") != std::string::npos);
                                       checkEqual(runner.waitingForView(), std::size_t{0});
                                   });
                               }};

const Scenario codeOpenHiddenFails{"A hidden view that cannot be opened, or never appears, is a refusal too", [] {
                                       Headless                                        headless;
                                       std::atomic<int>                                opened{0};
                                       code::ScriptRunner<webfront::WebFront>::Options options;
                                       options.openDelay  = 150ms;
                                       options.openHidden = [&] {
                                           if (++opened == 1)
                                               throw std::runtime_error("no display");
                                       };
                                       code::ScriptRunner<webfront::WebFront> runner{headless.app, headless.service->shared(), options};
                                       then("the error of the frontend reaches the model", [&] {
                                           const auto outcome = headless.run(runner);
                                           checkEqual(outcome.code, std::string(code::codes::noView));
                                           check(outcome.message.find("no display") != std::string::npos);
                                       });
                                       then("a view that does not come within the delay ends the wait, and a new request may try again", [&] {
                                           static_cast<void>(headless.run(runner));  // the first attempt throws
                                           const auto outcome = headless.run(runner);
                                           checkEqual(outcome.code, std::string(code::codes::noView));
                                           check(outcome.message.find("150 ms") != std::string::npos);
                                           check(opened.load() >= 2);
                                           checkEqual(runner.waitingForView(), std::size_t{0});
                                       });
                                       then("the wait has ended by the time its owner is told", [&] {
                                           std::promise<std::size_t> waiting;
                                           runner.run(headless.request(), [&](code::Outcome) {
                                               waiting.set_value(runner.waitingForView());
                                           });
                                           auto future = waiting.get_future();
                                           require(future.wait_for(5s) == std::future_status::ready);
                                           checkEqual(future.get(), std::size_t{0});
                                       });
                                   }};

const Scenario codeOneRunnerPerApplication{"One runner serves the scripts of an application", [] {
                                               Headless                               headless;
                                               code::ScriptRunner<webfront::WebFront> first{headless.app, headless.service->shared()};
                                               then("a second one is refused rather than serving the relay twice", [&] {
                                                   requireThrows<std::logic_error>([&] {
                                                       code::ScriptRunner<webfront::WebFront> second{headless.app, headless.service->shared()};
                                                   });
                                               });
                                           }};

const Scenario codeRunnerWaits{"A script that waits for a view is told once, whatever ends the wait", [] {
                                   using Runner = code::ScriptRunner<webfront::WebFront>;
                                   then("its delay counts from the call: a view that comes too late is a timeout, and nothing ran", [] {
                                       Headless        headless;
                                       Runner::Options options;
                                       options.openDelay  = 2s;
                                       options.openHidden = [] { };
                                       Runner runner{headless.app, headless.service->shared(), options};
                                       auto   request          = headless.request();
                                       request.limits.duration = 120ms;
                                       auto promise            = std::make_shared<std::promise<code::Outcome>>();
                                       auto future             = promise->get_future();
                                       runner.run(std::move(request), [promise](code::Outcome outcome) {
                                           promise->set_value(std::move(outcome));
                                       });
                                       require(future.wait_for(5s) == std::future_status::ready);
                                       const auto outcome = future.get();
                                       checkEqual(outcome.code, std::string(webfront::bridge_code::timeout));
                                       check(outcome.message.find("Nothing was executed") != std::string::npos);
                                   });
                                   then("a runner destroyed meanwhile leaves the waiting request what it needs to be told", [] {
                                       Headless        headless;
                                       Runner::Options options;
                                       options.openDelay  = 150ms;
                                       options.openHidden = [] { };
                                       auto runner        = std::make_unique<Runner>(headless.app, headless.service->shared(), options);
                                       auto promise       = std::make_shared<std::promise<code::Outcome>>();
                                       auto future        = promise->get_future();
                                       runner->run(headless.request(), [promise](code::Outcome outcome) {
                                           promise->set_value(std::move(outcome));
                                       });
                                       runner.reset();
                                       require(future.wait_for(5s) == std::future_status::ready);
                                       checkEqual(future.get().code, std::string(code::codes::noView));
                                   });
                                   then("a request cancelled while it waits is told what its owner said, and nothing ran", [] {
                                       Headless        headless;
                                       Runner::Options options;
                                       options.openDelay  = 30s;
                                       options.openHidden = [] { };
                                       Runner runner{headless.app, headless.service->shared(), options};
                                       auto   handle  = std::make_shared<code::Handle>();
                                       auto   promise = std::make_shared<std::promise<code::Outcome>>();
                                       auto   future  = promise->get_future();
                                       runner.run(
                                           headless.request(),
                                           [promise](code::Outcome outcome) {
                                               promise->set_value(std::move(outcome));
                                           },
                                           handle);
                                       handle->cancel("bench.stopped", "The caller gave up");
                                       require(future.wait_for(5s) == std::future_status::ready);
                                       const auto outcome = future.get();
                                       checkEqual(outcome.code, std::string("bench.stopped"));
                                       checkEqual(outcome.message, std::string("The caller gave up"));
                                   });
                                   then("the stop of the application tells it that nothing ran", [] {
                                       auto promise = std::make_shared<std::promise<code::Outcome>>();
                                       auto future  = promise->get_future();
                                       {
                                           Headless        headless;
                                           Runner::Options options;
                                           options.openDelay  = 60s;
                                           options.openHidden = [] { };
                                           Runner runner{headless.app, headless.service->shared(), options};
                                           runner.run(headless.request(), [promise](code::Outcome outcome) {
                                               promise->set_value(std::move(outcome));
                                           });
                                           std::this_thread::sleep_for(100ms);
                                       }  // the application stops here, with the request still waiting
                                       require(future.wait_for(5s) == std::future_status::ready);
                                       checkEqual(future.get().code, std::string(webfront::bridge_code::cancelled));
                                   });
                               }};
