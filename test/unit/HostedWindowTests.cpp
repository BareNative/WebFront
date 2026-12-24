// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/unit
// Role: The second windows of a hosted one: their proof, their control, the order of their end and what outlives a menu.
// Thread: ui-loop | Alloc: unrestricted
// LLM: PageWindows over a window without a toolkit; the real toolkits run the same rules in test/web/SceneWindow.cpp

#include "TemporaryDirectory.hpp"
#include <webfront/components/graphics/PageWindows.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using webfront::frontend::HostedPage;
using webfront::frontend::HostedPages;
using webfront::frontend::HostedWindow;
using webfront::frontend::ScreenArea;
using webfront::frontend::WindowFailure;
using webfront::frontend::WindowPlacement;
using webfront::ViewProofs;
using webfront::WindowOptions;

namespace {
/// What happened to every window of a scenario, in its order.
struct Journal {
    std::vector<std::string> entries;
    int                      alive{0};
    void                     add(std::string entry) {
        entries.push_back(std::move(entry));
    }
    [[nodiscard]] std::vector<std::string> take() {
        return std::exchange(entries, {});
    }
};

struct FakeControl final : webfront::frontend::WindowControl {
    WindowPlacement                    now;
    webfront::frontend::WindowFeatures features() override {
        return {.position = true, .size = true};
    }
    std::expected<WindowPlacement, WindowFailure> placement() override {
        return now;
    }
    webfront::frontend::WindowStatus move(int x, int y) override {
        now.x = x;
        now.y = y;
        return {};
    }
    webfront::frontend::WindowStatus resize(int width, int height) override {
        now.width  = width;
        now.height = height;
        return {};
    }
    std::expected<std::vector<ScreenArea>, WindowFailure> screenAreas() override {
        return std::vector<ScreenArea>{
            {0, 0, 1000, 800}
        };
    }
};

/// A window without a toolkit, with what PageWindows asks of an adapter's.
struct FakeWindow {
    struct View final : MountedView {
        Journal& journal;
        explicit View(Journal& book) : journal(book) { }
        ~View() override {
            journal.add("view destroyed");
        }
    };
    static inline int             menus = 0;  ///< Menus that run their own loop.
    static inline bool            failsToMount{false}, closesWhenShown{false};
    Journal&                      journal;
    TestLoop&                     loop;
    std::string                   title;
    FakeControl                   control;
    std::shared_ptr<HostedWindow> hosted;
    std::function<void()>         closing;
    int                           settlements{0};
    std::vector<ViewRequest>      requests;

    FakeWindow(Journal& book, TestLoop& interface, std::string named)
        : journal(book), loop(interface), title(std::move(named)), hosted(std::make_shared<HostedWindow>(loop.executor())) {
        ++journal.alive;
        hosted->publish(control);
    }
    FakeWindow(const FakeWindow&)            = delete;
    FakeWindow& operator=(const FakeWindow&) = delete;
    ~FakeWindow() {
        --journal.alive;
    }

    static std::shared_ptr<FakeWindow> besideFirst(FakeWindow& first, const WindowOptions& options) {
        auto made                = std::make_shared<FakeWindow>(first.journal, first.loop, options.title);
        made->control.now.width  = options.width;
        made->control.now.height = options.height;
        return made;
    }
    std::unique_ptr<MountedView> mountView(const ViewRequest& request) {
        requests.push_back(request);
        if (failsToMount)
            throw std::runtime_error("no engine");
        return std::make_unique<View>(journal);
    }
    [[nodiscard]] std::shared_ptr<HostedWindow> hostedWindow() const {
        return hosted;
    }
    void show() {
        journal.add("shown " + title);
        if (closesWhenShown)
            close();
    }
    void present() const {
        journal.add("presented " + title);
    }
    void close() {
        if (const auto told = std::exchange(closing, nullptr))
            told();
        hosted->retract();
    }
    [[nodiscard]] webfront::frontend::WindowControl* controlOf() {
        return &control;
    }
    static bool inModalLoop() {
        return menus > 0;
    }
    void settleLater() {
        ++settlements;
    }
};
}  // namespace

