// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — tests/driver
// Role: Tells what the WebView2 browser processes do when a window test stalls, and ends a test whose interface thread is blocked (#1253, #1115).
// Thread: thread-safe | Alloc: unrestricted
// LLM: only the direct children of this process are dumped, never the browser of another application; nothing to do but on Windows
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
    #include <webfront/system/WindowsCompat.hpp>

    #include <algorithm>
    #include <cstdint>
    #include <filesystem>
    #include <string_view>
    #include <vector>

    #include <dbghelp.h>
    #include <tlhelp32.h>
    #include <windows.h>
    #pragma comment(lib, "dbghelp.lib")
#endif

namespace webfront::testdriver {

#ifdef _WIN32
struct BrowserProcess {
    DWORD id{}, parent{}, threads{};
};

/// The browser processes of WebView2 on this machine, without their own renderer, GPU and utility processes.
inline std::vector<BrowserProcess> browserProcesses() {
    std::vector<BrowserProcess> engines;
    const HANDLE                snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return engines;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        if (std::wstring_view{entry.szExeFile} == L"msedgewebview2.exe")
            engines.push_back({entry.th32ProcessID, entry.th32ParentProcessID, entry.cntThreads});
    CloseHandle(snapshot);
    auto browsers = engines;
    std::erase_if(browsers, [&](const BrowserProcess& candidate) {
        return std::ranges::any_of(engines, [&](const BrowserProcess& other) {
            return other.id == candidate.parent;
        });
    });
    return browsers;
}

/// The processor time `process` has used, in milliseconds.
inline std::uint64_t processorMilliseconds(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    const auto ticks = [](const FILETIME& time) {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return (ticks(kernel) + ticks(user)) / 10'000;
}

/// Writes the threads of `process` to `path`, without its heap.
inline bool dumpThreads(HANDLE process, DWORD id, const std::filesystem::path& path) {
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    const auto written = MiniDumpWriteDump(process, id, file, static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo), nullptr, nullptr, nullptr);
    CloseHandle(file);
    return written != FALSE;
}

/// One line for each browser process: its parent, its threads and the processor time it takes in half a second, which tells a blocked
/// one from a slow one. This process and the browsers it started are dumped in `directory`.
inline std::string browserReport(const std::filesystem::path& directory) {
    std::error_code ignored;
    std::filesystem::create_directories(directory, ignored);
    const auto self = GetCurrentProcessId();
    const auto dump = [&](HANDLE process, DWORD id, std::string_view role) {
        const auto path = directory / ("stall-" + std::to_string(self) + "-" + std::string(role) + "-" + std::to_string(id) + ".dmp");
        return dumpThreads(process, id, path) ? "dumped to " + path.string() : std::string("not dumped");
    };
    std::string text = "this process " + std::to_string(self) + ": " + dump(GetCurrentProcess(), self, "test") + '\n';
    struct Sample {
        BrowserProcess browser;
        HANDLE         process;
        std::uint64_t  before;
    };
    std::vector<Sample> samples;
    for (const auto& browser : browserProcesses()) {
        const bool own     = browser.parent == self;
        const auto process = OpenProcess(own ? PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE : PROCESS_QUERY_LIMITED_INFORMATION,
                                         FALSE,
                                         browser.id);
        samples.push_back({browser, process, process ? processorMilliseconds(process) : 0});
    }
    if (samples.empty())
        text += "no WebView2 browser process\n";
    else
        std::this_thread::sleep_for(std::chrono::milliseconds(500));  // one wait for all: a machine may run many of them
    for (const auto& [browser, process, before] : samples) {
        const bool own = browser.parent == self;
        text += "WebView2 browser " + std::to_string(browser.id)
                + (own ? ", started by this process" : ", started by process " + std::to_string(browser.parent)) + ", " + std::to_string(browser.threads)
                + " threads";
        if (!process) {
            text += ", cannot be opened\n";
            continue;
        }
        const auto after = processorMilliseconds(process);
        text            += ", " + std::to_string(after) + " ms of processor, " + std::to_string(after - before) + " ms in the last half second";
        if (own)
            text += ", " + dump(process, browser.id, "browser");
        CloseHandle(process);
        text += '\n';
    }
    return text;
}
#endif

/// The state of the browser processes, in the directory that CI retains; empty where nothing can be told.
inline std::string stallReport() {
#if defined(_WIN32) && defined(WEBFRONT_STALL_DUMP_DIRECTORY)
    return browserReport(WEBFRONT_STALL_DUMP_DIRECTORY);
#else
    return {};
#endif
}

/// Ends a test that is still running after `limit`, with the state of the browser: a blocked interface thread runs none of its own timers.
/// `limit` is above what a passing run takes and below the time limit of CTest, which says nothing.
class StallWatch {
    std::mutex              mutex;
    std::condition_variable changed;
    bool                    finished = false;
    std::thread             worker;

public:
    explicit StallWatch(std::chrono::seconds limit)
        : worker([this, limit] {
              std::unique_lock lock{mutex};
              if (changed.wait_for(lock, limit, [this] {
                      return finished;
                  }))
                  return;
              std::cerr << "Still running after " << limit.count() << " s\n" << stallReport() << std::flush;
              std::_Exit(EXIT_FAILURE);
          }) { }
    ~StallWatch() {
        {
            const std::scoped_lock lock{mutex};
            finished = true;
        }
        changed.notify_one();
        worker.join();
    }
    StallWatch(const StallWatch&)            = delete;
    StallWatch& operator=(const StallWatch&) = delete;
};

}  // namespace webfront::testdriver
