// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/unit
// Role: The proof of shared images (ADR-031, section 11.6) with a simulated engine: colours, import, read-back and refusals.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 11.6; a refused proof leaves nothing alive in the engine; the real GPU cases are in test/web

#include <webfront/components/graphics/TestInterface.hpp>
#include <webfront/components/graphics/UiProof.hpp>
#include <webfront/testing/Bdd.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;

namespace {

/// The test image as an engine reads it back: the four quadrants, in the byte order of `format`.
UiPixels expectedPixels(UiPixelFormat format = UiPixelFormat::bgra8) {
    UiPixels pixels{.size = uiProofSize, .stride = std::size_t{uiProofSize.width} * 4, .format = format, .bytes = {}};
    pixels.bytes.resize(pixels.stride * uiProofSize.height);
    for (std::uint32_t y = 0; y < uiProofSize.height; ++y)
        for (std::uint32_t x = 0; x < uiProofSize.width; ++x) {
            const auto& colour = uiProofColours[(y >= 32 ? 2U : 0U) + (x >= 32 ? 1U : 0U)];
            auto*       at     = pixels.bytes.data() + y * pixels.stride + x * 4;
            at[0]              = format == UiPixelFormat::bgra8 ? colour.blue : colour.red;
            at[1]              = colour.green;
            at[2]              = format == UiPixelFormat::bgra8 ? colour.red : colour.blue;
            at[3]              = 255;
        }
    return pixels;
}

DmabufImage lent(UiSize size = uiProofSize) {
    return DmabufImage{.width = size.width, .height = size.height, .fourcc = fourccArgb8888, .modifier = 7};
}

struct Machine {
    std::shared_ptr<TestUiFactory> factory = std::make_shared<TestUiFactory>();
    UiTextureExchange              exchange{factory};

