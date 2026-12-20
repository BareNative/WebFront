// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — tests/unit
// Role: The contract of AndroidWebViewFrontend that holds on every platform: what it declares and how it refuses where it is not built.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: the view itself runs on the emulator (test/mobile/RunAndroidDirectView.sh)

#include <webfront/frontend/Frontend.hpp>
#include <webfront/testing/Bdd.hpp>

#include <stdexcept>
#include <string>

using namespace webfront::bdd;
using webfront::frontend::AndroidWebViewFrontend;

const Scenario androidContract{"The Android frontend declares what the application needs to choose it", {"android"}, [] {
                                   given("the frontend type", [&] {
                                       then("it keeps the server running, loads direct views and runs on the main thread", [&] {
                                           check(AndroidWebViewFrontend::action == webfront::frontend::Action::keepServerRunning);
                                           check(webfront::frontend::supportsDirectViews<AndroidWebViewFrontend>);
                                           check(AndroidWebViewFrontend::requiresMainThread);
                                           check(!AndroidWebViewFrontend::secondaryWindows);
                                       });
                                       then("it has no window to control and says so as unsupported, not as a window yet to come", [&] {
                                           check(AndroidWebViewFrontend::windowControl().get().error() == webfront::frontend::WindowFailure::unsupported);
                                       });
                                       then("it satisfies the frontend contract", [&] {
                                           static_assert(webfront::frontend::FrontendType<AndroidWebViewFrontend>);
                                       });
                                   });
                               }};

#if !(defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID)
const Scenario androidNotBuilt{"Where it is not built, the Android frontend says how to enable it", {"android"}, [] {
                                   given("a platform that is not Android, or a build without webfront_link_android_webview()", [&] {
                                       when("it is initialized", [&] {
                                           then("it throws the diagnostic that names the CMake function", [&] {
                                               check(!AndroidWebViewFrontend::compiled);
                                               std::string what;
                                               try {
                                                   AndroidWebViewFrontend::initialize();
                                               } catch (const std::runtime_error& error) {
                                                   what = error.what();
                                               }
                                               check(what.find("AndroidWebViewFrontend is unavailable") != std::string::npos);
                                               check(what.find("webfront_link_android_webview") != std::string::npos);
                                               check(!AndroidWebViewFrontend::requestClose());
                                           });
                                       });
                                   });
                               }};
#endif
