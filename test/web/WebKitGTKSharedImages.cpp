// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/web
// Role: A real WebKitGTK window reads the images its host shares, and no other document is given them (ADR-017).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes reads, absent, sandboxed; sandboxed exits 77 where the system refuses WebKit's sandbox

#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using TestFS  = webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>;
namespace gtk = webfront::frontend::detail::webkitgtk;

struct Report {
    std::mutex  guard;
    std::string passed, failed;
};

/// Opens the page in `mode` and returns what it reported. The window closes at the report named `last`, or at a failure.
template <gtk::SandboxMode Sandbox>
std::string run(const std::string& mode, const std::string& last, bool shares) {
    using App   = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, webfront::frontend::BasicWebKitGTKFrontend<Sandbox>>;
    auto images = webfront::images::SharedImages::create(1000);
    if (!images)
        throw std::runtime_error("Linux gave no shared memory");
    Report report;
    // The page of another origin (localhost) reports through the bridge too.
    App app(webfront::WebFrontConfig{
        .documentRoot  = std::filesystem::current_path(),
        .contentPolicy = {.allowAnyBridgeOrigin = true, .allowAnyNavigation = true},
        .window        = {.sharedImages = shares ? images : nullptr}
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
            expect(run<development>("", "foreign", true), "reloaded foreign ");
        else if (mode == "absent")
            expect(run<development>("absent", "absent", false), "absent ");
        else if (mode == "sandboxed") {
            try {
                webfront::frontend::BasicWebKitGTKFrontend<gtk::SandboxMode::distribution>::initialize();
            } catch (const std::exception& error) {
                std::cout << "No sandbox here: " << error.what() << '\n';
                return 77;
            }
            expect(run<gtk::SandboxMode::distribution>("sandboxed", "sandboxed", true), "sandboxed ");
        } else
            throw std::runtime_error("usage: webkitgtk_shared_images reads|absent|sandboxed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
