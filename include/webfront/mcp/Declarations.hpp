// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — mcp
// Role: The TypeScript declarations of the application's MCP catalogue, from the JSON Schemas the tools announce (ADR-032, #945).
// Thread: worker-safe | Alloc: unrestricted
// LLM: no socket and no server here; a schema that cannot be translated becomes `unknown`, never an error

// A script that calls the tools of an application needs the shape of what they return. The declarations come from the
// schemas the catalogue announces: those WebFront derives from the described structures, and those a tool gives itself
// (`mcp::JsonSchema`), so that one translator serves every form of tool. The translator reads the subset of JSON Schema
// the catalogue uses (`type`, `properties`, `required`, `items`, `prefixItems`, `enum`, `const`, `anyOf`, `oneOf`,
// `allOf`, `additionalProperties`, `description`); anything else, a `$ref` included, is `unknown`.

#pragma once

#include "Tools.hpp"
#include "transport/Json.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace webfront::mcp {

/// Which tools of the catalogue a set of declarations describes.
struct DeclarationOptions {
    /// Only the tools that never write (`readOnly`), for a script that must not change anything.
    bool readOnlyOnly = false;
    /// Tools to leave out, such as the tools that run scripts (a script never calls one).
    std::vector<std::string> without{};
};

namespace declarations {

/// The deepest schema translated; a deeper one is `unknown`.
inline constexpr std::size_t depthLimit = 24;
/// The longest a translated type may be; a longer one is `unknown`.
inline constexpr std::size_t typeLimit = 64 * 1024;
/// The longest a description may be in a declaration.
inline constexpr std::size_t descriptionLimit = 400;

namespace detail {

inline bool identifier(std::string_view name) {
    if (name.empty() || (name[0] >= '0' && name[0] <= '9'))
        return false;
    return std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$';
    });
}

inline std::string propertyName(std::string_view name) {
    return identifier(name) ? std::string(name) : json::quote(name);
}

