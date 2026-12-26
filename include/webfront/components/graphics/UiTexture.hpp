// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: The interface texture of a windowless view (ADR-031, section 11): complete images copied during the browser's paint, lent to the engine.
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional component, no graphics SDK nor browser type; never call a factory or a texture under the lock, never wait in publish() or acquire()

// A view without a window paints the interface, and the engine composites it into its own image. The exchange is between the
// view's adapter (the producer, on the interface thread) and the engine (the consumer, on its threads):
// @code
// UiTextureExchange interface{std::make_shared<MyTextures>(device)};
// auto view = interface.beginView(viewId, {1280, 720});           // producer
// interface.publish(view, UiLayer::page, source);                 // during the browser's paint: copies, then returns
// if (auto frame = interface.acquire())                           // engine, each frame: the last complete image, never waits
//     engine.composite(static_cast<MyTexture&>(*frame->page()));  // and keep the frame until the GPU finished reading it
// @endcode
// The browser's resource (`UiSource`) is valid only during publish(). The textures belong to the engine, which creates them
// through its factory; the exchange destroys each one once, after its last use, on the thread that ends it.

#pragma once

#include "Capabilities.hpp"
#include "Host.hpp"
#include "ImageSink.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace webfront::graphics {

/// @brief A size in pixels.
struct UiSize {
    std::uint32_t width{0};
    std::uint32_t height{0};

    [[nodiscard]] constexpr bool empty() const noexcept {
        return width == 0 || height == 0;
    }
    friend constexpr bool operator==(const UiSize&, const UiSize&) = default;
};

/// @brief A rectangle in pixels of the view, origin at its top left corner.
struct UiRect {
    std::int32_t x{0};
    std::int32_t y{0};
    UiSize       size{};

    friend constexpr bool operator==(const UiRect&, const UiRect&) = default;
};

/// @brief The bytes of a pixel of a shared image; alpha is premultiplied, values are sRGB-encoded.
enum class UiPixelFormat : std::uint8_t {
    bgra8,
    rgba8,
};

/// @brief An image the platform shares by a handle: a D3D11 shared `HANDLE`, an `IOSurfaceRef`.
struct UiSharedImage {
    void*         handle{nullptr};
    UiSize        size{};
    UiPixelFormat format{UiPixelFormat::bgra8};
};

/// @brief One complete image of the browser, valid during the call that gives it only: pixels in memory, a DMA-BUF, or a
/// platform handle. Nothing of it may be kept.
using UiSource = std::variant<CpuImage, DmabufImage, UiSharedImage>;

[[nodiscard]] inline UiSize sizeOf(const UiSource& source) noexcept {
    return std::visit(
        [](const auto& image) -> UiSize {
            if constexpr (requires { image.size; })
                return image.size;
            else
                return {image.width, image.height};
        },
        source);
}

/// @brief The pixels of a texture read back, premultiplied and sRGB-encoded like a shared image: `stride` bytes per row.
struct UiPixels {
    UiSize                    size{};
    std::size_t               stride{0};
    UiPixelFormat             format{UiPixelFormat::bgra8};
    std::vector<std::uint8_t> bytes{};
};

/// @brief A texture of the engine. It is destroyed once, on the thread that ends its last use: any thread.
class UiTexture {
public:
    UiTexture()                            = default;
    UiTexture(const UiTexture&)            = delete;
    UiTexture& operator=(const UiTexture&) = delete;
    UiTexture(UiTexture&&)                 = delete;
    UiTexture& operator=(UiTexture&&)      = delete;
    virtual ~UiTexture()                   = default;

    /// Fills the texture with `source` and returns once the source is no longer read and the texture is complete: the
    /// writer of the source is waited for, and so is the copy. A source it cannot read is refused with why.
    [[nodiscard]] virtual std::expected<void, std::string> copy(const UiSource& source) = 0;

    /// Reads the texture back to memory, for the proof of shared images (UiProof.hpp), never during composition. An engine
    /// that cannot says so, and its shared images stay unproven.
    [[nodiscard]] virtual std::expected<UiPixels, std::string> read() {
        return std::unexpected(std::string("this engine cannot read its textures back"));
    }
};

