// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-26
//
// WebFront — tests/driver
// Role: Gives the tests a port that no program listens on, so that none of them depends on a fixed one.
// Thread: worker-safe | Alloc: heap-init
// LLM: test helper; a test that serves a page listens on "0" and reads Server::port() instead

#pragma once
#include <webfront/WebFront.hpp>

#include <string>

namespace webfront::testdriver {
// A port that was free when asked: bound by the system, then released. For an address that must be known before its server
// exists (a content policy); the server that takes it asks again when another program took it meanwhile.
inline std::string freePort() {
    return http::Server<NetProvider, fs::DefaultFS>("127.0.0.1", "0").port();
}

// The address of a page that nothing serves: no program can listen on the port 0, so its navigation always fails.
inline constexpr const char* unservedPage = "http://127.0.0.1:0/";
}  // namespace webfront::testdriver
