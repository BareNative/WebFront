// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: A real GTK 4 window with a WebKitGTK 6 view lends a surface of images to the graphics contract (ADR-031, #930).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes conformance, window-controls, no-resolution, cpu-copy, import-refused, import-dmabuf, change-monitor (under a private GNOME Shell), change-screen
// (a session with two monitors, real or not), absent; exit 77 when the machine lacks what a mode proves

#include "../../examples/native-rendering/GtkMonitors.hpp"
#include "InputRegression.hpp"
#include "ShellPointer.hpp"
#include "XTestPointer.hpp"
#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/frontend/WebKitGTKSurface.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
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

/// Where the overlay is known to qualify (the setup of the CTest cases), its refusal is a failure and not a skip.
bool overlayRequired() {
    const char* value = std::getenv("WEBFRONT_TEST_OVERLAY");
    return value && std::string_view(value) == "require";
}

/// The window of the contract, as the conformance fixture turns it.
class GtkDriver final : public gfx::AdapterDriver {
public:
    GtkDriver(gfx::AdapterKind wanted, std::shared_ptr<gtk::Window> existing) : kind(wanted), overlay(false), window(std::move(existing)) { }
    /// Lets go of the window, as an application that drops its last reference does.
    void release() {
        window.reset();
    }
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
            while (window->pictureSize().first < 128 && std::chrono::steady_clock::now() < limit)
                window->pump();
            if (const auto proof = window->qualifyOverlay(); !proof) {
                const auto why = "the overlay is not qualified on this display: " + proof.error();
                if (overlayRequired())
                    throw Failure{why};
                throw Skip{why};
            }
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
    [[nodiscard]] gtk::Window& native() {
        return *window;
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
    // A size that GTK cannot take, or whose byte count wraps, is refused before anything is copied.
    require(!fresh->presentCpu({0x7FFFFFFFu, 0x7FFFFFFFu, static_cast<std::size_t>(0x7FFFFFFF) * 4, pixels.data()}).has_value(),
            "an image too large to copy was accepted");
    require(!fresh->presentCpu({static_cast<std::uint32_t>(width), 0x40000000u, std::numeric_limits<std::size_t>::max() / 2, pixels.data()}).has_value(),
            "a stride times height that wraps was accepted");
    // A later generation makes this sink stale: it refuses the images, and does not say that the display imports none.
    window->images()->setImportValidation(
        {
            {.fourcc = 0x34325258, .modifier = 0}
    },
        "given by the test");
    static_cast<void>(window->images()->newEpoch());
    require(!fresh->presentCpu({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::size_t>(width) * 4, pixels.data()})
                 .has_value(),
            "a stale sink was accepted");
    require(fresh->dmabufFormats().size() == 1, "a stale sink denied the formats of the display");
    static_cast<void>(sink);
    return 0;
}

/// Closing the window ends the loop that waits for it, and a session attached again gets its own surface.
int closeAndReattach() {
    auto window = gtk::Window::create();
    window->holdSurface(true);
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return window->pictureSize().first > 0;
                      }),
            "the picture never got a size");
    GtkDriver             driver{gfx::AdapterKind::full, window};
    gfx::detail::Findings findings;
    findings.begin("reattachment");
    {
        auto first = gfx::detail::attachAndCheck(driver, findings);
        if (first)
            gfx::detail::makeSurface(driver, *first, findings);
    }  // the first session lets go of the window, which stays open
    driver.pump();
    // The fixture decides when the second surface is made, as for the first: a window that is not held makes it at its next frame.
    window->holdSurface(true);
    auto second = gfx::detail::attachAndCheck(driver, findings);
    if (second)
        gfx::detail::makeSurface(driver, *second, findings);
    const auto failures = findings.take();
    for (const auto& failure : failures)
        std::cerr << failure << '\n';
    require(failures.empty(), "a session attached again to an open window was not given a surface");
    second.reset();
    window->close();
    window->runUntilClosed();
    require(window->closed(), "the window is still open");
    require(!window->offer().supportsGraphics(), "a closed window still offers graphics");
    window.reset();

    // A window released while its session is attached revokes what the session lent.
    {
        auto doomed = gtk::Window::create();
        doomed->holdSurface(true);
        doomed->show();
        GtkDriver             adopted{gfx::AdapterKind::full, doomed};
        gfx::detail::Findings more;
        auto                  session = gfx::detail::attachAndCheck(adopted, more);
        require(session.has_value(), "the session did not attach to the second window");
        gfx::detail::makeSurface(adopted, *session, more);
        auto lease = session->surface().borrow();
        require(lease.has_value(), "no surface to borrow from the second window");
        adopted.release();  // the driver gives up its window
        doomed.reset();
        require(!lease->current(), "a lease stayed current after its window was destroyed");
        require(!session->attached(), "the session stayed attached to a destroyed window");
        lease->release();
    }
    return 0;
}

