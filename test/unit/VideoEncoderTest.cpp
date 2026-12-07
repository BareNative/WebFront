// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — tests/unit
// Role: Encodes images with each hardware encoder of the build and checks the H.264 packets and JPEG files it gives.
// Thread: worker-safe | Alloc: unrestricted
// LLM: hardware test; exits 77 (skipped) only when every backend is Unavailable; --require [name] forbids the skip

// clang-format off
#include <webfront/WebFront.hpp>  // first: the encoders must compile beside it, warnings included
#include <webfront/components/video/BrowserVideo.hpp>
#include <webfront/components/video/HardwareEncoder.hpp>
// clang-format on

#ifdef _MSC_VER
    #include <objbase.h>
#endif

#ifdef WEBFRONT_TEST_JPEG_DECODER
    #include <cstdio>  // jpeglib.h needs FILE and size_t
// clang-format off
    #include <jpeglib.h>
// clang-format on
#endif

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace video = webfront::video;

int failures = 0;

void check(bool condition, const std::string& what) {
    if (condition)
        return;
    std::cerr << "failed: " << what << '\n';
    ++failures;
}

/// The types of the NAL units of an Annex B packet, in order.
std::vector<int> nalTypes(const std::vector<std::uint8_t>& bytes) {
    std::vector<int> types;
    for (std::size_t at = 0; at + 3 < bytes.size(); ++at)
        if (bytes[at] == 0 && bytes[at + 1] == 0 && bytes[at + 2] == 1) {
            types.push_back(bytes[at + 3] & 0x1f);
            at += 3;
        }
    return types;
}

bool contains(const std::vector<int>& types, int type) {
    return std::ranges::find(types, type) != types.end();
}

std::vector<std::uint8_t> image(int width, int height, int step) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
    std::size_t               at = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x, at += 4) {
            pixels[at]     = static_cast<std::uint8_t>(x + step);
            pixels[at + 1] = static_cast<std::uint8_t>(y);
            pixels[at + 2] = 96;
        }
    return pixels;
}

void encodes(const video::Backend& backend, int width, int height) {
    const auto encoder = backend.make(width, height);
    const auto size    = std::string(backend.name) + ' ' + std::to_string(width) + "x" + std::to_string(height) + ": ";
    check(encoder->name() == backend.name, size + "the encoder has the name of its backend");
    for (int step = 0; step < 4; ++step) {
        const auto packet = encoder->encode(image(width, height, step * 8));
        const auto types  = nalTypes(packet.bytes);
        check(packet.bytes.size() > 4 && packet.bytes[0] == 0 && packet.bytes[1] == 0, size + "a packet starts with a start code");
        if (step == 0)
            check(packet.keyframe && contains(types, 7) && contains(types, 8) && contains(types, 5), size + "the first packet is SPS, PPS, IDR");
        else
            check(!packet.keyframe && contains(types, 1) && !contains(types, 5), size + "a later packet is a P picture");
    }
    bool refused = false;
    try {
        static_cast<void>(encoder->encode(image(width, height + 2, 0)));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused, size + "an image of another size is refused");
}

