// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-11-16
//
// WebFront — examples
// Role: The page of the host-loop example and the callbacks that connect it to the host, which sends video or JPEG where it can.
// Thread: bridge-io | Alloc: unrestricted
// LLM: example UI; the host must outlive the application that registers its callbacks

#pragma once

// The interface WebFront adds to the host: four callbacks and one page. The callbacks run on WebFront's server thread
// and only leave a word for the host's loop; the loop sends each image itself, from its own thread.
//
//   host.info()                                    -> [CUDA device or "", CPU threads]
//   host.settings(engine, paused, glass, quality)  -> revision; engine 0 CPU, 1 CUDA; rejects what the host cannot honour
//   host.nextFrame(framesPerSecond, drawMs, bridgeMs, decodesVideo, decodesJpeg, readsShared)  the calling browser showed its image and
//       wants the next one
//   host.stop()                                    ends the host's loop
//   hostLoop.onFrame(data, [sequence, width, height, raysPerPixel, revision, packed], [engine, paused, glass, quality],
//                    [computeMs, copyMs, packMs])
//       in the page. data is a Uint32Array: the width * height pixels, whose bytes are R, G, B, A, or, when packed, their
//       runs (a length, then the pixel).
//   hostLoop.onVideo(packet, [sequence, width, height, raysPerPixel, revision, keyframe, encoder], [engine, paused, glass, quality],
//                    [computeMs, copyMs, encodeMs])
//       instead of onFrame when the host has a video encoder and the page decodes H.264 (webfront/components/video).
//   hostLoop.onJpeg(file, [sequence, width, height, raysPerPixel, revision, encoder], [engine, paused, glass, quality],
//                   [computeMs, copyMs, encodeMs])
//       instead of onFrame, without video, for an image that runs do not shrink, when the host encodes JPEG on hardware.
//   hostLoop.onShared(number, [sequence, width, height, raysPerPixel, revision], [engine, paused, glass, quality],
//                     [computeMs, copyMs, writeMs])
//       instead of all of these when the page reads the memory the host shares with its window (WebKitGTK,
//       webfront/frontend/SharedImages.hpp): the pixels are there under `number`, and only that number crosses the bridge.

#include "BoingHost.hpp"
#include <webfront/components/video/BrowserVideo.hpp>
#include <webfront/frontend/SharedImages.hpp>
#include <webfront/tooling/Logger.hpp>
#include <webfront/WebFront.hpp>

#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace boing {

