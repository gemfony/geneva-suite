/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

/**
 * @file
 * @brief The tests of GJsonIO, the reading and writing of JSON files (configuration files and
 * records): the layout of the pretty printer, the lenient parser, round trips, and that a file is
 * replaced as a whole. A red means a configuration file is misread or left half written.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include <unistd.h> // geteuid

#include <boost/json.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"

using namespace Gem::Common;
namespace Json = boost::json;
using Catch::Matchers::ContainsSubstring;

namespace {
using Gem::Common::Testing::scratchPath;
} // namespace

// ---------------------------------------------------------------------------
// prettyPrintJson layout: one member / element per line, four-space indent.

TEST_CASE(
    "prettyPrintJson: objects and arrays print one entry per line",
    "[common][json-io][pretty]"
) {
    Json::object obj;
    obj["comment"] = Json::array{"line one", "line two", "line three"};
    obj["value"] = "42";

    const std::string out = prettyPrintJson(Json::value(std::move(obj)));

    // Each comment element must be on its own line (hand-editing readability requirement).
    CHECK(out.contains("\"line one\""));
    CHECK(out.contains("\"line two\""));
    // The three comment strings appear on three distinct lines, in order.
    const auto p1 = out.find("line one");
    const auto p2 = out.find("line two");
    const auto p3 = out.find("line three");
    REQUIRE(p1 != std::string::npos);
    REQUIRE(p2 != std::string::npos);
    REQUIRE(p3 != std::string::npos);
    CHECK(p1 < p2);
    CHECK(p2 < p3);
    // A newline separates consecutive comment elements.
    CHECK(out.find('\n', p1) < p2);
    // Four-space indentation is used for top-level members.
    CHECK(out.contains("\n    \"comment\""));
}

TEST_CASE("prettyPrintJson: empty containers are compact", "[common][json-io][pretty]") {
    CHECK(prettyPrintJson(Json::value(Json::object{})) == "{}");
    CHECK(prettyPrintJson(Json::value(Json::array{})) == "[]");
}

// ---------------------------------------------------------------------------
// Round-trip: pretty-print then parse yields an equal value.

TEST_CASE(
    "parse/prettyPrint round-trip preserves structure and values",
    "[common][json-io][roundtrip]"
) {
    Json::value original = Json::parse(R"({
        "name": "geneva",
        "nested": { "a": "1", "b": "2" },
        "vec": ["10", "20", "30"],
        "same": ["1", "1", "1"],
        "typed_numbers": [1, 2, 3],
        "flag": true,
        "empty_obj": {},
        "empty_arr": []
    })");

    const std::string pretty = prettyPrintJson(original);
    Json::value reparsed = parseJsonString(pretty, "round-trip");

    CHECK(reparsed == original);
}

// ---------------------------------------------------------------------------
// Parser leniency: comments and trailing commas are tolerated.

TEST_CASE("parseJsonString: tolerates comments and trailing commas", "[common][json-io][lenient]") {
    Json::value v = parseJsonString(
        R"({
        // a line comment
        "a": "1",
        "b": "2",   /* a block comment */
    })",
        "lenient"
    );
    REQUIRE(v.is_object());
    CHECK(v.get_object().at("a").as_string() == "1");
    CHECK(v.get_object().at("b").as_string() == "2");
}

TEST_CASE("parseJsonString: throws a GException on malformed input", "[common][json-io][error]") {
    CHECK_THROWS_AS(parseJsonString("{ not valid ", "bad"), GException);
    // The text names the source and what the parser found
    CHECK_THROWS_WITH(
        parseJsonString("{ not valid ", "bad.json"),
        ContainsSubstring("Could not parse JSON from bad.json: ")
    );
    CHECK_THROWS_WITH(
        parseJsonString("{ not valid ", ""),
        ContainsSubstring("Could not parse JSON: ")
    );
}

