// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// WebFront — components/graphics
// Role: Keeps the proof of an overlay in a file from one start to the next, with the key of what it depends on (#1183).
// Thread: worker-safe | Alloc: unrestricted
// LLM: one file, one proof; anything but the exact key and a whole proof counts as nothing remembered, so that the window measures again

// The measure of an overlay takes time and shows, and what it proves depends on the machine, not on the run. The window that
// made it writes its colours beside a **key**: lines that name everything the proof depends on (runtime, system, display adapters
// and drivers, settings of the composition). A later start that computes the same key takes the proof back; a different key, a
// damaged file or no file means a new measure. The key is stored as it is, not as a digest: a person can read why it changed.

#pragma once

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace webfront::graphics {

/// @brief A short name for a text a key depends on (a page, a command line), so that the key names it without repeating it (FNV-1a).
[[nodiscard]] inline std::string overlayTextName(std::string_view text) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char character : text) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 1099511628211ULL;
    }
    return std::format("{}:{:016x}", text.size(), hash);
}

/// @brief The file that remembers the last accepted proof of an overlay.
class OverlayMemory {
public:
    /// The colours (0xRRGGBB) of an accepted proof, in the order the window gave them.
    using Colours = std::array<std::uint32_t, 4>;

    explicit OverlayMemory(std::filesystem::path file) : where(std::move(file)) { }

    /// The proof kept under exactly this key; empty when there is none, or when the file is not one `remember()` wrote whole.
    [[nodiscard]] std::optional<Colours> recall(std::string_view key) const {
        std::ifstream input{where, std::ios::binary};
        if (!input)
            return std::nullopt;
        const auto  start = opening(key);
        std::string text(start.size() + maxRecord, '\0');
        input.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(input.gcount()));
        if (text.size() < start.size() + 4 * 7 || !text.starts_with(start))
            return std::nullopt;
        Colours     colours{};
        const char* at = text.data() + start.size();
        for (auto& colour : colours) {
            const auto [end, error] = std::from_chars(at, at + 6, colour, 16);
            if (error != std::errc{} || end != at + 6)
                return std::nullopt;
            at += 7;  // the colour and its separator
        }
        // Written again from what was read, digest included: the separators, a changed digit and anything added count as damage.
        if (text != record(key, colours))
            return std::nullopt;
        return colours;
    }

    /// Replaces what was kept. The file is written beside, then renamed: another start reads the old proof or the new one, never a part.
    /// False when the folder refuses it, and the next start measures again.
    bool remember(std::string_view key, const Colours& colours) const {
        static std::atomic<unsigned> numbers{0};
        std::error_code              error;
        std::filesystem::create_directories(where.parent_path(), error);
        auto beside  = where;
        beside      += std::format(".{:x}-{}.tmp", std::chrono::steady_clock::now().time_since_epoch().count(), ++numbers);
        bool written = false;
        {
            std::ofstream output{beside, std::ios::binary | std::ios::trunc};
            output << record(key, colours);
            output.close();
            written = !output.fail();
        }
        if (written)
            std::filesystem::rename(beside, where, error);
        if (!written || error) {
            std::error_code ignored;
            std::filesystem::remove(beside, ignored);
            return false;
        }
        return true;
    }

    /// Nothing is remembered any more. False when a file is still there.
    bool forget() const {
        std::error_code error;
        std::filesystem::remove(where, error);
        return !error;
    }

private:
    static constexpr std::size_t maxRecord = 128;  ///< More than what follows the opening: a longer file is another one.

    [[nodiscard]] static std::string opening(std::string_view key) {
        return std::format("webfront overlay proof\n{}\nproof ", key);
    }

    /// The whole file: the key, the colours and a digest of both, which tells damage, not a forgery.
    [[nodiscard]] static std::string record(std::string_view key, const Colours& colours) {
        auto text = opening(key);
        text     += std::format("{:06x} {:06x} {:06x} {:06x}", colours[0] & 0xFFFFFFU, colours[1] & 0xFFFFFFU, colours[2] & 0xFFFFFFU, colours[3] & 0xFFFFFFU);
        return std::format("{}\ndigest {}\n", text, overlayTextName(text));
    }

    std::filesystem::path where;
};

}  // namespace webfront::graphics
