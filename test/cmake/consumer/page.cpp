// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — tests/cmake
// Role: The second unit of the consumer project: C++ functions and JavaScript calls through webfront/Bridge.hpp alone.
// Thread: bridge-io | Alloc: unrestricted
// LLM: consumer fixture of the portability tier; never include WebFront.hpp here

#include <webfront/Bridge.hpp>

#include <string>

void registerConsumerPage(webfront::BridgeFunctions& functions) {
    functions.cppFunction("greet", [](webfront::BridgeUI browser, const std::string& name) {
        if (browser.pendingWrites() <= 4)
            browser.jsFunction("print")("hello " + name);
        return name.size();
    });
}
