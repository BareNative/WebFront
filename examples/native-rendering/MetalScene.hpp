// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The Boing Ball drawn by Metal, for the two engines of the example: the pipeline of its shader and the commands of a frame.
// Thread: worker-safe | Alloc: unrestricted
// LLM: Metal through the Objective-C runtime (no header, no link); every object returned is retained

#pragma once

#include "GlassPanel.hpp"
#include "MetalShader.hpp"
#include "SceneControls.hpp"

#if defined(__APPLE__)

    #include <algorithm>
    #include <cstdint>
    #include <string>
    #include <string_view>
    #include <vector>

    #include <dlfcn.h>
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

/// The Metal device of this machine, without linking Metal: null when it has none. Retained.
inline id systemDevice() {
    static const auto create = [] {
        void* metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LAZY | RTLD_LOCAL);
        return metal ? reinterpret_cast<id (*)()>(dlsym(metal, "MTLCreateSystemDefaultDevice")) : nullptr;
    }();
    return create ? create() : nullptr;
}

/// The compute pipeline of the function `name` of a shader on this device, or null and why.
inline id makePipeline(id device, std::string_view shader, const char* name, std::string& why) {
    const std::string code(shader);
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
    const auto function = send(library, "newFunctionWithName:", send(classNamed("NSString"), "stringWithUTF8String:", name));
    if (function) {
        pipeline = send(device, "newComputePipelineStateWithFunction:error:", function, &error);
        send<void>(function, "release");
    }
    send<void>(library, "release");
    if (!pipeline)
        why = reason("the device gave no compute pipeline");
    return pipeline;
}
inline id makeScenePipeline(id device, std::string& why) {
    return makePipeline(device, boingShader, "boing", why);
}
inline id makeGlassPipeline(id device, std::string& why) {
    return makePipeline(device, glassShader, "glass", why);
}

inline id makeInterfacePipeline(id device, std::string& why) {
    return makePipeline(device, interfaceShader, "interface_", why);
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

/// Encodes the frosted glass of these panels over the image of `buffer`; `copy`, of the same size, receives the image without them.
inline void drawGlass(id commands, id pipeline, id buffer, id copy, const std::vector<GlassPass>& panels) {
    if (panels.empty())
        return;
    const auto& size  = panels.front().constants.size;
    const auto  bytes = static_cast<unsigned long>(size[0]) * size[1] * 4UL;
    const auto  blit  = send(commands, "blitCommandEncoder");
    send<void, id, unsigned long, id, unsigned long, unsigned long>(blit,
                                                                    "copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:",
                                                                    buffer,
                                                                    0UL,
                                                                    copy,
                                                                    0UL,
                                                                    bytes);
    send<void>(blit, "endEncoding");
    const auto encoder = send(commands, "computeCommandEncoder");  // serial: a panel is finished before the next
    send<void>(encoder, "setComputePipelineState:", pipeline);
    send<void, id, unsigned long, unsigned long>(encoder, "setBuffer:offset:atIndex:", buffer, 0UL, 0UL);
    send<void, id, unsigned long, unsigned long>(encoder, "setBuffer:offset:atIndex:", copy, 0UL, 2UL);
    for (const auto& panel : panels) {
        send<void, const void*, unsigned long, unsigned long>(encoder, "setBytes:length:atIndex:", &panel.constants, sizeof(panel.constants), 1UL);
        send<void, Size, Size>(encoder, "dispatchThreadgroups:threadsPerThreadgroup:", Size{panel.across, panel.down, 1}, Size{8, 8, 1});
    }
    send<void>(encoder, "endEncoding");
}

/// Encodes the interface `texture` over the image of `buffer`, its top left corner at (`left`, `top`).
inline void drawInterface(id commands, id pipeline, id buffer, int width, int height, id texture, std::int32_t left, std::int32_t top) {
    struct Target {
        std::uint32_t size[2];
        std::int32_t  origin[2];
    };
    const Target target{
        {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)},
        {                             left,                                top}
    };
    const auto encoder = send(commands, "computeCommandEncoder");
    send<void>(encoder, "setComputePipelineState:", pipeline);
    send<void, id, unsigned long, unsigned long>(encoder, "setBuffer:offset:atIndex:", buffer, 0UL, 0UL);
    send<void, const void*, unsigned long, unsigned long>(encoder, "setBytes:length:atIndex:", &target, sizeof(target), 1UL);
    send<void, id, unsigned long>(encoder, "setTexture:atIndex:", texture, 0UL);
    send<void, Size, Size>(encoder,
                           "dispatchThreadgroups:threadsPerThreadgroup:",
                           Size{(target.size[0] + 7UL) / 8UL, (target.size[1] + 7UL) / 8UL, 1},
                           Size{8, 8, 1});
    send<void>(encoder, "endEncoding");
}

}  // namespace nativerender::metal

#endif
