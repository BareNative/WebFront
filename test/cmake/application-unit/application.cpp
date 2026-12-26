// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — tests/cmake
// Role: The source whose level webfront_application_unit() lowers.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: never compiled; CheckApplicationUnit.cmake reads its options in compile_commands.json

int computation();

int main() {
    return computation();
}
