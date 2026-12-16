// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The TypeScript declarations of the application's MCP catalogue and the notice of tools without an output schema (ADR-032, #945).
// Thread: worker-safe | Alloc: unrestricted
// LLM: wf check accepts the declarations in the developer journey (test/web/CMakeLists.txt, JourneyMcpDeclarations)

#include <webfront/mcp/Application.hpp>
#include <webfront/mcp/Declarations.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace webfront::bdd;
namespace mcp = webfront::mcp;

namespace mcpdeclarationstests {
struct Pin {
    std::uint8_t pin{};
    std::string  label;
};
struct Reading {
    double              value{};
    std::string         unit;
    std::optional<int>  samples;
    std::vector<double> history;
};
}  // namespace mcpdeclarationstests

template <>
struct webfront::bridge::Struct<mcpdeclarationstests::Pin> {
    static constexpr std::string_view name = "Pin";
    static constexpr auto fields = std::tuple{field("pin", &mcpdeclarationstests::Pin::pin, 0, 30), field("label", &mcpdeclarationstests::Pin::label)};
};
template <>
struct webfront::bridge::Struct<mcpdeclarationstests::Reading> {
    static constexpr std::string_view name   = "Reading";
    static constexpr auto             fields = std::tuple{field("value", &mcpdeclarationstests::Reading::value),
                                              field("unit", &mcpdeclarationstests::Reading::unit),
                                              field("samples", &mcpdeclarationstests::Reading::samples),
                                              field("history", &mcpdeclarationstests::Reading::history)};
};

