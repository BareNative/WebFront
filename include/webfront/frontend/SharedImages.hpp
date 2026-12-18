// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — frontend
// Role: Host side of the images shared with a WebKitGTK window: sealed anonymous memory the host writes (ADR-017).
// Thread: thread-safe | Alloc: heap-init
// LLM: Linux only, create() returns null elsewhere; the bridge stays the normative path and the fallback

#pragma once

#include "../Platform.hpp"
#include "SharedImagesLayout.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#if WEBFRONT_TARGET_LINUX
    #include <cerrno>
    #include <cstring>
    #include <new>
    #include <system_error>

    #include <fcntl.h>
    #include <sys/mman.h>
    #include <sys/syscall.h>
    #include <unistd.h>
#endif

namespace webfront::images {

/** @brief Images the host hands to its own WebKitGTK window without sending them over the bridge.

Give it to the window with `WebFrontConfig::window.sharedImages`, build the web process extension with
`webfront_add_shared_images()`, write an image and tell the page its sequence number by an ordinary bridge call. The page
reads it with `webfrontSharedImages.read(sequence)`. Only the main document of the application's origin, in the first
window, has that object: any other browser must be sent the bytes over the bridge. The memory has no name and goes with
the processes that hold it. */
class SharedImages {
public:
    /// Room for images of at most `imageBytes`. `extensionDirectory` holds the extension; empty selects
    /// `webfront-web-extensions` beside the executable. Null on a system without this path, which includes a Linux kernel
    /// older than 5.1: it cannot forbid a reader to write. A system that refuses the memory throws std::system_error.
    [[nodiscard]] static std::shared_ptr<SharedImages> create(std::size_t imageBytes, std::filesystem::path extensionDirectory = {}) {
        if (imageBytes == 0 || imageBytes > maximumImageBytes)
            throw std::invalid_argument("SharedImages: an image holds from 1 byte to 256 MiB");
#if WEBFRONT_TARGET_LINUX
        try {
            auto images = std::shared_ptr<SharedImages>(new SharedImages(imageBytes, std::move(extensionDirectory)));
            return images->sealed ? images : nullptr;
        } catch (const std::system_error& error) {
            if (error.code().value() != ENOSYS)  // a kernel without memfd_create() lacks the path, as one without seals
                throw;
            return {};
        }
#else
        static_cast<void>(extensionDirectory);
        return {};
#endif
    }

    static constexpr std::size_t maximumImageBytes = std::size_t{256} * 1024 * 1024;

    SharedImages(const SharedImages&)            = delete;
    SharedImages& operator=(const SharedImages&) = delete;

    /// Copies an image into the oldest slot and returns its sequence number, never 0; nothing when it does not fit. The
    /// page can read it until two more images were written.
    [[nodiscard]] std::optional<std::uint32_t> write(std::span<const std::uint8_t> image) {
        if (image.size() > capacity())
            return std::nullopt;
        const std::scoped_lock lock{writing};
        if (++sequence == 0)
            ++sequence;
#if WEBFRONT_TARGET_LINUX
        auto&      slot  = header->slot[sequence % layout::slots];
        const auto stamp = std::uint64_t{sequence} * 2;
        slot.stamp.store(stamp + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        if (!image.empty())
            std::memcpy(mapping + layout::headerBytes + (sequence % layout::slots) * imageCapacity, image.data(), image.size());
        slot.length.store(image.size(), std::memory_order_relaxed);
        slot.stamp.store(stamp, std::memory_order_release);
#endif
        return sequence;
    }

    [[nodiscard]] std::size_t capacity() const noexcept {
        return imageCapacity;
    }
    [[nodiscard]] const std::filesystem::path& directory() const noexcept {
        return extensions;
    }
    /// The memory's descriptor, for the adapter to give to the web process; it stays this object's.
    [[nodiscard]] int descriptor() const noexcept {
        return memory;
    }

    ~SharedImages() {
#if WEBFRONT_TARGET_LINUX
        if (mapping)
            munmap(mapping, bytes);
        if (memory >= 0)
            close(memory);
#endif
    }

private:
    std::size_t           imageCapacity = 0;
    std::filesystem::path extensions;
    std::mutex            writing;
    std::uint32_t         sequence = 0;
    int                   memory   = -1;

#if WEBFRONT_TARGET_LINUX
    std::size_t     bytes   = 0;
    bool            sealed  = false;
    std::uint8_t*   mapping = nullptr;
    layout::Header* header  = nullptr;

    SharedImages(std::size_t imageBytes, std::filesystem::path directory)
        : imageCapacity((imageBytes + layout::headerBytes - 1) / layout::headerBytes * layout::headerBytes),
          extensions(std::move(directory)),
          bytes(layout::headerBytes + imageCapacity * layout::slots) {
        // The system call, not memfd_create(): older C libraries lack the function.
        memory = static_cast<int>(syscall(SYS_memfd_create, "webfront-images", cloexec | allowSealing));
        if (memory < 0)
            fail("cannot create the memory");
        if (ftruncate(memory, static_cast<off_t>(bytes)) != 0)
            fail("cannot size the memory");
        void* mapped = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
        if (mapped == MAP_FAILED)
            fail("cannot map the memory");
        mapping           = static_cast<std::uint8_t*>(mapped);
        header            = new (mapping) layout::Header{};
        header->magic     = layout::magic;
        header->version   = layout::version;
        header->slotBytes = imageCapacity;
        // The size is fixed, so a reader cannot make the host's mapping fault; and only the mapping above can write.
        if (fcntl(memory, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW) != 0)
            fail("cannot seal the size of the memory");
        // Without this seal (Linux 5.1) the process given the descriptor could write: create() then offers nothing.
        sealed = fcntl(memory, F_ADD_SEALS, sealFutureWrite) == 0 && fcntl(memory, F_ADD_SEALS, F_SEAL_SEAL) == 0;
    }

    [[noreturn]] void fail(const char* what) {
        const auto error = errno;
        if (mapping)
            munmap(std::exchange(mapping, nullptr), bytes);
        if (memory >= 0)
            close(std::exchange(memory, -1));
        throw std::system_error(error, std::generic_category(), std::string("SharedImages: ") + what);
    }

    static constexpr unsigned cloexec = 0x0001U, allowSealing = 0x0002U;  // MFD_CLOEXEC, MFD_ALLOW_SEALING
    static constexpr int      sealFutureWrite = 0x0010;                   // F_SEAL_FUTURE_WRITE
#endif
};

}  // namespace webfront::images
