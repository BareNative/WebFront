// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — examples
// Role: A source of images and the callbacks and page that show them: JPEG frames, or pixels in a typed array.
// Thread: thread-safe | Alloc: unrestricted
// LLM: example; the source must outlive the application that registers its callbacks

#pragma once

// The track docs/IMAGE_STREAMS.md selects. The page asks for an image only once the previous one is drawn, and gets the
// newest one: what the page has no time for is skipped, nothing queues up, however slow the engine.
//
//   image.options()                  -> [the host encodes JPEG, the application asks for pixels]
//   image.next(after, jpeg)          -> [sequence, is JPEG, width, height, bytes], once an image newer than `after` exists
//   image.shown(sequence, jpeg, rgb)    the page drew it; rgb is the pixel at (4, 4) as 0xRRGGBB
//
// The bytes are a JPEG file when `is JPEG`, otherwise width * height * 4 bytes, R, G, B, A. Without a JPEG library in the
// build (WEBFRONT_EXAMPLE_JPEG) or without createImageBitmap in the page, the pixels are sent.

#include <webfront/WebFront.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

#ifdef WEBFRONT_EXAMPLE_JPEG
// clang-format off
#include <cstdio>
#include <cstdlib>
#include <jpeglib.h>
// clang-format on
#endif

namespace imagestream {

inline constexpr int width  = 960;
inline constexpr int height = 720;

#ifdef WEBFRONT_EXAMPLE_JPEG
inline constexpr bool encodesJpeg = true;

/// JPEG at quality 0.85 of an RGBA image. libjpeg's default error handler ends the process, which only memory exhaustion
/// reaches here.
inline std::vector<std::uint8_t> encodeJpeg(const std::vector<std::uint8_t>& rgba) {
    jpeg_compress_struct info{};
    jpeg_error_mgr       errors{};
    info.err = jpeg_std_error(&errors);
    jpeg_create_compress(&info);
    unsigned char* output = nullptr;
    unsigned long  size   = 0;
    jpeg_mem_dest(&info, &output, &size);
    info.image_width      = width;
    info.image_height     = height;
    info.input_components = 3;
    info.in_color_space   = JCS_RGB;
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, 85, TRUE);
    jpeg_start_compress(&info, TRUE);
    std::vector<std::uint8_t> row(static_cast<std::size_t>(width) * 3);
    while (info.next_scanline < info.image_height) {
        const auto* source = rgba.data() + static_cast<std::size_t>(info.next_scanline) * width * 4;
        for (std::size_t x = 0; x < static_cast<std::size_t>(width); ++x)
            for (std::size_t channel = 0; channel < 3; ++channel)
                row[3 * x + channel] = source[4 * x + channel];
        auto* line = row.data();
        jpeg_write_scanlines(&info, &line, 1);
    }
    jpeg_finish_compress(&info);
    std::vector<std::uint8_t> result(output, output + size);
    jpeg_destroy_compress(&info);
    std::free(output);
    return result;
}
#else
inline constexpr bool            encodesJpeg = false;
inline std::vector<std::uint8_t> encodeJpeg(const std::vector<std::uint8_t>&) {
    return {};
}
#endif

/// Stands for a camera: draws 30 images a second on its own thread, a bar sweeping a gradient under a red corner.
class Source {
public:
    struct Image {
        std::uint32_t             sequence = 0;
        std::vector<std::uint8_t> pixels;
    };

    /// The left edge of the bar of an image; 24 pixels wide, cut at the edge of the image.
    static constexpr int barAt(std::uint32_t sequence) {
        return static_cast<int>(sequence * 8 % width);
    }
    static constexpr int barWidth   = 24;
    static constexpr int cornerSize = 32;

    static Image paint(std::uint32_t sequence) {
        Image       image{sequence, std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4)};
        const int   bar = barAt(sequence);
        std::size_t at  = 0;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x, at += 4) {
                const bool corner    = x < cornerSize && y < cornerSize;
                const bool swept     = x >= bar && x < bar + barWidth;
                image.pixels[at]     = static_cast<std::uint8_t>(corner || swept ? 255 : x * 255 / width);
                image.pixels[at + 1] = static_cast<std::uint8_t>(corner ? 0 : swept ? 255 : y * 255 / height);
                image.pixels[at + 2] = static_cast<std::uint8_t>(corner ? 0 : swept ? 255 : 96);
                image.pixels[at + 3] = 255;
            }
        return image;
    }

    Source()
        : worker([this](std::stop_token stopping) {
              run(stopping);
          }) { }

    [[nodiscard]] std::shared_ptr<const Image> latest() const {
        std::scoped_lock lock(mutex);
        return image;
    }