/// The probe of the overlay never touches the surface of a session that is already drawing: qualifying again is refused, and the
/// engine's lease stays current and its sink keeps showing.
int overlayLive() {
    GtkDriver             driver{gfx::AdapterKind::full, true};
    gfx::detail::Findings findings;
    findings.begin("overlay with a live surface");
    auto session = gfx::detail::attachAndCheck(driver, findings);
    require(session.has_value(), "the overlay session did not attach");
    // Attached, with its view mounted and no surface yet: the probe would cover the page, and is refused all the same.
    require(!driver.native().qualifyOverlay().has_value(), "the overlay was qualified under an attached session that had no surface yet");
    findings.expect(driver.native().offer().supportsGraphics(), "a refused probe withdrew the overlay before the first surface");
    gfx::detail::makeSurface(driver, *session, findings);
    auto lease = session->surface().borrow();
    require(lease.has_value(), "no surface to borrow");
    const auto again = driver.native().qualifyOverlay();
    require(!again.has_value(), "the overlay was qualified under a session that is drawing");
    // A probe that did not run changes nothing: the overlay is still offered, so the next surface of the session is accepted.
    findings.expect(driver.native().offer().supportsGraphics(), "a refused probe withdrew the overlay that was qualified");
    findings.expect(lease->current(), "qualifying again revoked the live surface");
    auto*                     sink = static_cast<gfx::ImageSink*>(lease->native());
    std::vector<std::uint8_t> pixels(64 * 64 * 4, 0x40);
    findings.expect(sink->presentCpu({64, 64, 64 * 4, pixels.data()}).has_value(), "the engine's sink refused a frame after the second qualification");
    const auto failures = findings.take();
    for (const auto& failure : failures)
        std::cerr << failure << '\n';
    lease->release();
    return failures.empty() ? 0 : 1;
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
    std::shared_ptr<bool>   freed  = std::make_shared<bool>(false);
    bool                    probed = false;
    const auto result = window->validateImport([&](const std::vector<gfx::DmabufFormat>& accepted) -> std::expected<gtk::Window::Probe, std::string> {
        keep = makeBuffer(64, 64, colour);
        for (const auto fourcc : {gfx::fourccArgb8888, gfx::fourccXrgb8888}) {
            const auto image = keep->image(fourcc);
            if (std::find(accepted.begin(), accepted.end(), gfx::DmabufFormat{fourcc, image.modifier}) == accepted.end())
                continue;
            std::cout << "probe: " << keep->origin() << ", modifier " << image.modifier << '\n';
            probed = true;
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
        // A buffer the display advertises was made and rendered: where the import is asked for explicitly, its failure is a regression.
        if (probed && std::getenv("WEBFRONT_TEST_DMABUF"))
            throw std::runtime_error("the import failed though a buffer of an advertised format was made: " + result.error());
        throw Skip{"this display does not import a DMA-BUF: " + result.error()};
    }
    require(window->offer().provides({gfx::Composition::adjacentViewport, gfx::Presentation::imageImport, gfx::InputRouting::toolkit}),
            "imageImport not offered after a validation");
    // GTK and its renderer let go of the texture a little after the picture dropped it: the release comes with the loop.
    require(pumpUntil(*window,
                      [&] {
                          return *freed;
                      }),
            "the probe image was not released after its read back");
    // And a frame shown through the sink is released once replaced.
    // Every positive submission uses the pair that was validated (a display may take XRGB8888 and not ARGB8888).
    const auto validatedPairs = window->images()->validatedFormats();
    require(!validatedPairs.empty(), "nothing is validated though imageImport was offered");
    const auto validatedFourcc = validatedPairs.front().fourcc;
    auto       sink            = std::make_shared<gtk::GenerationSink>(window->images(), window->images()->newEpoch());
    const auto first           = makeBuffer(64, 64, colour);
    const auto second          = makeBuffer(64, 64, 0xFF00FF00);
    auto       firstFreed      = std::make_shared<bool>(false);
    auto       secondFreed     = std::make_shared<bool>(false);
    require(sink->presentDmabuf(first->image(validatedFourcc),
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
    require(sink->presentDmabuf(second->image(validatedFourcc),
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
    // A pair that was not validated is refused before the host takes the frame.
    {
        auto other     = second->image(validatedFourcc);
        other.modifier = other.modifier ^ 0x1234;
        require(!sink->presentDmabuf(other, [] { }).has_value(), "a format and modifier that were not validated were accepted");
    }
    // A release that throws is contained: it reaches neither the engine's thread nor the loop, and the frame behind it is shown.
    {
        const auto shownBefore = window->images()->shownFrames();
        auto       third       = makeBuffer(64, 64, 0xFF808080);
        auto       thrown      = std::make_shared<bool>(false);
        require(sink->presentDmabuf(third->image(validatedFourcc),
                                    [thrown] {
                                        *thrown = true;
                                        throw std::runtime_error("the engine's release failed");
                                    })
                    .has_value(),
                "a frame was refused");
        auto fourth = makeBuffer(64, 64, 0xFF404040);
        require(sink->presentDmabuf(fourth->image(validatedFourcc), [] { }).has_value(), "the frame after a throwing release was refused");
        require(pumpUntil(*window,
                          [&] {
                              return window->images()->shownFrames() > shownBefore;
                          }),
                "the frame behind a throwing release never reached the picture");
        // Revoking the surface drops what is displayed: the engine's last image is released though no session ever returned a lease.
        auto fourthFreed = std::make_shared<bool>(false);
        auto fifth       = makeBuffer(64, 64, 0xFF202020);
        require(sink->presentDmabuf(fifth->image(validatedFourcc),
                                    [fourthFreed] {
                                        *fourthFreed = true;
                                    })
                    .has_value(),
                "a frame was refused");
        require(pumpUntil(*window,
                          [&] {
                              return window->images()->shownFrames() > shownBefore + 1;
                          }),
                "the fifth frame never reached the picture");
        window->dropTarget("the surface was lost");
        require(pumpUntil(*window,
                          [&] {
                              return *fourthFreed;
                          }),
                "the image on screen was not released when its surface was revoked");
        require(!sink->presentCpu({1, 1, 4, reinterpret_cast<const std::uint8_t*>("\0\0\0\0")}).has_value(), "the sink of a revoked surface accepted a frame");
    }
    std::cout << "imageImport validated: " << window->environment().importDiagnostic << '\n';
    return 0;
}

void pumpFor(gtk::Window& window, std::chrono::milliseconds duration) {
    const auto limit = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < limit)
        if (!window.pump())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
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
                          return window->pictureSize().first >= 128;
                      }),
            "the window never got a size");
    const auto env = window->environment();
    std::cout << "GTK " << env.gtkMajor << '.' << env.gtkMinor << " " << gtk::toString(env.backend) << ", renderer "
              << (env.renderer.empty() ? "?" : env.renderer) << '\n';
    // What the window's opacity is while the proof turns the loop (#1050): its test colours must not be seen.
    struct Watched {
        void*  toplevel;
        double highest{0};
        int    looks{0};
        bool   done{false};
    } watched{window->nativeHandle()};
    auto&      a             = webfront::frontend::detail::webkitgtk::api();
    const auto widgetOpacity = gtk::detail::gtk().widgetGetOpacity;
    static double (*readOpacity)(void*);
    readOpacity = widgetOpacity;
    a.idleAddFull(
        200 /*G_PRIORITY_DEFAULT_IDLE*/,
        [](void* data) -> int {
            auto& seen = *static_cast<Watched*>(data);
            if (seen.done)
                return 0;
            seen.highest = std::max(seen.highest, readOpacity(seen.toplevel));
            ++seen.looks;
            return 1;
        },
        &watched,
        nullptr);
    const auto proof = window->qualifyOverlay();
    watched.done     = true;
    pumpFor(*window, std::chrono::milliseconds(20));
    require(watched.looks > 0, "the proof did not turn the loop");
    require(watched.highest <= 1.0 / 255 + 1e-9, "the window could be seen during the proof, at opacity " + std::to_string(watched.highest));
    require(readOpacity(window->nativeHandle()) == 1.0, "the window did not get its opacity back");
    if (!proof) {
        require(!window->offer().supportsGraphics(), "the overlay was offered after a refusal");
        require(window->offer().unavailable == proof.error(), "the refusal is not the one the offer reports");
        std::cout << "overlay refused: " << proof.error() << '\n';
        // The fallback is real: a panel window of this display offers its own composition.
        auto panel = gtk::Window::create();
        require(panel->offer().provides({gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit}),
                "no adjacent fallback");
        return overlayRequired() ? 1 : 0;
    }
    std::cout << "overlay qualified: scene " << std::hex << proof->scene << ", control " << proof->control << std::dec << '\n';
    require(proof->sceneThrough && proof->controlOver && proof->pageOwnsInput, "an incomplete proof was accepted");
    // The proof can fail: a page with an opaque background hides the scene, and the window then offers nothing again.
    // The page keeps the same control and changes only the background: the refusal must be about the transparency.
    const auto hidden = window->qualifyOverlay(
        "<!doctype html><html style='background:#00ff00'><body style='margin:0;background:#00ff00'>"
        "<button id='go' style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;background:#e01010'></button></body></html>");
    require(!hidden.has_value(), "an opaque page was qualified as an overlay");
    require(hidden.error().find("does not show through") != std::string::npos, "the opaque page was refused for another reason: " + hidden.error());
    require(hidden.error().find("control is not drawn") == std::string::npos, "the control was not rendered by the probe: " + hidden.error());
    require(!window->offer().supportsGraphics(), "the overlay stayed offered after a failed proof");
    std::cout << "opaque page refused: " << hidden.error() << '\n';
    // An opaque page painted with the scene's own colour matches a colour check and hides the scene: only a scene that changes shows it.
    const auto camouflaged = window->qualifyOverlay(
        "<!doctype html><html style='background:#2040c0'><body style='margin:0;background:#2040c0'>"
        "<button id='go' style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;background:#e01010'></button></body></html>");
    require(!camouflaged.has_value(), "an opaque page of the scene's colour was qualified as an overlay");
    require(camouflaged.error().find("does not show through") != std::string::npos, "refused for another reason: " + camouflaged.error());
    // A page given no viewport draws the probe's control all the same (#1048): the page's own answer refuses the display.
    const auto unsized = window->qualifyOverlay(
        "<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
        "<button id='go' style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;background:#e01010'></button>"
        "<script>Object.defineProperty(window,'devicePixelRatio',{value:Infinity})</script></body></html>");
    require(!unsized.has_value(), "a page that says it has no usable viewport was qualified as an overlay");
    require(unsized.error().find("no viewport") != std::string::npos, "refused for another reason: " + unsized.error());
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


/// What a session is told, as the fixture of the window controls reads it.
class Recorded final : public gfx::ContainerEvents {
public:
    gfx::SessionResult containerLost() override {
        return {};
    }
    gfx::SessionResult containerClosed() override {
        return {};
    }
    std::expected<gfx::CreationTicket, gfx::SessionError> surfaceRequested() override {
        return gfx::CreationTicket{1};
    }
    std::expected<gfx::Generation, gfx::SessionError> surfaceAvailable(gfx::NativeSurface surface) override {
        sink     = static_cast<gtk::GenerationSink*>(surface.handle);
        geometry = surface.geometry;
        release  = std::move(surface.release);
        ++announced;
        return gfx::Generation{1};
    }
    gfx::SessionResult surfaceLost(gfx::Generation, std::string) override {
        ++lost;
        return {};
    }
    gfx::SessionResult surfaceFailed(std::string, gfx::CreationTicket) override {
        return {};
    }
    gfx::SessionResult geometryChanged(gfx::Generation, const gfx::Geometry& value, std::uint64_t) override {
        geometry = value;
        return {};
    }
    gfx::SessionResult suspend() override {
        return {};
    }
    gfx::SessionResult resume() override {
        return {};
    }
    std::expected<gfx::IdleStatus, gfx::SessionError> awaitRelease(gfx::Generation, std::chrono::milliseconds) override {
        return gfx::IdleStatus::idle;
    }

    gtk::GenerationSink*         sink{nullptr};
    std::optional<gfx::Geometry> geometry;
    std::function<void()>        release;
    int                          announced{0}, lost{0};
};

/// Full screen and back, the title, the theme and the native handle (#1051). A window covers its monitor only under a
/// window manager or a compositor: on a bare X server the request is made and the size part is not run.
int windowControls() {
    gtk::Options options;
    options.darkTheme  = true;
    options.background = 0x204060;
    options.width      = 600;
    options.height     = 400;
    auto window        = gtk::Window::create(options);
    auto events        = std::make_shared<Recorded>();
    auto watching      = window->watch(events);
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return events->sink && events->geometry && events->geometry->presentable();
                      }),
            "no surface was announced");
    auto& a    = webfront::frontend::detail::webkitgtk::api();
    int   dark = 0;
    a.objectGet(a.settingsDefault(), "gtk-application-prefer-dark-theme", &dark, nullptr);
    require(dark == 1, "the dark theme was not asked for");
    require(window->nativeHandle() != nullptr, "an open window has no native handle");
    // No frame yet: the capture shows the colour the application chose where the scene will be.
    const auto empty = window->renderContent();
    require(empty.has_value(), "the content was not captured: " + (empty ? std::string{} : empty.error()));
    require(gtk::sameColour(empty->at(40, 40), 0xFF204060), "the window has not the background it was given");
    window->setTitle("renamed");
    require(std::string_view(a.windowGetTitle(window->nativeHandle())) == "renamed", "the title did not change");

    const auto before  = events->geometry->bounds;
    const bool managed = window->environment().backend == gtk::Backend::wayland;
    window->setFullscreen(true);
    if (managed) {
        require(pumpUntil(*window,
                          [&] {
                              return window->isFullscreen() && events->geometry->bounds.width > before.width && events->geometry->bounds.height > before.height;
                          }),
                "full screen did not reach the published geometry");
        const auto [width, height] = window->pictureSize();
        const std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0x80);
        const auto                      shown = window->images()->shownFrames();
        require(events->sink
                    ->presentCpu({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::size_t>(width) * 4, pixels.data()})
                    .has_value(),
                "a frame was refused in full screen");
        require(pumpUntil(*window,
                          [&] {
                              return window->images()->shownFrames() > shown;
                          }),
                "no frame was shown in full screen");
        window->setFullscreen(false);
        require(pumpUntil(*window,
                          [&] {
                              return !window->isFullscreen() && events->geometry->bounds == before;
                          }),
                "the window did not get its size back");
    } else {
        std::cout << "not run: no window manager on this display, the size in full screen is not measured\n";
        window->setFullscreen(false);
    }
    window->close();
    require(pumpUntil(*window,
                      [&] {
                          return window->closed();
                      }),
            "the window did not close");
    require(window->nativeHandle() == nullptr && !window->isFullscreen(), "a closed window kept its handle");
    window->setFullscreen(true);
    window->setTitle("gone");
    require(!window->renderContent(std::chrono::milliseconds(100)), "a closed window gave a content");
    if (events->release)
        events->release();
    return 0;
}

