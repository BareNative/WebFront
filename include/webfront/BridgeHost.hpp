// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — core
// Role: The application's side of Bridge.hpp: bridgeUI() and bridgeFunctions(), instantiated where the application is (ADR-029).
// Thread: worker-safe | Alloc: unrestricted
// LLM: internal; included by WebFront.hpp only, keep a BridgeTarget call equivalent to JsFunction and registerCppFunction

#pragma once

#include "Bridge.hpp"
#include "Introspection.hpp"
#include "weblink/WebLink.hpp"

#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace webfront {

namespace detail {

template <typename App>
struct BridgeHost {
    using Net    = typename App::Net;
    using Policy = typename App::BufferPolicy;

    class Target final : public BridgeTarget {
    public:
        Target(App& application, WebLinkId linkId, WebLinkGeneration connectionGeneration)
            : app(application), link(linkId), generation(connectionGeneration) { }

        void send(std::string_view name, std::span<const std::byte> message) const override {
            const auto connection = app.findLink(link, generation);
            if (const auto counter = app.jsCallCounter(name))
                counter->called();
            if (connection)
                connection->sendFrame(owned(message));
        }

        void call(std::string_view                                name,
                  std::vector<std::byte>                          message,
                  std::function<bool(std::span<const std::byte>)> complete,
                  std::function<void(std::exception_ptr)>         reject,
                  std::chrono::milliseconds                       delay) const override {
            const auto connection = app.findLink(link, generation);
            const auto counter    = app.jsCallCounter(name);
            if (counter)
                counter->called();
            const auto failed = [counter]() noexcept {
                if (counter)
                    counter->failed();
            };
            if (!connection) {
                failed();
                reject(std::make_exception_ptr(disconnectedError()));
                return;
            }
            const auto pending = connection->pendingResults().lock();
            if (!pending) {
                failed();
                reject(std::make_exception_ptr(disconnectedError()));
                return;
            }
            msg::CallId id{};
            try {
                id = pending->add({.complete =
                                       [complete = std::move(complete), failed](const msg::FunctionReturn<Policy>& result) {
                                           if (!complete({result.header().data(), result.header().size() + result.payload().size()}))
                                               failed();
                                       },
                                   .reject =
                                       [reject, failed](std::exception_ptr error) {
                                           failed();
                                           reject(std::move(error));
                                       }});
            } catch (...) {
                failed();
                reject(std::current_exception());
                return;
            }
            setCallId<msg::Command::callFunction>(message, id);
            connection->sendFrame(owned(message));
            app.armCallDeadline(connection->pendingResults(), id, delay);
        }

        [[nodiscard]] std::chrono::milliseconds callTimeout() const override {
            return app.callTimeout();
        }
        void checkCallDelay(std::chrono::milliseconds delay) const override {
            static_cast<void>(App::checkedCallDelay(delay));
        }
        [[nodiscard]] std::size_t id() const override {
            return link;
        }
        [[nodiscard]] bool isEmbeddedView() const override {
            return app.isEmbeddedView(link, generation);
        }
        [[nodiscard]] bool isLocalClient() const override {
            return app.isLocalClient(link, generation);
        }
        [[nodiscard]] std::string spacePath() const override {
            return app.spacePathOf(link, generation);
        }
        [[nodiscard]] std::size_t pendingWrites() const override {
            const auto connection = app.findLink(link, generation);
            return connection ? connection->pendingWrites() : 0;
        }

    private:
        App&              app;
        WebLinkId         link;
        WebLinkGeneration generation;
    };

    class Registrar final : public BridgeRegistrar {
    public:
        explicit Registrar(App& application) : app(application) { }

        bool add(BridgeRegistration registration) override {
            App::refuseReservedName(registration.name);
            if (app.cppFunctions.contains(registration.name))
                return false;
            if (registration.tool)
                app.mcpTools.check(registration.name, registration.tool->exposed);
            const auto record  = recordOf(app, registration);
            auto       handler = handlerOf(app, registration, record);
            const bool added   = app.cppFunctions.try_emplace(std::move(registration.name), std::move(handler)).second;
            if (added) {
                app.publishFunction(record);
                if (registration.tool)
                    app.mcpTools.add(std::move(*registration.tool));
            }
            return added;
        }

    private:
        App& app;
    };

    /// The functions of one space, as BasicSpace::cppFunction registers them.
    class SpaceRegistrar final : public BridgeRegistrar {
    public:
        explicit SpaceRegistrar(BasicSpace<App>& owner) : space(owner) { }

