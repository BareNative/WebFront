// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: A real GTK 4 window with a WebKitGTK 6 view lends a surface of images to the graphics contract (ADR-031, #930).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes conformance, cpu-copy, import-refused, import-dmabuf, absent; exit 77 when the machine lacks what a mode proves

#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/frontend/WebKitGTKSurface.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {

namespace gfx = webfront::graphics;
namespace gtk = webfront::frontend::gtksurface;

struct Skip {
    std::string why;
};
struct Failure {
    std::string why;
};

void require(bool condition, const std::string& what) {
    if (!condition)
        throw Failure{what};
}

/// The window of the contract, as the conformance fixture turns it.
class GtkDriver final : public gfx::AdapterDriver {
public:
    explicit GtkDriver(gfx::AdapterKind wanted, bool over = false) : kind(wanted), overlay(over) {
        gtk::Options options;
        if (overlay)
            options.layout = gtk::Layout::overlay;
        if (kind == gfx::AdapterKind::noGraphics)
            options.refuseImages = "the test asks for a window that cannot present";
        window = gtk::Window::create(std::move(options));
        window->holdSurface(true);  // the fixture decides when the surface is made
        window->show();
        if (overlay && kind == gfx::AdapterKind::full) {
            // The overlay is offered only with its proof, made on this display before a session asks.
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (window->pictureSize().first < 64 && std::chrono::steady_clock::now() < limit)
                window->pump();
            if (const auto proof = window->qualifyOverlay(); !proof)
                throw Skip{"the overlay is not qualified on this display: " + proof.error()};
        }
    }
    [[nodiscard]] gfx::Request request() const override {
        if (overlay)
            return {
                .preferred = {gfx::Composition::overlay, gfx::Presentation::cpuImageCopy, gfx::InputRouting::page},
                .fallbacks = {}
            };
        return {
            .preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit},
            .fallbacks = {}
        };
    }
    std::shared_ptr<gfx::SurfaceContainer> container() override {
        return window;
    }
    webfront::frontend::UIExecutor loop() override {
        return window->interfaceLoop().executor();
    }
    void pump() override {
        window->pump();
    }
    void deferSurface() override {
        window->deferSurface();
    }
    void completeSurface() override {
        window->completeSurface();
    }
    void refuseSurface(std::string why) override {
        window->failPendingSurface(std::move(why));
    }
    void loseTarget() override {
        window->dropTarget("the target was destroyed");
        window->holdSurface(true);
    }
    void resize(int width, int height) override {
        window->resize(width, height);
        // GTK lays out and publishes at its next frames: wait for what the session is told, as a toolkit that answers later.
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < limit) {
            window->pump();
            const auto& now = window->publishedGeometry();
            if (now && static_cast<int>(now->bounds.width) == width && static_cast<int>(now->bounds.height) == height)
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    void closeWindow() override {
        window->close();
    }
    void endLoop() override {
        window->interfaceLoop().close();
    }
    gfx::AdapterResources resources() override {
        gfx::AdapterResources result;
        const auto&           counts = *window->counters();
        result.views                 = counts.views.load();
        result.surfaces              = counts.surfaces.load();
        result.released              = counts.released.load();
        result.releasedTwice         = counts.releasedTwice.load();
        result.releasedAbroad        = counts.releasedAbroad.load();
        return result;
    }

private:
    gfx::AdapterKind             kind;
    bool                         overlay;
    std::shared_ptr<gtk::Window> window;
};

int conformance(bool overlay) {
    const auto failures = gfx::adapterConformance([overlay](gfx::AdapterKind kind) {
        return std::make_unique<GtkDriver>(kind, overlay);
    });
    for (const auto& failure : failures)
        std::cerr << failure << '\n';
    return failures.empty() ? 0 : 1;
}

