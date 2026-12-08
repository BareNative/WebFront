// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/unit
// Role: Must not compile when a REJECT_ macro is defined: a type outside the MCP value contract, nested ones included.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: compiled only by the McpValuesRejects tests, with -fsyntax-only

#include <webfront/mcp/Values.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct Inner {
#if defined(REJECT_NESTED_INT64)
    std::vector<std::int64_t> values;
#elif defined(REJECT_BORROWED_INPUT)
    std::string_view values;
#else
    std::vector<int> values;
#endif
};
struct Outer {
    Inner inner;
};
template <>
struct webfront::bridge::Struct<Inner> {
    static constexpr std::string_view name   = "Inner";
    static constexpr auto             fields = std::tuple{field("values", &Inner::values)};
};
template <>
struct webfront::bridge::Struct<Outer> {
    static constexpr std::string_view name   = "Outer";
    static constexpr auto             fields = std::tuple{field("inner", &Outer::inner)};
};

int main() {
    return webfront::mcp::values::inputSchema<Outer>().empty() ? 1 : 0;
}
