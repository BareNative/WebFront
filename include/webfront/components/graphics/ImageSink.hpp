// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — components/graphics
// Role: What the surface of a host that shows the engine's images offers: DMA-BUF import without a CPU copy, or an explicit copy.
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional component, no graphics SDK; the handle of a SurfaceKind::imageSink surface is an ImageSink*

// A toolkit that cannot give an engine a native target (GTK 4 has no widget a foreign swapchain can present into) lends a
// surface of kind `SurfaceKind::imageSink` instead: the handle of the lease is an `ImageSink*`, and the engine hands it the
// images it drew. The two ways are two presentations of the capability negotiation, never one silently replaced by the other:
//
//  - `Presentation::imageImport`: the engine gives a DMA-BUF (`presentDmabuf`); the toolkit's compositor imports it, with no
//    copy by the CPU. A host offers it only after a real import was validated on this machine, and lists in `dmabufFormats()`
//    what it accepts.
//  - `Presentation::cpuImageCopy`: the engine gives pixels (`presentCpu`); the host copies them. It is always available and
//    never selected unless the application asked for it.
//
// Every function may be called from any thread and never blocks on the interface thread. A presented image replaces the
// previous one; one the host never showed (replaced before it was) is released at once.

#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace webfront::graphics {

/// @brief A DMA-BUF format the host's compositor imports: a DRM fourcc and its modifier.
struct DmabufFormat {
    std::uint32_t fourcc{0};
    std::uint64_t modifier{0};

    bool operator==(const DmabufFormat&) const = default;
};

/// @brief One plane of a DMA-BUF.
struct DmabufPlane {
    int           fd{-1};
    std::uint32_t offset{0};
    std::uint32_t stride{0};
};

/// @brief A DMA-BUF image. The descriptors stay the engine's: the host duplicates what it keeps, and the engine closes them
/// only after `released` ran.
struct DmabufImage {
    std::uint32_t            width{0};
    std::uint32_t            height{0};
    std::uint32_t            fourcc{0};
    std::uint64_t            modifier{0};
    std::vector<DmabufPlane> planes{};
    bool                     premultiplied{true};
};

/// @brief A small image an engine rendered so that a host can prove an import: it is imported, drawn and read back.
struct ProbeImage {
    DmabufImage           image{};
    std::uint32_t         centre{0};  ///< The pixel in the middle, as B, G, R, A of a little-endian word.
    std::function<void()> released{};
};

/// @brief The engine's side of that proof, for a host that tries several formats: renders one in the `attempt`-th format, from 0,
/// that the engine exports among those `accepted` by the display. Empty when there is no such format; an error when that one could
/// not be rendered, and the next one may be. Called on the interface thread.
using ImportProbe = std::function<std::expected<std::optional<ProbeImage>, std::string>(const std::vector<DmabufFormat>& accepted, std::size_t attempt)>;

/// @brief Pixels in memory: 4 bytes a pixel, blue, green, red, alpha, premultiplied.
struct CpuImage {
    std::uint32_t       width{0};
    std::uint32_t       height{0};
    std::size_t         stride{0};
    const std::uint8_t* pixels{nullptr};
};

/// @brief The DRM fourcc of 32-bit ARGB, bytes B, G, R, A in memory (little endian).
inline constexpr std::uint32_t fourccArgb8888 = 0x34325241;  // 'AR24'
/// @brief The DRM fourcc of 32-bit XRGB.
inline constexpr std::uint32_t fourccXrgb8888 = 0x34325258;  // 'XR24'

/// @brief Where an engine presents when its surface is of kind `imageSink`.
class ImageSink {
public:
    ImageSink()                            = default;
    ImageSink(const ImageSink&)            = delete;
    ImageSink& operator=(const ImageSink&) = delete;
    ImageSink(ImageSink&&)                 = delete;
    ImageSink& operator=(ImageSink&&)      = delete;
    virtual ~ImageSink()                   = default;

    /// What `presentDmabuf` accepts; empty when the host validated no import path. A surface that is revoked keeps them: an engine may
    /// ask before it sees the revocation, and it is the presentation that is refused.
    [[nodiscard]] virtual std::vector<DmabufFormat> dmabufFormats() const = 0;
    /// Shows `image` instead of the previous one, without a copy by the CPU. `released` runs exactly once, on any thread, when the
    /// host no longer reads the image's memory: it was replaced and the host dropped it, or the host is gone. Not before.
    /// On failure `released` is not called, and the image is the caller's again.
    [[nodiscard]] virtual std::expected<void, std::string> presentDmabuf(const DmabufImage& image, std::function<void()> released) = 0;
    /// Shows a copy of `image`. The pixels may be reused when this returns.
    [[nodiscard]] virtual std::expected<void, std::string> presentCpu(const CpuImage& image) = 0;
    /// Whatever the host could not show since the last call, for a diagnostic: empty when nothing failed.
    [[nodiscard]] virtual std::string lastFailure() = 0;
};

}  // namespace webfront::graphics
