// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-23
//
// WebFront — tests/driver
// Role: Non-interactive wf driver: options, engine selection (CEF, WebView2, native) and the run of one wf command.
// Thread: ui-loop | Alloc: unrestricted
// LLM: test driver; usage errors are reported before an engine that needs a display starts

// The driver of the browser tests: runs one wf command of the developer environment without interaction, in an
// application that may add its own pages and C++ callbacks. webfront-wf (WebFrontWf.cpp) is the plain driver; the
// browser integration test (JasmineTest.cpp) adds the callbacks its specs call and checks what C++ observed.
//
// Several commands separated by `--then` run one after the other in the same page, as in a terminal, up to the first that fails:
// a journey pays for one start of the browser and of the environment (#966). The report is that of the last command run.
//
// Exit status: the command's own status; 64 usage; 70 bootstrap failure (archive missing, wrong integrity, incompatible
// protocol or API); 71 time limit of the driver, with the stage `wf test` reached when it ran; 72 the browser closed without
// a result; 73 the window did not close when the driver asked (the command's output and report are written first, with where
// the close got to and, on Windows, a memory dump); 74 the application did not shut down once its window had closed (the same,
// with the stacks of its threads on macOS).

#pragma once

#include "../unit/TemporaryDirectory.hpp"
#include "DriverDeadline.hpp"
#include "RequestLog.hpp"
#include "TerminationReport.hpp"
#include "TestFrontend.hpp"
#include <webfront/frontend/CloseTrace.hpp>
#include <webfront/system/SafePath.hpp>
#include <webfront/utils/Json.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef _WIN32
    #include <webfront/system/WindowsCompat.hpp>

    #include <dbghelp.h>
    #include <windows.h>
    #pragma comment(lib, "dbghelp.lib")
#elif defined(__APPLE__)
    #include <unistd.h>
#endif

