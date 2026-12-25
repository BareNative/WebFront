// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The engine of the common stage: Metal on macOS, Vulkan elsewhere, with the same interface.
// Thread: worker-safe | Alloc: unrestricted
// LLM: an application that has one engine needs no such choice

#pragma once

#include <webfront/Platform.hpp>

#if WEBFRONT_TARGET_MACOS
    #include "MetalSceneEngine.hpp"
#else
    #include "VulkanSceneEngine.hpp"
#endif

namespace nativerender {

#if WEBFRONT_TARGET_MACOS
using SceneEngine = MetalSceneEngine;
#else
using SceneEngine = VulkanSceneEngine;
#endif

}  // namespace nativerender
