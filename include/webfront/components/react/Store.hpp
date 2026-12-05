// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-27
//
// WebFront — components/react
// Role: The former name of webfront::store::Store, kept for the applications that use it.
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional component; see docs/REACT.md, the value type must be a bridge value

#pragma once
#include "../store/Store.hpp"

namespace webfront::react {
template <typename UI, typename T>
using Store = webfront::store::Store<UI, T>;
}  // namespace webfront::react