#ifdef WEBFRONT_TEST_JPEG_DECODER
/// Decodes a file of image(width, height, 0) with libjpeg: the data is sound and the colours are where they were. The
/// default error handler of libjpeg ends the test on a file it cannot read.
void decodes(const std::vector<std::uint8_t>& bytes, int width, int height, const std::string& size) {
    jpeg_decompress_struct decoder{};
    jpeg_error_mgr         errors{};
    decoder.err = jpeg_std_error(&errors);
    jpeg_create_decompress(&decoder);
    jpeg_mem_src(&decoder, bytes.data(), static_cast<unsigned long>(bytes.size()));
    jpeg_read_header(&decoder, TRUE);
    decoder.out_color_space = JCS_RGB;
    jpeg_start_decompress(&decoder);
    const auto                rowBytes = static_cast<std::size_t>(decoder.output_width) * 3;
    std::vector<std::uint8_t> pixels(rowBytes * decoder.output_height);
    while (decoder.output_scanline < decoder.output_height) {
        JSAMPROW row = pixels.data() + rowBytes * decoder.output_scanline;
        jpeg_read_scanlines(&decoder, &row, 1);
    }
    jpeg_finish_decompress(&decoder);
    const bool whole = static_cast<int>(decoder.output_width) == width && static_cast<int>(decoder.output_height) == height && errors.num_warnings == 0;
    jpeg_destroy_decompress(&decoder);
    check(whole, size + "libjpeg decodes the whole image without a warning");
    if (!whole)
        return;
    // Away from where the gradient wraps; red and blue exchanged would be off by dozens of levels.
    for (const auto& [x, y] : {
             std::pair{ 40,  40},
             std::pair{200, 100},
             std::pair{100, 200}
    }) {
        const auto at   = static_cast<std::size_t>(y) * rowBytes + static_cast<std::size_t>(x) * 3;
        const auto near = [&](std::size_t channel, int expected) {
            return std::abs(int{pixels[at + channel]} - expected) <= 12;
        };
        check(near(0, x) && near(1, y) && near(2, 96), size + "the colour at " + std::to_string(x) + "," + std::to_string(y));
    }
}
#endif

/// Whether the JPEG encoder of the machine works here; what it gives is checked.
bool checkJpeg() {
    std::unique_ptr<video::JpegEncoder> encoder;
    try {
        encoder = video::makeHardwareJpegEncoder();
    } catch (const video::Unavailable& error) {
        std::cout << error.what() << '\n';
        return false;
    }
    // One encoder takes any size, and again a smaller one after a larger one.
    for (const auto& [width, height] : {
             std::pair{ 960,  720},
             std::pair{1920, 1080},
             std::pair{ 321,  241}
    }) {
        const auto bytes = encoder->encode(image(width, height, 0), width, height);
        const auto size  = std::string(encoder->name()) + ' ' + std::to_string(width) + "x" + std::to_string(height) + ": ";
        check(bytes.size() > 4 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[bytes.size() - 2] == 0xff && bytes.back() == 0xd9,
              size + "a file starts and ends as a JPEG");
        bool sized = false;
        for (std::size_t at = 0; at + 8 < bytes.size() && !sized; ++at)
            sized = bytes[at] == 0xff && bytes[at + 1] == 0xc0 && (bytes[at + 5] << 8 | bytes[at + 6]) == height
                    && (bytes[at + 7] << 8 | bytes[at + 8]) == width;
        check(sized, size + "a baseline frame of the size of the image");
#ifdef WEBFRONT_TEST_JPEG_DECODER
        decodes(bytes, width, height, size);
#endif
    }
    bool refused = false;
    try {
        static_cast<void>(encoder->encode(image(64, 66, 0), 64, 64));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused, "an image of another size than said is refused");
    std::cout << encoder->name() << " encoded\n";
    return true;
}

#ifdef _MSC_VER
/// A Windows interface thread is a single-threaded apartment: an encoder made there is used, and destroyed, elsewhere.
void leavesItsThread(const video::Backend& backend) {
    std::unique_ptr<video::Encoder> encoder;
    std::exception_ptr              failure;
    std::thread([&] {
        const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        try {
            encoder = backend.make(640, 480);
            static_cast<void>(encoder->encode(image(640, 480, 0)));
        } catch (...) {
            failure = std::current_exception();
        }
        if (SUCCEEDED(initialized))
            CoUninitialize();
    }).join();
    if (failure)
        std::rethrow_exception(failure);
    const auto packet = encoder->encode(image(640, 480, 8));
    check(!packet.keyframe && !packet.bytes.empty(), std::string(backend.name) + ": the stream goes on after the apartment that made it ended");
}
#endif

void checkBackend(const video::Backend& backend) {
    encodes(backend, 960, 720);
    encodes(backend, 1920, 1080);
#ifdef _MSC_VER
    leavesItsThread(backend);
#endif
    // Two viewers have two independent streams.
    const auto first  = backend.make(640, 480);
    const auto second = backend.make(640, 480);
    static_cast<void>(first->encode(image(640, 480, 0)));
    check(second->encode(image(640, 480, 0)).keyframe, std::string(backend.name) + ": the first packet of a second encoder is a keyframe");
}

