// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: H.264 on the hardware encoder Windows offers for the GPU (Media Foundation: AMD, Intel, NVIDIA and others).
// Thread: worker-safe | Alloc: unrestricted
// LLM: hardware MFTs are asynchronous: one NeedInput per image given, one HaveOutput per packet taken; MSVC only

#pragma once

#include "Encoder.hpp"

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#include <chrono>
#include <cstddef>
#include <exception>
#include <string>
#include <thread>

#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <windows.h>
#include <wrl/client.h>

// The interface identifiers; the functions are loaded at run time, so that a Windows without Media Foundation (an N
// edition) still starts the program.
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace webfront::video {
namespace mf {

using Microsoft::WRL::ComPtr;

inline std::string hexadecimal(HRESULT result) {
    constexpr char digits[] = "0123456789abcdef";
    std::string    text     = "0x00000000";
    for (int digit = 0; digit < 8; ++digit)
        text[static_cast<std::size_t>(9 - digit)] = digits[(static_cast<std::uint32_t>(result) >> (4 * digit)) & 0xf];
    return text;
}

inline void check(HRESULT result, const char* call) {
    if (FAILED(result))
        throw std::runtime_error(std::string("Media Foundation: ") + call + " failed with " + hexadecimal(result));
}

/// Media Foundation, started once and kept for the life of the process, with the multithreaded apartment its objects
/// live in: an encoder may be made, used and destroyed on different threads.
class Platform {
public:
    decltype(&::MFStartup)            startup      = nullptr;
    decltype(&::MFTEnumEx)            enumerate    = nullptr;
    decltype(&::MFCreateMediaType)    mediaType    = nullptr;
    decltype(&::MFCreateSample)       sample       = nullptr;
    decltype(&::MFCreateMemoryBuffer) memoryBuffer = nullptr;

    static const Platform& instance() {
        static const Platform platform;
        return platform;
    }

private:
    Platform() {
        const auto library = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library)
            throw Unavailable("Media Foundation: no mfplat.dll (a Windows N edition needs the Media Feature Pack)");
        load(library, startup, "MFStartup");
        load(library, enumerate, "MFTEnumEx");
        load(library, mediaType, "MFCreateMediaType");
        load(library, sample, "MFCreateSample");
        load(library, memoryBuffer, "MFCreateMemoryBuffer");
        CO_MTA_USAGE_COOKIE cookie = nullptr;
        check(CoIncrementMTAUsage(&cookie), "CoIncrementMTAUsage");
        check(startup(MF_VERSION, MFSTARTUP_LITE), "MFStartup");
    }

    template <typename Function>
    static void load(HMODULE library, Function& function, const char* name) {
        function = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(library, name)));
        if (!function)
            throw Unavailable(std::string("Media Foundation: no ") + name + " in mfplat.dll");
    }
};

/// BT.601, limited range, one chroma sample for each 2 x 2 block, as NV12 lays them out.
inline void toNv12(std::span<const std::uint8_t> rgba, int width, int height, std::uint8_t* output) {
    const auto at = [&](int x, int y) {
        return rgba.data() + 4 * (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x));
    };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const auto* pixel = at(x, y);
            *output++         = static_cast<std::uint8_t>(((66 * pixel[0] + 129 * pixel[1] + 25 * pixel[2] + 128) >> 8) + 16);
        }
    for (int y = 0; y < height; y += 2)
        for (int x = 0; x < width; x += 2) {
            int red = 0, green = 0, blue = 0;
            for (const auto* pixel : {at(x, y), at(x + 1, y), at(x, y + 1), at(x + 1, y + 1)}) {
                red   += pixel[0];
                green += pixel[1];
                blue  += pixel[2];
            }
            *output++ = static_cast<std::uint8_t>(((-38 * red - 74 * green + 112 * blue + 512) >> 10) + 128);
            *output++ = static_cast<std::uint8_t>(((112 * red - 94 * green - 18 * blue + 512) >> 10) + 128);
        }
}

