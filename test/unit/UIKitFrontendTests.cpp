// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/unit
// Role: The contract of UIKitWKWebViewFrontend that holds on every platform: what it declares and how it refuses where it is not built.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: the view itself runs on the simulator (test/mobile/RunUIKitDirectView.sh)

#include <webfront/frontend/Frontend.hpp>
#include <webfront/testing/Bdd.hpp>

#include <stdexcept>
#include <string>

using namespace webfront::bdd;
using webfront::frontend::UIKitWKWebViewFrontend;

const Scenario uikitContract{"The iOS frontend declares what the application needs to choose it", [] {
                                 given("the frontend type", [&] {
                                     then("it keeps the server running, loads direct views and runs on the main thread", [&] {
                                         check(UIKitWKWebViewFrontend::action == webfront::frontend::Action::keepServerRunning);
                                         check(webfront::frontend::supportsDirectViews<UIKitWKWebViewFrontend>);
                                         check(UIKitWKWebViewFrontend::requiresMainThread);
                                         check(!UIKitWKWebViewFrontend::secondaryWindows);
                                     });
                                     then("it satisfies the frontend contract", [&] {
                                         static_assert(webfront::frontend::FrontendType<UIKitWKWebViewFrontend>);
                                     });
                                 });
                             }};

#if !(defined(WEBFRONT_EMBED_UIKIT) && WEBFRONT_TARGET_IOS)
const Scenario uikitNotBuilt{"Where it is not built, the iOS frontend says how to enable it", [] {
                                 given("a platform that is not iOS, or a build without webfront_link_uikit()", [&] {
                                     when("it is initialized", [&] {
                                         then("it throws the diagnostic that names the CMake function", [&] {
                                             check(!UIKitWKWebViewFrontend::compiled);
                                             std::string what;
                                             try {
                                                 UIKitWKWebViewFrontend::initialize();
                                             } catch (const std::runtime_error& error) {
                                                 what = error.what();
                                             }
                                             check(what.find("UIKitWKWebViewFrontend is unavailable") != std::string::npos);
                                             check(what.find("WEBFRONT_EMBED_UIKIT") != std::string::npos);
                                             check(!UIKitWKWebViewFrontend::requestClose());
                                         });
                                     });
                                 });
                             }};
#endif
