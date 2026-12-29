// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — tests/web
// Role: Runs the Boing Ball page in a real engine with a video encoder and checks what it draws and how it was sent.
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test of webfront/components/video; the CTest timeout ends a page that draws nothing

#include "../../examples/host-loop/HostLoopUI.hpp"
#include "../driver/TestFrontend.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

namespace {

namespace video = webfront::video;

/// The access units of an Annex B stream: each ends with its slice (NAL type 1 or 5).
std::vector<video::Packet> packetsOf(const std::vector<std::uint8_t>& stream) {
    std::vector<std::size_t> starts;
    for (std::size_t at = 0; at + 3 < stream.size(); ++at)
        if (stream[at] == 0 && stream[at + 1] == 0 && stream[at + 2] == 1) {
            starts.push_back(at > 0 && stream[at - 1] == 0 ? at - 1 : at);
            at += 2;
        }
    std::vector<video::Packet> packets;
    std::size_t                begin = 0;
    for (std::size_t unit = 0; unit < starts.size(); ++unit) {
        const auto header = starts[unit] + (stream[starts[unit] + 2] == 1 ? 3 : 4);
        const int  type   = stream[header] & 0x1f;
        if (type != 1 && type != 5)
            continue;
        const auto end = unit + 1 < starts.size() ? starts[unit + 1] : stream.size();
        packets.push_back({
            {stream.begin() + static_cast<std::ptrdiff_t>(begin), stream.begin() + static_cast<std::ptrdiff_t>(end)},
            type == 5
        });
        begin = end;
    }
    return packets;
}

/// Gives the recorded stream again and again, whatever the image; `corrupt` damages everything after the parameter sets.
class Replay final : public video::Encoder {
public:
    Replay(std::vector<video::Packet> recorded, bool corrupt) : packets(std::move(recorded)), damaged(corrupt) { }

    std::string_view name() const noexcept override {
        return "replay";
    }

    video::Packet encode(std::span<const std::uint8_t>) override {
        auto packet = packets[next++ % packets.size()];
        if (damaged) {
            const auto kept = std::min<std::size_t>(packet.bytes.size(), 32);
            std::fill(packet.bytes.begin() + static_cast<std::ptrdiff_t>(kept), packet.bytes.end(), std::uint8_t{0xff});
            packet.bytes.resize(kept + 4);
        }
        return packet;
    }

private:
    std::vector<video::Packet> packets;
    std::size_t                next = 0;
    bool                       damaged;
};

/// A JPEG encoder that gives a recorded file, whole or cut after its first bytes, and counts the images asked of it.
class Recorded final : public video::JpegEncoder {
public:
    Recorded(std::vector<std::uint8_t> recording, bool cut, std::atomic<int>& asked) : file(std::move(recording)), images(asked) {
        if (cut)
            file.resize(std::min<std::size_t>(file.size(), 16));
    }

    std::string_view name() const noexcept override {
        return "recorded";
    }

    std::vector<std::uint8_t> encode(std::span<const std::uint8_t>, int, int) override {
        ++images;
        return file;
    }

private:
    std::vector<std::uint8_t> file;
    std::atomic<int>&         images;
};

/// The encoder of the machine, saying what it gave: a failure on a machine without a debugger is read from this.
class Reported final : public video::Encoder {
public:
    explicit Reported(std::unique_ptr<video::Encoder> wrapped) : encoder(std::move(wrapped)) { }

    std::string_view name() const noexcept override {
        return encoder->name();
    }