/// @brief How the engine creates its textures. Called on the producer's thread, never under a lock.
class UiTextureFactory {
public:
    UiTextureFactory()                                   = default;
    UiTextureFactory(const UiTextureFactory&)            = delete;
    UiTextureFactory& operator=(const UiTextureFactory&) = delete;
    UiTextureFactory(UiTextureFactory&&)                 = delete;
    UiTextureFactory& operator=(UiTextureFactory&&)      = delete;
    virtual ~UiTextureFactory()                          = default;

    [[nodiscard]] virtual std::expected<std::unique_ptr<UiTexture>, std::string> create(UiSize size) = 0;
    /// Whether the device of its textures is gone. A copy that failed then says nothing against the image: the view is kept and
    /// waits for `replaceFactory()`, instead of being given up as one the engine cannot take. Called without a lock, from any thread.
    [[nodiscard]] virtual bool deviceLost() const noexcept {
        return false;
    }
};

/// @brief The page, and the popup widget (a drop-down list) the browser paints apart and that goes above it.
enum class UiLayer : std::uint8_t {
    page,
    popup,
};

/// @brief Which view, which state of it, and which image of that state.
struct UiImageId {
    ViewId        view{0};
    std::uint64_t generation{0};
    std::uint64_t number{0};

    friend constexpr bool operator==(const UiImageId&, const UiImageId&) = default;
};

/// @brief Names one view of the producer: a callback of an earlier view holds an earlier token and is refused.
using UiViewToken = std::uint64_t;

enum class UiPublishError : std::uint8_t {
    stopped,      ///< The exchange is stopped.
    staleView,    ///< The view was replaced or ended: a late callback.
    wrongSize,    ///< A size that is no longer that of the view, or of its popup: a late callback.
    noPopup,      ///< A popup image while no popup is shown.
    wrongSource,  ///< Pixels in memory where a shared image was chosen, or the other way round (ADR-031, section 11.6).
    busy,         ///< Another image is being copied: publish from one thread.
    factory,      ///< The engine could not create a texture.
    copy,         ///< The engine could not copy the image.
    deviceLost,   ///< The engine's device is gone: the view waits for `replaceFactory()`.
};

[[nodiscard]] constexpr std::string_view toString(UiPublishError error) noexcept {
    switch (error) {
        case UiPublishError::stopped:
            return "the exchange is stopped";
        case UiPublishError::staleView:
            return "the view was replaced or ended";
        case UiPublishError::wrongSize:
            return "the image does not have the view's size";
        case UiPublishError::noPopup:
            return "no popup is shown";
        case UiPublishError::wrongSource:
            return "the image does not come the way the composition chosen takes it";
        case UiPublishError::busy:
            return "another image is being copied";
        case UiPublishError::factory:
            return "the engine cannot create a texture";
        case UiPublishError::copy:
            return "the engine cannot copy the image";
        case UiPublishError::deviceLost:
            return "the engine's device is lost";
    }
    return "unknown publication error";
}

struct UiPublishFailure {
    UiPublishError error{UiPublishError::stopped};
    /// What the factory or the texture said; empty otherwise.
    std::string diagnostic{};
};

enum class UiAcquireError : std::uint8_t {
    stopped,          ///< The exchange is stopped.
    nothingYet,       ///< No complete image of the current state of the view.
    tooManyInFlight,  ///< The engine holds as many frames as it declared: give one back first.
};

/// @brief Whether a frame that was acquired may still be composed (ADR-031, section 11.2).
enum class UiValidity : std::uint8_t {
    current,  ///< Its state is the view's.
    resized,  ///< The view has another size and nothing was painted at it: it may be composed unscaled, from the top left.
    stale,    ///< Its view or its device is gone: give it back without composing it again.
};

/// @brief What the machine proved of shared images (ADR-031, section 11.6). `uiTexture` is provisional until `confirmed`.
enum class UiProofState : std::uint8_t {
    notNeeded,  ///< Pixels in memory: nothing to prove.
    unproven,   ///< Shared images, and no proof was started.
    pending,    ///< The test image is being painted and read back.
    confirmed,  ///< The engine imported the test image and its colours are the page's.
    refused,    ///< The engine could not take it, or its colours are wrong: the cause says why.
};