bool pumpUntil(gtk::Window& window, const std::function<bool()>& done) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done()) {
        if (std::chrono::steady_clock::now() > limit)
            return false;
        if (!window.pump())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

/// The window announces a surface of the image kind, its size follows the picture, and a copy of pixels is shown.
int cpuCopy() {
    auto window = gtk::Window::create();
    window->show();
    auto sink = [&]() -> gfx::ImageSink* {
        return &window->sink();
    };
    const auto env = window->environment();
    std::cout << "GTK " << env.gtkMajor << '.' << env.gtkMinor << '.' << env.gtkMicro << " on " << gtk::toString(env.backend) << '\n';
    require(pumpUntil(*window,
                      [&] {
                          return window->pictureSize().first > 0;
                      }),
            "the picture never got a size");
    const auto [width, height] = window->pictureSize();
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0x80);
    // Nothing is announced to a session here: the sink of the first generation (0) refuses nothing, but no surface has been
    // announced, so the host shows what a generation-0 sink presents only after newEpoch() — which the window does at announce.
    auto       fresh  = std::make_shared<gtk::GenerationSink>(window->images(), window->images()->newEpoch());
    const auto result = fresh->presentCpu(
        {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::size_t>(width) * 4, pixels.data()});
    require(result.has_value(), "the copy was refused");
    require(pumpUntil(*window,
                      [&] {
                          return window->images()->shownFrames() == 1;
                      }),
            "the frame never reached the picture");
    // The latest wins: ten frames in a row show at most ten and leave the last one.
    for (int index = 0; index < 10; ++index)
        require(fresh->presentCpu({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::size_t>(width) * 4, pixels.data()})
                    .has_value(),
                "a copy was refused");
    require(pumpUntil(*window,
                      [&] {
                          return window->images()->shownFrames() + window->images()->replacedFrames() >= 11;
                      }),
            "the frames were not all accounted for");
    // A short stride is refused, not read.
    require(!fresh->presentCpu({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 4, pixels.data()}).has_value(),
            "a short stride was accepted");
    // A later generation makes this sink stale.
    static_cast<void>(window->images()->newEpoch());
    require(!fresh->presentCpu({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::size_t>(width) * 4, pixels.data()})
                 .has_value(),
            "a stale sink was accepted");
    static_cast<void>(sink);
    return 0;
}

/// Nothing validated: imageImport is not offered, with the reason, and a DMA-BUF is refused.
int importRefused() {
    auto window = gtk::Window::create();
    window->show();
    for (const auto& configuration : window->offer().configurations)
        require(configuration.presentation != gfx::Presentation::imageImport, "imageImport offered before any validation");
    require(window->offer().provides({gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit}),
            "cpuImageCopy is not offered");
    const auto refusal = window->validateImport([](const auto&) -> std::expected<gtk::Window::Probe, std::string> {
        return std::unexpected("no engine");
    });
    require(!refusal.has_value(), "a missing engine validated the import");
    require(!window->environment().importDiagnostic.empty(), "no diagnostic");
    std::cout << "imageImport not offered: " << window->environment().importDiagnostic << '\n';
    const auto sink = std::make_shared<gtk::GenerationSink>(window->images(), window->images()->newEpoch());
    require(!sink->presentDmabuf({}, [] { }).has_value(), "an empty DMA-BUF was accepted");
    return 0;
}

/// A buffer whose descriptor an engine would hand to the host.
class Buffer {
public:
    Buffer()                                                                 = default;
    Buffer(const Buffer&)                                                    = delete;
    Buffer& operator=(const Buffer&)                                         = delete;
    virtual ~Buffer()                                                        = default;
    [[nodiscard]] virtual gfx::DmabufImage image(std::uint32_t fourcc) const = 0;
    [[nodiscard]] virtual const char*      origin() const noexcept           = 0;
};

