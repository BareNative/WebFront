// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/web
// Role: End-to-end measurement of the ways to send images from the host to the page (#769).
// Thread: thread-safe | Alloc: unrestricted
// LLM: manual benchmark; fails on a wrong run, never on a timing

// The host produces RGBA frames, sends them by one of several tracks, and the page draws each one and acknowledges it:
// latency is the time from the start of a frame's preparation to the reception of its acknowledgement, read on the host's
// clock only. At most `window` frames are unacknowledged; a tick of the source that finds the window full is a skipped
// frame. See docs/IMAGE_STREAMS.md.
//   image_stream_bench <page directory> [<report.json>] [--seconds N]
//   image_stream_bench --dump-frames <directory>     (the frames, for image-stream/host-encoders.sh)

#include "../driver/TestFrontend.hpp"
#include "ImageStreamPacing.hpp"
#include "ImageStreamReport.hpp"
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef WEBFRONT_BENCH_JPEG
// clang-format off
#include <cstdio>
#include <jpeglib.h>
// clang-format on
#endif

#ifdef _WIN32
    #include <tlhelp32.h>
    #include <windows.h>
#else
    #include <sys/resource.h>
    #include <unistd.h>
#endif

#ifdef WEBFRONT_BENCH_SHM
    #include <dlfcn.h>
    #include <fcntl.h>
    #include <sys/mman.h>
#endif

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr int      poolSize    = 16;
constexpr unsigned sharedSlots = 3;  // more than the window, so the slot being read is never rewritten

/// Gradients, a moving checkerboard and a few bits of noise in every channel: neither the best nor the worst case of a codec.
std::vector<std::uint8_t> makeFrame(int width, int height, int index) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    std::uint32_t             seed = 1u + static_cast<std::uint32_t>(index) * 2654435761u;
    std::size_t               at   = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x, at += 4) {
            seed           ^= seed << 13;
            seed           ^= seed >> 17;
            seed           ^= seed << 5;
            const int check = (((x + index * 4) >> 5) + (y >> 5)) & 1;
            pixels[at]      = static_cast<std::uint8_t>(static_cast<std::uint32_t>(x * 248 / width) + (seed & 7u));
            pixels[at + 1]  = static_cast<std::uint8_t>((check ? 220u : 30u) + ((seed >> 3) & 7u));
            pixels[at + 2]  = static_cast<std::uint8_t>(static_cast<std::uint32_t>(y * 248 / height) + ((seed >> 6) & 7u));
            pixels[at + 3]  = 255;
        }
    return pixels;
}

#ifdef WEBFRONT_BENCH_JPEG
constexpr bool hostEncodes = true;

std::vector<std::uint8_t> encodeJpeg(const std::vector<std::uint8_t>& rgba, int width, int height) {
    jpeg_compress_struct info{};
    jpeg_error_mgr       errors{};
    info.err = jpeg_std_error(&errors);  // the default handler ends the process: acceptable for a benchmark
    jpeg_create_compress(&info);
    unsigned char* output = nullptr;
    unsigned long  size   = 0;
    jpeg_mem_dest(&info, &output, &size);
    info.image_width  = static_cast<JDIMENSION>(width);
    info.image_height = static_cast<JDIMENSION>(height);
    #ifdef JCS_EXTENSIONS
    info.input_components = 4;
    info.in_color_space   = JCS_EXT_RGBA;
    #else
    info.input_components = 3;
    info.in_color_space   = JCS_RGB;
    std::vector<std::uint8_t> row(static_cast<std::size_t>(width) * 3);
    #endif
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, 85, TRUE);
    jpeg_start_compress(&info, TRUE);
    while (info.next_scanline < info.image_height) {
        const auto* source = rgba.data() + static_cast<std::size_t>(info.next_scanline) * static_cast<std::size_t>(width) * 4;
    #ifdef JCS_EXTENSIONS
        auto* line = const_cast<JSAMPROW>(source);
    #else
        for (int x = 0; x < width; ++x)
            std::memcpy(row.data() + 3 * x, source + 4 * x, 3);
        auto* line = row.data();
    #endif
        jpeg_write_scanlines(&info, &line, 1);
    }
    jpeg_finish_compress(&info);
    std::vector<std::uint8_t> result(output, output + size);
    jpeg_destroy_compress(&info);
    std::free(output);
    return result;
}
#else
constexpr bool            hostEncodes = false;
std::vector<std::uint8_t> encodeJpeg(const std::vector<std::uint8_t>&, int, int) {
    return {};
}
#endif

