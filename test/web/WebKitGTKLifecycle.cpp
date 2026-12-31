// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-19
//
// WebFront — tests/web
// Role: Lifecycle cases of the WebKitGTK frontend: display, sandbox, repeated show and failure diagnostics.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Linux only; each case expects a precise diagnostic

#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <thread>

#include <dlfcn.h>

#if defined(GTK_MAJOR_VERSION) || defined(G_TYPE_OBJECT) || defined(Bool) || defined(None) || defined(signals)
    #error WebFront.hpp must not expose GTK, GLib or X11 macros
#endif

namespace {
using Frontend = webfront::frontend::WebKitGTKFrontend;
using TestFS   = webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>;
using App      = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, Frontend>;
namespace gtk  = webfront::frontend::detail::webkitgtk;

void expectFailure(auto&& operation, std::string_view diagnostic) {
    try {
        operation();
    } catch (const std::exception& error) {
        if (std::string_view(error.what()).find(diagnostic) != std::string_view::npos)
            return;
        throw;
    }
    throw std::runtime_error("Expected WebKitGTK failure was not reported");
}

void noDisplay() {
    unsetenv("DISPLAY");
    unsetenv("WAYLAND_DISPLAY");
    expectFailure([] { Frontend::initialize(); }, "display");
    expectFailure([] { Frontend::initialize(); }, "display");  // GTK answers the second time that it is initialized
    // One application type (#1359): constructed without a session, refused its window, and serving all the same.
    App app{
        webfront::WebFrontConfig{.port = "0", .deferFrontend = true}
    };
    expectFailure([&] { app.show("no-bridge.html"); }, "display");
    std::promise<void> served;
    std::jthread       server([&] { app.run(); });
    const bool         posted  = app.post([&] { served.set_value(); });
    const bool         serving = posted && served.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    app.stop();
    if (!serving)
        throw std::runtime_error("The application does not serve without its window");
}

void sandboxEnvironment() {
    setenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "0", 1);
    Frontend::initialize();
    {
        gtk::Session session(webfront::detail::BoundContentPolicy{});
        session.create();
        if (std::string_view(std::getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS")) != "0")
            throw std::runtime_error("Native context leaked its development sandbox opt-out");
    }
    unsetenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS");
    {
        gtk::Session session(webfront::detail::BoundContentPolicy{});
        session.create();
        if (std::getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS"))
            throw std::runtime_error("Native context did not restore an absent sandbox switch");
    }
}

void sandboxRecheck() {
    Frontend::initialize();
    setenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "0", 1);
    expectFailure([] { webfront::frontend::BasicWebKitGTKFrontend<gtk::SandboxMode::distribution>::initialize(); }, "cannot mix development and distribution");
    setenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "1", 1);
    setenv("WEBFRONT_REQUIRE_WEBKIT_SANDBOX", "1", 1);
    expectFailure([] { Frontend::initialize(); }, "requires the sandbox");
    expectFailure([] { Frontend::open("0", "index.html"); }, "requires the sandbox");
}

void workerThread() {
    std::exception_ptr failure;
    std::jthread       worker([&] {
        try {
            expectFailure([] { Frontend::initialize(); }, "main thread");
            expectFailure([] { Frontend::open("0", "index.html"); }, "main thread");
        } catch (...) {
            failure = std::current_exception();
        }
    });
    worker.join();
    if (failure)
        std::rethrow_exception(failure);
}

void repeatedShow() {
    for (const auto page : {"no-bridge.html", "no-bridge.html?early-close"}) {
        App app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show(page);
    }
}

void httpError() {
    App app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    expectFailure([&] { app.show("missing-webkitgtk-page.html"); }, "HTTP error");
}

struct CloseDuringLoop {
    gtk::Session& session;
    unsigned      timer       = 0;
    bool          fired       = false;
    bool          loopRunning = false;