/// A description as a one-line comment: no end of comment, no line break, bounded, cut between two characters.
inline std::string comment(std::string_view text) {
    std::string out;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        // A character is copied whole or not at all, so that a cut never leaves half of one.
        std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 1;
        if (i + length > text.size())
            length = text.size() - i;
        std::string piece;
        if (length > 1)
            piece.assign(text.substr(i, length));
        else {
            const char c = text[i];
            if (c == '\n' || c == '\r' || c == '\t')
                piece = " ";
            else if (c == '*' && i + 1 < text.size() && text[i + 1] == '/') {
                piece  = "* /";
                length = 2;
            } else if (lead < 0x20 || c == 0x7f)
                piece = " ";
            else
                piece = std::string(1, c);
        }
        if (out.size() + piece.size() > descriptionLimit)
            break;
        out += piece;
        i   += length;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

inline std::string literal(std::string_view raw) {
    if (raw == "true" || raw == "false" || raw == "null")
        return std::string(raw);
    if (!raw.empty() && raw.front() == '"')
        return std::string(raw);  // a JSON string is a TypeScript string literal
    if (json::detail::isNumber(raw))
        return std::string(raw);
    return "unknown";
}

inline std::vector<std::string> elements(std::string_view array) {
    std::vector<std::string> raw;
    json::Reader             reader{array};
    reader.array([&] {
        raw.emplace_back(reader.rawValue());
    });
    reader.end();
    return raw;
}

inline std::string join(const std::vector<std::string>& parts, std::string_view separator) {
    if (parts.empty())
        return "never";
    if (parts.size() == 1)
        return parts.front();
    std::string joined = "(";
    for (std::size_t i = 0; i < parts.size(); ++i)
        joined += (i == 0 ? "" : std::string(separator)) + parts[i];
    return joined + ")";
}

inline std::string translate(std::string_view schema, std::size_t depth, std::string_view indent);

inline std::string objectType(const transport::Object& schema, std::size_t depth, std::string_view indent) {
    const std::string        inner = std::string(indent) + "  ";
    std::vector<std::string> required;
    if (schema.has("required"))
        for (const auto& name : elements(schema.raw("required")))
            required.push_back(transport::stringValue(name));
    std::string body;
    if (schema.has("properties")) {
        const transport::Object properties{schema.raw("properties")};
        // The members in the order the schema gave them: std::map sorts, and the order of a tuple-like structure matters to a reader.
        std::vector<std::pair<std::size_t, std::string>> ordered;
        {
            const auto   text = schema.raw("properties");
            json::Reader reader{text};
            std::size_t  position = 0;
            reader.object([&](const std::string& key) {
                ordered.emplace_back(position++, key);
                reader.skipValue();
            });
        }
        for (const auto& [position, name] : ordered) {
            const auto raw = properties.raw(name);
            if (raw == "false")
                continue;  // a member that may not be there is not in the declaration
            if (raw == "true") {
                body += inner + propertyName(name) + (std::ranges::find(required, name) != required.end() ? "" : "?") + ": unknown;\n";
                continue;
            }
            const transport::Object member{raw};
            const std::string       note = member.has("description") ? comment(member.string("description")) : std::string{};
            if (!note.empty())
                body += inner + "/** " + note + " */\n";
            const bool needed = std::ranges::find(required, name) != required.end();
            body             += inner + propertyName(name) + (needed ? "" : "?") + ": " + translate(properties.raw(name), depth + 1, inner) + ";\n";
        }
    }
    const std::string extra = schema.raw("additionalProperties", "true");
    if (extra == "true" && !schema.has("properties"))
        return "Record<string, unknown>";
    if (extra == "false" && !schema.has("properties"))
        return "Record<string, never>";
    // Absent or `true`, extra members are allowed by the schema: with named members they stay possible to write and to read,
    // as `unknown`. A schema for them is a dictionary and stays.
    if (extra == "true" && schema.has("properties"))
        body += inner + "[key: string]: unknown;\n";
    if (extra != "true" && extra != "false") {
        // The schema of the other members does not cover the named ones: with named members the index signature must admit
        // them too, which `unknown` does for any type.
        const auto others = schema.has("properties") ? std::string("unknown") : translate(extra, depth + 1, inner);
        body             += inner + "[key: string]: " + others + ";\n";
    }
    return body.empty() ? "{}" : "{\n" + body + std::string(indent) + "}";
}

inline std::string typed(const transport::Object& schema, std::string_view type, std::size_t depth, std::string_view indent) {
    if (type == "string")
        return "string";
    if (type == "number" || type == "integer")
        return "number";
    if (type == "boolean")
        return "boolean";
    if (type == "null")
        return "null";
    if (type == "array") {
        if (schema.has("prefixItems")) {
            // A tuple has the length the schema allows: the first `minItems` elements are there, the others may be, and what
            // follows the prefix is `items` (nothing when it is `false`).
            std::size_t required = 0;
            if (schema.has("minItems"))
                required = static_cast<std::size_t>(std::max(0, std::atoi(schema.raw("minItems").c_str())));
            std::string list;
            std::size_t index = 0;
            for (const auto& item : elements(schema.raw("prefixItems"))) {
                list += (index == 0 ? "" : ", ") + translate(item, depth + 1, indent) + (index < required ? "" : "?");
                ++index;
            }
            const auto rest = schema.raw("items", "true");
            if (rest != "false")
                list += (index == 0 ? "" : ", ") + std::string("...") + (rest == "true" ? std::string("unknown") : translate(rest, depth + 1, indent)) + "[]";
            return "[" + list + "]";
        }
        if (!schema.has("items"))
            return "unknown[]";
        const auto element = translate(schema.raw("items"), depth + 1, indent);
        // Array<T> reads the same whatever T is; T[] needs the parentheses a union brings.
        return element.find_first_of(" |&\n{") == std::string::npos ? element + "[]" : "Array<" + element + ">";
    }
    if (type == "object")
        return objectType(schema, depth, indent);
    return "unknown";
}

inline std::string translateObject(const transport::Object& schema, std::size_t depth, std::string_view indent) {
    if (schema.has("const"))
        return literal(schema.raw("const"));
    if (schema.has("enum")) {
        std::vector<std::string> values;
        for (const auto& value : elements(schema.raw("enum")))
            values.push_back(literal(value));
        return join(values, " | ");
    }
    for (const auto& [key, separator] : {
             std::pair{"anyOf", " | "},
             std::pair{"oneOf", " | "},
             std::pair{"allOf", " & "}
    }) {
        if (!schema.has(key))
            continue;
        std::vector<std::string> parts;
        for (const auto& part : elements(schema.raw(key)))
            parts.push_back(translate(part, depth + 1, indent));
        return join(parts, separator);
    }
    if (schema.has("type")) {
        const auto type = schema.raw("type");
        if (!type.empty() && type.front() == '[') {
            std::vector<std::string> parts;
            for (const auto& name : elements(type))
                parts.push_back(typed(schema, transport::stringValue(name), depth, indent));
            return join(parts, " | ");
        }
        return typed(schema, transport::stringValue(type), depth, indent);
    }
    if (schema.has("properties"))
        return objectType(schema, depth, indent);
    return "unknown";
}

inline std::string translate(std::string_view schema, std::size_t depth, std::string_view indent) {
    if (depth > depthLimit)
        return "unknown";
    try {
        const transport::Object object{schema};
        auto                    type = translateObject(object, depth, indent);
        return type.size() > typeLimit ? "unknown" : type;
    } catch (const std::exception&) {  // not an object (`true`), not UTF-8, too large: no type to give
        return "unknown";
    }
}

}  // namespace detail

