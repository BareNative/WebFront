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
#include <optional>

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
            const auto port    = application->port();
            application->stop();
            then("its configuration is withdrawn and the other still answers", [&] {
                require(!std::filesystem::exists(applicationDirectory.path / transport::configurationFile));
                require(roundTrip(developer.port(), post(developer.port(), developerToken, listTools, "Mcp-Session-Id: " + session + "\r\n")).status == 200);
            });
            then("a listener restarted on the same port refuses the token and the session of the previous activation", [&] {
                application.reset();
                application.emplace(served, applicationDirectory.path, "bench", transport::nonce(), port);
                require(application->port() == port);
                require(roundTrip(port, post(port, applicationToken, initialize)).status == 401);
                require(token(applicationDirectory.path, "bench") != applicationToken);
            });
        });
    }};
