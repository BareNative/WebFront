// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/web
// Role: A real WebKitGTK window reads the images its host shares, and no other document is given them (ADR-017).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes reads, absent, sandboxed; exit 77 without the write seal, or for sandboxed without WebKit's sandbox

#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using TestFS  = webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>;
namespace gtk = webfront::frontend::detail::webkitgtk;

/// create() gives nothing where the kernel cannot seal; that it gives something elsewhere is a unit scenario's concern.
struct Unsupported { };

struct Report {
    std::mutex  guard;
    std::string passed, failed;
};

/// Opens the page in `mode` and returns what it reported. The window closes at the report named `last`, or at a failure.
template <gtk::SandboxMode Sandbox>
std::string run(const std::string& mode, const std::string& last, bool shares) {
    using App = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, webfront::frontend::BasicWebKitGTKFrontend<Sandbox>>;
    std::shared_ptr<webfront::images::SharedImages> images;
    if (shares && !(images = webfront::images::SharedImages::create(1000)))
        throw Unsupported{};
    Report report;
    // The page of another origin (localhost) reports through the bridge too.
    App app(webfront::WebFrontConfig{
        .documentRoot  = std::filesystem::current_path(),
        .contentPolicy = {.allowAnyBridgeOrigin = true, .allowAnyNavigation = true},
        .window        = {.sharedImages = images}
    });
    app.cppFunction("shared.write", [images](int value) {
        const std::vector<std::uint8_t> image(value < 0 ? 0 : 1000, static_cast<std::uint8_t>(value));
        const auto                      sequence = images->write(image);
        if (!sequence)
            throw std::runtime_error("an image of the capacity did not fit");
        return *sequence;
    });
    app.cppFunction("shared.passed", [&report, &app, last](const std::string& what) {
        {
            const std::scoped_lock lock{report.guard};
            report.passed += what + ' ';
        }
        if (what == last)
            app.requestClose();
    });
    app.cppFunction("shared.failed", [&report, &app](const std::string& what) {
        {
            const std::scoped_lock lock{report.guard};
            report.failed = what;
        }
        app.requestClose();
    });
    // A page of the application whose own policy sandboxes it: its address is the application's, its origin is opaque.
    const auto opaque = app.addRoute("/opaque/", [](const webfront::http::RouteRequest&) {
        static constexpr std::string_view page = "<!doctype html><title>opaque</title><script>"
                                                 "location.replace('/shared-images.html?after-opaque&' + typeof window.webfrontSharedImages);"
                                                 "</script>";
        webfront::http::RouteReply        reply;
        reply.headers.emplace_back("Content-Type", "text/html; charset=utf-8");
        reply.headers.emplace_back("Content-Security-Policy", "sandbox allow-scripts allow-top-navigation");
        reply.contentLength = page.size();
        reply.body          = [sent = std::size_t{0}](std::span<char> out) mutable {
            const auto count = std::min(out.size(), page.size() - sent);
            std::copy_n(page.data() + sent, count, out.data());
            sent += count;
            return count;
        };
        return reply;
    });
    app.show("shared-images.html?" + mode);
    const std::scoped_lock lock{report.guard};
    if (!report.failed.empty())
        throw std::runtime_error(report.failed);
    return report.passed;
}

void expect(const std::string& reported, std::string_view wanted) {
    if (reported != wanted)
        throw std::runtime_error("The page reported '" + reported + "' instead of '" + std::string(wanted) + "'");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    try {
        constexpr auto development = gtk::SandboxMode::development;
        if (mode == "reads")
            expect(run<development>("", "foreign", true), "reloaded opaque foreign ");
        else if (mode == "absent")
            expect(run<development>("absent", "absent", false), "absent ");
        else if (mode == "sandboxed") {
            try {
                webfront::frontend::BasicWebKitGTKFrontend<gtk::SandboxMode::distribution>::initialize();
            } catch (const std::exception& error) {
                // Only a system that refuses the sandbox skips (a container, an opt-out in the environment, as in CI, a Snap
                // variable, the launcher): anything else that fails to initialize is a failure.
                const std::string_view why     = error.what();
                bool                   refused = false;
                for (const std::string_view reason : {"sandbox cannot start", "refuses containers", "disables it", "unverified Snap"})
                    refused = refused || why.find(reason) != std::string_view::npos;
                if (!refused)
                    throw;
                std::cout << "No sandbox here: " << why << '\n';
                return 77;
            }
            expect(run<gtk::SandboxMode::distribution>("sandboxed", "sandboxed", true), "sandboxed ");
        } else
            throw std::runtime_error("usage: webkitgtk_shared_images reads|absent|sandboxed");
        return 0;
    } catch (const Unsupported&) {
        std::cout << "This kernel cannot seal the memory against writing\n";
        return 77;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
