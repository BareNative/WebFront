// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: The common input regression page (#999) on a windowless CEF view, with events given to the adapter as a host would.
// Thread: ui-loop | Alloc: unrestricted
// LLM: argument "page" or "regions"; one CEF per process; the events are injected, so nothing here qualifies a real device

#include "InputRegression.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <vector>

#ifdef _WIN32
    #include <process.h>
#else
    #include <unistd.h>
#endif

namespace {
using namespace std::chrono_literals;
int processId() {
#ifdef _WIN32
    return ::_getpid();
#else
    return ::getpid();
#endif
}
namespace gfx = webfront::graphics;
using App     = webfront::BasicWF<webfront::NetProvider, webfront::fs::Multi<webfront::fs::NativeDebugFS, webfront::fs::IndexFS>>;

void require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

// Nothing is composed here: the textures take any image.
struct Sink final : gfx::UiTexture {
    std::expected<void, std::string> copy(const gfx::UiSource&) override {
        return {};
    }
};
struct Sinks final : gfx::UiTextureFactory {
    std::expected<std::unique_ptr<gfx::UiTexture>, std::string> create(gfx::UiSize) override {
        return std::make_unique<Sink>();
    }
};

struct Loop {
    std::mutex                                     mutex;
    std::condition_variable                        woken;
    bool                                           due{true};
    std::optional<webfront::cef::OffscreenRuntime> runtime;

    void wake() {
        {
            std::lock_guard lock(mutex);
            due = true;
        }
        woken.notify_all();
    }
    template <typename Predicate>
    bool until(Predicate done, std::chrono::milliseconds timeout = 10s) {
        const auto limit = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < limit) {
            const auto sleep = runtime->pump();
            if (done())
                return true;
            std::unique_lock lock(mutex);
            woken.wait_for(lock, std::min<std::chrono::milliseconds>(sleep, 5ms), [&] {
                return due;
            });
            due = false;
        }
        return done();
    }
    void run(std::chrono::milliseconds time) {
        static_cast<void>(until(
            [] {
                return false;
            },
            time));
    }
};

constexpr int scale = 2;  // positions are checked away from 1 pixel per unit

std::chrono::nanoseconds now() {
    return std::chrono::steady_clock::now().time_since_epoch();
}

/// The host's injectors: what a window system would report, given to the container.
struct Host {
    Loop&                              loop;
    webfront::cef::OffscreenContainer& view;
    gfx::MouseStream                   mouse{};

    void pointer(const gfx::PointerEvent& event) {
        view.pointer(event);
        loop.run(30ms);
    }
    void press(double x, double y) {
        pointer(mouse.move({x, y}, now()));
        pointer(mouse.down(1, {x, y}, now()));
    }
    void release(double x, double y) {
        if (const auto event = mouse.up(1, {x, y}, now()))
            pointer(*event);
    }
    void click(double x, double y) {
        press(x, y);
        release(x, y);
    }
    void drag(double x, double y, double toX, double toY) {
        press(x, y);
        for (int step = 1; step <= 6; ++step)
            pointer(mouse.move({x + (toX - x) * step / 6, y + (toY - y) * step / 6}, now()));
        release(toX, toY);
    }
    void wheelDown(double x, double y) {
        for (int notch = 0; notch < 3; ++notch) {
            view.wheel({
                .position = {x, y},
                .deltaX   = 0,
                .deltaY   = 40,
                .time     = now()
            });
            loop.run(60ms);
        }
    }
    void tap(int code, char32_t character, webfront::cef::KeyModifiers keys = {}) {
        view.key({.down = true, .code = code, .character = character, .modifiers = keys});
        loop.run(20ms);
        view.key({.down = false, .code = code, .character = character, .modifiers = keys});
        loop.run(20ms);
    }
};