    [[nodiscard]] bool clean() const {
        return factory->log->alive() == 0 && factory->log->overlaps == 0;
    }
};

const Scenario provenImage{
    "an engine that imports the test image and returns its colours confirms shared images",
    {"graphics", "proof"},
    [] {
        given("shared images that nobody proved", [&] {
            Machine machine;
            check(machine.exchange.proofState() == UiProofState::unproven);
            machine.factory->control->readback = expectedPixels();
            when("the test image goes through the engine", [&] {
                const auto proved = proveSharedImage(machine.exchange, lent());
                then("the proof is confirmed and no texture of the proof is left", [&] {
                    check(proved.has_value());
                    check(machine.exchange.proofState() == UiProofState::confirmed);
                    check(machine.exchange.proofCause().empty());
                    checkEqual(machine.factory->log->copies.load(), 1);
                    check(machine.clean());
                });
            });
        });
        given("an engine whose bytes are in the other order", [&] {
            Machine machine;
            machine.factory->control->readback = expectedPixels(UiPixelFormat::rgba8);
            then("the format that comes with them is what counts", [&] {
                check(proveSharedImage(machine.exchange, lent()).has_value());
            });
        });
        given("colours that the compositor rounded by the tolerance", [&] {
            Machine machine;
            auto    pixels = expectedPixels();
            for (auto& byte : pixels.bytes)
                byte = static_cast<std::uint8_t>(std::min(255, byte + uiProofTolerance));
            machine.factory->control->readback = pixels;
            then("they are accepted", [&] {
                check(proveSharedImage(machine.exchange, lent()).has_value());
            });
        });
      }
};

const Scenario refusedImage{
    "a test image the machine cannot carry refuses shared images with its cause, and does not settle twice",
    {"graphics", "proof"},
    [] {
        given("an engine that returns red where the page painted blue", [&] {
            Machine machine;
            auto    pixels = expectedPixels();
            std::swap(pixels.bytes[(16 * pixels.stride) + 16 * 4], pixels.bytes[(16 * pixels.stride) + 16 * 4 + 2]);
            machine.factory->control->readback = pixels;
            when("the test image goes through it", [&] {
                const auto proved = proveSharedImage(machine.exchange, lent());
                then("the colour that differs is named", [&] {
                    check(!proved.has_value());
                    check(machine.exchange.proofState() == UiProofState::refused);
                    check(machine.exchange.proofCause().find("top left quadrant") != std::string::npos);
                    check(machine.clean());
                });
            });
        });
        given("an image that is not opaque", [&] {
            Machine machine;
            auto    pixels                                  = expectedPixels();
            pixels.bytes[(48 * pixels.stride) + 48 * 4 + 3] = 100;
            machine.factory->control->readback              = pixels;
            then("it is refused for its alpha", [&] {
                const auto proved = proveSharedImage(machine.exchange, lent());
                check(!proved.has_value());
                check(machine.exchange.proofCause().find("not opaque") != std::string::npos);
            });
        });
        given("an engine that cannot import the image", [&] {
            Machine machine;
            machine.factory->control->failCopies = true;
            then("the refusal carries what the engine said", [&] {
                const auto proved = proveSharedImage(machine.exchange, lent());
                check(!proved.has_value());
                check(machine.exchange.proofCause().find("cannot import") != std::string::npos);
                check(machine.clean());
            });
        });
        given("an engine that cannot create a texture", [&] {
            Machine machine;
            machine.factory->control->failCreations = true;
            then("the refusal says so", [&] {
                check(!proveSharedImage(machine.exchange, lent()).has_value());
                check(machine.exchange.proofCause().find("cannot create") != std::string::npos);
            });
        });
        given("an engine that cannot read its textures back", [&] {
            Machine machine;
            then("the colours cannot be verified, so shared images are refused rather than assumed", [&] {
                check(!proveSharedImage(machine.exchange, lent()).has_value());
                check(machine.exchange.proofCause().find("read back") != std::string::npos);
            });
        });
        given("an image painted in memory, or at another size", [&] {
            Machine machine;
            machine.factory->control->readback = expectedPixels();
            then("neither proves shared images", [&] {
                const std::uint8_t byte = 0;
                check(!proveSharedImage(machine.exchange, CpuImage{64, 64, 256, &byte}).has_value());
                Machine other;
                other.factory->control->readback = expectedPixels();
                check(!proveSharedImage(other.exchange, lent({128, 64})).has_value());
                check(other.exchange.proofCause().find("128 x 64") != std::string::npos);
            });
        });
        given("a proof that was refused", [&] {
            Machine machine;
            machine.factory->control->failCopies = true;
            static_cast<void>(proveSharedImage(machine.exchange, lent()));
            when("a later image would pass", [&] {
                machine.factory->control->failCopies = false;
                machine.factory->control->readback   = expectedPixels();
                static_cast<void>(proveSharedImage(machine.exchange, lent()));
                then("the refusal stands: a machine does not change its verdict by itself", [&] {
                    check(machine.exchange.proofState() == UiProofState::refused);
                });
            });
        });
      }
};

const Scenario newDevice{
    "a new device must prove shared images again, and pixels in memory need no proof",
    {"graphics", "proof"},
    [] {
        given("shared images confirmed on a device that is then lost", [&] {
            Machine machine;
            machine.factory->control->readback = expectedPixels();
            require(proveSharedImage(machine.exchange, lent()).has_value());
            when("the engine gives a new factory", [&] {
                machine.exchange.replaceFactory(std::make_shared<TestUiFactory>());
                then("the proof is needed again, and nothing of the new device is offered before it", [&] {
                    check(machine.exchange.proofState() == UiProofState::pending);
                });
            });
        });
        given("an exchange of pixels in memory", [&] {
            UiTextureExchange exchange{std::make_shared<TestUiFactory>(), UiExchangeOptions{.composition = Composition::uiTextureUpload}};
            then("there is nothing to prove, and nothing can make it pending", [&] {
                check(exchange.proofState() == UiProofState::notNeeded);
                exchange.setProof(UiProofState::pending);
                check(exchange.proofState() == UiProofState::notNeeded);
            });
        });
      }
};

const Scenario provisionalFrames{
    "no frame is composed from shared images while their proof is open or after it was refused",
    {"graphics", "proof"},
    [] {
        given("a view that painted while the proof is pending", [&] {
            Machine               machine;
            TestInterfaceProducer view{
                machine.exchange,
                1,
                {4, 3}};
            machine.exchange.setProof(UiProofState::pending);
            require(view.paint(1).has_value());
            then("nothing is offered to the engine", [&] {
                check(machine.exchange.acquire().error() == UiAcquireError::nothingYet);
            });
            when("the proof is confirmed", [&] {
                machine.exchange.setProof(UiProofState::confirmed);
                then("the image already copied is offered", [&] {
                    check(machine.exchange.acquire().has_value());
                });
            });
        });
        given("a refused proof", [&] {
            Machine               machine;
            TestInterfaceProducer view{
                machine.exchange,
                1,
                {4, 3}};
            require(view.paint(1).has_value());
            machine.exchange.setProof(UiProofState::refused, "no");
            then("nothing is offered", [&] {
                check(machine.exchange.acquire().error() == UiAcquireError::nothingYet);
            });
        });
        given("a proof in use and a device replaced", [&] {
            Machine               machine;
            TestInterfaceProducer view{
                machine.exchange,
                1,
                {4, 3}};
            machine.exchange.setProof(UiProofState::confirmed);
            machine.exchange.replaceFactory(std::make_shared<TestUiFactory>());
            require(view.paint(1).has_value());
            then("an image of the new device waits for its proof, whatever the adapter has begun", [&] {
                check(machine.exchange.acquire().error() == UiAcquireError::nothingYet);
                machine.exchange.setProof(UiProofState::confirmed);
                check(machine.exchange.acquire().has_value());
            });
        });
        given("a proof nobody asked for", [&] {
            Machine               machine;
            TestInterfaceProducer view{
                machine.exchange,
                1,
                {4, 3}};
            require(view.paint(1).has_value());
            then("frames are offered as before", [&] {
                check(machine.exchange.acquire().has_value());
            });
        });
      }
};

const Scenario laterAttempts{
    "a browser that paints its blank document first is asked again before the machine is refused",
    {"graphics", "proof"},
    [] {
        given("an engine that returns a blank image the first time", [&] {
            Machine  machine;
            UiPixels blank{.size = uiProofSize, .stride = std::size_t{uiProofSize.width} * 4, .format = UiPixelFormat::bgra8, .bytes = {}};
            blank.bytes.assign(blank.stride * uiProofSize.height, 0);
            machine.factory->control->readback = blank;
            when("the colours are wrong and another paint is still to come", [&] {
                const auto first = proveSharedImage(machine.exchange, lent(), false);
                then("the proof stays open and nothing is refused", [&] {
                    check(!first.has_value());
                    check(machine.exchange.proofState() == UiProofState::unproven);
                    check(machine.exchange.proofCause().empty());
                });
                machine.factory->control->readback = expectedPixels();
                then("the next paint, right this time, confirms it", [&] {
                    check(proveSharedImage(machine.exchange, lent(), false).has_value());
                    check(machine.exchange.proofState() == UiProofState::confirmed);
                });
            });
            when("it is the last paint allowed", [&] {
                static_cast<void>(proveSharedImage(machine.exchange, lent(), true));
                then("the colours refuse the machine", [&] {
                    check(machine.exchange.proofState() == UiProofState::refused);
                });
            });
        });                 }
};

const Scenario replacedDevice{
    "a proof begun for a device that was replaced settles nothing, and the new device is asked for its own",
    {"graphics", "proof"},
    [] {
        given("a view and an adapter that wants to be told when a device needs a proof", [&] {
            Machine               machine;
            TestInterfaceProducer view{
                machine.exchange,
                1,
                {4, 3}};
            int asked = 0;
            machine.exchange.onProofNeeded(view.view(), [&] {
                ++asked;
            });
            machine.exchange.setProof(UiProofState::pending);
            const auto epoch = machine.exchange.proofEpoch();
            when("the engine replaces its device while the test image is in flight", [&] {
                machine.exchange.replaceFactory(std::make_shared<TestUiFactory>());
                then("the adapter is asked for a new proof, and the old one cannot settle the new device", [&] {
                    checkEqual(asked, 1);
                    check(machine.exchange.proofState() == UiProofState::pending);
                    machine.exchange.setProof(UiProofState::confirmed, {}, epoch);
                    machine.exchange.setProof(UiProofState::refused, "late", epoch);
                    check(machine.exchange.proofState() == UiProofState::pending);
                    machine.exchange.setProof(UiProofState::confirmed, {}, machine.exchange.proofEpoch());
                    check(machine.exchange.proofState() == UiProofState::confirmed);
                });
            });
        });
        given("a device that is lost while the test image is in flight", [&] {
            Machine machine;
            machine.exchange.setProof(UiProofState::pending);
            machine.factory->control->failCopies = true;
            machine.factory->control->lost       = true;
            const auto proved                    = proveSharedImage(machine.exchange, lent());
            then("shared images are not refused for it: the next device is proved", [&] {
                check(!proved.has_value());
                check(machine.exchange.proofState() == UiProofState::pending);
                check(machine.exchange.proofCause().empty());
            });
        });
        given("an image that belongs to the run of a device that was replaced", [&] {
            Machine machine;
            machine.factory->control->readback = expectedPixels();
            const auto old                     = machine.exchange.proofEpoch();
            machine.exchange.replaceFactory(std::make_shared<TestUiFactory>());
            then("it neither confirms nor refuses the new device", [&] {
                check(!proveSharedImage(machine.exchange, lent(), true, old).has_value());
                check(machine.exchange.proofState() == UiProofState::unproven);
                check(machine.exchange.proofCause().empty());
            });
        });
        given("a view that ended", [&] {
            Machine               machine;
            TestInterfaceProducer view{
                machine.exchange,
                1,
                {4, 3}};
            int asked = 0;
            machine.exchange.onProofNeeded(view.view(), [&] {
                ++asked;
            });
            view.end();
            machine.exchange.replaceFactory(std::make_shared<TestUiFactory>());
            then("nobody is asked", [&] {
                checkEqual(asked, 0);
            });
        });
      }
};

const Scenario proofPage{
    "the test page paints four distinct colours and the check names a size that is wrong",
    {"graphics", "proof"},
    [] {
        given("the test page", [&] {
            const auto url = uiProofUrl();
            then("it is a data URL with the four colours and no script", [&] {
                check(url.starts_with("data:text/html,"));
                check(url.find("rgb(220,40,30)") != std::string::npos);
                check(url.find("rgb(240,220,40)") != std::string::npos);
                check(url.find("<script") == std::string::npos);
            });
        });
        given("pixels read back at another size", [&] {
            auto pixels = expectedPixels();
            pixels.size = {32, 32};
            then("they are refused", [&] {
                check(!checkUiProofPixels(pixels).has_value());
            });
        });
      }
};

}  // namespace
