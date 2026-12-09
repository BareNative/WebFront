// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/unit
// Role: The shared MCP transport compiles and serves in a distribution build, where the automation does not (ADR-030).
// Thread: bridge-io | Alloc: unrestricted
// LLM: built with WEBFRONT_DISTRIBUTION=1; include no automation header here

#include <webfront/mcp/transport/Http.hpp>

#include <cstdlib>
#include <filesystem>
#include <iostream>

#if !defined(WEBFRONT_DISTRIBUTION) || !WEBFRONT_DISTRIBUTION
    #error "This translation unit checks the distribution build"
#endif

namespace {
struct Facade {
    struct Conversation {
        std::optional<std::string> receive(std::string_view) {
            return std::nullopt;
        }
        void terminate() { }
        bool isInitialized() const {
            return false;
        }
        bool lastEnvelopeAccepted() const {
            return false;
        }
    };
    std::unique_ptr<Conversation> converse(const std::string&) {
        return std::make_unique<Conversation>();
    }
    bool closed() const {
        return false;
    }
    void failed() { }
    void closing() noexcept { }
};
}  // namespace

int main() {
    namespace transport                   = webfront::mcp::transport;
    const auto                  directory = std::filesystem::temp_directory_path() / ("webfront-mcp-distribution-" + transport::nonce().substr(0, 16));
    transport::PrivateDirectory place{directory};
    transport::Server<Facade>   server{std::make_shared<Facade>(), place.path, "distribution", transport::nonce()};
    const bool                  published = std::filesystem::exists(server.configuration());
    server.stop();
    if (!published || std::filesystem::exists(server.configuration())) {
        std::cerr << "The distribution MCP listener did not publish and withdraw its configuration\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
