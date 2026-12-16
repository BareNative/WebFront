// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/web
// Role: The tools that mcp-view-specs.mjs calls from the window and from a view, and the MCP session of its simulated host.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the host of the specs speaks to the real conversation of the service; no listener is opened

#pragma once

#include <webfront/mcp/Application.hpp>
#include <webfront/WebFront.hpp>

#include <chrono>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

namespace mcp_view_fixture {

struct Inner {
    double                   gain{};
    std::vector<std::string> names;
};
struct Probe {
    std::int32_t               pin{};
    std::string                label;
    std::optional<std::string> note;
    std::vector<std::int32_t>  samples;
    bool                       enabled{};
    Inner                      inner;
};
struct Request {
    bool give{};
};
struct Bag {
    std::map<std::string, std::int32_t>      counts;
    std::variant<std::int32_t, std::string> choice;
};

}  // namespace mcp_view_fixture

template <>
struct webfront::bridge::Struct<mcp_view_fixture::Inner> {
    static constexpr std::string_view name   = "Inner";
    static constexpr auto             fields = std::tuple{field("gain", &mcp_view_fixture::Inner::gain), field("names", &mcp_view_fixture::Inner::names)};
};
template <>
struct webfront::bridge::Struct<mcp_view_fixture::Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &mcp_view_fixture::Probe::pin),
                                                          field("label", &mcp_view_fixture::Probe::label),
                                                          field("note", &mcp_view_fixture::Probe::note),
                                                          field("samples", &mcp_view_fixture::Probe::samples),
                                                          field("enabled", &mcp_view_fixture::Probe::enabled),
                                                          field("inner", &mcp_view_fixture::Probe::inner)};
};
template <>
struct webfront::bridge::Struct<mcp_view_fixture::Bag> {
    static constexpr std::string_view name   = "Bag";
    static constexpr auto             fields = std::tuple{field("counts", &mcp_view_fixture::Bag::counts), field("choice", &mcp_view_fixture::Bag::choice)};
};
template <>
struct webfront::bridge::Struct<mcp_view_fixture::Request> {
    static constexpr std::string_view name   = "Request";
    static constexpr auto             fields = std::tuple{field("give", &mcp_view_fixture::Request::give)};
};

namespace mcp_view_fixture {

template <typename App>
class Fixture {
public:
    /// Declares the tools, and `mcpView.send`, through which the simulated host of the specs reaches the MCP session.
    void declare(App& application) {
        app                = &application;
        const auto anyone  = webfront::callers::anyone;
        const auto exposed = [](const char* description) {
            return webfront::mcp::expose{.app = true, .description = description};
        };
        app->cppFunction(
            "view.echo",
            [](const Probe& probe) {
                return probe;
            },
            anyone,
            exposed("Echo a probe"));
        app->cppFunction(
            "view.bag",
            [](const Bag& bag) {
                return bag;
            },
            anyone,
            exposed("Echo a dictionary and a variant"));
        app->cppFunction(
            "view.no",
            [] {
                return false;
            },
            anyone,
            exposed("False"));
        app->cppFunction(
            "view.word",
            [] {
                return std::string("false");
            },
            anyone,
            exposed("The word false"));
        app->cppFunction("view.nothing", [] { }, anyone, exposed("Nothing"));
        app->cppFunction(
            "view.maybe",
            [](const Request& request) {
                return request.give ? std::optional<double>(0.5) : std::nullopt;
            },
            anyone,
            exposed("Maybe"));
        app->cppFunction(
            "view.fail",
            [](const Request&) -> bool {
                throw webfront::BridgeError("probe:shorted", "the probe is shorted");
            },
            anyone,
            exposed("Fail"));
        app->cppFunction("mcpView.send", [this](std::string line) {
            return send(std::move(line));
        });
    }

private:
    /// One message of the host to the MCP session, and its answer ("" for a notification).
    webfront::ResultTask<std::string> send(std::string line) {
        if (!conversation) {
            auto host     = std::make_shared<webfront::mcp::detail::Host>();
            host->tools   = app->mcpCatalog().seal();
            host->options = {.name = "webtest"};
            host->post    = [application = app](webfront::Task task) {
                return application->spawn(std::move(task));
            };
            for (const auto& view : webfront::mcp::detail::registeredViews())
                host->resources.push_back(
                    webfront::mcp::detail::makeResource(view, "webtest", host->options.resourceLimit, webfront::mcp::detail::viewTable(*host->tools)));
            conversation = std::make_unique<webfront::mcp::detail::Conversation>(std::move(host));
        }
        auto reply = conversation->receive(line);
        if (!reply.wait)
            co_return reply.answer.value_or("");
        // The call runs on this context: another thread waits for its answer.
        auto answer = std::async(std::launch::async, [wait = reply.wait] {
            return wait(std::chrono::steady_clock::now() + std::chrono::seconds(10));
        });
        while (answer.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            co_await app->resumeAfter(std::chrono::milliseconds(5));
        co_return answer.get();
    }

    App*                                                 app{};
    std::unique_ptr<webfront::mcp::detail::Conversation> conversation;
};

}  // namespace mcp_view_fixture
