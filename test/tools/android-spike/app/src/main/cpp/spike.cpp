// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/tools
// Role: Prototype of the Android frontend (#1081): the JNI echo of a WebView without a local server, and the library's server for the loopback mode.
// Thread: ui-loop | Alloc: unrestricted
// LLM: spike, not an API; JNI stays in this file like it will stay in one adapter, never built by the default build

#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <jni.h>

namespace {

struct SpikeFrontend {
    static constexpr webfront::frontend::Action action{webfront::frontend::Action::keepServerRunning};
    static constexpr bool                       requiresMainThread = false;
    static void                                 initialize() { }
    static void                                 launch(std::string_view, std::string_view, std::string_view) { }
    static void                                 open(std::string_view, std::string_view) { }
    static void                                 open(std::string_view, std::string_view, std::string_view) { }
};
using LoopbackApp =
    webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, SpikeFrontend>;
std::unique_ptr<LoopbackApp> loopback;

}  // namespace

extern "C" {

// The direct mode: the bytes the page posted come back unchanged, through the JVM and the native code.
JNIEXPORT jbyteArray JNICALL Java_org_webfront_spike_Spike_echoBytes(JNIEnv* env, jclass, jbyteArray bytes) {
    const jsize size = env->GetArrayLength(bytes);
    jbyteArray  out  = env->NewByteArray(size);
    jbyte*      in   = env->GetByteArrayElements(bytes, nullptr);
    env->SetByteArrayRegion(out, 0, size, in);
    env->ReleaseByteArrayElements(bytes, in, JNI_ABORT);
    return out;
}

JNIEXPORT jstring JNICALL Java_org_webfront_spike_Spike_echoString(JNIEnv* env, jclass, jstring text) {
    const jsize  size = env->GetStringLength(text);
    const jchar* in   = env->GetStringChars(text, nullptr);
    jstring      out  = env->NewString(in, size);
    env->ReleaseStringChars(text, in);
    return out;
}

// The loopback mode: the library's own server on 127.0.0.1, the page's webFront.cppFunction calls. Returns the port.
JNIEXPORT jstring JNICALL Java_org_webfront_spike_Spike_startLoopback(JNIEnv* env, jclass, jstring root) {
    const char*       path         = env->GetStringUTFChars(root, nullptr);
    const std::string documentRoot = path;
    env->ReleaseStringUTFChars(root, path);
    loopback = std::make_unique<LoopbackApp>(webfront::WebFrontConfig{.documentRoot = documentRoot});
    loopback->cppFunction<std::vector<std::uint8_t>, std::vector<std::uint8_t>>("echoBytes", [](const std::vector<std::uint8_t>& bytes) {
        return bytes;
    });
    loopback->cppFunction<std::string, std::string>("echoString", [](const std::string& value) {
        return value;
    });
    loopback->start("spike.html");
    return env->NewStringUTF(std::string(loopback->port()).c_str());
}

}  // extern "C"
