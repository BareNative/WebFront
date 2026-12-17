// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: One page and one list of scenarios that every surface adapter runs with real events, so that HTML keeps its behaviour.
// Thread: ui-loop | Alloc: unrestricted
// LLM: an adapter gives its injectors; what it cannot inject is reported "NOT RUN", never passed (#999)

#pragma once

#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace inputregression {

/// What an adapter's test can do with real events. Positions are CSS pixels of the page. An empty function is a device or an
/// action the test cannot inject: its scenarios are reported as not run.
struct Desktop {
    std::function<std::optional<std::string>(const std::string&)>   evaluate;
    std::function<void(std::chrono::milliseconds)>                  pump;
    std::function<void(double x, double y)>                         click;
    std::function<void(double x, double y, double toX, double toY)> drag{};
    std::function<void(double x, double y)>                         wheelDown{};
    std::function<void(char letter)>                                type{};
    std::function<void()>                                           tab{};
    std::function<void()>                                           arrowRight{};
    std::function<void()>                                           shortcut{};  ///< Control or Command with K.
    /// The keys go to whichever window has the keyboard: when the page saw none, the case did not run.
    bool keysNeedTheForeground{false};
};

/// The page. It fits 240 by 330, so it is the same in a side panel and over a scene.
inline std::string page(bool transparent) {
    const std::string background = transparent ? "transparent" : "#ffffff";
    return "<!doctype html><html lang='en' style='background:" + background
           + "'><head><title>input regression</title><style>"
             "body{margin:0;background:"
           + background
           + ";font:13px sans-serif}"
             "body>*{position:absolute;left:8px;box-sizing:border-box;margin:0}"
             "#go{top:8px;width:80px;height:28px}#first{top:40px;width:150px;height:22px}#second{top:66px;width:150px;height:22px}"
             "#text{top:92px;width:220px;height:20px;line-height:20px;white-space:nowrap;background:#fff;user-select:text;-webkit-user-select:text}"
             "#choice{top:116px;width:120px;height:22px}#panel{top:142px;width:200px;height:50px;overflow:auto;background:#eee}"
             "#open{top:196px;width:80px;height:26px}#scene{top:228px;width:200px;height:90px;background:#246;touch-action:none}"
             "</style></head><body>"
             "<button id='go'>go</button><input id='first'><input id='second'>"
             "<p id='text'>select these words with the pointer</p>"
             "<select id='choice'><option>alpha</option><option>bravo</option></select>"
             "<div id='panel'><div style='height:400px'>scroll</div></div>"
             "<button id='open'>modal</button>"
             "<div id='scene' role='application' tabindex='0' aria-label='3D scene: arrow keys turn the camera'></div>"
             "<dialog id='dialog'><button id='close'>close</button></dialog>"
             "<script>window.seen={go:0,down:0,up:0,wheel:0,camera:0,keys:0,shortcut:0};"
             "const at=id=>document.getElementById(id);"
             "at('go').onclick=()=>{seen.go++};at('open').onclick=()=>at('dialog').showModal();at('close').onclick=()=>at('dialog').close();"
             "at('scene').addEventListener('pointerdown',()=>{seen.down++});at('scene').addEventListener('pointerup',()=>{seen.up++});"
             "at('scene').addEventListener('wheel',e=>{seen.wheel++;e.preventDefault()},{passive:false});"
             "at('scene').addEventListener('keydown',e=>{if(e.key==='ArrowRight'){seen.camera++;e.preventDefault()}});"
             "addEventListener('keydown',e=>{seen.keys++;if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==='k'){seen.shortcut++;e.preventDefault()}},true);"
             "</script></body></html>";
}

