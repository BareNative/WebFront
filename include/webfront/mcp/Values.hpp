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
#include <unordered_map>
#include <utility>
#include <variant>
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

/// A dictionary with text keys: the keys are the names of the members of a JSON object.
template <typename T>
struct MapOf : std::false_type { };
template <typename V, typename C, typename A>
struct MapOf<std::map<std::string, V, C, A>> : std::true_type {
    using Value = V;
};
template <typename V, typename H, typename E, typename A>
struct MapOf<std::unordered_map<std::string, V, H, E, A>> : std::true_type {
    using Value = V;
};
/// A value of one of several types, written `{"index":N,"value":...}` as the window's `[index, value]`.
template <typename T>
struct VariantOf : std::false_type { };
template <typename... Ts>
struct VariantOf<std::variant<Ts...>> : std::true_type {
    static constexpr std::size_t count = sizeof...(Ts);
};

template <typename T, typename... Ts>
inline constexpr std::size_t occurrences = (std::size_t{std::is_same_v<T, Ts>} + ...);
template <typename... Ts>
inline constexpr bool distinctAlternatives = ((occurrences<Ts, Ts...> == 1) && ...);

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

/// Whether a variant can be reached from T, through optionals, lists, dictionaries and the members of structures. The elements
/// of a list of the window's bridge must have shapes that agree, and the value of a variant takes the shape of its alternative:
/// a list of variants would be read by an agent and refused by the window, so it is refused for both.
template <typename T, typename... Seen>
consteval bool holdsVariant() {
    if constexpr (VariantOf<T>::value)
        return true;
    else if constexpr (OptionalOf<T>::value)
        return holdsVariant<typename OptionalOf<T>::Value, Seen...>();
    else if constexpr (VectorOf<T>::value)
        return holdsVariant<typename VectorOf<T>::Value, Seen...>();
    else if constexpr (MapOf<T>::value)
        return holdsVariant<typename MapOf<T>::Value, Seen...>();
    else if constexpr (bridge::described<T>) {
        if constexpr ((std::same_as<T, Seen> || ...))
            return false;
        else {
            bool found = false;
            bridge::forEachMember<T>([&](const auto& member) {
                using Field = std::remove_cvref_t<decltype(std::declval<T&>().*(member.pointer))>;
                if constexpr (holdsVariant<Field, T, Seen...>())
                    found = true;
            });
            return found;
        }
    } else
        return false;
}

template <typename T, Direction D, typename... Seen>
consteval bool admittedMembers() {
    bool                          all = true;
    std::vector<std::string_view> names;
    bridge::forEachMember<T>([&](const auto& member) {
        // The bridge reads a field by its position, JSON by its name: two fields of one name cannot both be given.
        if (std::ranges::find(names, std::string_view(member.name)) != names.end())
            all = false;
        names.push_back(member.name);
        using Field = std::remove_reference_t<decltype(std::declval<T&>().*(member.pointer))>;
        if constexpr (!admitted<std::remove_const_t<Field>, D, Seen...>() || (D == Direction::input && std::is_const_v<Field>))
            all = false;
        // Two properties of one member would overwrite each other once both are validated.
        if constexpr (D == Direction::input) {
            unsigned described = 0;
            bridge::forEachMember<T>([&](const auto& other) {
                if constexpr (requires { member.pointer == other.pointer; })
                    described += member.pointer == other.pointer ? 1U : 0U;
            });
            if (described > 1)
                all = false;
        }
    });
    return all;
}

