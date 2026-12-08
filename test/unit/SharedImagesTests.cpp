// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/unit
// Role: The host side of the shared images: slots, sequence numbers and the seals that protect the memory.
// Thread: worker-safe | Alloc: unrestricted
// LLM: the page's side runs in a real window, test/web/WebKitGTKSharedImages.cpp

#include <webfront/frontend/SharedImages.hpp>
#include <webfront/testing/Bdd.hpp>

#include <cstdint>
#include <stdexcept>
#include <vector>

#ifdef __linux__
    #include <fcntl.h>
    #include <sys/mman.h>
    #include <sys/syscall.h>
    #include <unistd.h>
#endif

using namespace webfront::bdd;

namespace {

namespace layout = webfront::images::layout;
using webfront::images::SharedImages;

const Scenario sharedImagesSizes{"Shared images: a size is refused, and a system without the path gives none", [] {
                                     then("no image and more than 256 MiB are refused", [] {
                                         requireThrows<std::invalid_argument>([] {
                                             static_cast<void>(SharedImages::create(0));
                                         });
                                         requireThrows<std::invalid_argument>([] {
                                             static_cast<void>(SharedImages::create(SharedImages::maximumImageBytes + 1));
                                         });
                                     });
#ifndef __linux__
                                     then("the application keeps to the bridge", [] {
                                         require(!SharedImages::create(100));
                                     });
#endif
                                 }};

#ifdef __linux__
/// Whether the kernel can forbid later writes (Linux 5.1), probed apart from the class under test.
bool kernelSealsWriting() {
    const auto probe = static_cast<int>(syscall(SYS_memfd_create, "webfront-probe", 3U));  // close on exec, sealing
    if (probe < 0)
        return false;
    const bool seals = fcntl(probe, F_ADD_SEALS, 0x0010 /* F_SEAL_FUTURE_WRITE */) == 0;
    close(probe);
    return seals;
}

const Scenario sharedImagesSlots{"Shared images: a reader of the memory finds each image under its sequence number", [] {
                                     const auto images = SharedImages::create(5000, "/some/extensions");
                                     if (!kernelSealsWriting()) {
                                         then("a kernel that cannot forbid writing is given nothing", [&] {
                                             require(images == nullptr);
                                         });
                                         return;
                                     }
                                     require(images != nullptr);
                                     requireEqual(images->capacity(), std::size_t{8192});  // whole pages
                                     requireEqual(images->directory(), std::filesystem::path{"/some/extensions"});
                                     const auto  bytes  = layout::headerBytes + images->capacity() * layout::slots;
                                     auto* const mapped = static_cast<const std::uint8_t*>(
                                         mmap(nullptr, bytes, PROT_READ, MAP_SHARED, images->descriptor(), 0));
                                     require(mapped != MAP_FAILED);
                                     const auto& header = *reinterpret_cast<const layout::Header*>(mapped);
                                     const auto  slotOf = [&](std::uint32_t sequence) {
                                         return mapped + layout::headerBytes + (sequence % layout::slots) * images->capacity();
                                     };

                                     then("the header says what the memory is", [&] {
                                         requireEqual(header.magic, layout::magic);
                                         requireEqual(header.version, layout::version);
                                         requireEqual(header.slotBytes, std::uint64_t{8192});
                                     });
                                     then("numbers start at 1 and each image stays until two more were written", [&] {
                                         for (std::uint8_t value = 1; value <= 4; ++value) {
                                             const std::vector<std::uint8_t> image(100U + value, value);
                                             const auto                      sequence = images->write(image);
                                             require(sequence.has_value());
                                             requireEqual(*sequence, std::uint32_t{value});
                                             const auto& slot = header.slot[*sequence % layout::slots];
                                             requireEqual(slot.stamp.load(), std::uint64_t{value} * 2);
                                             requireEqual(slot.length.load(), std::uint64_t{image.size()});
                                             require(slotOf(*sequence)[0] == value && slotOf(*sequence)[image.size() - 1] == value);
                                         }
                                         require(slotOf(2)[0] == 2 && slotOf(3)[0] == 3);
                                         requireEqual(header.slot[1].stamp.load(), std::uint64_t{8});  // the fourth took the place of the first
                                     });
                                     then("an image too large is not written, and takes no number", [&] {
                                         require(!images->write(std::vector<std::uint8_t>(images->capacity() + 1)).has_value());
                                         requireEqual(*images->write(std::vector<std::uint8_t>(images->capacity())), std::uint32_t{1});
                                     });
                                     then("whoever is given the descriptor can neither resize the memory nor write into it", [&] {
                                         require(ftruncate(images->descriptor(), 0) != 0);
                                         require(ftruncate(images->descriptor(), static_cast<off_t>(bytes * 2)) != 0);
                                         require(mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, images->descriptor(), 0) == MAP_FAILED);
                                         require(write(images->descriptor(), "x", 1) < 0);
                                     });
                                     munmap(const_cast<std::uint8_t*>(mapped), bytes);
                                 }};
#endif

}  // namespace
