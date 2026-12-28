// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — examples
// Role: The textures a Metal engine gives an interface: an IOSurface lent by the browser, or pixels in memory, copied to a private texture.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a UiTextureFactory on the engine's own device; Metal through the Objective-C runtime (macOS); the copy is waited for, since the lender takes its image
// back

#pragma once

#include <webfront/components/graphics/UiTexture.hpp>
#include <webfront/frontend/ObjCRuntime.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <string>
#include <utility>

#include <IOSurface/IOSurfaceRef.h>

extern "C" id MTLCreateSystemDefaultDevice(void);

namespace nativerender {

/// The device of the engine and the queue the interface is copied on: retained as long as a texture lives.
class MetalInterfaceDevice {
public:
    /// Takes a reference of its own on `device`, an `id<MTLDevice>`; none for the default one.
    explicit MetalInterfaceDevice(id device = nullptr)
        : handle(device ? webfront::frontend::detail::objc::send(device, "retain") : MTLCreateSystemDefaultDevice()),
          queue(handle.get() ? webfront::frontend::detail::objc::send(handle.get(), "newCommandQueue") : nullptr) { }

    [[nodiscard]] id device() const {
        return handle.get();
    }
    [[nodiscard]] id commands() const {
        return queue.get();
    }

private:
    webfront::frontend::detail::objc::Object handle;
    webfront::frontend::detail::objc::Object queue;
};

/// A private BGRA texture of the size of the view, premultiplied and sRGB-encoded as the page was painted.
class MetalInterfaceTexture final : public webfront::graphics::UiTexture {
    using Object = webfront::frontend::detail::objc::Object;
    using UiSize = webfront::graphics::UiSize;

    struct Extent {
        unsigned long width, height, depth;
    };
    struct Origin {
        unsigned long x, y, z;
    };
    static constexpr unsigned long pixelFormatBgra8 = 80;                                            // MTLPixelFormat…8Unorm
    static constexpr unsigned long storageShared = 0, storagePrivate = 2;                            // MTLStorageMode
    static constexpr unsigned long usageShaderRead = 1, usageRenderTarget = 4, statusCompleted = 4;  // MTLTextureUsage, MTLCommandBufferStatus

    std::shared_ptr<MetalInterfaceDevice> device;
    UiSize                                size;
    Object                                texture;

    /// What is made while `Pool` lives and not kept goes with it.
    struct Pool {
        Object value{webfront::frontend::detail::objc::send(webfront::frontend::detail::objc::type("NSAutoreleasePool"), "new")};
    };

    [[nodiscard]] static id describe(UiSize size, unsigned long format, unsigned long storage, unsigned long usage) {
        namespace objc = webfront::frontend::detail::objc;
        const id made  = objc::send(objc::type("MTLTextureDescriptor"),
                                    "texture2DDescriptorWithPixelFormat:width:height:mipmapped:",
                                    format,
                                    static_cast<unsigned long>(size.width),
                                    static_cast<unsigned long>(size.height),
                                    static_cast<BOOL>(false));
        objc::send<void>(made, "setStorageMode:", storage);
        objc::send<void>(made, "setUsage:", usage);
        return made;
    }
    /// Records copies with `record`, runs them and waits: the image lent is no longer read and the texture is complete.
    template <typename Record>
    [[nodiscard]] std::expected<void, std::string> run(Record record) const {
        namespace objc    = webfront::frontend::detail::objc;
        const id commands = objc::send(device->commands(), "commandBuffer");
        const id blit     = objc::send(commands, "blitCommandEncoder");
        if (!blit)
            return std::unexpected("Metal gave no command buffer");
        record(blit);
        objc::send<void>(blit, "endEncoding");
        objc::send<void>(commands, "commit");
        objc::send<void>(commands, "waitUntilCompleted");
        if (objc::send<unsigned long>(commands, "status") != statusCompleted)
            return std::unexpected("the copy of the interface ended with an error");
        return {};
    }
    [[nodiscard]] std::size_t stride() const noexcept {
        return std::size_t{size.width} * 4;
    }
    [[nodiscard]] Extent extent() const noexcept {
        return {size.width, size.height, 1};
    }

public:
    MetalInterfaceTexture(std::shared_ptr<MetalInterfaceDevice> shared, UiSize wanted, unsigned long format)
        : device(std::move(shared)),
          size(wanted),
          texture(webfront::frontend::detail::objc::send(device->device(),
                                                         "newTextureWithDescriptor:",
                                                         describe(wanted, format, storagePrivate, usageShaderRead | usageRenderTarget))) { }

