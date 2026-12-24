// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — test/unit
// Role: Shortcuts, menus, kept placements and the publication of a WindowControl, without a window.
// Thread: thread-safe | Alloc: unrestricted
// LLM: the engines' behaviour is tested in test/web (window-services, window-persistence, window-menu)

#include "TemporaryDirectory.hpp"
#include <webfront/frontend/WindowControl.hpp>
#include <webfront/services/window/WindowService.hpp>
#include <webfront/testing/Bdd.hpp>

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::frontend;
using webfront::WindowOptions;

namespace {
struct BareWindow : WindowControl {
    WindowFeatures features() override {
        return {};
    }
    std::expected<WindowPlacement, WindowFailure> placement() override {
        return WindowPlacement{.width = 10, .height = 10};
    }
};
}  // namespace

const Scenario shortcuts{"menu shortcuts", {"window-control"}, [] {
                             require(parseShortcut("Ctrl+Shift+S") == Shortcut{.control = true, .shift = true, .key = "s"});
                             require(parseShortcut("alt+F4") == Shortcut{.alt = true, .key = "f4"});
                             require(parseShortcut("F5") == Shortcut{.key = "f5"});
                             require(parseShortcut("Meta+Enter") == Shortcut{.meta = true, .key = "enter"});
                             require(parseShortcut("CmdOrCtrl+Q").has_value());
                             for (const auto* refused : {"", "s", "Shift+S", "Ctrl+", "Ctrl+F13", "Hyper+S", "Ctrl+Save", "Enter"})
                                 check(!parseShortcut(refused));
                         }};

