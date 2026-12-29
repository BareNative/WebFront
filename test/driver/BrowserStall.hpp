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
    #include <fstream>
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
        return std::ranges::any_of(engines, [&](const BrowserProcess& other) { return other.id == candidate.parent; });
    });
    return browsers;
}

/// The processor time `process` has used, in milliseconds.
inline std::uint64_t processorMilliseconds(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    const auto ticks = [](const FILETIME& time) { return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
    return (ticks(kernel) + ticks(user)) / 10'000;
}

/// The file beside a dump where the process that writes it keeps the step it is at, for the one that waits.
inline std::filesystem::path stepsOf(std::filesystem::path dump) {
    return dump += L".step";
}

/// What a dump is doing, written over the previous step as soon as it changes: a dump that is ended at its limit tells no more by itself (#1295).
class DumpSteps {
    HANDLE    file;
    ULONGLONG since = GetTickCount64();

public:
    explicit DumpSteps(const std::filesystem::path& path)
        : file(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)) { }
    ~DumpSteps() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
    DumpSteps(const DumpSteps&)            = delete;
    DumpSteps& operator=(const DumpSteps&) = delete;
    void       at(const std::string& step) const {
        if (file == INVALID_HANDLE_VALUE)
            return;
        auto text = step + ", " + std::to_string(GetTickCount64() - since) + " ms after its start";
        text.resize(160, ' ');  // one length for all, so that a step leaves nothing of the longer one before it
        OVERLAPPED start{};
        DWORD      written = 0;
        WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, &start);
    }
    /// The callback of DbgHelp for what it takes in turn: it changes nothing of what the dump holds.
    static BOOL CALLBACK called(void* self, MINIDUMP_CALLBACK_INPUT* input, MINIDUMP_CALLBACK_OUTPUT*) {
        const auto& steps = *static_cast<const DumpSteps*>(self);
        switch (input->CallbackType) {
            case IncludeThreadCallback:
                steps.at("choosing thread " + std::to_string(input->IncludeThread.ThreadId));
                break;
            case IncludeModuleCallback:
                steps.at("choosing the modules");
                break;
            case ThreadCallback:
            case ThreadExCallback:
                steps.at("thread " + std::to_string(input->Thread.ThreadId));
                break;
            case ModuleCallback: {
                const std::wstring_view full{input->Module.FullPath ? input->Module.FullPath : L""};
                std::string             name;
                for (const wchar_t letter : full.substr(full.find_last_of(L'\\') + 1))
                    name += letter < 128 ? static_cast<char>(letter) : '?';
                steps.at("module " + name);
                break;
            }
            default:
                break;  // the others say nothing of where it is, as the question whether to cancel, asked all along
        }
        return TRUE;
    }
};

/// Writes the threads of `process` to `path`, without its heap.
inline bool dumpThreads(HANDLE process, DWORD id, const std::filesystem::path& path) {
    DumpSteps steps{stepsOf(path)};
    steps.at("dump file not created yet");
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        steps.at("dump file refused, error " + std::to_string(GetLastError()));
        return false;
    }
    steps.at("dump file created");
    MINIDUMP_CALLBACK_INFORMATION callback{&DumpSteps::called, &steps};
    const auto written = MiniDumpWriteDump(process, id, file, static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo), nullptr, nullptr, &callback);
    steps.at(written ? "dump written" : "dump refused, error " + std::to_string(GetLastError()));
    CloseHandle(file);
    return written != FALSE;
}

/// The arguments that make a test program dump another process instead of running a test: `--dump-process <id> <path>`.
inline constexpr std::string_view dumpArgument = "--dump-process";

struct DumpResult {
    bool        written{false};
    std::string told;  ///< How long it took and, without a dump, the last step it reached.
};

/// Has this program started again to dump process `id`. A stalled thread may hold a lock that DbgHelp needs, so that a dump made in the stalled
/// process could stall too: the wait is bounded, and what does not end is ended.
inline DumpResult dumpFromAnotherProcess(DWORD id, const std::filesystem::path& path, std::chrono::milliseconds limit = std::chrono::seconds(4)) {
    const auto   begun = GetTickCount64();
    std::wstring self(32768, L'\0');
    const auto   length = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
    if (length == 0 || length >= self.size())
        return {false, "this program has no path"};
    self.resize(length);
    std::wstring line = L"\"" + self + L"\" " + std::wstring(dumpArgument.begin(), dumpArgument.end()) + L" " + std::to_wstring(id) + L" \"" + path.wstring()
                        + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION made{};
    if (!CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &made))
        return {false, "no process to write it, error " + std::to_string(GetLastError())};
    CloseHandle(made.hThread);
    DWORD      status = EXIT_FAILURE;
    const bool ended  = WaitForSingleObject(made.hProcess, static_cast<DWORD>(limit.count())) == WAIT_OBJECT_0;
    if (ended)
        GetExitCodeProcess(made.hProcess, &status);
    DumpResult result{status == EXIT_SUCCESS, (ended ? "in " : "ended at its limit, after ") + std::to_string(GetTickCount64() - begun) + " ms"};
    if (!result.written) {
        std::ifstream steps{stepsOf(path)};
        std::string   step;
        std::getline(steps, step);
        step.erase(step.find_last_not_of(' ') + 1);
        result.told += step.empty() ? ", before its first step" : ", last step: " + step;
    }
    if (!ended) {
        TerminateProcess(made.hProcess, EXIT_FAILURE);
        WaitForSingleObject(made.hProcess, 1000);  // it holds the file removed below until it is gone
    }
    CloseHandle(made.hProcess);
    std::error_code ignored;
    std::filesystem::remove(stepsOf(path), ignored);
    return result;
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
        const auto made = dumpFromAnotherProcess(id, path);
        return (made.written ? "dumped to " + std::string(name.begin(), name.end()) + " " : std::string("not dumped, ")) + made.told;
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
              if (changed.wait_for(lock, limit, [this] { return finished; }))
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