/// The geometry of the surface has this refresh rate and this scale, the surface is still the first one, and a frame is shown.
void followed(gtk::Window& window, Recorded& events, const std::string& what, double hertz, double scale) {
    const auto reached = [&] {
        return events.geometry && events.geometry->presentable() && events.geometry->scale == scale
               && std::abs(events.geometry->refreshHz.value_or(0) - hertz) < 1;
    };
    if (!pumpUntil(window, reached))
        throw Failure{what + ": the geometry says " + std::to_string(events.geometry ? events.geometry->refreshHz.value_or(0) : 0) + " Hz at scale "
                      + std::to_string(events.geometry ? events.geometry->scale : 0)};
    require(events.announced == 1 && events.lost == 0, what + ": the surface was replaced");
    const auto                      pixels = events.geometry->pixels();
    const std::vector<std::uint8_t> image(static_cast<std::size_t>(pixels.width) * static_cast<std::size_t>(pixels.height) * 4, 0x80);
    const auto                      shown = window.images()->shownFrames();
    require(
        events.sink
            ->presentCpu(
                {static_cast<std::uint32_t>(pixels.width), static_cast<std::uint32_t>(pixels.height), static_cast<std::size_t>(pixels.width) * 4, image.data()})
            .has_value(),
        what + ": a frame was refused");
    require(pumpUntil(window,
                      [&] {
                          return window.images()->shownFrames() > shown;
                      }),
            what + ": no frame was shown");
    std::cout << what << ": " << hertz << " Hz, scale " << scale << ", " << pixels.width << "x" << pixels.height << " pixels\n";
}