/// Whether T belongs to the contract. `Seen` are the structures that hold it: a structure that holds itself has no finite
/// schema and is refused.
template <typename T, Direction D, typename... Seen>
consteval bool admitted() {
    if constexpr (!std::same_as<T, std::remove_cv_t<T>>)  // a volatile bool would pass for an integer
        return false;
    else if constexpr (boolean<T> || integer<T> || floating<T> || std::same_as<T, std::string>)
        return true;
    else if constexpr (borrowedText<T>)
        return D == Direction::output;
    else if constexpr (OptionalOf<T>::value) {
        using V = typename OptionalOf<T>::Value;
        if constexpr (OptionalOf<V>::value)  // null could not say which of the two is empty
            return false;
        else
            return admitted<V, D, Seen...>();
    } else if constexpr (VectorOf<T>::value) {
        using V = typename VectorOf<T>::Value;
        return admitted<V, D, Seen...>() && !holdsVariant<V, Seen...>();
    } else if constexpr (MapOf<T>::value) {
        using V = typename MapOf<T>::Value;
        if constexpr (OptionalOf<V>::value)  // a member that is null and a member that is absent would be one
            return false;
        else
            return admitted<V, D, Seen...>() && !holdsVariant<V, Seen...>();
    } else if constexpr (VariantOf<T>::value) {
        return []<typename... Ts>(std::type_identity<std::variant<Ts...>>) consteval {
            // At least two alternatives, none twice (the index tells which), none without a value of its own, and the first
            // one an input can start from.
            if constexpr (sizeof...(Ts) < 2 || (std::is_void_v<Ts> || ...) || (OptionalOf<Ts>::value || ...) || (std::same_as<Ts, std::monostate> || ...))
                return false;
            else
                return distinctAlternatives<Ts...> && (admitted<Ts, D, Seen...>() && ...) && (D == Direction::output || std::default_initializable<T>);
        }(std::type_identity<T>{});
    } else if constexpr (bridge::described<T>) {
        if constexpr ((std::same_as<T, Seen> || ...))
            return false;
        else if constexpr (D == Direction::input && !(std::default_initializable<T> && std::movable<T>))  // the decoder builds it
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

/// The bounds a floating member really has, the same for its schema, its arguments and its results: within the range of
/// its type, and widened to what the type makes of them (0.1 stored in a float is a little more than 0.1).
template <floating T>
std::pair<double, double> effectiveBounds(double min, double max) {
    constexpr auto limit = static_cast<double>(std::numeric_limits<T>::max());
    if (std::isnan(min) || std::isnan(max) || min > max || min > limit || max < -limit)
        throw std::logic_error("The bounds of a described member admit no value of its type");
    const double low = std::clamp(min, -limit, limit), high = std::clamp(max, -limit, limit);
    return {std::min(low, static_cast<double>(static_cast<T>(low))), std::max(high, static_cast<double>(static_cast<T>(high)))};
}

template <typename T, typename Bound>
std::string boundedSchema(Bound min, Bound max) {
    if constexpr (integer<T>) {
        if (static_cast<T>(min) > static_cast<T>(max))
            throw std::logic_error("The bounds of a described member admit no value of its type");
        return "{\"type\":\"integer\",\"minimum\":" + number(static_cast<T>(min)) + ",\"maximum\":" + number(static_cast<T>(max)) + "}";
    } else {
        const auto [low, high] = effectiveBounds<T>(static_cast<double>(min), static_cast<double>(max));
        return "{\"type\":\"number\",\"minimum\":" + number(low) + ",\"maximum\":" + number(high) + "}";
    }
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
        // json::quote copies other bytes as they are, and one such name would make the whole tool list unreadable.
        try {
            transport::validateInput(json::quote(member.name));
        } catch (const std::invalid_argument&) {
            throw std::logic_error("The name of a described member is not UTF-8");
        }
        properties += (properties.empty() ? "" : ",") + json::quote(member.name) + ":" + schema;
        if constexpr (D == Direction::output || !OptionalOf<M>::value)
            required += (required.empty() ? "" : ",") + json::quote(member.name);
    });
    return "{\"type\":\"object\",\"properties\":{" + properties + "}" + (required.empty() ? "" : ",\"required\":[" + required + "]")
           + ",\"additionalProperties\":false}";
}

