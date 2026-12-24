// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — tests/mobile
// Role: A real Android application whose page asks a browser for its dialogs, a file, a download, a permission and a way back, and reports what it got
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the emulator (RunAndroidBehaviours.sh drives it from outside); the page reports through the bridge, this file writes what it said

#include <webfront/frontend/AndroidWebView.hpp>
#include <webfront/services/window/WindowService.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>

#include <jni.h>

namespace {

using App = webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>,
                                          webfront::frontend::AndroidWebViewFrontend>;

std::unique_ptr<App>                             application;
std::unique_ptr<webfront::services::Window<App>> window;
std::mutex                                       mutex;
std::stringstream                                report;
std::string                                      resultFile;

std::string textOf(JNIEnv* env, jstring text) {
    const char*       chars = env->GetStringUTFChars(text, nullptr);
    const std::string copy  = chars;
    env->ReleaseStringUTFChars(text, chars);
    return copy;
}

/// What the page or the activity saw so far: the script waits for a piece of it before it acts from outside.
void note(const std::string& name, const std::string& value) {
    const std::scoped_lock lock{mutex};
    report << name << '=' << value << ';';
    std::ofstream(resultFile) << report.str();
}

void start(JNIEnv* env, jobject view, const std::string& root) {
    application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = root, .directView = true, .listen = false});
    window      = std::make_unique<webfront::services::Window<App>>(*application);  // the service the page asks for and the view does not have
    application->cppFunction("report", [](std::string name, std::string value) {
        note(name, value);
    });
    webfront::frontend::AndroidWebViewFrontend::attachTo(env, view);
    application->show("behaviours.html");
}

}  // namespace

extern "C" {

JNIEXPORT void JNICALL Java_org_webfront_directview_BehavioursActivity_start(JNIEnv* env, jobject, jobject view, jstring root, jstring output) {
    try {
        resultFile = textOf(env, output);
        start(env, view, textOf(env, root));
    } catch (const std::exception& error) {
        std::ofstream(textOf(env, output)) << "error=" << error.what();
    }
}

JNIEXPORT void JNICALL Java_org_webfront_directview_BehavioursActivity_note(JNIEnv* env, jobject, jstring name, jstring value) {
    note(textOf(env, name), textOf(env, value));
}

}  // extern "C"
