// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: What the windowless view tests share: textures kept in memory and the host's loop (Linux).
// Thread: ui-loop | Alloc: unrestricted
// LLM: test/web/CEFOffscreenTest.cpp and CEFOffscreenRendering.cpp

#pragma once

#include "../../examples/native-rendering/ChildProcesses.hpp"
#include <webfront/components/graphics/UiTexture.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace offscreentest {
namespace graphics = webfront::graphics;
using namespace std::chrono_literals;

inline void require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

/// The engine of the test: its textures are vectors of pixels.
struct Pixels final : graphics::UiTexture {
    graphics::UiSize          size{};
    std::vector<std::uint8_t> bytes;

    explicit Pixels(graphics::UiSize wanted) : size(wanted), bytes(std::size_t{wanted.width} * wanted.height * 4) { }
    std::expected<void, std::string> copy(const graphics::UiSource& source) override {
        const auto* image = std::get_if<graphics::CpuImage>(&source);
        if (!image || image->width != size.width || image->height != size.height)
            return std::unexpected("not an image of this texture's size");
        for (std::uint32_t row = 0; row < size.height; ++row)
            std::memcpy(bytes.data() + std::size_t{row} * size.width * 4, image->pixels + std::size_t{row} * image->stride, std::size_t{size.width} * 4);
        return {};
    }
};
struct PixelFactory final : graphics::UiTextureFactory {
    std::expected<std::unique_ptr<graphics::UiTexture>, std::string> create(graphics::UiSize size) override {
        return std::make_unique<Pixels>(size);
    }
};

struct Loop {
    std::mutex                                     mutex;
    std::condition_variable                        woken;
    bool                                           due{true};
    std::optional<webfront::cef::OffscreenRuntime> runtime;

    void wake() {
        {
            std::lock_guard lock(mutex);
            due = true;
        }
        woken.notify_all();
    }
    template <typename Predicate>
    bool until(Predicate done, std::chrono::milliseconds timeout = 10s) {
        const auto limit = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < limit) {
            const auto sleep = runtime->pump();
            if (done())
                return true;
            std::unique_lock lock(mutex);
            woken.wait_for(lock, sleep, [&] {
                return due;
            });
            due = false;
        }
        return done();
    }
};

using nativerender::killProcesses;

}  // namespace offscreentest