        bool add(BridgeRegistration registration) override {
            BasicSpace<App>::refuseReservedName(registration.name);
            if (registration.tool)
                throw std::logic_error("webfront::BridgeFunctions: the MCP of the application exposes no function of a space; register '" + registration.name
                                       + "' on the application, or without mcp::expose");
            auto&      app     = space.application();
            const auto record  = recordOf(app, registration, space.path());
            auto       handler = handlerOf(app, registration, record);
            return space.addHandler(std::move(registration.name), std::move(handler), record);
        }

    private:
        BasicSpace<App>& space;
    };

    /// What the inspectors keep of the function, as BasicWF::recordFunction does; `scope` is the path of its space. Null in a
    /// distribution build.
    static std::shared_ptr<inspect::FunctionRecord>
    recordOf([[maybe_unused]] App& app, [[maybe_unused]] BridgeRegistration& registration, [[maybe_unused]] std::string_view scope = {}) {
        if constexpr (inspect::introspection) {
            auto record            = app.functionRegistry->prepare(registration.name,
                                                                   inspect::typescriptSignature(registration.parameters, registration.result),
                                                                   registration.takesCaller,
                                                                   false,
                                                                   registration.location,
                                                                   scope);
            record->wholeSignature = inspect::typescriptWholeSignature(registration.declaredParameters, registration.declaredResult);
            record->structures     = std::move(registration.structures);
            record->access         = registration.requirement.label();
            if (registration.tool)
                record->audiences = mcp::detail::audiences(registration.tool->exposed);
            return record;
        } else
            return nullptr;
    }

    /// The function behind the requirement of its registration.
    static typename App::CppHandler handlerOf(App& app, BridgeRegistration& registration, std::shared_ptr<inspect::FunctionRecord> record) {
        using Browser = typename App::UI;  // not "UI": MSVC C4459, webfront::UI
        return app.guarded(registration.name,
                           std::move(registration.requirement),
                           [invoke      = std::move(registration.invoke),
                            record      = std::move(record),
                            application = &app](std::span<const std::byte> data, WebLink<Net, Policy>& connection, msg::CallId callId, Browser caller) mutable {
                               const inspect::CallMeasure measure{record.get()};  // the handler owns the record while it runs
                               auto                       answer = invoke(data, std::make_shared<const Target>(*application, caller.id(), caller.generation));
                               if (answer.failure)
                                   measure.failed(*answer.failure);
                               if (callId == 0)
                                   return;
                               setCallId<msg::Command::functionReturn>(answer.message, callId);
                               connection.sendFrame(owned(answer.message));
                           });
    }

    template <msg::Command Cmd>
    static void setCallId(std::vector<std::byte>& message, msg::CallId id) {
        std::memcpy(message.data() + offsetof(msg::FunctionCallHeader<Cmd>, callId), &id, sizeof(id));
    }

    /// A frame that owns its bytes: it outlives the message it was made from.
    static websocket::Frame<Net> owned(std::span<const std::byte> message) {
        websocket::Frame<Net> frame{message};
        frame.freeze();
        return frame;
    }

    static auto browser(const typename App::UI& ui) {
        return BasicBridgeUI<Policy>{std::make_shared<const Target>(*ui.webFront, ui.webLinkId, ui.generation)};
    }

    static auto functions(App& app) {
        return BasicBridgeFunctions<Policy>{std::make_shared<Registrar>(app)};
    }
    static auto functions(BasicSpace<App>& space) {
        return BasicBridgeFunctions<Policy>{std::make_shared<SpaceRegistrar>(space)};
    }
};

}  // namespace detail

/// The browser of `ui` for a unit that includes only Bridge.hpp.
template <typename App>
[[nodiscard]] auto bridgeUI(const BasicUI<App>& ui) {
    return detail::BridgeHost<App>::browser(ui);
}

/// Where a unit that includes only Bridge.hpp registers C++ functions of `app`.
template <typename App>
[[nodiscard]] auto bridgeFunctions(App& app) {
    return detail::BridgeHost<App>::functions(app);
}

/// The same for the functions of one space, which only its pages reach. The result must not outlive the space.
template <typename App>
[[nodiscard]] auto bridgeFunctions(BasicSpace<App>& space) {
    return detail::BridgeHost<App>::functions(space);
}

}  // namespace webfront