const Scenario titles{"the titles a window takes", {"window-control"}, [] {
                          for (const auto* accepted : {"",
                                                       "Untitled",
                                                       "blink.hex \xE2\x80\x94 \xC3\xA9"
                                                       "dit\xC3\xA9",
                                                       "\xF0\x9F\x94\xA7 bench"})
                              check(validTitle(accepted));
                          check(validTitle(std::string(maximumTitleSize, 'x')));
                          check(!validTitle(std::string(maximumTitleSize + 1, 'x')));
                          check(!validTitle(std::string_view("cut\0here", 8)));
                          // A second line, a tab, DEL, a C1 control, a lone continuation, a truncated sequence, an overlong
                          // form, a surrogate and a point beyond Unicode.
                          for (const auto* refused :
                               {"two\nlines", "a\tb", "\x7F", "\xC2\x85", "\x80", "\xE2\x80", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80"})
                              check(!validTitle(refused));
                          BareWindow bare;
                          check(bare.title().error() == WindowFailure::unsupported);
                          check(bare.setTitle("Untitled").error() == WindowFailure::unsupported);
                          check(!bare.features().title);
                          check(bare.screenAreas().error() == WindowFailure::unsupported);
                          check(!bare.features().screens);
                      }};

const Scenario fileDialogs{"the file dialogs a window shows", {"window-control"}, [] {
                               using Kind                       = FileDialog::Kind;
                               const std::filesystem::path home = std::filesystem::temp_directory_path();
                               check(validFileDialog({}));
                               check(validFileDialog({
                                   .kind      = Kind::openMany,
                                   .title     = "Load firmware",
                                   .filters   = {{"Firmware", {"hex", "elf", "bin"}}, {"Intel HEX", {"hex"}}},
                                   .directory = home
                               }));
                               check(validFileDialog({.kind = Kind::save, .filters = {{"Trace", {"vcd"}}}, .suggestedName = "trace \xC3\xA9t\xC3\xA9.vcd"}));
                               check(validFileDialog({.kind = Kind::folder, .title = "Project folder", .directory = home}));
                               // A second line in the title, a filter without a name or without an extension, an extension
                               // that is a pattern, a dotted one or too long, a name the filter syntaxes would cut.
                               check(!validFileDialog({.title = "two\nlines"}));
                               check(!validFileDialog({.filters = {{"", {"hex"}}}}));
                               check(!validFileDialog({.filters = {{"Firmware", {}}}}));
                               check(!validFileDialog({.filters = {{"Firmware", {"*"}}}}));
                               check(!validFileDialog({.filters = {{"Firmware", {".hex"}}}}));
                               check(!validFileDialog({.filters = {{"Firmware", {""}}}}));
                               check(!validFileDialog({.filters = {{"Firmware", {std::string(maximumExtensionSize + 1, 'x')}}}}));
                               check(!validFileDialog({.filters = {{"Firmware|*.exe", {"hex"}}}}));
                               check(!validFileDialog({.filters = std::vector<FileFilter>(maximumFileFilters + 1, FileFilter{"Firmware", {"hex"}})}));
                               // A folder has no kinds of files; only a save proposes a name, which is not a path.
                               check(!validFileDialog({.kind = Kind::folder, .filters = {{"Firmware", {"hex"}}}}));
                               check(!validFileDialog({.kind = Kind::open, .suggestedName = "a.hex"}));
                               for (const auto* refused : {"../a.hex", "dir/a.hex", "dir\\a.hex", "C:a.hex", "..", ".", "a\nb"})
                                   check(!validFileDialog({.kind = Kind::save, .suggestedName = refused}));
                               check(!validFileDialog({.kind = Kind::save, .suggestedName = std::string(maximumSuggestedName + 1, 'x')}));
                               check(!validFileDialog({.directory = "relative/folder"}));

                               BareWindow bare;
                               check(!bare.features().fileDialogs);
                               int answers = 0;
                               check(bare.showFileDialog({},
                                                         [&](auto) {
                                                             ++answers;
                                                         })
                                         .error()
                                     == WindowFailure::unsupported);
                               check(bare.showFileDialog({.title = "two\nlines"},
                                                         [&](auto) {
                                                             ++answers;
                                                         })
                                         .error()
                                     == WindowFailure::invalid);
                               check(bare.showFileDialog({}, {}).error() == WindowFailure::invalid);
                               checkEqual(answers, 0);
                               // The test injection answers in place of the system, once, with what it is asked.
                               std::vector<std::filesystem::path> chosen;
                               bare.answerFileDialog = [&](const FileDialog& asked) {
                                   return asked.kind == Kind::save ? std::vector{home / asked.suggestedName} : std::vector<std::filesystem::path>{};
                               };
                               require(bare.showFileDialog({.kind = Kind::save, .suggestedName = "trace.vcd"},
                                                           [&](auto paths) {
                                                               ++answers;
                                                               chosen = std::move(paths);
                                                           })
                                           .has_value());
                               checkEqual(answers, 1);
                               require(chosen.size() == 1);
                               check(chosen.front() == home / "trace.vcd");
                               require(bare.showFileDialog({},
                                                           [&](auto paths) {
                                                               ++answers;
                                                               chosen = std::move(paths);
                                                           })
                                           .has_value());
                               checkEqual(answers, 2);
                               check(chosen.empty());
                               // An invalid request is refused before the injection is asked.
                               check(bare.showFileDialog({.kind = Kind::open, .suggestedName = "a.hex"},
                                                         [&](auto) {
                                                             ++answers;
                                                         })
                                         .error()
                                     == WindowFailure::invalid);
                               checkEqual(answers, 2);
                           }};

const Scenario globalShortcuts{"global shortcuts every toolkit can register", {"window-control"}, [] {
                                   require(validGlobalShortcuts({
                                       {.id = "show", .shortcut = "CmdOrCtrl+Shift+K"},
                                       {.id = "hide",                .shortcut = "F9"}
                                   }));
                                   check(validGlobalShortcuts({}));
                                   check(!validGlobalShortcuts({
                                       {.id = "", .shortcut = "F9"}
                                   }));
                                   check(!validGlobalShortcuts({
                                       {.id = "a", .shortcut = "F9"},
                                       {.id = "a", .shortcut = "F8"}
                                   }));
                                   check(!validGlobalShortcuts({
                                       {.id = "a", .shortcut = "K"}
                                   }));
                                   check(!validGlobalShortcuts({
                                       {.id = "a",    .shortcut = "Ctrl+K"},
                                       {.id = "b", .shortcut = "control+k"}
                                   }));
                                   // The page's selection reaches the handler through activate(global), as the key would.
                                   struct Window : BareWindow {
                                       WindowStatus setGlobalShortcuts(const std::vector<GlobalShortcut>& list, Selected selected) override {
                                           globals        = list;
                                           globalSelected = std::move(selected);
                                           return {};
                                       }
                                       WindowStatus activate(MenuSource source, std::string_view id) override {
                                           return source == MenuSource::global ? activateGlobal(id) : unsupported();
                                       }
                                   } window;
                                   std::string pressed;
                                   require(window.setGlobalShortcuts(
                                       {
                                           {.id = "show", .shortcut = "F9"}
                                   },
                                       [&](const std::string& id) {
                                           pressed = id;
                                       }));
                                   require(window.activate(MenuSource::global, "show"));
                                   checkEqual(pressed, std::string("show"));
                                   check(window.activate(MenuSource::global, "absent").error() == WindowFailure::invalid);
                               }};

const Scenario menus{"menus every toolkit can build", {"window-control"}, [] {
                         require(validMenu({
                             {.label = "File", .items = {{.id = "save", .label = "Save", .shortcut = "Ctrl+S"}, {.separator = true}}}
                         }));
                         check(!validMenu({
                             {.id = "a",     .label = "A"},
                             {.id = "a", .label = "Twice"}
                         }));
                         check(!validMenu({{.label = "No id"}}));
                         check(!validMenu({{.id = "a"}}));
                         check(!validMenu({
                             {.id = "a", .label = "A", .shortcut = "S"}
                         }));
                         webfront::Menu deep{
                             {.id = "leaf", .label = "Leaf"}
                         };
                         for (int level = 0; level < 4; ++level)
                             deep = {
                                 {.label = "Level", .items = deep}
                             };
                         check(!validMenu(deep));
                     }};

const Scenario disabledSubmenus{"what is under a disabled submenu is disabled", {"window-control"}, [] {
                                    const auto menu = withInheritedState({
                                        {.label = "Off", .enabled = false, .items = {{.label = "Sub", .items = {{.id = "a", .label = "A"}}}}},
                                        {.label = "On", .items = {{.id = "b", .label = "B"}}}
                                    });
                                    check(!menu[0].items[0].enabled);
                                    check(!menu[0].items[0].items[0].enabled);
                                    check(menu[1].items[0].enabled);
                                }};

const Scenario serviceMenus{"the flat menu of the window service", {"window-control"}, [] {
                                using Service   = webfront::services::Window<webfront::WebFront>;
                                const auto menu = Service::menuOf({
                                    {0,     "", "File",       "", 0},
                                    {1, "save", "Save", "Ctrl+S", 1},
                                    {1, "wrap", "Wrap",       "", 6},
                                    {0, "help", "Help",       "", 0}
                                });
                                requireEqual(menu.size(), 2u);
                                requireEqual(menu[0].items.size(), 2u);
                                check(!menu[0].items[0].enabled);
                                check(menu[0].items[1].checkable && menu[0].items[1].checked);
                                for (const auto& entries : {
                                         Service::Entries{{1, "a", "A", "", 0}},
                                         Service::Entries{{0, "a", "A", "", 0}, {2, "b", "B", "", 0}}
                                }) {
                                    bool refused = false;
                                    try {
                                        static_cast<void>(Service::menuOf(entries));
                                    } catch (const webfront::BridgeError&) {
                                        refused = true;
                                    }
                                    check(refused);
                                }
                            }};

const Scenario keptPlacement{"the kept placement of a window", {"window-control"}, [] {
                                 webfront::test::TemporaryDirectory directory;
                                 WindowOptions                      options{.rememberAs = "main", .stateDirectory = directory.path()};
                                 check(!loadPlacement(options));
                                 savePlacement(options, {.x = -20, .y = 40, .width = 640, .height = 480});
                                 const auto saved = loadPlacement(options);
                                 require(saved.has_value());
                                 check(*saved == WindowPlacement{.x = -20, .y = 40, .width = 640, .height = 480});

                                 // A maximized window that tells no position keeps the former one.
                                 savePlacement(options, {.width = 600, .height = 400, .maximized = true});
                                 require(loadPlacement(options) == WindowPlacement{.x = -20, .y = 40, .width = 600, .height = 400, .maximized = true});
                                 const auto restored = restoredOptions(options, loadPlacement(options));
                                 check(restored.width == 600 && restored.height == 400 && restored.maximized);

                                 for (const auto* name : {"", "../escape", ".hidden", "a/b"}) {
                                     options.rememberAs = name;
                                     check(!placementFile(options));
                                 }
                                 for (const auto* text : {"", "{}", "[1]", "{\"width\":-1,\"height\":5}", "{\"width\":10,"})
                                     check(!decodePlacement(text));
                             }};

const Scenario reachablePlacement{"a placement on a screen that is gone is not applied", {"window-control"}, [] {
                                      const std::array screens{
                                          ScreenArea{0, 0, 1920, 1080}
                                      };
                                      check(reachable({.x = 100, .y = 100, .width = 800, .height = 600}, screens));
                                      check(!reachable({.x = 2500, .y = 100, .width = 800, .height = 600}, screens));
                                      check(!reachable({.x = 100, .y = -400, .width = 800, .height = 600}, screens));
                                      check(!reachable({.width = 800, .height = 600}, screens));
                                  }};

const Scenario reachableOnSeveralMonitors{"a placement follows the monitors, not their bounding box", {"window-control"}, [] {
                                              // A monitor left of the primary one (negative origin) and a smaller one above-right, with a gap.
                                              const std::array screens{
                                                  ScreenArea{-1280,    0, 1280, 1024},
                                                  ScreenArea{    0,    0, 1920, 1080},
                                                  ScreenArea{ 2200, -300,  800,  600}
                                              };
                                              check(reachable({.x = -1200, .y = 50, .width = 800, .height = 600}, screens));
                                              check(reachable({.x = 2300, .y = -200, .width = 600, .height = 400}, screens));
                                              // In the gap between the second and third monitors, and under the third one.
                                              check(!reachable({.x = 1960, .y = 100, .width = 200, .height = 200}, screens));
                                              check(!reachable({.x = 2300, .y = 500, .width = 600, .height = 400}, screens));
                                              // Left of every monitor, and no monitor at all.
                                              check(!reachable({.x = -2000, .y = 100, .width = 400, .height = 300}, screens));
                                              check(!reachable({.x = 100, .y = 100, .width = 400, .height = 300}, std::span<const ScreenArea>{}));
                                          }};

const Scenario waylandSessions{"a Wayland session is recognized from its type", {"window-control"}, [] {
                                   check(waylandSession("wayland"));
                                   check(!waylandSession("x11"));
                                   check(!waylandSession(""));
                               }};

const Scenario closedWindows{"the handlers of closed windows are told once per window, while they are subscribed", {"window-control"}, [] {
                                 SecondaryWindowControls  controls{UIExecutor{}};
                                 BareWindow               scope, newer;
                                 std::vector<std::string> first, second;
                                 auto                     one = controls.whenClosed([&](const std::string& page) {
                                     first.push_back(page);
                                 });
                                 {
                                     const auto two = controls.whenClosed([&](const std::string& page) {
                                         second.push_back(page);
                                     });
                                     controls.publish("scope.html", scope);
                                     controls.retract("scope.html", scope);
                                     controls.retract("scope.html", scope);  // the destruction of a window that already closed
                                 }
                                 requireEqual(first.size(), std::size_t{1});
                                 requireEqual(first.front(), std::string("scope.html"));
                                 requireEqual(second.size(), std::size_t{1});
                                 // A window that is no longer the page's tells nothing; the subscription that ended neither.
                                 controls.publish("scope.html", scope);
                                 controls.publish("scope.html", newer);
                                 controls.retract("scope.html", scope);
                                 requireEqual(first.size(), std::size_t{1});
                                 controls.retract("scope.html", newer);
                                 requireEqual(first.size(), std::size_t{2});
                                 requireEqual(second.size(), std::size_t{1});
                                 // A handler may end its own subscription, and still reads what it captured afterwards.
                                 one = controls.whenClosed([&, kept = std::string(64, 'k')](const std::string&) {
                                     one.reset();
                                     requireEqual(kept, std::string(64, 'k'));
                                     first.clear();
                                 });
                                 controls.publish("a.html", scope);
                                 controls.retract("a.html", scope);
                                 check(first.empty());
                                 check(!one);
                                 controls.publish("a.html", scope);
                                 controls.retract("a.html", scope);
                                 check(first.empty());
                                 // A handler that throws does not keep the next one from being told.
                                 const auto thrower = controls.whenClosed([](const std::string&) {
                                     throw std::runtime_error("refused");
                                 });
                                 const auto after   = controls.whenClosed([&](const std::string& page) {
                                     first.push_back(page);
                                 });
                                 controls.publish("b.html", scope);
                                 controls.retract("b.html", scope);
                                 requireEqual(first.size(), std::size_t{1});
                             }};

const Scenario controlDefaults{"what a toolkit does not do is unsupported", {"window-control"}, [] {
                                   BareWindow window;
                                   check(window.move(1, 1).error() == WindowFailure::unsupported);
                                   check(window.setMenu({}, {}).error() == WindowFailure::unsupported);
                                   check(window
                                             .showContextMenu(
                                                 {
                                                     {.id = "a", .label = "A"}
                                   },
                                                 0,
                                                 0,
                                                 [](auto) { })
                                             .error()
                                         == WindowFailure::unsupported);
                                   check(window.showContextMenu({}, 0, 0, [](auto) { }).error() == WindowFailure::invalid);
                                   std::string chosen;
                                   window.answerContextMenu = [](const webfront::Menu& menu) {
                                       return std::optional<std::string>{menu.back().id};
                                   };
                                   require(window
                                               .showContextMenu(
                                                   {
                                                       {.id = "a", .label = "A"}
                                   },
                                                   0,
                                                   0,
                                                   [&](auto id) {
                                                       chosen = id.value_or("");
                                                   })
                                               .has_value());
                                   checkEqual(chosen, std::string("a"));
                                   check(WindowControlRef{}.get().error() == WindowFailure::unsupported);
                               }};