namespace webfront::testdriver {

// Browser tests switch environment revisions at identical URLs. Never share WebView2's
// persistent HTTP/module cache or background browser process between those cases.
struct DriverWebView2Options {
    static frontend::WebView2Options get() {
#ifdef _MSC_VER
        // Read in UTF-16: a profile under a temporary directory may hold characters that the ANSI code page cannot
        // represent, which the narrow environment would turn into '?' (#720).
        wchar_t*                                             raw    = nullptr;
        std::size_t                                          length = 0;
        const auto                                           status = _wdupenv_s(&raw, &length, L"WEBFRONT_TEST_WEBVIEW2_PROFILE");
        const std::unique_ptr<wchar_t, decltype(&std::free)> profile(raw, std::free);
        if (status != 0)
            throw std::runtime_error("Cannot read the WebView2 test profile");
        return get(profile.get());
#else
        return get(std::getenv("WEBFRONT_TEST_WEBVIEW2_PROFILE"));
#endif
    }
    static frontend::WebView2Options get(const char* profile) {
        return withProfile(profile);
    }
    static frontend::WebView2Options get(const wchar_t* profile) {
        return withProfile(profile);
    }

private:
    template <typename Character>
    static frontend::WebView2Options withProfile(const Character* profile) {
        frontend::WebView2Options options;
        options.visible = visibleWindows;
        if (profile && *profile)
            options.userDataFolder = std::filesystem::path(profile);
        return options;
    }
};

// CEF's default profile is beside the executable, independent of the HTTP port. Each driver process/session
// uses its own profile so Chromium cannot forward an invocation into another test's browser singleton.
struct DriverCEFFrontend : frontend::CEFFrontend {
    static void initialize() {
        webfront::detail::ensureFrontendInitialized<frontend::CEFFrontend>();
    }
    static void open(std::string_view port, std::string_view page) {
        open("127.0.0.1", port, page, {});
    }
    static void open(std::string_view address, std::string_view port, std::string_view page, const ContentPolicy& policy = {}) {
        open(address, port, page, policy, {}, {});
    }
    static void open(std::string_view     address,
                     std::string_view     port,
                     std::string_view     page,
                     const ContentPolicy& policy,
                     const WindowOptions& window,
                     const ViewLaunch&    launch) {
#if defined(WEBFRONT_EMBED_CEF) && defined(__linux__)
        const auto* profile = std::getenv("WEBFRONT_TEST_CEF_PROFILE");
        if (!profile || !*profile)
            throw std::runtime_error("CEF test driver requires an isolated WEBFRONT_TEST_CEF_PROFILE");
        const auto url = frontend::detail::applicationUrl(address, port, page, launch.origin);
        cef::detail::openWindow(url, webfront::detail::BoundContentPolicy{url, policy}, nullptr, std::filesystem::path(profile), window, false, launch);
#else
        frontend::CEFFrontend::open(address, port, page, policy, window, launch);
#endif
    }
};

template <typename Frontend>
using DriverFrontend = std::conditional_t<std::is_same_v<Frontend, frontend::WebView2Frontend>,
                                          frontend::WebView2FrontendWithOptions<DriverWebView2Options>,
                                          std::conditional_t<std::is_same_v<Frontend, frontend::WKWebViewFrontend>,
                                                             TestFrontend<Frontend>,
                                                             std::conditional_t<std::is_same_v<Frontend, frontend::CEFFrontend>, DriverCEFFrontend, Frontend>>>;
using namespace std::chrono_literals;

inline constexpr int usageStatus     = 64;
inline constexpr int bootstrapStatus = 70;
inline constexpr int timeoutStatus   = 71;
inline constexpr int noResultStatus  = 72;
inline constexpr int windowStatus    = 73;
inline constexpr int shutdownStatus  = 74;

struct Options {
    std::filesystem::path                project;
    std::optional<std::filesystem::path> environment;
    std::optional<std::string>           integrity;
    std::optional<std::filesystem::path> registryDirectory;
    std::string                          manifestDirectory;
    std::optional<std::filesystem::path> report;
    std::optional<std::filesystem::path> inputs;
    std::optional<std::filesystem::path> outputDirectory;
    std::chrono::seconds                 timeout{600};
    std::optional<std::chrono::seconds>  commandTimeout;
    std::vector<std::string>             command;
};

struct UsageError : std::invalid_argument {
    using std::invalid_argument::invalid_argument;
};

/// What main checks on the file system before an engine that needs a display starts: a missing project is a usage error,
/// whatever the display (#628). parse() itself reads arguments only, so that it can be tested without a directory.
inline void requireProject(const Options& options) {
    if (!std::filesystem::is_directory(options.project))
        throw UsageError("Project directory not found: " + options.project.string());
}

/// The commands of the line: split at each `--then`.
inline std::vector<std::vector<std::string>> splitCommands(const std::vector<std::string>& words) {
    std::vector<std::vector<std::string>> commands(1);
    for (const auto& word : words) {
        if (word == "--then")
            commands.emplace_back();
        else
            commands.back().push_back(word);
    }
    return commands;
}

inline Options parse(int argc, char** argv) {
    Options                        options;
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto& argument = arguments[i];
        const auto  value    = [&]() -> const std::string& {
            if (++i == arguments.size())
                throw UsageError(argument + " expects a value");
            return arguments[i];
        };
        if (argument == "--") {
            options.command.assign(arguments.begin() + static_cast<std::ptrdiff_t>(i) + 1, arguments.end());
            break;
        }
        if (argument == "--project")
            options.project = value();
        else if (argument == "--environment")
            options.environment = value();
        else if (argument == "--integrity")
            options.integrity = value();
        else if (argument == "--registry-dir")
            options.registryDirectory = value();
        else if (argument == "--manifest-dir")
            options.manifestDirectory = value();
        else if (argument == "--report")
            options.report = value();
        else if (argument == "--inputs")
            options.inputs = value();
        else if (argument == "--output-dir")
            options.outputDirectory = value();
        else if (argument == "--timeout" || argument == "--command-timeout") {
            const auto& seconds     = value();
            long        parsed      = 0;
            const auto [end, error] = std::from_chars(seconds.data(), seconds.data() + seconds.size(), parsed);
            if (error != std::errc{} || end != seconds.data() + seconds.size() || parsed < 1)
                throw UsageError(argument + " expects whole seconds");
            if (argument == "--command-timeout")
                options.commandTimeout = std::chrono::seconds(parsed);
            else
                options.timeout = std::chrono::seconds(parsed);
        } else if (argument.starts_with("--"))
            throw UsageError("Unknown option " + argument);
        else {
            options.command.assign(arguments.begin() + static_cast<std::ptrdiff_t>(i), arguments.end());
            break;
        }
    }
    if (options.project.empty())
        throw UsageError("--project is required");
    if (!options.manifestDirectory.empty()) {
        try {
            fs::safeRelativePath(options.manifestDirectory);
        } catch (const std::invalid_argument&) {
            throw UsageError("--manifest-dir expects a relative '/'-separated directory without '..'");
        }
    }
    if (std::ranges::any_of(splitCommands(options.command), &std::vector<std::string>::empty))
        throw UsageError("A wf command is required");
    if (options.environment == "sources" && !options.integrity) {
#ifdef WEBFRONT_SOURCES_ENVIRONMENT
        // Its integrity is in the provision.json written beside it, which run() reads.
        options.environment = std::filesystem::path(WEBFRONT_SOURCES_ENVIRONMENT) / "environment.tgz";
        return options;
#else
        throw UsageError("This driver was built without the path of the environment of the sources");
#endif
    }
    if (options.environment.has_value() != options.integrity.has_value())
        throw UsageError("--environment and --integrity go together");
#if defined(WEBFRONT_BOOTSTRAP_ARCHIVE) && defined(WEBFRONT_BOOTSTRAP_INTEGRITY)
    if (!options.environment) {
        options.environment = WEBFRONT_BOOTSTRAP_ARCHIVE;
        options.integrity   = WEBFRONT_BOOTSTRAP_INTEGRITY;
    }
#endif
    if (!options.environment)
        throw UsageError("Pass --environment and --integrity: no bootstrap archive was provisioned at build time");
    return options;
}

