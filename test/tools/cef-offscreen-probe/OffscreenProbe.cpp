// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — test tools
// Role: Probes what the pinned CEF hands to a windowless view: the paint callback, the shared image, its import and copy.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a measuring tool, not the contract of the UI texture; its observations are recorded in docs/CEF_OFFSCREEN.md

#ifdef __APPLE__
    #include "MetalImport.hpp"
#elifdef _WIN32
    #include "D3D11Import.hpp"
#else
    #include "VulkanImport.hpp"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cef_app.h"
#include "cef_client.h"
#include "cef_command_line.h"
#include "cef_render_handler.h"
#include "cef_task.h"
#include "cef_version.h"
#ifdef __APPLE__
    #include "wrapper/cef_library_loader.h"
    #include <mach-o/dyld.h>
#elifndef _WIN32
    #include <sys/stat.h>
#endif

namespace probe {

using Clock = std::chrono::steady_clock;

struct Options {
    bool                     gpu           = true;
    bool                     shared        = true;
    bool                     externalBegin = false;
    bool                     animated      = false;
    bool                     import        = true;
    bool                     flash         = false;  // the whole page changes colour at each frame: an image read too early has two
    int                      rate          = 60;
    int                      seconds       = 4;
    int                      width         = 800;
    int                      height        = 600;
    std::vector<std::string> switches;  // passed to Chromium, "name" or "name=value"
};

// The page is a grid of cells whose colour says where they are: a copy with a wrong tiling, stride or channel order does not
// pass, which one plain background would. The first row is left to the box that moves.
constexpr int             cell = 40;
inline std::array<int, 3> cellColour(int column, int row) {
    return {(column * 37 + 20) % 256, (row * 59 + 40) % 256, (column * 11 + row * 23 + 90) % 256};
}

inline std::string pageUrl(const int width, const int height, bool animated, bool flash) {
    if (flash)
        return "data:text/html,<html><body style='margin:0'><script>let n=0;for(let i=0;i<8;++i){const d=document.createElement('div');"
               "d.style.cssText='position:fixed;inset:0;backdrop-filter:blur(40px)';document.body.append(d)}function f(){n=n+1&255;"
               "document.body.style.background=`rgb(${n},${255-n},${n})`;requestAnimationFrame(f)}f()</script></body></html>";
    std::string html = "data:text/html,<html><body style='margin:0;overflow:hidden;background:black'>";
    for (int row = 1; row * cell < height; ++row)
        for (int column = 0; column * cell < width; ++column) {
            const auto colour = cellColour(column, row);
            html += "<div style='position:absolute;left:" + std::to_string(column * cell) + "px;top:" + std::to_string(row * cell)
                    + "px;width:" + std::to_string(cell) + "px;height:" + std::to_string(cell) + "px;background:rgb(" + std::to_string(colour[0]) + ","
                    + std::to_string(colour[1]) + "," + std::to_string(colour[2]) + ")'></div>";
        }
    if (animated)
        html += "<div id='b' style='width:30px;height:30px;background:white;position:absolute;top:5px'></div><script>let x=0;"
                "function f(){x=(x+4)&511;document.getElementById('b').style.left=x+'px';requestAnimationFrame(f)}f()</script>";
    return html + "</body></html>";
}

inline std::string rect(const cef_rect_t& value) {
    return std::to_string(value.x) + "," + std::to_string(value.y) + " " + std::to_string(value.width) + "x" + std::to_string(value.height);
}

class Probe : public CefClient, public CefRenderHandler, public CefLifeSpanHandler {
public:
    explicit Probe(Options settings) : options(std::move(settings)) { }

    CefRefPtr<CefRenderHandler> GetRenderHandler() override {
        return this;
    }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override {
        return this;
    }
    void GetViewRect(CefRefPtr<CefBrowser>, CefRect& area) override {
        area = CefRect(0, 0, options.width, options.height);
    }

    void OnPaint(CefRefPtr<CefBrowser>, PaintElementType, const RectList& dirty, const void* buffer, int width, int height) override {
        ++painted;
        note("OnPaint " + std::to_string(width) + "x" + std::to_string(height));
        countDirty(dirty, width, height);
        check("OnPaint", static_cast<const std::uint8_t*>(buffer), width, height, false);
    }