/// Whether the Annex B access unit holds a NAL unit of that type.
inline bool holds(std::span<const std::uint8_t> bytes, int type) {
    for (std::size_t at = 0; at + 3 < bytes.size(); ++at)
        if (bytes[at] == 0 && bytes[at + 1] == 0 && bytes[at + 2] == 1 && (bytes[at + 3] & 0x1f) == type)
            return true;
    return false;
}

class Session final : public Encoder {
public:
    Session(int imageWidth, int imageHeight) : width(detail::evenSize(imageWidth)), height(detail::evenSize(imageHeight)), platform(Platform::instance()) {
        // The transform is activated on a thread of the multithreaded apartment, which lasts as long as the process: the
        // caller may be an interface thread, whose own apartment ends with it.
        std::exception_ptr failure;
        std::thread([this, &failure] {
            try {
                activate();
            } catch (...) {
                failure = std::current_exception();
            }
        }).join();
        if (failure)
            std::rethrow_exception(failure);
    }

    ~Session() override {
        close();
    }

    std::string_view name() const noexcept override {
        return "Media Foundation";
    }

    Packet encode(std::span<const std::uint8_t> rgba) override {
        if (rgba.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4)
            throw std::invalid_argument("Media Foundation: the image does not have the size of the encoder");

        submit(rgba);
        // An encoder that keeps images back before its first packet is given this one again until it gives it: the stream
        // then runs that many images behind, and still has one packet for each call.
        const auto packetReady = [this] {
            return ready > 0;
        };
        for (int again = 0; !started && again < 8 && !await(packetReady, std::chrono::milliseconds{200}); ++again)
            if (wanted > 0)
                submit(rgba);
        auto packet = take();
        started     = true;  // a later delay is only waited for: another duplicate would stay in the stream
        return packet;
    }

private:
    int                            width;
    int                            height;
    const Platform&                platform;
    ComPtr<IMFTransform>           transform;
    ComPtr<IMFMediaEventGenerator> events;
    DWORD                          inputStream  = 0;
    DWORD                          outputStream = 0;
    int                            wanted       = 0;      // images the encoder asked for and was not given
    int                            ready        = 0;      // packets it announced and were not taken
    LONGLONG                       frames       = 0;
    bool                           started      = false;  // the first packet came

    void activate() {
        MFT_REGISTER_TYPE_INFO produced{MFMediaType_Video, MFVideoFormat_H264};
        IMFActivate**          found = nullptr;
        UINT32                 count = 0;
        check(platform.enumerate(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &produced, &found, &count),
              "MFTEnumEx");
        // The first encoder that takes these images; one made for a GPU that is not there refuses.
        std::string reasons = "Media Foundation: no hardware H.264 encoder";
        for (UINT32 index = 0; index < count; ++index) {
            if (!transform) {
                try {
                    check(found[index]->ActivateObject(IID_PPV_ARGS(&transform)), "ActivateObject");
                    configure();
                } catch (const std::runtime_error& error) {
                    reasons += std::string("; ") + error.what();
                    close();
                }
            }
            found[index]->Release();
        }
        CoTaskMemFree(found);
        if (!transform)
            throw Unavailable(reasons);
    }

    void configure() {
        ComPtr<IMFAttributes> attributes;
        check(transform->GetAttributes(&attributes), "GetAttributes");
        check(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE), "MF_TRANSFORM_ASYNC_UNLOCK");
        static_cast<void>(attributes->SetUINT32(MF_LOW_LATENCY, TRUE));

        // Constant quality, no B pictures, one keyframe at the start; an encoder may know only some of these.
        ComPtr<ICodecAPI> codec;
        if (SUCCEEDED(transform.As(&codec))) {
            const auto set = [&codec](const GUID& property, ULONG value) {
                VARIANT variant{};
                variant.vt    = VT_UI4;
                variant.ulVal = value;
                static_cast<void>(codec->SetValue(&property, &variant));
            };
            VARIANT lowLatency{};
            lowLatency.vt      = VT_BOOL;
            lowLatency.boolVal = VARIANT_TRUE;
            static_cast<void>(codec->SetValue(&CODECAPI_AVLowLatencyMode, &lowLatency));
            set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
            set(CODECAPI_AVEncCommonQuality, 70);
            set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
            set(CODECAPI_AVEncMPVGOPSize, 0x7fffffff);
        }

