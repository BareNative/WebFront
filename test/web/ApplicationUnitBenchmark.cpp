// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — tests/web
// Role: What the optimization level of the unit that instantiates the application changes at run time (#1228).
// Thread: ui-loop | Alloc: unrestricted
// LLM: benchmark, never a pass or fail test of performance; docs/BUILD_TIME_STUDY.md holds its results

// The same unit is built at several levels (test/web/CMakeLists.txt). Its page calls the bridge in both
// directions and reads files over HTTP, several rounds of each, and reads the processor time of this process around them: the
// page itself runs in another process with WebKitGTK and WebView2, so that this time is the library's and the toolkit's.
//   application_unit_benchmark_<level> [<rounds>]    (working directory: test/web, needs a display)

#include "../unit/TemporaryDirectory.hpp"
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
    #include <webfront/system/WindowsCompat.hpp>

    #include <windows.h>
#endif

namespace {
using App =
    webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, WEBFRONT_TEST_FRONTEND>;

/// Seconds of processor time this process has used, all its threads together.
double processorTime() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0;
    const auto seconds = [](const FILETIME& time) {
        return static_cast<double>((static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 1e-7;
    };
    return seconds(kernel) + seconds(user);
#else
    timespec time{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &time);
    return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_nsec) * 1e-9;
#endif
}

webfront::Task callPage(App::UI ui, int count) {
    bool right = true;
    try {
        for (int i = 0; i < count; ++i)
            right = co_await ui.jsFunctionSender<int>("benchmark.next")(i) == i + 1 && right;
    } catch (const std::exception& error) {
        std::cerr << "A call to the page failed: " << error.what() << '\n';
        right = false;
    }
    ui.jsFunction("benchmark.called")(right);
}
}  // namespace

int main(int argc, char** argv) {
    int rounds = 5;
    if (argc > 1) {
        const std::string_view given{argv[1]};
        if (std::from_chars(given.data(), given.data() + given.size(), rounds).ec != std::errc{} || rounds < 1) {
            std::cerr << "Usage: " << argv[0] << " [<rounds>]\n";
            return 2;
        }
    }
    // The page and the file of 1 MiB it reads are the document root.
    const webfront::test::TemporaryDirectory root;
    std::filesystem::copy_file("application-unit-benchmark.html", root.path() / "application-unit-benchmark.html");
    std::ofstream(root.path() / "large.bin", std::ios::binary) << std::string(1024 * 1024, 'x');
    bool reported = false;
    App  app(webfront::WebFrontConfig{.documentRoot = root.path()});
    app.cppFunction("benchmark.rounds", [rounds] {
        return rounds;
    });
    app.cppFunction("benchmark.processor", [] {
        return processorTime();
    });
    app.cppFunction("benchmark.text", [](std::string value) {
        return value;
    });
    app.cppFunction("benchmark.names", [](std::vector<std::string> names) {
        return names;
    });
    app.cppFunction("benchmark.numbers", [](std::vector<double> numbers) {
        return numbers;
    });
    app.cppFunction("benchmark.callPage", [&app](App::UI ui, int count) {
        app.spawn(callPage(ui, count));
    });
    app.cppFunction("benchmark.report", [&reported](std::string report) {
        reported = report.starts_with('{');
        std::cout << report << std::endl;
    });
    app.show("application-unit-benchmark.html");
    return reported ? EXIT_SUCCESS : EXIT_FAILURE;
}