/// A buffer the GPU driver allocated (libgbm on the render node), written through its mapping: what an engine's image is, minus
/// the rendering. Its modifier is the driver's.
class GbmBuffer final : public Buffer {
    using Create  = void* (*)(int);
    using Destroy = void (*)(void*);
    using BoNew   = void* (*)(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
    using BoMap   = void* (*)(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t*, void**);
    using BoUnmap = void (*)(void*, void*);
    using BoFd    = int (*)(void*);
    using BoU32   = std::uint32_t (*)(void*);
    using BoU64   = std::uint64_t (*)(void*);

public:
    GbmBuffer(std::uint32_t w, std::uint32_t h, std::uint32_t argb) : width(w), height(h) {
        module = dlopen("libgbm.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!module)
            throw Skip{"libgbm is not installed"};
        const auto create = reinterpret_cast<Create>(dlsym(module, "gbm_create_device"));
        destroyDevice     = reinterpret_cast<Destroy>(dlsym(module, "gbm_device_destroy"));
        destroyBo         = reinterpret_cast<Destroy>(dlsym(module, "gbm_bo_destroy"));
        const auto boNew  = reinterpret_cast<BoNew>(dlsym(module, "gbm_bo_create"));
        const auto map    = reinterpret_cast<BoMap>(dlsym(module, "gbm_bo_map"));
        const auto unmap  = reinterpret_cast<BoUnmap>(dlsym(module, "gbm_bo_unmap"));
        const auto getFd  = reinterpret_cast<BoFd>(dlsym(module, "gbm_bo_get_fd"));
        const auto getStr = reinterpret_cast<BoU32>(dlsym(module, "gbm_bo_get_stride"));
        const auto getMod = reinterpret_cast<BoU64>(dlsym(module, "gbm_bo_get_modifier"));
        if (!create || !destroyDevice || !destroyBo || !boNew || !map || !unmap || !getFd || !getStr || !getMod)
            throw Skip{"libgbm lacks a function"};
        node = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (node < 0)
            throw Skip{"no render node"};
        device = create(node);
        if (!device)
            throw Skip{"gbm_create_device failed"};
        constexpr std::uint32_t rendering = 4, linear = 16, write = 2;
        buffer = boNew(device, width, height, gfx::fourccArgb8888, rendering | linear);
        if (!buffer)
            throw Skip{"gbm_bo_create refused a linear ARGB8888 buffer"};
        std::uint32_t mapStride = 0;
        void*         data      = nullptr;
        auto*         pixels    = static_cast<std::uint32_t*>(map(buffer, 0, 0, width, height, write, &mapStride, &data));
        if (!pixels)
            throw Skip{"gbm_bo_map refused"};
        for (std::uint32_t row = 0; row < height; ++row)
            for (std::uint32_t column = 0; column < width; ++column)
                reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uint8_t*>(pixels) + static_cast<std::size_t>(row) * mapStride)[column] = argb;
        unmap(buffer, data);
        descriptor = getFd(buffer);
        stride     = getStr(buffer);
        modifier   = getMod(buffer);
        if (descriptor < 0)
            throw Skip{"gbm_bo_get_fd failed"};
    }
    ~GbmBuffer() override {
        if (descriptor >= 0)
            close(descriptor);
        if (buffer)
            destroyBo(buffer);
        if (device)
            destroyDevice(device);
        if (node >= 0)
            close(node);
    }
    [[nodiscard]] gfx::DmabufImage image(std::uint32_t fourcc) const override {
        gfx::DmabufImage result;
        result.width         = width;
        result.height        = height;
        result.fourcc        = fourcc;
        result.modifier      = modifier;
        result.premultiplied = true;
        result.planes.push_back({descriptor, 0, stride});
        return result;
    }
    [[nodiscard]] const char* origin() const noexcept override {
        return "GPU buffer (libgbm)";
    }

private:
    void*         module{nullptr};
    void*         device{nullptr};
    void*         buffer{nullptr};
    Destroy       destroyDevice{nullptr};
    Destroy       destroyBo{nullptr};
    std::uint32_t width, height;
    int           node{-1};
    int           descriptor{-1};
    std::uint32_t stride{0};
    std::uint64_t modifier{0};
};

/// A DMA-BUF made from sealed memory (udmabuf): the import of a machine with no GPU allocator, a software renderer.
class UdmabufBuffer final : public Buffer {
public:
    UdmabufBuffer(std::uint32_t w, std::uint32_t h, std::uint32_t argb) : width(w), height(h) {
        const auto control = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
        if (control < 0)
            throw Skip{"/dev/udmabuf is not available to this user"};
        const std::size_t bytes = ((static_cast<std::size_t>(width) * height * 4) + 4095) / 4096 * 4096;
        memory                  = memfd_create("webfront-dmabuf", MFD_ALLOW_SEALING | MFD_CLOEXEC);
        if (memory < 0 || ftruncate(memory, static_cast<off_t>(bytes)) != 0 || fcntl(memory, F_ADD_SEALS, F_SEAL_SHRINK) != 0) {
            close(control);
            throw Skip{"memfd_create failed"};
        }
        auto* map = static_cast<std::uint32_t*>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0));
        if (map == MAP_FAILED) {
            close(control);
            throw Skip{"mmap failed"};
        }
        for (std::size_t index = 0; index < static_cast<std::size_t>(width) * height; ++index)
            map[index] = argb;
        munmap(map, bytes);
        udmabuf_create request{};
        request.memfd = static_cast<std::uint32_t>(memory);
        request.size  = bytes;
        buffer        = ioctl(control, UDMABUF_CREATE, &request);
        close(control);
        if (buffer < 0)
            throw Skip{"UDMABUF_CREATE refused"};
    }
    ~UdmabufBuffer() override {
        if (buffer >= 0)
            close(buffer);
        if (memory >= 0)
            close(memory);
    }
    [[nodiscard]] gfx::DmabufImage image(std::uint32_t fourcc) const override {
        gfx::DmabufImage result;
        result.width         = width;
        result.height        = height;
        result.fourcc        = fourcc;
        result.modifier      = 0;  // DRM_FORMAT_MOD_LINEAR
        result.premultiplied = true;
        result.planes.push_back({buffer, 0, width * 4});
        return result;
    }
    [[nodiscard]] const char* origin() const noexcept override {
        return "udmabuf (CPU memory)";
    }

