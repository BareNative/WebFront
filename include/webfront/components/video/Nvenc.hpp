// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: H.264 on the video encoder of an NVIDIA GPU (NVENC), with the libraries of the driver loaded at run time.
// Thread: worker-safe | Alloc: unrestricted
// LLM: needs ffnvcodec headers to compile and an NVIDIA driver to run, no NVIDIA SDK (cmake/WebFrontVideo.cmake)

#pragma once

#include "Encoder.hpp"

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

#include <ffnvcodec/dynlink_cuda.h>
#include <ffnvcodec/nvEncodeAPI.h>

namespace webfront::video {
namespace nvenc {

/// A library of the NVIDIA driver, kept loaded for the life of the process. On Windows only System32 is searched.
inline void* function(const char* library, const char* name) {
#ifdef _WIN32
    const auto module = LoadLibraryExA(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    void*      found  = module ? reinterpret_cast<void*>(GetProcAddress(module, name)) : nullptr;
#else
    void* module = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    void* found  = module ? dlsym(module, name) : nullptr;
#endif
    if (!module) {
#ifdef _WIN32
        throw Unavailable(std::string("NVENC: no ") + library + " (is an NVIDIA driver installed?)");
#else
        // The loader's reason names what is missing, which may be a library that this one needs.
        const char* reason = dlerror();
        throw Unavailable(std::string("NVENC: cannot load ") + library + ": " + (reason ? reason : "unknown reason"));
#endif
    }
    if (!found)
        throw std::runtime_error(std::string("NVENC: no ") + name + " in " + library);
    return found;
}

template <typename Function>
Function* load(const char* library, const char* name) {
    return reinterpret_cast<Function*>(function(library, name));
}

/// The driver's libraries and one CUDA context on its first GPU, shared by the encoders of the process.
class Driver {
public:
    NV_ENCODE_API_FUNCTION_LIST api{};
    CUcontext                   context = nullptr;

    /// Throws what is missing, and tries again at the next call.
    static const Driver& instance() {
        static const Driver driver;
        return driver;
    }

private:
    Driver() {
#ifdef _WIN32
        constexpr auto cuda   = "nvcuda.dll";
        constexpr auto encode = sizeof(void*) == 8 ? "nvEncodeAPI64.dll" : "nvEncodeAPI.dll";
#else
        constexpr auto cuda   = "libcuda.so.1";
        constexpr auto encode = "libnvidia-encode.so.1";
#endif
        std::uint32_t supported = 0;
        auto*         newest    = load<NVENCSTATUS NVENCAPI(std::uint32_t*)>(encode, "NvEncodeAPIGetMaxSupportedVersion");
        if (newest(&supported) != NV_ENC_SUCCESS || supported < ((NVENCAPI_MAJOR_VERSION << 4) | NVENCAPI_MINOR_VERSION))
            throw Unavailable("NVENC: the NVIDIA driver is older than this build's NVENC interface, update it");
        api.version  = NV_ENCODE_API_FUNCTION_LIST_VER;
        auto* create = load<NVENCSTATUS NVENCAPI(NV_ENCODE_API_FUNCTION_LIST*)>(encode, "NvEncodeAPICreateInstance");
        if (create(&api) != NV_ENC_SUCCESS)
            throw std::runtime_error("NVENC: NvEncodeAPICreateInstance failed");

        auto*    init       = load<tcuInit>(cuda, "cuInit");
        auto*    device     = load<tcuDeviceGet>(cuda, "cuDeviceGet");
        auto*    newContext = load<tcuCtxCreate_v2>(cuda, "cuCtxCreate_v2");
        auto*    pop        = load<tcuCtxPopCurrent_v2>(cuda, "cuCtxPopCurrent_v2");
        CUdevice first      = 0;
        if (init(0) != CUDA_SUCCESS || device(&first, 0) != CUDA_SUCCESS)
            throw Unavailable("NVENC: no usable NVIDIA GPU");
        if (newContext(&context, 0, first) != CUDA_SUCCESS)
            throw std::runtime_error("NVENC: cuCtxCreate_v2 failed");
        CUcontext popped = nullptr;
        pop(&popped);  // NVENC is given the context; it needs not stay current on this thread
    }
};

/// Low latency H.264: no B frames, one keyframe at the start, constant quantization, a decoder that need not wait for a
/// later picture to give one out.
class Session final : public Encoder {
public:
    Session(int imageWidth, int imageHeight)
        : width(webfront::video::detail::evenSize(imageWidth)), height(webfront::video::detail::evenSize(imageHeight)), driver(Driver::instance()) {
        try {
            open();
        } catch (...) {
            close();
            throw;
        }
    }

    ~Session() override {
        close();
    }

    std::string_view name() const noexcept override {
        return "NVENC";
    }

    Packet encode(std::span<const std::uint8_t> rgba) override {
        const auto rowBytes = static_cast<std::size_t>(width) * 4;
        if (rgba.size() != rowBytes * static_cast<std::size_t>(height))
            throw std::invalid_argument("NVENC: the image does not have the size of the encoder");

        NV_ENC_LOCK_INPUT_BUFFER locked{};
        locked.version     = NV_ENC_LOCK_INPUT_BUFFER_VER;
        locked.inputBuffer = input;
        check(driver.api.nvEncLockInputBuffer(session, &locked), "nvEncLockInputBuffer");
        auto* const pixels = static_cast<std::uint8_t*>(locked.bufferDataPtr);
        if (!pixels)
            throw std::runtime_error("NVENC: the input buffer has no memory");
        for (int row = 0; row < height; ++row)
            std::memcpy(pixels + static_cast<std::size_t>(row) * locked.pitch, rgba.data() + static_cast<std::size_t>(row) * rowBytes, rowBytes);
        check(driver.api.nvEncUnlockInputBuffer(session, input), "nvEncUnlockInputBuffer");

        NV_ENC_PIC_PARAMS picture{};
        picture.version         = NV_ENC_PIC_PARAMS_VER;
        picture.inputWidth      = static_cast<std::uint32_t>(width);
        picture.inputHeight     = static_cast<std::uint32_t>(height);
        picture.inputPitch      = locked.pitch;
        picture.inputBuffer     = input;
        picture.outputBitstream = output;
        picture.bufferFmt       = NV_ENC_BUFFER_FORMAT_ABGR;  // in memory: R, G, B, A
        picture.pictureStruct   = NV_ENC_PIC_STRUCT_FRAME;
        picture.frameIdx        = frames;
        picture.inputTimeStamp  = frames;
        picture.encodePicFlags  = frames == 0 ? NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS : 0u;
        check(driver.api.nvEncEncodePicture(session, &picture), "nvEncEncodePicture");
        ++frames;

        NV_ENC_LOCK_BITSTREAM stream{};
        stream.version         = NV_ENC_LOCK_BITSTREAM_VER;
        stream.outputBitstream = output;
        check(driver.api.nvEncLockBitstream(session, &stream), "nvEncLockBitstream");
        const auto* bytes = static_cast<const std::uint8_t*>(stream.bitstreamBufferPtr);
        if (!bytes)
            throw std::runtime_error("NVENC: the output buffer has no memory");
        Packet packet{
            {bytes, bytes + stream.bitstreamSizeInBytes},
            stream.pictureType == NV_ENC_PIC_TYPE_IDR
        };
        check(driver.api.nvEncUnlockBitstream(session, output), "nvEncUnlockBitstream");
        return packet;
    }

private:
    int               width;
    int               height;
    const Driver&     driver;  // after the size: an impossible one is refused before a GPU is looked for
    void*             session = nullptr;
    NV_ENC_INPUT_PTR  input   = nullptr;
    NV_ENC_OUTPUT_PTR output  = nullptr;
    std::uint32_t     frames  = 0;


    void check(NVENCSTATUS status, const char* call) const {
        if (status == NV_ENC_SUCCESS)
            return;
        std::string message = std::string("NVENC: ") + call + " failed with status " + std::to_string(status);
        if (session)
            if (const char* detail = driver.api.nvEncGetLastErrorString(session); detail && *detail)
                message += std::string(": ") + detail;
        throw std::runtime_error(message);
    }

    void open() {
        NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS opening{};
        opening.version    = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
        opening.deviceType = NV_ENC_DEVICE_TYPE_CUDA;
        opening.device     = driver.context;
        opening.apiVersion = NVENCAPI_VERSION;
        // A GPU without a video encoder fails here, as does one session too many on a consumer GPU.
        const auto opened = driver.api.nvEncOpenEncodeSessionEx(&opening, &session);
        if (opened == NV_ENC_ERR_NO_ENCODE_DEVICE || opened == NV_ENC_ERR_UNSUPPORTED_DEVICE || opened == NV_ENC_ERR_OUT_OF_MEMORY
            || opened == NV_ENC_ERR_INCOMPATIBLE_CLIENT_KEY)
            throw Unavailable("NVENC: no encode session on this GPU, status " + std::to_string(opened));
        check(opened, "nvEncOpenEncodeSessionEx");

        NV_ENC_PRESET_CONFIG preset{};
        preset.version           = NV_ENC_PRESET_CONFIG_VER;
        preset.presetCfg.version = NV_ENC_CONFIG_VER;
        check(driver.api.nvEncGetEncodePresetConfigEx(session, NV_ENC_CODEC_H264_GUID, NV_ENC_PRESET_P3_GUID, NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY, &preset),
              "nvEncGetEncodePresetConfigEx");

        auto config                      = preset.presetCfg;
        config.profileGUID               = NV_ENC_H264_PROFILE_BASELINE_GUID;
        config.gopLength                 = NVENC_INFINITE_GOPLENGTH;
        config.frameIntervalP            = 1;
        config.rcParams.rateControlMode  = NV_ENC_PARAMS_RC_CONSTQP;
        config.rcParams.constQP          = {23, 23, 23};
        auto& h264                       = config.encodeCodecConfig.h264Config;
        h264.idrPeriod                   = NVENC_INFINITE_GOPLENGTH;
        h264.repeatSPSPPS                = 1;
        auto& vui                        = h264.h264VUIParameters;
        vui.bitstreamRestrictionFlag     = 1;
        vui.videoSignalTypePresentFlag   = 1;
        vui.videoFormat                  = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
        vui.videoFullRangeFlag           = 0;
        vui.colourDescriptionPresentFlag = 1;
        vui.colourPrimaries              = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
        vui.transferCharacteristics      = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
        vui.colourMatrix                 = NV_ENC_VUI_MATRIX_COEFFS_SMPTE170M;  // BT.601, as NVENC converts RGB

        NV_ENC_INITIALIZE_PARAMS parameters{};
        parameters.version     = NV_ENC_INITIALIZE_PARAMS_VER;
        parameters.encodeGUID  = NV_ENC_CODEC_H264_GUID;
        parameters.presetGUID  = NV_ENC_PRESET_P3_GUID;
        parameters.tuningInfo  = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
        parameters.encodeWidth = parameters.darWidth = static_cast<std::uint32_t>(width);
        parameters.encodeHeight = parameters.darHeight = static_cast<std::uint32_t>(height);
        parameters.frameRateNum                        = 30;
        parameters.frameRateDen                        = 1;
        parameters.enablePTD                           = 1;
        parameters.encodeConfig                        = &config;
        check(driver.api.nvEncInitializeEncoder(session, &parameters), "nvEncInitializeEncoder");

        NV_ENC_CREATE_INPUT_BUFFER newInput{};
        newInput.version   = NV_ENC_CREATE_INPUT_BUFFER_VER;
        newInput.width     = static_cast<std::uint32_t>(width);
        newInput.height    = static_cast<std::uint32_t>(height);
        newInput.bufferFmt = NV_ENC_BUFFER_FORMAT_ABGR;
        check(driver.api.nvEncCreateInputBuffer(session, &newInput), "nvEncCreateInputBuffer");
        input = newInput.inputBuffer;

        NV_ENC_CREATE_BITSTREAM_BUFFER newOutput{};
        newOutput.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
        check(driver.api.nvEncCreateBitstreamBuffer(session, &newOutput), "nvEncCreateBitstreamBuffer");
        output = newOutput.bitstreamBuffer;
    }

    void close() noexcept {
        if (!session)
            return;
        if (output)
            driver.api.nvEncDestroyBitstreamBuffer(session, output);
        if (input)
            driver.api.nvEncDestroyInputBuffer(session, input);
        driver.api.nvEncDestroyEncoder(session);
        session = nullptr;
    }
};

}  // namespace nvenc

/// An H.264 encoder on the first NVIDIA GPU. Throws Unavailable when the machine has none, its driver is too old
/// or no further session can be opened, and std::runtime_error when the encoder fails.
inline std::unique_ptr<Encoder> makeNvencEncoder(int width, int height) {
    return std::make_unique<nvenc::Session>(width, height);
}

}  // namespace webfront::video
