// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — examples
// Role: The thread that analyses the images, and the callbacks and page that show each one with its own results.
// Thread: thread-safe | Alloc: unrestricted
// LLM: example; the analyser must outlive the application that registers its callbacks

#pragma once

// The results travel with the image they were computed from, in one message: a box is never drawn on another image, however
// slow the detector or the page. Each stage takes the newest image and skips the others, so nothing queues up.
//
//   vision.options()                 -> [the host encodes JPEG, the application asks for pixels, [label, ...]]
//   vision.next(after, jpeg)         -> [sequence, is JPEG, width, height, bytes, detections, milliseconds of analysis]
//   vision.shown(sequence, jpeg, detections, edges)   the page drew it; edges holds, for each box, the colour read on its left
//                                       edge as 0xRRGGBB
//
// `detections` is a Float32Array of six numbers for each box (Detector.hpp).

#include "Detector.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace vision {

// A message holds one image and its results. The policy bounds it to 64 MiB by default: pixels in RGBA up to 3840 x 2160
// (33 MB) fit, 7680 x 4320 (133 MB) need JPEG or a policy with a larger maxMessageSize (docs/IMAGE_STREAMS.md).
static_assert(static_cast<std::size_t>(width) * height * 4 + 64 * 1024 <= webfront::http::maxMessageSize<webfront::http::DefaultBuffersPolicy>());

struct Result {
    std::shared_ptr<const imagestream::Source::Image> image;
    std::vector<float>                                detections;
    double                                            milliseconds = 0;
};

/// Runs the detector on its own thread, on the newest image each time.
class Analyser {
public:
    explicit Analyser(const imagestream::Source& source)
        : worker([this, &source](std::stop_token stopping) {
              run(source, stopping);
          }) { }

    [[nodiscard]] std::shared_ptr<const Result> latest() const {
        std::scoped_lock lock(mutex);
        return result;
    }

private:
    mutable std::mutex            mutex;
    std::shared_ptr<const Result> result;
    std::jthread                  worker;  // last: stopped and joined before what it writes is destroyed

    void run(const imagestream::Source& source, std::stop_token stopping) {
        std::uint32_t analysed = 0;
        while (!stopping.stop_requested()) {
            auto image = source.latest();
            if (!image || image->sequence == analysed) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            analysed                 = image->sequence;
            const auto       started = std::chrono::steady_clock::now();
            auto             values  = pack(detect(image->pixels));
            const auto       elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            auto             next    = std::make_shared<const Result>(Result{std::move(image), std::move(values), elapsed});
            std::scoped_lock lock(mutex);
            result = std::move(next);
        }
    }
};

inline constexpr std::string_view page = R"js(
(async () => {
    const call = (name, ...args) => webFront.cppFunction(name)(...args);
    const colours = ["#ff00ff", "#00ffff"];
    const status = document.body.appendChild(document.createElement("p"));
    const canvas = document.body.appendChild(document.createElement("canvas"));
    canvas.style.maxWidth = "100%";
    const [hostEncodes, forceRaw, labels] = await call("vision.options");
    let jpeg = hostEncodes && !forceRaw && typeof createImageBitmap === "function";
    let last = 0, drawn = 0;
    const started = performance.now();
    for (;;) {
        const [sequence, compressed, width, height, bytes, detections, analysis] = await call("vision.next", last, jpeg);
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
        context.font = "16px sans-serif";
        context.lineWidth = 4;
        const edges = [], found = [];
        for (let at = 0; at < detections.length; at += 6) {
            const [x, y, boxWidth, boxHeight, score, label] = detections.subarray(at, at + 6);
            context.strokeStyle = context.fillStyle = colours[label % colours.length];
            context.strokeRect(x, y, boxWidth, boxHeight);
            const name = `${labels[label]} ${Math.round(score * 100)} %`;
            context.fillText(name, Math.min(x + boxWidth + 6, width - context.measureText(name).width), y + 18);
            found.push(name);
        }
        for (let at = 0; at < detections.length; at += 6) {
            const [r, g, b] = context.getImageData(detections[at], detections[at + 1] + Math.floor(detections[at + 3] / 2), 1, 1).data;
            edges.push((r << 16) | (g << 8) | b);
        }
        await call("vision.shown", sequence, compressed, detections, new Uint32Array(edges));
        status.textContent = `image ${sequence}: ${found.join(", ")}, analysed in ${analysis.toFixed(1)} ms, ` +
            `${(++drawn * 1000 / (performance.now() - started)).toFixed(1)} drawn per second`;
    }
})().catch(error => console.error(error));
)js";

using Frame = std::tuple<std::uint32_t, bool, std::uint32_t, std::uint32_t, std::vector<std::uint8_t>, std::vector<float>, double>;
using Shown = std::function<void(std::uint32_t, bool, std::vector<float>, std::vector<std::uint32_t>)>;

/// Registers the callbacks and adds the page to each browser. `shown` hears of every image the page drew.
template <typename App>
void serve(App& app, const Analyser& analyser, bool forceRaw, Shown shown = {}) {
    app.cppFunction("vision.options", [forceRaw] {
        return std::tuple<bool, bool, std::vector<std::string>>{imagestream::encodesJpeg, forceRaw, labels()};
    });
    app.cppFunction("vision.next", [&app, &analyser](std::uint32_t after, bool jpeg) -> webfront::ResultTask<Frame> {
        // Waiting suspends this call only; leaving the page cancels it.
        auto result = analyser.latest();
        while (!result || result->image->sequence <= after) {
            co_await app.resumeAfter(std::chrono::milliseconds(2));
            result = analyser.latest();
        }
        const auto& image      = *result->image;
        const bool  compressed = jpeg && imagestream::encodesJpeg;
        co_return Frame{image.sequence,
                        compressed,
                        width,
                        height,
                        compressed ? imagestream::encodeJpeg(image.pixels) : image.pixels,
                        result->detections,
                        result->milliseconds};
    });
    app.cppFunction("vision.shown", [shown](std::uint32_t sequence, bool jpeg, std::vector<float> detections, std::vector<std::uint32_t> edges) {
        if (shown)
            shown(sequence, jpeg, std::move(detections), std::move(edges));
    });
    app.onUIStarted([](typename App::UI ui) {
        ui.addScript(imagestream::drawing);
        ui.addScript(page);
    });
}

}  // namespace vision
