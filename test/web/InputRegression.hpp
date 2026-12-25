// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: One page and one list of scenarios that every surface adapter runs with real events, so that HTML keeps its behaviour.
// Thread: ui-loop | Alloc: unrestricted
// LLM: an adapter gives its injectors; what it cannot inject is reported "NOT RUN", never passed (#999)

#pragma once

#include <webfront/components/graphics/Input.hpp>
#include <webfront/components/graphics/Routing.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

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
    std::function<void()>                                           shortcut{};   ///< Control or Command with K.
    std::function<void(double x, double y)>                         press{};      ///< A button that stays down (regions only).
    std::function<void(double x, double y)>                         hover{};      ///< The pointer moved there, no button (regions only).
    std::function<void()>                                           interrupt{};  ///< What takes the focus or the capture away.
    /// A finger of its own number: down, moved or up, at (`x`, `y`).
    std::function<void(int finger, char what, double x, double y)>  touch{};
    std::function<void()>                                           interruptTouch{};  ///< Takes the focus away with a finger down, then lifts it.
    std::function<void(double x, double y, double toX, double toY)> dragAndDrop{};     ///< The system's own drag, not a drag of the page.
    std::function<void(const std::string& composed)>                compose{};         ///< What an input method shows before it validates.
    std::function<void(const std::string& text)>                    commit{};          ///< What it validates, which ends the composition.
    std::function<std::string()>                                    accessible{};      ///< What a screen reader finds, one "role name" a line.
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
             "#source,#target{top:196px;width:60px;height:26px;background:#ddd}#source{left:96px}#target{left:164px}"
             "#go{top:8px;width:80px;height:28px}#level{left:96px;top:8px;width:128px;height:28px}#first{top:40px;width:150px;height:22px}#second{top:66px;"
             "width:150px;height:22px}"
             "#text{top:92px;width:220px;height:20px;line-height:20px;white-space:nowrap;background:#fff;user-select:text;-webkit-user-select:text}"
             "#choice{top:116px;width:120px;height:22px}#panel{top:142px;width:200px;height:50px;overflow:auto;background:#eee}"
             "#open{top:196px;width:80px;height:26px}#scene{top:228px;width:200px;height:90px;background:#246;touch-action:none}"
             "</style></head><body>"
             "<button id='go'>go</button><input id='first'><input id='second'>"
             "<p id='text'>select these words with the pointer</p>"
             "<select id='choice'><option>alpha</option><option>bravo</option></select>"
             "<div id='panel'><div style='height:400px'>scroll</div></div>"
             "<button id='open'>modal</button>"
             "<div id='source' draggable='true'>drag</div><div id='target'>drop</div>"
             "<div id='scene' role='application' tabindex='0' aria-label='3D scene: arrow keys turn the camera'></div>"
             "<input id='level' type='range' min='0' max='100' value='0' aria-label='level'>"
             "<dialog id='dialog'><button id='close'>close</button></dialog>"
             "<script>window.seen={go:0,down:0,up:0,wheel:0,camera:0,keys:0,shortcut:0,fingers:0,composed:'',compositions:0,dropped:''};"
             "const at=id=>document.getElementById(id);"
             "at('go').onclick=()=>{seen.go++};at('go').onpointerenter=()=>{seen.over=true};at('go').onpointerleave=()=>{seen.over=false};at('open').onclick=()"
             "=>at('dialog').showModal();at('close').onclick=()=>at('dialog').close();"
             "at('scene').addEventListener('pointerdown',()=>{seen.down++});at('scene').addEventListener('pointerup',()=>{seen.up++});"
             "at('scene').addEventListener('wheel',e=>{seen.wheel++;e.preventDefault()},{passive:false});"
             "at('scene').addEventListener('keydown',e=>{if(e.key==='ArrowRight'){seen.camera++;e.preventDefault()}});"
             "addEventListener('keydown',e=>{seen.keys++;if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==='k'){seen.shortcut++;e.preventDefault()}},true);"
             "addEventListener('pointerdown',e=>{if(e.pointerType==='touch')seen.fingers++},true);"
             "at('first').addEventListener('compositionupdate',e=>{seen.composed=e.data});at('first').addEventListener('compositionend',()=>{seen.compositions+"
             "+"
             "});at('source').ondragstart=e=>e.dataTransfer.setData('text/plain','dropped words');at('target').ondragover=e=>e.preventDefault();"
             "at('target').ondrop=e=>{e.preventDefault();seen.dropped=e.dataTransfer.getData('text/plain')};"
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
    const auto expect = [&](std::string_view name, const std::string& expression, const std::string& expected, const std::string& state = {}) {
        if (becomes(expression, expected))
            return report("PASS", name);
        ++failures;
        report("FAIL", name, expression + " is " + read(expression) + ", not " + expected + (state.empty() ? "" : "; " + state + " is " + read(state)));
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
    if (needs(static_cast<bool>(desktop.drag), "a drag moves the slider, not the scene")) {
        settle();
        desktop.drag(104, 22, 190, 22);
        expect("a drag moves the slider, not the scene",
               "document.getElementById('level').value>50 && seen.down===0",
               "true",
               "[document.getElementById('level').value,seen.down,document.activeElement.id].join()");
    }
    if (needs(static_cast<bool>(desktop.arrowRight), "an arrow key steps the slider")) {
        settle();
        static_cast<void>(desktop.evaluate("const level=document.getElementById('level'); level.value=10; level.focus(); 'ok'"));
        desktop.arrowRight();
        keyboard("an arrow key steps the slider", "[document.getElementById('level').value, seen.camera].join()", "11,0");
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

    if (needs(static_cast<bool>(desktop.touch), "touch: a tap is one click, not a second one as a mouse")) {
        settle();
        static_cast<void>(desktop.evaluate("Object.assign(seen,{go:0,down:0,up:0,fingers:0}); 'ok'"));
        desktop.touch(1, 'd', 48, 22);
        desktop.touch(1, 'u', 48, 22);
        desktop.pump(1s);  // a second click would come late
        expect("touch: a tap is one click, not a second one as a mouse", "[seen.fingers,seen.go,seen.down].join()", "1,1,0");
        desktop.touch(1, 'd', 100, 270);
        desktop.touch(2, 'd', 140, 290);
        desktop.touch(1, 'u', 100, 270);
        desktop.touch(2, 'u', 140, 290);
        desktop.pump(1s);
        expect("touch: two fingers on the scene are two contacts", "[seen.fingers,seen.down,seen.up,seen.go].join()", "3,2,2,1");
    }
    if (needs(static_cast<bool>(desktop.compose), "an input method composes in the field, then validates")) {
        // Accents as their bytes in UTF-8: MSVC would write them in the code page of the machine.
        settle();
        desktop.click(60, 51);
        static_cast<void>(desktop.evaluate("document.getElementById('first').value=''; 'ok'"));
        desktop.compose("e\xcc\x81");
        expect("the page shows what an input method composes", "[seen.composed,seen.compositions].join()", "e\xcc\x81,0");
        desktop.commit("\xc3\xa9t\xc3\xa9");
        expect("an input method composes in the field, then validates",
               "[document.getElementById('first').value,seen.compositions].join()",
               "\xc3\xa9t\xc3\xa9,1");
    }
    if (needs(static_cast<bool>(desktop.dragAndDrop), "drag and drop")) {
        settle();
        desktop.dragAndDrop(120, 209, 194, 209);
        expect("drag and drop between two elements of the page", "seen.dropped", "dropped words");
    }
    if (needs(static_cast<bool>(desktop.accessible), "the accessibility tree the system exposes")) {
        // The roles of AT-SPI: 43 a button, 51 a slider, 79 an entry, 95 a document of the web.
        const auto  tree = desktop.accessible();
        std::string missing;
        for (const std::string_view object : {"95 input regression", "43 go", "51 level", " 3D scene: arrow keys turn the camera"})
            if (!tree.contains(object))
                missing += std::string(missing.empty() ? "" : ", ") + std::string(object);
        if (!missing.empty() && !tree.empty())
            ++failures;
        report(missing.empty() ? "PASS" : (tree.empty() ? "NOT RUN" : "FAIL"),
               "the accessibility tree the system exposes has the controls and the scene, by their names",
               missing.empty() ? std::string{} : (tree.empty() ? "the session has no accessibility bus" : missing + " missing from\n" + tree));
    }
    for (const std::string_view name : {"pen", "shape of the cursor"})
        report("NOT RUN", name, "no injection in an automated session");
    return failures;
}

/// The regions of `page()` as its page would publish them, "viewportWidth viewportHeight x y width height": everything is the
/// page's, except the scene element.
inline const std::string sceneHole =
    "(()=>{const r=document.getElementById('scene').getBoundingClientRect();return [innerWidth,innerHeight,r.x,r.y,r.width,r.height].join(' ')})()";

/// Runs the scenarios of a window that routes by regions: the page keeps its gestures and the scene, read with `drain`, gets
/// the others, neither twice.
inline int runRegions(const Desktop& desktop, const std::function<std::vector<webfront::graphics::SceneInput>()>& drain, std::string_view mode) {
    namespace gfx = webfront::graphics;
    using namespace std::chrono_literals;
    int        failures = 0;
    const auto report   = [&](std::string_view verdict, std::string_view name, const std::string& why = {}) {
        std::cout << "input regression [" << mode << "] " << verdict << ": " << name << (why.empty() ? "" : " (" + why + ")") << '\n';
    };
    const auto read = [&](const std::string& expression) {
        return desktop.evaluate("String(" + expression + ")").value_or("no answer");
    };
    const auto check = [&](std::string_view name, bool passed, const std::string& why) {
        if (!passed)
            ++failures;
        report(passed ? "PASS" : "FAIL", name, passed ? std::string{} : why);
    };
    const auto settle = [&] {
        desktop.pump(600ms);
    };
    std::vector<gfx::SceneInput> got;
    const auto                   collect = [&] {
        got = drain();
    };
    const auto count = [&](gfx::PointerPhase phase) {
        return std::ranges::count_if(got, [&](const gfx::SceneInput& input) {
            const auto* pointer = std::get_if<gfx::ScenePointer>(&input);
            return pointer && pointer->event.phase == phase;
        });
    };
    const auto pageSees = [&] {
        return read("[seen.go,seen.down,seen.wheel].join()");
    };
    const auto inScene = [&] {
        return std::to_string(got.size()) + " inputs in the scene";
    };

    const auto needs = [&](bool available, std::string_view name) {
        if (!available)
            report("NOT RUN", name, "this adapter's test cannot inject it");
        return available;
    };

    settle();
    collect();
    desktop.click(48, 22);
    desktop.pump(500ms);
    collect();
    check("a click on a control is the page's alone", pageSees() == "1,0,0" && got.empty(), pageSees() + ", " + inScene());

    settle();
    desktop.click(100, 270);
    desktop.pump(500ms);
    collect();
    bool placed = false;
    for (const auto& input : got)
        if (const auto* pointer = std::get_if<gfx::ScenePointer>(&input); pointer && pointer->event.phase == gfx::PointerPhase::began)
            placed = std::fabs(pointer->at.x - 100) < 2 && std::fabs(pointer->at.y - 270) < 2;
    check("a press on the scene is the scene's alone, where it was made",
          count(gfx::PointerPhase::began) == 1 && count(gfx::PointerPhase::ended) == 1 && placed && pageSees() == "1,0,0",
          pageSees() + ", " + inScene() + (placed ? "" : ", not at the point of the press"));

    if (desktop.hover) {
        // What the page shows of the pointer goes when the scene takes it (#1049): the handlers and :hover.
        const auto hovered = [&] {
            return read("[seen.over,document.getElementById('go').matches(':hover')].join()");
        };
        const auto becomes = [&](const std::string& expected) {
            for (int turn = 0; turn < 20 && hovered() != expected; ++turn)
                desktop.pump(100ms);
            return hovered() == expected;
        };
        for (const auto* pass : {"the first time", "again"}) {
            desktop.hover(40, 18);
            desktop.hover(48, 22);
            check(std::string("the page sees the pointer over its control, ") + pass, becomes("true,true"), "over and :hover are " + hovered());
            desktop.hover(100, 270);
            check(std::string("the page is left when the pointer passes to the scene, ") + pass, becomes("false,false"), "over and :hover are " + hovered());
        }
        desktop.pump(500ms);
        collect();
    }
    if (desktop.drag) {
        settle();
        desktop.drag(100, 270, 48, 22);
        desktop.pump(500ms);
        collect();
        check("a gesture from the scene stays there, over a button too",
              count(gfx::PointerPhase::began) == 1 && count(gfx::PointerPhase::ended) == 1 && count(gfx::PointerPhase::moved) >= 1 && pageSees() == "1,0,0",
              pageSees() + ", " + inScene());
        settle();
        desktop.drag(10, 102, 150, 102);
        desktop.pump(500ms);
        collect();
        check("a selection of text is the page's",
              read("getSelection().toString().length>3") == "true" && count(gfx::PointerPhase::began) == 0,
              "selection " + read("getSelection().toString()"));
        settle();
        desktop.drag(104, 22, 190, 22);
        desktop.pump(500ms);
        collect();
        check("a drag on a slider is the page's",
              read("document.getElementById('level').value>50") == "true" && count(gfx::PointerPhase::began) == 0,
              "slider at " + read("document.getElementById('level').value") + ", " + inScene());
    }
    if (desktop.wheelDown) {
        desktop.wheelDown(100, 165);
        desktop.pump(500ms);
        collect();
        check("the wheel over a panel is the page's", read("document.getElementById('panel').scrollTop>0") == "true" && got.empty(), inScene());
        desktop.wheelDown(100, 270);
        desktop.pump(500ms);
        collect();
        const bool down = std::ranges::any_of(got, [](const gfx::SceneInput& input) {
            const auto* wheel = std::get_if<gfx::SceneWheel>(&input);
            return wheel && wheel->event.deltaY > 0;
        });
        check("the wheel over the scene is the scene's, downwards", down && pageSees() == "1,0,0", pageSees() + ", no wheel downwards");
    }
    if (desktop.type) {
        settle();
        desktop.click(60, 51);
        settle();
        desktop.click(100, 270);
        desktop.type('a');
        desktop.pump(500ms);
        const auto value = read("document.getElementById('first').value");
        if (desktop.keysNeedTheForeground && value.empty() && read("seen.keys") == "0")
            report("NOT RUN", "the keyboard stays with the page's field after a gesture in the scene", "the window does not own the keyboard");
        else
            check("the keyboard stays with the page's field after a gesture in the scene", value == "a", "the field holds '" + value + "'");
        collect();
    }

    // The page's script holds its process: the container, which routes, does not wait for it.
    settle();
    static_cast<void>(desktop.evaluate("setTimeout(()=>{const end=Date.now()+4000;while(Date.now()<end);},0); 'ok'"));
    desktop.pump(200ms);
    const auto start = std::chrono::steady_clock::now();
    desktop.click(100, 270);
    collect();
    const auto taken = std::chrono::steady_clock::now() - start;
    check("a page busy for seconds does not hold back the scene",
          count(gfx::PointerPhase::began) == 1 && taken < 3s,
          inScene() + " after " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(taken).count()) + " ms");
    desktop.pump(4500ms);
    collect();

    if (desktop.press && desktop.interrupt) {
        desktop.press(100, 270);
        desktop.interrupt();
        desktop.pump(500ms);
        collect();
        check("losing the focus during a gesture cancels it",
              count(gfx::PointerPhase::began) == 1 && count(gfx::PointerPhase::cancelled) == 1,
              inScene() + ", no cancellation");
    }
    if (needs(static_cast<bool>(desktop.touch), "touch")) {
        const auto fingers = [&](gfx::PointerPhase phase) {
            return std::ranges::count_if(got, [&](const gfx::SceneInput& input) {
                const auto* pointer = std::get_if<gfx::ScenePointer>(&input);
                return pointer && pointer->event.phase == phase && pointer->event.type == gfx::PointerType::touch;
            });
        };
        const auto pageSaw = [&] {
            return read("[seen.fingers,seen.go,seen.down].join()");
        };
        settle();
        collect();
        static_cast<void>(desktop.evaluate("Object.assign(seen,{go:0,down:0,fingers:0}); 'ok'"));
        desktop.touch(1, 'd', 48, 22);
        desktop.touch(1, 'u', 48, 22);
        desktop.pump(1s);  // a second click would come late
        collect();
        check("a tap on a control is the page's alone, one click", pageSaw() == "1,1,0" && got.empty(), pageSaw() + ", " + inScene());

        desktop.touch(1, 'd', 100, 270);
        desktop.touch(1, 'm', 120, 280);
        desktop.touch(1, 'm', 48, 22);
        desktop.touch(1, 'u', 48, 22);
        desktop.pump(1s);
        collect();
        // Every press counts, those of a mouse too: a touch must not come twice.
        check("a finger from the scene stays there, over a button too, and is no mouse",
              fingers(gfx::PointerPhase::began) == 1 && count(gfx::PointerPhase::began) == 1 && fingers(gfx::PointerPhase::moved) >= 1
                  && fingers(gfx::PointerPhase::ended) == 1 && pageSaw() == "1,1,0",
              pageSaw() + ", " + inScene());

        desktop.touch(1, 'd', 100, 270);
        desktop.touch(2, 'd', 48, 22);
        desktop.touch(1, 'm', 120, 280);
        desktop.touch(2, 'u', 48, 22);
        desktop.touch(1, 'u', 120, 280);
        desktop.pump(1s);
        collect();
        check("one finger in the scene and one on a control at the same time: each its own",
              count(gfx::PointerPhase::began) == 1 && fingers(gfx::PointerPhase::ended) == 1 && read("seen.down") == "0" && read("seen.fingers") == "2",
              pageSaw() + ", " + inScene());

        desktop.touch(1, 'd', 80, 260);
        desktop.touch(2, 'd', 140, 290);
        desktop.touch(1, 'u', 80, 260);
        desktop.touch(2, 'u', 140, 290);
        desktop.pump(500ms);
        collect();
        std::vector<gfx::ContactId> contacts;
        for (const auto& input : got)
            if (const auto* pointer = std::get_if<gfx::ScenePointer>(&input); pointer && pointer->event.phase == gfx::PointerPhase::began)
                contacts.push_back(pointer->event.contact);
        check("two fingers in the scene are two contacts", contacts.size() == 2 && contacts[0] != contacts[1], inScene());
        if (desktop.interruptTouch) {
            desktop.touch(1, 'd', 100, 270);
            desktop.interruptTouch();
            desktop.pump(500ms);
            collect();
            check("losing the focus cancels the finger of the scene",
                  fingers(gfx::PointerPhase::began) == 1 && fingers(gfx::PointerPhase::cancelled) == 1 && fingers(gfx::PointerPhase::ended) == 0,
                  inScene());
        }
    }
    if (needs(static_cast<bool>(desktop.compose), "composition of an input method")) {
        settle();
        desktop.click(60, 51);
        static_cast<void>(desktop.evaluate("document.getElementById('first').value=''; 'ok'"));
        desktop.compose("e\xcc\x81");
        desktop.wheelDown(100, 270);
        const auto composing = read("[seen.composed,seen.compositions].join()");
        desktop.commit("\xc3\xa9t\xc3\xa9");
        desktop.pump(500ms);
        auto value = read("document.getElementById('first').value");
        check("the wheel in the scene leaves the composition of the page's field alone",
              composing == "e\xcc\x81,0" && value == "\xc3\xa9t\xc3\xa9",
              composing + ", then '" + value + "'");
        // A press does not: mutter ends the composition at any press on the surface, whoever gets it
        // (meta_wayland_text_input_handle_event). The field keeps the keyboard and the input method.
        desktop.click(100, 270);
        desktop.commit(" encore");
        desktop.pump(500ms);
        value = read("document.getElementById('first').value");
        collect();
        check("the input method still writes in the page's field after a press in the scene",
              value == "\xc3\xa9t\xc3\xa9 encore" && count(gfx::PointerPhase::began) == 1,
              "'" + value + "', " + inScene());
    }
    if (needs(static_cast<bool>(desktop.dragAndDrop), "drag and drop")) {
        settle();
        collect();
        desktop.dragAndDrop(120, 209, 194, 209);
        desktop.pump(500ms);
        collect();
        check("drag and drop between two elements is the page's",
              read("seen.dropped") == "dropped words" && count(gfx::PointerPhase::began) == 0,
              "dropped '" + read("seen.dropped") + "', " + inScene());
        settle();
        desktop.click(100, 270);
        desktop.pump(500ms);
        collect();
        check("the scene has its gestures again after a drag and drop", count(gfx::PointerPhase::began) == 1, inScene());
    }
    for (const std::string_view name : {"pen", "gestures of the system"})
        report("NOT RUN", name, "no injection in an automated session");
    return failures;
}

