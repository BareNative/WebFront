// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: H.264 on the video encoder of a Mac (VideoToolbox).
// Thread: worker-safe | Alloc: unrestricted
// LLM: link with webfront_link_video(); VideoToolbox gives length-prefixed units, packets are Annex B

#pragma once

#include "Encoder.hpp"

#include <cstddef>
#include <limits>
#include <string>
#include <type_traits>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>

namespace webfront::video {
namespace videotoolbox {

struct Release {
    void operator()(const void* object) const noexcept {
        CFRelease(object);
    }
};
template <typename Reference>
using Owned = std::unique_ptr<std::remove_pointer_t<Reference>, Release>;

inline void check(OSStatus status, const char* call) {
    if (status != noErr)
        throw std::runtime_error(std::string("VideoToolbox: ") + call + " failed with status " + std::to_string(status));
}

class Session final : public Encoder {
public:
    Session(int imageWidth, int imageHeight, bool allowSoftware) : width(detail::evenSize(imageWidth)), height(detail::evenSize(imageHeight)) {
        Owned<CFMutableDictionaryRef> specification{
            CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)};
        if (!allowSoftware)
            CFDictionarySetValue(specification.get(), kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);

        VTCompressionSessionRef created = nullptr;
        const auto              status  = VTCompressionSessionCreate(kCFAllocatorDefault,
                                                                     width,
                                                                     height,
                                                                     kCMVideoCodecType_H264,
                                                                     specification.get(),
                                                                     nullptr,
                                                                     nullptr,
                                                                     &Session::encoded,
                                                                     this,
                                                                     &created);
        if (status != noErr)
            throw Unavailable("VideoToolbox: no H.264 encoder for these images (status " + std::to_string(status) + ")");
        session.reset(created);

        set(kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
        set(kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
        set(kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_Baseline_AutoLevel);
        set(kVTCompressionPropertyKey_YCbCrMatrix, kCMFormatDescriptionYCbCrMatrix_ITU_R_601_4);
        // An encoder may not know these: one keyframe at the start, no image kept back, a steady quality.
        offer(kVTCompressionPropertyKey_MaxKeyFrameInterval, std::numeric_limits<int>::max());
        offer(kVTCompressionPropertyKey_MaxFrameDelayCount, 0);
        offer(kVTCompressionPropertyKey_AverageBitRate, width * height * 4);
    }

    ~Session() override {
        if (session)
            VTCompressionSessionInvalidate(session.get());
    }

    std::string_view name() const noexcept override {
        return "VideoToolbox";
    }

    Packet encode(std::span<const std::uint8_t> rgba) override {
        if (rgba.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4)
            throw std::invalid_argument("VideoToolbox: the image does not have the size of the encoder");

        CVPixelBufferRef created = nullptr;
        check(CVPixelBufferCreate(kCFAllocatorDefault,
                                  static_cast<std::size_t>(width),
                                  static_cast<std::size_t>(height),
                                  kCVPixelFormatType_32BGRA,
                                  nullptr,
                                  &created),
              "CVPixelBufferCreate");
        const Owned<CVPixelBufferRef> image{created};
        copy(rgba, image.get());

        const void*                  keys[]   = {kVTEncodeFrameOptionKey_ForceKeyFrame};
        const void*                  values[] = {kCFBooleanTrue};
        const Owned<CFDictionaryRef> first{
            CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)};

        packet          = Packet{};
        failure         = noErr;
        const auto time = CMTimeMake(frames, 30);
        check(VTCompressionSessionEncodeFrame(session.get(), image.get(), time, kCMTimeInvalid, frames == 0 ? first.get() : nullptr, nullptr, nullptr),
              "VTCompressionSessionEncodeFrame");
        ++frames;
        // Returns once the packet of that image went through encoded().
        check(VTCompressionSessionCompleteFrames(session.get(), time), "VTCompressionSessionCompleteFrames");
        check(failure, "encoding");
        if (packet.bytes.empty())
            throw std::runtime_error("VideoToolbox: the encoder gave no packet");
        return std::move(packet);
    }

private:
    int                            width;
    int                            height;
    Owned<VTCompressionSessionRef> session;
    Packet                         packet;
    OSStatus                       failure = noErr;
    std::int64_t                   frames  = 0;

    void set(CFStringRef property, CFTypeRef value) {
        check(VTSessionSetProperty(session.get(), property, value), "VTSessionSetProperty");
    }

