// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2022-01-16
//
// WebFront — http
// Role: The WebSocket frame (RFC 6455): its header and the buffers of a message, the unit the bridge hands to a transport.
// Thread: bridge-io | Alloc: unrestricted
// LLM: a Frame is also the message container of the bridge, whatever carries it; no socket and no sender here

#pragma once
#include "../tooling/Logger.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace webfront::websocket {
using Handle = uint32_t;

struct Header {
    static constexpr size_t              maxHeaderSize = 14;
    std::array<std::byte, maxHeaderSize> raw{};

    enum class Opcode {
        continuation,
        text,
        binary,
        reserved1,
        reserved2,
        reserved3,
        reserved4,
        reserved5,
        connectionClose,
        ping,
        pong,
        ctrl1,
        ctrl2,
        ctrl3,
        ctrl4,
        ctrl5,
    };

    [[nodiscard]] bool FIN() const {
        return test(0, 7);
    }
    [[nodiscard]] bool RSV1() const {
        return test(0, 6);
    }
    [[nodiscard]] bool RSV2() const {
        return test(0, 5);
    }
    [[nodiscard]] bool RSV3() const {
        return test(0, 4);
    }
    [[nodiscard]] Opcode opcode() const {
        return static_cast<Opcode>(std::to_integer<uint8_t>(raw[0] & std::byte(0b1111)));
    }
    [[nodiscard]] bool MASK() const {
        return test(1, 7);
    }
    [[nodiscard]] uint8_t payloadLenField() const {
        return std::to_integer<uint8_t>(raw[1] & std::byte(0b1111111));
    }
    [[nodiscard]] uint64_t extendedLenField() const {
        if (payloadLenField() < 126)
            return 0;
        auto s = [this](size_t i, uint8_t shift = 0) constexpr {
            return std::to_integer<uint64_t>(raw[i]) << shift;
        };
        return payloadLenField() == 126 ? s(2, 8) | s(3) : s(2, 56) | s(3, 48) | s(4, 40) | s(5, 32) | s(6, 24) | s(7, 16) | s(8, 8) | s(9, 0);
    }

    [[nodiscard]] size_t headerSize() const {
        if (payloadLenField() < 126)
            return MASK() ? 6 : 2;
        if (payloadLenField() == 126)
            return MASK() ? 8 : 4;
        return MASK() ? 14 : 10;
    }

    [[nodiscard]] std::array<std::byte, 4> maskingKey() const {
        if (!MASK())
            return {};
        auto index = headerSize() - 4;
        return {raw[index], raw[index + 1], raw[index + 2], raw[index + 3]};
    }

    [[nodiscard]] uint64_t payloadSize() const {
        auto len = payloadLenField();
        return len < 126 ? len : extendedLenField();
    }

    [[nodiscard]] uint64_t getFrameSize() const {
        return payloadSize() + headerSize();
    }

    void dump() const {
        log::debug("FIN:{} RSV1:{} RSV2:{} RSV3:{} opcode:{}", FIN(), RSV1(), RSV2(), RSV3(), static_cast<int>(opcode()));
        log::debug("-> MASK:{} payloadLenField:{} extendedLenField:{}", MASK(), +payloadLenField(), extendedLenField());
        auto k = maskingKey();
        log::debug("-> maskingKey:0x{:02x}{:02x}{:02x}{:02x} getPayloadSize:{} headerSize:{}",
                   std::to_integer<int>(k[0]),
                   std::to_integer<int>(k[1]),
                   std::to_integer<int>(k[2]),
                   std::to_integer<int>(k[3]),
                   payloadSize(),
                   headerSize());
    }

    /// @return true if first 'size' bytes constitute a complete header
    [[nodiscard]] bool isComplete(size_t size) const {
        if (size < 2)
            return false;
        return size >= headerSize();
    }

    void setFIN(bool set) {
        if (set)
            raw[0] |= std::byte(1 << 7);
        else
            raw[0] &= std::byte(0b1111111);
    }

