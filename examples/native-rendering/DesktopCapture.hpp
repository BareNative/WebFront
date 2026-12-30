// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: When the composed desktop of Windows first showed each marked frame of the scene window (DXGI desktop duplication, #932).
// Thread: worker-safe | Alloc: unrestricted
// LLM: a thread of its own reads the few pixels of the marker at each desktop update; where the desktop cannot be duplicated it says why

#pragma once

#if defined(_WIN32)

    #include "../../include/webfront/system/WindowsCompat.hpp"
    #include "FrameMarker.hpp"

    #include <algorithm>
    #include <chrono>
    #include <cstddef>
    #include <cstdint>
    #include <cstring>
    #include <functional>
    #include <mutex>
    #include <optional>
    #include <stop_token>
    #include <string>
    #include <thread>
    #include <utility>

    #include <d3d11.h>
    #include <dxgi1_2.h>
    #include <wrl/client.h>

    #pragma comment(lib, "d3d11.lib")
    #pragma comment(lib, "dxgi.lib")

namespace nativerender {

/// @brief Watches the desktop where the scene window is and tells `shown` the first time each marked frame is seen on it, with the
/// time the composition gave the update (the performance counter, so `std::chrono::steady_clock`). When the scene moves, on its
/// monitor or to another one, the desktop is duplicated again where it went: the frames shown meanwhile have no time.
/// Duplicating the desktop may itself keep the window composed where Windows would otherwise have bypassed composition.
class DesktopCapture {
public:
    using Shown = std::function<void(std::uint64_t sequence, std::int64_t steadyNanoseconds)>;

    struct Report {
        std::string   unavailable{};     ///< Why nothing was watched; empty when it was.
        std::uint64_t missedUpdates{0};  ///< Desktop updates that came and went between two looks: their frames have no time.
        unsigned      moves{0};          ///< Times the scene moved and was looked for again.
        bool          watching{false};   ///< The desktop is read where the scene is: a frame first shown from now on has its own time.
    };

    DesktopCapture(HWND scene, Shown shown)
        : worker([this, scene, shown = std::move(shown)](std::stop_token stop) {
              watch(stop, scene, shown);
          }) { }

    void stop() {
        worker.request_stop();
        if (worker.joinable())
            worker.join();
    }
    [[nodiscard]] Report report() const {
        const std::scoped_lock lock{mutex};
        return result;
    }

private:
    template <typename T>
    using Com = Microsoft::WRL::ComPtr<T>;

    void fail(const char* why) {
        const std::scoped_lock lock{mutex};
        result.unavailable = why;
        result.watching    = false;
    }

    static Turn turnOf(DXGI_MODE_ROTATION rotation) noexcept {
        switch (rotation) {
            case DXGI_MODE_ROTATION_ROTATE90:
                return Turn::quarter;
            case DXGI_MODE_ROTATION_ROTATE180:
                return Turn::half;
            case DXGI_MODE_ROTATION_ROTATE270:
                return Turn::threeQuarters;
            default:
                return Turn::none;
        }
    }