    void OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType, const RectList& dirty, const CefAcceleratedPaintInfo& info) override {
        const auto start = Clock::now();
        ++accelerated;
#ifdef __APPLE__
        const auto surface = static_cast<IOSurfaceRef>(info.shared_texture_io_surface);
        note("format " + std::to_string(info.format) + ", IOSurface " + (surface ? "" : "missing ")
             + (surface ? std::to_string(IOSurfaceGetWidth(surface)) + "x" + std::to_string(IOSurfaceGetHeight(surface)) + ", stride "
                              + std::to_string(IOSurfaceGetBytesPerRow(surface)) + ", pixel format " + hex(IOSurfaceGetPixelFormat(surface)) + ", planes "
                              + std::to_string(IOSurfaceGetPlaneCount(surface))
                        : std::string{})
             + ", coded " + std::to_string(info.extra.coded_size.width) + "x" + std::to_string(info.extra.coded_size.height) + ", visible "
             + rect(info.extra.visible_rect) + ", content " + rect(info.extra.content_rect));
        countDirty(dirty, info.extra.coded_size.width, info.extra.coded_size.height);
        if (!surface)
            return;
        ++resources[IOSurfaceGetID(surface)];
        ++fences[IOSurfaceIsInUse(surface) ? "in use at the callback" : "not in use at the callback"];
        if (!options.import)
            return;
        struct {
            int width, height;
        } const frame{static_cast<int>(IOSurfaceGetWidth(surface)), static_cast<int>(IOSurfaceGetHeight(surface))};
        // MTLPixelFormatRGBA8Unorm, MTLPixelFormatBGRA8Unorm.
        const auto copied = importer.copy(surface, info.format == CEF_COLOR_TYPE_RGBA_8888 ? 70UL : 80UL);
#elifdef _WIN32
        const auto shared  = static_cast<HANDLE>(info.shared_texture_handle);
        const auto texture = importer.describe(shared);
        note("format " + std::to_string(info.format) + ", "
             + (texture ? "D3D11 texture " + std::to_string(texture->width) + "x" + std::to_string(texture->height) + ", DXGI format "
                              + std::to_string(texture->format) + ", misc flags " + hex(texture->misc) + ", bind flags " + hex(texture->bind)
                              + (texture->keyedMutex ? ", keyed mutex" : ", no keyed mutex") + ", adapter " + texture->adapterName
                        : texture.error())
             + ", coded " + std::to_string(info.extra.coded_size.width) + "x" + std::to_string(info.extra.coded_size.height) + ", visible "
             + rect(info.extra.visible_rect) + ", content " + rect(info.extra.content_rect));
        countDirty(dirty, info.extra.coded_size.width, info.extra.coded_size.height);
        ++resources[reinterpret_cast<std::uintptr_t>(shared)];
        if (!options.import)
            return;
        if (!texture) {
            ++refusals[texture.error()];
            return;
        }
        struct {
            int width, height;
        } const frame{static_cast<int>(texture->width), static_cast<int>(texture->height)};
        const auto copied = importer.copy(shared, *texture);
#else
        std::string description = "format " + std::to_string(info.format) + ", modifier " + hex(info.modifier) + ", planes " + std::to_string(info.plane_count)
                                  + ", coded " + std::to_string(info.extra.coded_size.width) + "x" + std::to_string(info.extra.coded_size.height) + ", visible "
                                  + rect(info.extra.visible_rect) + ", content " + rect(info.extra.content_rect);
        std::vector<Plane> planes;
        for (int i = 0; i < info.plane_count && i < kAcceleratedPaintMaxPlanes; ++i) {
            const auto& plane = info.planes[i];
            description += "; plane " + std::to_string(i) + " stride " + std::to_string(plane.stride) + " offset " + std::to_string(plane.offset) + " size "
                           + std::to_string(plane.size);
            planes.push_back({plane.fd, plane.stride, plane.offset, plane.size});
        }
        note(description);
        countDirty(dirty, info.extra.coded_size.width, info.extra.coded_size.height);
        if (planes.empty())
            return;
        // The same dma-buf keeps its inode across fds: how many distinct resources the pool hands out.
        struct stat status{};
        if (fstat(planes.front().fd, &status) == 0)
            ++resources[status.st_ino];
        fds.insert(planes.front().fd);
        const auto written = awaitWriteFence(planes.front().fd);
        ++fences[written.state];
        if (!options.import)
            return;
        if (!written.ready) {
            ++refusals[written.state];
            return;
        }
        const Frame frame{info.extra.coded_size.width, info.extra.coded_size.height, info.format, info.modifier, planes};
        const auto  copied = importer.copy(frame);
#endif
        if (!copied) {
            ++refusals[copied.error()];
            return;
        }
        ++imported;
        check("import", copied->data(), frame.width, frame.height, info.format == CEF_COLOR_TYPE_RGBA_8888);
        const auto spent = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        totalMs         += spent;
        worstMs          = std::max(worstMs, spent);
    }

