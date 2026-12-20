// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — tests/mobile
// Role: A real Android application whose page, resources and bridge go through AndroidWebViewFrontend, with no socket and no permission (ADR-017).
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the emulator (RunAndroidDirectView.sh); the page reports through the bridge, this file writes what it said

#include <webfront/frontend/AndroidWebView.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <jni.h>

namespace {

using App = webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>,
                                          webfront::frontend::AndroidWebViewFrontend>;

std::unique_ptr<App> application;
std::string          resultFile;

std::string textOf(JNIEnv* env, jstring text) {
    const char*       chars = env->GetStringUTFChars(text, nullptr);
    const std::string copy  = chars;
    env->ReleaseStringUTFChars(text, chars);
    return copy;
}

void start(JNIEnv* env, jobject view, const std::string& root) {
    application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = root, .directView = true, .listen = false});
    auto& app   = *application;
    app.cppFunction("twice", [](int value) {
        return 2 * value;
    });
    app.cppFunction("echoBytes", [](std::vector<std::uint8_t> bytes) {
        return bytes;
    });
    app.cppFunction("echoText", [](std::string text) {
        return text;
    });
    app.cppFunction("fails", []() -> int {
        throw std::runtime_error("a callback that throws");
    });
    app.cppFunction("isEmbedded", [](App::UI ui) {
        return ui.isEmbeddedView();
    });
    app.cppFunction("poke", [](App::UI ui) {
        ui.jsFunction("cppSaid")(std::string{"from C++"});
    });
    app.cppFunction("report", [](std::string text) {
        std::ofstream(resultFile) << text;
    });
    static const auto reportRoute = app.addRoute("/report/", [](const webfront::http::RouteRequest& request) {
        std::ofstream(resultFile) << webfront::uri::decode(request.query, false);
        return webfront::http::RouteReply{};
    });
    webfront::frontend::AndroidWebViewFrontend::attachTo(env, view);
    app.show("direct.html");
}

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_org_webfront_directview_MainActivity_headersVersion(JNIEnv* env, jobject) {
    return env->NewStringUTF(std::string(webfront::version).c_str());
}

JNIEXPORT void JNICALL Java_org_webfront_directview_MainActivity_start(JNIEnv* env, jobject, jobject view, jstring root, jstring output) {
    try {
        resultFile = textOf(env, output);
        start(env, view, textOf(env, root));
    } catch (const std::exception& error) {
        std::ofstream(resultFile) << "error=" << error.what();
    }
}

}  // extern "C"
