// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-27
//
// WebFront — tests/unit
// Role: A file provider whose open or read blocks delays neither the embedded resources, the bridge handshake nor the server's thread (#1247).
// Thread: bridge-io | Alloc: unrestricted
// LLM: a real server without a socket, asked over its internal connections; POSIX only

#include <webfront/http/HTTPServer.hpp>
#include <webfront/http/InternalExchange.hpp>
#include <webfront/networking/TCPNetworkingStdnet.hpp>
#include <webfront/system/DefaultFS.hpp>
#include <webfront/testing/Bdd.hpp>

#if !defined(_WIN32)

    #include <atomic>
    #include <chrono>
    #include <condition_variable>
    #include <future>
    #include <mutex>
    #include <string>
    #include <thread>

using namespace webfront;
using namespace webfront::bdd;
using namespace std::chrono_literals;

namespace {

/// Where the slow provider waits, until the scenario opens it.
struct Gate {
    std::mutex              mutex;
    std::condition_variable changed;
    bool                    closed  = true;
    int                     waiting = 0;
    std::atomic<int>        inside{0}, mostAtOnce{0};

    void wait() {
        std::unique_lock lock(mutex);
        ++waiting;
        changed.notify_all();
        changed.wait(lock, [this] {
            return !closed;
        });
        --waiting;
    }
    void awaitWaiter() {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 10s, [this] {
            return waiting > 0;
        }));
    }
    void open() {
        std::lock_guard lock(mutex);
        closed = false;
        changed.notify_all();
    }
    void reset() {
        std::lock_guard lock(mutex);
        closed     = true;
        mostAtOnce = 0;
    }
};
Gate gate;

/// Content of unknown size whose first read waits at the gate.
class SlowSource : public fs::ByteSource {
public:
    std::size_t read(std::span<char> buffer) override {
        if (done)
            return 0;
        gate.wait();
        done                            = true;
        constexpr std::string_view text = "late read";
        std::copy(text.begin(), text.end(), buffer.begin());
        return text.size();
    }
    [[nodiscard]] std::optional<std::uint64_t> size() const override {
        return {};
    }
    [[nodiscard]] bool seek(std::uint64_t) override {
        return false;
    }

private:
    bool done = false;
};

/// A provider that may wait: `slow-open.txt` blocks in open(), `slow-read.txt` in its first read.
struct SlowFS {
    explicit SlowFS(std::filesystem::path) { }
    [[nodiscard]] bool opensMayWait(const std::filesystem::path&) const {
        return true;
    }
    std::optional<fs::File> open(std::filesystem::path path) {
        const auto name = path.generic_string();
        if (name == "slow-read.txt")
            return fs::File{std::make_unique<SlowSource>()};
        if (name != "slow-open.txt")
            return {};
        const int now = ++gate.inside;
        if (now > gate.mostAtOnce)
            gate.mostAtOnce = now;
        gate.wait();
        --gate.inside;
        static constexpr std::array<std::uint64_t, 1> data{0x6f70656e00000000};  // "open", most significant byte first
        return fs::File{std::span<const std::uint64_t>{data}, 4};
    }
};

using Files  = fs::Multi<fs::detail::ProtectedWebFrontJsFS, SlowFS, fs::IndexFS>;
using Server = http::Server<networking::TCPStdnet, Files>;

struct Running {
    Server      server{"127.0.0.1", "0", std::filesystem::path{}, ContentPolicy{}, {}, {}, http::ServerAccess{.listen = false}};
    std::thread thread{[this] {
        server.run();
    }};

    Running() {
        gate.reset();
    }
    ~Running() {
        gate.open();
        server.stop();
        if (thread.joinable())
            thread.join();
        server.drain();
    }

    std::future<http::InternalResponse> get(std::string target) {
        return std::async(std::launch::async, [this, target = std::move(target)] {
            return http::exchange(server.openInternalConnection(), {.target = target});
        });
    }

    /// The status line of a WebSocket upgrade: the first message of the bridge.
    std::string upgrade() {
        const int                                descriptor = server.openInternalConnection();
        const http::internal::InternalConnection connection(descriptor);
        connection.send("GET / HTTP/1.1\r\nHost: app\r\nOrigin: webfront://app\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
        std::string received;
        while (received.find("\r\n") == std::string::npos && connection.receive(received)) { }
        return received.substr(0, received.find("\r\n"));
    }
};

/// Declared after the pending requests: opens the gate before their futures wait for them, when a requirement fails.
struct Release {
    ~Release() {
        gate.open();
    }
};

bool arrives(std::future<http::InternalResponse>& response) {
    return response.wait_for(10s) == std::future_status::ready;
}

}  // namespace