int run(bool regions) {
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-cef-input-" + std::to_string(processId()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    const auto root = folder.path / "page";
    std::filesystem::create_directories(root);
    // The common page, with the script that answers the test's questions through the bridge.
    auto html = inputregression::page(false);
    html.insert(html.rfind("</body>"),
                "<script src='WebFront.js'></script><script>window.probe={evaluate:s=>{webFront.cppFunction('probe.answer')(String(eval(s)))}};"
                "webFront.ready.then(()=>webFront.cppFunction('probe.ready')())</script>");
    std::ofstream(root / "index.html") << html;

    App                        app(webfront::WebFrontConfig{.port = "0", .documentRoot = root});
    std::mutex                 mutex;
    std::optional<App::UI>     browser;
    std::optional<std::string> answer;
    Loop                       loop;
    app.cppFunction("probe.ready", [&](App::UI ui) {
        std::lock_guard lock(mutex);
        browser = ui;
        loop.wake();
    });
    app.cppFunction("probe.answer", [&](std::string value) {
        std::lock_guard lock(mutex);
        answer = std::move(value);
        loop.wake();
    });
    std::thread server([&app] {
        app.run();
    });
    struct Stop {
        App&         app;
        std::thread& server;
        ~Stop() {
            app.stop();
            server.join();
        }
    } stop{app, server};

    loop.runtime.emplace(webfront::cef::OffscreenSettings{.wake =
                                                              [&loop] {
                                                                  loop.wake();
                                                              },
                                                          .profile = folder.path / "profile"});
    const std::string                         origin = "http://127.0.0.1:" + std::string(app.port());
    std::optional<webfront::cef::CursorShape> cursor;
    std::vector<bool>                         textInput;      // what the page's focus told: a field that takes text, or none
    auto                                      queue = std::make_shared<gfx::SceneInputQueue>();
    gfx::InputRouter                          router{queue};  // before the session: closing the view still uses it
    gfx::UiTextureExchange                    exchange{std::make_shared<Sinks>(), {.composition = gfx::Composition::uiTextureUpload}};
    auto       container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime,
                                                                               exchange,
                                                                               webfront::detail::BoundContentPolicy{origin + "/", {}},
                                                                               webfront::cef::OffscreenViewOptions{.cursorChanged =
                                                                                                                       [&](auto shape) {
                                                                                                                     cursor = shape;
                                                                                                                       },
                                                                                                                   .textInputChanged =
                                                                                                                       [&](bool editable) {
                                                                                                                     textInput.push_back(editable);
                                                                                                                       }});
    const auto routing   = regions ? gfx::InputRouting::regions : gfx::InputRouting::page;
    auto       session   = gfx::Session::attach(loop.runtime->executor(),
                                                container,
                                                {.capabilities = {.preferred = {gfx::Composition::uiTextureUpload, gfx::Presentation::nativeTarget, routing}},
                                                 .url          = origin + "/index.html",
                                                 .proofs       = app.viewProofs()});
    require(session.has_value(), "no session: " + (session ? std::string{} : session.error().message));
    int                 window = 0;
    const gfx::Geometry geometry{
        .bounds = {0, 0, 260, 340},
        .scale  = scale
    };
    require(container->hostSurface({.handle = &window, .geometry = geometry}).has_value(), "the surface was refused");
    require(loop.until(
                [&] {
                    std::lock_guard lock(mutex);
                    return browser.has_value() && exchange.statistics().copies > 0;
                },
                30s),
            "the page never loaded: " + container->failure());
    container->focus(true);
    loop.run(300ms);

    Host                     host{loop, *container};
    inputregression::Desktop desktop;
    desktop.evaluate = [&](const std::string& script) -> std::optional<std::string> {
        std::optional<App::UI> target;
        {
            std::lock_guard lock(mutex);
            target = browser;
            answer.reset();
        }
        target->jsFunction("probe.evaluate")(script);
        static_cast<void>(loop.until(
            [&] {
                std::lock_guard lock(mutex);
                return answer.has_value();
            },
            2s));
        std::lock_guard lock(mutex);
        return answer;
    };
    desktop.pump = [&](std::chrono::milliseconds time) {
        loop.run(time);
    };
    desktop.click = [&](double x, double y) {
        host.click(x, y);
    };
    desktop.drag = [&](double x, double y, double toX, double toY) {
        host.drag(x, y, toX, toY);
    };
    desktop.wheelDown = [&](double x, double y) {
        host.wheelDown(x, y);
    };
    desktop.type = [&](char letter) {
        host.tap(letter - 'a' + 'A', static_cast<char32_t>(letter));
    };
    desktop.tab = [&] {
        host.tap(9, U'\t');
    };
    desktop.arrowRight = [&] {
        host.tap(0x27, 0);
    };
    desktop.shortcut = [&] {
        host.tap('K', U'k', {.control = true});
    };
    desktop.press = [&](double x, double y) {
        host.press(x, y);
    };
    desktop.interrupt = [&] {
        container->focus(false);
        static_cast<void>(host.mouse.cancel({0, 0}, now()));
        container->focus(true);
    };

    int failures = 0;
    if (!regions) {
        failures = inputregression::run(desktop, "windowless view, page routing");
    } else {
        std::istringstream values{desktop.evaluate(inputregression::sceneHole).value_or("")};
        double             width = 0, height = 0, x = 0, y = 0, w = 0, h = 0;
        values >> width >> height >> x >> y >> w >> h;
        require(width > 0 && w > 0, "the page did not say where its scene is");
        router.surface(1, geometry);
        router.view(1);
        gfx::RegionSet published{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = width, .viewportHeight = height};
        published.epoch   = router.epoch();
        published.regions = {
            {.x = 0, .y = 0, .width = width, .height = height,  .kind = gfx::RegionKind::page},
            {.x = x, .y = y,     .width = w,      .height = h, .kind = gfx::RegionKind::scene}
        };
        require(router.publish(published) == gfx::RegionsVerdict::accepted, "the regions of the page were refused");
        container->routeInputs({.router = &router, .synchronize = {}});
        failures = inputregression::runRegions(
            desktop,
            [&] {
                return queue->drain();
            },
            "windowless view, regions");
    }

    // Beyond the common page: what a view without a window has to do itself.
    const auto check = [&](const char* name, bool passed) {
        std::cout << "windowless inputs " << (passed ? "PASS: " : "FAIL: ") << name << '\n';
        failures += passed ? 0 : 1;
    };
    const auto is = [&](const std::string& script, const std::string& expected) {
        for (int turn = 0; turn < 20; ++turn) {
            if (desktop.evaluate(script).value_or("") == expected)
                return true;
            loop.run(100ms);
        }
        std::cout << "  " << script << " is " << desktop.evaluate(script).value_or("no answer") << '\n';
        return false;
    };
    static_cast<void>(
        desktop.evaluate("document.body.innerHTML=\"<input id=i style='position:absolute;left:8px;top:8px;width:200px'>"
                         "<div id=t style='position:absolute;left:8px;top:60px;width:80px;height:40px;cursor:pointer;background:#999'></div>"
                         "<div id=d draggable=true style='position:absolute;left:8px;top:120px;width:60px;height:30px;background:#c33'></div>"
                         "<div id=z style='position:absolute;left:8px;top:170px;width:120px;height:50px;background:#3c3'></div>\";"
                         "window.n={touch:0,mouse:0,clicks:0,dropped:''};t.addEventListener('pointerdown',e=>{n[e.pointerType]++});"
                         "t.addEventListener('click',()=>{n.clicks++});d.addEventListener('dragstart',e=>e.dataTransfer.setData('text/plain','moved'));"
                         "z.addEventListener('dragover',e=>e.preventDefault());z.addEventListener('drop',e=>{e.preventDefault();n.dropped=e.dataTransfer."
                         "getData('text/plain')});'ok'"));
    loop.run(300ms);
    if (regions)
        container->routeInputs({});  // this page publishes no region: everything is its own
    host.pointer({
        .contact  = 7,
        .type     = gfx::PointerType::touch,
        .phase    = gfx::PointerPhase::began,
        .position = {40, 80},
        .time     = now()
    });
    host.pointer({
        .contact  = 7,
        .type     = gfx::PointerType::touch,
        .phase    = gfx::PointerPhase::ended,
        .position = {40, 80},
        .time     = now()
    });
    check("a tap is a touch of the page, with one click and no mouse press", is("[n.touch,n.mouse,n.clicks].join()", "1,0,1"));
    loop.run(600ms);
    host.pointer(host.mouse.move({200, 300}, now()));
    host.pointer(host.mouse.move({40, 80}, now()));
    check("the shape of the pointer is reported",
          loop.until(
              [&] {
                  return cursor == webfront::cef::CursorShape::hand;
              },
              3s));
    host.click(60, 18);
    container->compose("ｱｲ");
    check("text being composed shows in the focused field", is("i.value", "ｱｲ"));
    check("the caret of the composition is known",
          loop.until(
              [&] {
                  const auto caret = container->caret();
                  return caret && caret->x > 8 && caret->y < 40;
              },
              3s));
    container->commit("漢");
    check("committed text replaces the composition", is("i.value", "漢"));
    // Events given to the view, not a system input method (docs/NATIVE_RENDERING.md): what the page does with them.
    check("the candidates go under the caret, in device pixels of the window at this scale", [&] {
        container->compose("ｱ");
        const auto caret = container->caret();
        if (!caret)
            return false;
        const auto spot = gfx::candidateSpot(*caret, scale);
        std::cout << "  caret (" << caret->x << ", " << caret->y << ") x" << caret->height << ", spot (" << spot.x << ", " << spot.y << ")\n";
        container->cancelComposition();
        return spot.x >= 8 * scale && spot.y > 8 * scale && spot.y < 60 * scale;
    }());
    static_cast<void>(desktop.evaluate("i.value='';'ok'"));
    container->compose("ｱｲ");
    check("a composition is shown before the focus is lost", is("i.value", "ｱｲ"));
    container->focus(false);
    check("a composition is abandoned, not committed, when the focus is lost", is("i.value", ""));
    container->focus(true);
    static_cast<void>(desktop.evaluate(
        "document.body.insertAdjacentHTML('beforeend',\"<input id=j style='position:absolute;left:8px;top:30px;width:200px'>\");i.focus();'ok'"));
    loop.run(200ms);
    container->compose("ｱｲ");
    check("a composition is shown before the field changes", is("i.value", "ｱｲ"));
    container->cancelComposition();  // what a host does when textInputChanged tells it the field changed
    // CEF carries the cancel and the bridge carries the blur below, in no order: a blur that arrives first commits the text.
    check("an abandoned composition leaves its field", is("i.value", ""));
    static_cast<void>(desktop.evaluate("document.activeElement.blur();'ok'"));
    loop.run(200ms);
    textInput.clear();
    static_cast<void>(desktop.evaluate("j.focus();'ok'"));
    check("the page's focus entering a field is reported to the host as editable",
          loop.until(
              [&] {
                  return !textInput.empty() && textInput.back();
              },
              3s));
    container->commit("x");
    check("nothing of the abandoned composition reaches the field it was not typed in", is("i.value", ""));
    static_cast<void>(desktop.evaluate("i.focus();i.value='漢';'ok'"));
    loop.run(200ms);
    host.tap(0, U'\U0001F600');                                           // MSVC reads the character itself in the code page of the machine
    check("a character above U+FFFF is typed", is("i.value", "漢😀"));
    host.tap(0, U'@', {.control = true, .alt = true, .altGraph = true});  // AltGr, as some systems report it
    check("a character typed with AltGr arrives", is("i.value", "漢😀@"));
    static_cast<void>(desktop.evaluate("i.value='漢';'ok'"));
    check("a double click selects, and the host can read the selection", [&] {
        loop.run(600ms);
        host.click(16, 18);
        host.click(16, 18);
        return loop.until(
            [&] {
                return container->selectedText() == "漢";
            },
            3s);
    }());
    loop.run(600ms);
    host.drag(30, 135, 60, 195);
    check("a drag of the page's own is dropped inside the view", is("n.dropped", "moved"));
    loop.run(600ms);
    host.press(40, 80);
    static_cast<void>(desktop.evaluate("n.clicks=0;'ok'"));
    container->focus(false);
    static_cast<void>(host.mouse.cancel({40, 80}, now()));
    container->focus(true);
    loop.run(200ms);
    check("losing the focus during a press makes no click", is("n.clicks", "0"));
    host.click(40, 80);
    check("and the next click is one", is("n.clicks", "1"));
    loop.run(600ms);
    host.press(40, 80);
    host.pointer(host.mouse.leave({300, 80}, now()));
    host.release(40, 80);
    check("leaving the view with a button held keeps the press", is("n.clicks", "2"));
    // Two contacts whose identifiers differ only above 32 bits, and a mouse whose press the system takes back meanwhile.
    static_cast<void>(desktop.evaluate("n.fingers=0;z.addEventListener('pointerup',e=>{if(e.pointerType=='touch')n.fingers++});'ok'"));
    const auto touch = [&](gfx::ContactId id, gfx::PointerPhase phase, double x, double y) {
        host.pointer({
            .contact  = id,
            .type     = gfx::PointerType::touch,
            .phase    = phase,
            .position = {x, y},
            .time     = now()
        });
    };
    constexpr gfx::ContactId wide = (gfx::ContactId{1} << 32) + 9;
    loop.run(600ms);
    touch(9, gfx::PointerPhase::began, 30, 195);
    touch(wide, gfx::PointerPhase::began, 100, 195);
    host.press(40, 80);
    if (const auto event = host.mouse.cancel({40, 80}, now()))
        host.pointer(*event);
    touch(9, gfx::PointerPhase::ended, 30, 195);
    touch(wide, gfx::PointerPhase::ended, 100, 195);
    check("contacts stay apart, and a mouse taken back leaves the fingers", is("n.fingers", "2"));
    static_cast<void>(desktop.evaluate("n.gone='';z.addEventListener('pointercancel',e=>{n.gone+=e.pointerType});'ok'"));
    host.pointer({
        .contact  = 3,
        .type     = gfx::PointerType::pen,
        .phase    = gfx::PointerPhase::began,
        .position = {30, 195},
        .time     = now()
    });
    container->focus(false);
    container->focus(true);
    check("a pen taken back is cancelled as a pen", is("n.gone", "pen"));
    static_cast<void>(desktop.evaluate("n.where='';z.addEventListener('pointercancel',e=>{n.where=Math.round(e.clientX)+','+Math.round(e.clientY)});'ok'"));
    touch(4, gfx::PointerPhase::began, 30, 195);
    host.pointer(host.mouse.move({200, 300}, now()));
    container->focus(false);
    container->focus(true);
    check("a finger is cancelled where it was", is("n.where", "30,195"));
    static_cast<void>(desktop.evaluate("n.where='';n.gone='';'ok'"));
    touch(5, gfx::PointerPhase::began, 30, 195);
    touch(5, gfx::PointerPhase::began, 60, 195);  // used again while still down
    check("an identifier used again ends its old contact first", is("n.gone+' '+n.where", "touch 30,195"));
    touch(5, gfx::PointerPhase::ended, 60, 195);

    if (regions) {
        // Closing during a gesture of the scene ends it there.
        container->routeInputs({.router = &router, .synchronize = {}});
        router.view(1);
        router.surface(1, geometry);
        gfx::RegionSet hole{.view = 1, .generation = 1, .document = 2, .sequence = 1, .viewportWidth = 260, .viewportHeight = 340};
        hole.epoch   = router.epoch();
        hole.regions = {
            {.x = 0, .y = 0, .width = 260, .height = 340, .kind = gfx::RegionKind::scene}
        };
        hole.regions.front().kind = gfx::RegionKind::page;
        check("the regions of two fingers were accepted", router.publish(hole) == gfx::RegionsVerdict::accepted);
        static_cast<void>(desktop.evaluate("n.up=0;z.addEventListener('pointerup',()=>{n.up++});'ok'"));
        const auto finger = [&](gfx::ContactId id, gfx::PointerPhase phase, double x, double y) {
            host.pointer({
                .contact  = id,
                .type     = gfx::PointerType::touch,
                .phase    = phase,
                .position = {x, y},
                .time     = now()
            });
        };
        finger(8, gfx::PointerPhase::began, 30, 195);
        finger(7, gfx::PointerPhase::began, 40, 80);
        finger(7, gfx::PointerPhase::began, 40, 80);  // the identifier is used again: its old contact alone is taken back
        finger(8, gfx::PointerPhase::ended, 30, 195);
        finger(7, gfx::PointerPhase::ended, 40, 80);
        check("a finger taken back leaves the others", is("n.up", "1"));
        hole.regions.front().kind = gfx::RegionKind::scene;
        hole.sequence             = 2;
        check("the regions of the last gesture were accepted", router.publish(hole) == gfx::RegionsVerdict::accepted);
        static_cast<void>(queue->drain());
        host.press(100, 100);
        static_cast<void>(session->detach());
        loop.run(300ms);
        check("closing during a gesture ends it for the scene", std::ranges::any_of(queue->drain(), [](const gfx::SceneInput& input) {
                  const auto* pointer = std::get_if<gfx::ScenePointer>(&input);
                  return pointer && pointer->event.phase == gfx::PointerPhase::cancelled;
              }));
    }
    require(failures == 0, std::to_string(failures) + " input scenarios failed");
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        webfront::cef::initialize();
        const std::string_view mode = argc == 2 ? argv[1] : "";
        if (mode != "page" && mode != "regions") {
            std::cerr << "usage: cef_offscreen_input page|regions\n";
            return 2;
        }
        return run(mode == "regions");
    } catch (const webfront::cef::CEFSubprocessExit& exit) {
        return exit.exit_code();
    } catch (const std::exception& error) {
        std::cerr << "CEF off-screen inputs: " << error.what() << '\n';
        return 1;
    }
}