    void OnAfterCreated(CefRefPtr<CefBrowser> created) override {
        browser = created;
        browser->GetHost()->WasResized();
    }
    void OnBeforeClose(CefRefPtr<CefBrowser>) override {
        browser = nullptr;
        CefQuitMessageLoop();
    }

    void beginFrame();
    void finish() {
        done = true;
        if (browser)
            browser->GetHost()->CloseBrowser(true);
        else
            CefQuitMessageLoop();
    }

    void report() const {
        std::cout << "callbacks: OnAcceleratedPaint " << accelerated << ", OnPaint " << painted << ", begin frames sent " << beginFrames << " in "
                  << options.seconds << " s\n";
        for (const auto& [text, count] : seen)
            std::cout << "  " << count << " x " << text << '\n';
        std::cout << "dirty rectangles: " << partial << " partial, " << full << " full frame\n";
        if (accelerated > 0) {
#ifdef _WIN32
            // Nothing names the texture behind a handle: the pool is not observable from here.
            std::cout << "resources: " << resources.size() << " distinct handle value(s)\n";
#else
            std::cout << "resources: " << resources.size() << " distinct resource(s), " << fds.size() << " distinct fd number(s)\n";
#endif
            for (const auto& [text, count] : fences)
                std::cout << "  " << count << " x " << text << '\n';
            std::cout << "import: " << imported << " copied";
            if (imported > 0)
                std::cout << ", mean " << totalMs / imported << " ms, worst " << worstMs << " ms (import, copy, wait, check)";
            std::cout << "; device " << importer.device() << '\n';
            for (const auto& [text, count] : refusals)
                std::cout << "  " << count << " x refused: " << text << '\n';
        }
        for (const auto& [text, count] : pixels)
            std::cout << "pixels: " << count << " x " << text << '\n';
        if (options.flash)
            std::cout << "colours seen: " << colours.size() << '\n';
    }

    bool                  done        = false;
    int                   beginFrames = 0;
    Options               options;
    CefRefPtr<CefBrowser> browser;

private:
    static std::string hex(std::uint64_t value) {
        char text[19];
        std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(value));
        return text;
    }
    void note(const std::string& text) {
        ++seen[text];
    }
    void countDirty(const RectList& dirty, int width, int height) {
        const bool whole = dirty.size() == 1 && dirty[0].width >= width && dirty[0].height >= height;
        ++(whole ? full : partial);
    }
    // Every cell's centre holds its own colour: the copy is CEF's image, in the right layout.
    void check(const char* path, const std::uint8_t* pixels4, int width, int height, bool rgba) {
        if (options.flash) {  // one frame is one colour, from the first pixel to the last
            bool one = true;
            for (std::size_t at = 0, count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4; one && at < count; at += 4)
                one = std::equal(pixels4, pixels4 + 4, pixels4 + at);
            ++pixels[std::string(path) + (one ? ": one colour" : ": two frames in one image")];
            // The colour counts the frames: an image older than the one before was read before CEF had drawn the new one.
            const int shown = rgba ? pixels4[0] : pixels4[2];
            if (one && lastCount >= 0)
                ++pixels[std::string(path)
                         + (((shown - lastCount) & 255) < 128 && shown != lastCount ? ": newer than the one before" : ": not newer than the one before")];
            if (one)
                lastCount = shown;
            colours.insert(shown);
            return;
        }
        int wrong = 0, sampled = 0;
        for (int row = 1; row * cell + cell / 2 < std::min(height, options.height); ++row)
            for (int column = 0; column * cell + cell / 2 < std::min(width, options.width); ++column) {
                const auto* pixel  = pixels4 + (static_cast<std::size_t>(row * cell + cell / 2) * width + column * cell + cell / 2) * 4;
                const auto  colour = cellColour(column, row);
                const int   red    = rgba ? pixel[0] : pixel[2];
                const int   blue   = rgba ? pixel[2] : pixel[0];
                ++sampled;
                if (std::abs(red - colour[0]) > 2 || std::abs(pixel[1] - colour[1]) > 2 || std::abs(blue - colour[2]) > 2)
                    ++wrong;
            }
        ++pixels[std::string(path) + ": "
                 + (wrong == 0 ? "all " + std::to_string(sampled) + " cells have their colour"
                               : std::to_string(wrong) + " of " + std::to_string(sampled) + " cells have another colour")];
    }

    Clock::time_point firstBegin{};
    std::uint64_t     ticks = 0;
