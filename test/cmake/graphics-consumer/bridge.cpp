// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/cmake
// Role: webfront/Bridge.hpp included alone, beside a project that also uses the graphics component.
// Thread: bridge-io | Alloc: unrestricted
// LLM: consumer fixture of the portability tier; never include WebFront.hpp or a graphics header here

#include <webfront/Bridge.hpp>

#include <string>

void registerPage(webfront::BridgeFunctions& functions) {
    functions.cppFunction("greet", [](webfront::BridgeUI browser, const std::string& name) {
        browser.jsFunction("print")("hello " + name);
        return name.size();
    });
}