const Scenario pagesBesideAWindow{
    "The second windows of a hosted window follow it",
    {"graphics", "window-control"},
    [] {
        FakeWindow::menus           = 0;
        FakeWindow::failsToMount    = false;
        FakeWindow::closesWhenShown = false;
        TestLoop                               loop;
        Journal                                journal;
        const auto                             proofs = std::make_shared<ViewProofs>();
        const auto                             shown  = std::make_shared<HostedPages>();
        FakeWindow                             first{journal, loop, "first"};
        std::optional<PageWindows<FakeWindow>> pages{std::in_place, first, first.hosted};
        first.hosted->opensPages(
            [&](HostedPage wanted) {
                pages->open(std::move(wanted));
            },
            [&](const std::string& page) {
                return pages->close(page);
            });
        std::vector<std::string> told;
        const auto               watching = shown->whenClosed([&](const std::string& page) {
            told.push_back(page);
            // The window that closes can no longer be asked, and nothing of it reaches its page.
            check(shown->control(page).get().error() == WindowFailure::closed);
        });
        const auto               open     = [&](const std::string& page, WindowOptions options = {}) {
            first.hosted->openPage({.page = page, .url = "http://127.0.0.1:9002/" + page, .options = std::move(options), .proofs = proofs, .windows = shown});
        };
        open("panel.html", {.title = "Panel", .width = 320, .height = 200});

        then("the window of a page has a proof, a control and a name of its own", [&] {
            requireEqual(journal.entries, std::vector<std::string>{"shown Panel"});
            const auto windows = proofs->windows();
            requireEqual(windows.size(), std::size_t{1});
            require(windows.front() != first.hosted && windows.front()->page() == "panel.html");
            require(shown->control("panel.html").get().value()->placement()->width == 320);
            require(shown->holderOf("panel.html") == first.hosted);
            require(!shown->holderOf("other.html") && !shown->knows("other.html"));
        });
        then("a page shown already comes to the front, whichever window asks", [&] {
            journal.entries.clear();
            open("panel.html", {.title = "Again"});
            proofs->windows().front()->openPage({.page = "panel.html", .url = {}, .options = {}, .proofs = proofs, .windows = shown});
            requireEqual(journal.take(), std::vector<std::string>{"presented Panel", "presented Panel"});
        });
        then("a page opened from a second window is one more of the first, and outlives it", [&] {
            proofs->windows().front()->openPage(
                {.page = "deeper.html", .url = "http://127.0.0.1:9002/deeper.html", .options = {.title = "Deeper"}, .proofs = proofs, .windows = shown});
            require(shown->holderOf("deeper.html") == first.hosted);
            require(first.hosted->closePage("panel.html"));
            loop.runUntilIdle();
            require(shown->control("deeper.html").get().has_value());
        });
        then("the page is told before its window goes, and the window is destroyed out of its own callback", [&] {
            journal.entries.clear();
            require(first.hosted->closePage("panel.html"));
            requireEqual(told, std::vector<std::string>{"panel.html"});
            requireEqual(journal.entries, std::vector<std::string>{"view destroyed"});
            require(proofs->windows().empty());
            requireEqual(journal.alive, 2);
            require(!first.hosted->closePage("panel.html"));
            loop.runUntilIdle();
            requireEqual(journal.alive, 1);
            open("panel.html", {.title = "Back"});
            require(shown->control("panel.html").get().has_value());
        });
        then("under a menu, a window that closed is destroyed later", [&] {
            FakeWindow::menus = 1;
            require(first.hosted->closePage("panel.html"));
            loop.runUntilIdle();
            requireEqual(journal.alive, 2);
            requireEqual(first.settlements, 1);
            FakeWindow::menus = 0;
            pages->settle();
            requireEqual(journal.alive, 1);
        });
        then("they close with the first window, which opens no other", [&] {
            open("two.html");
            pages->closeAll();
            requireEqual(told.size(), std::size_t{2});
            requireThrows<std::logic_error>([&] {
                open("three.html");
            });
            pages.reset();
            requireEqual(journal.alive, 1);
            loop.runUntilIdle();  // what was posted for them finds nothing
        });
        then("once the first window has closed, its handle refuses instead of reaching it", [&] {
            first.hosted->retract();
            requireThrows<std::logic_error>([&] {
                open("three.html");
            });
            require(!first.hosted->closePage("panel.html"));
            require(first.hosted->control().get().error() == WindowFailure::closed);
        });
        then("another thread is refused", [&] {
            bool refused = false;
            std::thread([&] {
                try {
                    open("three.html");
                } catch (const std::logic_error&) {
                    refused = !first.hosted->closePage("panel.html");
                }
            }).join();
            require(refused);
        });
        then("a window that shows nothing leaves nothing", [&] {
            FakeWindow::failsToMount = true;
            requireThrows<std::runtime_error>([&] {
                open("broken.html");
            });
            FakeWindow::failsToMount    = false;
            FakeWindow::closesWhenShown = true;
            requireThrows<std::runtime_error>([&] {
                open("broken.html");
            });
            FakeWindow::closesWhenShown = false;
            requireEqual(proofs->windows().size(), std::size_t{1});
            loop.runUntilIdle();
            requireEqual(journal.alive, 2);
            open("broken.html", {.title = "Mended"});
            require(shown->control("broken.html").get().has_value());
        });
      }
};

const Scenario keptPlacementOfAPage{
    "A second window of a hosted one takes back the placement it had",
    {"graphics", "window-control"},
    [] {
        FakeWindow::menus           = 0;
        FakeWindow::failsToMount    = false;
        FakeWindow::closesWhenShown = false;
        const webfront::test::TemporaryDirectory folder;
        TestLoop                                 loop;
        Journal                                  journal;
        const auto                               proofs = std::make_shared<ViewProofs>();
        const auto                               shown  = std::make_shared<HostedPages>();
        FakeWindow                               first{journal, loop, "first"};
        PageWindows<FakeWindow>                  pages{first, first.hosted};
        const HostedPage                         wanted{
            .page    = "panel.html",
            .url     = "http://127.0.0.1:9002/panel.html",
            .options = {.width = 320, .height = 200, .rememberAs = "panel", .stateDirectory = folder.path()},
            .proofs  = proofs,
            .windows = shown};
        const auto placement = [&] {
            return shown->control("panel.html").get().value()->placement().value();
        };
        pages.open(wanted);
        require(!placement().x);
        shown->control("panel.html").get().value()->move(40, 50).value();
        shown->control("panel.html").get().value()->resize(400, 300).value();
        require(pages.close("panel.html"));
        pages.open(wanted);
        const auto back = placement();
        require(back.x == 40 && back.y == 50 && back.width == 400 && back.height == 300);
        // On a screen that is gone, only the size comes back.
        shown->control("panel.html").get().value()->move(5000, 50).value();
        require(pages.close("panel.html"));
        pages.open(wanted);
        require(!placement().x && placement().width == 400);
      }
};