/// The integrity that the build of an environment wrote beside its archive.
inline std::string provisionedIntegrity(const std::filesystem::path& archive) {
    std::ostringstream text;  // not istreambuf_iterator, in which GCC 13 sees a null pointer once it is inlined
    text << std::ifstream(archive.parent_path() / "provision.json", std::ios::binary).rdbuf();
    const std::string content = text.str();
    std::string       integrity;
    json::Reader      reader{content};
    reader.object([&](const std::string& key) {
        if (key == "integrity")
            integrity = reader.string();
        else
            reader.skipValue();
    });
    return integrity;
}

// Where DriverFS finds what it serves: a filesystem provider is built from the project directory alone, and this process
// runs a single application.
struct Sources {
    std::filesystem::path                archive;
    std::optional<std::filesystem::path> registry;
};
inline Sources& sources() {
    static Sources instance;
    return instance;
}

/// Serves the environment archive and the optional local registry under /driver/, from outside the project.
class DriverFS {
public:
    explicit DriverFS(const std::filesystem::path&) { }

    std::optional<webfront::fs::File> open(std::filesystem::path path) const {
        const auto relative = path.relative_path().generic_string();
        if (relative == "driver/environment.tgz")
            return read(sources().archive);
        // The starters the environment pins sit next to its archive: plain file names only.
        constexpr std::string_view driverPrefix = "driver/";
        if (relative.starts_with(driverPrefix)) {
            const std::filesystem::path name = relative.substr(driverPrefix.size());
            if (name.extension() == ".tgz" && name == name.filename() && name.string().find("..") == std::string::npos)
                return read(sources().archive.parent_path() / name);
        }
        constexpr std::string_view prefix = "driver/registry/";
        if (sources().registry && relative.starts_with(prefix)) {
            try {
                return read(webfront::developer::projectPath(*sources().registry, std::string_view(relative).substr(prefix.size())));
            } catch (const std::exception&) { }
        }
        return {};
    }

private:
    static std::optional<webfront::fs::File> read(const std::filesystem::path& file) {
        std::ifstream stream(file, std::ios::binary);
        if (stream && std::filesystem::is_regular_file(file))
            return webfront::fs::File{std::move(stream)};
        return {};
    }
};

// What the page reports: the command's result, or the reason the environment could not start.
class Outcome {
public:
    void result(int exitCode, std::string json) {
        finish([&] {
            status     = exitCode;
            resultJson = std::move(json);
            hasResult  = true;
        });
    }
    void bootstrapFailed(std::string message) {
        finish([&] {
            status  = bootstrapStatus;
            failure = std::move(message);
        });
    }
    // The stage that `wf test` reached, which the driver's page reads from the runner frame: named if the driver's limit
    // elapses during the run, which ends it before `wf test` can report its own stage (#730).
    void stage(std::string text) {
        std::scoped_lock lock{mutex};
        if (!done)
            testStage = std::move(text);
    }
    void timedOut() {
        finish([&] {
            status  = timeoutStatus;
            failure = "The time limit of the driver elapsed";
            if (!testStage.empty())
                failure += " (wf test " + testStage + ")";
        });
    }
    bool finished() const {
        std::scoped_lock lock{mutex};
        return done;
    }
    template <typename Function>
    void inspect(Function&& function) const {
        std::scoped_lock lock{mutex};
        function(done, status, hasResult, resultJson, failure);
    }
    bool wait(std::chrono::seconds limit) {
        std::unique_lock lock{mutex};
        return changed.wait_for(lock, limit, [this] {
            return done;
        });
    }

private:
    template <typename Function>
    void finish(Function&& function) {
        {
            std::scoped_lock lock{mutex};
            if (done)
                return;  // the first outcome wins
            function();
            done = true;
        }
        changed.notify_all();
    }

