// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — core
// Role: The TypeScript names and declarations of the types the bridge carries (wf bindings).
// Thread: worker-safe | Alloc: unrestricted
// LLM: internal; included by the light Bridge.hpp, keep it free of the server, the senders and the watches

#pragma once

#include "../weblink/Messages.hpp"

#include <cstddef>
#include <format>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

namespace webfront::inspect {

/// False in a distribution build (WEBFRONT_DISTRIBUTION): nothing is recorded there, and no call is counted.
#if defined(WEBFRONT_DISTRIBUTION) && WEBFRONT_DISTRIBUTION
inline constexpr bool introspection = false;
#else
inline constexpr bool introspection = true;
#endif

// --- TypeScript names ------------------------------------------------------------------------------------------

namespace detail {
template <typename T>
struct typescript_tuple : std::false_type { };

template <typename T>
[[nodiscard]] std::string typescriptName();

template <typename... T>
struct typescript_tuple<std::tuple<T...>> : std::true_type {
    static std::string write() {
        std::string text = "[";
        static_cast<void>(((text += (text.size() > 1 ? ", " : "") + typescriptName<T>()), ...));
        return text + "]";
    }
};
template <typename A, typename B>
struct typescript_tuple<std::pair<A, B>> : typescript_tuple<std::tuple<A, B>> { };

template <typename Element>
[[nodiscard]] constexpr std::string_view typedArrayName() noexcept {
    using E = std::remove_cv_t<Element>;
    if constexpr (std::is_same_v<E, float>)
        return "Float32Array";
    else if constexpr (std::is_same_v<E, double>)
        return "Float64Array";
    else if constexpr (sizeof(E) == 1)
        return std::is_signed_v<E> ? "Int8Array" : "Uint8Array";
    else if constexpr (sizeof(E) == 2)
        return std::is_signed_v<E> ? "Int16Array" : "Uint16Array";
    else if constexpr (sizeof(E) == 4)
        return std::is_signed_v<E> ? "Int32Array" : "Uint32Array";
    else
        return std::is_signed_v<E> ? "BigInt64Array" : "BigUint64Array";
}

/// `text` as a TypeScript string literal.
[[nodiscard]] inline std::string quoted(std::string_view text) {
    std::string literal = "\"";
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        if (character == '"' || character == '\\')
            literal += std::string{'\\', character};
        else if (byte < 0x20 || byte == 0x7f)
            literal += std::format("\\x{:02x}", byte);
        else
            literal += character;
    }
    return literal + '"';
}

/// Set while the types of the page's declarations are written: they tell a std::bitset from a container of bytes.
inline thread_local bool namingBitsets = false;

/// The members of a union, in parentheses when it is the element of an array.
[[nodiscard]] inline std::string parenthesized(std::string type) {
    return type.find('|') == std::string::npos ? type : '(' + std::move(type) + ')';
}

template <typename T>
struct typescript_variant : std::false_type { };
template <typename... T>
struct typescript_variant<std::variant<T...>> : std::true_type {
    /// A discriminated union: `[0, A] | [1, B]`, the index of the alternative first.
    static std::string write() {
        std::string text;
        std::size_t index = 0;
        static_cast<void>(((text += (index == 0 ? "" : " | ") + ("[" + std::to_string(index) + ", " + typescriptName<T>() + "]"), ++index), ...));
        return text;
    }
};

template <typename T>
[[nodiscard]] std::string typescriptName() {
    using U = std::remove_cvref_t<T>;
    if constexpr (std::is_void_v<U>)
        return "void";
    else if constexpr (std::is_same_v<U, std::monostate>)
        return "null";
    else if constexpr (std::is_same_v<U, bool>)
        return "boolean";
    else if constexpr (std::is_arithmetic_v<U>)
        return "number";
    else if constexpr (std::is_convertible_v<U, std::string_view>)
        return "string";
    else if constexpr (msg::is_bitset_v<U>)
        return namingBitsets ? "WebFrontBitset" : "Uint8Array";
    else if constexpr (bridge::described<U>)
        return std::string{bridge::structName<U>()};
    else if constexpr (msg::is_optional_v<U>)
        return typescriptName<typename U::value_type>() + " | null";
    else if constexpr (typescript_variant<U>::value)
        return typescript_variant<U>::write();
    else if constexpr (msg::is_expected_v<U>)
        return "[true, " + (std::is_void_v<typename U::value_type> ? std::string{"null"} : typescriptName<typename U::value_type>()) + "] | [false, "
               + typescriptName<typename U::error_type>() + "]";
    else if constexpr (typescript_tuple<U>::value)
        return typescript_tuple<U>::write();
    else if constexpr (msg::container_adaptor<U>)
        return typescriptName<typename U::container_type>();
    else if constexpr (msg::mdspan_like<U>)
        return "[" + std::string{typedArrayName<typename U::element_type>()} + ", Uint32Array]";
    else if constexpr (msg::bridge_range<U>) {
        using Element = msg::bridge_range_element_t<U>;
        if constexpr (msg::is_numeric_array_element_v<Element>)
            return std::string{typedArrayName<Element>()};
        else if constexpr (msg::is_pair_v<Element>)
            // The entries of a map: the key is not constant for the page.
            return "[" + typescriptName<typename Element::first_type>() + ", " + typescriptName<typename Element::second_type>() + "][]";
        else
            return parenthesized(typescriptName<Element>()) + "[]";
    } else
        return "unknown";
}
}  // namespace detail