const Scenario blockedOpen{"A provider blocked in open() delays no embedded resource and no bridge handshake", {"direct"}, [] {
                               Running running;
                               auto    slow = running.get("/slow-open.txt");
                               Release release;
                               gate.awaitWaiter();

                               auto    script = running.get("/WebFront.js");
                               Release release_script;
                               require(arrives(script));
                               requireEqual(script.get().status, 200);
                               requireEqual(running.upgrade(), std::string("HTTP/1.1 101 Switching Protocols"));

                               auto    second = running.get("/slow-open.txt");
                               Release release_second;
                               std::this_thread::sleep_for(100ms);
                               gate.open();
                               require(arrives(slow) && arrives(second));
                               requireEqual(slow.get().body, std::string("open"));
                               requireEqual(second.get().body, std::string("open"));
                               requireEqual(gate.mostAtOnce.load(), 1);  // the thread contract of the providers
                           }};

const Scenario blockedRead{"A provider blocked while a file is read whole delays no embedded resource", {"direct"}, [] {
                               Running running;
                               auto    slow = running.get("/slow-read.txt");
                               Release release;
                               gate.awaitWaiter();

                               auto    script = running.get("/WebFront.js");
                               Release release_script;
                               require(arrives(script));
                               requireEqual(script.get().status, 200);

                               gate.open();
                               require(arrives(slow));
                               requireEqual(slow.get().body, std::string("late read"));
                           }};

const Scenario shutdownWhileOpening{"A server is not destroyed before a blocked open() returns", {"direct"}, [] {
                                        Running running;
                                        // The error is caught in its own thread: ThreadSanitizer does not see libc++abi count the references
                                        // of an exception, and reports its release there after a read here.
                                        auto    slow = std::async(std::launch::async, [&running] {
                                            try {
                                                static_cast<void>(http::exchange(running.server.openInternalConnection(), {.target = "/slow-open.txt"}));
                                                return false;
                                            } catch (const std::exception&) {
                                                return true;
                                            }
                                        });
                                        Release release;
                                        gate.awaitWaiter();

                                        running.server.stop();
                                        running.thread.join();
                                        auto drained = std::async(std::launch::async, [&running] {
                                            running.server.drain();
                                        });
                                        require(drained.wait_for(200ms) == std::future_status::timeout);
                                        gate.open();
                                        require(drained.wait_for(10s) == std::future_status::ready);
                                        drained.get();
                                        // The connection was closed without an answer.
                                        require(slow.wait_for(10s) == std::future_status::ready);
                                        require(slow.get());
                                    }};

/// A provider that does not declare it may wait keeps being called on the server's thread.
struct PlainFS {
    static inline std::atomic<std::thread::id> askedOn{};
    explicit PlainFS(std::filesystem::path) { }
    std::optional<fs::File> open(std::filesystem::path) {
        askedOn = std::this_thread::get_id();
        return {};
    }
};

/// A provider of the application built over a Multi, with its own open(): it has given no agreement.
using SlowMulti = fs::Multi<SlowFS>;
struct DerivedFS : SlowMulti {
    using SlowMulti::SlowMulti;
};

const Scenario derivedProviders{"A class derived from fs::Multi does not inherit the agreement of its providers", [] {
                                    const std::filesystem::path path{"any.txt"};
                                    require(fs::opensMayWait(SlowMulti{std::filesystem::path{}}, path));
                                    require(!fs::opensMayWait(DerivedFS{std::filesystem::path{}}, path));
                                }};

const Scenario threadOfProviders{"A provider is called off the server's thread only when it declares it may wait", {"direct"}, [] {
                                     using Mixed = fs::Multi<fs::Multi<PlainFS, SlowFS>, fs::IndexFS>;  // nested: each keeps its thread
                                     http::Server<networking::TCPStdnet, Mixed>
                                         server{"127.0.0.1", "0", std::filesystem::path{}, ContentPolicy{}, {}, {}, http::ServerAccess{.listen = false}};
                                     std::thread thread{[&server] {
                                         server.run();
                                     }};
                                     const auto  serverThread = thread.get_id();
                                     const auto  response     = http::exchange(server.openInternalConnection(), {.target = "/absent.txt"});
                                     server.stop();
                                     thread.join();
                                     server.drain();
                                     requireEqual(response.status, 404);
                                     require(PlainFS::askedOn.load() == serverThread);
                                 }};

#endif