template <Direction D, typename... Ts>
std::string variantSchema(std::type_identity<std::variant<Ts...>>) {
    std::string alternatives;
    std::size_t index = 0;
    const auto  add   = [&]<typename A>(std::type_identity<A>) {
        alternatives += (alternatives.empty() ? "" : ",") + std::string("{\"type\":\"object\",\"properties\":{\"index\":{\"const\":") + std::to_string(index++)
                        + "},\"value\":" + schemaOf<A, D>() + "},\"required\":[\"index\",\"value\"],\"additionalProperties\":false}";
    };
    (add(std::type_identity<Ts>{}), ...);
    return "{\"oneOf\":[" + alternatives + "]}";
}

template <typename T, Direction D>
std::string schemaOf() {
    if constexpr (boolean<T>)
        return "{\"type\":\"boolean\"}";
    else if constexpr (std::same_as<T, std::string> || borrowedText<T>)
        return "{\"type\":\"string\"}";
    else if constexpr (integer<T>)
        return boundedSchema<T>(std::numeric_limits<T>::min(), std::numeric_limits<T>::max());
    else if constexpr (floating<T>)  // a client must know that 1e50 does not fit a float, nor 1e309 a double
        return boundedSchema<T>(-std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity());
    else if constexpr (OptionalOf<T>::value)
        return "{\"anyOf\":[" + schemaOf<typename OptionalOf<T>::Value, D>() + ",{\"type\":\"null\"}]}";
    else if constexpr (VectorOf<T>::value)
        return "{\"type\":\"array\",\"items\":" + schemaOf<typename VectorOf<T>::Value, D>() + "}";
    else if constexpr (MapOf<T>::value)
        return "{\"type\":\"object\",\"additionalProperties\":" + schemaOf<typename MapOf<T>::Value, D>() + "}";
    else if constexpr (VariantOf<T>::value)
        return variantSchema<D>(std::type_identity<T>{});
    else
        return structureSchema<T, D>();
}

[[noreturn]] inline void refuse(const std::string& place, const std::string& expected) {
    throw ValueError(place.empty() ? expected : place + ": " + expected);
}

inline std::string member(const std::string& place, std::string_view name) {
    return place.empty() ? std::string(name) : place + "." + std::string(name);
}

/// A name a client chose, as an error may show it: at most 64 bytes, cut between two characters, without a control
/// character. It is read in logs and by a model.
inline std::string shown(std::string_view key) {
    constexpr std::size_t limit = 64;
    std::string           text;
    if (key.size() > limit) {
        auto size = limit;
        while (size > 0 && (static_cast<unsigned char>(key[size]) & 0xC0) == 0x80)
            --size;
        text = std::string(key.substr(0, size)) + "...";
    } else
        text = std::string(key);
    for (char& c : text)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
            c = '?';
    return text;
}

/// Whether a JSON number is too small for a double, so that it is zero for all practical purposes: its first significant
/// digit is below 10^-308. Such a number is valid and the type cannot hold it; it reads as zero.
inline bool underflows(std::string_view token) {
    bool           afterPoint = false;
    long long      exponent   = 0;
    std::ptrdiff_t leading    = 0;  // the position of the first significant digit, counted from the point
    bool           found      = false;
    std::size_t    index      = token.starts_with('-') ? 1 : 0;
    for (; index < token.size() && token[index] != 'e' && token[index] != 'E'; ++index) {
        const char c = token[index];
        if (c == '.') {
            afterPoint = true;
            continue;
        }
        if (!found) {
            if (c == '0') {
                if (afterPoint)
                    --leading;
                continue;
            }
            found = true;
            if (afterPoint)
                --leading;  // 0.5 is 5 * 10^-1
            else
                leading = 0;
            continue;
        }
        if (!afterPoint)
            ++leading;
    }
    if (!found)
        return true;  // zero in any spelling
    if (index < token.size()) {
        auto written = token.substr(index + 1);
        if (written.starts_with('+'))
            written.remove_prefix(1);
        if (std::from_chars(written.data(), written.data() + written.size(), exponent).ec != std::errc{})
            exponent = written.starts_with('-') ? -1'000'000'000 : 1'000'000'000;
    }
    return exponent + leading < -308;
}

