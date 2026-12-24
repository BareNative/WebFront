// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — examples
// Role: Hello World for Android: a page in the system WebView that calls the application, with no socket and no permission (docs/ANDROID.md)
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/android from the headers of the AAR only; the same application as examples/ios/hello

#include <webfront/frontend/AndroidWebView.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <fstream>
#include <memory>
#include <string>

#include <jni.h>

namespace {

using App = webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>,
                                          webfront::frontend::AndroidWebViewFrontend>;

std::unique_ptr<App> application;
std::string          output;

std::string textOf(JNIEnv* env, jstring text) {
    const char*       chars = env->GetStringUTFChars(text, nullptr);
    const std::string copy  = chars;
    env->ReleaseStringUTFChars(text, chars);
    return copy;
}

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_org_webfront_examples_hello_HelloActivity_headersVersion(JNIEnv* env, jclass) {
    return env->NewStringUTF(std::string(webfront::version).c_str());
}

JNIEXPORT void JNICALL Java_org_webfront_examples_hello_HelloActivity_start(JNIEnv* env, jclass, jobject view, jstring root, jstring file) {
    output = textOf(env, file);
    // The application is made once and outlives the activity: a rotation destroys the activity and its page, and the next activity gives its
    // own view to attachTo() and calls show() again (docs/ANDROID.md, lifecycle).
    if (!application) {
        // The pages are files of the application's directory; the view loads them through the engine, so nothing listens.
        application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = textOf(env, root), .directView = true, .listen = false});
        application->cppFunction("twice", [](int value) {
            return 2 * value;
        });
        application->cppFunction("report", [](std::string text) {
            if (!output.empty())
                std::ofstream(output) << text;
        });
    }
    webfront::frontend::AndroidWebViewFrontend::attachTo(env, view);
    application->show("hello.html");
}

}  // extern "C"