    mutable std::mutex      mutex;
    std::condition_variable changed;
    bool                    done      = false;
    bool                    hasResult = false;
    int                     status    = noResultStatus;
    std::string             resultJson;
    std::string             failure;
    std::string             testStage;
};

// Waits for the environment, runs the command and reports to C++; C++ closes the window when the page says it is done.
inline constexpr auto driverScript = R"JS(
(async () => {
    const report = (name, ...args) => webFront.cppFunction(name)(...args);
    const stop = () => report('wf.finished').catch(() => window.close());
    // The stages that the wf test runner posts to this page, kept by C++ for a run that the driver's limit ends (#730):
    // the last stage, the specs finished, and the spec in progress or the suite whose hook runs between specs.
    const watchStages = frame => {
        let specs = 0;
        addEventListener('message', ({source, origin, data}) => {
            const message = data?.webfrontTest;
            if (source !== frame.contentWindow || origin !== location.origin || !message) return;
            if (message.type === 'spec' && message.status !== 'excluded') ++specs;
            if (message.type !== 'stage' || typeof message.stage !== 'string') return;
            const clip = value => typeof value === 'string' ? value.slice(0, 256) : '';
            let text = `stage: ${clip(message.stage)}, ${specs} spec${specs === 1 ? '' : 's'} done`;
            if (message.stage === 'specs running' && clip(message.spec)) text += `, in ${clip(message.spec)}`;
            else if (message.stage === 'between specs' && clip(message.suite)) text += `, in suite ${clip(message.suite)}`;
            report('wf.stage', text).catch(() => {});
        });
    };
    // Tests that own a DOM must stay in the viewport, including the nested wf test runner.
    const createFrame = () => {
        const frame = document.createElement('iframe');
        frame.title = 'WebFront tests';
        frame.style.cssText = 'position:fixed;inset:0;width:100%;height:100%;border:0;z-index:2147483647;background:white';
        watchStages(frame);
        return frame;
    };
    try {
        await webFront.ready;
        // Observe the bootstrap status rather than polling the DOM every 50 ms.
        await new Promise((resolve, reject) => {
            const observer = new MutationObserver(check);
            function check() {
                const text = document.getElementById('status')?.textContent ?? '';
                if (text.startsWith('Bootstrap failed:')) { observer.disconnect(); reject(new Error(text)); }
                else if (text.startsWith('Developer environment ready.')) { observer.disconnect(); resolve(); }
            }
            observer.observe(document.documentElement, {subtree: true, childList: true, characterData: true});
            check();
        });
        const config = JSON.parse(await report('webfront.developer.config'));
        const environment = await (await fetch('/webfront/developer/environment/environment.json')).json();
        const runtime = await import(`/webfront/developer/environment/${environment.entry}`);
        if (typeof runtime.runNonInteractive !== 'function')
            throw Object.assign(new Error('Bootstrap failed: this developer environment has no non-interactive mode'), {bootstrap: true});
        config.starters = Object.fromEntries(Object.entries(environment.starters ?? {}).map(([name, value]) =>
            [name, {url: new URL(value.archive, new URL(config.environment, location.href)).href, integrity: value.integrity}]));
        const commands = JSON.parse(await report('wf.arguments'));
        // For a build: the files of the project the commands read (--inputs), so that it runs them again when one changes,
        // and what they generate written out of the project (--output-dir). The cache that wf manages is neither.
        const managed = path => path.startsWith('.webfront/');
        const [records, redirects] = await report('wf.buildOptions');
        const inputs = new Set();
        const mark = 'output:';
        const intercepted = {
            read: call => async (path, ...rest) => {
                const bytes = await call(path, ...rest);
                if (!managed(path)) inputs.add(path);
                return bytes;
            },
            begin: call => async (path, ...rest) => managed(path) ? call(path, ...rest) : mark + await report('wf.output.begin', path, ...rest)};
        intercepted.beginNew = intercepted.begin;
        for (const step of ['write', 'commit', 'abort'])
            intercepted[step] = call => (id, ...rest) => id.startsWith(mark) ? report(`wf.output.${step}`, id.slice(mark.length), ...rest) : call(id, ...rest);
        const bridge = !records && !redirects ? webFront : Object.create(webFront, {cppFunction: {value: name => {
            const call = webFront.cppFunction(name);
            const step = name.replace(/^webfront\.developer\./, '');
            return step !== name && Object.hasOwn(intercepted, step) && (redirects || step === 'read') ? intercepted[step](call) : call;
        }}});
        for (const [index, argv] of commands.entries()) {
            let status, result;
            await report('wf.commandStarted', argv[0]);
            await runtime.runNonInteractive(argv, {bridge, config, createFrame, preview: document.getElementById('preview'),
                signal: new AbortController().signal, write: () => {}, onExit: () => {},
                reporter: json => { status = JSON.parse(json).exitCode; result = json; }});
            if (status !== 0 || index === commands.length - 1) {
                if (records) await report('wf.inputs', [...inputs].sort().join('\n'));
                await report('wf.result', status, result);
                break;
            }
            await report('wf.step', result);
        }
    } catch (error) {
        await report('wf.bootstrapFailed', String(error?.message ?? error)).catch(() => {});
    } finally { stop(); }
})();
)JS";