inline double parseNumber(std::string_view token, const std::string& place) {
    if (!json::detail::isNumber(token))
        refuse(place, "expected a number");
    double value = 0;
#ifdef __cpp_lib_to_chars
    const bool read = std::from_chars(token.data(), token.data() + token.size(), value).ec == std::errc{};
#else
    // std::from_chars for floating point is missing from older libc++; a classic-locale stream is portable. libc++ flags
    // a subnormal, which is representable, as a failure.
    std::istringstream stream{std::string(token)};
    stream.imbue(std::locale::classic());
    stream >> value;
    const bool read = !stream.fail() || std::fpclassify(value) == FP_SUBNORMAL;
#endif
    if (!read && underflows(token))
        return token.starts_with('-') ? -0.0 : 0.0;
    if (!read || !std::isfinite(value))
        refuse(place, "expected a finite number");
    return value;
}

/// The exact value of a JSON number that is an integer of at most 18 digits, whatever its spelling (`4.0`, `3e1`);
/// nothing for any other one. No rounding through a double: 30.000000000000000001 is not 30.
inline std::optional<long long> exactInteger(std::string_view token) {
    const bool negative = token.starts_with('-');
    if (negative)
        token.remove_prefix(1);
    const auto  mark = token.find_first_of("eE");
    long long   exponent{};
    std::string digits;
    if (mark != std::string_view::npos) {
        auto written = token.substr(mark + 1);
        if (written.starts_with('+'))
            written.remove_prefix(1);
        if (std::from_chars(written.data(), written.data() + written.size(), exponent).ec != std::errc{})
            exponent = written.starts_with('-') ? -1'000'000'000 : 1'000'000'000;
        exponent = std::clamp(exponent, -1'000'000'000LL, 1'000'000'000LL);
    }
    bool fraction = false;
    for (const char c : token.substr(0, mark)) {
        if (c == '.') {
            fraction = true;
            continue;
        }
        digits += c;
        if (fraction)
            --exponent;
    }
    digits.erase(0, digits.find_first_not_of('0'));  // npos erases a zero whole
    if (digits.empty())
        return 0;
    for (; digits.back() == '0'; ++exponent)
        digits.pop_back();
    if (exponent < 0 || static_cast<long long>(digits.size()) + exponent > 18)
        return std::nullopt;
    digits.append(static_cast<std::size_t>(exponent), '0');
    long long value = 0;
    std::from_chars(digits.data(), digits.data() + digits.size(), value);
    return negative ? -value : value;
}

template <integer T>
T parseInteger(std::string_view token, long long min, long long max, const std::string& place) {
    const auto value = json::detail::isNumber(token) ? exactInteger(token) : std::nullopt;
    if (!value || *value < min || *value > max)
        refuse(place, "expected an integer from " + std::to_string(min) + " to " + std::to_string(max));
    return static_cast<T>(*value);
}

/// Decodes `text`, one JSON value without surrounding space, into `out`.
template <typename T>
void read(std::string_view text, T& out, const std::string& place);

