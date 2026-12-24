// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests
// Role: A target of an application that includes the WebFront headers through the generated Swift Package.
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by RunIosConsumer.sh with SwiftPM; it proves the package exposes the headers and their dependencies
#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/WebFront.hpp>

#include "SwiftConsumer.h"

extern "C" unsigned long webfront_swift_consumer_size(void) {
    using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::DefaultFS, webfront::frontend::UIKitWKWebViewFrontend>;
    return sizeof(App) + (webfront::frontend::UIKitWKWebViewFrontend::compiled ? 1UL : 0UL);
}