#ifdef __APPLE__
    MetalImport importer;
#elifdef _WIN32
    D3D11Import importer;
#else
    VulkanImport importer;
#endif
    int                          accelerated = 0, painted = 0, imported = 0, partial = 0, full = 0;
    double                       totalMs = 0, worstMs = 0;
    std::map<std::string, int>   seen, fences, refusals, pixels;
    std::map<std::uint64_t, int> resources;
    std::set<int>                fds, colours;
    int                          lastCount = -1;

    IMPLEMENT_REFCOUNTING(Probe);
};

class Task : public CefTask {
public:
    explicit Task(std::function<void()> work) : function(std::move(work)) { }
    void Execute() override {
        function();
    }

private:
    std::function<void()> function;
    IMPLEMENT_REFCOUNTING(Task);
};

// Each request is due at start + n / rate: a period rounded to whole milliseconds would drift (6 ms is 167 Hz, not 144).
void Probe::beginFrame() {
    if (done)
        return;
    if (browser) {
        browser->GetHost()->SendExternalBeginFrame();
        ++beginFrames;
    }
    if (firstBegin == Clock::time_point{})
        firstBegin = Clock::now();
    const auto due = firstBegin + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(++ticks) / options.rate));
    const auto in  = std::chrono::ceil<std::chrono::milliseconds>(due - Clock::now()).count();
    CefPostDelayedTask(TID_UI,
                       new Task([self = CefRefPtr<Probe>(this)] {
                           self->beginFrame();
                       }),
                       std::max<std::int64_t>(in, 0));
}

class App : public CefApp {
public:
    explicit App(Options settings) : options(std::move(settings)) { }
    void OnBeforeCommandLineProcessing(const CefString& process, CefRefPtr<CefCommandLine> line) override {
        if (!process.empty())
            return;  // the browser process passes its switches on
        line->AppendSwitch("use-mock-keychain");
        line->AppendSwitch("no-sandbox");
        line->AppendSwitchWithValue("password-store", "basic");
        if (!options.gpu) {
            line->AppendSwitch("disable-gpu");
            line->AppendSwitch("disable-gpu-compositing");
        }
        for (const auto& value : options.switches) {
            const auto equal = value.find('=');
            if (equal == std::string::npos)
                line->AppendSwitch(value);
            else
                line->AppendSwitchWithValue(value.substr(0, equal), value.substr(equal + 1));
        }
    }

private:
    Options options;
    IMPLEMENT_REFCOUNTING(App);
};

inline bool parse(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        const auto             value    = [&](std::string_view name) -> std::optional<std::string> {
            if (argument.starts_with(name) && argument.size() > name.size() && argument[name.size()] == '=')
                return std::string(argument.substr(name.size() + 1));
            return std::nullopt;
        };
        if (argument == "--software")
            options.gpu = false;
        else if (argument == "--no-shared-texture")
            options.shared = false;
        else if (argument == "--external-begin-frame")
            options.externalBegin = true;
        else if (argument == "--animated")
            options.animated = true;
        else if (argument == "--flash")
            options.flash = true;
        else if (argument == "--no-import")
            options.import = false;
        else if (const auto rate = value("--rate"))
            options.rate = std::atoi(rate->c_str());
        else if (const auto seconds = value("--seconds"))
            options.seconds = std::atoi(seconds->c_str());
        else if (const auto width = value("--width"))
            options.width = std::atoi(width->c_str());
        else if (const auto height = value("--height"))
            options.height = std::atoi(height->c_str());
        else if (const auto passed = value("--switch"))
            options.switches.push_back(*passed);
        else
            return false;
    }
    return options.rate > 0 && options.rate <= 1000 && options.seconds > 0 && options.width > 0 && options.height > 0;
}

}  // namespace probe

