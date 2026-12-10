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
#elif defined(REJECT_CONST_INPUT)
    const int values{};
#elif defined(REJECT_VOLATILE_FIELD)
    volatile bool values{};
#elif defined(REJECT_DUPLICATE_NAME)
    int values{};
    int other{};
#elif defined(REJECT_DUPLICATE_MEMBER)
    int values{};
#elif defined(REJECT_UNBUILDABLE_ELEMENT)
    struct Element {
        Element(int number) : value(number) { }
        int value;
    };
    std::vector<Element> values;
#else
    std::vector<int> values;
#endif
};
struct Outer {
    Inner inner;
};
#if defined(REJECT_UNBUILDABLE_ELEMENT)
template <>
struct webfront::bridge::Struct<Inner::Element> {
    static constexpr std::string_view name   = "Element";
    static constexpr auto             fields = std::tuple{field("value", &Inner::Element::value)};
};
#endif
template <>
struct webfront::bridge::Struct<Inner> {
    static constexpr std::string_view name = "Inner";
#if defined(REJECT_DUPLICATE_NAME)
    static constexpr auto fields = std::tuple{field("values", &Inner::values), field("values", &Inner::other)};
#elif defined(REJECT_DUPLICATE_MEMBER)
    static constexpr auto fields = std::tuple{field("low", &Inner::values, 0, 1), field("high", &Inner::values)};
#else
    static constexpr auto fields = std::tuple{field("values", &Inner::values)};
#endif
};
template <>
struct webfront::bridge::Struct<Outer> {
    static constexpr std::string_view name   = "Outer";
    static constexpr auto             fields = std::tuple{field("inner", &Outer::inner)};
};

int main() {
    return webfront::mcp::values::inputSchema<Outer>().empty() ? 1 : 0;
}
