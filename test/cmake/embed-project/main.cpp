// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/cmake
// Role: Consumer of webfront_embed_project(): prints the script of the interface its own build compiled.
// Thread: ui-loop | Alloc: unrestricted
// LLM: run by CheckEmbedProject.cmake, which changes the interface between builds; a stale header must fail there

#include <GreetingUI.hpp>
#include <webfront/http/Gzip.hpp>

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

int main() {
    auto file = webfront::fs::GreetingUI::open("app.js");
    if (!file || !file->isEncoded())
        return EXIT_FAILURE;
    std::string       compressed;
    std::vector<char> buffer(4096);
    while (!file->eof())
        compressed.append(buffer.data(), file->read(buffer));
    const auto script = webfront::http::gzip::decodeGzip(compressed);
    if (!script)
        return EXIT_FAILURE;
    std::cout << *script << '\n';
}
