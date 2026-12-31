// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — tests/unit
// Role: A unit that includes only Bridge.hpp: C++ functions called by the page and calls to JavaScript (ADR-029).
// Thread: bridge-io | Alloc: unrestricted
// LLM: the build of this unit is the test that Bridge.hpp stays light; shared with webtest

#include "BridgeLightPage.hpp"

#if defined(STDEXEC_ASSERT) || defined(STDEXEC_CONSTEXPR_CXX23)
    #error "webfront/Bridge.hpp must not include stdexec"
#endif

#include <chrono>
#include <future>
#include <string>
#include <utility>
#include <vector>

namespace {
std::future<std::string> askedName;  // the server thread only
}  // namespace

bool registerLightPage(webfront::BridgeFunctions& functions) {
    bool added = functions.cppFunction("light.add", [](int a, int b) { return a + b; });
    added     &= functions.cppFunction("light.echo", [](const std::string& text) { return "echo:" + text; });
    added     &= functions.cppFunction<std::vector<double>, std::vector<double>>("light.doubles", [](std::vector<double> values) {
        for (auto& value : values)
            value *= 2;
        return values;
    });
    added     &= functions.cppFunction("light.fail", [](bool refuse) -> bool {
        if (refuse)  // MSVC C4702: a callback that always throws leaves the encoding of its value unreachable
            throw webfront::BridgeError("light:refused", "the light function refused");
        return refuse;
    });
    added     &= functions.cppFunction("light.notify",
                                       [](webfront::BridgeUI browser, const std::string& text) { browser.jsFunction("lightPrint")(text, browser.id()); });
    added     &= functions.cppFunction("light.ask", [](const webfront::BridgeUI& browser) { askedName = browser.jsFunction<std::string>("lightName")("who"); });
    added     &= functions.cppFunction("light.answer", []() -> std::string {
        if (!askedName.valid())
            return "nothing asked";
        if (askedName.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return "pending";
        try {
            return "answered:" + askedName.get();
        } catch (const webfront::BridgeError& error) {
            return "failed:" + error.code();
        }
    });
    added     &= functions.cppFunction("light.local", [] { return std::string("local only"); }, webfront::callers::localView);
    return added;
}

bool registerLightSpace(webfront::BridgeFunctions& functions, std::string name) {
    bool added = functions.cppFunction("light.space", [name = std::move(name)] { return name; });
    added     &= functions.cppFunction("light.pending", [](const webfront::BridgeUI& browser) { return static_cast<double>(browser.pendingWrites()); });
    return added;
}