    video::Packet encode(std::span<const std::uint8_t> rgba) override {
        try {
            auto packet = encoder->encode(rgba);
            if (packet.keyframe) {
                std::cout << "keyframe of " << packet.bytes.size() << " bytes:" << std::hex;
                for (std::size_t at = 0; at < std::min<std::size_t>(packet.bytes.size(), 64); ++at)
                    std::cout << ' ' << static_cast<int>(packet.bytes[at]);
                std::cout << std::dec << std::endl;
            }
            return packet;
        } catch (const std::exception& error) {
            std::cout << "encoding failed: " << error.what() << std::endl;
            throw;
        }
    }

private:
    std::unique_ptr<video::Encoder> encoder;
};

// Waits for five images, then says how they came and what colour the canvas holds at (4, 4) and at the top middle.
constexpr std::string_view probe = R"js(
(async () => {
    const wait = () => new Promise(resolve => setTimeout(resolve, 20));
    let root;
    while (!(root = document.querySelector("#host-loop"))) await wait();
    const stats = root.querySelector(".stats"), canvas = root.querySelector("canvas");
    const quality = root.querySelector("[name=quality]");
    const warnings = [];
    console.warn = (...said) => warnings.push(said.map(String).join(" "));
    for (;;) {
        const image = /image (\d+): 320 x 240/.exec(stats.textContent);
        if (image && Number(image[1]) >= 8) break;
        await wait();
    }
    const colour = (x, y) => { const [r, g, b] = canvas.getContext("2d").getImageData(x, y, 1, 1).data; return (r << 16) | (g << 8) | b; };
    // Shared memory: the canvas must follow the ball, not keep showing what it first read there.
    if (stats.textContent.includes("shared memory")) {
        const shot = () => canvas.getContext("2d").getImageData(0, 0, canvas.width, canvas.height).data.join();
        const number = () => Number(/image (\d+)/.exec(stats.textContent)[1]);
        const first = shot(), from = number();
        while (number() < from + 10) await wait();
        if (shot() !== first) warnings.push("the canvas moved");
    }
    await webFront.cppFunction("probe.done")([stats.textContent, ...warnings].join(String.fromCharCode(10)), colour(4, 4), colour(160, 4), quality.value);
})().catch(error => webFront.cppFunction("probe.done")(`probe failed: ${error.message}`, 0, 0, ""));
)js";

}  // namespace