// Asks the window to close until show() returns (`shown`). requestClose() reaches nothing before the window exists or
// once it closed, and keeps no request, so it is repeated, as UIThread::stop() does (docs/HOST_INTEGRATION.md). The
// request is native: it does not depend on the page, which a spec may block. False when the window outlives `patience`.
template <typename RequestClose>
bool closeUntilShown(std::stop_token shown, RequestClose requestClose, std::chrono::steady_clock::duration patience) {
    std::mutex                  mutex;
    std::condition_variable_any wake;
    std::unique_lock            lock{mutex};
    const auto                  limit = std::chrono::steady_clock::now() + patience;
    do {
        requestClose();
        wake.wait_for(lock, shown, 10ms, [] {
            return false;
        });
        if (shown.stop_requested())
            return true;
    } while (std::chrono::steady_clock::now() < limit);
    return false;
}

/// The close requests of a driver: how many were made, and how many the frontend handed to its interface loop.
struct CloseAttempts {
    unsigned requests{0};
    unsigned accepted{0};
    bool     lastAccepted{false};

    bool note(bool handed) noexcept {
        ++requests;
        accepted           += handed ? 1U : 0U;
        return lastAccepted = handed;
    }
};

/// What the driver says when its window outlives its patience (#888): whether the command had ended, what the close
/// requests answered and the stages the frontend reached (`frontend::detail::CloseTrace`, which only WebView2 notes).
inline std::string closeFailureReport(bool                 hasResult,
                                      int                  status,
                                      std::string_view     failure,
                                      const CloseAttempts& attempts,
                                      std::chrono::seconds patience,
                                      std::string_view     stages) {
    std::string text = "The browser window did not close within " + std::to_string(patience.count()) + " s of the driver's request (exit status "
                       + std::to_string(windowStatus) + ")\n";
    if (hasResult)
        text += "The command had ended with status " + std::to_string(status) + "\n";
    else
        text += "The command had no result" + (failure.empty() ? std::string{} : ": " + std::string(failure)) + "\n";
    text += "Close requests: " + std::to_string(attempts.requests) + ", handed to the interface loop: " + std::to_string(attempts.accepted) + ", the last one "
            + (attempts.lastAccepted ? "handed" : "refused (no interface loop)") + "\n";
    return text + "Close stages of the window, from the first request:\n" + std::string(stages);
}

/// How long the application may take to end its tasks once its window closed: far beyond what a loaded machine needs, and
/// within the limit CTest gives a case, which would end the process without a word.
inline constexpr std::chrono::seconds shutdownPatience{20};

/// Whether `done` was requested before `patience` elapsed.
inline bool endedWithin(std::stop_token done, std::chrono::steady_clock::duration patience) {
    std::mutex                  mutex;
    std::condition_variable_any wake;
    std::unique_lock            lock{mutex};
    wake.wait_for(lock, done, patience, [] {
        return false;
    });
    return done.stop_requested();
}

/// What is known when the application did not shut down: the command's result, which is not lost with the process.
inline std::string shutdownFailureReport(bool hasResult, int status, std::string_view failure, std::chrono::seconds waited) {
    return "The application did not shut down within " + std::to_string(waited.count()) + " s of the end of its window (status "
           + std::to_string(shutdownStatus) + "): a task of the server is still running or waiting\n"
           + (hasResult ? "The command had ended with status " + std::to_string(status) + "\n"
                        : "The command had no result" + (failure.empty() ? std::string{} : ": " + std::string(failure)) + "\n");
}