private:
    std::uint32_t width, height;
    int           memory{-1};
    int           buffer{-1};
};

/// A GPU buffer when the machine has an allocator for one (then the import is the real path), memory otherwise. WEBFRONT_TEST_DMABUF
/// names one ("gbm" or "udmabuf") for a run that must prove that path.
std::unique_ptr<Buffer> makeBuffer(std::uint32_t width, std::uint32_t height, std::uint32_t argb) {
    const char*            choice = std::getenv("WEBFRONT_TEST_DMABUF");
    const std::string_view wanted = choice ? choice : "";
    if (wanted != "udmabuf") {
        try {
            return std::make_unique<GbmBuffer>(width, height, argb);
        } catch (const Skip& skip) {
            if (wanted == "gbm")
                throw;
            std::cout << "No GPU buffer (" << skip.why << "), trying udmabuf\n";
        }
    }
    return std::make_unique<UdmabufBuffer>(width, height, argb);
}

int importDmabuf() {
    auto window = gtk::Window::create();
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return window->pictureSize().first > 0;
                      }),
            "the picture never got a size");
    // A frame must have been drawn for GTK to have its renderer.
    window->pump();
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (window->environment().renderer.empty() && std::chrono::steady_clock::now() < limit)
        window->pump();
    const auto env = window->environment();
    std::cout << "GTK " << env.gtkMajor << '.' << env.gtkMinor << " " << gtk::toString(env.backend) << ", renderer " << env.renderer << ", "
              << env.dmabufFormats << " dmabuf formats\n";
    constexpr std::uint32_t colour = 0xFF3366CC;  // B 0xCC, G 0x66, R 0x33, A 0xFF
    std::shared_ptr<Buffer> keep;
    std::shared_ptr<bool>   freed = std::make_shared<bool>(false);
    const auto result = window->validateImport([&](const std::vector<gfx::DmabufFormat>& accepted) -> std::expected<gtk::Window::Probe, std::string> {
        keep = makeBuffer(64, 64, colour);
        for (const auto fourcc : {gfx::fourccArgb8888, gfx::fourccXrgb8888}) {
            const auto image = keep->image(fourcc);
            if (std::find(accepted.begin(), accepted.end(), gfx::DmabufFormat{fourcc, image.modifier}) == accepted.end())
                continue;
            std::cout << "probe: " << keep->origin() << ", modifier " << image.modifier << '\n';
            return gtk::Window::Probe{image, colour, [freed] {
                                          *freed = true;
                                      }};
        }
        return std::unexpected("the display does not import this buffer's format and modifier");
    });
    if (!result) {
        // A machine that cannot import is a legitimate outcome, and the contract then refuses imageImport: that is the proof.
        require(!window->offer().provides({gfx::Composition::adjacentViewport, gfx::Presentation::imageImport, gfx::InputRouting::toolkit}),
                "imageImport offered after a refusal");
        throw Skip{"this display does not import a DMA-BUF: " + result.error()};
    }
    require(window->offer().provides({gfx::Composition::adjacentViewport, gfx::Presentation::imageImport, gfx::InputRouting::toolkit}),
            "imageImport not offered after a validation");
    require(*freed, "the probe image was not released after its read back");
    // And a frame shown through the sink is released once replaced.
    auto       sink        = std::make_shared<gtk::GenerationSink>(window->images(), window->images()->newEpoch());
    const auto first       = makeBuffer(64, 64, colour);
    const auto second      = makeBuffer(64, 64, 0xFF00FF00);
    auto       firstFreed  = std::make_shared<bool>(false);
    auto       secondFreed = std::make_shared<bool>(false);
    require(sink->presentDmabuf(first->image(gfx::fourccArgb8888),
                                [firstFreed] {
                                    *firstFreed = true;
                                })
                .has_value(),
            "the first image was refused");
    require(pumpUntil(*window,
                      [&] {
                          return window->images()->shownFrames() >= 1;
                      }),
            "the first image never reached the picture");
    require(!*firstFreed, "the image was released while it is shown");
    require(sink->presentDmabuf(second->image(gfx::fourccArgb8888),
                                [secondFreed] {
                                    *secondFreed = true;
                                })
                .has_value(),
            "the second image was refused");
    require(pumpUntil(*window,
                      [&] {
                          return *firstFreed;
                      }),
            "the first image was never released once replaced");
    require(!*secondFreed, "the second image was released while it is shown");
    std::cout << "imageImport validated: " << window->environment().importDiagnostic << '\n';
    return 0;
}