/// @brief How the exchange is set up.
struct UiExchangeOptions {
    /// `uiTexture` takes shared images, `uiTextureUpload` pixels in memory: the other is refused, never converted.
    Composition composition{Composition::uiTexture};
    /// The frames the engine holds at once, at least 1: it bounds the textures to `framesInFlight + 2` per layer.
    std::size_t framesInFlight{2};
};

/// @brief What happened since the exchange was made.
struct UiStatistics {
    std::uint64_t copies{0};     ///< Images copied and published.
    std::uint64_t abandoned{0};  ///< Images copied that were never composed: replaced, or overtaken during their copy.
    std::uint64_t refused{0};    ///< Publications refused before any copy.
    std::uint64_t failures{0};   ///< Creations or copies that failed.
    std::uint64_t created{0};    ///< Textures created.
    std::uint64_t destroyed{0};  ///< Textures destroyed by the exchange; the rest goes with the last handle to it.
};

namespace detail {

struct UiSlot {
    std::unique_ptr<UiTexture> texture;
    UiSize                     size{};
    std::uint64_t              number{0};
    std::size_t                leases{0};
    bool                       writing{false};
    bool                       composed{false};  // acquired at least once
    bool                       retired{false};   // of a state that is over: destroyed with its last use
};

struct UiLayerState {
    std::vector<std::shared_ptr<UiSlot>> slots;
    std::shared_ptr<UiSlot>              latest;
};

class UiExchangeCore {
public:
    using Textures = std::vector<std::unique_ptr<UiTexture>>;  // destroyed outside the lock

    /// The textures a call retired: declared before its lock, so they are destroyed after it, and counted until then.
    struct Graveyard {
        UiExchangeCore& core;
        Textures        textures{};

        explicit Graveyard(UiExchangeCore& exchange) : core(exchange) { }
        Graveyard(const Graveyard&)            = delete;
        Graveyard& operator=(const Graveyard&) = delete;
        Graveyard(Graveyard&&)                 = delete;
        Graveyard& operator=(Graveyard&&)      = delete;
        ~Graveyard() {
            empty();
        }
        /// Destroys them now; never with the lock held.
        void empty() noexcept {
            const auto count = textures.size();
            if (count == 0)
                return;
            textures.clear();
            std::lock_guard lock(core.mutex);
            core.destroying -= count;
            core.changed.notify_all();
        }
    };

    UiExchangeCore(std::shared_ptr<UiTextureFactory> engine, UiExchangeOptions settings) : options(settings), factory(std::move(engine)) {
        options.framesInFlight = std::max<std::size_t>(options.framesInFlight, 1);
        proof                  = options.composition == Composition::uiTexture ? UiProofState::unproven : UiProofState::notNeeded;
    }

    [[nodiscard]] std::size_t slotsPerLayer() const noexcept {
        return options.framesInFlight + 2;  // borrowed, the last complete one and the one being written
    }

    /// Ends the current state of the view. `lost` when the images of that state may no longer be composed at all.
    void invalidateLocked(bool lost, Textures& gone) {
        ++generation;
        ++popupEpoch;  // a held popup is of the state that ends
        if (lost)
            ++lineage;
        retireLocked(page, gone);
        retireLocked(popup, gone);
    }

    void retireLocked(UiLayerState& layer, Textures& gone) {
        if (layer.latest && !layer.latest->composed)
            ++statistics.abandoned;
        layer.latest.reset();
        for (auto& slot : layer.slots) {
            slot->retired = true;
            collectLocked(*slot, gone);
        }
        layer.slots.clear();
    }

    void collectLocked(UiSlot& slot, Textures& gone) {
        if (slot.retired && !slot.writing && slot.leases == 0 && slot.texture) {
            gone.push_back(std::move(slot.texture));
            ++destroying;
            ++statistics.destroyed;
        }
    }

    [[nodiscard]] std::shared_ptr<UiSlot> freeSlotLocked(UiLayerState& layer) {
        for (const auto& slot : layer.slots)
            if (slot != layer.latest && slot->leases == 0 && !slot->writing)
                return slot;
        if (layer.slots.size() >= slotsPerLayer())
            return nullptr;
        layer.slots.push_back(std::make_shared<UiSlot>());
        return layer.slots.back();
    }

