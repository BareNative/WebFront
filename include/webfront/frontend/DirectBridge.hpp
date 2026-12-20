// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — frontend
// Role: The bridge of a direct view over the string messages of its engine: several connections of one page, one channel.
// Thread: ui-loop | Alloc: unrestricted
// LLM: toolkit-independent; everything but the hand-off of DirectAccess::Send runs on the adapter's interface thread

#pragma once

#include "../ViewAssociation.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace webfront::frontend::detail {

/**
 * @brief Carries the bridge of a direct view over a message handler that exchanges strings (ADR-017).
 *
 * An engine such as WebKitGTK gives its page one way to reach the host, a message that is answered: a string in, a
 * string back. This class turns it into the channel `WebFront.js` expects (channelScript) and into the connections the
 * application sees, one per `WebFrontBridge` of the page.
 *
 * What the page posts, one character of operation, the number of the connection, then:
 * - `o<n>`: a connection opens;
 * - `m<n>:<bytes>`: a message of the bridge, each byte a character of the string;
 * - `c<n>`: the page closed the connection;
 * - `p`: the page waits for what the application sends. It is answered when there is something, with every record
 *   pending (a message is taken by the page then, and the application may send the next one of that connection): `m<n>:<length>:<bytes>` for a message, `x<n>:`
 * when the application closed the connection. The page asks again at once, so one request is pending while a connection is open.
 *
 * An engine that carries bytes (Android's WebView with `WEB_MESSAGE_ARRAY_BUFFER`) posts the same operations as binary frames, which
 * postedBinary() takes and answers in bytes, with no character conversion; the records are kept in one form and rendered in the one asked for.
 *
 * The other messages are answered with an empty string at once. Strings cross as UTF-8 on this side: a byte above 127 is
 * two bytes of it, which bytesOf() and textOf() convert. The adapter must give the handler to the main frame of the
 * direct origin only; this class cannot tell who posts.
 */
class DirectBridge : public std::enable_shared_from_this<DirectBridge> {
public:
    /// Answers one message of the page with a string, on the interface thread.
    using Reply = std::function<void(std::string)>;
    /// Runs its argument on the interface thread of the adapter, from any thread.
    using ToInterfaceThread = std::function<void(std::function<void()>)>;

    [[nodiscard]] static std::shared_ptr<DirectBridge> create(std::shared_ptr<const DirectAccess> way, ToInterfaceThread toInterfaceThread) {
        if (!way || !way->openBridge || !toInterfaceThread)
            throw std::invalid_argument("A direct bridge needs the access of the application and the interface thread of the adapter");
        return std::shared_ptr<DirectBridge>(new DirectBridge(std::move(way), std::move(toInterfaceThread)));
    }

    /// On the interface thread: a message the page posted, as UTF-8, and how to answer it. `reply` is called exactly once,
    /// now or, for a request that waits, when the application sends something or the bridge closes.
    void posted(std::string_view message, Reply reply) {
        dispatch(false, message, std::move(reply));
    }

    /// On the interface thread: a message the page posted as bytes (an engine that carries an ArrayBuffer, Android's WebView), and how to
    /// answer it with bytes. The frame is `<operation><number as 4 bytes, least significant first><payload>`: the operations are those of
    /// `posted()`, the payload of `m` being the message itself. The answer to `p` is the records pending, each `m<number><length><bytes>`
    /// (the numbers and the length on 4 bytes) or `x<number>`; any other answer is empty. Nothing is converted: a byte is a byte.
    void postedBinary(std::string_view frame, Reply reply) {
        dispatch(true, frame, std::move(reply));
    }

    /// On the interface thread: the document that held the connections is gone (another one was committed, the web
    /// process ended). Every connection is reported closed to the application and the request that waited is released;
    /// the next document opens its own.
    void documentGone() {
        const auto open = std::move(connections);
        connections.clear();
        for (const auto& [number, connection] : open)
            connection.closed();
        outbox.clear();
        // What the former document never asked for is lost with it.
        for (auto& dropped : std::exchange(unacknowledged, {}))
            dropped(std::make_error_code(std::errc::not_connected));
        if (auto pending = std::exchange(waiting, nullptr))
            pending({});
    }

