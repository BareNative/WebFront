// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/web
// Role: Real events of a private headless GNOME Shell (Clutter virtual devices), for the GTK window tests under Wayland.
// Thread: ui-loop | Alloc: unrestricted
// LLM: same interface as xinject::Pointer; refuses to run unless WEBFRONT_TEST_GNOME_SHELL=1 says the session is its own (WithGnomeShell.sh)

#pragma once

#include <chrono>
#include <cstdlib>
#include <functional>
#include <future>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace shellinject {

/// Events made by the compositor itself, which take the ordinary path to a Wayland client, as a user's do. They are asked
/// through `org.gnome.Shell.Eval`, which only a shell started with `--unsafe-mode` answers: a private one, never a desktop's.
class Pointer {
public:
    std::function<void(std::chrono::milliseconds)>                pump;
    std::function<std::optional<std::string>(const std::string&)> evaluate;
    int                                                           offsetX{0}, offsetY{0};  ///< Stage position of the page's origin.

    Pointer(std::function<void(std::chrono::milliseconds)> pumpFor, std::function<std::optional<std::string>(const std::string&)> script)
        : pump(std::move(pumpFor)), evaluate(std::move(script)) {
        const char* isPrivate = std::getenv("WEBFRONT_TEST_GNOME_SHELL");
        if (!isPrivate || std::string_view(isPrivate) != "1")
            throw std::runtime_error("this mode injects compositor events: it runs only under WithGnomeShell.sh");
        shell("const Clutter = imports.gi.Clutter; const seat = Clutter.get_default_backend().get_default_seat();"
              "if (!globalThis.wfPointer) globalThis.wfPointer = seat.create_virtual_device(Clutter.InputDeviceType.POINTER_DEVICE);"
              "if (!globalThis.wfTouch) globalThis.wfTouch = seat.create_virtual_device(Clutter.InputDeviceType.TOUCHSCREEN_DEVICE);"
              "if (!globalThis.wfKeyboard) globalThis.wfKeyboard = seat.create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE); 'ok'");
    }