namespace {

using mcpdeclarationstests::Pin;
using mcpdeclarationstests::Reading;

std::string ts(std::string_view schema) {
    return mcp::declarations::typeScript(schema);
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

webfront::WebFront& catalogue(webfront::WebFront& app) {
    app.mcpTool(
        "measure",
        [](const Pin&) {
            return Reading{};
        },
        mcp::expose{.model = true, .readOnly = true, .description = "Measure a signal on a pin"});
    app.mcpTool("reset", [] {}, mcp::expose{.model = true, .description = "Reset the bench"});
    app.mcpTool(
        "count",
        [] {
            return 3;
        },
        mcp::expose{.model = true, .readOnly = true, .description = "Count the probes"});
    app.mcpTool(
        "notes",
        [](const std::string&) {
            return mcp::JsonResult{.structured = R"({"notes":[]})"};
        },
        mcp::expose{.model = true, .readOnly = true, .description = "Read the notes"},
        mcp::JsonSchema{.input  = R"({"type":"object"})",
                        .output = R"({"type":"object","properties":{"notes":{"type":"array","items":{"type":"string"}}},"required":["notes"]})"});
    app.mcpTool(
        "legacy",
        [](const std::string&) {
            return mcp::JsonResult{.text = "done"};
        },
        mcp::expose{.model = true, .description = "A tool that announces no result"},
        mcp::JsonSchema{.input = R"({"type":"object","properties":{"what":{"type":"string"}}})"});
    app.mcpTool("panel", [](const Pin&) {}, mcp::expose{.app = true, .description = "Only for a view"});
    return app;
}

}  // namespace

const Scenario mcpTypeScriptTypes{
    "A JSON Schema becomes a TypeScript type",
    [] {
        then("the scalar types, the optional and the arrays translate", [] {
            requireEqual(ts(R"({"type":"string"})"), std::string("string"));
            requireEqual(ts(R"({"type":"integer","minimum":0,"maximum":30})"), std::string("number"));
            requireEqual(ts(R"({"type":"boolean"})"), std::string("boolean"));
            requireEqual(ts(R"({"anyOf":[{"type":"string"},{"type":"null"}]})"), std::string("(string | null)"));
            requireEqual(ts(R"({"type":"array","items":{"type":"number"}})"), std::string("number[]"));
            requireEqual(ts(R"({"type":"array","items":{"anyOf":[{"type":"string"},{"type":"null"}]}})"), std::string("Array<(string | null)>"));
            requireEqual(ts(R"({"type":["string","null"]})"), std::string("(string | null)"));
            requireEqual(ts(R"({"type":"array","prefixItems":[{"type":"string"},{"type":"number"}],"minItems":2,"items":false})"), std::string("[string, number]"));
        });
        then("an enumeration and a constant are literals", [] {
            requireEqual(ts(R"({"enum":["a","b",3,null]})"), std::string(R"(("a" | "b" | 3 | null))"));
            requireEqual(ts(R"({"const":"V"})"), std::string(R"("V")"));
        });
        then("an object keeps the order of its properties, marks the optional ones and quotes the names an identifier cannot be", [] {
            const auto type = ts(R"({"type":"object","properties":{"zeta":{"type":"string"},"alpha":{"type":"number"},"x-y":{"type":"boolean"}},)"
                                 R"("required":["zeta"],"additionalProperties":false})");
            requireEqual(type, std::string("{\n  zeta: string;\n  alpha?: number;\n  \"x-y\"?: boolean;\n}"));
        });
        then("a nested object is indented and a description becomes a comment that cannot end it", [] {
            const auto type = ts(R"({"type":"object","properties":{"inner":{"type":"object","properties":{"a":{"type":"string","description":"is */ here"}},)"
                                 R"("required":["a"]}},"required":["inner"],"additionalProperties":false})");
            check(contains(type, "inner: {\n    /** is * / here */\n    a: string;\n    [key: string]: unknown;\n  };"));
            requireEqual(mcp::declarations::detail::comment("is */ here"), std::string("is * / here"));
        });
        then("a free object and a dictionary give an index signature", [] {
            requireEqual(ts(R"({"type":"object"})"), std::string("Record<string, unknown>"));
            check(contains(ts(R"({"type":"object","additionalProperties":{"type":"number"}})"), "[key: string]: number;"));
        });
        then("a schema that cannot be translated is `unknown`, never an error", [] {
            requireEqual(ts(R"({"$ref":"#/$defs/a"})"), std::string("unknown"));
            requireEqual(ts("true"), std::string("unknown"));
            requireEqual(ts("not json"), std::string("unknown"));
            requireEqual(ts(R"({"type":"widget"})"), std::string("unknown"));
            requireEqual(ts(R"({"anyOf":[{"$ref":"x"},{"type":"string"}]})"), std::string("(unknown | string)"));
        });
        then("a schema nested beyond the limit is `unknown`", [] {
            std::string schema = R"({"type":"string"})";
            for (std::size_t level = 0; level < mcp::declarations::depthLimit + 4; ++level)
                schema = R"({"type":"array","items":)" + schema + "}";
            check(contains(ts(schema), "unknown"));
        });
    }};

const Scenario mcpCatalogueDeclarations{"The declarations of the catalogue describe what a script may call", [] {
                                            webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                            catalogue(app);
                                            const auto text = mcp::typeScriptDeclarations(app, "bench");
                                            then("each tool of the model is a method with its arguments and its structured result", [&] {
                                                check(contains(text, "declare const tools: {"));
                                                check(contains(text, "/** Measure a signal on a pin. Read-only. */"));
                                                check(contains(text,
                                                               "measure(input: {\n    pin: number;\n    label: string;\n  }): Promise<{\n    value: number;"));
                                                check(contains(text, "samples: (number | null);"));
                                                check(contains(text, "history: number[];"));
                                            });
                                            then("a tool without arguments takes none, and one without result resolves to void", [&] {
                                                check(contains(text, "reset(): Promise<void>;"));
                                                check(contains(text, "count(): Promise<{\n    value: number;\n  }>;"));
                                            });
                                            then("a tool with its own schema gets its types, or `unknown` when it announces no result", [&] {
                                                check(contains(text, "notes(input?: Record<string, unknown>): Promise<{\n    notes: string[];\n    [key: string]: unknown;\n  }>;"));
                                                check(contains(text, "legacy(input?: {\n    what?: string;\n    [key: string]: unknown;\n  }): Promise<unknown>;"));
                                            });
                                            then("a tool for a view alone is not there", [&] {
                                                check(!contains(text, "panel("));
                                            });
                                            then("a script that must not write sees the tools that only read", [&] {
                                                const auto reading = mcp::typeScriptDeclarations(app, "bench", {.readOnlyOnly = true});
                                                check(contains(reading, "measure("));
                                                check(!contains(reading, "reset("));
                                                check(!contains(reading, "legacy("));
                                            });
                                            then("the same text is the one a running service serves", [&] {
                                                const auto service = mcp::serve(app, {.name = "bench"});
                                                requireEqual(service->declarations(), text);
                                            });
                                        }};

const Scenario mcpOutputSchemaNotice{"A tool of the model without an announced result is noticed", [] {
                                         webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                         catalogue(app);
                                         then("only the tools that bring their own schema and give no output schema are named", [&] {
                                             const auto names = mcp::detail::toolsWithoutOutputSchema(*app.mcpCatalog().snapshot());
                                             requireEqual(names.size(), std::size_t{1});
                                             requireEqual(names.front(), std::string("legacy"));
                                         });
                                     }};

const Scenario mcpDeclarationEdges{"Declarations are valid and honest for the schemas that are easy to get wrong", [] {
                                       then("a tuple has the length the schema allows", [] {
                                           checkEqual(ts(R"({"type":"array","prefixItems":[{"type":"string"},{"type":"number"}],"minItems":2,"items":false})"), "[string, number]");
                                           checkEqual(ts(R"({"type":"array","prefixItems":[{"type":"string"},{"type":"number"}]})"), "[string?, number?, ...unknown[]]");
                                           checkEqual(ts(R"({"type":"array","prefixItems":[{"type":"string"}],"minItems":1,"items":{"type":"number"}})"), "[string, ...number[]]");
                                       });
                                       then("named members do not conflict with the schema of the others", [] {
                                           const auto text = ts(R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":{"type":"number"}})");
                                           check(contains(text, "name: string;"));
                                           check(contains(text, "[key: string]: unknown;"));
                                       });
                                       then("a boolean schema for a member keeps the other members of the object", [] {
                                           const auto text = ts(R"({"type":"object","properties":{"metadata":true,"never":false,"name":{"type":"string"}},"required":["name"],"additionalProperties":false})");
                                           check(contains(text, "metadata?: unknown;"));
                                           check(contains(text, "name: string;"));
                                           check(!contains(text, "never"));
                                       });
                                       then("an object that leaves other members open says so, and one that closes them does not", [] {
                                           check(contains(ts(R"({"type":"object","properties":{"name":{"type":"string"}}})"), "[key: string]: unknown;"));
                                           check(!contains(ts(R"({"type":"object","properties":{"name":{"type":"string"}},"additionalProperties":false})"), "[key: string]"));
                                       });
                                       then("a schema that constrains the whole object keeps its parameter", [] {
                                           mcp::detail::Tool pattern;
                                           pattern.inputSchema = R"({"type":"object","patternProperties":{"^x":{"type":"number"}},"additionalProperties":false})";
                                           check(!mcp::detail::takesNothing(pattern));
                                           mcp::detail::Tool counted;
                                           counted.inputSchema = R"({"type":"object","properties":{"a":{"type":"number"}},"minProperties":1})";
                                           check(!mcp::detail::inputOptional(counted));
                                       });
                                       then("a description is cut between two characters, never in the middle of one", [] {
                                           std::string description(398, 'a');
                                           description += "\xC3\xA9\xC3\xA9";  // the first é ends at the 400th byte, the second would end at the 402nd
                                           const auto text = ts("{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"string\",\"description\":\"" + description + "\"}}}");
                                           check(contains(text, std::string(398, 'a') + "\xC3\xA9"));
                                           check(!contains(text, std::string(398, 'a') + "\xC3\xA9\xC3\xA9"));
                                           const auto before = text.find(std::string(398, 'a'));
                                           const auto after  = text.find("*/");
                                           require(before != std::string::npos && after != std::string::npos);
                                           const auto written = text.substr(before, after - before);
                                           for (std::size_t i = 0; i < written.size(); ++i) {
                                               const auto c = static_cast<unsigned char>(written[i]);
                                               if (c >= 0xC0) {
                                                   require(i + 1 < written.size());
                                                   check((static_cast<unsigned char>(written[i + 1]) & 0xC0) == 0x80);
                                               }
                                           }
                                       });
                                       then("a parameter stays mandatory when the schema may refuse an empty object", [] {
                                           mcp::detail::Tool composed;
                                           composed.inputSchema = R"({"type":"object","oneOf":[{"required":["a"]},{"required":["b"]}],"properties":{"a":{"type":"number"},"b":{"type":"number"}}})";
                                           check(!mcp::detail::inputOptional(composed));
                                           mcp::detail::Tool plain;
                                           plain.inputSchema = R"({"type":"object","properties":{"a":{"type":"number"}}})";
                                           check(mcp::detail::inputOptional(plain));
                                       });
                                   }};