        if (FAILED(transform->GetStreamIDs(1, &inputStream, 1, &outputStream)))
            inputStream = outputStream = 0;

        // An encoder takes its output type first.
        auto produced = videoType(MFVideoFormat_H264);
        check(produced->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(width * height * 4)), "MF_MT_AVG_BITRATE");
        check(produced->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base), "MF_MT_MPEG2_PROFILE");
        check(transform->SetOutputType(outputStream, produced.Get(), 0), "SetOutputType");
        auto taken = videoType(MFVideoFormat_NV12);
        check(transform->SetInputType(inputStream, taken.Get(), 0), "SetInputType");

        check(transform.As(&events), "IMFMediaEventGenerator");
        check(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "BEGIN_STREAMING");
        check(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "START_OF_STREAM");
    }

    ComPtr<IMFMediaType> videoType(const GUID& format) const {
        ComPtr<IMFMediaType> type;
        check(platform.mediaType(&type), "MFCreateMediaType");
        check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "MF_MT_MAJOR_TYPE");
        check(type->SetGUID(MF_MT_SUBTYPE, format), "MF_MT_SUBTYPE");
        check(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width), static_cast<UINT32>(height)), "MF_MT_FRAME_SIZE");
        check(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, 30, 1), "MF_MT_FRAME_RATE");
        check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "MF_MT_INTERLACE_MODE");
        check(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601), "MF_MT_YUV_MATRIX");
        check(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235), "MF_MT_VIDEO_NOMINAL_RANGE");
        return type;
    }

    /// Reads the encoder's events until `done()`, or returns false once `patience` is over.
    template <typename Done>
    bool await(Done done, std::chrono::milliseconds patience) {
        const auto start = std::chrono::steady_clock::now();
        while (!done()) {
            ComPtr<IMFMediaEvent> event;
            const auto            result = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
            if (result == MF_E_NO_EVENTS_AVAILABLE) {
                const auto waited = std::chrono::steady_clock::now() - start;
                if (waited > patience)
                    return false;
                // A packet takes a few milliseconds, and a Windows sleep lasts a timer period (15 ms): yield first.
                if (waited < std::chrono::milliseconds{30})
                    std::this_thread::yield();
                else
                    std::this_thread::sleep_for(std::chrono::milliseconds{1});
                continue;
            }
            check(result, "GetEvent");
            MediaEventType type = MEUnknown;
            check(event->GetType(&type), "GetType");
            if (type == METransformNeedInput)
                ++wanted;
            else if (type == METransformHaveOutput)
                ++ready;
            else if (type == MEError)
                throw std::runtime_error("Media Foundation: the encoder reported an error");
        }
        return true;
    }

    /// As await(), for what must come: an encoder that stays silent is a failure.
    void require(const int& count) {
        if (!await(
                [&count] {
                    return count > 0;
                },
                std::chrono::seconds{2}))
            throw std::runtime_error("Media Foundation: the encoder does not answer");
    }

    void submit(std::span<const std::uint8_t> rgba) {
        const auto             size = static_cast<DWORD>(width * height * 3 / 2);
        ComPtr<IMFMediaBuffer> buffer;
        check(platform.memoryBuffer(size, &buffer), "MFCreateMemoryBuffer");
        BYTE* memory = nullptr;
        check(buffer->Lock(&memory, nullptr, nullptr), "IMFMediaBuffer::Lock");
        if (!memory)
            throw std::runtime_error("Media Foundation: the input buffer has no memory");
        toNv12(rgba, width, height, memory);
        check(buffer->Unlock(), "IMFMediaBuffer::Unlock");
        check(buffer->SetCurrentLength(size), "SetCurrentLength");
        ComPtr<IMFSample> sample;
        check(platform.sample(&sample), "MFCreateSample");
        check(sample->AddBuffer(buffer.Get()), "AddBuffer");
        constexpr LONGLONG period = 10'000'000 / 30;  // in units of 100 ns
        check(sample->SetSampleTime(frames * period), "SetSampleTime");
        check(sample->SetSampleDuration(period), "SetSampleDuration");

        require(wanted);
        --wanted;
        check(transform->ProcessInput(inputStream, sample.Get(), 0), "ProcessInput");
        ++frames;
    }

    Packet take() {
        for (;;) {
            require(ready);
            --ready;
            // Read for each packet: a change of the output type may change them.
            MFT_OUTPUT_STREAM_INFO info{};
            check(transform->GetOutputStreamInfo(outputStream, &info), "GetOutputStreamInfo");
            const bool             provided = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            MFT_OUTPUT_DATA_BUFFER output{};
            output.dwStreamID = outputStream;
            ComPtr<IMFSample> own;
            if (!provided) {
                ComPtr<IMFMediaBuffer> buffer;
                check(platform.memoryBuffer(info.cbSize, &buffer), "MFCreateMemoryBuffer");
                check(platform.sample(&own), "MFCreateSample");
                check(own->AddBuffer(buffer.Get()), "AddBuffer");
                output.pSample = own.Get();
            }
            DWORD             status = 0;
            const auto        result = transform->ProcessOutput(0, 1, &output, &status);
            ComPtr<IMFSample> sample;
            if (provided)
                sample.Attach(output.pSample);
            else
                sample = own;
            if (output.pEvents)
                output.pEvents->Release();
            // The encoder settles its output type with its first packet: accept it and wait for the packet.
            if (result == MF_E_TRANSFORM_STREAM_CHANGE) {
                ComPtr<IMFMediaType> type;
                check(transform->GetOutputAvailableType(outputStream, 0, &type), "GetOutputAvailableType");
                check(transform->SetOutputType(outputStream, type.Get(), 0), "SetOutputType");
                continue;
            }
            check(result, "ProcessOutput");
            if (!sample)
                throw std::runtime_error("Media Foundation: the encoder gave no packet");
            return packetOf(*sample.Get());
        }
    }

    Packet packetOf(IMFSample& sample) {
        ComPtr<IMFMediaBuffer> buffer;
        check(sample.ConvertToContiguousBuffer(&buffer), "ConvertToContiguousBuffer");
        BYTE* memory = nullptr;
        DWORD length = 0;
        check(buffer->Lock(&memory, nullptr, &length), "IMFMediaBuffer::Lock");
        if (!memory)
            throw std::runtime_error("Media Foundation: the packet has no memory");
        Packet packet{
            {memory, memory + length},
            false
        };
        check(buffer->Unlock(), "IMFMediaBuffer::Unlock");
        packet.keyframe = holds(packet.bytes, 5);
        // Some encoders keep the parameter sets in the media type: a keyframe is given them.
        if (packet.keyframe && !holds(packet.bytes, 7)) {
            ComPtr<IMFMediaType> type;
            check(transform->GetOutputCurrentType(outputStream, &type), "GetOutputCurrentType");
            UINT32 size = 0;
            check(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size), "MF_MT_MPEG_SEQUENCE_HEADER");
            std::vector<std::uint8_t> header(size);
            check(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), size, &size), "MF_MT_MPEG_SEQUENCE_HEADER");
            packet.bytes.insert(packet.bytes.begin(), header.begin(), header.end());
        }
        return packet;
    }

    void close() noexcept {
        events.Reset();
        if (transform) {
            static_cast<void>(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0));
            ComPtr<IMFShutdown> shutdown;
            if (SUCCEEDED(transform.As(&shutdown)))
                static_cast<void>(shutdown->Shutdown());
        }
        transform.Reset();
        wanted = ready = 0;
    }
};

}  // namespace mf

/// An H.264 encoder of the GPU through Media Foundation. Throws Unavailable when Windows offers none for these images.
inline std::unique_ptr<Encoder> makeMediaFoundationEncoder(int width, int height) {
    return std::make_unique<mf::Session>(width, height);
}

}  // namespace webfront::video