/// The overlay layout is offered only with a proof: the scene behind a transparent page, the control over it, the page owning
/// the input. Where the display cannot show that, the window offers nothing and says why; the application's explicit fallback
/// is then the adjacent layout, which is checked to still be offered.
int overlay() {
    gtk::Options options;
    options.layout    = gtk::Layout::overlay;
    auto       window = gtk::Window::create(options);
    const auto before = window->offer();
    require(!before.supportsGraphics() && !before.unavailable.empty(), "the overlay was offered before any proof");
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return window->pictureSize().first >= 64;
                      }),
            "the window never got a size");
    const auto env = window->environment();
    std::cout << "GTK " << env.gtkMajor << '.' << env.gtkMinor << " " << gtk::toString(env.backend) << ", renderer "
              << (env.renderer.empty() ? "?" : env.renderer) << '\n';
    const auto proof = window->qualifyOverlay();
    if (!proof) {
        require(!window->offer().supportsGraphics(), "the overlay was offered after a refusal");
        require(window->offer().unavailable == proof.error(), "the refusal is not the one the offer reports");
        std::cout << "overlay refused: " << proof.error() << '\n';
        // The fallback is real: a panel window of this display offers its own composition.
        auto panel = gtk::Window::create();
        require(panel->offer().provides({gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit}),
                "no adjacent fallback");
        return std::getenv("WEBFRONT_TEST_OVERLAY") && std::string_view(std::getenv("WEBFRONT_TEST_OVERLAY")) == "require" ? 1 : 0;
    }
    std::cout << "overlay qualified: scene " << std::hex << proof->scene << ", control " << proof->control << std::dec << '\n';
    require(proof->sceneThrough && proof->controlOver && proof->pageOwnsInput, "an incomplete proof was accepted");
    // The proof can fail: a page with an opaque background hides the scene, and the window then offers nothing again.
    const auto hidden = window->qualifyOverlay("<!doctype html><html style='background:#00ff00'><body style='margin:0;background:#00ff00'></body></html>");
    require(!hidden.has_value(), "an opaque page was qualified as an overlay");
    require(!window->offer().supportsGraphics(), "the overlay stayed offered after a failed proof");
    std::cout << "opaque page refused: " << hidden.error() << '\n';
    require(window->qualifyOverlay().has_value(), "the overlay did not qualify again");
    const auto offer = window->offer();
    for (const auto presentation : {gfx::Presentation::cpuImageCopy})
        require(offer.provides({gfx::Composition::overlay, presentation, gfx::InputRouting::page}), "the qualified overlay is not offered");
    require(!offer.provides({gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit}),
            "an overlay window offered the adjacent layout");
    require(!offer.provides({gfx::Composition::overlay, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit}),
            "toolkit input offered over a page that covers the scene");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    try {
        if (mode == "conformance")
            return conformance(false);
        if (mode == "conformance-overlay")
            return conformance(true);
        if (mode == "cpu-copy")
            return cpuCopy();
        if (mode == "import-refused")
            return importRefused();
        if (mode == "import-dmabuf")
            return importDmabuf();
        if (mode == "overlay")
            return overlay();
        if (mode == "absent") {
            // No display: the container refuses with the reason instead of throwing from the application.
            const auto container = gtk::Window::orUnavailable();
            const auto offer     = container->offer();
            require(!offer.supportsGraphics(), "a window was made without a display");
            require(!offer.unavailable.empty(), "no reason given");
            std::cout << "unavailable: " << offer.unavailable << '\n';
            return 0;
        }
        std::cerr << "usage: webkitgtk_surface conformance|conformance-overlay|cpu-copy|import-refused|import-dmabuf|overlay|absent\n";
        return 2;
    } catch (const Skip& skip) {
        std::cout << "Skipped: " << skip.why << '\n';
        return 77;
    } catch (const Failure& failure) {
        std::cerr << failure.why << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