    [[nodiscard]] static std::expected<std::unique_ptr<MetalInterfaceTexture>, std::string> make(std::shared_ptr<MetalInterfaceDevice> shared, UiSize size) {
        const Pool pool;
        if (!shared->commands())
            return std::unexpected("this machine has no Metal device");
        auto made = std::make_unique<MetalInterfaceTexture>(std::move(shared), size, pixelFormatBgra8);
        if (!made->texture.get())
            return std::unexpected("Metal made no texture for the interface");
        return made;
    }

    /// The `id<MTLTexture>` to sample, owned by this object.
    [[nodiscard]] id sampled() const {
        return texture.get();
    }

    std::expected<void, std::string> copy(const webfront::graphics::UiSource& source) override {
        namespace objc     = webfront::frontend::detail::objc;
        namespace graphics = webfront::graphics;
        const Pool pool;
        if (graphics::sizeOf(source) != size)
            return std::unexpected("not an image of this texture's size");
        if (const auto* pixels = std::get_if<graphics::CpuImage>(&source)) {
            const Object staging{objc::send(device->device(), "newBufferWithLength:options:", stride() * size.height, 0UL)};
            if (!staging.get())
                return std::unexpected("Metal made no buffer for the interface");
            auto* to = objc::send<std::uint8_t*>(staging.get(), "contents");
            for (std::size_t row = 0; row < size.height; ++row)
                std::memcpy(to + row * stride(), pixels->pixels + row * pixels->stride, stride());
            return run([&](id blit) {
                objc::send<void>(blit,
                                 "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:"
                                 "destinationOrigin:",
                                 staging.get(),
                                 0UL,
                                 stride(),
                                 stride() * size.height,
                                 extent(),
                                 texture.get(),
                                 0UL,
                                 0UL,
                                 Origin{0, 0, 0});
            });
        }
        const auto* image = std::get_if<graphics::UiSharedImage>(&source);
        if (!image || !image->handle)
            return std::unexpected("Metal reads an IOSurface or pixels in memory, not this image");
        // A blit does not swap channels: the browser paints BGRA, and another order is refused rather than shown wrong.
        if (image->format != graphics::UiPixelFormat::bgra8)
            return std::unexpected("the IOSurface is not in the BGRA order of the engine's texture");
        const auto surface = static_cast<IOSurfaceRef>(image->handle);
        if (IOSurfaceGetWidth(surface) < size.width || IOSurfaceGetHeight(surface) < size.height || IOSurfaceGetPixelFormat(surface) != 0x42475241)
            return std::unexpected("the IOSurface is not the BGRA image it was announced as");
        const Object lent{objc::send(device->device(),
                                     "newTextureWithDescriptor:iosurface:plane:",
                                     describe(size, pixelFormatBgra8, storageShared, usageShaderRead),
                                     surface,
                                     0UL)};
        if (!lent.get())
            return std::unexpected("Metal made no texture of the IOSurface");
        return run([&](id blit) {
            objc::send<void>(blit, "copyFromTexture:toTexture:", lent.get(), texture.get());
        });
    }

    std::expected<webfront::graphics::UiPixels, std::string> read() override {
        namespace objc = webfront::frontend::detail::objc;
        const Pool   pool;
        const Object staging{objc::send(device->device(), "newBufferWithLength:options:", stride() * size.height, 0UL)};
        if (!staging.get())
            return std::unexpected("Metal made no buffer to read the interface back");
        if (auto copied = run([&](id blit) {
                objc::send<void>(blit,
                                 "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:"
                                 "destinationBytesPerImage:",
                                 texture.get(),
                                 0UL,
                                 0UL,
                                 Origin{0, 0, 0},
                                 extent(),
                                 staging.get(),
                                 0UL,
                                 stride(),
                                 stride() * size.height);
            });
            !copied)
            return std::unexpected(copied.error());
        const auto* from = objc::send<const std::uint8_t*>(staging.get(), "contents");
        return webfront::graphics::UiPixels{
            size,
            stride(),
            webfront::graphics::UiPixelFormat::bgra8,
            {from, from + stride() * size.height}
        };
    }
};

class MetalInterfaceTextureFactory final : public webfront::graphics::UiTextureFactory {
    std::shared_ptr<MetalInterfaceDevice> device;

public:
    explicit MetalInterfaceTextureFactory(std::shared_ptr<MetalInterfaceDevice> shared = std::make_shared<MetalInterfaceDevice>())
        : device(std::move(shared)) { }
    std::expected<std::unique_ptr<webfront::graphics::UiTexture>, std::string> create(webfront::graphics::UiSize size) override {
        return MetalInterfaceTexture::make(device, size);
    }
};

}  // namespace nativerender