/// A dump of the threads of this process, for a failure that cannot be reproduced on demand. On Windows it goes to the
/// directory the build gave the driver (`WEBFRONT_DRIVER_DUMP_DIRECTORY`, which CI retains) and what was done is returned; on
/// macOS the stacks themselves are, as `sample` prints them. Empty where the system or the build gives no way to.
inline std::string dumpProcess() {
#if defined(_WIN32) && defined(WEBFRONT_DRIVER_DUMP_DIRECTORY)
    std::error_code             error;
    const std::filesystem::path directory{WEBFRONT_DRIVER_DUMP_DIRECTORY};
    std::filesystem::create_directories(directory, error);
    const auto path = directory / ("wf-window-" + std::to_string(GetCurrentProcessId()) + ".dmp");
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return "No dump: cannot create " + path.string();
    const auto kind    = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithHandleData);
    const auto written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, kind, nullptr, nullptr, nullptr);
    CloseHandle(file);
    return written ? "Dump written to " + path.string() : "No dump: MiniDumpWriteDump failed for " + path.string();
#elif defined(__APPLE__)
    const auto command = "/usr/bin/sample " + std::to_string(::getpid()) + " 1 -mayDie 2>&1";
    auto*      sample  = ::popen(command.c_str(), "r");
    if (!sample)
        return "No stacks: cannot start sample";
    std::string text;
    for (std::array<char, 4096> part{}; const auto read = std::fread(part.data(), 1, part.size(), sample);)
        text.append(part.data(), read);
    ::pclose(sample);
    return text.substr(0, text.find("Binary Images:"));
#else
    return {};
#endif
}

inline std::string jsonArray(const std::vector<std::string>& items) {
    std::string json = "[";
    for (const auto& item : items)
        json += (json.size() > 1 ? "," : "") + webfront::json::quote(item);
    return json + "]";
}

inline std::string jsonArrays(const std::vector<std::vector<std::string>>& commands) {
    std::string json = "[";
    for (const auto& command : commands)
        json += (json.size() > 1 ? "," : "") + jsonArray(command);
    return json + "]";
}

inline void writeReport(const Options& options, const std::string& json) {
    if (!options.report)
        return;
    std::ofstream file(*options.report, std::ios::binary | std::ios::trunc);
    file << json << '\n';
    if (!file)
        throw std::runtime_error("Cannot write the report " + options.report->string());
}

// Prints what the command wrote: the "output" member of the result.
inline void printOutput(const std::string& json) {
    webfront::json::Reader reader{json};
    reader.object([&](const std::string& key) {
        if (key == "output")
            std::cout << reader.string() << std::endl;
        else
            reader.skipValue();
    });
}

/// Where the engine proves its views, only the driver's own writes the files a build asked for, as for those of the project.
template <typename Frontend, typename UI>
void requireDriverPage(UI& ui) {
    if (frontend::providesViewProof<Frontend>() && !ui.isLocalClient())
        throw std::runtime_error("The driver writes its files for its own page only");
}

/// An application that adds nothing to the driver: no page, no callback, the status of the command.
struct PlainSetup {
    struct Pages {
        explicit Pages(const std::filesystem::path&) { }
        std::optional<webfront::fs::File> open(std::filesystem::path) const {
            return {};
        }
    };
    template <typename App>
    void configure(App&) { }
    int  finish(int status) {
        return status;
    }
};

