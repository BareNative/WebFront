// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — mcp
// Role: The values that cross the application's MCP (ADR-030 section 3): JSON schemas from the C++ types, validated decoding and encoding.
// Thread: worker-safe | Alloc: unrestricted
// LLM: security sensitive; every argument is validated whole before the business function runs

// The value contract of the application's MCP, version 1. A tool takes nothing or one structure described with
// `bridge::Struct<T>`, and returns nothing or a value of these types: `bool`, `std::string`, integers of at most 32 bits,
// `float` and `double` (finite), described structures, `std::optional` and `std::vector` of these. Anything else does not
// compile, inside a field or a container too: 64-bit integers, binary views, streams, functions of the page, types the
// bridge carries but JSON would not keep distinct.

#pragma once

#include "../weblink/Structs.hpp"
#include "transport/Json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace webfront::mcp::values {

/// The largest JSON a tool's result may take; a larger value is an error of the call, never a truncated answer.
inline constexpr std::size_t resultLimit = 1024 * 1024;

/// A value that breaks the contract. The message names the place (`probe.pin`) and what was expected, never the value.
class ValueError : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

/// Whether a value is received from a client (it must own its content) or answered to it.
enum class Direction { input, output };

namespace detail {

template <typename T>
struct OptionalOf : std::false_type { };
template <typename T>
struct OptionalOf<std::optional<T>> : std::true_type {
    using Value = T;
};
template <typename T>
struct VectorOf : std::false_type { };
template <typename T, typename A>
struct VectorOf<std::vector<T, A>> : std::true_type {
    using Value = T;
};

template <typename T>
concept boolean = std::same_as<T, bool>;
/// Integers whose whole domain is exact in a JavaScript number; a character type is text, not a number.
template <typename T>
concept integer = std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> && !std::same_as<T, wchar_t> && !std::same_as<T, char8_t>
                  && !std::same_as<T, char16_t> && !std::same_as<T, char32_t> && sizeof(T) <= 4;
template <typename T>
concept floating = std::same_as<T, float> || std::same_as<T, double>;
template <typename T>
concept borrowedText = std::same_as<T, std::string_view> || std::same_as<T, const char*> || std::same_as<T, char*>;

template <typename T, Direction D, typename... Seen>
consteval bool admitted();

template <typename T, Direction D, typename... Seen>
consteval bool admittedMembers() {
    bool all = true;
    bridge::forEachMember<T>([&](const auto& member) {
        using M = std::remove_cvref_t<decltype(std::declval<T&>().*(member.pointer))>;
        if constexpr (!admitted<M, D, Seen...>())
            all = false;
    });
    return all;
}

/// Whether T belongs to the contract. `Seen` are the structures that hold it: a structure that holds itself has no finite
/// schema and is refused.
template <typename T, Direction D, typename... Seen>
consteval bool admitted() {
    if constexpr (boolean<T> || integer<T> || floating<T> || std::same_as<T, std::string>)
        return true;
    else if constexpr (borrowedText<T>)
        return D == Direction::output;
    else if constexpr (OptionalOf<T>::value) {
        using V = typename OptionalOf<T>::Value;
        if constexpr (OptionalOf<V>::value)  // null could not say which of the two is empty
            return false;
        else
            return admitted<V, D, Seen...>();
    } else if constexpr (VectorOf<T>::value)
        return admitted<typename VectorOf<T>::Value, D, Seen...>();
    else if constexpr (bridge::described<T>) {
        if constexpr ((std::same_as<T, Seen> || ...))
            return false;
        else
            return admittedMembers<T, D, T, Seen...>();
    } else
        return false;
}

inline std::string number(double value) {
    std::array<char, 40> digits{};
    const auto           end = std::to_chars(digits.data(), digits.data() + digits.size(), value).ptr;
    return {digits.data(), end};
}
template <integer T>
std::string number(T value) {
    std::array<char, 24> digits{};
    const auto           end = std::to_chars(digits.data(), digits.data() + digits.size(), static_cast<long long>(value)).ptr;
    return {digits.data(), end};
}

template <typename T, Direction D>
std::string schemaOf();

template <typename T, typename Bound>
std::string boundedSchema(Bound min, Bound max) {
    const auto type = std::string(integer<T> ? "integer" : "number");
    if constexpr (integer<T>)
        return "{\"type\":\"" + type + "\",\"minimum\":" + number(static_cast<T>(min)) + ",\"maximum\":" + number(static_cast<T>(max)) + "}";
    else
        return "{\"type\":\"" + type + "\",\"minimum\":" + number(static_cast<double>(min)) + ",\"maximum\":" + number(static_cast<double>(max)) + "}";
}

/// The object schema of a structure. An absent optional field may be left out of an input; an output always names it.
template <typename T, Direction D>
std::string structureSchema() {
    std::string properties, required;
    bridge::forEachMember<T>([&](const auto& member) {
        using Member = std::remove_cvref_t<decltype(member)>;
        using M      = std::remove_cvref_t<decltype(std::declval<T&>().*(member.pointer))>;
        std::string schema;
        if constexpr (Member::bounded)
            schema = boundedSchema<M>(member.min, member.max);
        else
            schema = schemaOf<M, D>();
        properties += (properties.empty() ? "" : ",") + json::quote(member.name) + ":" + schema;
        if (D == Direction::output || !OptionalOf<M>::value)
            required += (required.empty() ? "" : ",") + json::quote(member.name);
    });
    return "{\"type\":\"object\",\"properties\":{" + properties + "}" + (required.empty() ? "" : ",\"required\":[" + required + "]")
           + ",\"additionalProperties\":false}";
}

template <typename T, Direction D>
std::string schemaOf() {
    if constexpr (boolean<T>)
        return "{\"type\":\"boolean\"}";
    else if constexpr (std::same_as<T, std::string> || borrowedText<T>)
        return "{\"type\":\"string\"}";
    else if constexpr (integer<T>)
        return boundedSchema<T>(std::numeric_limits<T>::min(), std::numeric_limits<T>::max());
    else if constexpr (floating<T>)
        return "{\"type\":\"number\"}";
    else if constexpr (OptionalOf<T>::value)
        return "{\"anyOf\":[" + schemaOf<typename OptionalOf<T>::Value, D>() + ",{\"type\":\"null\"}]}";
    else if constexpr (VectorOf<T>::value)
        return "{\"type\":\"array\",\"items\":" + schemaOf<typename VectorOf<T>::Value, D>() + "}";
    else
        return structureSchema<T, D>();
}

[[noreturn]] inline void refuse(const std::string& place, const std::string& expected) {
    throw ValueError(place.empty() ? expected : place + ": " + expected);
}

inline std::string member(const std::string& place, std::string_view name) {
    return place.empty() ? std::string(name) : place + "." + std::string(name);
}

inline double parseNumber(std::string_view token, const std::string& place) {
    if (!json::detail::isNumber(token))
        refuse(place, "expected a number");
    // std::from_chars for floating point is missing from older libc++; a classic-locale stream is portable.
    std::istringstream stream{std::string(token)};
    stream.imbue(std::locale::classic());
    double value = 0;
    stream >> value;
    if (stream.fail() || !std::isfinite(value))
        refuse(place, "expected a finite number");
    return value;
}

template <integer T>
T parseInteger(std::string_view token, long long min, long long max, const std::string& place) {
    const auto expected = "expected an integer from " + std::to_string(min) + " to " + std::to_string(max);
    if (!json::detail::isNumber(token))
        refuse(place, expected);
    long long value = 0;
    if (token.find_first_of(".eE") == std::string_view::npos) {
        const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
        if (error != std::errc{} || end != token.data() + token.size())
            refuse(place, expected);
    } else {
        const double parsed = parseNumber(token, place);
        if (std::trunc(parsed) != parsed || parsed < static_cast<double>(min) || parsed > static_cast<double>(max))
            refuse(place, expected);
        value = static_cast<long long>(parsed);
    }
    if (value < min || value > max)
        refuse(place, expected);
    return static_cast<T>(value);
}

/// Decodes `text`, one JSON value without surrounding space, into `out`.
template <typename T>
void read(std::string_view text, T& out, const std::string& place);

template <typename T>
void readStructure(std::string_view text, T& out, const std::string& place) {
    if (!text.starts_with('{'))
        refuse(place, "expected an object");
    std::map<std::string, std::string_view> given;
    json::Reader                            reader{text};
    reader.object([&](const std::string& key) {
        if (!given.emplace(key, reader.rawValue()).second)
            refuse(member(place, key), "given twice");
    });
    bridge::forEachField(out, [&](const auto& description, auto& value) {
        using Description = std::remove_cvref_t<decltype(description)>;
        using M           = std::remove_cvref_t<decltype(value)>;
        const auto where  = member(place, description.name);
        const auto found  = given.find(std::string(description.name));
        if (found == given.end()) {
            if constexpr (OptionalOf<M>::value)
                value.reset();
            else
                refuse(where, "required");
            return;
        }
        if constexpr (Description::bounded) {
            if constexpr (integer<M>)
                value = parseInteger<M>(found->second, static_cast<long long>(description.min), static_cast<long long>(description.max), where);
            else {
                const double parsed = parseNumber(found->second, where);
                if (parsed < static_cast<double>(description.min) || parsed > static_cast<double>(description.max))
                    refuse(where,
                           "expected a number from " + number(static_cast<double>(description.min)) + " to " + number(static_cast<double>(description.max)));
                value = static_cast<M>(parsed);
            }
        } else
            read(found->second, value, where);
        given.erase(found);
    });
    if (!given.empty())
        refuse(member(place, given.begin()->first), "unknown property");
}

template <typename T>
void read(std::string_view text, T& out, const std::string& place) {
    if constexpr (boolean<T>) {
        if (text != "true" && text != "false")
            refuse(place, "expected true or false");
        out = text == "true";
    } else if constexpr (std::same_as<T, std::string>) {
        if (!text.starts_with('"'))
            refuse(place, "expected a string");
        out = transport::stringValue(text);
    } else if constexpr (integer<T>)
        out = parseInteger<T>(text, std::numeric_limits<T>::min(), std::numeric_limits<T>::max(), place);
    else if constexpr (floating<T>) {
        const double parsed = parseNumber(text, place);
        if (std::abs(parsed) > static_cast<double>(std::numeric_limits<T>::max()))
            refuse(place, "out of the range of its type");
        out = static_cast<T>(parsed);
    } else if constexpr (OptionalOf<T>::value) {
        if (text == "null")
            out.reset();
        else {
            typename OptionalOf<T>::Value value{};
            read(text, value, place);
            out = std::move(value);
        }
    } else if constexpr (VectorOf<T>::value) {
        if (!text.starts_with('['))
            refuse(place, "expected an array");
        out.clear();
        json::Reader reader{text};
        reader.array([&] {
            typename VectorOf<T>::Value element{};
            read(reader.rawValue(), element, place + "[" + std::to_string(out.size()) + "]");
            out.push_back(std::move(element));
        });
    } else
        readStructure(text, out, place);
}

/// Appends the JSON of `value`; stops as soon as the result outgrows its limit.
template <typename T>
void write(const T& value, std::string& out, unsigned depth) {
    if (out.size() > resultLimit)
        throw ValueError("The result exceeds " + std::to_string(resultLimit) + " bytes");
    if constexpr (boolean<T>)
        out += value ? "true" : "false";
    else if constexpr (std::same_as<T, std::string> || borrowedText<T>) {
        if constexpr (std::is_pointer_v<T>)
            if (value == nullptr)
                throw ValueError("A string of the result is a null pointer");
        const std::string_view text{value};
        if (text.size() > resultLimit)
            throw ValueError("The result exceeds " + std::to_string(resultLimit) + " bytes");
        out += json::quote(text);
    } else if constexpr (integer<T>)
        out += number(value);
    else if constexpr (floating<T>) {
        if (!std::isfinite(value))
            throw ValueError("A number of the result is not finite");
        out += number(static_cast<double>(value));
    } else if constexpr (OptionalOf<T>::value) {
        if (value)
            write(*value, out, depth);
        else
            out += "null";
    } else {
        // The depth a client may refuse is the depth this server accepts.
        if (depth >= 31)
            throw ValueError("The result is nested too deeply");
        if constexpr (VectorOf<T>::value) {
            out       += '[';
            bool first = true;
            for (const auto& element : value) {
                if (!first)
                    out += ',';
                first = false;
                write(static_cast<const typename VectorOf<T>::Value&>(element), out, depth + 1);
            }
            out += ']';
        } else {
            out       += '{';
            bool first = true;
            bridge::forEachField(value, [&](const auto& description, const auto& field) {
                if (!first)
                    out += ',';
                first = false;
                out  += json::quote(description.name) + ":";
                write(field, out, depth + 1);
            });
            out += '}';
        }
    }
}

}  // namespace detail