    explicit CloseDuringLoop(gtk::Session& live) : session(live) {
        timer = session.a.timeoutAdd(1, closeWindow, this);
    }
    ~CloseDuringLoop() {
        if (timer)
            session.a.sourceRemove(timer);
    }
    static int closeWindow(void* data) noexcept {
        auto& probe = *static_cast<CloseDuringLoop*>(data);
        if (!probe.session.a.loopIsRunning(probe.session.loop))
            return 1;
        probe.timer       = 0;
        probe.fired       = true;
        probe.loopRunning = true;
        probe.session.a.windowClose(probe.session.window);
        return 0;
    }
    void verify() const {
        if (!fired || !loopRunning)
            throw std::runtime_error("Native closure did not run inside the active GTK loop");
        if (!session.closed)
            throw std::runtime_error("Native closure did not close the session");
    }
};

struct NativeClosingFrontend : Frontend {
    static void open(std::string_view port, std::string_view page) {
        open("127.0.0.1", port, page, {});
    }
    static void open(std::string_view address, std::string_view port, std::string_view page, const webfront::ContentPolicy& policy) {
        open(address, port, page, policy, webfront::WindowOptions{});
    }
    static void
    open(std::string_view address, std::string_view port, std::string_view page, const webfront::ContentPolicy& policy, const webfront::WindowOptions& window) {
        gtk::Session session(webfront::detail::BoundContentPolicy{webfront::frontend::detail::applicationUrl(address, port, ""), policy}, window);
        session.create();
        CloseDuringLoop probe(session);
        session.run(webfront::frontend::detail::applicationUrl(address, port, page));
        probe.verify();
    }
};

void nativeClose() {
    using NativeApp = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, NativeClosingFrontend>;
    NativeApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("no-bridge.html");
}

/// Runs a page of the test folder in a session configured by the scenario, for at most 45 seconds.
struct ScenarioFrontend : Frontend {
    static inline std::function<void(gtk::Session&)> configure;
    static inline std::function<bool(gtk::Session&)> finished;  // Polled; true closes the window.
    static void                                      open(std::string_view port, std::string_view page) {
        open("127.0.0.1", port, page, {});
    }
    static void open(std::string_view address, std::string_view port, std::string_view page, const webfront::ContentPolicy& policy) {
        open(address, port, page, policy, webfront::WindowOptions{});
    }
    static void
    open(std::string_view address, std::string_view port, std::string_view page, const webfront::ContentPolicy& policy, const webfront::WindowOptions& window) {
        gtk::Session session(webfront::detail::BoundContentPolicy{webfront::frontend::detail::applicationUrl(address, port, ""), policy}, window);
        session.create();
        configure(session);
        struct Poll {
            gtk::Session&                         session;
            std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
            unsigned                              timer    = 0;
            std::exception_ptr                    failure{};
        } poll{session};
        poll.timer = session.a.timeoutAdd(
            100,
            [](void* data) -> int {
                auto& probe = *static_cast<Poll*>(data);
                if (probe.session.closed) {
                    probe.timer = 0;  // Returning 0 removes the source: it must not be removed again.
                    return 0;
                }
                bool done = false;
                try {
                    done = finished(probe.session);
                } catch (...) {
                    probe.failure = std::current_exception();
                    done          = true;
                }
                if (done || std::chrono::steady_clock::now() >= probe.deadline) {
                    probe.timer = 0;
                    probe.session.close();
                    return 0;
                }
                return 1;
            },
            &poll);
        session.run(webfront::frontend::detail::applicationUrl(address, port, page));
        if (poll.timer)
            session.a.sourceRemove(poll.timer);
        if (poll.failure)
            std::rethrow_exception(poll.failure);
    }
};

using ScenarioApp = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, ScenarioFrontend>;

void pollFailure() {
    ScenarioFrontend::configure = [](gtk::Session&) { };
    ScenarioFrontend::finished  = [](gtk::Session&) -> bool { throw std::runtime_error("poll failure"); };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    expectFailure([&] { app.show("no-bridge.html"); }, "poll failure");
}

std::string readFile(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw std::runtime_error("Cannot open downloaded file: " + path.string());
    std::string            result;
    std::array<char, 4096> buffer;
    while (stream.read(buffer.data(), buffer.size()) || stream.gcount() != 0)
        result.append(buffer.data(), static_cast<std::size_t>(stream.gcount()));
    if (stream.bad())
        throw std::runtime_error("Cannot read downloaded file: " + path.string());
    return result;
}

void download() {
    const auto parent = std::filesystem::temp_directory_path() / ("webfront-download-" + std::to_string(getpid()));
    const auto folder = parent / "not" / "yet";  // The frontend creates the folder: WebKitGTK writes into an existing one only.
    std::filesystem::remove_all(parent);
    std::string destination;
    bool        done            = false;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        session.downloadDirectory = folder;
        session.downloadFinished  = [&](const std::string& path) {
            destination = path;
            done        = true;
        };
    };
    ScenarioFrontend::finished = [&](gtk::Session&) { return done; };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?download");
    if (!done)
        throw std::runtime_error("The download did not finish");
    // The suggested name "../webfront-download.txt" must never leave the download folder.
    if (std::filesystem::path(destination) != folder / "webfront-download.txt")
        throw std::runtime_error("Unexpected download destination: " + destination);
    if (readFile(destination) != "downloaded by WebFront")
        throw std::runtime_error("The downloaded file has the wrong content");
    std::filesystem::remove_all(parent);
}

/// Without a configured folder, the download lands in GLib's user download directory (user-dirs.dirs), not in an
/// XDG_DOWNLOAD_DIR environment variable, which nothing defines in a normal session.
void downloadUserDirectory() {
    const auto base = std::filesystem::temp_directory_path() / ("webfront-userdir-" + std::to_string(getpid()));
    std::filesystem::remove_all(base);
    const auto config = base / "config";
    const auto folder = base / "Telechargements";
    const auto decoy  = base / "decoy";
    std::filesystem::create_directories(config);
    std::filesystem::create_directories(folder);
    std::filesystem::create_directories(decoy);
    std::ofstream(config / "user-dirs.dirs") << "XDG_DOWNLOAD_DIR=\"" << folder.string() << "\"\n";
    // GLib reads the configuration once, at the first query: set it before any session exists.
    setenv("XDG_CONFIG_HOME", config.c_str(), 1);
    setenv("XDG_DOWNLOAD_DIR", decoy.c_str(), 1);
    std::string destination;
    bool        done            = false;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        session.downloadFinished = [&](const std::string& path) {
            destination = path;
            done        = true;
        };
    };
    ScenarioFrontend::finished = [&](gtk::Session&) { return done; };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?download");
    if (!done)
        throw std::runtime_error("The download did not finish");
    if (std::filesystem::path(destination) != folder / "webfront-download.txt")
        throw std::runtime_error("The download ignored GLib's user download directory: " + destination);
    std::filesystem::remove_all(base);
}

