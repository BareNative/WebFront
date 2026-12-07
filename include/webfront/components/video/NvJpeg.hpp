// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: JPEG on an NVIDIA GPU (nvJPEG), with the libraries of the CUDA toolkit loaded at run time.
// Thread: worker-safe | Alloc: unrestricted
// LLM: needs nvjpeg.h and cuda_runtime_api.h to compile, libnvjpeg and libcudart to run (cmake/WebFrontVideo.cmake)

#pragma once

#include "Jpeg.hpp"

#include <cstddef>
#include <string>

#include <cuda_runtime_api.h>
#include <dlfcn.h>
#include <nvjpeg.h>

namespace webfront::video {
namespace nvjpeg {

/// A symbol of a library of the toolkit, kept loaded for the life of the process.
template <typename Function>
Function load(const std::string& library, const char* name) {
    void* module = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        const char* reason = dlerror();
        throw Unavailable("nvJPEG: cannot load " + library + ": " + (reason ? reason : "unknown reason"));
    }
    void* found = dlsym(module, name);
    if (!found)
        throw Unavailable("nvJPEG: no " + std::string(name) + " in " + library);
    return reinterpret_cast<Function>(found);
}

/// The functions used, from the libraries of the version of the headers this was compiled with.
struct Library {
    decltype(&::cudaGetDeviceCount)                    deviceCount;
    decltype(&::cudaGetDevice)                         getDevice;
    decltype(&::cudaSetDevice)                         setDevice;
    decltype(&::cudaStreamSynchronize)                 synchronize;
    decltype(&::cudaMalloc)                            allocate;
    decltype(&::cudaFree)                              release;
    decltype(&::cudaMemcpy)                            copy;
    decltype(&::nvjpegCreateSimple)                    create;
    decltype(&::nvjpegDestroy)                         destroy;
    decltype(&::nvjpegEncoderStateCreate)              createState;
    decltype(&::nvjpegEncoderStateDestroy)             destroyState;
    decltype(&::nvjpegEncoderParamsCreate)             createParameters;
    decltype(&::nvjpegEncoderParamsDestroy)            destroyParameters;
    decltype(&::nvjpegEncoderParamsSetQuality)         setQuality;
    decltype(&::nvjpegEncoderParamsSetSamplingFactors) setSampling;
    decltype(&::nvjpegEncodeImage)                     encode;
    decltype(&::nvjpegEncodeRetrieveBitstream)         retrieve;

    /// Throws what is missing, and tries again at the next call.
    static const Library& instance() {
        static const Library library;
        return library;
    }

private:
    static std::string cuda() {
        // The SONAME of the runtime carries the minor version up to CUDA 11, the major one alone afterwards.
        return CUDART_VERSION < 12000 ? "libcudart.so." + std::to_string(CUDART_VERSION / 1000) + ".0"
                                      : "libcudart.so." + std::to_string(CUDART_VERSION / 1000);
    }
    static std::string jpeg() {
        return "libnvjpeg.so." + std::to_string(NVJPEG_VER_MAJOR);
    }

    Library()
        : deviceCount(load<decltype(deviceCount)>(cuda(), "cudaGetDeviceCount")),
          getDevice(load<decltype(getDevice)>(cuda(), "cudaGetDevice")),
          setDevice(load<decltype(setDevice)>(cuda(), "cudaSetDevice")),
          synchronize(load<decltype(synchronize)>(cuda(), "cudaStreamSynchronize")),
          allocate(load<decltype(allocate)>(cuda(), "cudaMalloc")),
          release(load<decltype(release)>(cuda(), "cudaFree")),
          copy(load<decltype(copy)>(cuda(), "cudaMemcpy")),
          create(load<decltype(create)>(jpeg(), "nvjpegCreateSimple")),
          destroy(load<decltype(destroy)>(jpeg(), "nvjpegDestroy")),
          createState(load<decltype(createState)>(jpeg(), "nvjpegEncoderStateCreate")),
          destroyState(load<decltype(destroyState)>(jpeg(), "nvjpegEncoderStateDestroy")),
          createParameters(load<decltype(createParameters)>(jpeg(), "nvjpegEncoderParamsCreate")),
          destroyParameters(load<decltype(destroyParameters)>(jpeg(), "nvjpegEncoderParamsDestroy")),
          setQuality(load<decltype(setQuality)>(jpeg(), "nvjpegEncoderParamsSetQuality")),
          setSampling(load<decltype(setSampling)>(jpeg(), "nvjpegEncoderParamsSetSamplingFactors")),
          encode(load<decltype(encode)>(jpeg(), "nvjpegEncodeImage")),
          retrieve(load<decltype(retrieve)>(jpeg(), "nvjpegEncodeRetrieveBitstream")) { }
};

/// Makes `device` the one of the calling thread while it lives, and gives the thread its own back.
class OnDevice {
public:
    OnDevice(const Library& library, int device) : api(library) {
        if (api.getDevice(&previous) != cudaSuccess || (previous != device && api.setDevice(device) != cudaSuccess))
            throw std::runtime_error("nvJPEG: cannot use the GPU " + std::to_string(device));
        changed = previous != device;
    }
    OnDevice(const OnDevice&)            = delete;
    OnDevice& operator=(const OnDevice&) = delete;
    ~OnDevice() {
        if (changed)
            api.setDevice(previous);
    }

private:
    const Library& api;
    int            previous = 0;
    bool           changed  = false;
};

/// Baseline JPEG, 4:2:0, on the GPU current when it was made, whichever thread uses it. The image is turned into RGB on the processor, then compressed on the
/// GPU.
class Compressor final : public JpegEncoder {
public:
    explicit Compressor(int quality) : api(Library::instance()) {
        if (quality < 1 || quality > 100)
            throw std::invalid_argument("nvJPEG: the quality is from 1 to 100");
        int devices = 0;
        if (api.deviceCount(&devices) != cudaSuccess || devices == 0 || api.getDevice(&device) != cudaSuccess)
            throw Unavailable("nvJPEG: no usable NVIDIA GPU");
        try {
            if (const auto status = api.create(&handle); status != NVJPEG_STATUS_SUCCESS)
                throw Unavailable("nvJPEG: cannot start, status " + std::to_string(status));
            started(api.createState(handle, &state, nullptr), "nvjpegEncoderStateCreate");
            started(api.createParameters(handle, &parameters, nullptr), "nvjpegEncoderParamsCreate");
            started(api.setQuality(parameters, quality, nullptr), "nvjpegEncoderParamsSetQuality");
            started(api.setSampling(parameters, NVJPEG_CSS_420, nullptr), "nvjpegEncoderParamsSetSamplingFactors");
        } catch (...) {
            close();
            throw;
        }
    }

