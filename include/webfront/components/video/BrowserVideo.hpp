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
#include "SequenceParameters.hpp"

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace webfront::video {

/** @brief What a page needs to draw the packets: add it with ui.addScript before the page's own script.
 *
 * `webFrontVideo.painter(canvas)` gives `await painter.accepts()`, whether this page can decode H.264, and
 * `await painter.draw(bytes, keyframe)`, which resolves true once the image is on the canvas. A decoder that fails
 * makes draw() resolve false and accepts() false from then on: the page then asks the host for pixels. The console says
 * which image failed, after how long, and what the decoder held then. */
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
            let decoder = null, waiting = null, broken = false, timestamp = 0, given = 0;
            const supported = typeof VideoDecoder === "function"
                ? VideoDecoder.isConfigSupported({codec: "avc1.42e028"}).then(answer => answer.supported === true, () => false)
                : Promise.resolve(false);
            const give = (settle, value) => {
                const pending = waiting;
                waiting = null;
                if (pending) { clearTimeout(pending.timer); pending[settle](value); }
            };
            const open = () => new VideoDecoder({
                output: frame => {
                    ++given;
                    if (waiting && frame.timestamp === waiting.timestamp) give("resolve", frame);
                    else frame.close();
                },
                error: error => give("reject", error)
            });
            const decode = (bytes, keyframe) => new Promise((resolve, reject) => {
                const timer = setTimeout(() => give("reject", new Error("The decoder gave no image")), 5000);
                waiting = {timestamp, resolve, reject, timer};
                try {
                    decoder.decode(new EncodedVideoChunk({type: keyframe ? "key" : "delta", timestamp, data: bytes}));
                } catch (error) { give("reject", error); }
            });
            return {
                async accepts() { return !broken && await supported; },
                async draw(bytes, keyframe) {
                    if (broken) return false;
                    const start = performance.now();
                    ++timestamp;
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
                        // Before the decoder is closed. A time well over the limit is a page that was held, not a slow decoder.
                        const held = decoder ? `decoder ${decoder.state}, ${decoder.decodeQueueSize} in its queue` : "no decoder";
                        console.warn("H.264 decoding failed, asking for pixels:", error, `(image ${timestamp}, ` +
                            `${keyframe ? "keyframe" : "delta"} of ${bytes.length} bytes, after ${Math.round(performance.now() - start)} ms; ` +
                            `${held}, ${given} given before)`);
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
    Packet      packet;
    std::string encoder;
};

/** @brief The video streams of the browsers of an application: one encoder each, made at its first image and remade when
 * the size of its images changes. A stream ends, and frees its encoder, when its browser leaves or with release(). */
template <typename App>
class BrowserVideo {
public:
    using UI = typename App::UI;

    /// `app` must outlive every call to encode(). Without an argument, the hardware encoder of the machine.
    explicit BrowserVideo(App& app, EncoderFactory factory = &makeHardwareEncoder)
        : application(app),
          encoders(std::move(factory)),
          state(std::make_shared<State>()),
          closed(app.subscribeUIClosed([weak = std::weak_ptr<State>{state}](UI ui) {
              if (const auto streams = weak.lock())
                  streams->forget(ui);
          })) { }

    /** @brief The next packet of the stream of `ui`, from width * height pixels of 4 bytes, R, G, B, A; or nothing, and
     * the application sends the pixels: no encoder here, a size no encoder takes, an encoder that failed, or a browser
     * that left. */
    [[nodiscard]] std::optional<Encoded> encode(const UI& ui, std::span<const std::uint8_t> rgba, int width, int height) {
        const std::scoped_lock lock{state->mutex};
        if (!encoders || width <= 0 || height <= 0 || width % 2 != 0 || height % 2 != 0)
            return std::nullopt;
        const auto id    = ui.id();
        auto       found = state->streams.find(id);
        // An identifier is used again long after its browser left: the value tells the connections apart.
        if (found == state->streams.end() || found->second.owner != ui) {
            // A browser that left gets no stream: nothing would end it.
            if (!isOpen(ui))
                return std::nullopt;
            found = state->streams.insert_or_assign(id, Stream{ui, nullptr, width, height, false}).first;
        }
        auto& stream = found->second;
        if (stream.width != width || stream.height != height)
            stream = Stream{ui, nullptr, width, height, false};
        if (stream.failed)
            return std::nullopt;
        try {
            if (!stream.encoder)
                stream.encoder = encoders(width, height);
            auto packet = stream.encoder->encode(rgba);
            if (packet.keyframe)
                detail::forbidReordering(packet.bytes);  // the page waits for each image before it asks for the next
            return Encoded{std::move(packet), std::string{stream.encoder->name()}};
        } catch (const std::exception& error) {
            log::warn("Video encoding stopped for a browser, which receives pixels: {}", error.what());
            stream.encoder.reset();
            stream.failed = true;
            return std::nullopt;
        }
    }

    /// Ends the stream of `ui`, for a browser that now wants pixels: its next packet starts a new one.
    void release(const UI& ui) {
        state->forget(ui);
    }

    /// How many browsers have a stream.
    [[nodiscard]] std::size_t size() const {
        const std::scoped_lock lock{state->mutex};
        return state->streams.size();
    }

private:
    struct Stream {
        std::optional<UI>        owner;
        std::unique_ptr<Encoder> encoder;
        int                      width  = 0;
        int                      height = 0;
        bool                     failed = false;
    };

    // Shared with the closing handler, which may run while this object is destroyed.
    struct State {
        std::mutex                                                 mutex;
        std::map<decltype(std::declval<const UI&>().id()), Stream> streams;

        void forget(const UI& ui) {
            const std::scoped_lock lock{mutex};
            const auto             found = streams.find(ui.id());
            if (found != streams.end() && found->second.owner == ui)
                streams.erase(found);
        }
    };

    using Subscription = decltype(std::declval<App&>().subscribeUIClosed(std::function<void(UI)>{}));

    App&                   application;
    EncoderFactory         encoders;
    std::shared_ptr<State> state;
    Subscription           closed;

    bool isOpen(const UI& ui) {
        bool open = false;
        application.forEachUI([&](const UI& other) {
            open = open || other == ui;
        });
        return open;
    }
};

}  // namespace webfront::video