    void giveBack(const std::shared_ptr<UiSlot>& first, const std::shared_ptr<UiSlot>& second) noexcept {
        Graveyard gone{*this};
        {
            std::lock_guard lock(mutex);
            for (const auto& slot : {first, second})
                if (slot) {
                    --slot->leases;
                    collectLocked(*slot, gone.textures);
                }
            --frames;
            changed.notify_all();
        }
    }

    /// Asks the producer for a new image: the browser does not paint an unchanged page by itself.
    void askRepaint() noexcept {
        std::function<void()> ask;
        try {
            const std::lock_guard calling(repaintMutex);  // the view cannot end while its callback runs
            {
                std::lock_guard lock(mutex);
                if (stopped || view == 0)
                    return;
                ask = repaint;
            }
            if (ask)
                ask();
        } catch (...) {
            // The next paint of the browser publishes anyway.
        }
    }

    UiExchangeOptions options;

    /// Asks the adapter to prove shared images again, after a new device: only posts, as repaint does.
    void askReprove() noexcept {
        std::function<void()> ask;
        try {
            const std::lock_guard calling(repaintMutex);
            {
                std::lock_guard lock(mutex);
                if (stopped || view == 0 || options.composition != Composition::uiTexture)
                    return;
                ask = reprove;
            }
            if (ask)
                ask();
        } catch (...) {
            // The application sees the proof still unproven.
        }
    }

    std::recursive_mutex              repaintMutex;  // held while the callback runs or changes; taken before mutex
    mutable std::mutex                mutex;
    std::condition_variable           changed;
    std::shared_ptr<UiTextureFactory> factory;
    std::function<void()>             repaint;
    UiLayerState                      page;
    UiLayerState                      popup;
    std::optional<UiRect>             popupRect;
    UiSize                            size{};
    double                            scale{1};
    ViewId                            view{0};
    UiViewToken                       token{0};
    std::uint64_t                     generation{0};
    std::uint64_t                     lineage{0};
    std::uint64_t                     popupEpoch{0};           // of the popup shown: a copy overtaken by its closing is discarded
    std::uint64_t                     number{0};
    std::uint64_t                     publishedGeneration{0};  // of the last page image published
    std::size_t                       frames{0};
    std::size_t                       destroying{0};           // textures retired and not destroyed yet
    UiStatistics                      statistics{};
    UiProofState                      proof{UiProofState::unproven};
    std::uint64_t                     proofEpoch{0};  // of the device: a proof of an earlier one settles nothing
    std::function<void()>             reprove;
    std::string                       proofCause{};
    bool                              publishing{false};
    bool                              repaintAsked{false};  // after a failure: once until a success, not in a loop
    bool                              stopped{false};
};

}  // namespace detail

/// @brief The last complete images, held by the engine while it composes them: give it back (destroy it) once the GPU
/// finished reading them, from any thread.
class UiFrame {
    std::shared_ptr<detail::UiExchangeCore> core;
    std::shared_ptr<detail::UiSlot>         pageSlot;
    std::shared_ptr<detail::UiSlot>         popupSlot;
    UiImageId                               image{};
    UiSize                                  viewSize{};
    std::uint64_t                           lineage{0};
    std::uint64_t                           popupState{0};  // the popup epoch the frame's popup belongs to

    /// Where the popup the frame holds is shown now, empty once it closed or changed size.
    [[nodiscard]] std::optional<UiRect> shownAt() const noexcept {
        if (!core || !popupSlot)
            return std::nullopt;
        std::lock_guard lock(core->mutex);
        return core->popupEpoch == popupState ? core->popupRect : std::nullopt;
    }

public:
    UiFrame() = default;
    UiFrame(std::shared_ptr<detail::UiExchangeCore> exchange,
            std::shared_ptr<detail::UiSlot>         page,
            std::shared_ptr<detail::UiSlot>         popup,
            UiImageId                               id,
            UiSize                                  size,
            std::uint64_t                           state,
            std::uint64_t                           popupEpoch)
        : core(std::move(exchange)),
          pageSlot(std::move(page)),
          popupSlot(std::move(popup)),
          image(id),
          viewSize(size),
          lineage(state),
          popupState(popupEpoch) { }
    UiFrame(UiFrame&& other) noexcept = default;
    UiFrame& operator=(UiFrame&& other) noexcept {
        if (this != &other) {
            release();
            core       = std::move(other.core);
            pageSlot   = std::move(other.pageSlot);
            popupSlot  = std::move(other.popupSlot);
            image      = other.image;
            viewSize   = other.viewSize;
            lineage    = other.lineage;
            popupState = other.popupState;
        }
        return *this;
    }
    UiFrame(const UiFrame&)            = delete;
    UiFrame& operator=(const UiFrame&) = delete;
    ~UiFrame() {
        release();
    }

