// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — tests/unit
// Role: The second unit of the light header's tests: C++ functions registered by a unit that includes only Bridge.hpp.
// Thread: bridge-io | Alloc: unrestricted
// LLM: shared by the unit tests and webtest; never include WebFront.hpp here

#pragma once

#include <webfront/Bridge.hpp>

#include <string>

/// Registers the `light.*` functions. A second registration reports false for each name.
bool registerLightPage(webfront::BridgeFunctions& functions);

/// Registers `light.space`, which answers `name`, and `light.pending`, the frames that await the caller's network.
bool registerLightSpace(webfront::BridgeFunctions& functions, std::string name);