TEST_CASE(
    "parseJsonString: NaN and infinity are numbers only where the caller accepts them",
    "[common][json-io]"
) {
    // A configuration file with such a number is malformed; the result document of another program
    // may hold them, as Python writes them
    std::string const text = R"({ "a": [NaN, Infinity, -Infinity, 1.5] })";
    CHECK_THROWS_WITH(
        parseJsonString(text, "config.json"),
        ContainsSubstring("Could not parse JSON from config.json: ")
    );
    Json::value const v = parseJsonString(text, "results", NonFiniteNumbers::ACCEPT);
    Json::array const &a = v.at("a").as_array();
    CHECK(std::isnan(a.at(0).as_double()));
    CHECK(a.at(1).as_double() == std::numeric_limits<double>::infinity());
    CHECK(a.at(2).as_double() == -std::numeric_limits<double>::infinity());
    CHECK(a.at(3).as_double() == 1.5);
}

// ---------------------------------------------------------------------------
// File I/O: writeJsonFile then parseJsonFile round-trips and appends a newline.

TEST_CASE("writeJsonFile / parseJsonFile round-trip", "[common][json-io][file]") {
    const auto path = scratchPath("roundtrip.json");
    Json::value v = Json::object{{"k", "v"}, {"list", Json::array{"a", "b"}}};

    writeJsonFile(path, v);
    CHECK(parseJsonFile(path) == v);

    // The file ends in a single trailing newline.
    std::string const content = loadTextDataFromFile(path);
    REQUIRE_FALSE(content.empty());
    CHECK(content.back() == '\n');

    std::filesystem::remove(path);
}

TEST_CASE(
    "writeJsonFile: replaces an existing file as a whole and leaves nothing beside it",
    "[common][json-io][file]"
) {
    auto const dir = Gem::Common::Testing::processScratchPath("gem_json_io_tests") / "replace";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    auto const path = dir / "data.json";

    writeJsonFile(path, Json::object{{"long", std::string(1000, 'x')}});
    Json::value const v = Json::object{{"k", 1}};
    writeJsonFile(path, v);
    CHECK(parseJsonFile(path) == v);
    CHECK(std::distance(std::filesystem::directory_iterator(dir), {}) == 1);

    std::filesystem::remove_all(dir);
}

TEST_CASE("writeJsonFile: a failed write is a GException", "[common][json-io][error]") {
    // The stream is checked after it is written, so a full disk is an error, not a cut file.
    // /dev/full reports every write as a full disk.
    if(not std::filesystem::exists("/dev/full")) {
        SKIP("no /dev/full on this system");
    }
    if(::geteuid() == 0) {
        SKIP("run as root: /dev is writable, and the file beside /dev/full would be created there");
    }
    CHECK_THROWS_AS(writeJsonFile("/dev/full", Json::object{{"k", "v"}}), GException);
}

TEST_CASE("parseJsonFile: throws a GException for a missing file", "[common][json-io][error]") {
    CHECK_THROWS_AS(parseJsonFile(scratchPath("does_not_exist.json")), GException);
    CHECK_THROWS_WITH(
        parseJsonFile(scratchPath("does_not_exist.json")),
        ContainsSubstring("The file ") && ContainsSubstring("does_not_exist.json") &&
            ContainsSubstring(" does not exist")
    );
}

TEST_CASE("parseJsonFile: a file without read permission is refused", "[common][json-io][error]") {
    if(::geteuid() == 0) {
        SKIP("run as root: a file without read permission is read all the same");
    }
    const auto path = scratchPath("unreadable.json");
    std::ofstream(path) << "{}\n";
    std::filesystem::permissions(path, std::filesystem::perms::none);
    CHECK_THROWS_WITH(parseJsonFile(path), ContainsSubstring("Could not open file "));
    std::filesystem::permissions(
        path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write
    );
    CHECK_NOTHROW(parseJsonFile(path));
}

// ---------------------------------------------------------------------------
// applyConfigOverrides: the "configs derived from code + per-example overrides" merge.
// A config is a JSON object of parameter nodes ({comment, default, value}) and groups
// (objects of nested nodes). An override carries the bare replacement value keyed by name.