/// The connections BrowserVideo sees: an identifier, and the generation that makes two of its connections differ.
struct Connections {
    struct UI {
        int               number     = 0;
        int               generation = 0;
        [[nodiscard]] int id() const noexcept {
            return number;
        }
        friend bool operator==(const UI&, const UI&) = default;
    };
    std::vector<UI>         open{};
    std::function<void(UI)> closing{};
    int                     subscribeUIClosed(std::function<void(UI)> handler) {
        closing = std::move(handler);
        return 0;
    }
    void close(UI ui) {
        std::erase(open, ui);
        closing(ui);
    }
    void forEachUI(const auto& visit) const {
        for (const auto& ui : open)
            visit(ui);
    }
};

struct Counting final : video::Encoder {
    int              packets = 0;
    std::string_view name() const noexcept override {
        return "counting";
    }
    video::Packet encode(std::span<const std::uint8_t>) override {
        const bool first = packets++ == 0;
        return {{static_cast<std::uint8_t>(packets)}, first};
    }
};

void streamsFollowConnections() {
    Connections         app{{{1, 1}}};
    video::BrowserVideo videos{app, [](int, int) -> std::unique_ptr<video::Encoder> {
                                   return std::make_unique<Counting>();
                               }};
    const auto          pixels = image(4, 4, 0);
    const auto          next   = [&](Connections::UI ui) {
        return videos.encode(ui, pixels, 4, 4).value().packet.keyframe;
    };
    check(next({1, 1}) && !next({1, 1}), "a browser keeps its stream");
    app.open = {
        {1, 2}
    };
    check(next({1, 2}), "a new connection with a used identifier starts its own stream");
    app.open = {
        {2, 3}
    };
    check(next({2, 3}), "another browser has its own stream");
    app.close({1, 2});
    check(videos.size() == 1, "the stream of a browser that leaves ends at once");
    check(!videos.encode({1, 2}, pixels, 4, 4) && videos.size() == 1, "a browser that left gets no stream");
    videos.release({2, 3});
    check(videos.size() == 0 && next({2, 3}), "a released stream starts again with a keyframe");
}

/// The parameter sets VideoToolbox writes say nothing of reordering, and WKWebView then keeps the images.
void sequenceParametersForbidReordering() {
    const std::vector<std::uint8_t> toolbox{0, 0, 0, 1, 0x27, 0x42, 0x00, 0x0d, 0xab, 0x40, 0xa0, 0xfd, 0x35, 0x02, 0x02, 0x06, 0x02};
    const std::vector<std::uint8_t> rest{0, 0, 0, 1, 0x28, 0xce, 0x3c, 0x80};
    auto                            keyframe = toolbox;
    keyframe.insert(keyframe.end(), rest.begin(), rest.end());
    video::detail::forbidReordering(keyframe);
    check(keyframe.size() > toolbox.size() + rest.size() && std::equal(toolbox.begin(), toolbox.begin() + 12, keyframe.begin())
              && std::equal(rest.rbegin(), rest.rend(), keyframe.rbegin()),
          "the restriction is added to the sequence parameters, and to nothing else");
    const auto once = keyframe;
    video::detail::forbidReordering(keyframe);
    check(keyframe == once, "parameters that have the restriction are left as they are");
}

#ifdef WEBFRONT_VIDEO_VAAPI
/// The level says what the stream asks of a decoder, at 60 images a second.
void levelsHoldTheRate() {
    using video::vaapi::levelFor;
    check(levelFor(960, 720) == 32 && levelFor(1920, 1080) == 42 && levelFor(2560, 1440) == 51 && levelFor(3840, 2160) == 52,
          "a level holds the size and the rate");
}

