// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: One H.264 stream per browser, and the page script that decodes and draws it on a canvas.
// Thread: thread-safe | Alloc: unrestricted
// LLM: public API of an optional component; encode() returns nothing whenever the application must send pixels instead

#pragma once

#include "../../tooling/Logger.hpp"
#include "HardwareEncoder.hpp"

#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace webfront::video {

/** @brief What a page needs to draw the packets: add it with ui.addScript before the page's own script.
 *
 * `webFrontVideo.painter(canvas)` gives `await painter.accepts()`, whether this page can decode H.264, and
 * `await painter.draw(bytes, keyframe)`, which resolves true once the image is on the canvas. A decoder that fails
 * makes draw() resolve false and accepts() false from then on: the page then asks the host for pixels. */
inline constexpr std::string_view pageScript = R"js(
(() => {
    if (globalThis.webFrontVideo) return;
    // The codec string of a stream, from the sequence parameter set its keyframes start with.
    const codecOf = bytes => {
        for (let i = 0; i + 6 < bytes.length; ++i)
            if (!bytes[i] && !bytes[i + 1] && bytes[i + 2] === 1 && (bytes[i + 3] & 0x1f) === 7)
                return "avc1." + [bytes[i + 4], bytes[i + 5], bytes[i + 6]].map(byte => byte.toString(16).padStart(2, "0")).join("");
        throw new Error("No sequence parameter set in the keyframe");
    };
    globalThis.webFrontVideo = {
        painter(canvas) {
            let decoder = null, waiting = null, broken = false, timestamp = 0;
            const supported = typeof VideoDecoder === "function"
                ? VideoDecoder.isConfigSupported({codec: "avc1.42e028"}).then(answer => answer.supported === true, () => false)
                : Promise.resolve(false);
            const give = (settle, value) => {
                const pending = waiting;
                waiting = null;
                if (pending) { clearTimeout(pending.timer); pending[settle](value); }
            };
            const open = () => new VideoDecoder({
                output: frame => waiting && frame.timestamp === waiting.timestamp ? give("resolve", frame) : frame.close(),
                error: error => give("reject", error)
            });
            const decode = (bytes, keyframe) => new Promise((resolve, reject) => {
                const timer = setTimeout(() => give("reject", new Error("The decoder gave no image")), 5000);
                waiting = {timestamp: ++timestamp, resolve, reject, timer};
                try {
                    decoder.decode(new EncodedVideoChunk({type: keyframe ? "key" : "delta", timestamp, data: bytes}));
                } catch (error) { give("reject", error); }
            });
            return {
                async accepts() { return !broken && await supported; },
                async draw(bytes, keyframe) {
                    if (broken) return false;
                    try {
                        if (keyframe) {
                            decoder ??= open();
                            decoder.configure({codec: codecOf(bytes), optimizeForLatency: true});
                        } else if (!decoder) throw new Error("A stream starts with a keyframe");
                        const frame = await decode(bytes, keyframe);
                        if (canvas.width !== frame.displayWidth || canvas.height !== frame.displayHeight)
                            Object.assign(canvas, {width: frame.displayWidth, height: frame.displayHeight});
                        canvas.getContext("2d").drawImage(frame, 0, 0);
                        frame.close();
                        return true;
                    } catch (error) {
                        console.warn("H.264 decoding failed, asking for pixels:", error);
                        broken = true;
                        if (decoder && decoder.state !== "closed") decoder.close();
                        return false;
                    }
                }
            };
        }
    };
})();
)js";

/// A packet and what encoded it.
struct Encoded {
    Packet           packet;
    std::string_view encoder;
};

/** @brief The video streams of the browsers of an application: one encoder each, made at its first image and remade when
 * the size of its images changes. Streams of browsers that left are dropped when another one appears. */
template <typename App>
class BrowserVideo {
public:
    using UI = typename App::UI;

    /// `app` must outlive every call to encode(). Without an argument, the hardware encoder of the machine.
    explicit BrowserVideo(App& app, EncoderFactory factory = &makeHardwareEncoder) : application(app), encoders(std::move(factory)) { }

    /** @brief The next packet of the stream of `ui`, from width * height pixels of 4 bytes, R, G, B, A; or nothing, and
     * the application sends the pixels: no encoder here, a size no encoder takes, or an encoder that failed. */
    [[nodiscard]] std::optional<Encoded> encode(const UI& ui, std::span<const std::uint8_t> rgba, int width, int height) {
        const std::scoped_lock lock{mutex};
        if (!encoders || width <= 0 || height <= 0 || width % 2 != 0 || height % 2 != 0)
            return std::nullopt;
        const auto id    = ui.id();
        auto       found = streams.find(id);
        if (found == streams.end()) {
            forgetClosed();
            found = streams.emplace(id, Stream{}).first;
        }
        auto& stream = found->second;
        // An identifier is used again long after its browser left: the value tells the connections apart.
        if (stream.owner != ui || stream.width != width || stream.height != height)
            stream = Stream{ui, nullptr, width, height, false};
        if (stream.failed)
            return std::nullopt;
        try {
            if (!stream.encoder)
                stream.encoder = encoders(width, height);
            return Encoded{stream.encoder->encode(rgba), stream.encoder->name()};
        } catch (const std::exception& error) {
            log::warn("Video encoding stopped for a browser, which receives pixels: {}", error.what());
            stream.encoder.reset();
            stream.failed = true;
            return std::nullopt;
        }
    }

    /// How many browsers have a stream.
    [[nodiscard]] std::size_t size() const {
        const std::scoped_lock lock{mutex};
        return streams.size();
    }

private:
    struct Stream {
        std::optional<UI>        owner;
        std::unique_ptr<Encoder> encoder;
        int                      width  = 0;
        int                      height = 0;
        bool                     failed = false;
    };

    App&                                                       application;
    EncoderFactory                                             encoders;
    mutable std::mutex                                         mutex;
    std::map<decltype(std::declval<const UI&>().id()), Stream> streams;

    void forgetClosed() {
        std::set<decltype(std::declval<const UI&>().id())> open;
        application.forEachUI([&open](UI other) {
            open.insert(other.id());
        });
        std::erase_if(streams, [&open](const auto& stream) {
            return !open.contains(stream.first);
        });
    }
};

}  // namespace webfront::video