/// A real pointer click through the X server's XTest extension: web content only opens a file chooser for a user gesture.
struct FakeClick {
    void* x11           = dlopen("libX11.so.6", RTLD_NOW);
    void* xtest         = dlopen("libXtst.so.6", RTLD_NOW);
    void* gtkModule     = dlopen("libgtk-4.so.1", RTLD_NOW | RTLD_LOCAL);
    using Open          = void* (*)(const char*);
    using Flush         = int (*)(void*);
    using Move          = int (*)(void*, int, int, int, unsigned long);
    using Press         = int (*)(void*, unsigned, int, unsigned long);
    using Translate     = int (*)(void*, unsigned long, unsigned long, int, int, int*, int*, unsigned long*);
    using Root          = unsigned long (*)(void*);
    using Surface       = void* (*)(void*);
    using Xid           = unsigned long (*)(void*);
    using Mapped        = int (*)(void*);
    Open      open      = x11 ? reinterpret_cast<Open>(dlsym(x11, "XOpenDisplay")) : nullptr;
    Flush     flush     = x11 ? reinterpret_cast<Flush>(dlsym(x11, "XFlush")) : nullptr;
    Move      move      = xtest ? reinterpret_cast<Move>(dlsym(xtest, "XTestFakeMotionEvent")) : nullptr;
    Press     press     = xtest ? reinterpret_cast<Press>(dlsym(xtest, "XTestFakeButtonEvent")) : nullptr;
    Translate translate = x11 ? reinterpret_cast<Translate>(dlsym(x11, "XTranslateCoordinates")) : nullptr;
    Root      root      = x11 ? reinterpret_cast<Root>(dlsym(x11, "XDefaultRootWindow")) : nullptr;
    // GTK's client surface need not start at the root window's origin, even under Xvfb.
    Surface surface = gtkModule ? reinterpret_cast<Surface>(dlsym(gtkModule, "gtk_native_get_surface")) : nullptr;
    Xid     xid     = gtkModule ? reinterpret_cast<Xid>(dlsym(gtkModule, "gdk_x11_surface_get_xid")) : nullptr;
    Mapped  mapped  = gtkModule ? reinterpret_cast<Mapped>(dlsym(gtkModule, "gtk_widget_get_mapped")) : nullptr;
    void*   display = open ? open(nullptr) : nullptr;

    bool available() const {
        return display && move && press && flush && translate && root && surface && xid && mapped;
    }
    void click(void* window, int x, int y, int phase) const {
        const auto native = surface(window);
        if (!native)
            return;
        int           rootX = 0, rootY = 0;
        unsigned long child = 0;
        if (!translate(display, xid(native), root(display), x, y, &rootX, &rootY, &child))
            throw std::runtime_error("Cannot locate the GTK file chooser in the X root window");
        // One step per poll: GTK and the web process must see the pointer enter before they receive the button events.
        switch (phase) {
            case 0:
                move(display, 0, rootX + 120, rootY + 60, 0);
                break;
            case 1:
                move(display, 0, rootX, rootY, 0);
                break;
            case 2:
                press(display, 1, 1, 0);
                break;
            case 3:
                press(display, 1, 0, 0);
                break;
            default:
                break;
        }
        flush(display);
    }
};

void chooseFile(bool cancel) {
    const auto fixture = std::filesystem::temp_directory_path() / ("webfront-chooser-" + std::to_string(getpid()) + ".txt");
    std::ofstream(fixture) << "chosen by the test";
    bool asked                  = false;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        session.chooseFiles = [&]() -> std::vector<std::string> {
            asked = true;
            return cancel ? std::vector<std::string>{} : std::vector<std::string>{fixture.string()};
        };
    };
    std::string     title;
    const FakeClick pointer;
    if (!pointer.available())
        throw std::runtime_error("XTest is unavailable: run the scenario under Xvfb with libXtst");
    int ticks                  = 0;
    ScenarioFrontend::finished = [&](gtk::Session& session) {
        const char* current = session.a.viewTitle(session.view);
        title               = current ? current : "";
        if (title == "ready" && pointer.mapped(session.window) && !asked)
            pointer.click(session.window, 40, 20, ticks++ % 5);  // The button's position within the GTK client surface.
        return title.starts_with("picked:") || title == "cancelled";
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?choose");
    std::filesystem::remove(fixture);
    if (!asked)
        throw std::runtime_error("The file chooser was not requested (page title \"" + title + "\", " + std::to_string(ticks / 5 + (ticks % 5 == 4))
                                 + " clicks, " + std::to_string(ticks) + " pointer steps)");
    const std::string expected = cancel ? "cancelled" : "picked:chosen by the test";
    if (title != expected)
        throw std::runtime_error("Unexpected page state after the chooser: " + title);
}
void chooseOne() {
    chooseFile(false);
}
void chooseCancel() {
    chooseFile(true);
}