/// For a person at the device (#1004): publishes the hole of the scene element as the page would, once. The window must not be
/// resized afterwards.
inline void publishHole(webfront::graphics::InputRouter& router, const Desktop& desktop) {
    namespace gfx = webfront::graphics;
    std::istringstream values{desktop.evaluate("String(" + sceneHole + ")").value_or("")};
    double             width = 0, height = 0, x = 0, y = 0, w = 0, h = 0;
    values >> width >> height >> x >> y >> w >> h;
    router.surface(1,
                   {
                       .bounds = {.x = 0, .y = 0, .width = width, .height = height}
    });
    router.view(1);
    gfx::RegionSet set{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = width, .viewportHeight = height};
    set.epoch   = router.epoch();
    set.regions = {
        {.x = 0, .y = 0, .width = width, .height = height,  .kind = gfx::RegionKind::page},
        {.x = x, .y = y,     .width = w,      .height = h, .kind = gfx::RegionKind::scene}
    };
    if (router.publish(set) != gfx::RegionsVerdict::accepted)
        std::cout << "the regions of the page were refused: the page keeps every input" << std::endl;
}

/// Prints what the scene and the page receive until the window is closed: docs/INPUT_DEVICE_QUALIFICATION.md says what to do.
inline int byHand(const Desktop& desktop, const std::function<std::vector<webfront::graphics::SceneInput>()>& drain, const std::function<bool()>& closed) {
    namespace gfx = webfront::graphics;
    using namespace std::chrono_literals;
    constexpr const char* types[]  = {"mouse", "touch", "pen"};
    constexpr const char* phases[] = {"began", "moved", "ended", "cancelled", "hover", "left"};
    std::string           before;
    std::cout << "do the steps of docs/INPUT_DEVICE_QUALIFICATION.md, then close the window" << std::endl;
    while (!closed()) {
        desktop.pump(50ms);
        for (const auto& input : drain()) {
            if (const auto* pointer = std::get_if<gfx::ScenePointer>(&input))
                std::cout << "scene " << types[static_cast<int>(pointer->event.type)] << ' ' << pointer->event.contact << ' '
                          << phases[static_cast<int>(pointer->event.phase)] << " at " << pointer->at.x << ' ' << pointer->at.y
                          << (pointer->event.pressure ? " pressure " + std::to_string(*pointer->event.pressure) : std::string{}) << std::endl;
            else if (const auto* wheel = std::get_if<gfx::SceneWheel>(&input))
                std::cout << "scene wheel " << wheel->event.deltaX << ' ' << wheel->event.deltaY << std::endl;
            else
                std::cout << "scene gesture" << std::endl;
        }
        const auto now = desktop.evaluate("JSON.stringify([seen, document.activeElement.id, document.getElementById('first').value])");
        if (now && *now != before)
            std::cout << "page " << *now << std::endl;
        before = now.value_or(before);
    }
    return 0;
}

}  // namespace inputregression