/// CPU seconds consumed so far by this process (host) and by its descendants (the engine's own processes), when known.
struct CpuTimes {
    double                host = 0;
    std::optional<double> engine;
};

#ifdef _WIN32
double processSeconds(HANDLE process) {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    const auto seconds = [](const FILETIME& time) {
        return static_cast<double>((static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 1e-7;
    };
    return seconds(kernel) + seconds(user);
}

CpuTimes cpuTimes() {
    CpuTimes     times{.host = processSeconds(GetCurrentProcess()), .engine = std::nullopt};
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return times;
    std::multimap<DWORD, DWORD> children;
    PROCESSENTRY32              entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32First(snapshot, &entry); more; more = Process32Next(snapshot, &entry))
        children.emplace(entry.th32ParentProcessID, entry.th32ProcessID);
    CloseHandle(snapshot);
    std::vector<DWORD> pending{GetCurrentProcessId()};
    for (std::size_t i = 0; i < pending.size() && pending.size() < 1000; ++i) {
        const auto [first, last] = children.equal_range(pending[i]);
        for (auto child = first; child != last; ++child) {
            if (std::ranges::find(pending, child->second) != pending.end())
                continue;
            pending.push_back(child->second);
            if (const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, child->second)) {
                times.engine = times.engine.value_or(0) + processSeconds(process);
                CloseHandle(process);
            }
        }
    }
    return times;
}
#else
CpuTimes cpuTimes() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const auto seconds = [](const timeval& time) {
        return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_usec) * 1e-6;
    };
    CpuTimes times{.host = seconds(usage.ru_utime) + seconds(usage.ru_stime), .engine = std::nullopt};
    #ifdef __linux__
    // pid -> (parent, utime + stime in ticks)
    std::map<long, std::pair<long, double>> processes;
    std::error_code                         error;
    for (const auto& item : std::filesystem::directory_iterator("/proc", error)) {
        const auto name = item.path().filename().string();
        if (name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        std::ifstream stat(item.path() / "stat");
        std::string   line;
        std::getline(stat, line);
        const auto afterName = line.rfind(')');
        if (afterName == std::string::npos)
            continue;
        std::istringstream fields(line.substr(afterName + 1));
        std::string        state, skipped;
        long               parent = 0;
        double             user = 0, system = 0;
        fields >> state >> parent;
        for (int i = 0; i < 9; ++i)
            fields >> skipped;
        fields >> user >> system;
        processes[std::stol(name)] = {parent, user + system};
    }
    const auto ticks = static_cast<double>(sysconf(_SC_CLK_TCK));
    const long self  = getpid();
    for (const auto& [pid, process] : processes) {
        long parent = process.first;
        for (int depth = 0; depth < 16 && parent > 1; ++depth) {
            if (parent == self) {
                times.engine = times.engine.value_or(0) + process.second / ticks;
                break;
            }
            const auto up = processes.find(parent);
            parent        = up == processes.end() ? 0 : up->second.first;
        }
    }
    #endif  // on macOS the web content processes are launched by the system, not by this process: not measured
    return times;
}
#endif

#ifdef WEBFRONT_BENCH_SHM
/// A POSIX shared memory object the web process extension maps (test/web/ImageStreamWebExtension.cpp).
struct SharedFrames {
    static constexpr std::size_t slotSize = 1920 * 1080 * 4;
    std::string                  name     = "/webfront-image-bench-" + std::to_string(getpid());
    std::uint8_t*                data     = nullptr;

    SharedFrames() {
        const int fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd < 0)
            throw std::runtime_error("cannot create the shared memory object");
        void* mapped = MAP_FAILED;
        if (ftruncate(fd, static_cast<off_t>(slotSize * sharedSlots)) == 0)
            mapped = mmap(nullptr, slotSize * sharedSlots, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (mapped == MAP_FAILED) {
            shm_unlink(name.c_str());  // the destructor does not run
            throw std::runtime_error("cannot map the shared memory object");
        }
        data = static_cast<std::uint8_t*>(mapped);
    }
    SharedFrames(const SharedFrames&)            = delete;
    SharedFrames& operator=(const SharedFrames&) = delete;
    ~SharedFrames() {
        munmap(data, slotSize * sharedSlots);
        shm_unlink(name.c_str());
    }
};
SharedFrames* sharedFrames = nullptr;
#endif