    /// On the interface thread: the view is going away. As documentGone(), and nothing is accepted any more. Safe to repeat.
    void close() {
        if (std::exchange(closedForGood, true))
            return;
        documentGone();
    }

    /// The connections the page has open, for the tests and the diagnostics.
    [[nodiscard]] std::size_t connectionCount() const noexcept {
        return connections.size();
    }

    /// The bytes a string of the page stands for: each character below 256 is one byte. Nothing for a string that holds
    /// another character or is not UTF-8: the bridge never posts one.
    [[nodiscard]] static std::optional<std::vector<std::byte>> bytesOf(std::string_view utf8) {
        std::vector<std::byte> bytes;
        bytes.reserve(utf8.size());
        for (std::size_t index = 0; index < utf8.size(); ++index) {
            const auto lead = static_cast<unsigned char>(utf8[index]);
            if (lead < 0x80) {
                bytes.push_back(static_cast<std::byte>(lead));
                continue;
            }
            // U+0080 to U+00FF: 110000xx 10xxxxxx.
            if ((lead != 0xC2 && lead != 0xC3) || index + 1 == utf8.size())
                return {};
            const auto next = static_cast<unsigned char>(utf8[++index]);
            if ((next & 0xC0) != 0x80)
                return {};
            bytes.push_back(static_cast<std::byte>(((lead & 0x03) << 6) | (next & 0x3F)));
        }
        return bytes;
    }

    /// Appends to `text` the UTF-8 of the string whose characters are these bytes.
    static void appendText(std::string& text, std::span<const std::byte> bytes) {
        for (const auto byte : bytes) {
            const auto value = static_cast<unsigned char>(byte);
            if (value < 0x80) {
                text.push_back(static_cast<char>(value));
            } else {
                text.push_back(static_cast<char>(0xC0 | (value >> 6)));
                text.push_back(static_cast<char>(0x80 | (value & 0x3F)));
            }
        }
    }

