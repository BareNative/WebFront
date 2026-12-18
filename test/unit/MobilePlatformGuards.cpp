// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests
// Role: Checks, on a desktop host, what the library selects when it is compiled for Android or iOS.
// Thread: ui-loop | Alloc: unrestricted
// LLM: built once per simulated platform (WEBFRONT_TARGET_ANDROID or WEBFRONT_TARGET_IOS); no NDK or Xcode involved

#include <webfront/WebFront.hpp>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

#if WEBFRONT_TARGET_ANDROID
constexpr std::string_view simulated = "Android";
static_assert(webfront::platform::android && !webfront::platform::ios);
#elif WEBFRONT_TARGET_IOS
constexpr std::string_view simulated = "iOS";
static_assert(webfront::platform::ios && !webfront::platform::android);
#else
    #error "MobilePlatformGuards is compiled with WEBFRONT_TARGET_ANDROID=1 or WEBFRONT_TARGET_IOS=1"
#endif

// A mobile target is none of the desktops, whatever the host compiler defines (__linux__, __APPLE__).
static_assert(webfront::platform::mobile && !webfront::platform::desktop);
static_assert(!webfront::platform::linux_ && !webfront::platform::macos && !webfront::platform::windows);
static_assert(!WEBFRONT_TARGET_LINUX && !WEBFRONT_TARGET_MACOS && !WEBFRONT_TARGET_WINDOWS);

// No desktop adapter is selected: the native alias is the declared frontend that reports its absence (ADR-007).
static_assert(!webfront::frontend::nativeWebViewAvailable);
static_assert(!std::is_same_v<webfront::frontend::NativeWebViewFrontend, webfront::frontend::WebKitGTKFrontend>);
static_assert(!std::is_same_v<webfront::frontend::NativeWebViewFrontend, webfront::frontend::WKWebViewFrontend>);
static_assert(!std::is_same_v<webfront::frontend::NativeWebViewFrontend, webfront::frontend::WebView2Frontend>);
static_assert(webfront::frontend::FrontendType<webfront::frontend::NativeWebViewFrontend>);
static_assert(std::is_same_v<webfront::frontend::detail::PlatformNativeFrontend, webfront::frontend::NativeWebViewFrontend>);
// The application types built on it exist, so that application code compiles and reports the absence when it runs.
static_assert(std::is_same_v<webfront::NativeApp, webfront::BasicDeveloperApp<webfront::frontend::NativeWebViewFrontend>>);

int failures = 0;

template <typename Call>
void expectRefusal(std::string_view what, Call&& call) {
    try {
        call();
        std::fprintf(stderr, "%.*s did not throw\n", static_cast<int>(what.size()), what.data());
        ++failures;
    } catch (const std::runtime_error& error) {
        const std::string_view message = error.what();
        const bool             named   = message.find(simulated) != std::string_view::npos;
        // The diagnostics of the desktops would send the developer to an option or a command that does not exist here.
        const bool desktopAdvice = message.find("WEBFRONT_EMBED_") != std::string_view::npos || message.find("xdg-open") != std::string_view::npos;
        if (!named || desktopAdvice) {
            std::fprintf(stderr, "%.*s: unexpected diagnostic: %s\n", static_cast<int>(what.size()), what.data(), error.what());
            ++failures;
        }
    }
}

}  // namespace

int main() {
    using namespace webfront;
    expectRefusal("NativeWebViewFrontend::initialize", [] {
        frontend::NativeWebViewFrontend::initialize();
    });
    expectRefusal("NativeWebViewFrontend::open", [] {
        frontend::NativeWebViewFrontend::open("9002", "index.html");
    });
    // The system browser is not started by a command: nothing is spawned, the refusal is immediate.
    expectRefusal("DefaultBrowserFrontend::launch", [] {
        frontend::DefaultBrowserFrontend::launch("127.0.0.1", "9002", "index.html");
    });
    expectRefusal("DefaultBrowserFrontend::open", [] {
        frontend::DefaultBrowserFrontend::open("9002", "index.html");
    });
    expectRefusal("browser::commandForUrl", [] {
        static_cast<void>(browser::commandForUrl("http://127.0.0.1:9002/"));
    });
    return failures == 0 ? 0 : 1;
}