/// The window goes to the other monitor of the session it runs in and back, twice, by itself: nothing of the session is changed.
/// The surface stays the same one, its geometry follows, frames are shown on both. Real screens when the session has two.
int changeScreen() {
    namespace stage = nativerender::gtkstage;
    gtk::Options options;
    options.width  = 600;
    options.height = 400;
    auto window    = gtk::Window::create(options);
    auto events    = std::make_shared<Recorded>();
    auto watching  = window->watch(events);
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return events->sink && stage::monitorOf(*window).handle;
                      }),
            "no surface was announced");
    const auto home = stage::monitorOf(*window);
    const auto away = stage::anotherMonitor(*window);
    if (!away.handle)
        throw Skip{"one monitor only: the window has no other screen to go to"};
    const auto on = [&](const stage::Monitor& monitor) {
        auto&      g     = gtk::detail::gtk();
        const auto scale = [&] {
            return g.surfaceScale ? g.surfaceScale(g.nativeSurface(window->nativeHandle())) : static_cast<double>(g.scaleFactor(window->nativeHandle()));
        };
        pumpFor(*window, std::chrono::milliseconds(300));  // the scale of a monitor comes after the window
        followed(*window, *events, monitor.connector.empty() ? "a monitor" : monitor.connector, monitor.refreshHz, scale());
        require(stage::monitorOf(*window).handle == monitor.handle, "the window did not stay on " + monitor.connector);
    };
    on(home);
    const auto size  = events->geometry->bounds;
    const auto sized = [&](const stage::Monitor& monitor) {
        if (events->geometry->bounds == size)
            return;
        // An X11 window under Mutter grows by the height of its title bar when it leaves the full screen, without WebFront too.
        require(window->environment().backend != gtk::Backend::wayland, "the window has not its size on " + monitor.connector);
        std::cout << "the height of the window went from " << size.height << " to " << events->geometry->bounds.height << '\n';
    };
    for (int trip = 0; trip < 2; ++trip) {
        require(stage::moveToMonitor(*window, away), "the window did not go to " + away.connector);
        on(away);
        sized(away);
        require(stage::moveToMonitor(*window, home), "the window did not come back to " + home.connector);
        on(home);
        sized(home);
    }
    window->close();
    require(pumpUntil(*window,
                      [&] {
                          return window->closed();
                      }),
            "the window did not close");
    if (events->release)
        events->release();
    return 0;
}

