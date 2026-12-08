// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — frontend
// Role: Layout and protocol of the memory a host shares with its WebKitGTK page, for the host and the extension.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: the application and the web process extension are built apart: change `version` with the layout

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace webfront::images::layout {

inline constexpr std::uint32_t magic       = 0x57464953;  // "SIFW"
inline constexpr std::uint32_t version     = 1;
inline constexpr std::uint32_t slots       = 3;           // the page copies one image while the host writes another
inline constexpr std::size_t   headerBytes = 4096;        // the images start on a page boundary

/// The name of the message that asks for the memory, and of its answer, and the first member of the extension's settings.
inline constexpr const char* message  = "webfront.shared-images";
inline constexpr const char* settings = "webfront.shared-images/1";

/// One slot. `stamp` is twice the sequence number of the image it holds, and odd while that image is being written: a
/// reader that finds another value before or after its copy discards the copy.
struct Slot {
    std::atomic<std::uint64_t> stamp;
    std::atomic<std::uint64_t> length;
};

struct Header {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint64_t slotBytes;
    Slot          slot[slots];
};

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(sizeof(Header) <= headerBytes);

}  // namespace webfront::images::layout