    /// The page's texture, null once the frame was given back.
    [[nodiscard]] UiTexture* page() const noexcept {
        return pageSlot ? pageSlot->texture.get() : nullptr;
    }
    /// The popup to compose above the page at popupRect(), or null: also once the view closed or resized it, so ask again at
    /// every composition.
    [[nodiscard]] UiTexture* popup() const noexcept {
        return shownAt() ? popupSlot->texture.get() : nullptr;
    }
    [[nodiscard]] UiRect popupRect() const noexcept {
        return shownAt().value_or(UiRect{});
    }
    /// The identity of the page's image.
    [[nodiscard]] UiImageId id() const noexcept {
        return image;
    }
    /// The size of the view the page's image was painted at.
    [[nodiscard]] UiSize size() const noexcept {
        return viewSize;
    }
    [[nodiscard]] UiValidity validity() const {
        if (!core)
            return UiValidity::stale;
        std::lock_guard lock(core->mutex);
        // Once an image of a later state was published, the old one has nothing left to stand in for.
        if (core->lineage != lineage || core->publishedGeneration > image.generation)
            return UiValidity::stale;
        return core->generation == image.generation ? UiValidity::current : UiValidity::resized;
    }
    /// Gives the frame back; without effect the second time.
    void release() noexcept {
        if (const auto held = std::exchange(core, nullptr)) {
            held->giveBack(pageSlot, popupSlot);
            pageSlot.reset();
            popupSlot.reset();
        }
    }
};

/// @brief The exchange between a windowless view and the engine that composes it. A copyable handle, callable from any
/// thread; the producer's calls come from one thread, the host's interface thread.
class UiTextureExchange {
    std::shared_ptr<detail::UiExchangeCore> core;

public:
    explicit UiTextureExchange(std::shared_ptr<UiTextureFactory> factory, UiExchangeOptions options = {})
        : core(std::make_shared<detail::UiExchangeCore>(std::move(factory), options)) { }

    [[nodiscard]] Composition composition() const noexcept {
        return core->options.composition;
    }
    /// Whether both handles are the same exchange.
    [[nodiscard]] bool sameAs(const UiTextureExchange& other) const noexcept {
        return core == other.core;
    }

    // ---- proof of shared images (UiProof.hpp) ----