    /// Finds where the page is: the pointer goes to (`windowX`, `windowY`) of the focused window and the page says what it saw.
    std::string calibrate(int windowX = 500, int windowY = 400) {
        static_cast<void>(evaluate("window.pointerAt = ''; addEventListener('mousemove', (e) => { window.pointerAt = e.clientX + ' ' + e.clientY; }); 'ok'"));
        for (int attempt = 0; attempt < 30; ++attempt) {
            settle(100);
            std::istringstream frame{shell("const r = global.display.focus_window?.get_frame_rect(); r ? r.x + ' ' + r.y : ''")};
            int                left = 0, top = 0;
            if (!(frame >> left >> top))
                continue;  // the window is not focused yet
            const int rootX = left + windowX + attempt % 2, rootY = top + windowY;
            motionTo(rootX, rootY);
            settle(100);
            const auto seen = evaluate("window.pointerAt");
            if (seen && !seen->empty()) {
                std::istringstream values{*seen};
                int                x = 0, y = 0;
                values >> x >> y;
                offsetX = rootX - x;
                offsetY = rootY - y;
                return {};
            }
        }
        return "the page never saw the pointer";
    }
    void moveTo(double x, double y) {
        motionTo(offsetX + static_cast<int>(x), offsetY + static_cast<int>(y));
        settle();
    }
    /// Buttons numbered as X does: 1 the primary one, 4 and 5 a notch of the wheel up and down.
    void press(unsigned which, double x, double y) {
        moveTo(x, y);
        if (which == 4 || which == 5) {
            shell(std::string("wfPointer.notify_discrete_scroll(GLib.get_monotonic_time(), imports.gi.Clutter.ScrollDirection.") + (which == 4 ? "UP" : "DOWN")
                  + ", imports.gi.Clutter.ScrollSource.WHEEL); 'ok'");
        } else {
            button(which, true);
            settle(30);
            button(which, false);
        }
        settle();
    }
    void drag(double x, double y, double toX, double toY) {
        moveTo(x, y);
        button(1, true);
        settle();
        for (int step = 1; step <= 4; ++step)
            moveTo(x + (toX - x) * step / 4, y + (toY - y) * step / 4);
        button(1, false);
        settle();
    }
    void hold(double x, double y) {
        moveTo(x, y);
        button(1, true);
        settle();
    }
    void release() {
        button(1, false);
        settle();
    }
    /// Presses or releases the primary button where the pointer is, without waiting: the time the compositor made the event, in
    /// microseconds of CLOCK_MONOTONIC. It keeps nothing of this object, so another thread may call it while the window's loop turns.
    std::int64_t stamped(bool down) {
        return std::stoll(shell(std::string("const t = GLib.get_monotonic_time(); wfPointer.notify_button(t, 1, imports.gi.Clutter.ButtonState.")
                                + (down ? "PRESSED" : "RELEASED") + "); String(t)"));
    }
    /// One finger of a touch screen: 'd' down, 'm' moved, 'u' up.
    void touch(int finger, char what, double x, double y) {
        const auto slot = std::to_string(finger), at = std::to_string(offsetX + x) + ", " + std::to_string(offsetY + y);
        shell("wfTouch."
              + (what == 'u' ? "notify_touch_up(GLib.get_monotonic_time(), " + slot
                             : (what == 'd' ? "notify_touch_down" : "notify_touch_motion") + ("(GLib.get_monotonic_time(), " + slot + ", " + at))
              + "); 'ok'");
        settle();
    }
    /// What an input method of the session says to the field that has the focus, through the text input protocol of Wayland.
    void compose(const std::string& text) {
        shell("Main.inputMethod.set_preedit_text('" + text + "', " + std::to_string(text.size()) + ", " + std::to_string(text.size())
              + ", imports.gi.Clutter.PreeditResetMode.CLEAR); 'ok'");
        settle(200);
    }
    void commit(const std::string& text) {
        shell("Main.inputMethod.set_preedit_text(null, 0, 0, imports.gi.Clutter.PreeditResetMode.CLEAR); Main.inputMethod.commit('" + text + "'); 'ok'");
        settle(200);
    }
    /// What the accessibility bus of the session tells of this application, as a screen reader reads it: one "role name" a line.
    /// The window answers part of it itself, so its loop turns meanwhile.
    std::string accessible() {
        auto tree = std::async(std::launch::async, [] {
            const auto answer = gdbus({"call", "--session", "--dest", "org.a11y.Bus", "--object-path", "/org/a11y/bus", "--method", "org.a11y.Bus.GetAddress"});
            std::string found;
            if (answer.size() > 6)  // ('unix:path=...',)
                walk(answer.substr(2, answer.rfind('\'') - 2), "org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root", 0, found);
            return found;
        });
        while (tree.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            settle(10);
        return tree.get();
    }
    void tap(unsigned long keysym) {
        key(keysym, true);
        key(keysym, false);
        settle();
    }
    void chord(unsigned long modifier, unsigned long keysym) {
        key(modifier, true);
        tap(keysym);
        key(modifier, false);
        settle();
    }
    /// Asks the shell to put the focused window on a monitor, numbered from 0; false while no window has the focus.
    bool moveToMonitor(int index) {
        return shell("const w = global.display.focus_window; if (w) w.move_to_monitor(" + std::to_string(index) + "); w ? 'moved' : 'none'") == "moved";
    }
    /// Gives the session the monitors `wanted` only, each with its scale, side by side in the order the shell lists them, as its
    /// settings do. Returns why the compositor refused, empty when it did not.
    std::string useMonitors(const std::vector<std::pair<int, double>>& wanted) {
        std::string list;
        for (const auto& [index, scale] : wanted)
            list += "[" + std::to_string(index) + "," + std::to_string(scale) + "],";
        shell("globalThis.wfMonitors = 'asked'; const {Gio, GLib} = imports.gi; const name = 'org.gnome.Mutter.DisplayConfig';"
              "const call = (method, value) => new Promise((done, failed) => Gio.DBus.session.call(name, '/org/gnome/Mutter/DisplayConfig', name, method,"
              " value, null, 0, -1, null, (bus, result) => { try { done(bus.call_finish(result)); } catch (error) { failed(error); } }));"
              "call('GetCurrentState', null).then((state) => { const [serial, monitors] = state.recursiveUnpack(); let x = 0;"
              " const logical = ["
              + list
              + "].map(([index, scale], position) => { const [[connector], modes] = monitors[index];"
                " const mode = modes.find((one) => one[6]['is-current'] || one[6]['is-preferred']) ?? modes[0]; const left = x; x += mode[1] / scale;"
                " return [left, 0, scale, 0, position === 0, [[connector, mode[0], {}]]]; });"
                " return call('ApplyMonitorsConfig', new GLib.Variant('(uua(iiduba(ssa{sv}))a{sv})', [serial, 1, logical, {'layout-mode': "
                "GLib.Variant.new_uint32(1)}])); })"
                ".then(() => { globalThis.wfMonitors = 'done'; }, (error) => { globalThis.wfMonitors = String(error); }); 'ok'");
        for (int attempt = 0; attempt < 100; ++attempt) {
            settle(50);
            if (const auto answer = shell("globalThis.wfMonitors"); answer != "asked")
                return answer == "done" ? std::string{} : answer;
        }
        return "no answer";
    }
    /// The window loses the keyboard, then gets it back.
    void takeFocus() {
        shell("globalThis.wfWindow = global.display.focus_window; wfWindow.minimize(); 'ok'");
        settle(300);
    }
    void giveFocusBack() {
        shell("wfWindow.unminimize(); wfWindow.activate(global.get_current_time()); 'ok'");
        settle(500);
    }

private:
    void settle(int milliseconds = 60) {
        pump(std::chrono::milliseconds(milliseconds));
    }
    void motionTo(int x, int y) {
        shell("wfPointer.notify_absolute_motion(GLib.get_monotonic_time(), " + std::to_string(x) + ", " + std::to_string(y) + "); 'ok'");
    }
    void button(unsigned which, bool down) {
        shell("wfPointer.notify_button(GLib.get_monotonic_time(), " + std::to_string(which) + ", imports.gi.Clutter.ButtonState."
              + (down ? "PRESSED" : "RELEASED") + "); 'ok'");
    }
    void key(unsigned long keysym, bool down) {
        shell("wfKeyboard.notify_keyval(GLib.get_monotonic_time(), " + std::to_string(keysym) + ", imports.gi.Clutter.KeyState."
              + (down ? "PRESSED" : "RELEASED") + "); 'ok'");
    }

    /// Runs `script` in the shell and gives what it answered, without the quotes of a string. The window's loop keeps turning:
    /// the compositor waits for this client while it handles some of these requests.
    static std::string shell(const std::string& script) {
        const auto answer = gdbus({"call",
                                   "--session",
                                   "--timeout",
                                   "20",
                                   "--dest",
                                   "org.gnome.Shell",
                                   "--object-path",
                                   "/org/gnome/Shell",
                                   "--method",
                                   "org.gnome.Shell.Eval",
                                   script});
        if (!answer.starts_with("(true, "))
            throw std::runtime_error("the shell did not run: " + script + " -> " + answer);
        // (true, '"text"') for a string, (true, '42') for another value.
        auto value = answer.substr(7, answer.rfind(')') - 7);
        for (const char quote : {'\'', '"'})
            if (value.size() >= 2 && value.front() == quote && value.back() == quote)
                value = value.substr(1, value.size() - 2);
        return value;
    }

    /// What `gdbus` printed, empty when it failed.
    static std::string gdbus(std::vector<std::string> words) {
        words.insert(words.begin(), "gdbus");
        int output[2];
        if (pipe(output) != 0)
            throw std::runtime_error("no pipe for gdbus");
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions, output[0]);
        posix_spawn_file_actions_addclose(&actions, output[1]);
        std::vector<char*> arguments;
        for (auto& word : words)
            arguments.push_back(word.data());
        arguments.push_back(nullptr);
        pid_t      child   = 0;
        const bool spawned = posix_spawnp(&child, "gdbus", &actions, nullptr, arguments.data(), environ) == 0;
        posix_spawn_file_actions_destroy(&actions);
        close(output[1]);
        std::string answer;
        int         status = 0;
        if (spawned) {
            char block[256];
            for (ssize_t count = 0; (count = read(output[0], block, sizeof block)) > 0;)
                answer.append(block, static_cast<std::size_t>(count));
            waitpid(child, &status, 0);
        }
        close(output[0]);
        return spawned && status == 0 ? answer : std::string{};
    }