/// The whole page, added to WebFront's embedded one: no local file or remote resource to load. WebFront serves it over
/// loopback HTTP and carries calls over WebSocket. The image
/// fills the window and the controls float over it. The page draws the pixels it receives, after expanding their runs
/// when they come packed, or decodes its video, and asks for the next image only once the previous one is on screen.
inline const std::string page = std::string{webfront::video::pageScript} + R"js(
(() => {
    const call = (name, ...args) => webFront.cppFunction(name)(...args);
    const add = (parent, tag, properties = {}) => Object.assign(parent.appendChild(document.createElement(tag)), properties);
    const root = add(document.body, "div", {id: "host-loop"});
    add(root, "style", {textContent: `
        #host-loop { position: fixed; inset: 0; margin: 0; padding: 0; overflow: hidden; background: #0b0d12; color: #f2f4f8;
                     font: 14px/1.4 sans-serif; text-align: left; }
        #host-loop canvas { position: absolute; inset: 0; width: 100%; height: 100%; object-fit: cover; }
        #host-loop .panel { position: absolute; margin: 0; background: rgba(14, 16, 22, .72); border: 1px solid rgba(255, 255, 255, .16);
                            border-radius: 14px; }
        #host-loop .controls { left: 50%; bottom: 20px; transform: translateX(-50%); display: flex; gap: 8px; align-items: center;
                               padding: 8px; white-space: nowrap; }
        #host-loop .stats { left: 20px; top: 20px; max-width: calc(100% - 230px); padding: 10px 14px; font: 11px/1.5 monospace;
                            white-space: pre-wrap; }
        #host-loop .status { left: 50%; bottom: 84px; transform: translateX(-50%); padding: 8px 14px; color: #ffd27d; }
        #host-loop .status:empty { padding: 0; border: 0; }
        #host-loop .chip, #host-loop select, #host-loop button { font: inherit; color: inherit; background: rgba(255, 255, 255, .08);
            border: 1px solid transparent; border-radius: 9px; padding: 7px 12px; cursor: pointer; }
        #host-loop select { appearance: none; -webkit-appearance: none; }
        #host-loop select option { color: #111; background: #fff; }
        #host-loop .chip input { position: absolute; opacity: 0; pointer-events: none; }
        #host-loop .chip:has(input:checked) { background: #f2f4f8; color: #0b0d12; }
        #host-loop .chip:has(input:focus-visible), #host-loop select:focus-visible, #host-loop button:focus-visible { border-color: #9ecbff; outline: none; }
        #host-loop [name=stop] { background: rgba(255, 96, 96, .22); }
        #host-loop [name=cuda] { right: 20px; top: 20px; padding: 10px 16px; border-radius: 14px; text-align: right; background: rgba(14, 16, 22, .72);
                                 border: 2px solid rgba(255, 255, 255, .25); color: #9aa3b2; }
        #host-loop [name=cuda] b { display: block; font: 800 26px/1 sans-serif; letter-spacing: 2px; }
        #host-loop [name=cuda] span { font-size: 12px; }
        #host-loop [name=cuda].on { background: #76b900; border-color: #b6f03c; color: #0b1400; }
        #host-loop [name=cuda]:disabled { cursor: not-allowed; opacity: .6; }
    `});
    const canvas = add(root, "canvas", {width: 960, height: 720});
    canvas.setAttribute("role", "img");
    canvas.setAttribute("aria-label", "Image computed by the host: a ray-traced ball");
    const stats = add(root, "pre", {className: "stats panel"});
    // The engine is one switch, large enough to be read on a capture: lit, CUDA computes; dark, the CPU does.
    const cuda = add(root, "button", {name: "cuda", className: "panel", disabled: true});
    add(cuda, "b", {textContent: "CUDA"});
    const cudaState = add(cuda, "span", {textContent: "unavailable"});
    const controls = add(root, "div", {className: "controls panel"});
    const quality = add(controls, "select", {name: "quality", title: "Image size and rays per pixel"});
    ["Low · 320 × 240", "Medium · 640 × 480", "High · 640 × 480, 4 rays", "Ultra · 960 × 720, 4 rays"]
        .forEach((textContent, value) => add(quality, "option", {value, textContent}));
    const chip = (text, name) => add(add(controls, "label", {className: "chip", textContent: text}), "input", {type: "checkbox", name});
    const glass = chip("Glass and beams", "glass");
    const paused = chip("Pause", "paused");
    const stop = add(controls, "button", {name: "stop", textContent: "Stop the host"});
    // A computation long enough to be followed: its progress comes as a stream of percentages.
    const still = add(controls, "button", {name: "still", textContent: "Time a still"});
    still.onclick = async () => {
        still.disabled = true;
        const started = performance.now();
        try {
            for await (const percent of webFront.cppStream("host.still")()) still.textContent = `Still ${percent} %`;
            still.textContent = `Still in ${Math.round(performance.now() - started)} ms`;
        } catch (error) { fail(error); }
        still.disabled = false;
    };
    const status = add(root, "p", {className: "status panel"});
    status.setAttribute("role", "status");
    const context = canvas.getContext("2d");
    const painter = webFrontVideo.painter(canvas);

    let device = "", cpuThreads = 0, wantCuda = false, stopping = false, sending = 0, settled = 0, requestedAt = 0;
    let framesPerSecond = 0, drawMs = 0, bridgeMs = 0, jpegBroken = false, sharedBroken = false;
    const shownAt = [];
    const captureMode = Boolean(globalThis.hostLoopCapture);
    let captureResolve = null;
    if (captureMode) glass.checked = Boolean(globalThis.hostLoopCapture.glass);
    const showEngine = () => {
        cuda.classList.toggle("on", wantCuda);
        cuda.setAttribute("aria-pressed", String(wantCuda));
        cudaState.textContent = !device ? "unavailable" : wantCuda ? `${device} · on` : `off · CPU, ${cpuThreads} threads`;
    };
    const fail = error => { if (!stopping) status.textContent = error.message; };
    const next = () => {
        requestedAt = performance.now();
        const decodesJpeg = !jpegBroken && typeof createImageBitmap === "function";
        // Defined by the host's web process extension in its own window; the memory arrives shortly after the page.
        const readsShared = !sharedBroken && Boolean(globalThis.webfrontSharedImages?.available());
        painter.accepts().then(video => call("host.nextFrame", framesPerSecond, drawMs, bridgeMs, video, decodesJpeg, readsShared)).catch(fail);
    };
    // A refused choice (CUDA where there is none) is said, and the next image puts the controls back. An image computed
    // before the host took a choice must not: the controls follow only the images of that revision of the settings.
    const send = async () => {
        ++sending;
        status.textContent = "";
        try { settled = Math.max(settled, await call("host.settings", Number(wantCuda), paused.checked, glass.checked, Number(quality.value))); }
        catch (error) { fail(error); }
        --sending;
    };
    for (const control of [quality, glass, paused]) control.onchange = send;
    cuda.onclick = () => { wantCuda = !wantCuda; showEngine(); send(); };
    // The host may end before the answer arrives: say it now, and let a lost connection pass.
    stop.onclick = () => {
        stopping = true;
        status.textContent = "Stop requested: the host application ends its loop.";
        call("host.stop").catch(() => {});
    };

    globalThis.hostLoop = {
        async captureNext(makeGlass) {
            await captureReady;
            if (!captureMode || captureResolve) throw new Error("Capture is unavailable or already pending");
            if (glass.checked !== makeGlass) {
                glass.checked = makeGlass;
                await send();
            }
            return new Promise(resolve => { captureResolve = resolve; next(); });
        },
        onShared(number, meta, settings, times) {
            const bytes = globalThis.webfrontSharedImages.read(number);
            if (!bytes) {  // the memory no longer holds that image: ask again, over the bridge from now on
                sharedBroken = true;
                if (!stopping && (!captureMode || captureResolve)) next();
                return;
            }
            this.onFrame(new Uint32Array(bytes.buffer), meta, settings, times, "sent through shared memory");
        },
        onFrame(data, meta, settings, times, shared) {
            const [, width, height, , , packed] = meta;
            arrived(times);
            requestAnimationFrame(now => {
                const start = performance.now();
                if (canvas.width !== width || canvas.height !== height) Object.assign(canvas, {width, height});
                let pixels = data;
                if (packed) {
                    pixels = new Uint32Array(width * height);
                    for (let i = 0, at = 0; i < data.length; at += data[i], i += 2) pixels.fill(data[i + 1], at, at + data[i]);
                }
                context.putImageData(new ImageData(new Uint8ClampedArray(pixels.buffer), width, height), 0, 0);
                shown(now, start, meta, settings, times,
                    shared ?? (packed ? `sent as runs (${(100 * data.length / pixels.length).toFixed(0)} % of the pixels)` : "sent as pixels"),
                    shared ? "write" : "pack");
            });
        },
        onJpeg(file, meta, settings, times) {
            const [, width, height, , , encoder] = meta;
            arrived(times);
            requestAnimationFrame(async now => {
                const start = performance.now();
                try {
                    const bitmap = await createImageBitmap(new Blob([file], {type: "image/jpeg"}));
                    if (canvas.width !== width || canvas.height !== height) Object.assign(canvas, {width, height});
                    context.drawImage(bitmap, 0, 0);
                    bitmap.close();
                } catch (error) {
                    // As for video: ask again, now saying so, and the host sends pixels.
                    console.warn("JPEG decoding failed, asking for pixels:", error);
                    jpegBroken = true;
                    if (!stopping && (!captureMode || captureResolve)) next();
                    return;
                }
                shown(now, start, meta, settings, times,
                    `sent as JPEG by ${encoder} (${(file.length / 1024).toFixed(1)} KB)`, "encode");
            });
        },
        onVideo(packet, meta, settings, times) {
            const [, , , , , keyframe, encoder] = meta;
            arrived(times);
            requestAnimationFrame(async now => {
                const start = performance.now();
                // A page that cannot decode after all asks again, and now says so: the host sends pixels.
                if (!await painter.draw(packet, keyframe)) {
                    if (!stopping && (!captureMode || captureResolve)) next();
                    return;
                }
                shown(now, start, meta, settings, times,
                    `sent as H.264 by ${encoder} (${(packet.length / 1024).toFixed(1)} KB)`, "encode");
            });
        }
    };
    // What the page measures and says once an image is on the canvas, however it came.
    const arrived = ([computeMs, copyMs, packMs]) => {
        bridgeMs = Math.max(0, performance.now() - requestedAt - computeMs - copyMs - packMs);
    };
    const shown = (now, start, [sequence, width, height, rays, revision], [usedEngine, isPaused, isGlass, usedQuality],
        [computeMs, copyMs, packMs], sent, packing) => {
        drawMs = performance.now() - start;
        shownAt.push(now);
        while (shownAt[0] <= now - 1000) shownAt.shift();
        framesPerSecond = shownAt.length;
        if (!sending && revision >= settled) {
            wantCuda = Boolean(usedEngine); quality.value = usedQuality;
            glass.checked = isGlass; paused.checked = isPaused;
            showEngine();
        }
        const fixed = value => value.toFixed(1).padStart(5);
        stats.textContent =
            `image ${sequence}: ${width} x ${height}, ${rays} ray${rays > 1 ? "s" : ""} per pixel, ` +
            `${usedEngine ? "CUDA" : `CPU, ${cpuThreads} threads`}, ${sent}\n` +
            `compute ${fixed(computeMs)} ms  copy ${fixed(copyMs)} ms  ${packing} ${fixed(packMs)} ms  ` +
            `bridge ${fixed(bridgeMs)} ms  draw ${fixed(drawMs)} ms\n` +
            `displayed ${framesPerSecond} images per second`;
        if (captureMode) {
            const resolve = captureResolve;
            captureResolve = null;
            if (resolve) resolve(sequence);
        } else if (!stopping) next();
    };
    const captureReady = webFront.ready.then(() => call("host.info")).then(([name, threads]) => {
        device = name;
        cpuThreads = threads;
        cuda.disabled = !device;
        showEngine();
        if (!captureMode) next();
    });
    captureReady.catch(fail);
})();
)js";

