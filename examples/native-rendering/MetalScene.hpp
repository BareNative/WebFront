// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The Boing Ball drawn by Metal, for the two engines of the example: the pipeline of its shader and the commands of a frame.
// Thread: worker-safe | Alloc: unrestricted
// LLM: Metal through the Objective-C runtime (no header, no link); every object returned is retained

#pragma once

#include "MetalShader.hpp"
#include "SceneControls.hpp"

#if defined(__APPLE__)

    #include <algorithm>
    #include <cstdint>
    #include <string>

    #include <objc/message.h>
    #include <objc/runtime.h>

namespace nativerender::metal {

template <typename Result = id, typename... Args>
Result send(id object, const char* selector, Args... args) {
    return reinterpret_cast<Result (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}
inline id classNamed(const char* name) {
    return reinterpret_cast<id>(objc_getClass(name));
}
struct Size {
    unsigned long width, height, depth;
};
struct Origin {
    unsigned long x, y, z;
};
/// What is autoreleased while it lives.
class Pool {
    id pool{send(classNamed("NSAutoreleasePool"), "new")};

public:
    Pool()                       = default;
    Pool(const Pool&)            = delete;
    Pool& operator=(const Pool&) = delete;
    ~Pool() {
        send<void>(pool, "release");
    }
};

/// The compute pipeline of `boingShader` on this device, or null and why.
inline id makeScenePipeline(id device, std::string& why) {
    const std::string code(boingShader);
    const auto        source  = send(classNamed("NSString"), "stringWithUTF8String:", code.c_str());
    id                error   = nullptr;
    const auto        library = send(device, "newLibraryWithSource:options:error:", source, static_cast<id>(nullptr), &error);
    const auto        reason  = [&](const char* what) {
        const auto text = error ? send<const char*>(send(error, "localizedDescription"), "UTF8String") : nullptr;
        return std::string(what) + (text ? std::string(": ") + text : std::string());
    };
    if (!library) {
        why = reason("the compute shader does not compile");
        return nullptr;
    }
    id         pipeline = nullptr;
    const auto function = send(library, "newFunctionWithName:", send(classNamed("NSString"), "stringWithUTF8String:", "boing"));
    if (function) {
        pipeline = send(device, "newComputePipelineStateWithFunction:error:", function, &error);
        send<void>(function, "release");
    }
    send<void>(library, "release");
    if (!pipeline)
        why = reason("the device gave no compute pipeline");
    return pipeline;
}

/// Encodes the shader into `buffer` (B, G, R, A, rows of `width` pixels), once for each pass of the load: the last one is the image.
inline void drawScene(id commands, id pipeline, id buffer, const Frame& frame, int width, int height) {
    const auto& scene = frame.ball;
    struct Constants {  // `Scene` of the shader
        float         ball[4];
        float         light[4];
        std::uint32_t size[4];
    };
    const Constants constants{
        {                     scene.ball.x,                       scene.ball.y,                            scene.ball.z, scene.spinCos},
        {                    scene.light.x,                      scene.light.y,                           scene.light.z, scene.spinSin},
        {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(scene.glass),             0}
    };
    const auto encoder = send(commands, "computeCommandEncoder");  // serial: a pass is finished before the next writes
    send<void>(encoder, "setComputePipelineState:", pipeline);
    send<void, id, unsigned long, unsigned long>(encoder, "setBuffer:offset:atIndex:", buffer, 0UL, 0UL);
    send<void, const void*, unsigned long, unsigned long>(encoder, "setBytes:length:atIndex:", &constants, sizeof(constants), 1UL);
    const Size groups{(constants.size[0] + 7UL) / 8UL, (constants.size[1] + 7UL) / 8UL, 1};
    for (std::uint32_t pass = 0; pass < std::max(1U, frame.passes); ++pass)
        send<void, Size, Size>(encoder, "dispatchThreadgroups:threadsPerThreadgroup:", groups, Size{8, 8, 1});
    send<void>(encoder, "endEncoding");
}

}  // namespace nativerender::metal

#endif
