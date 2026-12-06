// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — tests/unit
// Role: A program the updater tests replace while it runs: it creates its first argument and waits for its second.
// Thread: worker-safe | Alloc: unrestricted
// LLM: test helper; ends by itself after a minute

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 3)
        return 2;
    std::ofstream{argv[1]}.flush();
    for (int attempt = 0; attempt < 600 && !std::filesystem::exists(argv[2]); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    return 0;
}
