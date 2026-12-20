// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — examples
// Role: The Game of Life of the README walkthrough on Android: the compiled interface served from the embedded provider, no socket
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/android when -PlifeAssets names the LifeUI.hpp that wf embed generates; the interface is the one of LifeEmbedded.cpp

#include <webfront/frontend/AndroidWebView.hpp>
#include <webfront/WebFront.hpp>
#include WEBFRONT_LIFE_ASSETS_HEADER
#include WEBFRONT_LIFE_SOURCES_HEADER

#include <memory>
#include <string>

#include <jni.h>

namespace {

using App = webfront::BasicWF<webfront::NetProvider,
                              webfront::fs::DefaultFSWith<webfront::fs::LifeUI>,
                              webfront::http::DefaultBuffersPolicy,
                              webfront::frontend::AndroidWebViewFrontend>;

std::unique_ptr<App> application;

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_org_webfront_examples_life_LifeActivity_headersVersion(JNIEnv* env, jclass) {
    return env->NewStringUTF(std::string(webfront::version).c_str());
}

JNIEXPORT void JNICALL Java_org_webfront_examples_life_LifeActivity_start(JNIEnv* env, jclass, jobject view) {
    // Made once: the application outlives the activity, and the next one gives its own view to attachTo() (docs/ANDROID.md, lifecycle).
    if (!application) {
        application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .directView = true, .listen = false});
        application->cppFunction("life.step", &webfront::demo::nextLife);
    }
    webfront::frontend::AndroidWebViewFrontend::attachTo(env, view);
    application->show();
}

}  // extern "C"