/// Decodes `{"index":N,"value":...}` into the alternative N.
template <typename... Ts>
void readVariant(std::string_view text, std::variant<Ts...>& out, const std::string& place) {
    if (!text.starts_with('{'))
        refuse(place, "expected an object with an index and a value");
    std::map<std::string, std::string_view> given;
    json::Reader                            reader{text};
    reader.object([&](const std::string& key) {
        if (!given.emplace(key, reader.rawValue()).second)
            refuse(member(place, shown(key)), "given twice");
    });
    for (const auto& [key, value] : given)
        if (key != "index" && key != "value")
            refuse(member(place, shown(key)), "unknown property");
    if (!given.contains("index") || !given.contains("value"))
        refuse(place, "expected an index and a value");
    const auto  index = parseInteger<int>(given.at("index"), 0, static_cast<long long>(sizeof...(Ts)) - 1, member(place, "index"));
    std::size_t at    = 0;
    const auto  one   = [&]<typename A>(std::type_identity<A>) {
        if (at++ != static_cast<std::size_t>(index))
            return;
        A value{};
        read(given.at("value"), value, member(place, "value"));
        out = std::move(value);
    };
    (one(std::type_identity<Ts>{}), ...);
}

template <typename T>
void readStructure(std::string_view text, T& out, const std::string& place) {
    if (!text.starts_with('{'))
        refuse(place, "expected an object");
    std::map<std::string, std::string_view> given;
    json::Reader                            reader{text};
    reader.object([&](const std::string& key) {
        if (!given.emplace(key, reader.rawValue()).second)
            refuse(member(place, shown(key)), "given twice");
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
                const auto [low, high] = effectiveBounds<M>(static_cast<double>(description.min), static_cast<double>(description.max));
                const double parsed    = parseNumber(found->second, where);
                if (parsed < low || parsed > high)
                    refuse(where, "expected a number from " + number(low) + " to " + number(high));
                value = static_cast<M>(parsed);
            }
        } else
            read(found->second, value, where);
        given.erase(found);
    });
    if (!given.empty())
        refuse(member(place, shown(given.begin()->first)), "unknown property");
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
    } else if constexpr (MapOf<T>::value) {
        if (!text.starts_with('{'))
            refuse(place, "expected an object");
        out.clear();
        json::Reader reader{text};
        reader.object([&](const std::string& key) {
            typename MapOf<T>::Value value{};
            read(reader.rawValue(), value, member(place, shown(key)));
            if (!out.emplace(key, std::move(value)).second)
                refuse(member(place, shown(key)), "given twice");
        });
    } else if constexpr (VariantOf<T>::value) {
        readVariant(text, out, place);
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
        if (depth >= 32)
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
        } else if constexpr (MapOf<T>::value) {
            // Sorted by key, so that the same dictionary is always the same text, whatever container holds it.
            std::vector<const typename T::value_type*> entries;
            entries.reserve(value.size());
            for (const auto& entry : value)
                entries.push_back(&entry);
            std::ranges::sort(entries, [](const auto* left, const auto* right) {
                return left->first < right->first;
            });
            out       += '{';
            bool first = true;
            for (const auto* entry : entries) {
                if (!first)
                    out += ',';
                first = false;
                out  += json::quote(entry->first) + ":";
                write(entry->second, out, depth + 1);
            }
            out += '}';
        } else if constexpr (VariantOf<T>::value) {
            if (value.valueless_by_exception())
                throw ValueError("A variant of the result has no value");
            out += "{\"index\":" + std::to_string(value.index()) + ",\"value\":";
            std::visit(
                [&](const auto& alternative) {
                    write(alternative, out, depth + 1);
                },
                value);
            out += '}';
        } else {
            out       += '{';
            bool first = true;
            bridge::forEachField(value, [&](const auto& description, const auto& field) {
                if (!first)
                    out += ',';
                first = false;
                out  += json::quote(description.name) + ":";
                // A result keeps what its own schema promises.
                if constexpr (std::remove_cvref_t<decltype(description)>::bounded) {
                    using M = std::remove_cvref_t<decltype(field)>;
                    if constexpr (integer<M>) {
                        if (field < description.min || field > description.max)
                            throw ValueError(std::string(description.name) + ": the result is out of its bounds");
                    } else {
                        const auto [low, high] = effectiveBounds<M>(static_cast<double>(description.min), static_cast<double>(description.max));
                        if (!(static_cast<double>(field) >= low && static_cast<double>(field) <= high))
                            throw ValueError(std::string(description.name) + ": the result is out of its bounds");
                    }
                }
                write(field, out, depth + 1);
            });
            out += '}';
        }
    }
}

}  // namespace detail

