// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/unit
// Role: Where a host shows the candidates of its input method, from the caret of a windowless view, at any scale.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 11.7; the system's input method itself is not tested here (docs/NATIVE_RENDERING.md)

#include <webfront/components/graphics/NativeInput.hpp>
#include <webfront/testing/Bdd.hpp>

using namespace webfront::bdd;
using namespace webfront::graphics;

namespace {

const Scenario candidates{
    "the candidates of an input method appear under the caret, in the window's device pixels",
    {"graphics", "input"},
    [] {
        given("a caret of 12 units by 20, at (100.5, 40)", [&] {
            const LogicalRect caret{100.5, 40, 12, 20};
            then("at scale 1 the spot is the caret's bottom left, rounded", [&] {
                checkEqual(candidateSpot(caret, 1).x, 101);
                checkEqual(candidateSpot(caret, 1).y, 60);
            });
            then("at scale 2 both coordinates are in device pixels", [&] {
                checkEqual(candidateSpot(caret, 2).x, 201);
                checkEqual(candidateSpot(caret, 2).y, 120);
            });
            then("at scale 1.5 they are rounded to the nearest pixel", [&] {
                checkEqual(candidateSpot(caret, 1.5).x, 151);
                checkEqual(candidateSpot(caret, 1.5).y, 90);
            });
            then("a scale that is not positive counts as 1", [&] {
                check(candidateSpot(caret, 0) == candidateSpot(caret, 1));
                check(candidateSpot(caret, -2) == candidateSpot(caret, 1));
            });
        });
        given("a caret left of the window", [&] {
            then("the spot may be negative: the host clamps it to its own window", [&] {
                check(candidateSpot({-4, 0, 1, 10}, 1).x == -4);
            });
        });
      }
};

}  // namespace