    /// Where the machine stands: a view of shared images is provisional until `confirmed`.
    [[nodiscard]] UiProofState proofState() const {
        std::lock_guard lock(core->mutex);
        return core->proof;
    }
    /// Why the proof was refused; empty otherwise.
    [[nodiscard]] std::string proofCause() const {
        std::lock_guard lock(core->mutex);
        return core->proofCause;
    }
    /// The device the proof is about: it changes with each `replaceFactory`.
    [[nodiscard]] std::uint64_t proofEpoch() const {
        std::lock_guard lock(core->mutex);
        return core->proofEpoch;
    }
    /// Whether the engine said that its device is gone; `replaceFactory()` gives another.
    [[nodiscard]] bool deviceLost() const {
        std::shared_ptr<UiTextureFactory> factory;
        {
            std::lock_guard lock(core->mutex);
            factory = core->factory;
        }
        return factory && factory->deviceLost();
    }
    /// What the exchange calls when a new device needs a new proof, from any thread: it must only post. Forgotten when the view ends.
    void onProofNeeded(UiViewToken view, std::function<void()> ask) {
        const std::lock_guard calling(core->repaintMutex);
        std::lock_guard       lock(core->mutex);
        if (view == core->token && core->view != 0)
            core->reprove = std::move(ask);
    }
    /// Records the proof's progress. Without effect on an exchange of pixels in memory; a settled proof is final. With `epoch`,
    /// only for the device that epoch names: a proof begun for a device that was replaced since settles nothing.
    void setProof(UiProofState state, std::string cause = {}, std::optional<std::uint64_t> epoch = std::nullopt) {
        std::lock_guard lock(core->mutex);
        if (epoch && *epoch != core->proofEpoch)
            return;
        if (core->proof == UiProofState::notNeeded || core->proof == UiProofState::confirmed || core->proof == UiProofState::refused)
            return;
        core->proof      = state;
        core->proofCause = state == UiProofState::refused ? std::move(cause) : std::string{};
    }
    /// A texture of the engine's, apart from the view's and not counted in its statistics: the proof's, destroyed by its owner.
    [[nodiscard]] std::expected<std::unique_ptr<UiTexture>, std::string> scratchTexture(UiSize size) {
        std::shared_ptr<UiTextureFactory> factory;
        {
            std::lock_guard lock(core->mutex);
            factory = core->factory;
        }
        if (!factory)
            return std::unexpected(std::string("there is no factory"));
        try {
            auto made = factory->create(size);
            if (!made)
                return std::unexpected(std::move(made.error()));
            if (!*made)
                return std::unexpected(std::string("the factory gave no texture"));
            return std::move(*made);
        } catch (const std::exception& error) {
            return std::unexpected(std::string(error.what()));
        } catch (...) {
            return std::unexpected(std::string("the engine threw"));
        }
    }

    // ---- producer ----

    /// A new view, at `size` pixels and `scale` pixels per logical unit: nothing of an earlier one is composed any more.
    [[nodiscard]] UiViewToken beginView(ViewId view, UiSize size, double scale = 1) {
        const std::lock_guard             calling(core->repaintMutex);
        detail::UiExchangeCore::Graveyard gone{*core};
        std::lock_guard                   lock(core->mutex);
        core->invalidateLocked(true, gone.textures);
        core->popupRect.reset();
        core->repaint      = {};  // of the earlier view's adapter, which may be gone
        core->reprove      = {};
        core->repaintAsked = false;
        core->view         = view;
        core->size         = size;
        core->scale        = scale;
        return ++core->token;
    }
    /// The view is gone: nothing is offered until another begins. Without effect for an earlier token.
    void endView(UiViewToken view) {
        const std::lock_guard             calling(core->repaintMutex);
        detail::UiExchangeCore::Graveyard gone{*core};
        std::lock_guard                   lock(core->mutex);
        if (view != core->token || core->view == 0)
            return;
        core->invalidateLocked(true, gone.textures);
        core->popupRect.reset();
        core->view         = 0;
        core->repaint      = {};
        core->reprove      = {};
        core->repaintAsked = false;
    }
    /// The view's size or scale changed: images painted before are no longer offered, also when only the scale did.
    void resize(UiViewToken view, UiSize size, double scale = 1) {
        detail::UiExchangeCore::Graveyard gone{*core};
        std::lock_guard                   lock(core->mutex);
        if (view != core->token || core->view == 0 || (size == core->size && scale == core->scale))
            return;
        core->size  = size;
        core->scale = scale;
        core->invalidateLocked(false, gone.textures);
    }
    /// Shows the popup at `area`, or hides it (and forgets its image).
    void placePopup(UiViewToken view, std::optional<UiRect> area) {
        detail::UiExchangeCore::Graveyard gone{*core};
        std::lock_guard                   lock(core->mutex);
        if (view != core->token || core->view == 0)
            return;
        // An image of another size is not moved to the new rectangle, and a copy of it in progress is discarded.
        if (core->popupRect && (!area || area->size != core->popupRect->size)) {
            ++core->popupEpoch;
            core->retireLocked(core->popup, gone.textures);
        }
        core->popupRect = area;
    }
    /// What the exchange calls, from any thread, when it needs an image the browser would not paint by itself (after a new
    /// factory, or a failed copy). Forgotten when the view ends: ending it waits for a call in progress on another thread, so
    /// `ask` must only post its request, never wait for the thread that ends the view.
    void onRepaintNeeded(UiViewToken view, std::function<void()> ask) {
        const std::lock_guard calling(core->repaintMutex);
        std::lock_guard       lock(core->mutex);
        if (view == core->token && core->view != 0)
            core->repaint = std::move(ask);
    }