/// Closing the window while the system file dialog is open must end cleanly, without waiting for an answer.
void closeWithDialog() {
    bool opened                 = false;
    int  open                   = 0;  // Poll ticks since the dialog opened.
    ScenarioFrontend::configure = [&](gtk::Session& session) { session.chooserOpened = [&] { opened = true; }; };
    std::string     title;
    const FakeClick pointer;
    if (!pointer.available())
        throw std::runtime_error("XTest is unavailable: run the scenario under Xvfb with libXtst");
    int ticks                  = 0;
    ScenarioFrontend::finished = [&](gtk::Session& session) {
        const char* current = session.a.viewTitle(session.view);
        title               = current ? current : "";
        if (title == "ready" && pointer.mapped(session.window) && !opened)
            pointer.click(session.window, 40, 20, ticks++ % 5);
        return opened && ++open > 10;  // Let the dialog map, then close the window under it.
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?choose");
    if (!opened)
        throw std::runtime_error("The file dialog was not opened (page title \"" + title + "\", " + std::to_string(ticks / 5 + (ticks % 5 == 4)) + " clicks, "
                                 + std::to_string(ticks) + " pointer steps)");
}

/// A file dialog asked by C++ is shown by the system; a window closed under it answers once that nothing was chosen.
void closeWithFileDialog() {
    const FakeClick pointer;
    if (!pointer.available())
        throw std::runtime_error("XTest is unavailable: run the scenario under Xvfb with libXtst");
    int                              tick    = 0;
    int                              answers = 0;
    std::size_t                      chosen  = 0;
    bool                             offered = false;
    webfront::frontend::WindowStatus shown{};
    ScenarioFrontend::configure = [](gtk::Session&) { };
    ScenarioFrontend::finished  = [&](gtk::Session& session) {
        const char* title = session.a.viewTitle(session.view);
        if (!title || std::string_view(title) != "ready" || !pointer.mapped(session.window))
            return false;
        auto& control = *session.control;
        if (++tick == 1) {
            offered = control.features().fileDialogs;
            shown   = control.showFileDialog(
                {
                    .kind          = webfront::frontend::FileDialog::Kind::save,
                    .title         = "Save the trace",
                    .filters       = {{"Trace", {"vcd"}}, {"Text", {"txt", "log"}}},
                    .directory     = std::filesystem::temp_directory_path(),
                    .suggestedName = "trace.vcd"
            },
                [&](std::vector<std::filesystem::path> paths) {
                    ++answers;
                    chosen = paths.size();
                });
        }
        return tick > 15;  // Let the dialog map, then close the window under it.
    };
    {
        ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show("file-services.html?choose");
    }
    if (!offered)
        throw std::runtime_error("The window does not offer file dialogs");
    if (!shown)
        throw std::runtime_error("The file dialog was refused: " + std::string(webfront::frontend::describe(shown.error())));
    if (answers != 1 || chosen != 0)
        throw std::runtime_error("A file dialog closed with its window must answer once, with nothing (" + std::to_string(answers) + " answers, "
                                 + std::to_string(chosen) + " paths)");
}

/// alert, confirm and prompt reach the injection point and their answers reach the page (issue #452).
void scriptDialogs() {
    std::vector<std::string> seen;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        session.answerScriptDialog = [&](const webfront::frontend::ScriptDialog& dialog) {
            using Kind = webfront::frontend::ScriptDialog::Kind;
            seen.push_back(std::to_string(static_cast<int>(dialog.kind)) + ":" + dialog.message + ":" + dialog.defaultText);
            if (dialog.kind == Kind::prompt)
                return dialog.message == "name?" ? webfront::frontend::ScriptDialogAnswer{true, "typed"} : webfront::frontend::ScriptDialogAnswer{};
            return webfront::frontend::ScriptDialogAnswer{true, {}};
        };
    };
    std::string title;
    ScenarioFrontend::finished = [&](gtk::Session& session) {
        const char* current = session.a.viewTitle(session.view);
        title               = current ? current : "";
        return title.starts_with("answers:");
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("script-dialogs.html");
    if (title != "answers:true|typed|null")
        throw std::runtime_error("Unexpected answers from the script dialogs: " + title);
    const std::vector<std::string> expected{"0:hello:", "1:sure?:", "2:name?:default", "2:cancelled?:x"};
    if (seen != expected)
        throw std::runtime_error("The injection did not see the expected dialogs");
}

/// Closing the window while WebKitGTK's own script dialog is open must end cleanly, without waiting for an answer.
void closeWithScriptDialog() {
    using Clock              = std::chrono::steady_clock;
    bool              opened = false;
    Clock::time_point openedAt;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        session.scriptDialogOpened = [&] {
            opened   = true;
            openedAt = Clock::now();
        };
    };
    ScenarioFrontend::finished = [&](gtk::Session&) {
        return opened && Clock::now() - openedAt > std::chrono::milliseconds(500);  // Let the dialog map, then close under it.
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("script-dialogs.html?hold");
    if (!opened)
        throw std::runtime_error("The script dialog was not opened");
}

/// The window's menu, driven as a user does: its shortcut by a real key press (XTest), a context menu dismissed without a
/// choice, and the always-on-top request a window manager receives.
void windowMenu() {
    std::vector<std::string>                selected;
    std::vector<std::optional<std::string>> contextAnswers;
    const FakeClick                         pointer;
    if (!pointer.available())
        throw std::runtime_error("XTest is unavailable: run the scenario under Xvfb with libXtst");
    using FakeKey               = int (*)(void*, unsigned, int, unsigned long);
    using Keycode               = unsigned char (*)(void*, unsigned long);
    using Select                = int (*)(void*, unsigned long, long);
    using Pending               = int (*)(void*);
    using Next                  = int (*)(void*, void*);
    using Open                  = void* (*)(const char*);
    using Close                 = int (*)(void*);
    const auto    key           = reinterpret_cast<FakeKey>(dlsym(pointer.xtest, "XTestFakeKeyEvent"));
    const auto    keycode       = reinterpret_cast<Keycode>(dlsym(pointer.x11, "XKeysymToKeycode"));
    const auto    select        = reinterpret_cast<Select>(dlsym(pointer.x11, "XSelectInput"));
    const auto    pending       = reinterpret_cast<Pending>(dlsym(pointer.x11, "XPending"));
    const auto    next          = reinterpret_cast<Next>(dlsym(pointer.x11, "XNextEvent"));
    const auto    closeX        = reinterpret_cast<Close>(dlsym(pointer.x11, "XCloseDisplay"));
    const auto    openX         = reinterpret_cast<Open>(dlsym(pointer.x11, "XOpenDisplay"));
    int           tick          = 0;
    int           waiting       = 0;
    bool          above         = false;
    unsigned long aboveAtom     = 0;
    bool          hidden        = false;
    bool          minimized     = false;
    void*         manager       = nullptr;
    ScenarioFrontend::configure = [](gtk::Session&) { };
    ScenarioFrontend::finished  = [&](gtk::Session& session) {
        const char* title = session.a.viewTitle(session.view);
        if (!title || std::string_view(title) != "ready" || !pointer.mapped(session.window))
            return false;
        auto& control = *session.control;
        // The key press is repeated until the window takes it (a cold start can map it before it accepts input); the
        // following steps count from there.
        if (tick < 8 || !selected.empty() || tick > 300)
            ++tick;
        else if (++waiting % 5 == 0) {
            pointer.click(session.window, 200, 150, 1);
            const auto control_ = keycode(pointer.display, 0xffe3);  // XK_Control_L
            const auto s        = keycode(pointer.display, 0x73);    // XK_s
            key(pointer.display, control_, 1, 0);
            key(pointer.display, s, 1, 0);
            key(pointer.display, s, 0, 0);
            key(pointer.display, control_, 0, 0);
            pointer.flush(pointer.display);
            if (waiting > 150)
                return true;  // give up: the checks below report it
        }
        if (tick == 1) {
            const webfront::Menu menu{
                {.label = "File", .items = {{.id = "save", .label = "Save", .shortcut = "Ctrl+S"}}}
            };
            if (!control.setMenu(menu, [&](const std::string& id) { selected.push_back(id); }))
                throw std::runtime_error("The menu was refused");
        } else if (tick == 5) {
            pointer.click(session.window, 200, 150, 1);  // without a window manager, keys go to the window under the pointer
        } else if (tick == 20) {
            if (!control.showContextMenu(
                    {
                        {.id = "copy", .label = "Copy"}
            },
                    10,
                    10,
                    [&](std::optional<std::string> id) { contextAnswers.push_back(std::move(id)); }))
                throw std::runtime_error("The context menu was refused");
        } else if (tick == 25) {
            if (!static_cast<gtk::GtkWindowControl&>(control).dismissContextMenu())
                throw std::runtime_error("No context menu is shown");
        } else if (tick == 28) {
            // The dismissed popup freed its handlers: only the one item of the menu bar remains.
            if (gtk::GtkWindowControl::liveChoices() != 1)
                throw std::runtime_error("Menu handlers are retained: " + std::to_string(gtk::GtkWindowControl::liveChoices()));
            const webfront::Menu greyed{
                {.label = "Off", .enabled = false, .items = {{.id = "top", .label = "Top"}}},
                {.label = "On", .items = {{.label = "Sub", .enabled = false, .items = {{.id = "nested", .label = "Nested"}}}}}
            };
            const auto record = [&](const std::string& id) { selected.push_back(id); };
            if (!control.setMenu(greyed, record))
                throw std::runtime_error("The menu with disabled submenus was refused");
            if (static_cast<gtk::GtkWindowControl&>(control).barSensitivity() != std::vector<bool>{false, true})
                throw std::runtime_error("A disabled submenu of the menu bar can be opened");
            static_cast<void>(control.activate(webfront::frontend::MenuSource::application, "top"));
            static_cast<void>(control.activate(webfront::frontend::MenuSource::application, "nested"));
            if (!control.setMenu({}, {}) || gtk::GtkWindowControl::liveChoices() != 0)
                throw std::runtime_error("A removed menu keeps its handlers");
        } else if (tick == 30) {
            // Watches the requests sent to the root window, as a window manager would receive them. The selection is made
            // on a connection of its own: XSync, not XFlush, so that the server has it before GTK's connection sends the
            // request, which is not repeated. SubstructureNotifyMask, which no other client can hold against this one.
            manager           = openX(nullptr);
            using Sync        = int (*)(void*, int);
            const auto sync   = reinterpret_cast<Sync>(dlsym(pointer.x11, "XSync"));
            using Intern      = unsigned long (*)(void*, const char*, int);
            const auto intern = reinterpret_cast<Intern>(dlsym(pointer.x11, "XInternAtom"));
            aboveAtom         = intern(manager, "_NET_WM_STATE_ABOVE", 0);
            select(manager, pointer.root(manager), 1L << 19);
            sync(manager, 0);
            if (!control.setAlwaysOnTop(true))
                throw std::runtime_error("Always on top was refused under X11");
        } else if (tick > 30) {
            while (pending(manager)) {
                long event[24]{};
                next(manager, event);
                // XClientMessageEvent: the type first, the data from the eighth long; data[1] is the state asked for.
                if (static_cast<int>(event[0] & 0xffffffff) == 33 && static_cast<unsigned long>(event[8]) == aboveAtom)
                    above = true;
            }
            if (above && !hidden) {
                // The window manager's part of minimizing: it marks the window hidden.
                using Intern        = unsigned long (*)(void*, const char*, int);
                using Change        = int (*)(void*, unsigned long, unsigned long, unsigned long, int, int, const unsigned char*, int);
                const auto intern   = reinterpret_cast<Intern>(dlsym(pointer.x11, "XInternAtom"));
                const auto change   = reinterpret_cast<Change>(dlsym(pointer.x11, "XChangeProperty"));
                const long state    = static_cast<long>(intern(manager, "_NET_WM_STATE_HIDDEN", 0));
                const auto property = intern(manager, "_NET_WM_STATE", 0);
                change(manager,
                       pointer.xid(pointer.surface(session.window)),
                       property,
                       4 /*XA_ATOM*/,
                       32,
                       0 /*replace*/,
                       reinterpret_cast<const unsigned char*>(&state),
                       1);
                pointer.flush(manager);
                hidden = true;
            }
            const auto placed = control.placement();
            minimized         = hidden && placed && placed->minimized;
            return minimized || tick > 200;
        }
        return false;
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?choose");
    if (manager)
        closeX(manager);
    if (selected != std::vector<std::string>{"save"})
        throw std::runtime_error("Ctrl+S did not choose the menu item (" + std::to_string(selected.size()) + " selections)");
    if (contextAnswers.size() != 1 || contextAnswers.front())
        throw std::runtime_error("The dismissed context menu must answer once, with nothing");
    if (!above)
        throw std::runtime_error("No _NET_WM_STATE request reached the root window");
    if (!minimized)
        throw std::runtime_error("The placement of a minimized window does not say that it is");
}

// A window maximized by the window manager keeps, for the next session, where it was just before.
void windowNormalPosition() {
    const FakeClick x;
    if (!x.available())
        throw std::runtime_error("XTest is unavailable: run the scenario under Xvfb with libXtst");
    using Intern     = unsigned long (*)(void*, const char*, int);
    using Change     = int (*)(void*, unsigned long, unsigned long, unsigned long, int, int, const unsigned char*, int);
    using MoveWindow = int (*)(void*, unsigned long, int, int);
    const auto                                         intern = reinterpret_cast<Intern>(dlsym(x.x11, "XInternAtom"));
    const auto                                         change = reinterpret_cast<Change>(dlsym(x.x11, "XChangeProperty"));
    const auto                                         move   = reinterpret_cast<MoveWindow>(dlsym(x.x11, "XMoveWindow"));
    int                                                tick   = 0;
    std::optional<webfront::frontend::WindowPlacement> kept;
    std::vector<webfront::frontend::ScreenArea>        monitors;
    ScenarioFrontend::configure = [](gtk::Session&) { };
    ScenarioFrontend::finished  = [&](gtk::Session& session) {
        const char* title = session.a.viewTitle(session.view);
        if (!title || std::string_view(title) != "ready" || !x.mapped(session.window))
            return false;
        auto& control = *session.control;
        ++tick;
        if (tick == 1)
            monitors = control.screens();
        if (tick == 2) {
            if (!control.move(90, 110))
                throw std::runtime_error("The window could not be moved");
        } else if (tick == 20) {
            // What a window manager does when its user maximizes: it marks the window, then moves it.
            const auto window  = x.xid(x.surface(session.window));
            const long state[] = {static_cast<long>(intern(x.display, "_NET_WM_STATE_MAXIMIZED_VERT", 0)),
                                  static_cast<long>(intern(x.display, "_NET_WM_STATE_MAXIMIZED_HORZ", 0))};
            change(x.display, window, intern(x.display, "_NET_WM_STATE", 0), 4 /*XA_ATOM*/, 32, 0, reinterpret_cast<const unsigned char*>(state), 2);
            move(x.display, window, 0, 0);
            x.flush(x.display);
        } else if (tick > 20) {
            const auto now = control.placement();
            if (now && now->maximized && now->x == 0) {
                if (const auto restorable = control.restorablePlacement())
                    kept = *restorable;
                return true;
            }
            return tick > 200;
        }
        return false;
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?choose");
    // The monitors GDK lists, not the root window: a window in the first one is reachable, one far beyond all of them is not.
    if (monitors.empty() || monitors.front().width <= 0 || monitors.front().height <= 0)
        throw std::runtime_error("No monitor was reported for the X display");
    const auto first = monitors.front();
    if (!webfront::frontend::reachable({.x = first.x + 10, .y = first.y + 10, .width = 200, .height = 100}, monitors)
        || webfront::frontend::reachable({.x = first.x + 100000, .y = first.y, .width = 200, .height = 100}, monitors))
        throw std::runtime_error("The reachability of a position does not follow the monitors");
    if (!kept)
        throw std::runtime_error("The window did not report that it was maximized");
    if (!kept->maximized || kept->x != 90 || kept->y != 110)
        throw std::runtime_error("The position from before maximizing was lost: " + webfront::frontend::encodePlacement(*kept));
}

void windowTitle() {
    gtk::initialize();
    const auto titleOf = [](webfront::WindowOptions window) {
        gtk::Session session(webfront::detail::BoundContentPolicy{}, std::move(window));
        session.create();
        const char* native = session.a.windowGetTitle(session.window);
        return std::string(native ? native : "");  // The session destructor tears the window down; no navigation is needed.
    };
    if (titleOf({.title = "SiliconForge"}) != "SiliconForge")
        throw std::runtime_error("The application's window title was not applied");
    const auto defaultTitle = titleOf({});
    if (defaultTitle.empty() || defaultTitle == "WebFront Application")
        throw std::runtime_error("The default window title must be the executable's name");
    if (defaultTitle != "webkitgtk_lifecycle")
        throw std::runtime_error("Unexpected default window title: " + defaultTitle);

    // Decoration and minimum size are properties GTK reports back; the state of an unshown window is not.
    gtk::Session session(webfront::detail::BoundContentPolicy{}, {.frameless = true, .minimumWidth = 640, .minimumHeight = -3});
    session.create();
    int width = 0, height = 0;
    session.a.widgetGetSizeRequest(session.window, &width, &height);
    if (session.a.windowGetDecorated(session.window) != 0 || width != 640 || height != -1)
        throw std::runtime_error("The frameless and minimum size options were not applied");
}

/// The environment of a process of ours, or empty when it cannot be read.
std::string environmentOf(int pid) {
    std::ifstream file("/proc/" + std::to_string(pid) + "/environ", std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/// The first child of this process named like `name` (comm is cut at 15 characters), or 0.
int childNamed(std::string_view name) {
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const auto text = entry.path().filename().string();
        if (text.empty() || !std::isdigit(static_cast<unsigned char>(text[0])))
            continue;
        std::ifstream stat(entry.path() / "stat");
        std::string   line;
        std::getline(stat, line);
        const auto open = line.find('('), close = line.rfind(')');
        if (open == std::string::npos || close == std::string::npos)
            continue;
        int                parent = 0;
        std::istringstream rest(line.substr(close + 4));
        rest >> parent;
        if (parent == getpid() && line.substr(open + 1, close - open - 1).starts_with(name.substr(0, 15)))
            return std::stoi(text);
    }
    return 0;
}

/// Without media, only WebKit's processes lose the GStreamer plugins: the application's environment, and so any other
/// process it starts during the session, keeps its own values.
void mediaOptOutIsScoped() {
    setenv("GST_PLUGIN_SYSTEM_PATH_1_0", "/webfront-sentinel", 1);
    bool        shown = false, checked = false;
    std::string failure;
    bool        exposedAtStart  = false;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        // The documented window: process-wide until the load starts, so the opt-out is visible to the application here.
        const auto during                = std::getenv("GST_PLUGIN_SYSTEM_PATH_1_0");
        exposedAtStart                   = during && std::string_view(during) == session.mediaPlugins.string();
        session.presentation.windowShown = [&] { shown = true; };
    };
    ScenarioFrontend::finished = [&](gtk::Session&) {
        if (!shown)
            return false;
        const auto own = std::getenv("GST_PLUGIN_SYSTEM_PATH_1_0");
        if (!own || std::string_view(own) != "/webfront-sentinel")
            failure = "The application's environment was left changed during the session";
        // An unrelated child, started now, inherits the application's value.
        std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen("printenv GST_PLUGIN_SYSTEM_PATH_1_0", "r"), pclose);
        char                                  buffer[128]{};
        if (pipe&& fgets(buffer, sizeof buffer, pipe.get()); std::string_view(buffer).find("/webfront-sentinel") == std::string_view::npos)
            failure = "An unrelated child did not inherit the application's environment: " + std::string(buffer);
        // WebKit's web process got the restriction.
        if (const auto web = childNamed("WebKitWebProces"); web == 0)
            failure = "No web process was found";
        else if (environmentOf(web).find("no-media-plugins") == std::string::npos)
            failure = "The web process did not receive the media opt-out; GST in its environment: " + [&] {
                std::string found;
                const auto  env = environmentOf(web);
                for (std::size_t at = 0; at < env.size();) {
                    const auto end  = env.find('\0', at);
                    const auto item = env.substr(at, end == std::string::npos ? std::string::npos : end - at);
                    if (item.starts_with("GST_"))
                        found += item + " ";
                    if (end == std::string::npos)
                        break;
                    at = end + 1;
                }
                return found.empty() ? std::string("none (") + std::to_string(env.size()) + " bytes)" : found;
            }();
        checked = true;
        return true;
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path(), .window = {.media = false}});
    app.show("first-frame.html");
    const auto after    = std::getenv("GST_PLUGIN_SYSTEM_PATH_1_0");
    const bool restored = after && std::string_view(after) == "/webfront-sentinel";
    unsetenv("GST_PLUGIN_SYSTEM_PATH_1_0");
    if (!restored)
        throw std::runtime_error("The application's environment was not restored when the session ended");
    if (!exposedAtStart)
        throw std::runtime_error("The opt-out was not in effect while WebKit's processes were launched");
    if (!checked)
        throw std::runtime_error("The environment check never ran");
    if (!failure.empty())
        throw std::runtime_error(failure);
}

/// `hardwareBuffers` reaches WebKit while it launches its processes, is withdrawn afterwards, and never replaces a value the
/// user gave.
void hardwareBuffersAreScoped() {
    constexpr auto variable = "WEBKIT_FORCE_DMABUF_RENDERER";
    setenv(variable, "0", 1);
    {
        gtk::Session session(webfront::detail::BoundContentPolicy{}, {.hardwareBuffers = true});
        const auto   environment = session.launchEnvironment();
        if (std::string_view(std::getenv(variable)) != "0")
            throw std::runtime_error("The user's own value was replaced");
    }
    unsetenv(variable);
    bool shown = false, exposedAtStart = false, withdrawn = false, received = false;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        const auto during                = std::getenv(variable);
        exposedAtStart                   = during && std::string_view(during) == "1";
        session.presentation.windowShown = [&] { shown = true; };
    };
    ScenarioFrontend::finished = [&](gtk::Session& session) {
        if (!shown || session.launchScope)
            return false;
        withdrawn      = !std::getenv(variable);
        const auto web = childNamed("WebKitWebProces");
        received       = web != 0 && environmentOf(web).find(std::string(variable) + "=1") != std::string::npos;
        return true;
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path(), .window = {.hardwareBuffers = true}});
    app.show("first-frame.html");
    if (!exposedAtStart)
        throw std::runtime_error("GPU buffers were not asked for while WebKit's processes were launched");
    if (!withdrawn)
        throw std::runtime_error("The application's environment was not restored once the page was loading");
    if (!received)
        throw std::runtime_error("WebKit's web process did not receive the request for GPU buffers");
}

