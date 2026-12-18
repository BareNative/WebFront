// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests
// Role: C interface of the Swift Package consumer target.
// Thread: ui-loop | Alloc: unrestricted
// LLM: declaration only; see Consumer.cpp
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/// The size of a WebFront application type that uses the UIKit frontend: nonzero only if the headers compiled in this target.
unsigned long webfront_swift_consumer_size(void);
#ifdef __cplusplus
}
#endif