/// A type a tool may take as its argument: a described structure whose fields all belong to the contract.
template <typename T>
concept Input = bridge::described<T> && std::default_initializable<T> && detail::admitted<std::remove_cvref_t<T>, Direction::input>();
/// A type a tool may answer; `void` answers an acknowledgement.
template <typename T>
concept Output = std::is_void_v<T> || detail::admitted<std::remove_cvref_t<T>, Direction::output>();

/// The `inputSchema` of a tool without argument.
inline std::string emptyInputSchema() {
    return R"({"type":"object","additionalProperties":false})";
}
/// The `inputSchema` of a tool whose argument is the described structure T.
template <Input T>
std::string inputSchema() {
    return detail::structureSchema<std::remove_cvref_t<T>, Direction::input>();
}

/// Checks that the arguments of a tool without argument are an empty object.
/// @throws ValueError
inline void decodeEmpty(std::string_view arguments) {
    const transport::Object object{arguments};
    if (!object.members().empty())
        throw ValueError(object.members().begin()->first + ": unknown property");
}

/// Validates `arguments`, the whole `arguments` object of a tool call, and builds the structure.
/// @throws ValueError naming the first property that breaks the contract
/// @throws std::invalid_argument for a text that is not a bounded UTF-8 JSON object
template <Input T>
std::remove_cvref_t<T> decode(std::string_view arguments) {
    transport::validateInput(arguments);
    json::Reader reader{arguments};
    const auto   text = reader.rawValue();
    reader.end();
    std::remove_cvref_t<T> value{};
    detail::readStructure(text, value, {});
    return value;
}

