// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/unit
// Role: Two facades of the shared MCP transport in one process: own catalogue, token, sessions and lifetime (ADR-030 section 4).
// Thread: bridge-io | Alloc: unrestricted
// LLM: security tests; nothing of one facade may be accepted by the other

#include "McpHttpHarness.hpp"
#include "TemporaryDirectory.hpp"
#include <webfront/automation/McpHttp.hpp>

#include <atomic>
#include <filesystem>
#include <future>
#include <optional>
#include <thread>

using namespace webfront::bdd;

namespace mcptransporttests {
namespace transport = webfront::mcp::transport;
using namespace webfront::test::mcp;

// The smallest facade: a catalogue of its own, without any part of the automation.
struct Facade {
    struct Conversation {
        std::string                session;
        bool                       ready = false;
        std::optional<std::string> receive(std::string_view message) {
            const transport::Object request{message};
            if (!request.has("id"))
                return std::nullopt;
            ready = true;
            return "{\"jsonrpc\":\"2.0\",\"id\":" + request.raw("id") + ",\"result\":{\"tools\":[{\"name\":\"measure\"}]}}";
        }
        bool isInitialized() const {
            return ready;
        }
        bool lastEnvelopeAccepted() const {
            return true;
        }
    };
    std::atomic<bool>             done{false};
    std::unique_ptr<Conversation> converse(const std::string& session) {
        return std::make_unique<Conversation>(Conversation{.session = session});
    }
    bool closed() const {
        return done.load();
    }
    void failed() { }
};

std::string token(const std::filesystem::path& directory, std::string_view name) {
    const transport::Object configuration{transport::readEndpoint(directory, transport::configurationFile)};
    const transport::Object server{transport::Object(configuration.raw("mcpServers")).raw(name)};
    return transport::Object(server.raw("headers")).string("Authorization").substr(7);
}
}  // namespace mcptransporttests

