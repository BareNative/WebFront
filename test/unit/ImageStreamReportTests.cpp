// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/unit
// Role: The report of image_stream_bench: written whole, or an error.
// Thread: worker-safe | Alloc: heap-init
// LLM: small file tests

#include "../web/ImageStreamReport.hpp"
#include <webfront/testing/Bdd.hpp>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

using namespace webfront::bdd;

const Scenario imageStreamReport{"The image stream benchmark report is written or fails", [] {
                                     const auto directory = std::filesystem::temp_directory_path() / "webfront-image-stream-report";
                                     std::filesystem::remove_all(directory);
                                     std::filesystem::create_directories(directory);
                                     then("a writable path holds the report and a line end", [&] {
                                         image_stream_bench::writeReport(directory / "report.json", "{}");
                                         std::ifstream     input(directory / "report.json", std::ios::binary);
                                         const std::string text{std::istreambuf_iterator<char>(input), {}};
                                         requireEqual(text, std::string("{}\n"));
                                     });
                                     then("a path that cannot be opened is an error", [&] {
                                         requireThrows<std::runtime_error>([&] {
                                             image_stream_bench::writeReport(directory / "missing" / "report.json", "{}");
                                         });
                                     });
#ifdef __linux__
                                     then("a device without room is an error", [&] {
                                         requireThrows<std::runtime_error>([&] {
                                             image_stream_bench::writeReport("/dev/full", "{}");
                                         });
                                     });
#endif
                                     std::filesystem::remove_all(directory);
                                 }};