    /// Copies `source` into a texture and publishes it, then returns: the browser may then reuse the source. Never waits
    /// for the engine: an image nobody composed yet is replaced.
    /// A browser lends an image with no mark of the state it was painted for: a late paint is recognized by its view and its
    /// size. One of the same size, painted before a change of scale, is taken and then replaced by the next paint.
    [[nodiscard]] std::expected<UiImageId, UiPublishFailure> publish(UiViewToken view, UiLayer layer, const UiSource& source) {
        detail::UiExchangeCore::Graveyard gone{*core};
        std::shared_ptr<detail::UiSlot>   slot;
        std::shared_ptr<UiTextureFactory> factory;
        std::uint64_t                     generation{};
        std::uint64_t                     popupState{};
        const auto                        size = sizeOf(source);
        {
            std::lock_guard lock(core->mutex);
            const auto      refuse = [&](UiPublishError error) -> std::expected<UiImageId, UiPublishFailure> {
                ++core->statistics.refused;
                return std::unexpected(UiPublishFailure{error, {}});
            };
            if (core->stopped)
                return refuse(UiPublishError::stopped);
            if (view != core->token || core->view == 0)
                return refuse(UiPublishError::staleView);
            const bool inMemory = std::holds_alternative<CpuImage>(source);
            if (inMemory != (core->options.composition == Composition::uiTextureUpload))
                return refuse(UiPublishError::wrongSource);
            if (layer == UiLayer::popup && !core->popupRect)
                return refuse(UiPublishError::noPopup);
            if (size.empty() || size != (layer == UiLayer::page ? core->size : core->popupRect->size))
                return refuse(UiPublishError::wrongSize);
            if (core->publishing)
                return refuse(UiPublishError::busy);
            auto& state = layer == UiLayer::page ? core->page : core->popup;
            slot        = core->freeSlotLocked(state);
            if (!slot)
                return refuse(UiPublishError::busy);  // unreachable while the engine's frames are bounded
            slot->writing    = true;
            core->publishing = true;
            factory          = core->factory;
            generation       = core->generation;
            popupState       = core->popupEpoch;
        }

        std::optional<UiPublishFailure> failure;
        bool                            created = false;
        try {
            if (!slot->texture || slot->size != size) {
                std::unique_ptr<UiTexture> previous = std::move(slot->texture);
                previous.reset();
                auto made = factory ? factory->create(size) : std::unexpected(std::string("there is no factory"));
                if (made && *made) {
                    slot->texture = std::move(*made);
                    slot->size    = size;
                    created       = true;
                } else
                    failure = UiPublishFailure{UiPublishError::factory, made ? "the factory gave no texture" : made.error()};
                if (previous == nullptr && slot->size != size)
                    slot->size = {};
            }
            if (!failure)
                if (auto copied = slot->texture->copy(source); !copied)
                    failure = UiPublishFailure{UiPublishError::copy, std::move(copied.error())};
        } catch (const std::exception& error) {
            failure = UiPublishFailure{UiPublishError::copy, error.what()};
        } catch (...) {
            failure = UiPublishFailure{UiPublishError::copy, "the engine threw"};
        }
        const bool lost = failure && factory && factory->deviceLost();
        if (lost)
            failure = UiPublishFailure{UiPublishError::deviceLost, {}};

        std::expected<UiImageId, UiPublishFailure> result{UiImageId{}};
        bool                                       askAgain = false;
        {
            std::lock_guard lock(core->mutex);
            slot->writing    = false;
            core->publishing = false;
            if (created)
                ++core->statistics.created;
            const bool overtaken = generation != core->generation || (layer == UiLayer::popup && popupState != core->popupEpoch);
            if (failure) {
                ++core->statistics.failures;
                askAgain = !lost && !overtaken && !std::exchange(core->repaintAsked, true);  // a lost device: its replacement asks
                result   = std::unexpected(std::move(*failure));
            } else if (overtaken) {
                ++core->statistics.abandoned;
                result = std::unexpected(UiPublishFailure{core->view == 0 || view != core->token ? UiPublishError::staleView : UiPublishError::wrongSize, {}});
            } else {
                auto& state = layer == UiLayer::page ? core->page : core->popup;
                if (state.latest && !state.latest->composed)
                    ++core->statistics.abandoned;
                slot->number   = ++core->number;
                slot->composed = false;
                state.latest   = slot;
                if (layer == UiLayer::page)
                    core->publishedGeneration = core->generation;
                core->repaintAsked = false;
                ++core->statistics.copies;
                result = UiImageId{core->view, core->generation, slot->number};
            }
            core->collectLocked(*slot, gone.textures);
            core->changed.notify_all();
        }
        if (askAgain)
            core->askRepaint();
        return result;
    }