// Modes: `replay <file> h264|any` sends the recorded stream and expects it drawn (any: or the fallback), `broken <file>`
// damages it and expects pixels, `hardware h264|any [backend]` uses the encoder of the machine, or of that backend
// (77 without one). `jpeg <file>` sends the recorded JPEG of a glass image and expects it drawn, `broken-jpeg <file>`
// cuts it and expects pixels. `shared` (WebKitGTK) expects the images read from the memory shared with the window.
int main(int argc, char** argv) {
    try {
        WEBFRONT_TEST_FRONTEND::initialize();  // CEF: a child process runs and ends here
        const std::string_view                          mode = argc > 1 ? argv[1] : "";
        video::EncoderFactory                           encoders;
        video::JpegFactory                              jpegs;
        std::atomic<int>                                encodersMade{0};
        std::atomic<int>                                jpegsAsked{0};
        std::shared_ptr<webfront::images::SharedImages> shared;
        if (mode == "hardware" && (argc == 3 || argc == 4)) {
            auto make = &video::makeHardwareEncoder;
            if (argc == 4) {
                make = nullptr;
                for (const auto& backend : video::backends())
                    if (backend.name == argv[3])
                        make = backend.make;
#ifdef WEBFRONT_VIDEO_VIDEOTOOLBOX
                if (std::string_view{argv[3]} == "VideoToolbox software")
                    make = &video::makeVideoToolboxSoftwareEncoder;
#endif
                if (!make) {
                    std::cout << "this build has no " << argv[3] << " encoder" << std::endl;
                    return 77;
                }
            }
            try {
                static_cast<void>(make(320, 240));
            } catch (const video::Unavailable& error) {
                std::cout << error.what() << '\n';
                return 77;
            }
            encoders = [&encodersMade, make](int width, int height) -> std::unique_ptr<video::Encoder> {
                ++encodersMade;
                return std::make_unique<Reported>(make(width, height));
            };
        } else if ((mode == "replay" && argc == 4) || (mode == "broken" && argc == 3)) {
            std::ifstream                   file(argv[2], std::ios::binary);
            const std::vector<std::uint8_t> stream{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            const auto                      packets = packetsOf(stream);
            if (packets.size() < 2 || !packets.front().keyframe) {
                std::cerr << "no recorded stream in " << argv[2] << '\n';
                return 1;
            }
            encoders = [&, packets](int, int) -> std::unique_ptr<video::Encoder> {
                ++encodersMade;
                return std::make_unique<Replay>(packets, mode == "broken");
            };
        } else if ((mode == "jpeg" || mode == "broken-jpeg") && argc == 3) {
            std::ifstream                   file(argv[2], std::ios::binary);
            const std::vector<std::uint8_t> recording{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            if (recording.size() < 16) {
                std::cerr << "no recorded JPEG in " << argv[2] << '\n';
                return 1;
            }
            jpegs = [&encodersMade, &jpegsAsked, recording, cut = mode == "broken-jpeg"]() -> std::unique_ptr<video::JpegEncoder> {
                ++encodersMade;
                return std::make_unique<Recorded>(recording, cut, jpegsAsked);
            };
        } else if (mode == "shared" && argc == 2) {
            if (!(shared = boing::makeSharedImages())) {
                std::cout << "this system cannot share the memory" << std::endl;
                return 77;
            }
        } else {
            std::cerr << "usage: host_loop_video replay <file> h264|any | broken <file> | hardware | jpeg <file> | broken-jpeg <file> | shared\n";
            return 2;
        }
        const bool             glass    = mode == "jpeg" || mode == "broken-jpeg";  // runs do not shrink its images
        const std::string_view expected = mode == "replay" ? argv[3] : mode == "broken" ? "pixels" : glass || shared ? "" : argv[2];

        std::string   shown;
        std::uint32_t corner = 0, sky = 0;
        {
            boing::Host host{
                {boing::Engine::cpu, false, glass, 0},
                2
            };
            webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS>,
                                          webfront::testdriver::TestFrontend<WEBFRONT_TEST_FRONTEND>>
                app{webfront::WebFrontConfig{.window = {.sharedImages = shared}}};
            boing::install(app, host, encoders, jpegs, shared);
            app.cppFunction("probe.done", [&](std::string stats, std::uint32_t at4, std::uint32_t atTop, std::string) {
                shown  = std::move(stats);
                corner = at4;
                sky    = atTop;
                app.requestClose();
            });
            app.onUIStarted([](typename decltype(app)::UI ui) {
                ui.addScript(boing::page);
                ui.addScript(probe);
            });
            std::jthread loop([&host](std::stop_token stopping) { host.run(stopping); });
            app.show();
            loop.request_stop();
            loop.join();
        }
        const bool video = shown.find("sent as H.264") != std::string::npos;
        std::cout << shown << '\n'
                  << "corner " << std::hex << corner << ", top " << sky << std::dec << ", encoders " << encodersMade << ", JPEG images " << jpegsAsked << '\n';
        const auto red  = [](std::uint32_t colour) { return (colour >> 16) > 200 && ((colour >> 8) & 0xff) < 60 && (colour & 0xff) < 60; };
        const auto blue = [](std::uint32_t colour) {
            return (colour & 0xff) > (colour >> 16) + 10;  // the pale sky of the scene, within what H.264 changes
        };
        bool       passed = shown.find("probe failed") == std::string::npos && !shown.empty() && encodersMade <= 1;
        const bool jpeg   = shown.find("sent as JPEG") != std::string::npos;
        // The recordings show a red corner over blue, the Boing scene a blue sky in both places. Behind the glass ball the
        // sky is darker: only the way it came is checked then.
        if (mode == "jpeg")
            passed = passed && jpeg && red(corner) && blue(sky);
        else if (mode == "broken-jpeg")
            passed = passed && jpegsAsked == 1 && !jpeg && shown.find("sent as pixels") != std::string::npos
                     && shown.find("JPEG decoding failed") != std::string::npos;
        else if (mode == "shared")
            passed = passed && shown.find("sent through shared memory") != std::string::npos && shown.find("the canvas moved") != std::string::npos
                     && blue(corner) && blue(sky);
        else if (video && mode == "replay")
            passed = passed && red(corner) && blue(sky);
        else
            passed = passed && blue(corner) && blue(sky);
        if (expected == "h264")
            passed = passed && video;
        if (expected == "pixels")
            passed = passed && !video;
        // A page that tried to decode and gave up says at which image, after how long, and what the decoder held.
        if (mode == "broken" && shown.find("H.264 decoding failed") != std::string::npos)
            for (const std::string_view said : {"(image ", " of 36 bytes, after ", " ms; decoder ", " in its queue, ", " given before)"})
                passed = passed && shown.find(said) != std::string::npos;
        return passed ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