namespace {
// A representative generated configuration: a scalar parameter, an array-valued parameter,
// a parameter left at its default, and a nested group (mirroring checkpoint).
Json::value sampleConfig() {
    return Json::parse(R"({
        "consumer": {
            "comment": ["The consumer to use"],
            "default": "threads",
            "value": "threads"
        },
        "algo_config_files": {
            "comment": ["One per entry"],
            "default": ["a.json", "b.json"],
            "value": ["a.json", "b.json"]
        },
        "max_iterations": {
            "comment": ["The maximum allowed number of iterations"],
            "default": 1000,
            "value": 1000
        },
        "checkpoint": {
            "checkpoint_directory": {
                "comment": ["The directory of the checkpoints"],
                "default": "checkpoints",
                "value": "checkpoints"
            },
            "checkpoint_overwrite": {
                "comment": ["Whether a new checkpoint replaces the last one"],
                "default": false,
                "value": false
            }
        }
    })");
}
} // namespace

TEST_CASE(
    "applyConfigOverrides: an override replaces only the value and keeps default and comment",
    "[common][json-io][override]"
) {
    Json::value cfg = sampleConfig();
    applyConfigOverrides(cfg, Json::parse(R"({ "consumer": "batch" })"));

    auto const &node = cfg.get_object().at("consumer").get_object();
    CHECK(node.at("value").as_string() == "batch");     // the override wins
    CHECK(node.at("default").as_string() == "threads"); // the code-owned default is untouched
    CHECK(node.at("comment") == Json::array{"The consumer to use"});
}

TEST_CASE(
    "applyConfigOverrides: a value's native type is preserved through the override",
    "[common][json-io][override]"
) {
    Json::value cfg = sampleConfig();
    applyConfigOverrides(cfg, Json::parse(R"({ "max_iterations": 10 })"));

    auto const &value = cfg.get_object().at("max_iterations").get_object().at("value");
    REQUIRE(value.is_int64()); // stays a number, not a string
    CHECK(value.as_int64() == 10);
}

TEST_CASE(
    "applyConfigOverrides: an array value is replaced wholesale",
    "[common][json-io][override]"
) {
    Json::value cfg = sampleConfig();
    applyConfigOverrides(cfg, Json::parse(R"({ "algo_config_files": ["x.json"] })"));

    auto const &value = cfg.get_object().at("algo_config_files").get_object().at("value");
    REQUIRE(value.is_array());
    CHECK(value.as_array().size() == 1);
    CHECK(value.as_array().at(0).as_string() == "x.json");
}

TEST_CASE("applyConfigOverrides: recurses into a group node", "[common][json-io][override]") {
    Json::value cfg = sampleConfig();
    applyConfigOverrides(cfg, Json::parse(R"({
        "checkpoint": { "checkpoint_overwrite": true }
    })"));

    auto const &group = cfg.get_object().at("checkpoint").get_object();
    CHECK(group.at("checkpoint_overwrite").get_object().at("value").as_bool() == true);
    // The sibling parameter in the group is left untouched.
    CHECK(group.at("checkpoint_directory").get_object().at("value").as_string() == "checkpoints");
}

TEST_CASE(
    "applyConfigOverrides: parameters not named in the override are left untouched",
    "[common][json-io][override]"
) {
    Json::value cfg = sampleConfig();
    Json::value const before = cfg;
    applyConfigOverrides(cfg, Json::parse(R"({ "consumer": "batch" })"));

    CHECK(cfg.get_object().at("max_iterations") == before.get_object().at("max_iterations"));
    CHECK(cfg.get_object().at("algo_config_files") == before.get_object().at("algo_config_files"));
}

TEST_CASE(
    "applyConfigOverrides: an unknown parameter name throws (stale/mistyped override)",
    "[common][json-io][override][error]"
) {
    Json::value cfg = sampleConfig();
    CHECK_THROWS_AS(
        applyConfigOverrides(cfg, Json::parse(R"({ "no_such_param": 1 })")),
        GException
    );
    CHECK_THROWS_WITH(
        applyConfigOverrides(cfg, Json::parse(R"({ "no_such_param": 1 })")),
        ContainsSubstring(
            "The override names the parameter \"no_such_param\", which the configuration"
        )
    );
}

