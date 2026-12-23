// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// WebFront — tests/unit
// Role: The proof of an overlay is taken back from its file under the same key only, and from a whole file only (#1183).
// Thread: worker-safe | Alloc: unrestricted
// LLM: the key itself is Windows' (WebView2Surface.hpp) and tested there, by WebView2Surface-overlay-remembered

#include <webfront/components/graphics/OverlayMemory.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <system_error>

using namespace webfront::bdd;
using namespace webfront::graphics;

namespace {

struct Folder {
    std::filesystem::path path       = std::filesystem::temp_directory_path()
                                       / ("webfront-overlay-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder()                         = default;
    Folder(const Folder&)            = delete;
    Folder& operator=(const Folder&) = delete;
    ~Folder() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

std::string contents(const std::filesystem::path& file) {
    std::ifstream input{file, std::ios::binary};
    return {std::istreambuf_iterator<char>{input}, {}};
}

void replace(const std::filesystem::path& file, const std::string& text) {
    std::ofstream{file, std::ios::binary | std::ios::trunc} << text;
}

const Scenario overlayMemory{
    "An overlay proof is remembered for the configuration it was measured on",
    {"graphics", "overlay"},
    [] {
        const Folder                 folder;
        const auto                   file = folder.path / "profile" / "proof.txt";
        const OverlayMemory          memory{file};
        const std::string            key = "runtime 159.0.1\nadapter 10de:2803 driver 32.0.15.6094";
        const OverlayMemory::Colours colours{0x2040C0, 0x2040C1, 0x000001, 0xE01010};
        given("nothing written yet, in a folder that does not exist", [&] {
            then("nothing is remembered, and there is nothing to forget", [&] {
                check(!memory.recall(key));
                check(memory.forget());
            });
        });
        given("a proof remembered under a key", [&] {
            require(memory.remember(key, colours));
            const auto whole = contents(file);
            then("the same key takes it back, with its colours", [&] {
                check(memory.recall(key) == colours);
            });
            then("another key does not, be it the start of this one, longer or of the same length", [&] {
                check(!memory.recall("runtime 159.0.1"));
                check(!memory.recall(key + "\nhdr 1"));
                check(!memory.recall("runtime 159.0.2\nadapter 10de:2803 driver 32.0.15.6094"));
                check(!memory.recall(""));
            });
            then("a file that was cut, lengthened or altered counts as none", [&] {
                for (std::size_t size = 0; size < whole.size(); ++size) {
                    replace(file, whole.substr(0, size));
                    check(!memory.recall(key));
                }
                replace(file, whole + "\n");
                check(!memory.recall(key));
                auto altered                = whole;
                altered[altered.size() - 3] = 'g';
                replace(file, altered);
                check(!memory.recall(key));
                altered                     = whole;
                altered[altered.size() - 1] = ' ';
                replace(file, altered);
                check(!memory.recall(key));
                replace(file, whole);
                check(memory.recall(key) == colours);
            });
            then("a later proof replaces it and leaves no other file", [&] {
                require(memory.remember("other", {1, 2, 3, 4}));
                check(!memory.recall(key));
                check(memory.recall("other") == OverlayMemory::Colours{1, 2, 3, 4});
                checkEqual(std::distance(std::filesystem::directory_iterator{file.parent_path()}, std::filesystem::directory_iterator{}), 1);
            });
            then("once forgotten it is gone", [&] {
                check(memory.forget());
                check(!memory.recall(key));
                check(!std::filesystem::exists(file));
            });
        });
        given("a folder that cannot be made", [&] {
            std::filesystem::create_directories(folder.path);
            replace(folder.path / "taken", "a file");
            const OverlayMemory refused{folder.path / "taken" / "proof.txt"};
            then("the proof is not remembered, and says so", [&] {
                check(!refused.remember(key, colours));
                check(!refused.recall(key));
            });
        });
      }
};

const Scenario textName{
    "A text a key depends on has a short name that changes with it",
    {"graphics", "overlay"},
    [] {
        then("the name carries the length and the digest", [] {
            checkEqual(overlayTextName(""), std::string{"0:cbf29ce484222325"});
            checkEqual(overlayTextName("a"), std::string{"1:af63dc4c8601ec8c"});
            check(overlayTextName("ab") != overlayTextName("ba"));
        });                   }
};

}  // namespace