/// One measured case: a track, a size and a source rate. Shared between the producer, the route and the callbacks.
struct Run {
    std::string track;
    int         width = 0, height = 0, fps = 0, window = 2;

    std::mutex                                                   mutex;
    std::condition_variable                                      changed;
    bool                                                         stopping = false;
    std::string                                                  producerError;  // set: the case reports it instead of figures
    std::vector<std::vector<std::uint8_t>>                       pool, encoded;  // raw frames; their JPEG when the page supplied it
    std::map<std::uint32_t, Clock::time_point>                   inFlight;
    std::deque<std::shared_ptr<const std::vector<std::uint8_t>>> mailbox;        // the route's next frames, each with its header
    std::uint32_t                                                sequence = 0;
    // Counted after the warm-up.
    bool                measuring = false;
    std::uint64_t       delivered = 0, skipped = 0, bytes = 0, prepared = 0;
    double              encodeMs = 0, pageMs = 0;
    std::vector<double> latencies;
};

std::string number(std::optional<double> value) {
    if (!value)
        return "null";
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", *value);
    return buffer;
}

#ifdef WEBFRONT_BENCH_SHM
namespace gtk = webfront::frontend::detail::webkitgtk;

// The WebKitGTK window of the adapter, with the web process extension that exposes the shared memory to the page: the
// extension directory is given to the view's context before the first navigation.
struct BenchmarkFrontend : webfront::frontend::EmbeddedFrontend<BenchmarkFrontend> {
    static constexpr bool             requiresMainThread = true;
    static constexpr bool             secondaryWindows   = false;
    static constexpr bool             compiled           = true;
    static constexpr std::string_view name               = "WebKitGTKFrontend";
    static constexpr std::string_view enable             = "";
    using Options                                        = webfront::frontend::ViewOptions;
    using Host                                           = webfront::frontend::WebKitGTKHost;

    static void initializeNative() {
        gtk::initialize();
    }
    static void openNative(std::string_view address, std::string_view port, std::string_view page, const Options& options) {
        auto open      = gtk::openOptionsOf(options);
        open.configure = [](gtk::Session& session) {
            void* module       = dlopen("libwebkitgtk-6.0.so.4", RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
            auto* getContext   = module ? reinterpret_cast<void* (*)(void*)>(dlsym(module, "webkit_web_view_get_context")) : nullptr;
            auto* setDirectory = module
                                     ? reinterpret_cast<void (*)(void*, const char*)>(dlsym(module, "webkit_web_context_set_web_process_extensions_directory"))
                                     : nullptr;
            if (!getContext || !setDirectory)
                throw std::runtime_error("WebKitGTK: no web process extension entry points");
            setDirectory(getContext(session.view), WEBFRONT_BENCH_EXTENSION_DIRECTORY);
        };
        gtk::open(address, port, page, open, gtk::SandboxMode::development);
    }
    static void closeNative(const webfront::frontend::NativeWindowHandle& window) {
        webfront::frontend::WebKitGTKFrontend::closeNative(window);
    }
};
using BenchFrontend = BenchmarkFrontend;
#else
using BenchFrontend = webfront::testdriver::TestFrontend<WEBFRONT_TEST_FRONTEND>;
#endif

using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, BenchFrontend>;

/// The callbacks, the route and the producer of the page's cases. It outlives the application whose callbacks refer to it;
/// ProducerShutdown ends the work that uses the application while that one is still alive.
class Bench {
    int                   seconds;
    std::mutex            runMutex;
    std::shared_ptr<Run>  run;
    std::thread           producer;
    std::filesystem::path reportPath;

    std::shared_ptr<Run> current() {
        std::scoped_lock lock(runMutex);
        return run;
    }

