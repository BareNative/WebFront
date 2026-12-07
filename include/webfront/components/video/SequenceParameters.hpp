// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: Makes the sequence parameters of a stream say that a decoder must give each image at once.
// Thread: thread-safe | Alloc: unrestricted
// LLM: H.264 section 7.3.2.1 and annex E; without bitstream_restriction WKWebView keeps images and never answers

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace webfront::video::detail {

/// Writes the bits of a parameter set, then the NAL unit that carries them.
class BitWriter {
public:
    void bits(std::uint32_t value, int count) {
        for (int bit = count - 1; bit >= 0; --bit) {
            if (used % 8 == 0)
                bytes.push_back(0);
            bytes.back() = static_cast<std::uint8_t>(bytes.back() | (((value >> bit) & 1U) << (7 - used % 8)));
            ++used;
        }
    }

    void flag(bool value) {
        bits(value ? 1U : 0U, 1);
    }

    /// Exp-Golomb.
    void unsignedCode(std::uint32_t value) {
        const auto coded  = value + 1;
        int        length = 0;
        while (coded >> length)
            ++length;
        bits(0, length - 1);
        bits(coded, length);
    }

    void signedCode(int value) {
        unsignedCode(static_cast<std::uint32_t>(value <= 0 ? -2 * value : 2 * value - 1));
    }

    /// The NAL unit with its start code: stop bit added, and a 3 wherever the payload would look like a start code.
    std::vector<std::uint8_t> unit(std::uint8_t header) {
        flag(true);
        std::vector<std::uint8_t> result{0, 0, 0, 1, header};
        int                       zeros = 0;
        for (const auto byte : bytes) {
            if (zeros >= 2 && byte <= 3) {
                result.push_back(3);
                zeros = 0;
            }
            result.push_back(byte);
            zeros = byte == 0 ? zeros + 1 : 0;
        }
        return result;
    }

private:
    std::vector<std::uint8_t> bytes;
    int                       used = 0;
};

/// Reads the bits of a parameter set, copying each one it read into `copy`. Past the end it reads zeros and fails.
class BitCopy {
public:
    BitCopy(std::span<const std::uint8_t> payload, BitWriter& copy) : bytes(payload), written(copy) { }

    std::uint32_t read(int count) {
        std::uint32_t value = 0;
        for (int bit = 0; bit < count; ++bit)
            value = (value << 1) | next();
        written.bits(value, count);
        return value;
    }

    bool flag() {
        return read(1) != 0;
    }

    std::uint32_t code() {
        int zeros = 0;
        while (next() == 0 && zeros < 31 && good)
            ++zeros;
        std::uint32_t value = 1;
        for (int bit = 0; bit < zeros; ++bit)
            value = (value << 1) | next();
        written.unsignedCode(value - 1);
        return value - 1;
    }

    /// One bit, not copied.
    std::uint32_t next() {
        if (at >= bytes.size() * 8) {
            good = false;
            return 0;
        }
        const std::uint32_t bit = (bytes[at / 8] >> (7 - at % 8)) & 1U;
        ++at;
        return bit;
    }

    bool good = true;

private:
    std::span<const std::uint8_t> bytes;
    BitWriter&                    written;
    std::size_t                   at = 0;
};

/// The buffer model of annex E.1.2.
inline void copyBufferModel(BitCopy& set) {
    const auto buffers = set.code();
    set.read(8);  // scales
    for (std::uint32_t buffer = 0; buffer <= buffers && buffer < 32 && set.good; ++buffer) {
        set.code();
        set.code();
        set.flag();
    }
    set.read(20);  // lengths
}

/** @brief The NAL unit of a sequence parameter set (without start code) with a bitstream restriction that forbids
 * reordering, or nothing when it already has a restriction, or is of a kind this does not rewrite. */
inline std::optional<std::vector<std::uint8_t>> withoutReordering(std::span<const std::uint8_t> unit) {
    if (unit.size() < 4)
        return std::nullopt;
    std::vector<std::uint8_t> payload;  // without the bytes that prevent start codes
    for (std::size_t at = 1; at < unit.size(); ++at)
        if (!(unit[at] == 3 && payload.size() >= 2 && payload.back() == 0 && payload[payload.size() - 2] == 0 && unit[at - 1] == 0))
            payload.push_back(unit[at]);

    BitWriter  out;
    BitCopy    set{payload, out};
    const auto profile = set.read(8);
    set.read(16);             // constraints and level
    set.code();               // seq_parameter_set_id
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244) {
        if (set.code() == 3)  // chroma_format_idc
            set.flag();
        set.code();
        set.code();
        set.flag();
        if (set.flag())  // scaling matrices
            return std::nullopt;
    } else if (profile != 66 && profile != 77 && profile != 88)
        return std::nullopt;
    set.code();  // log2_max_frame_num_minus4
    const auto order = set.code();
    if (order == 0)
        set.code();
    else if (order == 1) {
        set.flag();
        set.code();
        set.code();
        for (auto cycle = set.code(); cycle > 0 && set.good; --cycle)
            set.code();
    }
    const auto references = set.code();
    set.flag();  // gaps in frame_num
    set.code();  // width
    set.code();  // height
    if (!set.flag())
        set.flag();
    set.flag();  // direct_8x8_inference
    if (set.flag())
        for (int side = 0; side < 4; ++side)
            set.code();

    const bool described = set.next() != 0;  // vui_parameters_present
    out.flag(true);
    if (!described)
        for (int absent = 0; absent < 8; ++absent)
            out.flag(false);
    else {
        if (set.flag() && set.read(8) == 255)  // aspect ratio
            set.read(32);
        if (set.flag())                        // overscan
            set.flag();
        if (set.flag()) {                      // video signal type
            set.read(4);
            if (set.flag())
                set.read(24);
        }
        if (set.flag()) {  // chroma location
            set.code();
            set.code();
        }
        if (set.flag()) {  // timing
            set.read(32);
            set.read(32);
            set.flag();
        }
        const bool nal = set.flag();
        if (nal)
            copyBufferModel(set);
        const bool vcl = set.flag();
        if (vcl)
            copyBufferModel(set);
        if (nal || vcl)
            set.flag();
        set.flag();               // pic_struct_present
        if (set.next() != 0)
            return std::nullopt;  // it has its restriction
    }
    out.flag(true);               // bitstream_restriction
    out.flag(true);               // motion vectors over picture boundaries
    out.unsignedCode(0);          // max_bytes_per_pic_denom: no limit
    out.unsignedCode(0);          // max_bits_per_mb_denom: no limit
    out.unsignedCode(16);
    out.unsignedCode(16);
    out.unsignedCode(0);  // max_num_reorder_frames
    out.unsignedCode(references > 0 ? references : 1);
    if (!set.good)
        return std::nullopt;
    auto result = out.unit(unit[0]);
    result.erase(result.begin(), result.begin() + 4);
    return result;
}

/// Gives the sequence parameters of an Annex B keyframe their restriction, when they lack it.
inline void forbidReordering(std::vector<std::uint8_t>& keyframe) {
    const auto start = [&keyframe](std::size_t from) {
        while (from + 3 <= keyframe.size() && !(keyframe[from] == 0 && keyframe[from + 1] == 0 && keyframe[from + 2] == 1))
            ++from;
        return from + 3 <= keyframe.size() ? from : keyframe.size();
    };
    for (auto at = start(0); at + 3 < keyframe.size(); at = start(at + 3)) {
        if ((keyframe[at + 3] & 0x1f) != 7)
            continue;
        const auto first = at + 3;
        auto       end   = start(first);
        while (end > first && keyframe[end - 1] == 0)  // the zeros of the next start code
            --end;
        if (const auto rewritten = withoutReordering(std::span{keyframe}.subspan(first, end - first))) {
            const auto from = keyframe.begin() + static_cast<std::ptrdiff_t>(first);
            const auto next = keyframe.erase(from, keyframe.begin() + static_cast<std::ptrdiff_t>(end));
            keyframe.insert(next, rewritten->begin(), rewritten->end());
        }
        return;
    }
}

}  // namespace webfront::video::detail
