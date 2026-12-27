// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-27
//
// WebFront — examples
// Role: Lets a thread wait to the millisecond on Windows, whose timers wake it by steps of up to 15.6 ms otherwise (#932).
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: nothing on the other systems; held for as long as frames are paced by a timer, since it costs power

#pragma once

#if defined(_WIN32)
    #include "../../include/webfront/system/WindowsCompat.hpp"

    #include <timeapi.h>

    #pragma comment(lib, "winmm.lib")
#endif

namespace nativerender {

/// While one lives, the waits of this process end within about a millisecond of their time. A frame of 120 Hz lasts 8.33 ms: by
/// steps of 15.6 ms its deadline is missed.
class FineTimer {
public:
#if defined(_WIN32)
    FineTimer() : held(timeBeginPeriod(1) == TIMERR_NOERROR) { }
    ~FineTimer() {
        if (held)
            timeEndPeriod(1);
    }

private:
    bool held;

public:
#else
    FineTimer() { }
    ~FineTimer() { }
#endif
    FineTimer(const FineTimer&)            = delete;
    FineTimer& operator=(const FineTimer&) = delete;
};

}  // namespace nativerender
