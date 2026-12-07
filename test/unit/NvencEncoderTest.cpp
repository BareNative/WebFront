// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — tests/unit
// Role: Encodes images on the NVIDIA GPU of the machine and checks the H.264 packets the image stream example sends.
// Thread: worker-safe | Alloc: unrestricted
// LLM: hardware test; exits 77 (skipped) only where NVENC is unavailable, never on another failure; --require forbids the skip

#include "../../examples/image-stream/NvencEncoder.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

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

void encodes(int width, int height) {
    const auto encoder = imagestream::makeNvencEncoder(width, height);
    const auto size    = std::to_string(width) + "x" + std::to_string(height) + ' ';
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

}  // namespace

int main(int argc, char** argv) {
    const bool required = argc == 2 && std::string_view(argv[1]) == "--require";
    bool       refused  = false;
    try {
        static_cast<void>(imagestream::makeNvencEncoder(961, 720));
    } catch (const std::invalid_argument&) {
        refused = true;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    check(refused, "an odd size is refused, with or without a GPU");

    try {
        static_cast<void>(imagestream::makeNvencEncoder(960, 720));
    } catch (const imagestream::NvencUnavailable& error) {
        std::cout << error.what() << '\n';
        if (failures != 0 || required)
            return 1;
        std::cout << "skipped: no NVENC on this machine\n";
        return 77;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    try {
        encodes(960, 720);
        encodes(1920, 1080);
        // Two viewers have two independent streams.
        const auto first  = imagestream::makeNvencEncoder(960, 720);
        const auto second = imagestream::makeNvencEncoder(960, 720);
        static_cast<void>(first->encode(image(960, 720, 0)));
        check(second->encode(image(960, 720, 0)).keyframe, "the first packet of a second encoder is a keyframe");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    if (failures == 0)
        std::cout << "NVENC encoded\n";
    return failures == 0 ? 0 : 1;
}