/// The memory for the largest image of the example, to give to its window and to install(); null where there is none.
inline std::shared_ptr<webfront::images::SharedImages> makeSharedImages() {
    const auto& largest = qualities.back();
    return webfront::images::SharedImages::create(static_cast<std::size_t>(largest.width) * static_cast<std::size_t>(largest.height) * 4);
}

/// The JPEG encoder of the host, made at the first image that needs one and dropped for good if it fails. Used by the
/// host's loop only.
class Jpegs {
public:
    explicit Jpegs(webfront::video::JpegFactory factory) : make(std::move(factory)) { }

    /// The JPEG of the image and what encoded it, or nothing: the pixels are sent.
    std::optional<std::pair<std::vector<std::uint8_t>, std::string>> encode(std::span<const std::uint8_t> rgba, int width, int height) {
        if (!make)
            return std::nullopt;
        try {
            if (!encoder)
                encoder = make();
            return std::pair{encoder->encode(rgba, width, height), std::string{encoder->name()}};
        } catch (const std::exception& error) {
            webfront::log::warn("JPEG encoding stopped, the browsers receive pixels: {}", error.what());
            encoder.reset();
            make = {};
            return std::nullopt;
        }
    }

private:
    webfront::video::JpegFactory                  make;
    std::unique_ptr<webfront::video::JpegEncoder> encoder;
};

