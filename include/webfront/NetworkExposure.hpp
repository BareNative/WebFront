// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — core
// Role: What an application declares to be reached from another machine: its public origins, its clients and its transport (ADR-035).
// Thread: worker-safe | Alloc: heap-init
// LLM: declarations and their checks only; the server enforces them (ContentPolicy.hpp, http/HTTPServer.hpp). Never widen one to make a test pass

#pragma once

#include "ContentPolicy.hpp"
#include "ReadBinding.hpp"

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace webfront {

/// Who may connect to an application reached from another machine. WebFront verifies no identity: `byDeployment` and `anyone`
/// are the integrator's word, `pairing` admits whoever read an address of the application.
enum class ClientAdmission {
    undeclared,    ///< Refused at construction: there is no default.
    byDeployment,  ///< A reverse proxy or a VPN authenticates every client, and the listener is reached no other way.
    anyone,        ///< Every machine that reaches the listener may call the registered functions.
    pairing        ///< Nothing is served to a browser that NetworkExposure::pairing did not admit.
};

/// Admits the clients of an exposed application, request by request. webfront::Pairing (components/pairing/Pairing.hpp) is the
/// one WebFront has; the core holds none. Thread-safe.
class ClientGate {
public:
    struct Host {
        std::string                             port;     ///< The port listened on.
        std::vector<std::string>                publicOrigins;
        std::function<void(const std::string&)> revoked;  ///< Closes the pages of a client that is no longer admitted.
    };

    ClientGate()                             = default;
    ClientGate(const ClientGate&)            = delete;
    ClientGate& operator=(const ClientGate&) = delete;
    virtual ~ClientGate()                    = default;

    /// Called once, by the constructor of the application; throws when the gate has one already.
    virtual void attach(Host application) = 0;
    /// The application is being destroyed: no call to Host::revoked is running nor starts any more.
    virtual void detach() noexcept = 0;
    /// See http::ServerAccess::gate.
    [[nodiscard]] virtual http::GateAnswer answer(const http::Request& request, bool ownOrigin) = 0;
    /// Whether the client named by an earlier answer is still admitted. Must not call back.
    [[nodiscard]] virtual bool admits(const std::string& client) const = 0;
    /// What a frontend opens in place of `page` for its browser to be admitted, relative to the application's address.
    [[nodiscard]] virtual std::string entrance(std::string_view page) = 0;
};

/**
 * @brief The declaration of an application that other machines reach (ADR-035, docs/NETWORK_EXPOSURE.md).
 *
 * Required by a listener beyond the loopback, and by a loopback one that a reverse proxy publishes under another name. The
 * server then requires an `Origin` on the bridge and answers only the names declared here and the loopback ones.
 */
struct NetworkExposure {
    /// What the browsers show: "https://panel.example", "http://192.168.1.20:8080". They may open the bridge.
    std::vector<std::string> publicOrigins{};
    ClientAdmission          clients = ClientAdmission::undeclared;
    /// How the traffic is protected, in the words of WebFrontConfig::remoteFileTransport. May stay `refused` with the integrated
    /// TLS, which answers by itself. It opens no file: remoteFileTransport still decides that.
    RemoteFileTransport transport = RemoteFileTransport::refused;
    /// Required by ClientAdmission::pairing, and by it alone: a std::make_shared<webfront::Pairing>() that the application keeps.
    std::shared_ptr<ClientGate> pairing{};
};

namespace detail {

/// The normalized public origins of `exposure`; throws std::invalid_argument, naming what is missing or contradictory.
/// `secure`: the server itself speaks HTTPS.
inline std::vector<std::string> checkedPublicOrigins(const NetworkExposure& exposure, bool secure) {
    if (exposure.publicOrigins.empty())
        throw std::invalid_argument("WebFront: exposure.publicOrigins is empty: list the origins the browsers use, such as \"https://panel.example\"");
    if (exposure.clients == ClientAdmission::undeclared)
        throw std::invalid_argument("WebFront: exposure.clients is undeclared: choose ClientAdmission::pairing, byDeployment or anyone");
    if (exposure.clients == ClientAdmission::pairing && !exposure.pairing)
        throw std::invalid_argument("WebFront: exposure.pairing is empty: ClientAdmission::pairing needs a std::make_shared<webfront::Pairing>()");
    if (exposure.clients != ClientAdmission::pairing && exposure.pairing)
        throw std::invalid_argument("WebFront: exposure.pairing is set, but exposure.clients is not ClientAdmission::pairing");
    if (exposure.transport == RemoteFileTransport::loopbackAttested)
        throw std::invalid_argument("WebFront: exposure.transport cannot be loopbackAttested: the application is reached from other machines");
    if (exposure.transport == RemoteFileTransport::refused && !secure)
        throw std::invalid_argument("WebFront: exposure.transport is undeclared: choose httpsByDeployment, encryptedByDeployment or plaintextAccepted");
    std::vector<std::string> origins;
    for (const auto& text : exposure.publicOrigins) {
        auto origin = contentOrigin(text, true);
        if (!origin)
            throw std::invalid_argument("WebFront: invalid public origin: " + text);
        if ((secure || exposure.transport == RemoteFileTransport::httpsByDeployment) && !origin->starts_with("https://"))
            throw std::invalid_argument("WebFront: the transport is declared as HTTPS, but this public origin is not: " + text);
        origins.push_back(std::move(*origin));
    }
    return origins;
}

}  // namespace detail
}  // namespace webfront