/// Runs the scenarios on a page already loaded from `page()`, and prints what passed, failed or was not run.
/// @return the number of failures.
inline int run(const Desktop& desktop, std::string_view mode) {
    using namespace std::chrono_literals;
    int        failures = 0;
    const auto report   = [&](std::string_view verdict, std::string_view name, const std::string& why = {}) {
        std::cout << "input regression [" << mode << "] " << verdict << ": " << name << (why.empty() ? "" : " (" + why + ")") << '\n';
    };
    const auto read = [&](const std::string& expression) {
        return desktop.evaluate("String(" + expression + ")").value_or("no answer");
    };
    // The engine handles an event after the call that posted it: the expected answer is waited for, a bounded time.
    const auto becomes = [&](const std::string& expression, const std::string& expected) {
        for (int turn = 0; turn < 20; ++turn) {
            if (read(expression) == expected)
                return true;
            desktop.pump(100ms);
        }
        return false;
    };
    const auto expect = [&](std::string_view name, const std::string& expression, const std::string& expected) {
        if (becomes(expression, expected))
            return report("PASS", name);
        ++failures;
        report("FAIL", name, expression + " is " + read(expression) + ", not " + expected);
    };
    const auto keyboard = [&](std::string_view name, const std::string& expression, const std::string& expected) {
        if (desktop.keysNeedTheForeground && !becomes(expression, expected) && read("seen.keys") == "0")
            return report("NOT RUN", name, "no key reached the page: the window does not own the keyboard");
        expect(name, expression, expected);
    };
    const auto needs = [&](bool available, std::string_view name) {
        if (!available)
            report("NOT RUN", name, "this adapter's test cannot inject it");
        return available;
    };
    const auto settle = [&] {
        desktop.pump(600ms);  // longer than a double click, so two clicks stay two
    };

    desktop.click(48, 22);
    expect("a click reaches a control of the page", "seen.go", "1");

    if (needs(static_cast<bool>(desktop.wheelDown), "the wheel scrolls the panel under it, not the scene")) {
        desktop.wheelDown(100, 165);
        expect("the wheel scrolls the panel under it, not the scene", "document.getElementById('panel').scrollTop>0 && seen.wheel===0", "true");
    }

    desktop.click(60, 51);
    expect("a click focuses a field", "document.activeElement.id", "first");
    if (needs(static_cast<bool>(desktop.type), "keys type into the focused field")) {
        desktop.type('a');
        desktop.type('b');
        keyboard("keys type into the focused field", "document.getElementById('first').value", "ab");
    }
    if (needs(static_cast<bool>(desktop.tab), "Tab follows the order of the document")) {
        desktop.tab();
        keyboard("Tab follows the order of the document", "document.activeElement.id", "second");
    }
    if (needs(static_cast<bool>(desktop.shortcut), "a shortcut reaches the page")) {
        desktop.shortcut();
        keyboard("a shortcut reaches the page", "seen.shortcut", "1");
    }
    if (needs(static_cast<bool>(desktop.drag), "a drag selects text")) {
        desktop.drag(10, 102, 150, 102);
        expect("a drag selects text", "getSelection().toString().length>3", "true");
    }
    if (needs(static_cast<bool>(desktop.type), "a drop-down list takes a choice from the keyboard")) {
        settle();
        static_cast<void>(desktop.evaluate("getSelection().removeAllRanges(); document.getElementById('choice').focus(); 'ok'"));
        desktop.type('b');
        keyboard("a drop-down list takes a choice from the keyboard", "document.getElementById('choice').value", "bravo");
    }

    settle();
    desktop.click(100, 270);
    expect("a press over the scene reaches the scene once, and no control", "[seen.down,seen.up,seen.go].join()", "1,1,1");
    if (needs(static_cast<bool>(desktop.wheelDown), "the wheel over the scene reaches the scene")) {
        desktop.wheelDown(100, 270);
        expect("the wheel over the scene reaches the scene", "seen.wheel>0", "true");
    }
    if (needs(static_cast<bool>(desktop.drag), "a gesture from the scene to a button clicks nothing")) {
        settle();
        desktop.drag(100, 270, 48, 22);
        expect("a gesture from the scene to a button clicks nothing", "[seen.go,seen.down].join()", "1,2");
    }
    settle();
    desktop.click(60, 51);
    expect("the focus returns to the field after a gesture in the scene", "document.activeElement.id", "first");

    static_cast<void>(desktop.evaluate("document.getElementById('scene').focus(); 'ok'"));
    expect("the scene has a name and takes the focus",
           "[document.activeElement.id, document.activeElement.getAttribute('aria-label').length>0].join()",
           "scene,true");
    if (needs(static_cast<bool>(desktop.arrowRight), "the scene has a keyboard alternative")) {
        desktop.arrowRight();
        keyboard("the scene has a keyboard alternative", "seen.camera", "1");
    }

    settle();
    desktop.click(48, 209);
    expect("a modal opens", "document.getElementById('dialog').open", "true");
    settle();
    desktop.click(48, 22);  // where the first button is, behind the modal
    desktop.pump(400ms);
    expect("an open modal takes the input", "seen.go", "1");
    static_cast<void>(desktop.evaluate("document.getElementById('dialog').close(); 'ok'"));

    for (const std::string_view name : {"touch: a press is not delivered a second time as a mouse click",
                                        "pen",
                                        "composition of an input method",
                                        "drag and drop",
                                        "shape of the cursor",
                                        "the accessibility tree the system exposes"})
        report("NOT RUN", name, "no injection in an automated session");
    return failures;
}

}  // namespace inputregression