/// The TypeScript type of a JSON Schema. A schema this translator does not read, or that is not valid JSON, gives
/// `unknown`: a declaration that is too wide is safe, an error would hide the whole catalogue.
/// `indent` is the indentation of the line the type starts on, for the lines of an object type.
[[nodiscard]] inline std::string typeScript(std::string_view schema, std::string_view indent = "") {
    return detail::translate(schema, 0, indent);
}

}  // namespace declarations

namespace detail {

/// The tools a script may call: those of the model, and only those that never write when `readOnlyOnly`.
inline bool callableByCode(const Tool& tool, const DeclarationOptions& options) {
    return tool.exposed.model && (!options.readOnlyOnly || tool.exposed.readOnly) && std::ranges::find(options.without, tool.name) == options.without.end();
}

/// Whether the arguments of a tool may all be left out (so is the parameter).
/// Whether the schema constrains the object as a whole, beyond its named properties: a composition, a reference, a count of
/// members, a pattern of names. Such a schema cannot be judged from `properties` and `required` alone.
inline bool constrainsWhole(const transport::Object& schema) {
    for (const auto* key : {"anyOf",
                            "oneOf",
                            "allOf",
                            "not",
                            "if",
                            "then",
                            "else",
                            "$ref",
                            "dependentRequired",
                            "dependentSchemas",
                            "dependencies",
                            "minProperties",
                            "maxProperties",
                            "patternProperties",
                            "propertyNames",
                            "unevaluatedProperties"})
        if (schema.has(key))
            return true;
    return false;
}

inline bool inputOptional(const Tool& tool) {
    try {
        const transport::Object schema{tool.inputSchema};
        // Only a schema that says what it requires in `required` can be judged: with a composition, a reference or a
        // constraint on the whole object, an empty object may be refused, and the parameter stays mandatory.
        if (constrainsWhole(schema))
            return false;
        if (!schema.has("required"))
            return true;
        return declarations::detail::elements(schema.raw("required")).empty();
    } catch (const std::exception&) {
        return false;
    }
}

/// Whether the tool takes no argument at all: an object with no property that admits none.
inline bool takesNothing(const Tool& tool) {
    try {
        const transport::Object schema{tool.inputSchema};
        return !schema.has("properties") && schema.raw("additionalProperties", "true") == "false" && !constrainsWhole(schema);
    } catch (const std::exception&) {
        return false;
    }
}

/// What a script receives from a tool: its structured content. A tool that announces no output schema gives `unknown`,
/// except a described tool with no result, which acknowledges and gives `void`.
inline std::string resultType(const Tool& tool) {
    if (!tool.outputSchema.empty())
        return declarations::typeScript(tool.outputSchema, "  ");
    return tool.ownSchema ? "unknown" : "void";
}

inline std::string declarationsOf(const std::vector<Tool>& tools, std::string_view application, const DeclarationOptions& options) {
    std::string out = "// The tools of " + declarations::detail::comment(application)
                      + ", written by WebFront from the catalogue of its MCP. Do not edit.\n"
                        "// Each tool takes its arguments as one object and resolves to its structured result; a refusal or an error of the\n"
                        "// tool rejects with the code and the message it gave.\n"
                        "declare const tools: {\n";
    for (const auto& tool : tools) {
        if (!callableByCode(tool, options))
            continue;
        auto note = declarations::detail::comment(tool.exposed.description);
        if (!note.empty() && note.back() != '.')
            note += '.';
        out += "  /** " + note
               + (tool.exposed.readOnly              ? " Read-only."
                  : tool.exposed.writesConditionally ? " Reads; writes only when writes are allowed."
                                                     : " Writes.")
               + " */\n";
        out += "  " + declarations::detail::propertyName(tool.name) + "(";
        if (!takesNothing(tool))
            out += std::string("input") + (inputOptional(tool) ? "?" : "") + ": " + declarations::typeScript(tool.inputSchema, "  ");
        out += "): Promise<" + resultType(tool) + ">;\n";
    }
    return out + "};\n";
}

/// The `.model` tools that return a value and announce no `outputSchema`: a script cannot know what they return. Only
/// tools with their own schemas can be there; a described tool always announces its result.
inline std::vector<std::string> toolsWithoutOutputSchema(const std::vector<Tool>& tools) {
    std::vector<std::string> names;
    for (const auto& tool : tools)
        if (tool.exposed.model && tool.ownSchema && tool.outputSchema.empty())
            names.push_back(tool.name);
    return names;
}

}  // namespace detail

/// The TypeScript declarations of the tools of `app` that a script may call, as of now. Call it after the tools are
/// declared; the same text is what `Service::declarations` serves once the catalogue is closed.
template <typename App>
[[nodiscard]] std::string typeScriptDeclarations(App& app, std::string_view application, const DeclarationOptions& options = {}) {
    return detail::declarationsOf(*app.mcpCatalog().snapshot(), application, options);
}

}  // namespace webfront::mcp