namespace mcptransporttests {
// A request that completes later, and the notification of the same session that completes it.
struct Waiting {
    struct Conversation {
        std::promise<void> cancelled;
        bool               ready = false;
        transport::Reply   receive(std::string_view message) {
            const transport::Object request{message};
            const auto              method = request.string("method");
            if (method == "notifications/cancelled")
                cancelled.set_value();
            if (!request.has("id"))
                return {};
            const auto id = request.raw("id");
            if (method == "initialize") {
                ready = true;
                return {"{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":{}}"};
            }
            return transport::Reply::later([id, done = cancelled.get_future().share()] {
                const bool stopped = done.wait_for(std::chrono::seconds{5}) == std::future_status::ready;
                return "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":{\"cancelled\":" + (stopped ? "true" : "false") + "}}";
            });
        }
        bool isInitialized() const {
            return ready;
        }
        bool lastEnvelopeAccepted() const {
            return true;
        }
    };
    std::unique_ptr<Conversation> converse(const std::string&) {
        return std::make_unique<Conversation>();
    }
    bool closed() const {
        return false;
    }
    void failed() { }
};
}  // namespace mcptransporttests

const Scenario mcpPendingRequest{
    "A pending MCP request leaves its session open to the notification that ends it",
    [] {
        using namespace mcptransporttests;
        webfront::test::TemporaryDirectory root;
        transport::PrivateDirectory        directory{root.path() / "private"};
        const auto                         secret = transport::nonce();
        transport::Server<Waiting>         server{std::make_shared<Waiting>(), directory.path, "waiting", secret};
        const auto                         port    = server.port();
        const auto                         session = "Mcp-Session-Id: " + openSession(port, secret) + "\r\n";
        auto                               pending = std::async(std::launch::async, [&] {
            return roundTrip(port, post(port, secret, listTools, session));
        });
        // The request holds no lock while it waits: the notification of its session is accepted and ends it.
        std::this_thread::sleep_for(std::chrono::milliseconds{200});
        require(roundTrip(port, post(port, secret, R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":2}})", session)).status == 202);
        require(pending.get().body.find("\"cancelled\":true") != std::string::npos);
    }};

const Scenario mcpServerTokens{"An MCP listener refuses a token its clients could not send back", [] {
                                   using namespace mcptransporttests;
                                   webfront::test::TemporaryDirectory root;
                                   transport::PrivateDirectory        directory{root.path() / "private"};
                                   for (const auto& refused : {std::string{}, std::string(31, 'a'), std::string(64, 'a') + " ", std::string(1025, 'a')})
                                       requireThrows<std::invalid_argument>([&] {
                                           transport::Server<Facade> server{std::make_shared<Facade>(), directory.path, "bench", refused};
                                       });
                                   require(!std::filesystem::exists(directory.path / transport::configurationFile));
                               }};

const Scenario mcpTwoFacades{
    "Two MCP facades of one process share nothing",
    [] {
        using namespace mcptransporttests;
        namespace automation = webfront::automation;
        webfront::test::TemporaryDirectory root;
        std::filesystem::create_directory(root.path() / "project");
        auto controller = std::make_shared<automation::Session>(automation::SessionOptions{root.path() / "project", {"build"}});
        controller->poll();
        transport::PrivateDirectory developerDirectory{root.path() / "developer"};
        transport::PrivateDirectory applicationDirectory{root.path() / "application"};

        automation::mcphttp::Server<automation::Session> developer{controller, developerDirectory.path};
        auto                                             served = std::make_shared<Facade>();
        std::optional<transport::Server<Facade>>         application;
        application.emplace(served, applicationDirectory.path, "bench", transport::nonce());

        const auto developerToken   = token(developerDirectory.path, "webfront");
        const auto applicationToken = token(applicationDirectory.path, "bench");

        then("each facade applies the HTTP refusals of its own listener", [&] {
            checkHttpRefusals(developer.port(), developerToken);
            checkHttpRefusals(application->port(), applicationToken);
        });
        then("tokens, sessions and catalogues are disjoint", [&] {
            require(developerToken != applicationToken);
            require(roundTrip(developer.port(), post(developer.port(), applicationToken, initialize)).status == 401);
            require(roundTrip(application->port(), post(application->port(), developerToken, initialize)).status == 401);

            const auto developerSession   = openSession(developer.port(), developerToken);
            const auto applicationSession = openSession(application->port(), applicationToken);
            const auto with               = [](const std::string& session) {
                return "Mcp-Session-Id: " + session + "\r\n";
            };
            require(roundTrip(developer.port(), post(developer.port(), developerToken, listTools, with(applicationSession))).status == 404);
            require(roundTrip(application->port(), post(application->port(), applicationToken, listTools, with(developerSession))).status == 404);

            const auto developerTools   = roundTrip(developer.port(), post(developer.port(), developerToken, listTools, with(developerSession))).body;
            const auto applicationTools = roundTrip(application->port(), post(application->port(), applicationToken, listTools, with(applicationSession))).body;
            require(developerTools.find("webfront.session") != std::string::npos && developerTools.find("measure") == std::string::npos);
            require(applicationTools.find("measure") != std::string::npos && applicationTools.find("webfront.") == std::string::npos);
        });
        when("one facade is closed", [&] {
            const auto session = openSession(developer.port(), developerToken);
            application->stop();
            then("its configuration is withdrawn and the other still answers", [&] {
                require(!std::filesystem::exists(applicationDirectory.path / transport::configurationFile));
                require(roundTrip(developer.port(), post(developer.port(), developerToken, listTools, "Mcp-Session-Id: " + session + "\r\n")).status == 200);
            });
            then("a listener restarted on the same port refuses the token and the session of the previous activation", [&] {
                // Another process may take the port between two activations: the pair is tried again on that failure only.
                for (int attempt = 1;; ++attempt) {
                    try {
                        application.reset();
                        const auto before = transport::nonce();
                        application.emplace(served, applicationDirectory.path, "bench", before);
                        const auto chosen = application->port();
                        const auto opened = openSession(chosen, before);
                        application.reset();
                        application.emplace(served, applicationDirectory.path, "bench", transport::nonce(), chosen);
                        require(application->port() == chosen);
                        const auto after = token(applicationDirectory.path, "bench");
                        require(after != before);
                        require(roundTrip(chosen, post(chosen, before, initialize)).status == 401);
                        require(roundTrip(chosen, post(chosen, after, listTools, "Mcp-Session-Id: " + opened + "\r\n")).status == 404);
                        break;
                    } catch (const transport::BindError& error) {
                        if (!error.addressInUse() || attempt == 5)
                            throw;
                    }
                }
            });
        });
    }};