/// The window goes to another monitor of the compositor and back, the scale of its monitor changes, and its monitor goes away: the
/// surface stays the same one, its geometry follows, and frames are still shown. The monitors are virtual: no screen is measured.
int changeMonitor() {
    if (!std::getenv("WEBFRONT_TEST_GNOME_SHELL"))
        throw Skip{"this mode moves a window through the compositor: it runs only under WithGnomeShell.sh --two-monitors"};
    gtk::Options options;
    options.width   = 600;
    options.height  = 400;
    auto window     = gtk::Window::create(options);
    auto events     = std::make_shared<Recorded>();
    auto watching   = window->watch(events);
    auto compositor = shellinject::Pointer{[&](std::chrono::milliseconds duration) {
                                               pumpFor(*window, duration);
                                           },
                                           {}};
    window->show();
    const auto follows = [&](const std::string& what, double hertz, double scale) {
        followed(*window, *events, what, hertz, scale);
    };
    const auto move = [&](int monitor) {
        require(pumpUntil(*window,
                          [&] {
                              return compositor.moveToMonitor(monitor);
                          }),
                "the window never had the focus of the shell");
    };
    const auto configure = [&](const std::vector<std::pair<int, double>>& monitors) {
        const auto why = compositor.useMonitors(monitors);
        require(why.empty(), "the compositor refused its monitors: " + why);
    };
    require(pumpUntil(*window,
                      [&] {
                          return events->sink != nullptr;
                      }),
            "no surface was announced");
    move(0);
    follows("the first monitor", 60, 1);
    move(1);
    follows("the second monitor", 120, 1);
    configure({
        {0, 1.0},
        {1, 2.0}
    });
    follows("the second monitor at another scale", 120, 2);
    configure({
        {0, 1.0}
    });
    follows("the second monitor removed", 60, 1);
    window->close();
    require(pumpUntil(*window,
                      [&] {
                          return window->closed();
                      }),
            "the window did not close");
    if (events->release)
        events->release();
    return 0;
}

