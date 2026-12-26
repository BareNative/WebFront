// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-11-19
//
// WebFront — tests/fixtures
// Role: Child program that the PTY tests run to observe the terminal it receives.
// Thread: worker-safe | Alloc: heap-init
// LLM: test fixture; not a public example

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
    #include <webfront/system/WindowsCompat.hpp>
#else
    #include <csignal>

    #include <fcntl.h>
    #include <termios.h>
    #include <unistd.h>
#endif

namespace {

/// Says a marker in one write. The console of Windows can repaint its whole screen between two writes, after a resize for instance,
/// and the reader would then find the marker in two places of what the terminal sent.
void say(const std::string& marker) {
#ifdef _WIN32
    DWORD written = 0;
    if (!::WriteFile(::GetStdHandle(STD_OUTPUT_HANDLE), marker.data(), static_cast<DWORD>(marker.size()), &written, nullptr) || written != marker.size())
        std::exit(6);
#else
    std::cout << marker << std::flush;
#endif
}

}  // namespace

int main(int argc, char** argv) {
    using namespace std::chrono_literals;
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "stall") {
#ifdef _WIN32
        const auto pid = ::GetCurrentProcessId();
#else
        const auto pid = ::getpid();
        std::signal(SIGHUP, SIG_IGN);
        termios settings{};
        if (::tcgetattr(STDIN_FILENO, &settings) != 0)
            return 1;
        ::cfmakeraw(&settings);
        if (::tcsetattr(STDIN_FILENO, TCSANOW, &settings) != 0)
            return 1;
#endif
        say("STALLED:" + std::to_string(pid) + ":END\n");
        std::this_thread::sleep_for(30s);
        return 2;
    }
    if (mode == "size") {
#ifdef _WIN32
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!::GetConsoleScreenBufferInfo(::GetStdHandle(STD_OUTPUT_HANDLE), &info))
            return 1;
        say("SIZE:" + std::to_string(info.srWindow.Right - info.srWindow.Left + 1) + 'x' + std::to_string(info.srWindow.Bottom - info.srWindow.Top + 1) + '\n');
#else
        return 1;  // Unix coverage uses stty.
#endif
        return 0;
    }
#ifdef _WIN32
    if (mode == "delayed-output") {
        std::this_thread::sleep_for(300ms);
        say("DESCENDANT_OUTPUT\n");
        return 0;
    }
    if (mode == "leave-child") {
        std::array<wchar_t, MAX_PATH> executable{};
        const auto                    count = ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (!count || count >= executable.size())
            return 1;
        auto         command = L'"' + std::wstring(executable.data(), count) + L'"' + L" delayed-output";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!::CreateProcessW(executable.data(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child))
            return 2;
        ::CloseHandle(child.hThread);
        ::CloseHandle(child.hProcess);
        return 42;
    }
#endif
    if (mode == "interrupt") {
#ifdef _WIN32
        // A runner can inherit the process-wide Ctrl+C ignore flag from its own launcher.
        const auto input     = ::GetStdHandle(STD_INPUT_HANDLE);
        DWORD      modeFlags = 0;
        if (!::SetConsoleCtrlHandler(nullptr, FALSE) || !::GetConsoleMode(input, &modeFlags) || !::SetConsoleMode(input, modeFlags | ENABLE_PROCESSED_INPUT))
            return 5;
#endif
        say("INTERRUPT_READY\n");
        std::this_thread::sleep_for(30s);
        return 2;
    }
#ifndef _WIN32
    if (mode == "fd" && argc == 3) {
        const auto fd = std::atoi(argv[2]);
        return ::fcntl(fd, F_GETFD) < 0 && errno == EBADF ? 0 : 1;
    }
    if (mode == "flood") {
        termios settings{};
        if (::tcgetattr(STDOUT_FILENO, &settings) != 0)
            return 1;
        ::cfmakeraw(&settings);
        if (::tcsetattr(STDOUT_FILENO, TCSANOW, &settings) != 0)
            return 2;
        const auto* environment = std::getenv("WF_TEST_ENVIRONMENT");
        if (::access("marker", F_OK) != 0 || !environment || std::string_view(environment) != "explicit")
            return 3;
        std::array<char, 4096> bytes{};
        for (std::size_t left = 1200000; left;) {
            const auto count = ::write(STDOUT_FILENO, bytes.data(), left < bytes.size() ? left : bytes.size());
            if (count <= 0)
                return 4;
            left -= static_cast<std::size_t>(count);
        }
        return ::write(STDOUT_FILENO, "COMPLETE", 8) == 8 ? 0 : 5;
    }
    if (mode == "farewell") {
        // Leaves output that nobody reads any more: only async-signal-safe calls in the handler.
        std::signal(SIGHUP, [](int) {
            const auto count = ::write(STDOUT_FILENO, "FAREWELL\n", 9);
            ::_exit(count == 9 ? 0 : 1);
        });
        say("FAREWELL_READY\n");
        std::this_thread::sleep_for(30s);
        return 2;
    }
    if (mode == "reopen") {
        const char* name = ::ttyname(STDIN_FILENO);
        if (!name)
            return 1;
        const std::string path(name);
        ::close(STDIN_FILENO);
        ::close(STDOUT_FILENO);
        ::close(STDERR_FILENO);
        std::this_thread::sleep_for(250ms);
        const auto slave = ::open(path.c_str(), O_WRONLY | O_NOCTTY);
        return slave >= 0 && ::write(slave, "REOPENED", 8) == 8 ? 0 : 2;
    }
    if (mode == "orphan") {
        int ready[2]{};
        if (::pipe(ready) < 0)
            return 1;
        const auto child = ::fork();
        if (child == 0) {
            ::close(ready[0]);
            if (::setpgid(0, 0) < 0)
                ::_exit(2);
            std::signal(SIGHUP, SIG_IGN);
            if (::write(ready[1], "!", 1) != 1)
                ::_exit(3);
            ::close(ready[1]);
            ::sleep(30);
            ::_exit(4);
        }
        ::close(ready[1]);
        char byte = 0;
        if (child < 0 || ::read(ready[0], &byte, 1) != 1 || ::tcsetpgrp(STDIN_FILENO, child) < 0)
            return 5;
        std::cout << "STALLED:" << child << ":END" << std::flush;
        return 0;
    }
#endif
    return 3;
}
