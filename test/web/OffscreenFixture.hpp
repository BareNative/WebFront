// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: What the windowless view tests share: textures kept in memory, the host's loop and the processes of CEF (Linux).
// Thread: ui-loop | Alloc: unrestricted
// LLM: test/web/CEFOffscreenTest.cpp and CEFOffscreenRendering.cpp

#pragma once

#include <webfront/components/graphics/UiTexture.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>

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

/// The parent of a process, 0 when it is gone (Linux).
inline int parentOf(int process) {
    std::ifstream file("/proc/" + std::to_string(process) + "/stat");
    std::string   line;
    std::getline(file, line);           // not istreambuf_iterator: GCC 13 reports a null dereference inside it
    const auto name = line.rfind(')');  // the command's name may hold anything
    return name == std::string::npos || name + 4 >= line.size() ? 0 : std::atoi(line.c_str() + name + 4);
}

inline std::string commandLineOf(int process) {
    std::ifstream file("/proc/" + std::to_string(process) + "/cmdline", std::ios::binary);
    std::string   line;
    std::getline(file, line);  // the arguments are separated by zero bytes, which it keeps
    return line;
}

/// SIGKILLs the processes of `type` this program started (Linux): "renderer" or "gpu-process". Renderers are what CEF's zygotes forked, and may still show
/// the zygote's command line: CEF was given a copy of argv, so a forked process cannot rewrite what /proc shows.
inline int killProcesses(const std::string& type) {
    const auto zygote = [](const std::string& line) {
        return line.find("--type=zygote") != std::string::npos;
    };
    std::vector<int> found;
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const auto name = entry.path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        const int process = std::stoi(name);
        const int parent  = parentOf(process);
        if (parent <= 1)
            continue;
        const auto line = commandLineOf(process);
        if (type == "renderer" ? !((line.find("--type=renderer") != std::string::npos || zygote(line)) && zygote(commandLineOf(parent)))
                               : line.find("--type=" + type) == std::string::npos)
            continue;
        for (int ancestor = parent; ancestor > 1; ancestor = parentOf(ancestor))
            if (ancestor == ::getpid()) {
                found.push_back(process);
                break;
            }
    }
    int killed = 0;
    for (const int process : found)
        killed += ::kill(process, SIGKILL) == 0;
    return killed;
}

}  // namespace offscreentest
