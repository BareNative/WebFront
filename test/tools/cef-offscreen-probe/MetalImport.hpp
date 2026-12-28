// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — test tools
// Role: Reads the IOSurface of a CEF paint from Metal, copies it on the GPU to a texture of its own, then to memory for the checks.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Metal through the Objective-C runtime, as MetalPresenter.hpp does; the copy is over when copy() returns, since CEF takes the surface back

#pragma once

#include <webfront/frontend/ObjCRuntime.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <utility>

#include <IOSurface/IOSurfaceRef.h>

extern "C" id MTLCreateSystemDefaultDevice(void);

namespace probe {

namespace objc = webfront::frontend::detail::objc;

struct Pool {
    objc::Object value{objc::send(objc::type("NSAutoreleasePool"), "new")};
};

/// CEF ends the process of a browser whose NSApplication does not say whether it handles an event (CefAppProtocol).
inline void makeApplication() {
    static bool handling = false;
    const Class cls      = objc_allocateClassPair(reinterpret_cast<Class>(objc::type("NSApplication")), "WebFrontProbeApplication", 0);
    objc::addMethod(
        cls,
        "isHandlingSendEvent",
        +[](id, SEL) -> BOOL {
            return handling;
        },
        "B@:");
    objc::addMethod(
        cls,
        "setHandlingSendEvent:",
        +[](id, SEL, BOOL now) {
            handling = now;
        },
        "v@:B");
    for (const char* name : {"CrAppProtocol", "CrAppControlProtocol", "CefAppProtocol"})
        if (auto* protocol = objc_getProtocol(name))
            class_addProtocol(cls, protocol);
    objc_registerClassPair(cls);
    objc::send(reinterpret_cast<id>(cls), "sharedApplication");
}

class MetalImport {
public:
    MetalImport()                              = default;
    MetalImport(const MetalImport&)            = delete;
    MetalImport& operator=(const MetalImport&) = delete;
    ~MetalImport() {
        for (const id each : {pixels, texture, queue, handle})
            objc::send<void>(each, "release");
    }

    [[nodiscard]] std::string device() const {
        return handle ? objc::utf8(objc::send(handle, "name")) : "none";
    }

    /// Copies the surface to a private texture, as an engine would, and waits; the bytes, without padding, live until the next copy.
    [[nodiscard]] std::expected<std::span<const std::uint8_t>, std::string> copy(IOSurfaceRef surface, unsigned long pixelFormat) {
        const Pool pool;
        if (!handle) {
            handle = MTLCreateSystemDefaultDevice();
            queue  = handle ? objc::send(handle, "newCommandQueue") : nullptr;
        }
        if (!queue)
            return std::unexpected("no Metal device");
        const auto wide = IOSurfaceGetWidth(surface), high = IOSurfaceGetHeight(surface);
        if (wide != width || high != height || pixelFormat != format)
            resize(wide, high, pixelFormat);
        const id lent = objc::send(handle, "newTextureWithDescriptor:iosurface:plane:", descriptor(MTLStorageModeShared), surface, 0UL);
        if (!lent)
            return std::unexpected("Metal made no texture of the IOSurface");
        const id     commands = objc::send(queue, "commandBuffer");
        const id     blit     = objc::send(commands, "blitCommandEncoder");
        const Extent extent{width, height, 1};
        objc::send<void>(blit, "copyFromTexture:toTexture:", lent, texture);
        objc::send<void>(blit,
                         "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:"
                         "destinationBytesPerImage:",
                         texture,
                         0UL,
                         0UL,
                         Origin{0, 0, 0},
                         extent,
                         pixels,
                         0UL,
                         width * 4UL,
                         width * height * 4UL);
        objc::send<void>(blit, "endEncoding");
        objc::send<void>(commands, "commit");
        objc::send<void>(commands, "waitUntilCompleted");
        objc::send<void>(lent, "release");
        if (objc::send<unsigned long>(commands, "status") != 4UL)  // MTLCommandBufferStatusCompleted
            return std::unexpected("the copy ended with an error");
        return std::span{objc::send<const std::uint8_t*>(pixels, "contents"), static_cast<std::size_t>(width * height * 4)};
    }

private:
    static constexpr unsigned long MTLStorageModeShared = 0, MTLStorageModePrivate = 2;
    struct Extent {
        unsigned long width, height, depth;
    };
    struct Origin {
        unsigned long x, y, z;
    };

    [[nodiscard]] id descriptor(unsigned long storage) const {
        const id made = objc::send(objc::type("MTLTextureDescriptor"),
                                   "texture2DDescriptorWithPixelFormat:width:height:mipmapped:",
                                   format,
                                   width,
                                   height,
                                   static_cast<BOOL>(false));
        objc::send<void>(made, "setStorageMode:", storage);
        return made;
    }
    void resize(unsigned long wide, unsigned long high, unsigned long pixelFormat) {
        width  = wide;
        height = high;
        format = pixelFormat;
        objc::send<void>(std::exchange(texture, nullptr), "release");
        objc::send<void>(std::exchange(pixels, nullptr), "release");
        texture = objc::send(handle, "newTextureWithDescriptor:", descriptor(MTLStorageModePrivate));
        pixels  = objc::send(handle, "newBufferWithLength:options:", width * height * 4UL, 0UL);  // MTLResourceStorageModeShared
    }

    id            handle{nullptr}, queue{nullptr}, texture{nullptr}, pixels{nullptr};
    unsigned long width{0}, height{0}, format{0};
};

}  // namespace probe