int main(int argc, char** argv) {
#ifdef __APPLE__
    // The subprocesses are this executable started again, which finds the framework of the bundle from the same place.
    CefScopedLibraryLoader library;
    if (!library.LoadInMain()) {
        std::cerr << "the CEF framework is not in the bundle\n";
        return 1;
    }
#endif
#ifdef _WIN32
    CefMainArgs arguments(GetModuleHandleW(nullptr));
#else
    CefMainArgs arguments(argc, argv);
#endif
    // A subprocess of CEF leaves here, before the probe's own options are read.
    if (const int code = CefExecuteProcess(arguments, nullptr, nullptr); code >= 0)
        return code;
    probe::Options options;
    if (!probe::parse(argc, argv, options)) {
        std::cerr << "Usage: WebFrontCefOffscreenProbe [--software] [--no-shared-texture] [--external-begin-frame] [--animated]\n"
                     "       [--flash] [--no-import] [--rate=N] [--seconds=N] [--width=N] [--height=N] [--switch=name[=value]]...\n";
        return 2;
    }

    CefSettings settings;
    settings.no_sandbox                   = true;
    settings.windowless_rendering_enabled = true;
    settings.log_severity                 = LOGSEVERITY_ERROR;
#ifdef _WIN32
    const auto      profile = std::filesystem::temp_directory_path() / ("webfront-probe-" + std::to_string(GetCurrentProcessId()));
    std::error_code created;
    if (!std::filesystem::create_directory(profile, created)) {
        std::cerr << "no temporary profile\n";
        return 1;
    }
    CefString(&settings.root_cache_path) = profile.wstring();
#else
    std::string profile = (std::filesystem::temp_directory_path() / "webfront-probe-XXXXXX").string();
    if (!mkdtemp(profile.data())) {
        std::cerr << "no temporary profile\n";
        return 1;
    }
    CefString(&settings.root_cache_path) = profile;
#endif
#ifdef __APPLE__
    probe::makeApplication();
    std::string   executable(4096, '\0');
    std::uint32_t length = 4096;
    _NSGetExecutablePath(executable.data(), &length);
    CefString(&settings.browser_subprocess_path) = std::filesystem::canonical(executable.c_str()).string();
#endif
    if (!CefInitialize(arguments, settings, new probe::App(options), nullptr)) {
        std::cerr << "CefInitialize failed\n";
        return 1;
    }
    std::cout << "CEF " << CEF_VERSION << ", " << (options.gpu ? "GPU" : "--disable-gpu") << ", shared texture " << (options.shared ? "asked" : "not asked")
              << ", " << (options.externalBegin ? "external" : "internal") << " begin frames at " << options.rate << " Hz, "
              << (options.animated ? "animated" : "static") << " page\n";
    for (const auto& value : options.switches)
        std::cout << "switch --" << value << '\n';

    CefRefPtr<probe::Probe> client = new probe::Probe(options);
    CefWindowInfo           window;
    window.SetAsWindowless(kNullWindowHandle);
    window.shared_texture_enabled       = options.shared;
    window.external_begin_frame_enabled = options.externalBegin;
    CefBrowserSettings browserSettings;
    browserSettings.windowless_frame_rate = options.rate;
    const bool opened                     = CefBrowserHost::CreateBrowser(window,
                                                                          client,
                                                                          probe::pageUrl(options.width, options.height, options.animated, options.flash),
                                                                          browserSettings,
                                                                          nullptr,
                                                                          nullptr);
    if (opened) {
        if (options.externalBegin)
            client->beginFrame();
        CefPostDelayedTask(TID_UI,
                           new probe::Task([client] {
                               client->finish();
                           }),
                           options.seconds * 1000);
        CefRunMessageLoop();
        client->report();
    } else
        std::cerr << "CreateBrowser failed\n";
    client = nullptr;
    CefShutdown();
    std::error_code ignored;
    std::filesystem::remove_all(profile, ignored);
    return opened ? 0 : 1;
}