    /**
     * @brief The script an adapter runs at the start of the main document, before any script of the page: it defines the
     * channel `WebFront.js` takes (`__webfrontChannel`) over the message handler `handlerName`.
     *
     * The handler's name is a secret of the launch: a page cannot list the handlers of its window, so a frame that was
     * not given the name cannot post to it. The script defines nothing outside the main frame of the direct origin, and
     * keeps the handler in its closure, out of the page's reach once `WebFront.js` has taken the channel.
     */
    [[nodiscard]] static std::string channelScript(std::string_view handlerName, std::string_view origin) {
        return channelScriptOver(R"JS(    const handler = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers["@HANDLER@"];
    if (!handler) return;
)JS",
                                 textProtocol(),
                                 handlerName,
                                 origin);
    }

    /**
     * @brief The same channel over a port that posts strings and receives them as events (Android's `addWebMessageListener`: an
     * object `window[portName]` with `postMessage(string)` and `onmessage`), the way an engine without a reply to a message
     * gives a page its host.
     *
     * Each request carries a number of its own: `<number>|<message>` goes out, and the host answers `<number>|<answer>`, or
     * `<number>!<reason>` for a request it refused (the Promise rejects, as the answer to a refused message does in WebKit).
     * The port is taken out of the window once the script holds it, so the page's own scripts do not find it where they look
     * for the names of its objects.
     */
    [[nodiscard]] static std::string channelScriptOverPort(std::string_view portName, std::string_view origin) {
        return channelScriptOver(R"JS(    const port = window["@HANDLER@"];
    if (!port || typeof port.postMessage !== "function") return;
    const pending = new Map();
    let serial = 0;
    port.onmessage = event => {
        const text = String(event.data);
        const cut = text.search(/[|!]/);
        const settle = pending.get(Number(text.slice(0, cut)));
        if (!settle) return;
        pending.delete(Number(text.slice(0, cut)));
        if (text[cut] === "|") settle.resolve(text.slice(cut + 1)); else settle.reject(new Error(text.slice(cut + 1)));
    };
    const handler = {
        postMessage(text) {
            return new Promise((resolve, reject) => {
                const number = ++serial;
                pending.set(number, {resolve, reject});
                try { port.postMessage(number + "|" + text); } catch (error) { pending.delete(number); reject(error); }
            });
        },
    };
    try { delete window["@HANDLER@"]; } catch (error) { }
)JS",
                                 textProtocol(),
                                 portName,
                                 origin);
    }

    /**
     * @brief The same channel over a port that posts and receives ArrayBuffers (Android's `addWebMessageListener` where the WebView has
     * `WEB_MESSAGE_ARRAY_BUFFER`): the bytes of a message cross as bytes, with no conversion to characters, which the measures of ADR-017 found
     * several times faster from 256 KiB. The host is answered through `postedBinary()`.
     *
     * Each request is `<number as 4 bytes, least significant first><the frame of postedBinary()>` and is answered by the same number, a
     * status byte (`|` an answer, `!` a refusal whose payload is its reason in UTF-8) and the payload.
     */
    [[nodiscard]] static std::string channelScriptOverBinaryPort(std::string_view portName, std::string_view origin) {
        return channelScriptOver(R"JS(    const port = window["@HANDLER@"];
    if (!port || typeof port.postMessage !== "function") return;
    const pending = new Map();
    let serial = 0;
    port.onmessage = event => {
        if (!(event.data instanceof ArrayBuffer) || event.data.byteLength < 5) return;
        const view = new DataView(event.data);
        const number = view.getUint32(0, true);
        const settle = pending.get(number);
        if (!settle) return;
        pending.delete(number);
        const payload = new Uint8Array(event.data, 5);
        if (view.getUint8(4) === 0x7C) settle.resolve(payload); else settle.reject(new Error(new TextDecoder().decode(payload)));
    };
    const handler = {
        postMessage(bytes) {
            return new Promise((resolve, reject) => {
                const number = (++serial) >>> 0;
                const message = new Uint8Array(4 + bytes.length);
                new DataView(message.buffer).setUint32(0, number, true);
                message.set(bytes, 4);
                pending.set(number, {resolve, reject});
                try { port.postMessage(message.buffer); } catch (error) { pending.delete(number); reject(error); }
            });
        },
    };
    try { delete window["@HANDLER@"]; } catch (error) { }
)JS",
                                 binaryProtocol(),
                                 portName,
                                 origin);
    }