    // ---- consumer ----

    /// The last complete images, none while the proof of shared images is open or refused. Never waits for the browser: the same images are given again while
    /// nothing new was painted.
    [[nodiscard]] std::expected<UiFrame, UiAcquireError> acquire() {
        std::lock_guard lock(core->mutex);
        if (core->stopped)
            return std::unexpected(UiAcquireError::stopped);
        if (!core->page.latest)
            return std::unexpected(UiAcquireError::nothingYet);
        // Shared images are provisional while their proof is open, and gone once it is refused: nothing is composed from them.
        if (core->proof == UiProofState::pending || core->proof == UiProofState::refused)
            return std::unexpected(UiAcquireError::nothingYet);
        if (core->frames >= core->options.framesInFlight)
            return std::unexpected(UiAcquireError::tooManyInFlight);
        const auto page  = core->page.latest;
        const auto popup = core->popupRect ? core->popup.latest : nullptr;
        for (const auto& slot : {page, popup})
            if (slot) {
                ++slot->leases;
                slot->composed = true;
            }
        ++core->frames;
        return UiFrame{
            core,
            page,
            popup,
            {core->view, core->generation, page->number},
            core->size,
            core->lineage,
            core->popupEpoch
        };
    }

    /// The engine's device was lost or changed: its textures are no longer offered, `factory` makes the next ones.
    void replaceFactory(std::shared_ptr<UiTextureFactory> factory) {
        detail::UiExchangeCore::Graveyard gone{*core};
        std::shared_ptr<UiTextureFactory> previous;
        {
            std::lock_guard lock(core->mutex);
            if (core->stopped)
                return;
            previous           = std::exchange(core->factory, std::move(factory));
            core->repaintAsked = false;
            // Another device proves nothing of the earlier one's: the next image is the test of the new one.
            if (core->options.composition == Composition::uiTexture) {
                ++core->proofEpoch;
                // A proof was in use: the new device must pass it, and none of its frames is offered before. Otherwise nobody
                // asked for a proof, and none is required.
                if (core->proof != UiProofState::unproven)
                    core->proof = UiProofState::pending;
                core->proofCause = {};
            }
            core->invalidateLocked(true, gone.textures);
        }
        gone.empty();
        core->askRepaint();
        core->askReprove();
    }

    /// Final: publications and acquisitions are refused. The frames held stay valid memory until given back.
    void stop() {
        const std::lock_guard             calling(core->repaintMutex);
        detail::UiExchangeCore::Graveyard gone{*core};
        std::lock_guard                   lock(core->mutex);
        if (core->stopped)
            return;
        core->stopped = true;
        core->invalidateLocked(true, gone.textures);
        core->view    = 0;
        core->repaint = {};
    }

    /// Waits, at most `timeout`, for the copy in progress and every frame held. False when something is still in use. Never
    /// call it from the producer's thread during a paint, nor while holding a frame.
    [[nodiscard]] bool awaitIdle(std::chrono::milliseconds timeout) {
        std::unique_lock lock(core->mutex);
        return core->changed.wait_for(lock, timeout, [&] {
            return core->frames == 0 && !core->publishing && core->destroying == 0;
        });
    }

    [[nodiscard]] UiStatistics statistics() const {
        std::lock_guard lock(core->mutex);
        return core->statistics;
    }
};

}  // namespace webfront::graphics