    /// Follows the accessibility tree from one object, a line "role name" each; the roles are the numbers of AT-SPI.
    static void walk(const std::string& bus, const std::string& owner, const std::string& path, int depth, std::string& found) {
        const auto ask = [&](std::vector<std::string> method) {
            std::vector<std::string> words{"call", "--address", bus, "--timeout", "5", "--dest", owner, "--object-path", path, "--method"};
            words.insert(words.end(), method.begin(), method.end());
            return gdbus(std::move(words));
        };
        const auto role = ask({"org.a11y.atspi.Accessible.GetRole"});                                         // (uint32 43,)
        const auto name = ask({"org.freedesktop.DBus.Properties.Get", "org.a11y.atspi.Accessible", "Name"});  // (<'go'>,)
        if (role.empty() || name.size() < 7 || name == "(<'gnome-shell'>,)\n" || depth > 24)
            return;
        found                    += role.substr(8, role.rfind(',') - 8) + ' ' + name.substr(3, name.rfind('>') - 4) + '\n';
        const auto       children = ask({"org.a11y.atspi.Accessible.GetChildren"});  // ([(':1.4', objectpath '/a/b'), (':1.4', '/a/c')],)
        const std::regex object{"\\('([^']+)', (?:objectpath )?'([^']+)'\\)"};
        for (auto child = std::sregex_iterator(children.begin(), children.end(), object); child != std::sregex_iterator{}; ++child)
            walk(bus, (*child)[1], (*child)[2], depth + 1, found);
    }
};

}  // namespace shellinject
