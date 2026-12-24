// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests
// Role: What the Swift side of the SwiftUI application calls: C functions, so that Swift needs no C++ interoperability.
// Thread: ui-loop | Alloc: unrestricted
// LLM: given to swiftc with -import-objc-header (the bridging header of an Xcode target)

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Shows the page in this `UIViewController*`. `toggle` hides or shows the view of SwiftUI, from any thread.
void webfront_start(void* viewController, void (*toggle)(void));
void webfront_view_appeared(void);
void webfront_view_removed(void);

#ifdef __cplusplus
}
#endif
