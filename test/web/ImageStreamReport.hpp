// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/web
// Role: Writes the report file of image_stream_bench, or says that it could not.
// Thread: worker-safe | Alloc: unrestricted
// LLM: benchmark support; a lost report must end the benchmark with a failure

#pragma once

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace image_stream_bench {

/// Writes `json` and a line end to `path`; throws std::runtime_error unless all of it reached the file.
inline void writeReport(const std::filesystem::path& path, std::string_view json) {
    std::ofstream output(path, std::ios::binary);
    output << json << '\n';
    output.close();  // a full disk may only show when the buffer is written
    if (!output)
        throw std::runtime_error("cannot write the report " + path.string());
}

}  // namespace image_stream_bench