    void offer(CFStringRef property, int value) {
        const Owned<CFNumberRef> number{CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value)};
        static_cast<void>(VTSessionSetProperty(session.get(), property, number.get()));
    }

    void copy(std::span<const std::uint8_t> rgba, CVPixelBufferRef image) const {
        check(CVPixelBufferLockBaseAddress(image, 0), "CVPixelBufferLockBaseAddress");
        auto*      base   = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddress(image));
        const auto stride = CVPixelBufferGetBytesPerRow(image);
        if (base) {
            const auto* source = rgba.data();
            for (std::size_t row = 0; row < static_cast<std::size_t>(height); ++row) {
                auto* target = base + row * stride;
                for (int column = 0; column < width; ++column, source += 4, target += 4) {
                    target[0] = source[2];
                    target[1] = source[1];
                    target[2] = source[0];
                    target[3] = source[3];
                }
            }
        }
        check(CVPixelBufferUnlockBaseAddress(image, 0), "CVPixelBufferUnlockBaseAddress");
        if (!base)
            throw std::runtime_error("VideoToolbox: the image buffer has no memory");
    }

    // Called by VideoToolbox, on its thread, while encode() waits: nothing may leave it by an exception.
    static void encoded(void* self, void*, OSStatus status, VTEncodeInfoFlags, CMSampleBufferRef sample) noexcept {
        auto& encoder = *static_cast<Session*>(self);
        try {
            if (status != noErr)
                encoder.failure = status;
            else if (sample)
                encoder.packet = annexB(sample);
        } catch (...) {
            encoder.failure = kVTAllocationFailedErr;
        }
    }

    /// The access unit with start codes, after its parameter sets when it is a keyframe.
    static Packet annexB(CMSampleBufferRef sample) {
        constexpr std::uint8_t startCode[] = {0, 0, 0, 1};
        Packet                 result{{}, true};
        if (const auto attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false); attachments && CFArrayGetCount(attachments) > 0) {
            const auto first = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
            result.keyframe  = !CFDictionaryContainsKey(first, kCMSampleAttachmentKey_NotSync);
        }

        const auto  format      = CMSampleBufferGetFormatDescription(sample);
        std::size_t sets        = 0;
        int         lengthBytes = 0;
        check(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, 0, nullptr, nullptr, &sets, &lengthBytes), "the parameter sets");
        if (result.keyframe)
            for (std::size_t index = 0; index < sets; ++index) {
                const std::uint8_t* unit = nullptr;
                std::size_t         size = 0;
                check(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, index, &unit, &size, nullptr, nullptr), "a parameter set");
                result.bytes.insert(result.bytes.end(), std::begin(startCode), std::end(startCode));
                result.bytes.insert(result.bytes.end(), unit, unit + size);
            }

        const auto                block = CMSampleBufferGetDataBuffer(sample);
        std::vector<std::uint8_t> units(CMBlockBufferGetDataLength(block));
        check(CMBlockBufferCopyDataBytes(block, 0, units.size(), units.data()), "CMBlockBufferCopyDataBytes");
        const auto prefix = static_cast<std::size_t>(lengthBytes);
        for (std::size_t at = 0; at + prefix <= units.size();) {
            std::size_t length = 0;
            for (std::size_t byte = 0; byte < prefix; ++byte)
                length = (length << 8) | units[at + byte];
            at += prefix;
            if (length > units.size() - at)
                throw std::runtime_error("VideoToolbox: a unit is longer than its packet");
            const auto from = units.begin() + static_cast<std::ptrdiff_t>(at);
            result.bytes.insert(result.bytes.end(), std::begin(startCode), std::end(startCode));
            result.bytes.insert(result.bytes.end(), from, from + static_cast<std::ptrdiff_t>(length));
            at += length;
        }
        return result;
    }
};

}  // namespace videotoolbox

/// An H.264 encoder of VideoToolbox. Throws Unavailable when the Mac has no hardware encoder for these images.
inline std::unique_ptr<Encoder> makeVideoToolboxEncoder(int width, int height) {
    return std::make_unique<videotoolbox::Session>(width, height, false);
}

/// The same, also accepting the encoder macOS runs on the processor: what the tests use on a virtual machine.
inline std::unique_ptr<Encoder> makeVideoToolboxSoftwareEncoder(int width, int height) {
    return std::make_unique<videotoolbox::Session>(width, height, true);
}

}  // namespace webfront::video