/// Registers the callbacks; the application adds `page` to the browsers it opens. `host` must outlive `app`, and its
/// loop must have returned before `app` is destroyed (a request holds the browser it will answer). A browser that decodes
/// video receives it from `encoders`, by default the hardware encoder of the machine, if any. Without video, an image that
/// runs do not shrink goes as JPEG from `jpegEncoder`, when one is given; the rest goes as pixels.
template <typename App>
void install(App&                                            app,
             Host&                                           host,
             webfront::video::EncoderFactory                 encoders    = &webfront::video::makeHardwareEncoder,
             webfront::video::JpegFactory                    jpegEncoder = {},
             std::shared_ptr<webfront::images::SharedImages> shared      = {}) {
    using BrowserUI = typename App::UI;
    app.cppFunction("host.info", [&host] {
        return std::tuple{host.device(), host.threads()};
    });
    app.cppFunction("host.settings", [&host](std::uint32_t engine, bool paused, bool glass, std::uint32_t quality) {
        return host.set({static_cast<Engine>(engine), paused, glass, quality});
    });
    const auto videos = std::make_shared<webfront::video::BrowserVideo<App>>(app, std::move(encoders));
    const auto jpegs  = std::make_shared<Jpegs>(std::move(jpegEncoder));
    app.cppFunction(
        "host.nextFrame",
        [&host,
         videos,
         jpegs,
         shared](BrowserUI ui, double framesPerSecond, double drawMs, double bridgeMs, bool decodesVideo, bool decodesJpeg, bool readsShared) {
            const auto send = [&host, ui, videos, jpegs, shared, decodesVideo, decodesJpeg, readsShared](const Frame& frame) {
                const auto& [engine, paused, glass, quality] = frame.settings;
                // One window owns the memory: another client that claimed to read it would overwrite its images.
                if (readsShared && shared && ui.isEmbeddedView()) {
                    const auto                          start = std::chrono::steady_clock::now();
                    const std::span<const std::uint8_t> rgba{reinterpret_cast<const std::uint8_t*>(frame.pixels.data()), frame.pixels.size() * 4};
                    if (const auto number = shared->write(rgba)) {
                        // With the runs the loop packed before knowing that this page takes the pixels.
                        const double writeMs = frame.packMs + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                        videos->release(ui);  // no encoder is of use to this page
                        host.sentAs("shared", writeMs);
                        ui.jsFunction("hostLoop.onShared")(
                            *number,
                            std::tuple{frame.sequence, frame.scene.width, frame.scene.height, frame.scene.samples * frame.scene.samples, frame.revision},
                            std::tuple{static_cast<std::uint32_t>(engine), paused, glass, quality},
                            std::tuple{frame.computeMs, frame.copyMs, writeMs});
                        return;
                    }
                }
                if (!decodesVideo)
                    videos->release(ui);  // the page gave up on video: free its encoder
                if (decodesVideo) {
                    const auto                          start = std::chrono::steady_clock::now();
                    const std::span<const std::uint8_t> rgba{reinterpret_cast<const std::uint8_t*>(frame.pixels.data()), frame.pixels.size() * 4};
                    if (const auto video = videos->encode(ui, rgba, frame.scene.width, frame.scene.height)) {
                        const double encodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                        host.sentAs("H.264", encodeMs);
                        ui.jsFunction("hostLoop.onVideo")(std::span<const std::uint8_t>{video->packet.bytes},
                                                          std::tuple{frame.sequence,
                                                                     frame.scene.width,
                                                                     frame.scene.height,
                                                                     frame.scene.samples * frame.scene.samples,
                                                                     frame.revision,
                                                                     video->packet.keyframe,
                                                                     std::string{video->encoder}},
                                                          std::tuple{static_cast<std::uint32_t>(engine), paused, glass, quality},
                                                          std::tuple{frame.computeMs, frame.copyMs, encodeMs});
                        return;
                    }
                }
                const bool packed = !frame.packed.empty();
                if (decodesJpeg && !packed) {
                    const auto                          start = std::chrono::steady_clock::now();
                    const std::span<const std::uint8_t> rgba{reinterpret_cast<const std::uint8_t*>(frame.pixels.data()), frame.pixels.size() * 4};
                    if (const auto jpeg = jpegs->encode(rgba, frame.scene.width, frame.scene.height)) {
                        const double encodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                        host.sentAs("JPEG", encodeMs);
                        ui.jsFunction("hostLoop.onJpeg")(std::span<const std::uint8_t>{jpeg->first},
                                                         std::tuple{frame.sequence,
                                                                    frame.scene.width,
                                                                    frame.scene.height,
                                                                    frame.scene.samples * frame.scene.samples,
                                                                    frame.revision,
                                                                    std::string{jpeg->second}},
                                                         std::tuple{static_cast<std::uint32_t>(engine), paused, glass, quality},
                                                         std::tuple{frame.computeMs, frame.copyMs, encodeMs});
                        return;
                    }
                }
                ui.jsFunction("hostLoop.onFrame")(
                    std::span<const std::uint32_t>{packed ? frame.packed : frame.pixels},
                    std::tuple{frame.sequence, frame.scene.width, frame.scene.height, frame.scene.samples * frame.scene.samples, frame.revision, packed},
                    std::tuple{static_cast<std::uint32_t>(engine), paused, glass, quality},
                    std::tuple{frame.computeMs, frame.copyMs, frame.packMs});
            };
            host.request(ui.id(), send, {framesPerSecond, drawMs, bridgeMs});
        });
    // One 640 x 480 still of the scene, computed on the server context a few rows at a time. Its window of 0 waits for each
    // percentage to leave, which also lets the server serve everything else between two bands.
    app.cppFunction("host.still", [] {
        return webfront::Stream<std::uint32_t>{[](webfront::StreamWriter<std::uint32_t> progress) -> webfront::ResultTask<void> {
                                                   const auto                 scene = sceneAt(0.F, false, 640, 480, 2);
                                                   std::vector<std::uint32_t> pixels(static_cast<std::size_t>(scene.width * scene.height));
                                                   for (int y = 0; y < scene.height; ++y) {
                                                       for (int x = 0; x < scene.width; ++x)
                                                           pixels[static_cast<std::size_t>(y * scene.width + x)] = pixel(scene, x, y);
                                                       if ((y + 1) % 8 == 0)
                                                           co_await progress.write(static_cast<std::uint32_t>(100 * (y + 1) / scene.height));
                                                   }
                                               },
                                               0};
    });
    app.cppFunction("host.stop", [&host] {
        host.stop();
    });
}

}  // namespace boing
