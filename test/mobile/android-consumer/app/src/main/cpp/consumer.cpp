// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — tests/mobile
// Role: The native side of the Android consumer: compiled from the headers of the AAR only, it reports the version of those headers
// Thread: ui-loop | Alloc: unrestricted
// LLM: compiled by the consumer's own NDK build from the Prefab headers of the AAR only (RunAndroidConsumer.sh); keep it free of anything that needs the
// repository

#include <webfront/WebFront.hpp>

#include <string>

#include <jni.h>

extern "C" JNIEXPORT jstring JNICALL Java_org_webfront_consumer_MainActivity_headersVersion(JNIEnv* environment, jobject) {
    // The application's own code uses the library: a configuration is made here so that the headers are compiled and not only found.
    const webfront::WebFrontConfig configuration;
    const std::string              answer{webfront::version};
    return environment->NewStringUTF(configuration.listen ? answer.c_str() : "");
}