private:
    mutable std::mutex           mutex;
    std::shared_ptr<const Image> image;
    std::jthread                 worker;  // last: stopped and joined before what it writes is destroyed

    void run(std::stop_token stopping) {
        auto tick = std::chrono::steady_clock::now();
        for (std::uint32_t sequence = 1; !stopping.stop_requested(); ++sequence) {
            auto next = std::make_shared<const Image>(paint(sequence));
            {
                std::scoped_lock lock(mutex);
                image = std::move(next);
            }
            tick += std::chrono::milliseconds(33);
            std::this_thread::sleep_until(tick);
        }
    }
};

/// What the pages that show an image share: globalThis.drawImageOfHost(canvas, compressed, width, height, bytes).
inline constexpr std::string_view drawing = R"js(
globalThis.drawImageOfHost = async (canvas, compressed, width, height, bytes) => {
    if (canvas.width !== width || canvas.height !== height) {
        canvas.width = width;
        canvas.height = height;
    }
    const context = canvas.getContext("2d");
    if (compressed) {
        const bitmap = await createImageBitmap(new Blob([bytes], {type: "image/jpeg"}));
        context.drawImage(bitmap, 0, 0);
        bitmap.close();
    } else
        context.putImageData(new ImageData(new Uint8ClampedArray(bytes.buffer, bytes.byteOffset, bytes.byteLength), width, height), 0, 0);
    return context;
};
)js";

inline constexpr std::string_view page = R"js(
(async () => {
    const call = (name, ...args) => webFront.cppFunction(name)(...args);
    const status = document.body.appendChild(document.createElement("p"));
    const canvas = document.body.appendChild(document.createElement("canvas"));
    canvas.style.maxWidth = "100%";
    const [hostEncodes, forceRaw] = await call("image.options");
    let jpeg = hostEncodes && !forceRaw && typeof createImageBitmap === "function";
    let last = 0, drawn = 0;
    const started = performance.now();
    for (;;) {
        const [sequence, compressed, width, height, bytes] = await call("image.next", last, jpeg);
        last = sequence;
        let context;
        try {
            context = await drawImageOfHost(canvas, compressed, width, height, bytes);
        } catch (error) {
            if (!compressed)
                throw error;
            console.warn("JPEG decoding failed, asking for pixels", error);
            jpeg = false;
            continue;
        }
        const [r, g, b] = context.getImageData(4, 4, 1, 1).data;
        await call("image.shown", sequence, compressed, (r << 16) | (g << 8) | b);
        status.textContent = `${compressed ? "JPEG" : "pixels"}, image ${sequence}, ` +
            `${(++drawn * 1000 / (performance.now() - started)).toFixed(1)} drawn per second`;
    }
})().catch(error => console.error(error));
)js";

using Frame = std::tuple<std::uint32_t, bool, std::uint32_t, std::uint32_t, std::vector<std::uint8_t>>;

/// Registers the callbacks and adds the page to each browser. `shown` hears of every image the page drew.
template <typename App>
void serve(App& app, const Source& source, bool forceRaw, std::function<void(std::uint32_t, bool, std::uint32_t)> shown = {}) {
    app.cppFunction("image.options", [forceRaw] {
        return std::tuple<bool, bool>{encodesJpeg, forceRaw};
    });
    app.cppFunction("image.next", [&app, &source](std::uint32_t after, bool jpeg) -> webfront::ResultTask<Frame> {
        // Waiting suspends this call only; leaving the page cancels it.
        auto image = source.latest();
        while (!image || image->sequence <= after) {
            co_await app.resumeAfter(std::chrono::milliseconds(2));
            image = source.latest();
        }
        const bool compressed = jpeg && encodesJpeg;
        co_return Frame{image->sequence, compressed, width, height, compressed ? encodeJpeg(image->pixels) : image->pixels};
    });
    app.cppFunction("image.shown", [shown](std::uint32_t sequence, bool jpeg, std::uint32_t colour) {
        if (shown)
            shown(sequence, jpeg, colour);
    });
    app.onUIStarted([](typename App::UI ui) {
        ui.addScript(drawing);
        ui.addScript(page);
    });
}

}  // namespace imagestream