namespace detail {
template <typename T>
std::string shapeOf();
template <typename... Ts>
std::string variantShape(std::type_identity<std::variant<Ts...>>) {
    std::string alternatives;
    ((alternatives += (alternatives.empty() ? "" : ",") + shapeOf<Ts>()), ...);
    return "{\"v\":[" + alternatives + "]}";
}
/// The shape a value has in the window's bridge, for the view that must give it the same one (ADR-030 section 6): `"b"`,
/// `"s"`, `"n"`, `{"a":<typed array>}`, `{"l":<element>}`, `{"o":<value>}`, `{"m":<value>}` (a dictionary, the list of its `[key, value]` entries),
/// `{"v":[<value>,...]}` (a variant, `[index, value]`) or `{"t":[[<name>,<field>],...]}`.
template <typename T>
std::string shapeOf() {
    if constexpr (boolean<T>)
        return "\"b\"";
    else if constexpr (std::same_as<T, std::string> || borrowedText<T>)
        return "\"s\"";
    else if constexpr (integer<T> || floating<T>)
        return "\"n\"";
    else if constexpr (OptionalOf<T>::value)
        return "{\"o\":" + shapeOf<typename OptionalOf<T>::Value>() + "}";
    else if constexpr (VectorOf<T>::value) {
        using E = typename VectorOf<T>::Value;
        if constexpr (floating<E>)
            return "{\"a\":\"Float" + std::to_string(sizeof(E) * 8) + "Array\"}";
        else if constexpr (integer<E>)
            return std::string("{\"a\":\"") + (std::is_signed_v<E> ? "Int" : "Uint") + std::to_string(sizeof(E) * 8) + "Array\"}";
        else
            return "{\"l\":" + shapeOf<E>() + "}";
    } else if constexpr (MapOf<T>::value)
        return "{\"m\":" + shapeOf<typename MapOf<T>::Value>() + "}";
    else if constexpr (VariantOf<T>::value)
        return variantShape(std::type_identity<T>{});
    else {
        std::string fields;
        bridge::forEachMember<T>([&](const auto& member) {
            using M = std::remove_cvref_t<decltype(std::declval<T&>().*(member.pointer))>;
            fields += (fields.empty() ? "[" : ",[") + json::quote(member.name) + "," + shapeOf<M>() + "]";
        });
        return "{\"t\":[" + fields + "]}";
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

namespace detail {
/// Runs `read` on a client's text: a syntax error of the JSON is a broken contract like any other.
template <typename Read>
auto checked(Read&& read) {
    try {
        return read();
    } catch (const ValueError&) {
        throw;
    } catch (const std::runtime_error&) {
        throw ValueError("The arguments are not a bounded UTF-8 JSON object");
    } catch (const std::invalid_argument&) {
        throw ValueError("The arguments are not a bounded UTF-8 JSON object");
    }
}
}  // namespace detail

/// Checks that the arguments of a tool without argument are an empty object.
/// @throws ValueError
inline void decodeEmpty(std::string_view arguments) {
    detail::checked([&] {
        const transport::Object object{arguments};
        if (!object.members().empty())
            throw ValueError(detail::shown(object.members().begin()->first) + ": unknown property");
    });
}

/// Validates `arguments`, the whole `arguments` object of a tool call, and builds the structure.
/// @throws ValueError naming the first property that breaks the contract, or for a text that is not such an object
template <Input T>
std::remove_cvref_t<T> decode(std::string_view arguments) {
    return detail::checked([&] {
        transport::validateInput(arguments);
        json::Reader reader{arguments};
        const auto   text = reader.rawValue();
        reader.end();
        std::remove_cvref_t<T> value{};
        detail::readStructure(text, value, {});
        return value;
    });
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