/// What a result carries: the structured content the `outputSchema` describes, and a text a terminal can show.
struct Result {
    std::string structured;  ///< A JSON object, empty for `void`.
    std::string text;
};

/// Whether a result of type T is its own structured content; any other value is under `value`.
template <typename T>
inline constexpr bool isStructure = bridge::described<std::remove_cvref_t<T>>;

/// The `outputSchema` of a tool that answers T, empty for `void`.
template <Output T>
std::string outputSchema() {
    if constexpr (std::is_void_v<T>)
        return {};
    else if constexpr (isStructure<T>)
        return detail::structureSchema<std::remove_cvref_t<T>, Direction::output>();
    else
        return "{\"type\":\"object\",\"properties\":{\"value\":" + detail::schemaOf<std::remove_cvref_t<T>, Direction::output>()
               + "},\"required\":[\"value\"],\"additionalProperties\":false}";
}

/// Encodes the answer of a tool. A string is also its own text; every other value is shown as its JSON.
/// @throws ValueError for a non-finite number, an invalid UTF-8 string or a result over its limits
template <Output T>
    requires(!std::is_void_v<T>)
Result encode(const std::remove_cvref_t<T>& value) {
    using U = std::remove_cvref_t<T>;
    std::string json;
    detail::write(value, json, isStructure<T> ? 0 : 1);
    Result result;
    result.structured = isStructure<T> ? json : "{\"value\":" + json + "}";
    try {
        transport::validateInput(result.structured, resultLimit);
    } catch (const std::invalid_argument& error) {
        throw ValueError(error.what());
    }
    if constexpr (std::same_as<U, std::string> || detail::borrowedText<U>)
        result.text = std::string(std::string_view(value));
    else
        result.text = std::move(json);
    return result;
}

/// The answer of a tool that returns nothing.
inline Result acknowledgement() {
    return {.structured = {}, .text = "Done."};
}

}  // namespace webfront::mcp::values