    void watch(const std::stop_token& stop, HWND scene, const Shown& shown) {
        using Clock = std::chrono::steady_clock;
        // Desktop coordinates are physical pixels only for a thread that is aware of the DPI of each monitor.
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        std::uint64_t                    last = ~0ULL;
        std::optional<Clock::time_point> moved;  // since when the scene is looked for again
        while (!stop.stop_requested()) {
            bool        watching = false;
            const auto* why      = watchInPlace(stop, scene, shown, last, watching);
            if (!why) {
                if (!stop.stop_requested()) {
                    moved = Clock::now();
                    const std::scoped_lock lock{mutex};
                    ++result.moves;
                    result.watching = false;
                }
                continue;
            }
            // A window on its way to another monitor may be anywhere for a moment: only a place that stays unreadable is a failure.
            if (watching || !moved || Clock::now() - *moved > std::chrono::seconds(1))
                return fail(why);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    /// Watches the scene for as long as it stays where it is. Null when it moved or the watch was stopped, else why it ended;
    /// `watching` says whether the desktop was being read by then.
    const char* watchInPlace(const std::stop_token& stop, HWND scene, const Shown& shown, std::uint64_t& last, bool& watching) {
        const auto         monitor = MonitorFromWindow(scene, MONITOR_DEFAULTTONEAREST);
        Com<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            return "no DXGI factory";
        Com<IDXGIAdapter1> adapter;
        Com<IDXGIOutput>   output;
        DXGI_OUTPUT_DESC   desktop{};
        for (UINT a = 0; !output && factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++a) {
            Com<IDXGIOutput> candidate;
            for (UINT o = 0; adapter->EnumOutputs(o, candidate.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++o)
                if (SUCCEEDED(candidate->GetDesc(&desktop)) && desktop.Monitor == monitor) {
                    output = candidate;
                    break;
                }
            if (output)
                break;
        }
        if (!output)
            return "no DXGI output shows the window";
        Com<ID3D11Device>        device;
        Com<ID3D11DeviceContext> context;
        if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)))
            return "no Direct3D 11 device on the adapter of the monitor";
        Com<IDXGIOutput1>           output1;
        Com<IDXGIOutputDuplication> duplication;
        if (FAILED(output.As(&output1)) || FAILED(output1->DuplicateOutput(device.Get(), &duplication)))
            return "the desktop cannot be duplicated (a locked session, a display that is off, a remote desktop, or too many captures)";
        // The row of pixels read crosses the marker: a column of the image when the monitor is turned a quarter or three.
        const auto           turn   = turnOf(desktop.Rotation);
        const bool           column = turn == Turn::quarter || turn == Turn::threeQuarters;
        D3D11_TEXTURE2D_DESC strip{};
        strip.Width     = column ? 1 : frameMarkerWidth;
        strip.Height    = column ? frameMarkerWidth : 1;
        strip.MipLevels = strip.ArraySize = strip.SampleDesc.Count = 1;
        strip.Format                                               = DXGI_FORMAT_B8G8R8A8_UNORM;
        strip.Usage                                                = D3D11_USAGE_STAGING;
        strip.CPUAccessFlags                                       = D3D11_CPU_ACCESS_READ;
        Com<ID3D11Texture2D> staging;
        if (FAILED(device->CreateTexture2D(&strip, nullptr, &staging)))
            return "no texture to read the marker into";
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        POINT origin{0, 0};
        ClientToScreen(scene, &origin);
        if (MonitorFromWindow(scene, MONITOR_DEFAULTTONEAREST) != monitor)
            return nullptr;  // it left while the capture was made
        const auto& area = desktop.DesktopCoordinates;
        if (origin.x < area.left || origin.x + static_cast<LONG>(frameMarkerWidth) > area.right || origin.y < area.top
            || origin.y + static_cast<LONG>(frameMarkerHeight) > area.bottom)
            return "the marker of the frames lies off the monitor";
        const auto       width  = static_cast<std::uint32_t>(area.right - area.left);
        const auto       height = static_cast<std::uint32_t>(area.bottom - area.top);
        const ImagePoint start{static_cast<std::uint32_t>(origin.x - area.left), static_cast<std::uint32_t>(origin.y - area.top) + frameMarkerHeight / 2};
        const auto       first = inDuplicatedImage(start, width, height, turn);
        const auto       tail  = inDuplicatedImage({start.x + frameMarkerWidth - 1, start.y}, width, height, turn);
        const D3D11_BOX  box{std::min(first.x, tail.x), std::min(first.y, tail.y), 0, std::max(first.x, tail.x) + 1, std::max(first.y, tail.y) + 1, 1};
        watching = true;
        {
            const std::scoped_lock lock{mutex};
            result.watching = true;
        }
        while (!stop.stop_requested()) {
            POINT now{0, 0};
            ClientToScreen(scene, &now);
            if (now.x != origin.x || now.y != origin.y || MonitorFromWindow(scene, MONITOR_DEFAULTTONEAREST) != monitor)
                return nullptr;
            DXGI_OUTDUPL_FRAME_INFO info{};
            Com<IDXGIResource>      resource;
            const auto              acquired = duplication->AcquireNextFrame(50, &info, &resource);
            if (acquired == DXGI_ERROR_WAIT_TIMEOUT)
                continue;
            if (FAILED(acquired))
                return "the duplication of the desktop was lost during the run";
            if (info.LastPresentTime.QuadPart != 0) {  // 0: only the pointer moved
                if (info.AccumulatedFrames > 1) {
                    const std::scoped_lock lock{mutex};
                    result.missedUpdates += info.AccumulatedFrames - 1;
                }
                Com<ID3D11Texture2D> image;
                if (SUCCEEDED(resource.As(&image))) {
                    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, image.Get(), 0, &box);
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                        const auto*   bytes = static_cast<const std::byte*>(mapped.pData);
                        std::uint32_t bits  = 0;
                        for (std::uint32_t bit = 0; bit < frameMarkerBits; ++bit) {
                            const auto    at    = inDuplicatedImage({start.x + bit * frameMarkerCell + frameMarkerCell / 2, start.y}, width, height, turn);
                            std::uint32_t pixel = 0;
                            std::memcpy(&pixel,
                                        bytes + std::size_t{at.y - box.top} * mapped.RowPitch + std::size_t{at.x - box.left} * sizeof(pixel),
                                        sizeof(pixel));
                            if ((pixel & 0xFF00U) > 0x8000U)
                                bits |= 1U << bit;
                        }
                        context->Unmap(staging.Get(), 0);
                        if (const auto sequence = readFrameMarker(bits); sequence && *sequence != last) {
                            last             = *sequence;
                            const auto ticks = static_cast<std::uint64_t>(info.LastPresentTime.QuadPart);
                            const auto per   = static_cast<std::uint64_t>(frequency.QuadPart);
                            shown(*sequence, static_cast<std::int64_t>(ticks / per * 1'000'000'000ULL + ticks % per * 1'000'000'000ULL / per));
                        }
                    }
                }
            }
            duplication->ReleaseFrame();
        }
        return nullptr;
    }

    mutable std::mutex mutex;
    Report             result;  ///< Under `mutex`.
    std::jthread       worker;  ///< Last: it uses the members above.
};

}  // namespace nativerender

#endif
