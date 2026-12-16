// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/web
// Role: The pages and routes that both browser test programs serve: webtest and its HTTPS companion webtest_tls.
// Thread: ui-loop | Alloc: unrestricted
// LLM: templates on the application type; include no fixture of either program here

#pragma once

#include <webfront/system/FileSystem.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace jasmine_fixture {

// The pages the specs fetch or embed (origin probes, a path containing a plus), served from the project directory.
class TestPages {
public:
    explicit TestPages(const std::filesystem::path& project) : root(project / "pages") { }

    std::optional<webfront::fs::File> open(std::filesystem::path file) const {
        if (file.relative_path() == "embedded-fallback.html")
            return webfront::fs::IndexFS::open("index.html");
        if (file.relative_path().parent_path() == "nested-fallback")
            return webfront::fs::IndexFS::open(file.filename());
        try {
            const auto    path = webfront::developer::projectPath(root, file.relative_path().generic_string());
            std::ifstream stream(path, std::ios::binary);
            if (stream && std::filesystem::is_regular_file(path))
                return webfront::fs::File{std::move(stream)};
        } catch (const std::exception&) { }
        return {};
    }

private:
    std::filesystem::path root;
};

/// A reply produced by C++: `size` bytes of a pattern, or a failure of the handler with `fail=1`.
template <typename App>
[[nodiscard]] webfront::http::RouteTable::Registration addStreamRoute(App& app) {
    return app.addRoute("/webfront/services/test-stream/", [](const webfront::http::RouteRequest& request) {
        if (request.query.find("fail=1") != std::string_view::npos)
            throw std::runtime_error("route failure requested by the spec");
        std::uint64_t size = 0;
        if (const auto at = request.query.find("size="); at != std::string_view::npos)
            size = std::stoull(std::string(request.query.substr(at + 5)));
        webfront::http::RouteReply reply;
        reply.headers.emplace_back("Content-Type", "application/octet-stream");
        reply.headers.emplace_back("Cache-Control", "no-store");
        reply.contentLength = size;
        reply.body          = [size, produced = std::uint64_t{0}](std::span<char> out) mutable {
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(out.size(), size - produced));
            for (std::size_t index = 0; index < count; ++index)
                out[index] = static_cast<char>((((produced + index) * 7) + 3) % 251);
            produced += count;
            return count;
        };
        return reply;
    });
}

/// Read grants bound to the browser client (#469): hostile active content is served by a bound route.
template <typename App>
[[nodiscard]] webfront::ReadRoute addReadFixtureRoute(App& app) {
    return app.addReadRoute("/webfront/services/test-read/", [](const webfront::http::RouteRequest&, const webfront::ReadGrant& grant) {
        const std::string_view marker = "try { window.top.__readExecuted = true; parent.__readExecuted = true; } catch (e) {} "
                                        "fetch('/webfront/services/test-read/executed').catch(() => {});";
        std::string            type, body;
        if (grant.rest == "hello.txt") {
            type = "text/plain";
            body = "hello";
        } else if (grant.rest == "evil.html") {
            type = "text/html";
            body = "<script>" + std::string(marker) + "</script>";
        } else if (grant.rest == "evil.svg") {
            type = "image/svg+xml";
            body = "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'><script>" + std::string(marker)
                   + "</script><rect width='4' height='4' fill='red'/></svg>";
        } else if (grant.rest == "legacy.js") {
            type = "text/javascript1.5";
            body = std::string(marker);
        } else if (grant.rest == "legacy-ecma.js") {
            type = "application/x-ecmascript";
            body = std::string(marker);
        } else {
            webfront::http::RouteReply reply;
            reply.status        = webfront::http::Response::notFound;
            reply.contentLength = 0;
            return reply;
        }
        webfront::http::RouteReply reply;
        reply.headers.emplace_back("Content-Type", type);
        reply.contentLength = body.size();
        reply.body          = [body = std::move(body), position = std::size_t{0}](std::span<char> out) mutable {
            const auto count = std::min(out.size(), body.size() - position);
            std::copy_n(body.data() + position, count, out.data());
            position += count;
            return count;
        };
        return reply;
    });
}

}  // namespace jasmine_fixture
