// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/unit
// Role: The value contract of the application's MCP: schemas, each runtime refusal and the shape of the results (ADR-030 section 3).
// Thread: worker-safe | Alloc: unrestricted
// LLM: compile-time refusals are in McpValuesRejects.cpp

#include <webfront/mcp/Declarations.hpp>
#include <webfront/mcp/Values.hpp>
#include <webfront/testing/Bdd.hpp>

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

using namespace webfront::bdd;

namespace mcpvaluestests {
struct Range {
    double low{};
    double high{};
};
struct Probe {
    std::uint8_t               pin{};
    std::string                label;
    bool                       average{};
    std::optional<int>         samples;
    std::vector<Range>         ranges;
    std::optional<std::string> note;
};
struct Reading {
    double              value{};
    std::string         unit;
    std::optional<int>  samples;
    std::vector<double> history;
    Range               range;
};
struct Node {
    std::vector<Node> children;
};
struct Narrow {
    float ratio{};
};
struct Bag {
    std::map<std::string, int>             counts;
    std::unordered_map<std::string, Range> ranges;
    std::variant<int, std::string, Range>  choice;
    std::vector<std::string>               many;
};
struct Impossible {
    float ratio{};
};
struct Inverted {
    int count{};
};
struct Misnamed {
    int count{};
};
struct Limits {
    int    count{};
    float  gain{};
    double open{};
};
/// `Levels` objects, each holding the next one. No default member initializer on `next`: Clang takes a time that doubles
/// at each level to build them.
template <unsigned Levels>
struct Nested {
    Nested<Levels - 1> next;
};
template <>
struct Nested<1> {
    int value{};
};
}  // namespace mcpvaluestests