/// Runs `options.command` in an application made of the driver and of `Setup`: `Setup::Pages` is a filesystem provider
/// built from the project directory, `configure(app)` registers callbacks before the page opens, and `finish(status)`
/// returns the process status once the application is shut down (the command's status, unless the specs also demand
/// what C++ observed).
template <typename Frontend, typename Setup = PlainSetup>
int run(const Options& options, Setup&& setup = {}) {
    using Configuration = std::remove_reference_t<Setup>;
    using App           = typename decltype([] {
        if constexpr (requires { typename Configuration::Application; })
            return std::type_identity<typename Configuration::Application>{};
        else
            return std::type_identity<webfront::BasicDeveloperApp<DriverFrontend<Frontend>, DriverFS, typename Configuration::Pages>>{};
    }())::type;
    static_assert(frontend::CanRequestClose<DriverFrontend<Frontend>>, "The driver closes its window with requestClose()");
    if (!std::filesystem::is_regular_file(*options.environment)) {
        std::cerr << "Bootstrap environment archive not found: " << *options.environment << '\n';
        if (!options.integrity)
            std::cerr << "Build it from the sources first: ctest --test-dir <build> -R '^SelfBuild$'\n";
        return bootstrapStatus;
    }
    if (!std::filesystem::is_directory(options.project)) {
        std::cerr << "Project directory not found: " << options.project << '\n';
        return usageStatus;
    }
    sources() = {std::filesystem::canonical(*options.environment), options.registryDirectory};
    if (sources().registry)
        sources().registry = std::filesystem::canonical(*sources().registry);

    const auto integrity = options.integrity ? *options.integrity : provisionedIntegrity(*options.environment);

    const auto started = std::chrono::steady_clock::now();
    const auto phase   = [&](std::string_view name) {
        std::cout << "driver " << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count() << "ms " << name << std::endl;
    };
    DriverDeadline           deadlines{options.timeout};
    Outcome                  outcome;
    webfront::WebFrontConfig config{.port = "0", .remoteFileTransport = webfront::RemoteFileTransport::loopbackAttested};
    if constexpr (requires { setup.configureApplication(config); })
        setup.configureApplication(config);
    App         app{options.project, std::move(config)};
    const auto  commands        = splitCommands(options.command);
    std::size_t commandsStarted = 0;
    app.cppFunction("wf.commandStarted", [&](std::string name) {
        if (commandsStarted++ == commands.size())
            throw std::runtime_error("More commands started than the driver was given");
        if (options.commandTimeout)
            deadlines.beginCase(*options.commandTimeout);
        phase("begin command " + name);
    });
    app.cppFunction("wf.arguments", [arguments = jsonArrays(commands)] {
        return arguments;
    });
    app.cppFunction("wf.buildOptions", [chosen = std::tuple{options.inputs.has_value(), options.outputDirectory.has_value()}] {
        return chosen;
    });
    // What the commands generate, when it goes to a directory of the build instead of the project.
    if (options.outputDirectory) {
        std::filesystem::create_directories(*options.outputDirectory);
        const auto output = std::make_shared<webfront::developer::Store>(std::filesystem::canonical(*options.outputDirectory));
        using Caller      = typename App::UI;
        app.cppFunction("wf.output.begin", [output](Caller ui, std::string path, bool directory) {
            requireDriverPage<Frontend>(ui);
            return output->beginReplacing(std::move(path), directory);
        });
        app.cppFunction("wf.output.write", [output](Caller ui, std::string id, std::string path, std::uint64_t offset, std::vector<std::uint8_t> bytes) {
            requireDriverPage<Frontend>(ui);
            output->write(std::move(id), std::move(path), offset, std::move(bytes));
        });
        app.cppFunction("wf.output.commit", [output](Caller ui, std::string id) {
            requireDriverPage<Frontend>(ui);
            output->commit(std::move(id));
        });
        app.cppFunction("wf.output.abort", [output](Caller ui, std::string id) {
            requireDriverPage<Frontend>(ui);
            output->abort(std::move(id));
        });
    }
    app.cppFunction("wf.inputs", [&options](typename App::UI ui, std::string paths) {
        requireDriverPage<Frontend>(ui);
        std::ofstream file(options.inputs.value(), std::ios::binary | std::ios::trunc);
        file << paths << '\n';
        if (!file.flush())
            throw std::runtime_error("Cannot write the list of inputs " + options.inputs->string());
    });
    // The output of a command that another follows; the last one's is printed once the window closed.
    app.cppFunction("wf.step", [](std::string json) {
        printOutput(json);
    });
    app.cppFunction("wf.result", [&outcome](double exitCode, std::string json) {
        outcome.result(static_cast<int>(exitCode), std::move(json));
    });
    app.cppFunction("wf.bootstrapFailed", [&outcome](std::string message) {
        outcome.bootstrapFailed(std::move(message));
    });
    // A JavaScript function the bindings journey declares as expected of the page (#774); never called.
    app.template expectJsFunction<double(std::string)>("wfExpected.report");
    app.cppFunction("wf.progress", [](std::string message) {
        std::cout << "wf spec: " << message << std::endl;
    });
    app.cppFunction("wf.stage", [&outcome](std::string text) {
        outcome.stage(std::move(text));
    });
    app.cppFunction("wf.finished", [&deadlines] {
        deadlines.finish();
    });
    setup.configure(app);
    app.bootstrap("developer",
                  {.environment       = "/driver/environment.tgz",
                   .integrity         = integrity,
                   .registry          = options.registryDirectory ? std::optional<std::string>{"/driver/registry/"} : std::nullopt,
                   .manifestDirectory = options.manifestDirectory});

    // Handlers run one at a time on the server thread. Commands and wf test create their own connected frames: the
    // driver's script goes to the native page only.
    auto subscription = app.subscribeUIStarted([injected = false](typename App::UI ui) mutable {
        if (!std::exchange(injected, true))
            ui.addScript(driverScript);
    });
    // Ends the process on a step that may never return: what is known is said, and kept, from here before that.
    const auto abandon = [&](int status, const std::function<std::string(bool, int, const std::string&)>& describe) {
        int         commandStatus = noResultStatus;
        bool        hasResult     = false;
        std::string json, failure;
        outcome.inspect([&](bool, int code, bool result, const std::string& resultJson, const std::string& reason) {
            commandStatus = code;
            hasResult     = result;
            json          = resultJson;
            failure       = reason;
        });
        std::cerr << describe(hasResult, commandStatus, failure);
        if (hasResult) {
            try {
                printOutput(json);
                writeReport(options, json);
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
            }
        }
        if (const auto dump = dumpProcess(); !dump.empty())
            std::cerr << dump << '\n';
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(status);
    };
    // Closes the window when the page is done or a time limit elapses; ends the process if the window does not follow.
    std::jthread closer([&](std::stop_token shown) {
        if (deadlines.expired(shown))
            outcome.timedOut();
        else if (shown.stop_requested())
            return;  // the window closed by itself
        CloseAttempts attempts;
        const auto    asked = std::chrono::steady_clock::now();
        if (closeUntilShown(
                shown,
                [&] {
                    return attempts.note(app.requestClose());
                },
                10s))
            return;
        abandon(windowStatus, [&](bool hasResult, int status, const std::string& failure) {
            return closeFailureReport(hasResult, status, failure, attempts, 10s, webfront::frontend::detail::closeTrace().describe(asked));
        });
    });
    phase("begin browser");
    app.show();
    phase("end browser / begin shutdown");
    closer.request_stop();
    closer.join();  // no requestClose() may still run when shutdown() starts
    {
        std::jthread watch([&](std::stop_token done) {
            if (!endedWithin(done, shutdownPatience))
                abandon(shutdownStatus, [](bool hasResult, int status, const std::string& failure) {
                    return shutdownFailureReport(hasResult, status, failure, shutdownPatience);
                });
        });
        app.shutdown();
    }
    phase("end shutdown");

    int         status    = noResultStatus;
    bool        hasResult = false;
    std::string json, failure;
    outcome.inspect([&](bool, int code, bool result, const std::string& resultJson, const std::string& reason) {
        status    = code;
        hasResult = result;
        json      = resultJson;
        failure   = reason;
    });
    if (hasResult) {
        printOutput(json);
        writeReport(options, json);
    } else if (status == bootstrapStatus || status == timeoutStatus)
        std::cerr << failure << '\n';
    else
        std::cerr << "The browser closed before the command reported a result\n";
    return setup.finish(status);
}