    static void produce(std::shared_ptr<Run> state, App::UI ui) {
        const auto                       period = std::chrono::nanoseconds(state->fps > 0 ? 1'000'000'000 / state->fps : 0);
        image_stream_bench::Pacer<Clock> pacer(Clock::now(), period);
        const bool                       jpeg  = state->track.starts_with("jpeg");
        const bool                       route = state->track.ends_with("route");
        for (;;) {
            {
                std::unique_lock lock(state->mutex);
                const auto       free = [&] {
                    return state->stopping || static_cast<int>(state->inFlight.size()) < state->window;
                };
                if (state->fps > 0) {
                    // Ticks that went by while the previous frame was prepared are skipped, not caught up.
                    const auto missed = pacer.advance(Clock::now());
                    if (state->measuring)
                        state->skipped += missed;
                    state->changed.wait_until(lock, pacer.tick(), [&] {
                        return state->stopping;
                    });
                    if (!state->stopping && !free()) {
                        if (state->measuring)
                            ++state->skipped;
                        continue;
                    }
                } else
                    state->changed.wait(lock, free);
                if (state->stopping)
                    return;
            }
            const auto                start    = Clock::now();
            const std::uint32_t       sequence = ++state->sequence;
            const auto&               raw      = state->pool[sequence % state->pool.size()];
            std::vector<std::uint8_t> compressed;
            double                    encodeMs = 0;
            if (jpeg && hostEncodes) {
                compressed = encodeJpeg(raw, state->width, state->height);
                encodeMs   = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            } else if (jpeg)
                compressed = state->encoded[sequence % state->encoded.size()];
            const auto& payload = jpeg ? compressed : raw;
            {
                std::scoped_lock lock(state->mutex);
                state->inFlight.emplace(sequence, start);
                if (state->measuring) {
                    ++state->prepared;
                    state->bytes    += payload.size();
                    state->encodeMs += encodeMs;
                }
            }
            try {
                if (route) {
                    auto       frame  = std::make_shared<std::vector<std::uint8_t>>(8 + payload.size());
                    const auto length = static_cast<std::uint32_t>(payload.size());
                    for (int i = 0; i < 4; ++i) {  // little endian, as the page reads it
                        (*frame)[static_cast<std::size_t>(i)]     = static_cast<std::uint8_t>(length >> (8 * i));
                        (*frame)[static_cast<std::size_t>(i + 4)] = static_cast<std::uint8_t>(sequence >> (8 * i));
                    }
                    std::memcpy(frame->data() + 8, payload.data(), payload.size());
                    std::scoped_lock lock(state->mutex);
                    state->mailbox.push_back(std::move(frame));  // at most `window` of them
                    state->changed.notify_all();
                }
#ifdef WEBFRONT_BENCH_SHM
                else if (state->track == "raw-shared") {
                    const auto slot = sequence % sharedSlots;
                    std::memcpy(sharedFrames->data + slot * SharedFrames::slotSize, payload.data(), payload.size());
                    ui.jsFunction("bench.shared")(sequence, slot, static_cast<std::uint32_t>(payload.size()));
                }
#endif
                else
                    ui.jsFunction("bench.frame")(sequence, payload);
            } catch (const std::exception& error) {
                std::cerr << "image stream bench: " << error.what() << '\n';
                std::scoped_lock lock(state->mutex);
                state->producerError = error.what();
                return;
            }
        }
    }

public:
    /// Asks the producer and the route's body to end, without waiting. Thread-safe.
    void signalStop() {
        if (const auto state = current()) {
            std::scoped_lock lock(state->mutex);
            state->stopping = true;
            state->changed.notify_all();
        }
    }

    /// signalStop(), then joins the producer. On the server thread, or once the server has stopped.
    void stopProducer() {
        signalStop();
        if (producer.joinable())
            producer.join();
    }

private:
    /// The streamed route: the response ends with the case. The body callback runs on a route worker, which it holds.
    webfront::http::RouteReply frames() {
        webfront::http::RouteReply reply;
        reply.headers.emplace_back("Content-Type", "application/octet-stream");
        reply.headers.emplace_back("Cache-Control", "no-store");
        reply.body = [state = current(), frame = std::shared_ptr<const std::vector<std::uint8_t>>{}, offset = std::size_t{0}](
                         std::span<char> chunk) mutable -> std::size_t {
            if (!state)
                return 0;
            if (!frame || offset == frame->size()) {
                std::unique_lock lock(state->mutex);
                state->changed.wait_for(lock, std::chrono::seconds(5), [&] {
                    return state->stopping || !state->mailbox.empty();
                });
                if (state->stopping || state->mailbox.empty())
                    return 0;
                frame = std::move(state->mailbox.front());
                state->mailbox.pop_front();
                offset = 0;
            }
            const auto count = (std::min)(chunk.size(), frame->size() - offset);
            std::memcpy(chunk.data(), frame->data() + offset, count);
            offset += count;
            return count;
        };
        return reply;
    }

public:
    std::string failure = "the benchmark page closed without a report";  // empty: reported

    Bench(int duration, std::filesystem::path path) : seconds(duration), reportPath(std::move(path)) { }

    /// Registers the route and the callbacks. The route is the caller's, to remove before the application is destroyed.
    [[nodiscard]] webfront::http::RouteTable::Registration attach(App& app) {
        auto route = app.addRoute("/frames/", [this](const webfront::http::RouteRequest&) {
            return frames();
        });
        app.cppFunction("benchProgress", [](const std::string& text) {
            std::cout << "image stream bench: " << text << std::endl;
        });
        app.cppFunction("benchConfig", [this] {
            std::string tracks = "raw-bridge,raw-route,jpeg-bridge,jpeg-route";
#ifdef WEBFRONT_BENCH_SHM
            tracks += ",raw-shared";
#endif
            return std::string("{\"seconds\":") + std::to_string(seconds) + ",\"hostEncodes\":" + (hostEncodes ? "true" : "false")
                   + ",\"cores\":" + std::to_string(std::thread::hardware_concurrency()) + ",\"tracks\":\"" + tracks + "\"}";
        });
        app.cppFunction("benchPrepare", [this](std::string track, int width, int height, int fps) {
            stopProducer();
            auto state    = std::make_shared<Run>();
            state->track  = std::move(track);
            state->width  = width;
            state->height = height;
            state->fps    = fps;
            for (int i = 0; i < poolSize; ++i)
                state->pool.push_back(makeFrame(width, height, i));
            std::scoped_lock lock(runMutex);
            run = std::move(state);
        });
        // Without a JPEG library in the host, the page encodes the pool once: its JPEG tracks then have no encoding cost.
        app.cppFunction("benchFrame", [this](int index) {
            return current()->pool.at(static_cast<std::size_t>(index));
        });
        app.cppFunction("benchEncoded", [this](const std::vector<std::uint8_t>& jpeg) {
            current()->encoded.push_back(jpeg);
        });
        app.cppFunction("benchStart", [this](App::UI ui) {
            producer = std::thread(produce, current(), ui);
        });
        app.cppFunction("benchDrawn", [this](std::uint32_t sequence, double pageMs) {
            const auto       state = current();
            std::scoped_lock lock(state->mutex);
            const auto       sent = state->inFlight.find(sequence);
            if (sent == state->inFlight.end())
                return;
            if (state->measuring) {
                ++state->delivered;
                state->pageMs += pageMs;
                state->latencies.push_back(std::chrono::duration<double, std::milli>(Clock::now() - sent->second).count());
            }
            state->inFlight.erase(sent);
            state->changed.notify_all();
        });
        // Runs the measured window after one second of warm-up and returns its figures as JSON.
        app.cppFunction("benchMeasure", [this, &app]() -> webfront::ResultTask<std::string> {
            const auto state = current();
            co_await app.resumeAfter(std::chrono::seconds(1));
            const auto before = cpuTimes();
            const auto start  = Clock::now();
            {
                std::scoped_lock lock(state->mutex);
                state->measuring = true;
            }
            co_await app.resumeAfter(std::chrono::seconds(seconds));
            const auto  after = cpuTimes();
            const auto  wall  = std::chrono::duration<double>(Clock::now() - start).count();
            std::string json;
            {
                std::scoped_lock lock(state->mutex);
                state->measuring = false;
                auto& all        = state->latencies;
                std::ranges::sort(all);
                const auto percentile = [&](double p) -> std::optional<double> {
                    if (all.empty())
                        return std::nullopt;
                    return all[static_cast<std::size_t>(p * static_cast<double>(all.size() - 1))];
                };
                const auto mean = [](double total, std::uint64_t count) -> std::optional<double> {
                    return count ? std::optional(total / static_cast<double>(count)) : std::nullopt;
                };
                json = "{\"fps\":" + number(static_cast<double>(state->delivered) / wall)
                       + ",\"skippedPerSecond\":" + number(static_cast<double>(state->skipped) / wall) + ",\"latencyMs50\":" + number(percentile(0.5))
                       + ",\"latencyMs95\":" + number(percentile(0.95)) + ",\"frameBytes\":" + number(mean(static_cast<double>(state->bytes), state->prepared))
                       + ",\"encodeMs\":" + number(hostEncodes && state->track.starts_with("jpeg") ? mean(state->encodeMs, state->prepared) : std::nullopt)
                       + ",\"pageMs\":" + number(mean(state->pageMs, state->delivered)) + ",\"hostCpu\":" + number((after.host - before.host) / wall)
                       + ",\"engineCpu\":" + number(after.engine && before.engine ? std::optional((*after.engine - *before.engine) / wall) : std::nullopt)
                       + "}";
            }
            stopProducer();
            // Read once the producer is joined: the figures of a case that stopped sending would mislead.
            if (!state->producerError.empty())
                throw std::runtime_error("the host stopped sending: " + state->producerError);
            co_return json;
        });
        app.cppFunction("benchReport", [this, &app](const std::string& json) {
            std::cout << "IMAGE-STREAMS " << json << std::endl;
            try {
                if (!reportPath.empty())
                    image_stream_bench::writeReport(reportPath, json);
                failure.clear();
            } catch (const std::exception& error) {
                failure = error.what();
            }
            app.requestClose();
        });
        // A page that cannot go on says so, instead of leaving its window open for ever.
        app.cppFunction("benchFailed", [this, &app](const std::string& message) {
            failure = "the benchmark page failed: " + message;
            app.requestClose();
        });
        return route;
    }

    Bench(const Bench&)            = delete;
    Bench& operator=(const Bench&) = delete;
    ~Bench() {
        stopProducer();
    }
};

/// Ends, while the application is alive, what refers to it or to the bench: the producer is told to stop, the server is
/// stopped and its tasks drained, then the producer is joined (a callback may have started another until then).
struct ProducerShutdown {
    App&   app;
    Bench& bench;

