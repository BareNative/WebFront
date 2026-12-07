// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — tests/cmake
// Role: A unit of a parent project that uses the optional video encoders.
// Thread: worker-safe | Alloc: unrestricted
// LLM: compiled by the AddSubdirectoryConsumer case only; nothing calls it

#include <webfront/components/video/HardwareEncoder.hpp>

std::size_t videoBackends() {
    return webfront::video::backends().size();
}