/// The entry point of a driver: CEF child processes dispatch first, then the arguments are read and the command runs.
template <typename Frontend, typename Setup = PlainSetup>
int main(int argc, char** argv, std::string_view program, Setup&& setup = {}) {
    try {
        // A usage error needs no display: the arguments are checked before an engine that requires one starts (#628). CEF child
        // processes must instead dispatch before interpreting application arguments or creating files.
        if constexpr (!std::is_same_v<Frontend, frontend::CEFFrontend>)
            requireProject(parse(argc, argv));
        webfront::detail::ensureFrontendInitialized<Frontend>();
        [[maybe_unused]] const auto requestLog = logRequests();
#if defined(WEBFRONT_EMBED_CEF) && defined(__linux__)
        std::optional<webfront::test::TemporaryDirectory> temporaryProfile;
        if constexpr (std::is_same_v<Frontend, frontend::CEFFrontend>) {
            if (!std::getenv("WEBFRONT_TEST_CEF_PROFILE")) {
                temporaryProfile.emplace();
                ::setenv("WEBFRONT_TEST_CEF_PROFILE", temporaryProfile->path().c_str(), 1);
            }
        }
#endif
        return run<Frontend>(parse(argc, argv), std::forward<Setup>(setup));
    } catch (const UsageError& error) {
        std::cerr << program << ": " << error.what() << "\nUsage: " << program
                  << " --project <dir> [--environment <archive> --integrity <sha512-...> | --environment sources] "
                  << "[--registry-dir <dir>] [--manifest-dir <dir>] [--report <file>] [--inputs <file>] [--output-dir <dir>] [--timeout <seconds>] "
                     "[--command-timeout <seconds>] [--] <wf command> "
                     "[arguments...] [--then <wf command> [arguments...]]...\n";
        return usageStatus;
    } catch (const std::exception& error) {
        std::cerr << program << ": " << error.what() << '\n';
        return bootstrapStatus;
    }
}
}  // namespace webfront::testdriver