    ProducerShutdown(App& application, Bench& measured) : app(application), bench(measured) { }
    ProducerShutdown(const ProducerShutdown&)            = delete;
    ProducerShutdown& operator=(const ProducerShutdown&) = delete;
    ~ProducerShutdown() {
        bench.signalStop();
        try {
            app.shutdown();
        } catch (const std::exception& error) {
            std::cerr << "image stream bench: " << error.what() << '\n';  // the application's destructor drains again
        }
        bench.stopProducer();
    }
};

void dumpFrames(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    for (const auto& [width, height] : {
             std::pair{ 960,  720},
             std::pair{1920, 1080}
    }) {
        std::ofstream output(directory / (std::to_string(width) + "x" + std::to_string(height) + ".rgba"), std::ios::binary);
        for (int i = 0; i < poolSize; ++i) {
            const auto frame = makeFrame(width, height, i);
            output.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
        }
        output.close();
        if (!output)
            throw std::runtime_error("cannot write the frames");
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--dump-frames") {  // before the engine: no display needed
            dumpFrames(argv[2]);
            return 0;
        }
        BenchFrontend::initialize();  // CEF: a child process runs and ends here, before the arguments are read
        std::vector<std::string> positional;
        int                      seconds = 5;
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--seconds" && i + 1 < argc)
                seconds = std::stoi(argv[++i]);
            else
                positional.push_back(argument);
        }
        if (positional.empty() || positional.size() > 2 || seconds <= 0)
            throw std::runtime_error("usage: image_stream_bench <page directory> [<report.json>] [--seconds N] | --dump-frames <directory>");
#ifdef WEBFRONT_BENCH_SHM
        SharedFrames shared;
        sharedFrames = &shared;
        // Read by the extension in the web process, which inherits this process's environment.
        setenv("WEBFRONT_BENCH_SHM_NAME", shared.name.c_str(), 1);
        setenv("WEBFRONT_BENCH_SHM_SIZE", std::to_string(SharedFrames::slotSize).c_str(), 1);
#endif
        std::string failure;
        {
            Bench bench(seconds, positional.size() > 1 ? positional[1] : "");  // outlives the application's callbacks
            {
                App                    app(webfront::WebFrontConfig{.documentRoot = std::filesystem::absolute(positional[0])});
                const auto             route = bench.attach(app);
                const ProducerShutdown shutdown(app, bench);  // last: runs first
                app.show("bench.html");
            }
            failure = bench.failure;
        }
        if (!failure.empty())
            throw std::runtime_error(failure);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