    void setOpcode(Opcode code) {
        raw[0] &= std::byte(0b11110000);
        raw[0] |= static_cast<std::byte>(code);
    }

    void setPayloadSize(size_t size) {
        raw[1]     = (raw[1] & std::byte(0b10000000)) | std::byte(size < 126 ? size : size < 65536 ? 126 : 127);
        size_t len = size < 126 ? 0 : size < 65536 ? 2 : 8;
        for (size_t i = 0; i < len; ++i)
            raw[2 + i] = std::byte(size >> (8 * (len - i - 1)));
    }

protected:
    bool test(size_t index, uint8_t bit) const {
        return std::to_integer<bool>(raw[index] & std::byte(1 << bit));
    }
};

struct CloseEvent {
    uint16_t    status;
    std::string reason;
};

template <typename Net>
struct Frame : public Header {
    Frame(std::string_view text) {
        setFIN(true);
        setOpcode(Opcode::text);
        setPayloadSize(text.size());
        borrowedBuffers.emplace_back(reinterpret_cast<const std::byte*>(text.data()), text.size());
    }

    Frame(std::span<const std::byte> dataHead, std::span<const std::byte> dataNext = {}) {
        setFIN(true);
        setOpcode(Opcode::binary);
        setPayloadSize(dataHead.size() + dataNext.size());
        borrowedBuffers.emplace_back(dataHead);
        if (!dataNext.empty())
            borrowedBuffers.emplace_back(dataNext);
    }

    Frame(const Frame&)            = delete;
    Frame& operator=(const Frame&) = delete;
    Frame(Frame&&)                 = default;
    Frame& operator=(Frame&&)      = default;

    [[nodiscard]] size_t size() const {
        return payloadSize();
    };

    std::vector<typename Net::ConstBuffer> toBuffers() const {
        std::vector<typename Net::ConstBuffer> buffers;
        auto                                   appendPayload = [&buffers](const auto& source) {
            for (const auto& buffer : source)
                buffers.emplace_back(buffer.data(), buffer.size());
        };
        // freeze() moves the payload from borrowedBuffers into ownedBuffers, so only one of the two holds it.
        buffers.reserve((ownedBuffers.empty() ? borrowedBuffers.size() : ownedBuffers.size()) + 1);
        buffers.emplace_back(raw.data(), headerSize());
        if (ownedBuffers.empty())
            appendPayload(borrowedBuffers);
        else
            appendPayload(ownedBuffers);
        return buffers;
    }

    void freeze() {
        if (borrowedBuffers.empty())
            return;
        ownedBuffers.clear();
        ownedBuffers.reserve(borrowedBuffers.size());
        for (const auto buffer : borrowedBuffers)
            ownedBuffers.emplace_back(buffer.begin(), buffer.end());
        borrowedBuffers.clear();
    }

    /// Owns the payload once, then shares the frame: several connections may write it, none copies it.
    [[nodiscard]] std::shared_ptr<const Frame> share() && {
        freeze();
        return std::make_shared<const Frame>(std::move(*this));
    }

    /// Calls `visit` with each buffer of the payload, in order and without the WebSocket header: the message itself,
    /// for a transport that does not frame it as a WebSocket does.
    template <typename Visitor>
    void visitPayload(Visitor&& visit) const {
        if (ownedBuffers.empty()) {
            for (const auto buffer : borrowedBuffers)
                visit(buffer);
        } else {
            for (const auto& buffer : ownedBuffers)
                visit(std::span<const std::byte>(buffer));
        }
    }

    /// @return size of added buffer
    size_t addBuffer(std::span<const std::byte> buffer) {
        // Sizes only: a payload can carry a credential (a binding secret, a read URL), which no log may receive.
        log::debug("frame::addBuffer {} bytes", buffer.size());
        setPayloadSize(payloadSize() + buffer.size());
        borrowedBuffers.emplace_back(buffer);
        return buffer.size();
    }

private:
    std::vector<std::span<const std::byte>> borrowedBuffers;
    std::vector<std::vector<std::byte>>     ownedBuffers;
};

}  // namespace webfront::websocket