private:
    [[nodiscard]] static std::string_view textProtocol() {
        static constexpr std::string_view script = R"JS(
    const carriers = new Map();
    let lastNumber = 0;
    let waiting = false;
    const textOf = bytes => {
        let text = "";
        for (let start = 0; start < bytes.length; start += 8192)
            text += String.fromCharCode.apply(null, bytes.subarray(start, start + 8192));
        return text;
    };
    const bytesOf = text => {
        const bytes = new Uint8Array(text.length);
        for (let index = 0; index < text.length; ++index) bytes[index] = text.charCodeAt(index);
        return bytes;
    };
    const ended = (carrier, wasClean, reason) => {
        if (carrier.readyState === 3) return;
        carrier.readyState = 3;
        if (carrier.onclose) carrier.onclose({wasClean, code: wasClean ? 1000 : 1006, reason});
    };
    const lost = () => {
        const open = Array.from(carriers.values());
        carriers.clear();
        for (const carrier of open) ended(carrier, false, "view channel lost");
    };
    const deliver = records => {
        let cursor = 0;
        while (cursor < records.length) {
            const kind = records[cursor];
            const colon = records.indexOf(":", cursor);
            const carrier = carriers.get(Number(records.slice(cursor + 1, colon)));
            if (kind === "x") {
                cursor = colon + 1;
                if (carrier) {
                    carriers.delete(carrier.number);
                    ended(carrier, true, "closed by the application");
                }
                continue;
            }
            const lengthEnd = records.indexOf(":", colon + 1);
            const length = Number(records.slice(colon + 1, lengthEnd));
            const body = records.slice(lengthEnd + 1, lengthEnd + 1 + length);
            cursor = lengthEnd + 1 + length;
            if (carrier && carrier.readyState === 1 && carrier.onmessage) carrier.onmessage({data: bytesOf(body).buffer});
        }
    };
    const wait = () => {
        if (waiting || carriers.size === 0) return;
        waiting = true;
        handler.postMessage("p").then(records => {
            waiting = false;
            if (typeof records === "string" && records.length) deliver(records);
            wait();
        }, () => {
            waiting = false;
            lost();
        });
    };
    const channel = {
        connect() {
            const carrier = {
                number: ++lastNumber,
                readyState: 0,
                onopen: null, onmessage: null, onclose: null, onerror: null,
                send(data) {
                    if (carrier.readyState !== 1) throw new DOMException("The view channel is not open", "InvalidStateError");
                    const bytes = data instanceof ArrayBuffer ? new Uint8Array(data) : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
                    handler.postMessage("m" + carrier.number + ":" + textOf(bytes)).catch(lost);
                },
                close() {
                    if (carrier.readyState >= 2) return;
                    carrier.readyState = 2;  // closing: an opening still on its way must not open it
                    carriers.delete(carrier.number);
                    handler.postMessage("c" + carrier.number).catch(() => {});
                    // As a WebSocket does: the closure is reported after close() returned.
                    setTimeout(() => ended(carrier, true, ""));
                },
            };
            carriers.set(carrier.number, carrier);
            handler.postMessage("o" + carrier.number).then(() => {
                if (carrier.readyState !== 0) return;
                carrier.readyState = 1;
                if (carrier.onopen) carrier.onopen();
                wait();
            }, () => {
                carriers.delete(carrier.number);
                if (carrier.onerror) carrier.onerror();
                ended(carrier, false, "view channel refused");
            });
            return carrier;
        },
    };)JS";
        return script;
    }

    [[nodiscard]] static std::string_view binaryProtocol() {
        static constexpr std::string_view script = R"JS(
    const carriers = new Map();
    let lastNumber = 0;
    let waiting = false;
    const frameOf = (operation, number, payload) => {
        const frame = new Uint8Array(5 + (payload ? payload.byteLength : 0));
        frame[0] = operation.charCodeAt(0);
        new DataView(frame.buffer).setUint32(1, number, true);
        if (payload) frame.set(payload, 5);
        return frame;
    };
    const ended = (carrier, wasClean, reason) => {
        if (carrier.readyState === 3) return;
        carrier.readyState = 3;
        if (carrier.onclose) carrier.onclose({wasClean, code: wasClean ? 1000 : 1006, reason});
    };
    const lost = () => {
        const open = Array.from(carriers.values());
        carriers.clear();
        for (const carrier of open) ended(carrier, false, "view channel lost");
    };
    const deliver = records => {
        const view = new DataView(records.buffer, records.byteOffset, records.byteLength);
        let cursor = 0;
        while (cursor + 5 <= records.length) {
            const kind = records[cursor];
            const carrier = carriers.get(view.getUint32(cursor + 1, true));
            if (kind === 0x78) {
                cursor += 5;
                if (carrier) {
                    carriers.delete(carrier.number);
                    ended(carrier, true, "closed by the application");
                }
                continue;
            }
            if (cursor + 9 > records.length) return;
            const length = view.getUint32(cursor + 5, true);
            const start = cursor + 9;
            if (start + length > records.length) return;
            cursor = start + length;
            if (carrier && carrier.readyState === 1 && carrier.onmessage)
                carrier.onmessage({data: records.buffer.slice(records.byteOffset + start, records.byteOffset + start + length)});
        }
    };
    const wait = () => {
        if (waiting || carriers.size === 0) return;
        waiting = true;
        handler.postMessage(frameOf("p", 0)).then(records => {
            waiting = false;
            if (records && records.length) deliver(records);
            wait();
        }, () => {
            waiting = false;
            lost();
        });
    };
    const channel = {
        connect() {
            const carrier = {
                number: ++lastNumber,
                readyState: 0,
                onopen: null, onmessage: null, onclose: null, onerror: null,
                send(data) {
                    if (carrier.readyState !== 1) throw new DOMException("The view channel is not open", "InvalidStateError");
                    const bytes = data instanceof ArrayBuffer ? new Uint8Array(data) : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
                    handler.postMessage(frameOf("m", carrier.number, bytes)).catch(lost);
                },
                close() {
                    if (carrier.readyState >= 2) return;
                    carrier.readyState = 2;  // closing: an opening still on its way must not open it
                    carriers.delete(carrier.number);
                    handler.postMessage(frameOf("c", carrier.number)).catch(() => {});
                    // As a WebSocket does: the closure is reported after close() returned.
                    setTimeout(() => ended(carrier, true, ""));
                },
            };
            carriers.set(carrier.number, carrier);
            handler.postMessage(frameOf("o", carrier.number)).then(() => {
                if (carrier.readyState !== 0) return;
                carrier.readyState = 1;
                if (carrier.onopen) carrier.onopen();
                wait();
            }, () => {
                carriers.delete(carrier.number);
                if (carrier.onerror) carrier.onerror();
                ended(carrier, false, "view channel refused");
            });
            return carrier;
        },
    };)JS";
        return script;
    }

    [[nodiscard]] static std::string
    channelScriptOver(std::string_view lookup, std::string_view protocol, std::string_view handlerName, std::string_view origin) {
        std::string script = R"JS((() => {
    if (location.origin !== "@ORIGIN@" || window.top !== window) return;
@LOOKUP@)JS";
        script            += protocol;
        script            += R"JS(
    Object.defineProperty(window, "__webfrontChannel", {value: channel, configurable: true, enumerable: false, writable: false});
})();)JS";
        const auto put     = [&script](std::string_view mark, std::string_view value) {
            for (auto at = script.find(mark); at != std::string::npos; at = script.find(mark, at + value.size()))
                script.replace(at, mark.size(), value);
        };
        // Both values are made by WebFront (hexadecimal characters, a fixed origin): refuse anything that could end a string.
        const auto plain = [](std::string_view text) {
            return text.find_first_of("\"\\\r\n<") == std::string_view::npos;
        };
        if (handlerName.empty() || !plain(handlerName) || !plain(origin))
            throw std::invalid_argument("A direct channel needs a plain handler name and origin");
        put("@LOOKUP@", lookup);
        put("@HANDLER@", handlerName);
        put("@ORIGIN@", origin);
        return script;
    }

    struct Record {
        char                   operation;  // 'm' a message of the application, 'x' a connection it closed
        std::uint32_t          number;
        std::vector<std::byte> payload;
    };

    static void appendNumber(std::string& bytes, std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8)
            bytes.push_back(static_cast<char>((value >> shift) & 0xFF));
    }

    /// The records the page asked for, as the text protocol writes them or as bytes.
    static std::string render(const std::vector<Record>& records, bool binary) {
        std::string out;
        for (const auto& record : records) {
            out.push_back(record.operation);
            if (binary) {
                appendNumber(out, record.number);
                if (record.operation == 'm') {
                    appendNumber(out, static_cast<std::uint32_t>(record.payload.size()));
                    out.append(reinterpret_cast<const char*>(record.payload.data()), record.payload.size());
                }
            } else {
                out += std::to_string(record.number);
                out.push_back(':');
                if (record.operation == 'm') {
                    out += std::to_string(record.payload.size());
                    out.push_back(':');
                    appendText(out, record.payload);
                }
            }
        }
        return out;
    }

    void dispatch(bool binary, std::string_view message, Reply reply) {
        if (closedForGood || message.empty())
            return reply({});
        const char             operation = message.front();
        std::uint32_t          number    = 0;
        std::vector<std::byte> payload;
        bool                   hasPayload = false;
        if (binary) {
            if (message.size() < 5)
                return reply({});
            for (std::size_t index = 0; index < 4; ++index)
                number |= static_cast<std::uint32_t>(static_cast<unsigned char>(message[1 + index])) << (8 * index);
            const auto* first = reinterpret_cast<const std::byte*>(message.data()) + 5;
            payload.assign(first, first + (message.size() - 5));  // an empty payload (open, close, poll) copies nothing
            hasPayload = true;
        }
        if (operation == 'p') {
            // A page has one request pending: an earlier one that is still there is released empty.
            if (auto earlier = std::exchange(waiting, std::move(reply)))
                earlier({});
            waitingBinary = binary;
            flush();
            return;
        }
        if (!binary) {
            const auto rest   = message.substr(1);
            const auto colon  = rest.find(':');
            const auto digits = rest.substr(0, colon);
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), number);
            if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size())
                return reply({});
            if (operation == 'm' && colon != std::string_view::npos)
                if (auto bytes = bytesOf(rest.substr(colon + 1))) {
                    payload    = std::move(*bytes);
                    hasPayload = true;
                }
        }
        switch (operation) {
            case 'o':
                open(number);
                break;
            case 'm':
                if (const auto found = connections.find(number); found != connections.end() && hasPayload)
                    found->second.receive(std::move(payload));
                break;
            case 'c':
                if (const auto found = connections.find(number); found != connections.end()) {
                    const auto gone = std::move(found->second);
                    connections.erase(found);
                    gone.closed();
                }
                break;
            default:
                break;
        }
        reply({});
        flush();  // a connection the application refused is told so through the request that waits
    }

    struct Connection {
        std::function<void(std::vector<std::byte>)> receive;
        std::function<void()>                       closed;
        /// Never given twice: the page numbers its connections from 1 in each document, so a number alone does not tell
        /// the connection of a former document from the one that took its number.
        std::uint64_t identity = 0;
    };

    std::shared_ptr<const DirectAccess> access;
    ToInterfaceThread                   deliver;
    std::map<std::uint32_t, Connection> connections;
    std::vector<Record>                 outbox;   // the records the page has not asked for yet
    Reply                               waiting;  // the request of the page that waits for them
    bool                                waitingBinary = false;
    bool                                closedForGood = false;
    std::uint64_t                       lastIdentity  = 0;
    /// The outcome of each message in the outbox, told when the page takes them.
    std::vector<std::function<void(std::error_code)>> unacknowledged;

    DirectBridge(std::shared_ptr<const DirectAccess> way, ToInterfaceThread toInterfaceThread)
        : access(std::move(way)), deliver(std::move(toInterfaceThread)) { }

    void open(std::uint32_t number) {
        if (connections.contains(number))
            return;
        const auto identity = ++lastIdentity;
        try {
            // What the application sends leaves its own thread here and joins the interface thread, where the page is.
            auto bridge = access->openBridge(
                [weak = weak_from_this(), post = deliver, number, identity](std::vector<std::byte> message, std::function<void(std::error_code)> done) {
                    post([weak, number, identity, message = std::move(message), done = std::move(done)]() mutable {
                        const auto self = weak.lock();
                        if (!self || !self->holds(number, identity))
                            return done(std::make_error_code(std::errc::not_connected));
                        self->outbox.push_back({'m', number, std::move(message)});
                        // Taken when the page is handed the record, not before: a page that stops asking holds the
                        // writes of the application back, one message per connection, instead of filling this buffer.
                        self->unacknowledged.push_back(std::move(done));
                        self->flush();
                    });
                },
                [weak = weak_from_this(), post = deliver, number, identity] {
                    post([weak, number, identity] {
                        const auto self = weak.lock();
                        // Closed by the page, nothing to tell it; closed by the application, the page learns it.
                        if (!self || !self->holds(number, identity))
                            return;
                        self->connections.erase(number);
                        self->outbox.push_back({'x', number, {}});
                        self->flush();
                    });
                });
            connections.emplace(number, Connection{std::move(bridge.receive), std::move(bridge.closed), identity});
        } catch (const std::exception&) {
            // The application is gone: the page is told that the connection closed.
            outbox.push_back({'x', number, {}});
        }
    }

    /// Whether the connection `number` is still the one that was opened as `identity`.
    [[nodiscard]] bool holds(std::uint32_t number, std::uint64_t identity) const {
        const auto found = connections.find(number);
        return found != connections.end() && found->second.identity == identity;
    }

    void flush() {
        if (!waiting || outbox.empty())
            return;
        auto reply = std::exchange(waiting, nullptr);
        reply(render(std::exchange(outbox, {}), waitingBinary));
        for (auto& taken : std::exchange(unacknowledged, {}))
            taken({});
    }
};

}  // namespace webfront::frontend::detail
