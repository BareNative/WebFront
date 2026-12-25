// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: A simulated windowless view and engine textures, to drive the interface texture of ADR-031 without any browser nor GPU.
// Thread: thread-safe | Alloc: unrestricted
// LLM: test support for the engines and adapters that use UiTexture.hpp; never included by product code

#pragma once

#include "UiTexture.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

namespace webfront::graphics::testing {

/// @brief What the textures of a test saw. `overlaps` counts a texture destroyed twice or used after that: never expected.
struct UiTextureLog {
    std::atomic<int> created{0};
    std::atomic<int> destroyed{0};
    std::atomic<int> copies{0};
    std::atomic<int> overlaps{0};

    [[nodiscard]] int alive() const noexcept {
        return created - destroyed;
    }
};

/// @brief What a test changes in the textures, from the thread that publishes or another.
struct UiTextureControl {
    std::atomic<bool>     failCreations{false};
    std::atomic<bool>     failCopies{false};
    std::atomic<bool>     lost{false};   ///< The device is gone: with `failCopies`, what a copy on a lost device does.
    std::function<void()> duringCopy{};  // set while nothing is publishing
    /// What read() gives back: unset, the engine cannot read its textures; set while nothing is publishing.
    std::optional<UiPixels> readback{};
    std::atomic<bool>       failReads{false};
};

/// The image a test paints is a number, its mark, carried the way its kind says.
[[nodiscard]] inline std::uint32_t markOf(const UiSource& source) noexcept {
    std::uint32_t mark = 0;
    if (const auto* pixels = std::get_if<CpuImage>(&source))
        std::memcpy(&mark, pixels->pixels, sizeof mark);
    else if (const auto* buffer = std::get_if<DmabufImage>(&source))
        mark = static_cast<std::uint32_t>(buffer->modifier);
    else
        mark = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(std::get<UiSharedImage>(source).handle));
    return mark;
}

class TestUiTexture final : public UiTexture {
public:
    TestUiTexture(std::shared_ptr<UiTextureLog> record, std::shared_ptr<UiTextureControl> orders, UiSize pixels)
        : size(pixels), log(std::move(record)), control(std::move(orders)) {
        ++log->created;
    }
    TestUiTexture(const TestUiTexture&)            = delete;
    TestUiTexture& operator=(const TestUiTexture&) = delete;
    TestUiTexture(TestUiTexture&&)                 = delete;
    TestUiTexture& operator=(TestUiTexture&&)      = delete;
    ~TestUiTexture() override {
        if (!alive.exchange(false))
            ++log->overlaps;
        ++log->destroyed;
    }

    [[nodiscard]] std::expected<void, std::string> copy(const UiSource& source) override {
        if (!alive)
            ++log->overlaps;
        if (control->duringCopy)
            control->duringCopy();
        if (control->failCopies)
            return std::unexpected("the test refuses to copy");
        mark = markOf(source);
        ++log->copies;
        return {};
    }

    [[nodiscard]] std::expected<UiPixels, std::string> read() override {
        if (control->failReads || !control->readback)
            return std::unexpected("the test cannot read back");
        return *control->readback;
    }

    const UiSize  size;
    std::uint32_t mark{0};  ///< of the image the texture holds

private:
    std::shared_ptr<UiTextureLog>     log;
    std::shared_ptr<UiTextureControl> control;
    std::atomic<bool>                 alive{true};
};

class TestUiFactory final : public UiTextureFactory {
public:
    explicit TestUiFactory(std::shared_ptr<UiTextureLog>     record = std::make_shared<UiTextureLog>(),
                           std::shared_ptr<UiTextureControl> orders = std::make_shared<UiTextureControl>())
        : log(std::move(record)), control(std::move(orders)) { }

    [[nodiscard]] std::expected<std::unique_ptr<UiTexture>, std::string> create(UiSize size) override {
        if (control->failCreations)
            return std::unexpected("the test refuses to create");
        return std::make_unique<TestUiTexture>(log, control, size);
    }
    [[nodiscard]] bool deviceLost() const noexcept override {
        return control->lost;
    }

    const std::shared_ptr<UiTextureLog>     log;
    const std::shared_ptr<UiTextureControl> control;
};

/// @brief A windowless view that paints marks, in the way the exchange's composition takes them.
class TestInterfaceProducer {
public:
    TestInterfaceProducer(UiTextureExchange interface, ViewId view, UiSize size)
        : exchange(std::move(interface)), pixels(size), token(exchange.beginView(view, size)) { }

    /// Paints the page, at the view's size unless told otherwise.
    std::expected<UiImageId, UiPublishFailure> paint(std::uint32_t mark, std::optional<UiSize> size = {}) {
        return publish(UiLayer::page, mark, size.value_or(pixels));
    }
    std::expected<UiImageId, UiPublishFailure> paintPopup(std::uint32_t mark, UiSize size) {
        return publish(UiLayer::popup, mark, size);
    }
    void resize(UiSize size, double scale = 1) {
        pixels = size;
        exchange.resize(token, size, scale);
    }
    void showPopup(UiRect area) {
        exchange.placePopup(token, area);
    }
    void hidePopup() {
        exchange.placePopup(token, std::nullopt);
    }
    /// The browser replaced the view: its later callbacks hold the old token.
    void replace(ViewId view) {
        token = exchange.beginView(view, pixels);
    }
    void end() {
        exchange.endView(token);
    }
    [[nodiscard]] UiViewToken view() const noexcept {
        return token;
    }

private:
    std::expected<UiImageId, UiPublishFailure> publish(UiLayer layer, std::uint32_t mark, UiSize size) {
        if (exchange.composition() == Composition::uiTextureUpload) {
            const std::uint32_t pixel = mark;  // the image is read during the call only
            return exchange.publish(token,
                                    layer,
                                    CpuImage{size.width, size.height, size.width * std::size_t{4}, reinterpret_cast<const std::uint8_t*>(&pixel)});
        }
        return exchange.publish(token, layer, UiSharedImage{reinterpret_cast<void*>(std::uintptr_t{mark}), size, UiPixelFormat::bgra8});
    }

    UiTextureExchange exchange;
    UiSize            pixels;
    UiViewToken       token;
};

/// The mark of what a frame shows: the page's, or the popup's.
[[nodiscard]] inline std::uint32_t shown(const UiFrame& frame) {
    const auto* texture = static_cast<const TestUiTexture*>(frame.page());  // read once: a popup may close meanwhile
    return texture ? texture->mark : 0;
}
[[nodiscard]] inline std::uint32_t shownPopup(const UiFrame& frame) {
    const auto* texture = static_cast<const TestUiTexture*>(frame.popup());  // read once: a popup may close meanwhile
    return texture ? texture->mark : 0;
}

}  // namespace webfront::graphics::testing