/// A driver may write one parameter set and not the other: the keyframe gets the one it lacks, in order.
void keyframesAreCompleted() {
    const std::vector<std::uint8_t> sequence{0, 0, 0, 1, 0x67, 1}, picture{0, 0, 0, 1, 0x68, 2}, slice{0, 0, 0, 1, 0x65, 3};
    const auto                      joined = [](std::initializer_list<std::vector<std::uint8_t>> units) {
        std::vector<std::uint8_t> bytes;
        for (const auto& unit : units)
            bytes.insert(bytes.end(), unit.begin(), unit.end());
        return bytes;
    };
    for (const auto& given : {joined({slice}), joined({sequence, slice}), joined({picture, slice}), joined({sequence, picture, slice})}) {
        auto keyframe = given;
        video::vaapi::complete(keyframe, sequence, picture);
        check(keyframe == joined({sequence, picture, slice}), "a keyframe has SPS, PPS and its slice");
    }
}
#endif

#if defined(WEBFRONT_VIDEO_NVENC) && !defined(_WIN32)
/// A library that does not load is reported with the loader's own words, which name what it could not open: on a Jetson,
/// a library that the driver's one needs.
void loadingSaysWhy() {
    constexpr auto library = "libwebfront-absent.so.1";
    const bool     absent  = !dlopen(library, RTLD_NOW | RTLD_LOCAL);
    const char*    words   = absent ? dlerror() : nullptr;
    const auto     loader  = std::string(words ? words : "");
    std::string    reason;
    try {
        static_cast<void>(video::nvenc::function(library, "none"));
    } catch (const video::Unavailable& error) {
        reason = error.what();
    }
    check(!loader.empty() && reason == std::string("NVENC: cannot load ") + library + ": " + loader,
          "a library that does not load is unavailable, with the loader's reason: " + reason);
}
#endif

}  // namespace

int main(int argc, char** argv) {
    const bool             required = argc >= 2 && std::string_view(argv[1]) == "--require";
    const std::string_view wanted   = required && argc == 3 ? argv[2] : "";

    bool refused = false;
    try {
        static_cast<void>(video::makeHardwareEncoder(961, 720));
    } catch (const std::invalid_argument&) {
        refused = true;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    check(refused, "an odd size is refused, with or without a GPU");
    refused = false;
    try {
        static_cast<void>(video::makeHardwareEncoder(32768, 32768));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused, "a size beyond what H.264 holds is refused");
    streamsFollowConnections();
    sequenceParametersForbidReordering();
#if defined(WEBFRONT_VIDEO_NVENC) && !defined(_WIN32)
    loadingSaysWhy();
#endif

#ifdef WEBFRONT_VIDEO_VAAPI
    keyframesAreCompleted();
    levelsHoldTheRate();
#endif

#ifdef WEBFRONT_VIDEO_VIDEOTOOLBOX
    // A virtual Mac may have no hardware encoder: the encoder macOS runs on the processor checks the same code.
    try {
        checkBackend({"VideoToolbox", &video::makeVideoToolboxSoftwareEncoder});
    } catch (const std::exception& error) {
        check(false, error.what());
    }
#endif

    std::size_t usable = 0;
    bool        found  = wanted.empty();
    for (const auto& backend : video::backends()) {
        try {
            checkBackend(backend);
            ++usable;
            found = found || backend.name == wanted;
            std::cout << backend.name << " encoded\n";
        } catch (const video::Unavailable& error) {
            std::cout << error.what() << '\n';
        } catch (const std::exception& error) {
            std::cerr << backend.name << ": " << error.what() << '\n';
            ++failures;
        }
    }

    try {
        const auto encoder = video::makeHardwareEncoder(960, 720);
        check(usable > 0, "an encoder is made only where a backend works");
    } catch (const video::Unavailable& error) {
        check(usable == 0, std::string("a working backend is chosen: ") + error.what());
    } catch (const std::exception& error) {
        check(false, error.what());
    }

    try {
        if (checkJpeg()) {
            ++usable;
            found = found || wanted == "nvJPEG";
        }
    } catch (const std::exception& error) {
        check(false, std::string("JPEG: ") + error.what());
    }

    if (failures != 0 || (required && (usable == 0 || !found)))
        return 1;
    if (usable == 0) {
        std::cout << "skipped: no hardware video encoder in this build or on this machine\n";
        return 77;
    }
    return 0;
}