/// While alive, on this thread, a std::bitset is written `WebFrontBitset`: what wf bindings declares.
class BitsetNaming {
public:
    BitsetNaming() noexcept : previous(detail::namingBitsets) {
        detail::namingBitsets = true;
    }
    BitsetNaming(const BitsetNaming&)            = delete;
    BitsetNaming& operator=(const BitsetNaming&) = delete;
    ~BitsetNaming() {
        detail::namingBitsets = previous;
    }

private:
    bool previous;
};

/**
 * The TypeScript type that JavaScript gives or receives for the C++ type T on the bridge: `boolean`, `number`, `string`,
 * the typed array of a container of numbers (`Uint8Array` for a `std::bitset`, packed), `[A, B]` for a tuple or a pair,
 * `T[]` for a container of anything else (`[K, V][]` for a map), `T | null` for a `std::optional`, `[0, A] | [1, B]` for a
 * `std::variant`, `[true, T] | [false, E]` for a `std::expected`, `void`, and `unknown` for a type the bridge does not carry.
 */
template <typename T>
[[nodiscard]] std::string typescriptType() {
    return detail::typescriptName<T>();
}

/// The TypeScript declaration of one described structure, as a function that carries it needs it.
struct StructureDeclaration {
    std::string     name;
    std::type_index type;
    std::string     text;  // "/** bounds */\ntype Name = [...];\n", without `export`
};

namespace detail {
/// Appends the declarations of the described structures that T is or holds, each type once and after those it names.
template <typename T>
void declareStructures(std::vector<StructureDeclaration>& declared) {
    using U = std::remove_cvref_t<T>;
    if constexpr (bridge::described<U>) {
        const std::string     name{bridge::structName<U>()};
        const std::type_index type{typeid(U)};
        for (const auto& known : declared)
            if (known.type == type)
                return;
        // Marked before its members, which may hold the structure again (a node and its children); written after them.
        declared.push_back({name, type, {}});
        std::string fields, bounds;
        bridge::forEachMember<U>([&](const auto& member) {
            using Value = std::remove_cvref_t<decltype(std::declval<U&>().*(member.pointer))>;
            declareStructures<Value>(declared);
            fields += (fields.empty() ? "" : ", ") + std::string(member.name) + ": " + typescriptName<Value>();
            if constexpr (std::remove_cvref_t<decltype(member)>::bounded)
                bounds += (bounds.empty() ? "" : "; ") + std::string(member.name) + ": " + std::format("{} to {}", member.min, member.max);
        });
        std::erase_if(declared, [&](const auto& known) {
            return known.type == type;
        });
        declared.push_back({name, type, (bounds.empty() ? std::string{} : "/** " + bounds + " */\n") + "type " + name + " = [" + fields + "];\n"});
    } else if constexpr (msg::is_variant_v<U>) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (declareStructures<std::variant_alternative_t<I, U>>(declared), ...);
        }(std::make_index_sequence<std::variant_size_v<U>>{});
    } else if constexpr (msg::is_expected_v<U>) {
        if constexpr (!std::is_void_v<typename U::value_type>)
            declareStructures<typename U::value_type>(declared);
        declareStructures<typename U::error_type>(declared);
    } else if constexpr (requires { typename U::value_type; }) {
        if constexpr (!std::same_as<std::remove_cvref_t<typename U::value_type>, U>)
            declareStructures<typename U::value_type>(declared);
    } else if constexpr (requires { std::tuple_size<U>::value; }) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (declareStructures<std::tuple_element_t<I, U>>(declared), ...);
        }(std::make_index_sequence<std::tuple_size_v<U>>{});
    }
}

/// Refuses two structures of different types under one name.
inline void requireDistinctNames(const std::vector<StructureDeclaration>& declared) {
    std::map<std::string, std::type_index> names;
    for (const auto& structure : declared)
        if (names.try_emplace(structure.name, structure.type).first->second != structure.type)
            throw std::logic_error("Two described structures are named " + structure.name + ": give each its own name");
}
}  // namespace detail

/**
 * The TypeScript declarations of the described structures given and of those they hold: a labelled tuple each, since a
 * structure crosses the bridge as the tuple of its fields. The bounds of numeric fields are written in the comment.
 * Name every structure of a .d.ts file in one call, so that a shared one is declared once.
 *
 *     // speed: 1 to 10
 *     export type Settings = [speed: number, title: string];
 */
template <typename... T>
    requires(bridge::described<T> && ...)
[[nodiscard]] std::string typescriptDeclaration() {
    std::vector<StructureDeclaration> declared;
    (detail::declareStructures<T>(declared), ...);
    detail::requireDistinctNames(declared);
    std::string text;
    for (const auto& structure : declared) {
        // After the comment of the bounds, when there is one.
        const auto line = structure.text.starts_with("/**") ? structure.text.find('\n') + 1 : 0;
        text           += structure.text.substr(0, line) + "export " + structure.text.substr(line);
    }
    return text;
}

/// The signature of a function as a page declares it: `(a: number, b: string) => Promise<string>`. A call from JavaScript
/// always returns a Promise, also for a function that returns nothing; a `streamed` one is read with cppStream, whose call
/// gives the iterable itself.
[[nodiscard]] inline std::string typescriptWholeSignature(const std::vector<std::string>& parameters, std::string_view result, bool streamed = false) {
    std::string text = "(";
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        if (i != 0)
            text += ", ";
        // a, b, ... z, then a1, b1, ...: a name the declaration needs and the C++ signature does not give
        text += static_cast<char>('a' + i % 26);
        if (i >= 26)
            text += std::to_string(i / 26);
        text += ": " + parameters[i];
    }
    if (streamed)
        return text + ") => AsyncIterable<" + std::string(result) + ">";
    return text + ") => Promise<" + std::string(result) + ">";
}

}  // namespace webfront::inspect
