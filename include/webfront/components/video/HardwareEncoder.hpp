// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: One way to get a hardware H.264 encoder, whatever the machine offers.
// Thread: worker-safe | Alloc: unrestricted
// LLM: public API; add a backend to backends() in preference order, guarded by what its header needs to compile

#pragma once

#include "Encoder.hpp"
#include "Jpeg.hpp"

#ifdef WEBFRONT_VIDEO_NVJPEG
    #include "NvJpeg.hpp"
#endif
#ifdef WEBFRONT_VIDEO_NVENC
    #include "Nvenc.hpp"
#endif
#ifdef WEBFRONT_VIDEO_VIDEOTOOLBOX
    #include "VideoToolbox.hpp"
#endif
#ifdef WEBFRONT_VIDEO_VAAPI
    #include "Vaapi.hpp"
#endif
// Windows offers the encoder of any GPU: nothing to install, and nothing to ask the build for.
#if defined(_WIN32) && defined(_MSC_VER)
    #include "MediaFoundation.hpp"
#endif

#include <span>
#include <string>

namespace webfront::video {

/// A way to encode that this build holds. Making an encoder tells whether the machine has it.
struct Backend {
    std::string_view name;
    std::unique_ptr<Encoder> (*make)(int width, int height);
};

/// The ways to encode of this build, the preferred first. Empty in a build without any.
inline std::span<const Backend> backends() {
    static const std::vector<Backend> built{
#ifdef WEBFRONT_VIDEO_NVENC
        {           "NVENC",           &makeNvencEncoder},
#endif
#if defined(_WIN32) && defined(_MSC_VER)
        {"Media Foundation", &makeMediaFoundationEncoder},
#endif
#ifdef WEBFRONT_VIDEO_VIDEOTOOLBOX
        {    "VideoToolbox",    &makeVideoToolboxEncoder},
#endif
#ifdef WEBFRONT_VIDEO_VAAPI
        {          "VA-API",           &makeVaapiEncoder},
#endif
    };
    return built;
}

/** @brief The first backend of the build that opens an encoder for that size on this machine.
 * @throws std::invalid_argument for a size no encoder takes
 * @throws Unavailable when the build holds no backend or none is usable here, with the reason of each
 * @throws std::runtime_error when an encoder that is there failed and no other one opened */
inline std::unique_ptr<Encoder> makeHardwareEncoder(int width, int height) {
    static_cast<void>(detail::evenSize(width));
    static_cast<void>(detail::evenSize(height));
    std::string reasons;
    bool        failed = false;
    for (const auto& backend : backends()) {
        try {
            return backend.make(width, height);
        } catch (const Unavailable& error) {
            reasons += std::string("\n  ") + error.what();
        } catch (const std::runtime_error& error) {
            reasons += std::string("\n  ") + error.what();
            failed   = true;
        }
    }
    if (failed)
        throw std::runtime_error("No hardware video encoder:" + reasons);
    throw Unavailable(reasons.empty() ? "No hardware video encoder in this build" : "No hardware video encoder:" + reasons);
}

/** @brief The JPEG encoder of the machine, for where no video can be sent (docs/VIDEO.md).
 * @throws Unavailable when the build holds none or the machine cannot run it */
inline std::unique_ptr<JpegEncoder> makeHardwareJpegEncoder() {
#ifdef WEBFRONT_VIDEO_NVJPEG
    return makeNvJpegEncoder();
#else
    throw Unavailable("No hardware JPEG encoder in this build");
#endif
}

}  // namespace webfront::video