TEST_CASE(
    "applyConfigOverrides: a shape mismatch against a group throws",
    "[common][json-io][override][error]"
) {
    Json::value cfg = sampleConfig();
    // checkpoint is a group; a scalar override cannot target it.
    CHECK_THROWS_AS(applyConfigOverrides(cfg, Json::parse(R"({ "checkpoint": 3 })")), GException);
    CHECK_THROWS_WITH(
        applyConfigOverrides(cfg, Json::parse(R"({ "checkpoint": 3 })")),
        ContainsSubstring("The override for \"checkpoint\" does not match the structure")
    );
}

TEST_CASE(
    "applyConfigOverrides: a non-object override document throws",
    "[common][json-io][override][error]"
) {
    Json::value cfg = sampleConfig();
    CHECK_THROWS_AS(applyConfigOverrides(cfg, Json::value(42)), GException);
    CHECK_THROWS_WITH(
        applyConfigOverrides(cfg, Json::value(42)),
        ContainsSubstring("The override document must be a JSON object")
    );
    Json::value not_an_object(42);
    CHECK_THROWS_WITH(
        applyConfigOverrides(not_an_object, Json::object{}),
        ContainsSubstring("The configuration to overlay onto must be a JSON object")
    );
}

// A block copied by hand of which the first one was edited: the last one would win without a word
TEST_CASE("parseJsonFile: a key that stands twice in one object is refused", "[common][json-io]") {
    const auto path = scratchPath("twice.json");
    const auto parsed = [&path](const std::string &text) {
        std::ofstream(path) << text;
        return parseJsonFile(path);
    };
    CHECK_THROWS_WITH(
        parsed("{ \"size\": { \"value\": 500 },\n  \"other\": 1,\n  \"size\": { \"value\": 10 } }"),
        ContainsSubstring("\"size\" stands twice") && ContainsSubstring("line 3") &&
            ContainsSubstring(path.string())
    );
    CHECK_THROWS_WITH(
        parsed(R"({ "a": [ { "value": 1, "value": 2 } ] })"),
        ContainsSubstring("\"value\" stands twice")
    );
    // The lines of comments count, those named in texts do not
    CHECK_THROWS_WITH(
        parsed("/* one\n two */ {\n// three\n \"a\": \"\\n\",\n \"a\": 2 }"),
        ContainsSubstring("\"a\" stands twice") && ContainsSubstring("line 5")
    );

    // One name in several objects, in comments and in texts is none twice in one object
    CHECK_NOTHROW(parsed(R"({
        // "a": 1, "a": 2 {
        /* "b": } */
        "a": { "value": "x\": \"a\": {", "b\\": "/* \"a\": */" },
        "b": { "value": [ { "value": 1 }, { "value": 2 } ] }, // the last "a":
    })"));
    CHECK_NOTHROW(parsed("[1, 2] // a: comment without an end of line"));
}

// Guards against work on the whole text for each of its keys: in Debug this document would take minutes
// instead of a fraction of a second, and every algorithm built from a configuration file pays for it
TEST_CASE("parseJsonFile: the time grows with the size of the file only", "[common][json-io]") {
    constexpr std::size_t N_OBJECTS = 50'000;
    std::string text = "[\n";
    for(std::size_t i = 0; i < N_OBJECTS; ++i) {
        text += "{ \"comment\": \"a parameter\",\n  \"value\": 1 },\n";
    }
    text += "]\n";
    const auto path = scratchPath("large.json");
    std::ofstream(path) << text;

    const auto start = std::chrono::steady_clock::now();
    CHECK(parseJsonFile(path).as_array().size() == N_OBJECTS);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
}

TEST_CASE(
    "applyConfigOverrides: a group with a parameter named value is a group",
    "[common][json-io][override]"
) {
    auto config = parseJsonString(
        R"({ "g": { "value": { "comment": ["c"], "value": 1 }, "other": { "value": 2 } } })"
    );
    applyConfigOverrides(config, parseJsonString(R"({ "g": { "value": 7, "other": 5 } })"));
    const auto &group = config.at("g");
    CHECK(group.at("other").at("value").as_int64() == 5);
    REQUIRE(group.at("value").is_object());
    CHECK(group.at("value").at("value").as_int64() == 7);
    CHECK(group.at("value").as_object().contains("comment"));
}