    ~Compressor() override {
        close();
    }

    std::string_view name() const noexcept override {
        return "nvJPEG";
    }

    std::vector<std::uint8_t> encode(std::span<const std::uint8_t> rgba, int width, int height) override {
        const auto pixels = detail::pixelsOf(rgba, width, height);
        rgb.resize(pixels * 3);
        for (std::size_t at = 0; at < pixels; ++at) {
            rgb[at * 3]     = rgba[at * 4];
            rgb[at * 3 + 1] = rgba[at * 4 + 1];
            rgb[at * 3 + 2] = rgba[at * 4 + 2];
        }
        const OnDevice used{api, device};
        reserve(rgb.size());
        if (api.copy(memory, rgb.data(), rgb.size(), cudaMemcpyHostToDevice) != cudaSuccess)
            throw std::runtime_error("nvJPEG: cannot copy the image to the GPU");

        nvjpegImage_t image{};
        image.channel[0] = static_cast<unsigned char*>(memory);
        image.pitch[0]   = static_cast<std::size_t>(width) * 3;
        check(api.encode(handle, state, parameters, &image, NVJPEG_INPUT_RGBI, width, height, nullptr), "nvjpegEncodeImage");
        // nvJPEG works on the stream it is given, here the default one: wait before reading what it wrote.
        wait();
        std::size_t length = 0;
        check(api.retrieve(handle, state, nullptr, &length, nullptr), "nvjpegEncodeRetrieveBitstream");
        std::vector<std::uint8_t> bytes(length);
        check(api.retrieve(handle, state, bytes.data(), &length, nullptr), "nvjpegEncodeRetrieveBitstream");
        wait();
        bytes.resize(length);
        return bytes;
    }

private:
    const Library&            api;
    int                       device     = 0;
    nvjpegHandle_t            handle     = nullptr;
    nvjpegEncoderState_t      state      = nullptr;
    nvjpegEncoderParams_t     parameters = nullptr;
    void*                     memory     = nullptr;  // on the GPU
    std::size_t               held       = 0;
    std::vector<std::uint8_t> rgb;

    static void check(nvjpegStatus_t status, const char* call) {
        if (status != NVJPEG_STATUS_SUCCESS)
            throw std::runtime_error(std::string("nvJPEG: ") + call + " failed with status " + std::to_string(status));
    }

    /// A machine on which an encoder cannot be set up cannot encode that way.
    static void started(nvjpegStatus_t status, const char* call) {
        if (status != NVJPEG_STATUS_SUCCESS)
            throw Unavailable(std::string("nvJPEG: ") + call + " failed with status " + std::to_string(status));
    }

    void wait() const {
        if (api.synchronize(nullptr) != cudaSuccess)
            throw std::runtime_error("nvJPEG: the GPU failed to compress the image");
    }

    void reserve(std::size_t size) {
        if (size <= held)
            return;
        if (memory)
            api.release(memory);
        memory = nullptr;
        held   = 0;
        if (api.allocate(&memory, size) != cudaSuccess)
            throw std::runtime_error("nvJPEG: no GPU memory for an image of " + std::to_string(size) + " bytes");
        held = size;
    }

    void close() noexcept {
        // Destruction cannot report: what follows belongs to the GPU of the encoder, and the thread gets its own back.
        int previous = device;
        api.getDevice(&previous);
        api.setDevice(device);
        if (memory)
            api.release(memory);
        if (parameters)
            api.destroyParameters(parameters);
        if (state)
            api.destroyState(state);
        if (handle)
            api.destroy(handle);
        if (previous != device)
            api.setDevice(previous);
    }
};

}  // namespace nvjpeg

/// A JPEG encoder on the current NVIDIA GPU of the calling thread, quality 1 to 100. Throws Unavailable when the machine
/// cannot, and encode() std::runtime_error when an encoder that was set up fails. It follows the CUDA runtime: it selects
/// its GPU, not a context. A program that makes contexts of its own current (CUDA Driver API) keeps the same one current
/// to make, use and destroy the encoder.
inline std::unique_ptr<JpegEncoder> makeNvJpegEncoder(int quality = 85) {
    return std::make_unique<nvjpeg::Compressor>(quality);
}

}  // namespace webfront::video
