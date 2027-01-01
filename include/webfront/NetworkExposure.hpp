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

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace webfront {

/// Who may connect to an application reached from another machine. WebFront verifies no identity: both answers are the
/// integrator's word.
enum class ClientAdmission {
    undeclared,    ///< Refused at construction: there is no default.
    byDeployment,  ///< A reverse proxy or a VPN authenticates every client, and the listener is reached no other way.
    anyone         ///< Every machine that reaches the listener may call the registered functions.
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
};

namespace detail {

/// The normalized public origins of `exposure`; throws std::invalid_argument, naming what is missing or contradictory.
/// `secure`: the server itself speaks HTTPS.
inline std::vector<std::string> checkedPublicOrigins(const NetworkExposure& exposure, bool secure) {
    if (exposure.publicOrigins.empty())
        throw std::invalid_argument("WebFront: exposure.publicOrigins is empty: list the origins the browsers use, such as \"https://panel.example\"");
    if (exposure.clients == ClientAdmission::undeclared)
        throw std::invalid_argument("WebFront: exposure.clients is undeclared: choose ClientAdmission::byDeployment or ClientAdmission::anyone");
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