/// The window becomes opaque at the page's first frame; a page that never reports one is shown by the delay. The first
/// case lengthens the delay so that a loaded runner cannot let it win against the frame.
void firstFramePresentation(bool noFrame) {
    bool shown = false, byFrame = false;
    ScenarioFrontend::configure = [&](gtk::Session& session) {
        if (!noFrame)
            session.presentation.delayMs = 30'000;
        session.presentation.windowShown = [&] {
            shown   = true;
            byFrame = session.presentation.byFrame;
        };
    };
    ScenarioFrontend::finished = [&](gtk::Session&) { return shown; };
    ScenarioApp app(webfront::WebFrontConfig{
        .documentRoot = std::filesystem::current_path(),
        .window       = {.background = "#123456", .media = false}
    });  // no media: the web process runs without GStreamer plugins
    app.show(noFrame ? "first-frame.html?no-frame" : "first-frame.html");
    if (!shown)
        throw std::runtime_error("The window was never shown");
    if (byFrame == noFrame)
        throw std::runtime_error(noFrame ? "A suppressed first frame was reported" : "The window waited for the delay instead of the first frame");
}

void preRunFailure() {
    // No GTK display or window is needed to preserve an error recorded by configure().
    gtk::Session session(webfront::detail::BoundContentPolicy{});
    session.failAndClose("failure before run");
    expectFailure([&] { session.run("http://127.0.0.1:0/"); }, "failure before run");
}

