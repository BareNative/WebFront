// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: Ends the subprocesses of CEF that this program started, to see what their loss does (Linux, macOS, Windows).
// Thread: worker-safe | Alloc: unrestricted
// LLM: for the checks of the example and of test/web only; never a process that is not a descendant of this one

#pragma once

#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
    #include <webfront/system/WindowsCompat.hpp>

    #include <tlhelp32.h>
    #include <winternl.h>
#else
    #include <unistd.h>
#endif
#ifdef __APPLE__
    #include <libproc.h>
    #include <sys/sysctl.h>
#endif

namespace nativerender {

#ifdef __APPLE__
/// SIGKILLs the processes of `type` this program started (macOS): "renderer" or "gpu-process". CEF starts them itself, without a zygote.
inline int killProcesses(const std::string& type) {
    std::vector<pid_t> children(1024);
    const int          count = proc_listchildpids(::getpid(), children.data(), static_cast<int>(children.size() * sizeof(pid_t)));
    children.resize(static_cast<std::size_t>(count > 0 ? count : 0));
    int killed = 0;
    for (const auto process : children) {
        int         query[]{CTL_KERN, KERN_PROCARGS2, process};
        std::size_t size = 0;
        if (process <= 0 || sysctl(query, 3, nullptr, &size, nullptr, 0) != 0)
            continue;
        std::string line(size, '\0');  // the number of arguments, the path, then the arguments, separated by zero bytes
        if (sysctl(query, 3, line.data(), &size, nullptr, 0) == 0 && line.find("--type=" + type) != std::string::npos)
            killed += ::kill(process, SIGKILL) == 0;
    }
    return killed;
}
#elifdef _WIN32
/// The command line of a process, empty when it is gone or cannot be read (Windows).
inline std::wstring commandLineOf(HANDLE process) {
    using Query           = NTSTATUS(NTAPI*)(HANDLE, ULONG, void*, ULONG, ULONG*);
    static const auto ask = reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    constexpr ULONG   commandLine = 60;  // ProcessCommandLineInformation: a UNICODE_STRING, then its characters
    ULONG             size        = 0;
    if (!ask)
        return {};
    ask(process, commandLine, nullptr, 0, &size);
    std::vector<std::max_align_t> storage(size / sizeof(std::max_align_t) + 1);
    if (size == 0 || ask(process, commandLine, storage.data(), size, &size) < 0)
        return {};
    const auto* text = reinterpret_cast<const UNICODE_STRING*>(storage.data());
    return {text->Buffer, text->Length / sizeof(wchar_t)};
}

/// Ends the processes of `type` this program started (Windows): "renderer" or "gpu-process". CEF starts them itself.
inline int killProcesses(const std::string& type) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    const std::wstring wanted = L"--type=" + std::wstring(type.begin(), type.end());
    int                killed = 0;
    PROCESSENTRY32W    entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ParentProcessID != GetCurrentProcessId())
            continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, entry.th32ProcessID);
        if (!process)
            continue;
        // An identifier is used again: a process older than this one is not its child.
        FILETIME own{}, started{}, ignored{};
        if (GetProcessTimes(GetCurrentProcess(), &own, &ignored, &ignored, &ignored) && GetProcessTimes(process, &started, &ignored, &ignored, &ignored)
            && CompareFileTime(&started, &own) >= 0 && commandLineOf(process).find(wanted) != std::wstring::npos)
            killed += TerminateProcess(process, 1) != 0;
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return killed;
}
#else
/// The parent of a process, 0 when it is gone (Linux).
inline int parentOf(int process) {
    std::ifstream file("/proc/" + std::to_string(process) + "/stat");
    std::string   line;
    std::getline(file, line);           // not istreambuf_iterator: GCC 13 reports a null dereference inside it
    const auto name = line.rfind(')');  // the command's name may hold anything
    return name == std::string::npos || name + 4 >= line.size() ? 0 : std::atoi(line.c_str() + name + 4);
}

inline std::string commandLineOf(int process) {
    std::ifstream file("/proc/" + std::to_string(process) + "/cmdline", std::ios::binary);
    std::string   line;
    std::getline(file, line);  // the arguments are separated by zero bytes, which it keeps
    return line;
}

/// SIGKILLs the processes of `type` this program started (Linux): "renderer" or "gpu-process". Renderers are what CEF's zygotes forked, and may still show
/// the zygote's command line: CEF was given a copy of argv, so a forked process cannot rewrite what /proc shows.
inline int killProcesses(const std::string& type) {
    const auto zygote = [](const std::string& line) {
        return line.find("--type=zygote") != std::string::npos;
    };
    std::vector<int> found;
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const auto name = entry.path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        const int process = std::stoi(name);
        const int parent  = parentOf(process);
        if (parent <= 1)
            continue;
        const auto line = commandLineOf(process);
        if (type == "renderer" ? !((line.find("--type=renderer") != std::string::npos || zygote(line)) && zygote(commandLineOf(parent)))
                               : line.find("--type=" + type) == std::string::npos)
            continue;
        for (int ancestor = parent; ancestor > 1; ancestor = parentOf(ancestor))
            if (ancestor == ::getpid()) {
                found.push_back(process);
                break;
            }
    }
    int killed = 0;
    for (const int process : found)
        killed += ::kill(process, SIGKILL) == 0;
    return killed;
}
#endif

}  // namespace nativerender