template <>
struct webfront::bridge::Struct<mcpvaluestests::Range> {
    static constexpr std::string_view name   = "Range";
    static constexpr auto             fields = std::tuple{field("low", &mcpvaluestests::Range::low), field("high", &mcpvaluestests::Range::high)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Bag> {
    using T                                = mcpvaluestests::Bag;
    static constexpr std::string_view name = "Bag";
    static constexpr auto fields = std::tuple{field("counts", &T::counts), field("ranges", &T::ranges), field("choice", &T::choice), field("many", &T::many)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Narrow> {
    static constexpr std::string_view name   = "Narrow";
    static constexpr auto             fields = std::tuple{field("ratio", &mcpvaluestests::Narrow::ratio, 0.0, 0.1)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Impossible> {
    static constexpr std::string_view name   = "Impossible";
    static constexpr auto             fields = std::tuple{field("ratio", &mcpvaluestests::Impossible::ratio, 1e50, 1e60)};
};
template <unsigned Levels>
struct webfront::bridge::Struct<mcpvaluestests::Nested<Levels>> {
    static constexpr std::string_view name   = "Nested";
    static constexpr auto             fields = std::tuple{field("next", &mcpvaluestests::Nested<Levels>::next)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Nested<1>> {
    static constexpr std::string_view name   = "Innermost";
    static constexpr auto             fields = std::tuple{field("value", &mcpvaluestests::Nested<1>::value)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Limits> {
    using T                                  = mcpvaluestests::Limits;
    static constexpr std::string_view name   = "Limits";
    static constexpr auto             fields = std::tuple{field("count", &T::count, -5, 40),
                                                          field("gain", &T::gain, 0.0, 1e100),
                                                          field("open", &T::open, 0.0, std::numeric_limits<double>::infinity())};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Inverted> {
    static constexpr std::string_view name   = "Inverted";
    static constexpr auto             fields = std::tuple{field("count", &mcpvaluestests::Inverted::count, 2, 1)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Misnamed> {
    static constexpr std::string_view name   = "Misnamed";
    static constexpr auto             fields = std::tuple{field("\xE9tat", &mcpvaluestests::Misnamed::count)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Probe> {
    using T                                  = mcpvaluestests::Probe;
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &T::pin, 0, 30),
                                                          field("label", &T::label),
                                                          field("average", &T::average),
                                                          field("samples", &T::samples),
                                                          field("ranges", &T::ranges),
                                                          field("note", &T::note)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Reading> {
    using T                                = mcpvaluestests::Reading;
    static constexpr std::string_view name = "Reading";
    static constexpr auto             fields =
        std::tuple{field("value", &T::value), field("unit", &T::unit), field("samples", &T::samples), field("history", &T::history), field("range", &T::range)};
};
template <>
struct webfront::bridge::Struct<mcpvaluestests::Node> {
    static constexpr std::string_view name   = "Node";
    static constexpr auto             fields = std::tuple{field("children", &mcpvaluestests::Node::children)};
};

namespace values = webfront::mcp::values;
using mcpvaluestests::Probe;
using mcpvaluestests::Reading;

// What does not belong to the contract, checked where the compiler decides it; McpValuesRejects.cpp shows the messages.
static_assert(values::Input<Probe> && values::Output<Reading> && values::Output<void> && values::Output<std::vector<std::optional<bool>>>);
static_assert(!values::Output<long long> && !values::Output<std::uint64_t> && !values::Output<std::vector<std::int64_t>>);
static_assert(!values::Output<char> && !values::Output<long double> && !values::Output<std::optional<std::optional<int>>>);
static_assert(!values::Input<int> && !values::Input<std::string> && !values::Input<mcpvaluestests::Node>);

namespace mcpvaluestests {
std::string refusal(std::string_view arguments) {
    try {
        (void)values::decode<Probe>(arguments);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}
constexpr std::string_view valid = R"({"pin":4,"label":"PB4","average":false,"ranges":[{"low":0,"high":3.3}]})";
}  // namespace mcpvaluestests

const Scenario mcpValueSchemas{
    "The MCP value contract describes the types as JSON schemas",
    [] {
        then("the input schema carries the names, the types, the bounds and the required fields", [] {
            const std::string anyDouble = R"({"type":"number","minimum":-1.7976931348623157e+308,"maximum":1.7976931348623157e+308})";
            const auto        schema    = values::inputSchema<Probe>();
            require(schema
                    == R"({"type":"object","properties":{"pin":{"type":"integer","minimum":0,"maximum":30},"label":{"type":"string"},)"
                       R"("average":{"type":"boolean"},"samples":{"anyOf":[{"type":"integer","minimum":-2147483648,"maximum":2147483647},{"type":"null"}]},)"
                       R"("ranges":{"type":"array","items":{"type":"object","properties":{"low":)"
                           + anyDouble + R"(,"high":)" + anyDouble
                           + R"(},)"
                             R"("required":["low","high"],"additionalProperties":false}},"note":{"anyOf":[{"type":"string"},{"type":"null"}]}},)"
                             R"("required":["pin","label","average","ranges"],"additionalProperties":false})");
            require(values::emptyInputSchema() == R"({"type":"object","additionalProperties":false})");
        });
        then("a structure is its own output schema and any other value is enveloped", [] {
            require(values::outputSchema<Reading>().find(R"("required":["value","unit","samples","history","range"])") != std::string::npos);
            require(values::outputSchema<bool>()
                    == R"({"type":"object","properties":{"value":{"type":"boolean"}},"required":["value"],"additionalProperties":false})");
            require(values::outputSchema<void>().empty());
        });
    }};

const Scenario mcpValueDecoding{
    "MCP arguments are validated whole before they are used",
    [] {
        using namespace mcpvaluestests;
        then("a valid object builds the structure, an absent or null optional staying empty", [] {
            const auto probe = values::decode<Probe>(valid);
            require(probe.pin == 4 && probe.label == "PB4" && !probe.average && !probe.samples && !probe.note);
            require(probe.ranges.size() == 1 && probe.ranges.front().high == 3.3);
            const auto full = values::decode<Probe>(R"({"pin":4.0,"label":"é","average":true,"samples":3e1,"ranges":[],"note":null})");
            require(full.pin == 4 && full.samples == 30 && full.ranges.empty() && !full.note && full.label == "é");
        });
        then("every break of the contract is refused with the place it happens", [] {
            const auto with = [](std::string_view from, std::string_view to) {
                std::string text{valid};
                text.replace(text.find(from), from.size(), to);
                return refusal(text);
            };
            require(with(R"("pin":4)", R"("pin":31)") == "pin: expected an integer from 0 to 30");
            require(with(R"("pin":4)", R"("pin":-1)") == "pin: expected an integer from 0 to 30");
            require(with(R"("pin":4)", R"("pin":4.5)") == "pin: expected an integer from 0 to 30");
            require(with(R"("pin":4)", R"("pin":"4")") == "pin: expected an integer from 0 to 30");
            require(with(R"("pin":4)", R"("pin":99999999999999999999)") == "pin: expected an integer from 0 to 30");
            require(with(R"("average":false)", R"("average":"false")") == "average: expected true or false");
            require(with(R"("average":false)", R"("average":0)") == "average: expected true or false");
            require(with(R"("label":"PB4")", R"("label":null)") == "label: expected a string");
            require(with(R"("label":"PB4",)", "") == "label: required");
            require(with(R"("high":3.3)", R"("high":1e999)") == "ranges[0].high: expected a finite number");
            require(with(R"("high":3.3)", R"("high":true)") == "ranges[0].high: expected a number");
            require(with(R"("high":3.3)", R"("high":3.3,"mid":1)") == "ranges[0].mid: unknown property");
            require(with(R"("pin":4)", R"("pin":4,"pin":5)") == "pin: given twice");
            require(with(R"("pin":4)", R"("pin":4,"extra":1)") == "extra: unknown property");
            // A name a client chose is cut and cleaned before it is shown.
            require(with(R"("pin":4)", R"("pin":4,"a\u001b[2Jb":1)") == "a?[2Jb: unknown property");
            require(with(R"("pin":4)", R"("pin":4,")" + std::string(100, 'x') + R"(":1)") == std::string(64, 'x') + "...: unknown property");
            require(with(R"("ranges":[{"low":0,"high":3.3}])", R"("ranges":{})") == "ranges: expected an array");
            require(!refusal("[]").empty());
            require(!refusal("{\"pin\":" + std::string(40, '[') + std::string(40, ']') + "}").empty());
            require(!refusal(std::string(70000, ' ') + "{}").empty());
            require(!refusal("{\"label\":\"\xff\"}").empty());
        });
        then("a tool without argument accepts an empty object only", [] {
            values::decodeEmpty("{}");
            requireThrows<values::ValueError>([] {
                values::decodeEmpty(R"({"pin":1})");
            });
        });
    }};

const Scenario mcpValueEncoding{"MCP results keep their types distinct", [] {
                                    then("a structure is the structured content and its text", [] {
                                        const auto result = values::encode<Reading>(Reading{
                                            .value   = 1.5,
                                            .unit    = "V",
                                            .samples = std::nullopt,
                                            .history = {1, 2.5},
                                            .range   = {0, 3.3}
                                        });
                                        require(result.structured
                                                == R"({"value":1.5,"unit":"V","samples":null,"history":[1,2.5],"range":{"low":0,"high":3.3}})");
                                        require(result.text == result.structured);
                                    });
                                    then("false, the string false, an absent value and nothing differ", [] {
                                        require(values::encode<bool>(false).structured == R"({"value":false})");
                                        require(values::encode<std::string>("false").structured == R"({"value":"false"})");
                                        require(values::encode<std::string>("false").text == "false");
                                        require(values::encode<std::optional<bool>>(std::nullopt).structured == R"({"value":null})");
                                        require(values::encode<std::vector<bool>>({true, false}).structured == R"({"value":[true,false]})");
                                        const auto nothing = values::acknowledgement();
                                        require(nothing.structured.empty() && !nothing.text.empty());
                                    });
                                    then("a value that JSON cannot carry is an error, never an approximation", [] {
                                        requireThrows<values::ValueError>([] {
                                            (void)values::encode<double>(std::numeric_limits<double>::quiet_NaN());
                                        });
                                        requireThrows<values::ValueError>([] {
                                            (void)values::encode<float>(std::numeric_limits<float>::infinity());
                                        });
                                        requireThrows<values::ValueError>([] {
                                            (void)values::encode<std::string>("\xc3");
                                        });
                                        requireThrows<values::ValueError>([] {
                                            (void)values::encode<std::string>(std::string(values::resultLimit + 1, 'a'));
                                        });
                                        requireThrows<values::ValueError>([] {
                                            (void)values::encode<std::vector<int>>(std::vector<int>(values::resultLimit, 1));
                                        });
                                        requireThrows<values::ValueError>([] {
                                            (void)values::encode<const char*>(nullptr);
                                        });
                                    });
                                }};

const Scenario mcpValuesExactness{
    "MCP values keep their exact meaning at the edges of their types",
    [] {
        using namespace mcpvaluestests;
        namespace values  = webfront::mcp::values;
        const auto limits = [](std::string_view count, std::string_view gain = "1", std::string_view open = "1") {
            return values::decode<Limits>("{\"count\":" + std::string(count) + ",\"gain\":" + std::string(gain) + ",\"open\":" + std::string(open) + "}");
        };
        then("an integer is read exactly, in any of its spellings", [&] {
            check(limits("4.0").count == 4);
            check(limits("3e1").count == 30);
            check(limits("-500e-2").count == -5);
            check(limits("-0.0e99").count == 0);
            for (const auto* refused : {"30.00000000000000001", "4.5", "1e-1", "1e400", "41", "-6", "12345678901234567890"})
                checkThrows<values::ValueError>([&] {
                    limits(refused);
                });
        });
        then("a number never leaves the range of its type, and a subnormal is a number", [&] {
            checkThrows<values::ValueError>([&] {
                limits("1", "1e50");
            });
            check(limits("1", "1", "1e-310").open > 0.0);
            // Too small for a double: zero, not a refusal. Too large stays one.
            check(limits("1", "1", "1e-400").open == 0.0);
            check(limits("1", "1", "4.5e-325").open == 0.0);
            check(limits("1",
                         "1",
                         "0."
                         "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
                         "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
                         "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001")
                      .open
                  == 0.0);
            checkThrows<values::ValueError>([&] {
                limits("1", "1", "1e400");
            });
            const auto written = values::encode<double>(1e-310).text;
            check(limits("1", "1", written).open == 1e-310);
            check(values::inputSchema<Limits>().find("inf") == std::string::npos);
        });
        then("an accepted float endpoint is returned unchanged, and the schema says so", [] {
            const auto narrow = values::decode<Narrow>(R"({"ratio":0.1})");
            const auto result = values::encode<Narrow>(narrow);
            check(values::decode<Narrow>(result.structured).ratio == narrow.ratio);
            check(values::outputSchema<Narrow>().find("0.10000000149011612") != std::string::npos);
            checkThrows<values::ValueError>([] {
                values::decode<Narrow>(R"({"ratio":0.11})");
            });
            checkThrows<std::logic_error>([] {
                values::inputSchema<Impossible>();
            });
            check(values::outputSchema<float>().find("\"maximum\":") != std::string::npos);
            checkThrows<std::logic_error>([] {
                values::inputSchema<Inverted>();
            });
            checkThrows<std::logic_error>([] {
                values::outputSchema<Misnamed>();
            });
        });
        then("a result keeps the bounds its schema announces", [] {
            checkThrows<values::ValueError>([] {
                values::encode<Limits>(Limits{.count = 41});
            });
            checkThrows<values::ValueError>([] {
                values::encode<Limits>(Limits{.gain = -1});
            });
            checkThrows<values::ValueError>([] {
                values::encode<std::vector<Limits>>({Limits{.count = -6}});
            });
            checkNothrow([] {
                values::encode<Limits>(Limits{.count = 40, .gain = 2, .open = 1e300});
            });
        });
#if !defined(_MSC_VER) || _MSC_VER >= 1950
        // MSVC 14.44 cannot instantiate 33 structures inside one another (C1054). The bound itself is checked at run time, the same way
        // by every compiler.
        then("a result is nested as deeply as an argument may be, and no more", [] {
            checkNothrow([] {
                values::encode<Nested<32>>({});
            });
            checkThrows<values::ValueError>([] {
                values::encode<Nested<33>>({});
            });
            // The envelope of a value that is not a structure is a level too.
            checkNothrow([] {
                values::encode<std::vector<Nested<30>>>({Nested<30>{}});
            });
            checkThrows<values::ValueError>([] {
                values::encode<std::vector<Nested<31>>>({Nested<31>{}});
            });
        });
#endif
        then("a malformed text is refused like any other broken argument", [] {
            for (const auto* text : {"{", "{\"count\":}", "[]", "{} {}", "\xff"}) {
                checkThrows<values::ValueError>([&] {
                    values::decode<Limits>(text);
                });
                checkThrows<values::ValueError>([&] {
                    values::decodeEmpty(text);
                });
            }
        });
    }};

const Scenario mcpValueDictionariesAndVariants{
    "MCP values carry dictionaries with text keys and variants, with the same refusals as the rest",
    [] {
        using namespace mcpvaluestests;
        static_assert(values::Input<Bag> && values::Output<Bag> && values::Output<std::map<std::string, int>>);
        static_assert(!values::Output<std::map<int, int>> && !values::Output<std::variant<int>> && !values::Output<std::variant<int, int>>);
        // The elements of a list have shapes that agree in the window's bridge, and a variant takes the shape of its alternative.
        static_assert(!values::Output<std::vector<std::variant<int, std::string>>> && !values::Input<std::map<std::string, std::variant<int, std::string>>>);
        static_assert(values::Output<std::variant<int, std::vector<int>>>);
        constexpr std::string_view validBag =
            R"({"counts":{"a":1,"b":2},"ranges":{"r":{"low":0,"high":1}},"choice":{"index":2,"value":{"low":1,"high":2}},"many":["x","y"]})";
        const auto refusal = [](std::string_view text) {
            try {
                static_cast<void>(values::decode<Bag>(text));
            } catch (const values::ValueError& error) {
                return std::string(error.what());
            }
            return std::string{};
        };
        then("their schemas say what they hold", [] {
            const auto schema = values::inputSchema<Bag>();
            check(schema.find(R"("counts":{"type":"object","additionalProperties":{"type":"integer")") != std::string::npos);
            check(schema.find(R"("oneOf":[{"type":"object","properties":{"index":{"const":0},"value":{"type":"integer")") != std::string::npos);
            check(schema.find(R"("index":{"const":2},"value":{"type":"object")") != std::string::npos);
        });
        then("a valid object builds them, the alternative by its index", [&] {
            const auto bag = values::decode<Bag>(validBag);
            requireEqual(bag.counts.size(), std::size_t{2});
            check(bag.counts.at("b") == 2 && bag.ranges.at("r").high == 1);
            requireEqual(bag.choice.index(), std::size_t{2});
            check(std::get<Range>(bag.choice).low == 1);
            requireEqual(bag.many.size(), std::size_t{2});
            check(bag.many[0] == "x" && bag.many[1] == "y");
        });
        then("each break is refused with its place", [&] {
            const auto with = [&](std::string_view from, std::string_view to) {
                std::string text{validBag};
                text.replace(text.find(from), from.size(), to);
                return refusal(text);
            };
            checkEqual(with(R"("a":1)", R"("a":"x")"), "counts.a: expected an integer from -2147483648 to 2147483647");
            checkEqual(with(R"("a":1,"b":2)", R"("a":1,"a":2)"), "counts.a: given twice");
            checkEqual(with(R"({"a":1,"b":2})", "[]"), "counts: expected an object");
            checkEqual(with(R"("index":2)", R"("index":3)"), "choice.index: expected an integer from 0 to 2");
            checkEqual(with(R"("index":2)", R"("index":"2")"), "choice.index: expected an integer from 0 to 2");
            checkEqual(with(R"("index":2,"value":{"low":1,"high":2})", R"("index":2)"), "choice: expected an index and a value");
            checkEqual(with(R"("index":2)", R"("index":2,"also":1)"), "choice.also: unknown property");
            checkEqual(with(R"(["x","y"])", R"(["x",1])"), "many[1]: expected a string");
            checkEqual(with(R"("choice":{"index":2,"value":{"low":1,"high":2}})", R"("choice":[2,1])"), "choice: expected an object with an index and a value");
        });
        then("results write them in a stable order, and keep the index", [] {
            Bag bag;
            bag.counts["b"]   = 2;
            bag.counts["a"]   = 1;
            bag.ranges["z"]   = Range{.low = 0, .high = 1};
            bag.choice        = std::string("é");
            bag.many          = {"x", "y"};
            const auto result = values::encode<Bag>(bag);
            checkEqual(result.structured, R"({"counts":{"a":1,"b":2},"ranges":{"z":{"low":0,"high":1}},"choice":{"index":1,"value":"é"},"many":["x","y"]})");
            const auto bare = values::encode<std::map<std::string, int>>({
                {"k", 1}
            });
            checkEqual(bare.structured, R"({"value":{"k":1}})");
        });
        then("the shape a view gives them follows the window's bridge", [] {
            checkEqual(values::detail::shapeOf<std::map<std::string, int>>(), R"({"m":"n"})");
            checkEqual(values::detail::shapeOf<std::variant<int, std::string>>(), R"({"v":["n","s"]})");
        });
    }};

const Scenario mcpValueDeclarations{"The TypeScript declarations of a dictionary and of a variant are what a script can use", [] {
                                        using namespace mcpvaluestests;
                                        const auto text = webfront::mcp::declarations::typeScript(values::inputSchema<Bag>());
                                        then("a dictionary is an index signature and a variant a union of its cases", [&] {
                                            check(text.find("counts: {") != std::string::npos && text.find("[key: string]: number") != std::string::npos);
                                            check(text.find("index: 0") != std::string::npos && text.find("index: 2") != std::string::npos);
                                            check(text.find("unknown") == std::string::npos);
                                        });
                                    }};