/// A session without a settings service leaves GTK's `gtk-xft-dpi` at -1 (#1048): the page must still get the widget's size.
int noResolution() {
    webfront::frontend::detail::webkitgtk::initialize();
    auto&      a        = webfront::frontend::detail::webkitgtk::api();
    const auto settings = a.settingsDefault();
    require(settings, "GTK has no settings object");
    a.objectSet(settings, "gtk-xft-dpi", -1, nullptr);
    auto window = gtk::Window::create();
    int  dpi    = 0;
    a.objectGet(settings, "gtk-xft-dpi", &dpi, nullptr);
    require(dpi == 96 * 1024, "no default resolution was given: gtk-xft-dpi is " + std::to_string(dpi));
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return window->pictureSize().first >= 128;
                      }),
            "the window never got a size");
    const auto view = window->mountHtml("<!doctype html><title>viewport</title>");
    require(pumpUntil(*window,
                      [&] {
                          return window->evaluate("document.title").value_or("") == "viewport";
                      }),
            "the page never loaded");
    const auto size = window->evaluate("String(innerWidth>0 && innerHeight>0 && Number.isFinite(devicePixelRatio))");
    require(size == std::optional<std::string>{"true"},
            "the page has no viewport: " + window->evaluate("JSON.stringify([innerWidth,innerHeight])").value_or("?"));
    return 0;
}