void profilePermissions() {
    using enum std::filesystem::perms;
    for (const auto* variable : {"XDG_DATA_HOME", "XDG_CACHE_HOME"}) {
        const auto directory = gtk::profileDirectory(variable, ".unused");
        if (std::filesystem::status(directory).permissions() != owner_all)
            throw std::runtime_error("New profile directory is not private");
        std::filesystem::permissions(directory, all, std::filesystem::perm_options::replace);
        // A second call in the same process leases another directory (one live process per profile): the restriction of an
        // existing directory is the one of privateProfileDirectory.
        gtk::privateProfileDirectory(directory);
        if (std::filesystem::status(directory).permissions() != owner_all)
            throw std::runtime_error("Existing profile directory was not restricted to 0700");
        if (std::filesystem::status(gtk::profileDirectory(variable, ".unused")).permissions() != owner_all)
            throw std::runtime_error("An instance profile directory is not private");
    }
}

void run(std::string_view mode) {
    const std::map<std::string_view, void (*)()> cases{
        {         "sandbox-recheck",                        sandboxRecheck},
        {     "sandbox-environment",                    sandboxEnvironment},
        {              "no-display",                             noDisplay},
        {           "worker-thread",                          workerThread},
        {           "repeated-show",                          repeatedShow},
        {              "http-error",                             httpError},
        {            "native-close",                           nativeClose},
        {         "pre-run-failure",                         preRunFailure},
        {            "poll-failure",                           pollFailure},
        {     "profile-permissions",                    profilePermissions},
        {            "window-title",                           windowTitle},
        {             "window-menu",                            windowMenu},
        {  "window-normal-position",                  windowNormalPosition},
        {                "download",                              download},
        {       "download-user-dir",                 downloadUserDirectory},
        {       "close-with-dialog",                       closeWithDialog},
        {  "close-with-file-dialog",                   closeWithFileDialog},
        {             "choose-file",                             chooseOne},
        {           "cancel-choose",                          chooseCancel},
        {          "script-dialogs",                         scriptDialogs},
        {"close-with-script-dialog",                 closeWithScriptDialog},
        {            "media-scoped",                   mediaOptOutIsScoped},
        {        "hardware-buffers",              hardwareBuffersAreScoped},
        {             "first-frame", [] { firstFramePresentation(false); }},
        {         "present-timeout",  [] { firstFramePresentation(true); }}
    };
    const auto selected = cases.find(mode);
    if (selected == cases.end())
        throw std::runtime_error("Unknown WebKitGTK scenario");
    selected->second();
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 1;
        run(argv[1]);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
