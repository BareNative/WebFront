// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — tests/cmake
// Role: The source that keeps the level of the configuration.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: never compiled; CheckApplicationUnit.cmake reads its options in compile_commands.json

int computation();

int computation() {
    return 0;
}