/// The common regression page (#999) with real events, of a private X server or of a private GNOME Shell (#1053): in the
/// panel, beside the scene, or over it.
template <typename Injector = xinject::Pointer>
int inputRegression(bool over, bool regions = false, bool byHand = false) {
    gtk::Options options;
    options.layout = over ? gtk::Layout::overlay : gtk::Layout::panel;
    auto window    = gtk::Window::create(options);
    window->show();
    require(pumpUntil(*window,
                      [&] {
                          return window->pictureSize().first >= 128;
                      }),
            "the window never got a size");
    if (over) {
        const auto proof = window->qualifyOverlay();
        if (!proof) {
            if (overlayRequired())
                throw Failure{"the overlay did not qualify: " + proof.error()};
            throw Skip{"the overlay is not qualified on this display: " + proof.error()};
        }
    }
    const auto view = window->mountHtml(inputregression::page(over));
    require(pumpUntil(*window,
                      [&] {
                          return window->evaluate("document.title").value_or("") == "input regression";
                      }),
            "the page never loaded");
    if (byHand) {
        inputregression::Desktop hand;
        hand.evaluate = [&](const std::string& expression) {
            return window->evaluate(expression);
        };
        hand.pump = [&](std::chrono::milliseconds time) {
            pumpFor(*window, time);
        };
        auto             queue = std::make_shared<gfx::SceneInputQueue>();
        gfx::InputRouter router{queue};
        if (regions) {
            inputregression::publishHole(router, hand);
            window->routeInputs({.router = &router, .synchronize = {}});
        }
        const int code = inputregression::byHand(
            hand,
            [&] {
                return queue->drain();
            },
            [&] {
                return window->closed();
            });
        window->routeInputs({});
        return code;
    }

    Injector pointer{[&window](std::chrono::milliseconds time) {
                         pumpFor(*window, time);
                     },
                     [&window](const std::string& script) {
                         return window->evaluate(script);
                     }};
    // A point inside the page: over the scene, or in the panel at its right.
    const auto insideX = over ? 300 : window->pictureSize().first + 100;
    if (auto why = pointer.calibrate(insideX, 250); !why.empty())
        throw Failure{why};

    inputregression::Desktop desktop;
    desktop.evaluate = pointer.evaluate;
    desktop.pump     = pointer.pump;
    desktop.click    = [&](double x, double y) {
        pointer.press(1, x, y);
    };
    desktop.drag = [&](double x, double y, double toX, double toY) {
        pointer.drag(x, y, toX, toY);
    };
    desktop.wheelDown = [&](double x, double y) {
        for (int notch = 0; notch < 3; ++notch)
            pointer.press(5, x, y);
    };
    desktop.type = [&](char letter) {
        pointer.tap(static_cast<unsigned char>(letter));
    };
    desktop.tab = [&] {
        pointer.tap(0xff09);  // XK_Tab
    };
    desktop.arrowRight = [&] {
        pointer.tap(0xff53);  // XK_Right
    };
    desktop.shortcut = [&] {
        pointer.chord(0xffe3, 'k');                               // XK_Control_L
    };
    if constexpr (requires { pointer.touch(1, 'd', 0., 0.); }) {  // a private GNOME Shell makes these too
        desktop.touch = [&](int finger, char what, double x, double y) {
            pointer.touch(finger, what, x, y);
        };
        desktop.compose = [&](const std::string& text) {
            pointer.compose(text);
        };
        desktop.commit = [&](const std::string& text) {
            pointer.commit(text);
        };
        desktop.dragAndDrop    = desktop.drag;
        desktop.interruptTouch = [&] {
            pointer.takeFocus();
            pointer.touch(1, 'u', 0, 0);
            pointer.giveFocusBack();
        };
        desktop.accessible = [&] {
            return pointer.accessible();
        };
    }
    int failures = 0;
    if (!regions) {
        failures = inputregression::run(desktop, over ? "page routing over the scene" : "panel beside the scene");
    } else {
        require(window->offer().provides({gfx::Composition::overlay, gfx::Presentation::cpuImageCopy, gfx::InputRouting::regions}),
                "the qualified overlay does not offer regions");
        auto               queue = std::make_shared<gfx::SceneInputQueue>();
        gfx::InputRouter   router{queue};
        std::istringstream values{window->evaluate("String(" + inputregression::sceneHole + ")").value_or("")};
        double             width = 0, height = 0, x = 0, y = 0, w = 0, h = 0;
        values >> width >> height >> x >> y >> w >> h;
        require(width > 0 && w > 0, "the page did not say where its scene is");
        router.surface(1,
                       {
                           .bounds = {.x = 0, .y = 0, .width = width, .height = height}
        });
        router.view(1);
        gfx::RegionSet published{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = width, .viewportHeight = height};
        published.epoch   = router.epoch();
        published.regions = {
            {.x = 0, .y = 0, .width = width, .height = height,  .kind = gfx::RegionKind::page},
            {.x = x, .y = y,     .width = w,      .height = h, .kind = gfx::RegionKind::scene}
        };
        require(router.publish(published) == gfx::RegionsVerdict::accepted, "the regions of the page were refused");
        window->routeInputs({.router = &router, .synchronize = {}});
        desktop.press = [&](double px, double py) {
            pointer.hold(px, py);
        };
        desktop.hover = [&](double px, double py) {
            pointer.moveTo(px, py);
        };
        // Another window of the display takes the keyboard while the button is down.
        desktop.interrupt = [&] {
            pointer.takeFocus();
            pointer.release();
            pointer.giveFocusBack();
        };
        failures = inputregression::runRegions(
            desktop,
            [&] {
                return queue->drain();
            },
            "regions over the scene");
        // The keys held with a contact and with the wheel come with them (#1169). Events of the X server only: a private
        // GNOME Shell's injector holds no key.
        if constexpr (requires { pointer.keyHeld(0UL, true); }) {
            static_cast<void>(queue->drain());
            pointer.keyHeld(0xffe1 /*XK_Shift_L*/, true);
            pointer.keyHeld(0xffe3 /*XK_Control_L*/, true);
            desktop.click(100, 270);
            desktop.wheelDown(100, 270);
            pointer.keyHeld(0xffe3, false);
            pointer.keyHeld(0xffe1, false);
            desktop.click(100, 270);
            desktop.pump(std::chrono::milliseconds(300));
            const std::uint8_t both    = gfx::modifier::shift | gfx::modifier::control;
            std::size_t        pressed = 0, bare = 0, wheeled = 0;
            for (const auto& routed : queue->drain()) {
                if (const auto* contact = std::get_if<gfx::ScenePointer>(&routed)) {
                    if (contact->event.phase != gfx::PointerPhase::began)
                        continue;
                    pressed += contact->event.modifiers == both ? 1 : 0;
                    bare    += contact->event.modifiers == 0 ? 1 : 0;
                } else if (const auto* wheel = std::get_if<gfx::SceneWheel>(&routed)) {
                    require(wheel->event.modifiers == both, "a step of the wheel did not say Shift and Control");
                    ++wheeled;
                }
            }
            require(pressed == 1 && bare == 1 && wheeled > 0,
                    "the contacts of the scene did not say the keys held: " + std::to_string(pressed) + " with, " + std::to_string(bare) + " without, "
                        + std::to_string(wheeled) + " wheel steps");
        }
        // Closing during a gesture ends it for the scene.
        static_cast<void>(queue->drain());
        desktop.press(100, 270);
        window->close();
        const auto ended = queue->drain();
        require(std::ranges::any_of(ended,
                                    [](const gfx::SceneInput& routed) {
                                        const auto* scene = std::get_if<gfx::ScenePointer>(&routed);
                                        return scene && scene->event.phase == gfx::PointerPhase::cancelled;
                                    }),
                "closing the window during a gesture left it unfinished");
        pointer.release();
    }
    require(failures == 0, std::to_string(failures) + " input regression scenarios failed");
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
        if (mode == "overlay")
            return overlay();
        if (mode == "window-controls")
            return windowControls();
        if (mode == "no-resolution")
            return noResolution();
        if (mode == "change-monitor")
            return changeMonitor();
        if (mode == "change-screen")
            return changeScreen();
        // Under a private GNOME Shell the events are the compositor's (WithGnomeShell.sh).
        const bool shell = std::getenv("WEBFRONT_TEST_GNOME_SHELL") != nullptr;
        if (mode == "input-regression")
            return shell ? inputRegression<shellinject::Pointer>(false) : inputRegression(false);
        if (mode == "input-by-hand" || mode == "input-by-hand-regions")  // docs/INPUT_DEVICE_QUALIFICATION.md
            return inputRegression(true, mode == "input-by-hand-regions", true);
        if (mode == "input-regression-regions")
            return shell ? inputRegression<shellinject::Pointer>(true, true) : inputRegression(true, true);
        if (mode == "input-regression-overlay")
            return shell ? inputRegression<shellinject::Pointer>(true) : inputRegression(true);
        if (mode == "overlay-live")
            return overlayLive();
        if (mode == "close")
            return closeAndReattach();
        if (mode == "cpu-copy")
            return cpuCopy();
        if (mode == "import-refused")
            return importRefused();
        if (mode == "import-dmabuf")
            return importDmabuf();
        if (mode == "absent") {
            // No display: the container refuses with the reason instead of throwing from the application.
            const auto container = gtk::Window::orUnavailable();
            const auto offer     = container->offer();
            require(!offer.supportsGraphics(), "a window was made without a display");
            require(!offer.unavailable.empty(), "no reason given");
            std::cout << "unavailable: " << offer.unavailable << '\n';
            return 0;
        }
        std::cerr << "usage: webkitgtk_surface "
                     "conformance|conformance-overlay|overlay|window-controls|no-resolution|change-monitor|change-screen|overlay-live|input-regression|input-"
                     "regression-"
                     "overlay|input-"
                     "regression-regions|"
                     "close|cpu-copy|"
                     "import-refused|import-"
                     "dmabuf|absent\n";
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
