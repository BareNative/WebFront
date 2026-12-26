// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: Ends the subprocesses of CEF that this program started, to see what their loss does (Linux).
// Thread: worker-safe | Alloc: unrestricted
// LLM: for the checks of the example and of test/web only; never a process that is not a descendant of this one

#pragma once

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace nativerender {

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

}  // namespace nativerender
