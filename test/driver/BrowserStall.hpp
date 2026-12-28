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
#include <optional>
#include <string>
#include <thread>

#ifdef _WIN32
    #include <webfront/system/WindowsCompat.hpp>

    #include <algorithm>
    #include <cstdint>
    #include <filesystem>
    #include <memory>
    #include <string_view>
    #include <utility>
    #include <vector>

    #include <dbghelp.h>
    #include <shellapi.h>
    #include <tlhelp32.h>
    #include <windows.h>
    #pragma comment(lib, "dbghelp.lib")
    #pragma comment(lib, "shell32.lib")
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

/// The arguments that make a test program dump another process instead of running a test: `--dump-process <id> <path>`.
inline constexpr std::string_view dumpArgument = "--dump-process";

/// Has this program started again to dump process `id`. A stalled thread may hold a lock that DbgHelp needs, so that a dump made in the stalled
/// process could stall too: the wait is bounded, and what does not end is ended.
inline bool dumpFromAnotherProcess(DWORD id, const std::filesystem::path& path) {
    std::wstring self(32768, L'\0');
    const auto   length = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
    if (length == 0 || length >= self.size())
        return false;
    self.resize(length);
    std::wstring line = L"\"" + self + L"\" " + std::wstring(dumpArgument.begin(), dumpArgument.end()) + L" " + std::to_wstring(id) + L" \"" + path.wstring()
                        + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION made{};
    if (!CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &made))
        return false;
    CloseHandle(made.hThread);
    DWORD status = EXIT_FAILURE;
    if (WaitForSingleObject(made.hProcess, 4000) == WAIT_OBJECT_0)
        GetExitCodeProcess(made.hProcess, &status);
    else
        TerminateProcess(made.hProcess, EXIT_FAILURE);
    CloseHandle(made.hProcess);
    return status == EXIT_SUCCESS;
}

/// One line for each browser process: its parent, its threads and the processor time it takes in half a second, which tells a blocked
/// one from a slow one. This process and the browsers it started are dumped in `directory`. Each result is written as soon as it is known: CTest may end the
/// test before the last one.
inline void browserReport(std::ostream& out, const std::filesystem::path& directory) {
    std::error_code ignored;
    std::filesystem::create_directories(directory, ignored);
    const auto self = GetCurrentProcessId();
    const auto dump = [&](DWORD id, std::string_view role) {
        const auto path = directory / ("stall-" + std::to_string(self) + "-" + std::string(role) + "-" + std::to_string(id) + ".dmp");
        const auto name = path.u8string();  // string() throws for what the code page does not have
        return dumpFromAnotherProcess(id, path) ? "dumped to " + std::string(name.begin(), name.end()) : std::string("not dumped");
    };
    out << "this process " << self << ": " << std::flush << dump(self, "test") << std::endl;
    struct Close {
        void operator()(HANDLE process) const noexcept {
            CloseHandle(process);
        }
    };
    struct Sample {
        BrowserProcess               browser;
        std::unique_ptr<void, Close> process;
        std::uint64_t                before;
    };
    std::vector<Sample> samples;
    for (const auto& browser : browserProcesses()) {
        std::unique_ptr<void, Close> process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, browser.id)};
        const auto                   before = process ? processorMilliseconds(process.get()) : 0;
        samples.push_back({browser, std::move(process), before});
    }
    if (samples.empty())
        out << "no WebView2 browser process" << std::endl;
    else
        std::this_thread::sleep_for(std::chrono::milliseconds(500));  // one wait for all: a machine may run many of them
    for (const auto& [browser, process, before] : samples) {
        const bool own = browser.parent == self;
        out << "WebView2 browser " << browser.id << (own ? std::string(", started by this process") : ", started by process " + std::to_string(browser.parent))
            << ", " << browser.threads << " threads";
        if (!process) {
            out << ", cannot be opened" << std::endl;
            continue;
        }
        const auto after = processorMilliseconds(process.get());
        out << ", " << after << " ms of processor, " << (after - before) << " ms in the last half second" << std::flush;
        if (own)
            out << ", " << dump(browser.id, "browser");
        out << std::endl;
    }
}
#endif

/// To call first in `main()` of a program that reports stalls: the exit status when it was started to dump another process, else empty.
inline std::optional<int> dumpRequested([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
#ifdef _WIN32
    if (argc != 4 || std::string_view{argv[1]} != dumpArgument)
        return std::nullopt;
    const auto id      = static_cast<DWORD>(std::strtoul(argv[2], nullptr, 10));
    const auto process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE, FALSE, id);
    if (!process)
        return EXIT_FAILURE;
    // The path in UTF-16: the narrow arguments lose the characters that the code page does not have.
    int        count     = 0;
    auto*      arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    const auto written   = arguments && count == 4 && dumpThreads(process, id, arguments[3]);
    LocalFree(arguments);
    CloseHandle(process);
    return written ? EXIT_SUCCESS : EXIT_FAILURE;
#else
    return std::nullopt;
#endif
}

/// Writes the state of the browser processes on standard error, with the dumps in the directory that CI retains; nothing where it cannot be told.
inline void stallReport() {
#if defined(_WIN32) && defined(WEBFRONT_STALL_DUMP_DIRECTORY)
    browserReport(std::cerr, WEBFRONT_STALL_DUMP_DIRECTORY);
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
              std::cerr << "Still running after " << limit.count() << " s" << std::endl;
              stallReport();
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
