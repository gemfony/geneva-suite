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
 * @brief The tests of the described-struct settings (GSettings): one description per struct drives
 * its configuration file, its command line and its serialization. The cases pin each kind of value,
 * the written file, the command line, the refusals of values outside their rules, optional values,
 * and run-time lists of settings. A red means a setting is read wrong or silently ignored.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommandLineParser.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"

using namespace Gem::Common;
using namespace std::chrono_literals;
using Catch::Matchers::ContainsSubstring;

namespace {

using Gem::Common::Testing::GCommandLine;
using Gem::Common::Testing::scratchPath;

/** A described struct with one member of every kind a description holds */
struct Sample {
    std::size_t count = 3;
    double factor = 0.5;
    bool verbose = false;
    std::string name = "sample";
    SerializationMode mode = SerializationMode::BINARY;
    std::chrono::milliseconds lease{250};
    std::chrono::seconds ping{15};
    unsigned short port = 0;

    static auto keys() {
        return std::make_tuple(
            setting("count", &Sample::count, "A count"),
            setting("factor", &Sample::factor, "A factor"),
            setting("verbose", &Sample::verbose, "A flag"),
            setting("name", &Sample::name, "A name"),
            setting("mode", &Sample::mode, "A mode").hidden(),
            setting("lease_ms", &Sample::lease, "A lease (ms)"),
            setting("ping", &Sample::ping, "A ping interval (s)").hidden(),
            setting("port", &Sample::port, "A port").commandLineDefault(10000)
        );
    }
};
static_assert(DescribedSettings<Sample>);
static_assert(std::is_aggregate_v<Sample>);

/** A described struct with a check() of its whole */
struct Checked {
    std::size_t low = 1;
    std::size_t high = 2;

    static auto keys() {
        return std::make_tuple(
            setting("low", &Checked::low, "The lower value"),
            setting("high", &Checked::high, "The upper value")
        );
    }
    void check() const {
        checkThat(low < high, "low (", low, ") must be below high (", high, ")");
    }
};

/** A struct with values that may be not set */
struct WithOptional {
    std::optional<std::uint32_t> max_iterations;
    std::optional<std::chrono::seconds> max_seconds;
    std::optional<std::string> file;

    static auto keys() {
        return std::make_tuple(
            setting("max_iterations", &WithOptional::max_iterations, "The iterations"),
            setting("max_seconds", &WithOptional::max_seconds, "The seconds"),
            setting("file", &WithOptional::file, "A file")
        );
    }
};

/** The keys of the configuration file @p path, in a sorted list */
std::vector<std::string> keysOf(const std::filesystem::path &path) {
    std::vector<std::string> keys;
    for(const auto &entry : parseJsonFile(path).as_object()) {
        keys.emplace_back(entry.key());
    }
    std::ranges::sort(keys);
    return keys;
}

/** Writes @p text to @p path */
void writeText(const std::filesystem::path &path, const std::string &text) {
    std::ofstream(path) << text;
}

} // namespace

/******************************************************************************/
// The file: what the description registers is written and read back

TEST_CASE("A described struct round-trips through its configuration file", "[common][settings]") {
    SECTION("a missing file is written with the struct's defaults, every key once") {
        const auto path = scratchPath("defaults.json");
        const auto read = readSettings<Sample>(path);
        CHECK(read.count == 3);
        CHECK(read.lease == 250ms);
        CHECK(
            keysOf(path) == std::vector<std::string>{
                                "count",
                                "factor",
                                "header",
                                "lease_ms",
                                "mode",
                                "name",
                                "ping",
                                "port",
                                "verbose"
                            }
        );
        // A duration is the count in its unit, a JSON number
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("lease_ms").at("value").as_int64() == 250);
        CHECK(doc.at("ping").at("default").as_int64() == 15);
        CHECK(doc.at("port").at("value").to_number<int>() == 0); // the file's default, not the CL's
    }

    SECTION("values written are read back into a fresh struct") {
        const auto path = scratchPath("roundtrip.json");
        writeSettings(
            path,
            Sample{
                .count = 7,
                .factor = 0.25,
                .verbose = true,
                .name = "two words",
                .mode = SerializationMode::JSON,
                .lease = 54'321ms,
                .ping = 2s,
                .port = 4711
            }
        );
        const auto read = readSettings<Sample>(path);
        CHECK(read.count == 7);
        CHECK(read.factor == 0.25);
        CHECK(read.verbose);
        CHECK(read.name == "two words");
        CHECK(read.mode == SerializationMode::JSON);
        CHECK(read.lease == 54'321ms);
        CHECK(read.ping == 2s);
        CHECK(read.port == 4711);
    }

    SECTION("an absent key keeps the default it is read with") {
        const auto path = scratchPath("absent.json");
        writeText(path, R"({ "count": { "value": 9 } })");
        const auto read = readSettings(path, Sample{.factor = 2.});
        CHECK(read.count == 9);
        CHECK(read.factor == 2.);
        CHECK(read.lease == 250ms);
    }
}

TEST_CASE(
    "A duration in a file is a count of its unit and refused if it is no limit",
    "[common][settings]"
) {
    const auto path = scratchPath("durations.json");
    SECTION("a negative count names the key and the unit") {
        writeText(path, R"({ "lease_ms": { "value": -1 } })");
        CHECK_THROWS_WITH(
            readSettings<Sample>(path),
            ContainsSubstring("lease_ms") && ContainsSubstring("-1") && ContainsSubstring("ms")
        );
    }
    SECTION("a count beyond half the clock's range is refused") {
        writeText(path, R"({ "ping": { "value": 9223372036854775807 } })");
        CHECK_THROWS_WITH(readSettings<Sample>(path), ContainsSubstring("ping"));
    }
    SECTION("the largest count allowed is read") {
        const auto max_s = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::duration::max()
                           )
                               .count() /
                           2;
        writeText(path, R"({ "ping": { "value": )" + std::to_string(max_s) + " } }");
        CHECK(readSettings<Sample>(path).ping.count() == max_s);
    }
    SECTION("a count in quotes or with a unit is refused") {
        writeText(path, R"({ "lease_ms": { "value": "250" } })");
        CHECK_THROWS_WITH(readSettings<Sample>(path), ContainsSubstring("without quotes"));
        writeText(path, R"({ "lease_ms": { "value": 2.5 } })");
        CHECK_THROWS_WITH(readSettings<Sample>(path), ContainsSubstring("lease_ms"));
    }
}

TEST_CASE("check() of a described struct runs on the values read", "[common][settings]") {
    const auto path = scratchPath("checked.json");
    writeText(path, R"({ "low": { "value": 5 }, "high": { "value": 2 } })");
    CHECK_THROWS_WITH(readSettings<Checked>(path), ContainsSubstring("must be below high"));
    writeText(path, R"({ "low": { "value": 1 }, "high": { "value": 3 } })");
    CHECK(readSettings<Checked>(path).high == 3);
}

/******************************************************************************/
// The command line: what the description registers is read and merged

namespace {

/** Parses @p args with the options of a Sample, merged into @p chosen if one is given */
Sample parsedSample(std::vector<std::string> args, std::optional<Sample> chosen = std::nullopt) {
    GParserBuilder gpb;
    Sample bound;
    registerCLSettings(gpb, bound);
    GCommandLine argv(std::move(args));
    (void)gpb.parseCommandLine(argv.argc(), argv.argv());
    if(not chosen) {
        return bound;
    }
    mergeGivenSettings(gpb, bound, *chosen);
    return *chosen;
}

} // namespace

TEST_CASE("A described struct is read from the command line", "[common][settings]") {
    SECTION("without options: the struct's defaults, the port's own default excepted") {
        const auto read = parsedSample({});
        CHECK(read.count == 3);
        CHECK(read.lease == 250ms);
        CHECK(read.port == 10000);
        CHECK_FALSE(read.verbose);
    }
    SECTION("every kind of value, a flag without a value") {
        const auto read = parsedSample(
            {"--count",
             "8",
             "--factor",
             "1.5",
             "--verbose",
             "--name",
             "x",
             "--mode",
             "JSON",
             "--lease_ms",
             "40",
             "--ping",
             "3",
             "--port",
             "4711"}
        );
        CHECK(read.count == 8);
        CHECK(read.factor == 1.5);
        CHECK(read.verbose);
        CHECK(read.name == "x");
        CHECK(read.mode == SerializationMode::JSON);
        CHECK(read.lease == 40ms);
        CHECK(read.ping == 3s);
        CHECK(read.port == 4711);
    }
    SECTION("an unsigned number is refused when negative and does not wrap to the largest value") {
        CHECK_THROWS_AS(parsedSample({"--count", "-1"}), GCommandLineError);
        CHECK_THROWS_WITH(parsedSample({"--port", "-1"}), ContainsSubstring("port"));
        CHECK_THROWS_AS(parsedSample({"--port", "70000"}), GCommandLineError);
        CHECK(parsedSample({"--count", "+4"}).count == 4);
    }
    SECTION("a duration that is no limit is refused, naming the option") {
        CHECK_THROWS_AS(parsedSample({"--lease_ms", "-1"}), GCommandLineError);
        CHECK_THROWS_WITH(parsedSample({"--ping", "1s"}), ContainsSubstring("ping"));
        CHECK_THROWS_WITH(
            parsedSample({"--ping", "9223372036854775807"}),
            ContainsSubstring("ping")
        );
    }
    SECTION("a struct chosen in code takes only what was given") {
        const auto read = parsedSample(
            {"--factor", "4", "--lease_ms", "0"},
            Sample{.count = 99, .lease = 7ms, .port = 0}
        );
        CHECK(read.count == 99);  // not given: the choice
        CHECK(read.factor == 4.); // given
        CHECK(read.lease == 0ms); // given, even as the default's value
        CHECK(read.port == 0);    // not given: not the command line's default
    }
}

TEST_CASE("A duration that is no time limit is refused with its rule", "[common][settings]") {
    const std::string rule = "0 or a positive number of ms up to ";
    SECTION("in a file: a count that is negative or too large, text, a quoted number") {
        const auto path = scratchPath("lease-wrong.json");
        writeText(path, R"({ "lease_ms": { "value": -5 } })");
        CHECK_THROWS_WITH(
            readSettings<Sample>(path),
            ContainsSubstring("The value -5 of \"lease_ms\" is not a time limit: it must be") &&
                ContainsSubstring(rule)
        );
        writeText(path, R"({ "lease_ms": { "value": 9223372036854775807 } })");
        CHECK_THROWS_WITH(
            readSettings<Sample>(path),
            ContainsSubstring("of \"lease_ms\" is not a time limit")
        );
        writeText(path, R"({ "lease_ms": { "value": "fast" } })");
        CHECK_THROWS_WITH(
            readSettings<Sample>(path),
            ContainsSubstring(
                "The configuration entry \"lease_ms\" has the value \"fast\", which is not " + rule
            ) && ContainsSubstring(": a number is written without quotes")
        );
        writeText(path, R"({ "lease_ms": { "value": 1.5 } })");
        CHECK_THROWS_WITH(
            readSettings<Sample>(path),
            ContainsSubstring("has the value 1.5E0, which is not " + rule)
        );
    }
    SECTION("on the command line") {
        CHECK_THROWS_WITH(
            parsedSample({"--lease_ms", "-1"}),
            ContainsSubstring("'--lease_ms' is not a time limit: it must be " + rule)
        );
        CHECK_THROWS_WITH(
            parsedSample({"--lease_ms", "soon"}),
            ContainsSubstring("the argument ('soon') for option '--lease_ms' is not a time limit")
        );
    }
}

TEST_CASE("An option that takes a number refuses a text", "[common][settings]") {
    CHECK_THROWS_WITH(
        parsedSample({"--factor", "much"}),
        ContainsSubstring("the argument ('much') for option '--factor' is invalid")
    );
    CHECK_THROWS_WITH(
        parsedSample({"--count"}),
        ContainsSubstring("the required argument for option '--count' is missing")
    );
    CHECK_THROWS_WITH(
        parsedSample({"--count", "1", "--count", "2"}),
        ContainsSubstring("option '--count' cannot be specified more than once")
    );
    CHECK_THROWS_WITH(parsedSample({"--nonsense"}), ContainsSubstring("unrecognised option"));
}

TEST_CASE(
    "A setting reports whether it is hidden and its own command-line default",
    "[common][settings]"
) {
    const auto plain = setting("port", &Sample::port, "A port");
    CHECK_FALSE(plain.isHidden());
    CHECK_FALSE(plain.commandLineDefault().has_value());
    const auto hidden = setting("port", &Sample::port, "A port").hidden().commandLineDefault(10000);
    CHECK(hidden.isHidden());
    REQUIRE(hidden.commandLineDefault().has_value());
    CHECK(hidden.commandLineDefault().value() == 10000);
}

TEST_CASE("A std::optional member is written only when its option is given", "[common][settings]") {
    const auto parse = [](std::vector<std::string> args) {
        GParserBuilder gpb;
        WithOptional bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv(std::move(args));
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        return bound;
    };
    const auto none = parse({});
    CHECK_FALSE(none.max_iterations.has_value());
    CHECK_FALSE(none.max_seconds.has_value());
    // 0 is a value like any other, not "not given"; a negative duration is refused
    const auto given = parse({"--max_iterations", "0", "--max_seconds", "30"});
    CHECK(given.max_iterations == 0U);
    CHECK(given.max_seconds == 30s);
    CHECK_THROWS_AS(parse({"--max_seconds", "-1"}), GCommandLineError);
    // "Not set" is said by leaving the option out, never by an empty value; the help shows no
    // default for it
    CHECK(parse({"--file", "a.txt"}).file == "a.txt");
    CHECK_THROWS_WITH(parse({"--file", ""}), ContainsSubstring("--file was given an empty value"));
    std::string help;
    try {
        (void)parse({"--no-such-option"});
    }
    catch(GCommandLineError const &e) {
        help = e.usage();
    }
    CHECK_THAT(help, ContainsSubstring("--file arg"));
    CHECK_THAT(help, not ContainsSubstring("--file arg (="));
}

TEST_CASE(
    "A std::optional member takes its implicit value when its option is given alone",
    "[common][settings]"
) {
    // Guards against implicitValue() being dropped for a std::optional member, where --log alone is refused
    struct WithImplicit {
        std::optional<std::string> log;
        static auto keys() {
            return std::make_tuple(
                setting("log", &WithImplicit::log, "A log").implicitValue("all")
            );
        }
    };
    const auto parse = [](std::vector<std::string> args) {
        GParserBuilder gpb;
        WithImplicit bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv(std::move(args));
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        return bound;
    };
    CHECK_FALSE(parse({}).log.has_value());
    CHECK(parse({"--log"}).log == "all");
    CHECK(parse({"--log=mine"}).log == "mine");
}

TEST_CASE("A std::optional member is null in a file when it is not set", "[common][settings]") {
    // A value that is not set is JSON null; written and read back it stays as it was
    const auto path = scratchPath("optional.json");
    const auto defaults = readSettings<WithOptional>(path);
    CHECK_FALSE(defaults.file.has_value());
    CHECK_FALSE(defaults.max_iterations.has_value());
    const auto doc = parseJsonFile(path);
    CHECK(doc.at("file").at("value").is_null());
    CHECK(doc.at("file").at("default").is_null());
    CHECK(doc.at("max_seconds").at("value").is_null());

    std::filesystem::remove(path);
    writeSettings(path, WithOptional{.max_iterations = 7, .file = "a.txt"});
    const auto read = readSettings<WithOptional>(path);
    CHECK(read.max_iterations == 7U);
    CHECK_FALSE(read.max_seconds.has_value());
    CHECK(read.file == "a.txt");

    // An empty string is no second way to say "not set": it is refused, naming the key
    writeText(path, R"({ "file": { "value": "" } })");
    CHECK_THROWS_WITH(
        readSettings<WithOptional>(path),
        ContainsSubstring("\"file\" is the empty string") && ContainsSubstring("null")
    );
    writeText(path, R"({ "file": { "value": null }, "max_iterations": { "value": 3 } })");
    const auto partly = readSettings<WithOptional>(path);
    CHECK_FALSE(partly.file.has_value());
    CHECK(partly.max_iterations == 3U);
}

/******************************************************************************/
// Lists, pairs, the command line's own forms, prefixes, derived structs, the run-time form

namespace {

/** A struct with the containers and the pair a description holds */
struct Lists {
    std::vector<double> start{1., 2.};
    std::vector<SerializationMode> modes{SerializationMode::BINARY};
    std::array<std::int32_t, 3> block{1, 2, 3};
    bool may_throw = false;
    double likelihood = 0.25;
    std::uint32_t level = 0;
    std::string log_images = "none";

    static auto keys() {
        return std::make_tuple(
            setting("start", &Lists::start, "The start values"),
            setting("modes", &Lists::modes, "The modes"),
            setting("block", &Lists::block, "The block"),
            settingGroup(
                "throw_behaviour",
                setting("may_throw", &Lists::may_throw, "Whether it may throw"),
                setting("throw_probability", &Lists::likelihood, "How likely")
            ),
            setting("level", &Lists::level, "The level").implicitValue(3),
            setting("log_images", &Lists::log_images, "Rarely needed").secondary()
        );
    }
};

/** Parses @p args with the options of a Lists */
Lists parsedLists(std::vector<std::string> args, const std::string &prefix = "") {
    GParserBuilder gpb;
    Lists bound;
    registerCLSettings(gpb, bound, prefix);
    GCommandLine argv(std::move(args));
    (void)gpb.parseCommandLine(argv.argc(), argv.argv());
    return bound;
}

/** A base struct and one derived from it, which joins the base's description */
struct BaseSettings {
    std::uint32_t max_iterations = 1000;
    GHmsDuration max_duration{};

    static auto keys() {
        return std::make_tuple(
            setting("max_iterations", &BaseSettings::max_iterations, "The iterations"),
            setting("max_duration", &BaseSettings::max_duration, "The time limit")
        );
    }
    bool operator==(const BaseSettings &) const = default;
};
struct DerivedSettings : BaseSettings {
    std::size_t population = 100;

    static auto keys() {
        return std::tuple_cat(
            BaseSettings::keys(),
            std::make_tuple(setting("population", &DerivedSettings::population, "The size"))
        );
    }
};
static_assert(DescribedSettings<DerivedSettings>);
static_assert(std::is_aggregate_v<DerivedSettings>);

/** The struct of a run-time description: values with generated keys */
struct Knobs {
    std::vector<double> values{0.5, 7.};
    std::string name = "knobs";
};

/** A run-time description of Knobs: one key per value, the integer one read as an integer */
GSettingsListT<Knobs> knobList() {
    GSettingsListT<Knobs> list;
    list.add(setting("name", &Knobs::name, "The name"));
    list.add<double>(
        "init_rate",
        "The rate",
        [](const Knobs &k) { return k.values.at(0); },
        [](Knobs &k, double v) { k.values.at(0) = v; }
    );
    list.add<std::int32_t>(
        "init_count",
        "The count",
        [](const Knobs &k) { return static_cast<std::int32_t>(k.values.at(1)); },
        [](Knobs &k, std::int32_t v) { k.values.at(1) = v; }
    );
    return list;
}

} // namespace

TEST_CASE("Lists and pairs of a described struct in its file", "[common][settings]") {
    const auto path = scratchPath("lists.json");
    SECTION("a vector, an array and a pair round-trip; the pair under its group key") {
        writeSettings(
            path,
            Lists{
                .start = {},
                .modes = {SerializationMode::JSON, SerializationMode::BINARY},
                .block = {4, 5, 6},
                .may_throw = true,
                .likelihood = 0.5
            }
        );
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("start").at("value").as_array().empty());
        CHECK(doc.at("modes").at("value").as_array().at(0).as_string() == "JSON");
        CHECK(doc.at("throw_behaviour").as_object().contains("throw_probability"));
        const auto read = readSettings<Lists>(path);
        CHECK(read.start.empty());
        CHECK(read.modes == std::vector{SerializationMode::JSON, SerializationMode::BINARY});
        CHECK(read.block == std::array<std::int32_t, 3>{4, 5, 6});
        CHECK(read.may_throw);
        CHECK(read.likelihood == 0.5);
    }
    SECTION("an array of the wrong length is refused") {
        writeText(path, R"({ "block": { "value": [ 1, 2 ] } })");
        CHECK_THROWS(readSettings<Lists>(path));
    }
    SECTION("a vector of enumerations is read by name, an unknown name refused") {
        writeText(path, R"({ "modes": { "value": [ "JSON" ] } })");
        CHECK(readSettings<Lists>(path).modes == std::vector{SerializationMode::JSON});
        writeText(path, R"({ "modes": { "value": [ "GEM_XML" ] } })");
        CHECK_THROWS_WITH(readSettings<Lists>(path), ContainsSubstring("GEM_XML"));
    }
    SECTION("a secondary entry is left out of a file that holds the essential ones only") {
        GParserBuilder gpb;
        Lists values;
        registerFileSettings(gpb, values);
        gpb.writeConfigFile(path, "", false);
        const auto keys = keysOf(path);
        CHECK(std::ranges::find(keys, "log_images") == keys.end());
        CHECK(std::ranges::find(keys, "level") != keys.end());
    }
}

TEST_CASE("Lists and pairs of a described struct on the command line", "[common][settings]") {
    SECTION("not given: the members' values") {
        const auto read = parsedLists({});
        CHECK(read.start == std::vector{1., 2.});
        CHECK(read.block == std::array<std::int32_t, 3>{1, 2, 3});
        CHECK(read.level == 0);
    }
    SECTION("a vector and an array by repeating the option, a pair's members by their keys") {
        const auto read = parsedLists(
            {"--start",
             "3",
             "--start",
             "4.5",
             "--modes",
             "JSON",
             "--block",
             "7",
             "--block",
             "8",
             "--block",
             "9",
             "--may_throw",
             "--throw_probability",
             "0.75"}
        );
        CHECK(read.start == std::vector{3., 4.5});
        CHECK(read.modes == std::vector{SerializationMode::JSON});
        CHECK(read.block == std::array<std::int32_t, 3>{7, 8, 9});
        CHECK(read.may_throw);
        CHECK(read.likelihood == 0.75);
    }
    SECTION("an array given with the wrong number of values is refused") {
        CHECK_THROWS_WITH(parsedLists({"--block", "1"}), ContainsSubstring("needs 3 values"));
    }
    SECTION("an option with an implicit value") {
        CHECK(parsedLists({"--level"}).level == 3);
        CHECK(parsedLists({"--level", "5"}).level == 5);
    }
    SECTION("a prefix names the options of one instance") {
        CHECK(parsedLists({"--ealevel", "2"}, "ea").level == 2);
        CHECK_THROWS_AS(parsedLists({"--level", "2"}, "ea"), GCommandLineError);
    }
    SECTION("two instances of one struct on one command line, merged by their prefixes") {
        GParserBuilder gpb;
        Lists first;
        Lists second;
        registerCLSettings(gpb, first, "a_");
        registerCLSettings(gpb, second, "b_");
        GCommandLine argv({"--a_level", "1", "--b_level", "2"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        Lists chosen{.level = 9};
        mergeGivenSettings(gpb, second, chosen, "b_");
        CHECK(first.level == 1);
        CHECK(chosen.level == 2);
        CHECK(chosen.start == std::vector{1., 2.});
    }
}

namespace {

/** A group of three entries of three kinds and a group of one */
struct Grouped {
    std::int32_t interval = 0;
    std::string base_name = "cp";
    SerializationMode format = SerializationMode::BINARY;
    std::size_t size = 10;

    static auto keys() {
        return std::make_tuple(
            settingGroup(
                "checkpoint",
                setting("interval", &Grouped::interval, "The interval"),
                setting("base_name", &Grouped::base_name, "The base name"),
                setting("format", &Grouped::format, "The format")
            ),
            settingGroup(
                "population",
                setting("size", &Grouped::size, "The size").formerly("strength")
            )
        );
    }
    bool operator==(const Grouped &) const = default;
};

} // namespace

TEST_CASE("A group holds one or more entries under its key", "[common][settings]") {
    const auto path = scratchPath("grouped.json");
    SECTION("each entry under the group's key in the file; the values round-trip") {
        const Grouped values{
            .interval = -1,
            .base_name = "run",
            .format = SerializationMode::JSON,
            .size = 3
        };
        writeSettings(path, values);
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("checkpoint").as_object().size() == 3);
        CHECK(doc.at("checkpoint").at("format").at("value").as_string() == "JSON");
        CHECK(doc.at("population").at("size").at("value").to_number<std::size_t>() == 3);
        CHECK_FALSE(doc.as_object().contains("interval"));
        CHECK(readSettings<Grouped>(path) == values);
    }
    SECTION("an entry left out keeps its default; an unknown key in the group is refused") {
        writeText(path, R"({ "checkpoint": { "base_name": { "value": "x" } } })");
        const auto read = readSettings<Grouped>(path);
        CHECK(read.base_name == "x");
        CHECK(read.interval == 0);
        writeText(path, R"({ "checkpoint": { "intervall": { "value": 5 } } })");
        CHECK_THROWS_WITH(readSettings<Grouped>(path), ContainsSubstring("interval"));
    }
    SECTION("on the command line each entry is an option of its own key") {
        GParserBuilder gpb;
        Grouped bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv({"--interval", "7", "--size", "4"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(bound.interval == 7);
        CHECK(bound.size == 4);
        CHECK(bound.base_name == "cp");
    }
    SECTION("the key an earlier version wrote in the group is refused with its new name") {
        writeText(path, R"({ "population": { "strength": { "value": 4 } } })");
        CHECK_THROWS_WITH(
            readSettings<Grouped>(path),
            ContainsSubstring("is called \"population/size\" now")
        );
    }
}

namespace {

/** A settings struct of its own: the block of Blocked */
struct Inner {
    double share = 1.;
    std::optional<std::chrono::milliseconds> after;
    SerializationMode mode = SerializationMode::BINARY;

    static auto keys() {
        return std::make_tuple(
            setting("share", &Inner::share, "The share").formerly("portion"),
            setting("after", &Inner::after, "The time (ms; null: none)"),
            setting("mode", &Inner::mode, "The mode")
        );
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int) {
        serializeSettings(ar, *this);
    }
    bool operator==(const Inner &) const = default;
};

/** A struct with a plain entry and a block, whose default differs from Inner's */
struct Blocked {
    std::size_t level = 2;
    Inner inner{.share = 0.5, .after = std::nullopt, .mode = SerializationMode::JSON};

    static auto keys() {
        return std::make_tuple(
            setting("level", &Blocked::level, "The level"),
            settingBlock("inner", &Blocked::inner)
        );
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int) {
        serializeSettings(ar, *this);
    }
    bool operator==(const Blocked &) const = default;
};

} // namespace

// Two sections of one kind; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE("A member that is a settings struct is a block under its key", "[common][settings]") {
    const auto path = scratchPath("blocked.json");
    SECTION("its entries stand under its key in the file; the values round-trip") {
        Blocked values;
        values.inner.after = std::chrono::milliseconds(250);
        writeSettings(path, values);
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("inner").as_object().size() == 3);
        CHECK(doc.at("inner").at("mode").at("default").as_string() == "JSON");
        CHECK(doc.at("inner").at("after").at("value").to_number<std::int64_t>() == 250);
        CHECK(readSettings<Blocked>(path) == values);
    }
    SECTION("a value set in code is the default the file overrides, entry by entry") {
        writeText(path, R"({ "inner": { "share": { "value": 0.25 } } })");
        Blocked in_code;
        in_code.inner.mode = SerializationMode::BINARY;
        const auto read = readSettings<Blocked>(path, in_code);
        CHECK(read.inner.share == 0.25);
        CHECK(read.inner.mode == SerializationMode::BINARY);
        writeText(path, R"({ "inner": { "shares": { "value": 0.25 } } })");
        CHECK_THROWS_WITH(readSettings<Blocked>(path), ContainsSubstring("share"));
    }
    SECTION("the key an earlier version wrote in the block is refused with its new name") {
        writeText(path, R"({ "inner": { "portion": { "value": 0.25 } } })");
        CHECK_THROWS_WITH(
            readSettings<Blocked>(path),
            ContainsSubstring("is called \"inner/share\" now")
        );
    }
    SECTION("on the command line each entry is an option label_key") {
        GParserBuilder gpb;
        Blocked bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv({"--inner_share", "0.75", "--level", "3"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(bound.inner.share == 0.75);
        CHECK(bound.level == 3);
    }
    SECTION("a number of the block is set and read by label/key") {
        Blocked blocked;
        setSettingValue(blocked, "inner/share", 0.125);
        CHECK(blocked.inner.share == 0.125);
        CHECK(settingValue(blocked, "inner/share") == 0.125);
    }
    SECTION("the block serializes as a whole, under its key") {
        Blocked values;
        values.inner.after = std::chrono::milliseconds(9);
        for(const auto mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
            Blocked read;
            archiveFromString("settings", read, archiveToString("settings", values, mode), mode);
            CHECK(read == values);
        }
        CHECK_THAT(
            archiveToString("settings", values, SerializationMode::JSON),
            ContainsSubstring("\"inner\"")
        );
    }
}

TEST_CASE("GHmsDuration reads and writes hh:mm:ss", "[common][settings]") {
    const auto read = [](const std::string &text) { return parseWhole<GHmsDuration>(text); };
    CHECK(read("00:00:00") == GHmsDuration{});
    CHECK(read("90").value().value == std::chrono::seconds(90));
    CHECK(read("1:30").value().value == std::chrono::seconds(90));
    CHECK(read("01:00:05").value().value == std::chrono::seconds(3605));
    CHECK_FALSE(read("1:2:3:4").has_value());
    CHECK_FALSE(read("ten").has_value());
    CHECK_FALSE(read("-1").has_value());
    CHECK(Gem::Common::to_string(GHmsDuration{std::chrono::seconds(3605)}) == "01:00:05");
    CHECK(Gem::Common::to_string(GHmsDuration{std::chrono::hours(120)}) == "120:00:00");
}

TEST_CASE("GHmsDuration reads fractions of a second to the millisecond", "[common][settings]") {
    using std::chrono::milliseconds;
    const auto read = [](const std::string &text) { return parseWhole<GHmsDuration>(text); };
    CHECK(read("0.3").value().value == milliseconds(300));
    CHECK(read("00:00:00.300").value().value == milliseconds(300));
    CHECK(read("10:00.5").value().value == milliseconds(600'500));
    CHECK(read("1.25").value().value == milliseconds(1250));
    CHECK(read("0.001").value().value == milliseconds(1));
    CHECK_FALSE(read("1:2:3:4").has_value());
    CHECK_FALSE(read("-0.1").has_value());
    CHECK_FALSE(read("0.3s").has_value());
    CHECK_FALSE(read("0.0001").has_value()); // finer than a millisecond
    CHECK_FALSE(read("0.").has_value());
    CHECK_FALSE(read(".5").has_value());
    CHECK_FALSE(read("1.5:30").has_value()); // a fraction only on the seconds
    CHECK(Gem::Common::to_string(GHmsDuration{milliseconds(300)}) == "00:00:00.300");
    CHECK(Gem::Common::to_string(GHmsDuration{milliseconds(3'605'007)}) == "01:00:05.007");
    // what it writes, it reads back
    CHECK(
        read(Gem::Common::to_string(GHmsDuration{milliseconds(600'500)})).value().value ==
        milliseconds(600'500)
    );
}

TEST_CASE("A derived struct joins its base's description", "[common][settings]") {
    const auto path = scratchPath("derived.json");
    SECTION("an instance's own values are the defaults of the file it writes") {
        DerivedSettings own;
        own.max_iterations = 20; // a derived class's own default
        own.max_duration = GHmsDuration{std::chrono::minutes(2)};
        const auto read = readSettings(path, own);
        CHECK(read.max_iterations == 20);
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("max_iterations").at("default").as_int64() == 20);
        CHECK(doc.at("max_duration").at("value").as_string() == "00:02:00");
        CHECK(doc.at("population").at("value").as_int64() == 100);
    }
    SECTION("a duration text that is no time limit is refused") {
        writeText(path, R"({ "max_duration": { "value": "1:x" } })");
        CHECK_THROWS_WITH(readSettings<DerivedSettings>(path), ContainsSubstring("hh:mm:ss"));
    }
    SECTION("on the command line") {
        GParserBuilder gpb;
        DerivedSettings bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv({"--max_duration", "0:10", "--population", "7"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(bound.max_duration.value == std::chrono::seconds(10));
        CHECK(bound.population == 7);
        CHECK(bound.max_iterations == 1000);
    }
}

TEST_CASE("A description built at run time", "[common][settings]") {
    const auto path = scratchPath("runtime.json");
    const auto list = knobList();
    CHECK(list.size() == 3);
    SECTION("its file: generated keys, the integer read as an integer") {
        const auto written = readSettings(path, Knobs{}, list);
        CHECK(written.values == std::vector{0.5, 7.});
        CHECK(
            keysOf(path) == std::vector<std::string>{"header", "init_count", "init_rate", "name"}
        );
        writeText(path, R"({ "init_rate": { "value": 0.125 }, "init_count": { "value": 3 } })");
        const auto read = readSettings(path, Knobs{}, list);
        CHECK(read.values == std::vector{0.125, 3.});
        writeText(path, R"({ "init_count": { "value": 2.5 } })");
        CHECK_THROWS(readSettings(path, Knobs{}, list));
    }
    SECTION("its command line, merged into a choice") {
        GParserBuilder gpb;
        Knobs bound;
        registerCLSettings(gpb, bound, list, "meta_");
        GCommandLine argv({"--meta_init_count", "11"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(bound.values == std::vector{0.5, 11.});
        Knobs chosen{.values = {9., 9.}, .name = "chosen"};
        mergeGivenSettings(gpb, bound, chosen, list, "meta_");
        CHECK(chosen.values == std::vector{9., 11.});
        CHECK(chosen.name == "chosen");
    }
}

TEST_CASE(
    "A command-line option with a call-back and a repeatable one with a default",
    "[common][settings]"
) {
    GParserBuilder gpb;
    double seen = -1.;
    std::vector<std::string> modules;
    gpb.registerCLParameter<double>("rate", 0.5, [&seen](double v) { seen = v; }, "A rate");
    gpb.registerCLRepeatableParameter<std::string>("module", modules, "A module", {"a", "b"});
    SECTION("not given: the defaults") {
        GCommandLine argv({});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(seen == 0.5);
        CHECK(modules == std::vector<std::string>{"a", "b"});
    }
    SECTION("given") {
        GCommandLine argv({"--rate", "2", "--module", "c"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(seen == 2.);
        CHECK(modules == std::vector<std::string>{"c"});
        CHECK(gpb.givenExplicitly("rate"));
    }
}

/******************************************************************************/
// Serialization through the description

namespace {

/** A derived struct that serializes itself through its description, a pair included */
struct Archived : BaseSettings {
    std::string file = "none";
    bool active = false;
    SerializationMode mode = SerializationMode::BINARY;
    std::vector<double> start{1., 2.};

    static auto keys() {
        return std::tuple_cat(
            BaseSettings::keys(),
            std::make_tuple(
                settingGroup(
                    "termination",
                    setting("file", &Archived::file, "The file"),
                    setting("active", &Archived::active, "Whether it is used")
                ),
                setting("mode", &Archived::mode, "A mode"),
                setting("start", &Archived::start, "The start values")
            )
        );
    }
    bool operator==(const Archived &) const = default;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int) {
        serializeSettings(ar, *this);
    }
};

} // namespace

TEST_CASE("A described struct serializes each member under its key", "[common][settings]") {
    const Archived values{
        {.max_iterations = 7, .max_duration = GHmsDuration{std::chrono::seconds(3605)}},
        "stop.txt",
        true,
        SerializationMode::JSON,
        {0.5}
    };
    for(const auto mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        const std::string text = archiveToString("settings", values, mode);
        Archived read;
        archiveFromString("settings", read, text, mode);
        CHECK(read == values);
        CHECK(read.max_duration.value == std::chrono::seconds(3605));
    }
    // The keys of the description, a pair's members by their own keys, are the archive's names
    const std::string json = archiveToString("settings", values, SerializationMode::JSON);
    for(const char *key : {"max_iterations", "max_duration", "file", "active", "mode", "start"}) {
        CHECK_THAT(json, ContainsSubstring(std::string("\"") + key + "\""));
    }
    CHECK_THAT(json, not ContainsSubstring("\"termination\""));
}

TEST_CASE("A run-time description with a value that may be not set", "[common][settings]") {
    // The command line takes it when it is given; the file has its entry (null when not set)
    GSettingsListT<WithOptional> list;
    list.add(setting("max_iterations", &WithOptional::max_iterations, "The iterations"));
    GParserBuilder gpb;
    WithOptional bound;
    registerCLSettings(gpb, bound, list, "ea");
    GCommandLine argv({"--eamax_iterations", "4"});
    (void)gpb.parseCommandLine(argv.argc(), argv.argv());
    CHECK(bound.max_iterations == 4U);
    GParserBuilder file;
    registerFileSettings(file, bound, list);
    CHECK(file.numberOfFileOptions() == 1);
    const auto path = scratchPath("run_time_optional.json");
    std::filesystem::remove(path);
    file.writeConfigFile(path);
    CHECK(parseJsonFile(path).at("max_iterations").at("value") == boost::json::value(4));

    // Not set: the entry is null
    WithOptional unset;
    GParserBuilder unset_file;
    registerFileSettings(unset_file, unset, list);
    std::filesystem::remove(path);
    unset_file.writeConfigFile(path);
    CHECK(parseJsonFile(path).at("max_iterations").at("value").is_null());
    std::filesystem::remove(path);
}

/******************************************************************************/
// A number or "auto" (GNumberOrAuto): a JSON number or the string "auto"

namespace {

/** A described struct with a rate left automatic and a rate given */
struct Rated {
    GNumberOrAuto rate = AUTOMATIC;
    GNumberOrAuto given = 0.3;

    static auto keys() {
        return std::make_tuple(
            setting("rate", &Rated::rate, "A rate (a number, or \"auto\")"),
            setting("given", &Rated::given, "A given rate")
        );
    }
};

} // namespace

TEST_CASE("A number or auto in a file and on the command line", "[common][settings]") {
    SECTION("the text: a number, or auto") {
        CHECK(Gem::Common::to_string(AUTOMATIC) == "auto");
        CHECK(Gem::Common::to_string(GNumberOrAuto(0.1)) == "0.1");
        CHECK(parseWhole<GNumberOrAuto>("auto") == AUTOMATIC);
        CHECK(parseWhole<GNumberOrAuto>(" 1e-3 ") == GNumberOrAuto(1e-3));
        CHECK_FALSE(parseWhole<GNumberOrAuto>("automatic").has_value());
        CHECK_FALSE(parseWhole<GNumberOrAuto>("0.5x").has_value());
        CHECK(GNumberOrAuto(0.4).valueOr(0.2) == 0.4);
        CHECK(AUTOMATIC.valueOr(0.2) == 0.2);
        CHECK(GNumberOrAuto() == AUTOMATIC);
        CHECK_FALSE(GNumberOrAuto(0.) == AUTOMATIC);
    }

    SECTION("a file is written with \"auto\" and a number, and read back") {
        const auto path = scratchPath("rated.json");
        const auto read = readSettings<Rated>(path);
        CHECK(read.rate.isAutomatic());
        CHECK(read.given == GNumberOrAuto(0.3));
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("rate").at("value") == boost::json::value("auto"));
        CHECK(doc.at("rate").at("default") == boost::json::value("auto"));
        CHECK(doc.at("given").at("value").as_double() == 0.3);

        const auto written = scratchPath("rated_written.json");
        writeSettings(written, Rated{.rate = 0.5, .given = AUTOMATIC});
        const auto back = readSettings<Rated>(written);
        CHECK(back.rate == GNumberOrAuto(0.5));
        CHECK(back.given.isAutomatic());
        CHECK(parseJsonFile(written).at("rate").at("value").as_double() == 0.5);
    }

    SECTION("updating a file keeps its number and writes \"auto\" for a new key") {
        const auto path = scratchPath("rated_update.json");
        writeText(path, R"({ "rate": { "value": 0.25 } })");
        GParserBuilder gpb;
        GNumberOrAuto rate;
        GNumberOrAuto fresh = 0.;
        gpb.registerFileParameter<GNumberOrAuto>("rate", rate, AUTOMATIC, VAR_IS_ESSENTIAL, "r");
        gpb.registerFileParameter<GNumberOrAuto>("fresh", fresh, AUTOMATIC, VAR_IS_ESSENTIAL, "f");
        REQUIRE_NOTHROW(gpb.updateConfigFile(path));
        CHECK(rate == GNumberOrAuto(0.25));
        CHECK(fresh.isAutomatic());
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("rate").at("value").as_double() == 0.25);
        CHECK(doc.at("rate").at("default") == boost::json::value("auto"));
        CHECK(doc.at("fresh").at("value") == boost::json::value("auto"));
    }

    SECTION("a value that is neither a number nor \"auto\" is refused, naming the key") {
        const auto path = scratchPath("rated_wrong.json");
        writeText(path, R"({ "rate": { "value": "automatic" } })");
        CHECK_THROWS_WITH(
            readSettings<Rated>(path),
            ContainsSubstring("\"rate\"") && ContainsSubstring("a number or \"auto\"")
        );
        writeText(path, R"({ "given": { "value": "0.5" } })");
        CHECK_THROWS_WITH(
            readSettings<Rated>(path),
            ContainsSubstring("\"given\"") && ContainsSubstring("without quotes")
        );
        writeText(path, R"({ "rate": { "value": true } })");
        CHECK_THROWS_WITH(readSettings<Rated>(path), ContainsSubstring("\"rate\""));
    }

    SECTION("the command line takes a number or auto") {
        GParserBuilder gpb;
        Rated bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv({"--rate", "0.125", "--given", "auto"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(bound.rate == GNumberOrAuto(0.125));
        CHECK(bound.given.isAutomatic());

        GParserBuilder wrong;
        Rated other;
        registerCLSettings(wrong, other);
        GCommandLine bad({"--rate", "fast"});
        CHECK_THROWS_AS(wrong.parseCommandLine(bad.argc(), bad.argv()), GCommandLineError);
    }
}

/******************************************************************************/
// A path: its text as given, in a file and on the command line

namespace {

struct Placed {
    std::filesystem::path directory = "./some dir/";
    std::optional<std::filesystem::path> file;

    static auto keys() {
        return std::make_tuple(
            setting("directory", &Placed::directory, "A directory"),
            setting("file", &Placed::file, "A file (not set: none)")
        );
    }
};

} // namespace

TEST_CASE("A path in a file and on the command line", "[common][settings]") {
    SECTION("the text is the path as given, without quotes") {
        CHECK(Gem::Common::to_string(std::filesystem::path("a b/c.json")) == "a b/c.json");
        CHECK(
            parseWhole<std::filesystem::path>("a b/c.json") == std::filesystem::path("a b/c.json")
        );
    }

    SECTION("a file holds the path as a JSON string and reads it back") {
        const auto path = scratchPath("placed.json");
        writeSettings(path, Placed{.directory = "/tmp/x y", .file = "z w.txt"});
        const auto doc = parseJsonFile(path);
        CHECK(doc.at("directory").at("value") == boost::json::value("/tmp/x y"));
        const auto back = readSettings<Placed>(path);
        CHECK(back.directory == std::filesystem::path("/tmp/x y"));
        CHECK(back.file == std::filesystem::path("z w.txt"));
    }

    SECTION("an empty path in a file is refused: not set is null") {
        const auto path = scratchPath("placed_empty.json");
        writeText(path, R"({ "file": { "value": "" } })");
        CHECK_THROWS_WITH(readSettings<Placed>(path), ContainsSubstring("null"));
    }

    SECTION("the command line takes the path with its blanks") {
        GParserBuilder gpb;
        Placed bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv({"--directory", "a dir/b", "--file", "c d.json"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        CHECK(bound.directory == std::filesystem::path("a dir/b"));
        CHECK(bound.file == std::filesystem::path("c d.json"));
    }
}

/******************************************************************************/
// A number of a described struct is set and read by its key, "group/entry" in a group, also a
// member of a base struct; a key the struct does not have, a member that is no number and a value
// that does not fit an integer member are refused
TEST_CASE("A number of a described struct is set and read by its key", "[common][settings]") {
    Lists lists;
    setSettingValue(lists, "throw_behaviour/throw_probability", 0.75);
    setSettingValue(lists, "level", 7.);
    CHECK(lists.likelihood == 0.75);
    CHECK(lists.level == 7);
    CHECK(settingValue(lists, "throw_behaviour/throw_probability") == 0.75);
    CHECK(settingValue(lists, "level") == 7.);

    DerivedSettings derived;
    setSettingValue(derived, "max_iterations", 12.);
    setSettingValue(derived, "population", 40.);
    CHECK(derived.max_iterations == 12);
    CHECK(settingValue(derived, "population") == 40.);

    CHECK_THROWS_WITH(
        setSettingValue(lists, "throw_probability", 0.5),
        ContainsSubstring("no setting")
    );
    CHECK_THROWS_WITH(
        setSettingValue(lists, "throw_behaviour/may_throw", 1.),
        ContainsSubstring("not a number")
    );
    CHECK_THROWS_WITH(settingValue(lists, "log_images"), ContainsSubstring("not a number"));
    CHECK_THROWS_WITH(setSettingValue(lists, "level", 2.5), ContainsSubstring("whole number"));
    CHECK_THROWS_WITH(setSettingValue(lists, "level", -1.), ContainsSubstring("whole number"));
    CHECK(lists.level == 7);

    // 2^64 is one above the range of a 64-bit member, whose largest value rounds up to it as a double
    CHECK_THROWS_WITH(
        setSettingValue(derived, "population", std::ldexp(1., 64)),
        ContainsSubstring("whole number")
    );
    CHECK(derived.population == 40);
    setSettingValue(derived, "population", std::ldexp(1., 63));
    CHECK(derived.population == (std::size_t{1} << 63U));
}

namespace {

/** Keys that had another name before: a plain one, one of a group and one of a block */
struct Renamed {
    std::size_t size = 10;
    double lower = 1.;
    double upper = 2.;
    Inner inner;

    static auto keys() {
        return std::make_tuple(
            setting("size", &Renamed::size, "The size").formerly("population"),
            settingGroup(
                "range",
                setting("lower", &Renamed::lower, "The lower end").formerly("low"),
                setting("upper", &Renamed::upper, "The upper end")
            ),
            settingBlock("inner", &Renamed::inner)
        );
    }
    bool operator==(const Renamed &) const = default;
};

/** Updates the file @p path with @p gpb; returns what was logged */
std::string logOfUpdate(GParserBuilder &gpb, const std::filesystem::path &path) {
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const GScopeExitT restore([] { GEM_LOGGER.resetLogTargets(); });
    gpb.updateConfigFile(path);
    std::string text;
    for(const auto &message : log->messages()) {
        text += message;
    }
    return text;
}

/** Updates the file @p path of a Renamed; returns the values read and what was logged */
std::pair<Renamed, std::string> updated(const std::filesystem::path &path) {
    GParserBuilder gpb;
    Renamed settings;
    registerFileSettings(gpb, settings);
    std::string log = logOfUpdate(gpb, path);
    return {settings, std::move(log)};
}

} // namespace

// The update must not lose a setting: the old value would be gone from the file itself
TEST_CASE("Updating a file keeps the values of renamed keys", "[common][settings]") {
    const auto path = scratchPath("renamed.json");
    SECTION("the values go to the new names, and each dropped key is named") {
        writeText(
            path,
            R"({ "population": { "value": 500 }, "range": { "low": { "value": 3 },
                 "uper": { "value": 77 } }, "inner": { "portion": { "value": 0.25 } } })"
        );
        const Renamed expected{.size = 500, .lower = 3., .inner = {.share = 0.25}};
        const auto [read, log] = updated(path);
        CHECK(read == expected);
        CHECK(readSettings<Renamed>(path) == expected);
        CAPTURE(log);
        CHECK(log.contains("\"population\" is called \"size\" now"));
        CHECK(log.contains("\"range/low\" is called \"range/lower\" now"));
        CHECK(log.contains("\"inner/portion\" is called \"inner/share\" now"));
        CHECK(log.contains("dropping 1 stale key(s) no registered parameter consumes: range/uper"));
    }
    SECTION("the value of the new name counts where the file holds both") {
        writeText(path, R"({ "population": { "value": 500 }, "size": { "value": 7 } })");
        const auto [read, log] = updated(path);
        CHECK(read.size == 7);
        CHECK(log.contains("the file holds both"));
    }
    SECTION("a plain read refuses the former key as before") {
        writeText(path, R"({ "population": { "value": 500 } })");
        CHECK_THROWS_WITH(readSettings<Renamed>(path), ContainsSubstring("is called \"size\" now"));
    }
    SECTION("a key that moved into a group, and one that is gone") {
        writeText(path, R"({ "low": { "value": 3 }, "speed": { "value": 1 } })");
        GParserBuilder gpb;
        Renamed settings;
        registerFileSettings(gpb, settings);
        gpb.registerFormerKey("low", "range/lower");
        gpb.registerRetiredKey("speed", "Nothing takes its place.");
        const std::string log = logOfUpdate(gpb, path);
        CHECK(settings.lower == 3.);
        CHECK(log.contains("speed (Nothing takes its place.)"));
    }
}

TEST_CASE("Updating a linked file writes the file behind the link", "[common][settings]") {
    const auto dir = Gem::Common::Testing::scratchDirectory("linked");
    const auto shared = dir / "shared.json";
    const auto link = dir / "link.json";
    writeText(shared, R"({ "size": { "value": 500 } })");
    constexpr auto OWNER_ONLY =
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
    std::filesystem::permissions(shared, OWNER_ONLY);
    std::filesystem::create_symlink("shared.json", link);

    CHECK(updated(link).first.size == 500);
    CHECK(std::filesystem::is_symlink(link));
    CHECK(parseJsonFile(shared).as_object().contains("range")); // rewritten with every key
    CHECK(std::filesystem::status(shared).permissions() == OWNER_ONLY);
}

TEST_CASE("One parser reads two files: a key left out takes its default", "[common][settings]") {
    const auto first = scratchPath("first.json");
    const auto second = scratchPath("second.json");
    writeText(
        first,
        R"({ "single": { "value": 5 }, "group": { "a": { "value": 5 } },
             "list": { "value": [5] }, "pair": { "value": [5, 5] } })"
    );
    writeText(second, R"({ "group": { "b": { "value": 6 } } })");

    GParserBuilder gpb;
    int single = 0;
    std::pair<int, int> group;
    std::vector<int> list;
    std::array<int, 2> pair{};
    gpb.registerFileParameter<int>("single", single, 1);
    gpb.registerFileGroup("group", {"a", "b"}, std::tuple(1, 2), [&group](int a, int b) {
        group = {a, b};
    });
    gpb.registerFileParameter<int>("list", list, std::vector<int>{1, 2, 3});
    gpb.registerFileParameter<int, 2>("pair", pair, std::array<int, 2>{1, 2});

    gpb.parseConfigFile(first);
    CHECK(single == 5);
    CHECK(group == std::pair(5, 2));
    CHECK(list == std::vector<int>{5});
    CHECK(pair == std::array<int, 2>{5, 5});
    gpb.parseConfigFile(second);
    CHECK(single == 1);
    CHECK(group == std::pair(1, 6));
    CHECK(list == std::vector<int>{1, 2, 3});
    CHECK(pair == std::array<int, 2>{1, 2});
}

// A file that includes another one: a nested read that waited for the lock of the outer one would
// never return, and the test would end at its time limit
TEST_CASE("A call-back may read another configuration file", "[common][settings]") {
    const auto outer = scratchPath("outer.json");
    const auto inner = scratchPath("inner.json");
    writeText(outer, R"({ "include": { "value": ")" + inner.string() + R"(" } })");
    writeText(inner, R"({ "low": { "value": 3 }, "high": { "value": 4 } })");

    std::size_t low = 0;
    GParserBuilder gpb;
    gpb.registerFileParameter<std::string>("include", "", [&low](const std::string &file) {
        low = readSettings<Checked>(file).low;
    });
    SECTION("while a file is read") {
        gpb.parseConfigFile(outer);
    }
    SECTION("while a file is updated") {
        gpb.updateConfigFile(outer);
    }
    CHECK(low == 3);
}

// Otherwise the program refuses the file it has just written, and removing it brings it back
TEST_CASE(
    "A default that a file cannot hold is refused at the registration",
    "[common][settings]"
) {
    constexpr double INF = std::numeric_limits<double>::infinity();
    constexpr double NOT_A_NUMBER = std::numeric_limits<double>::quiet_NaN();
    GParserBuilder gpb;
    const auto refused = [&gpb](const auto &def_val) {
        using value_type = std::remove_cvref_t<decltype(def_val)>;
        CHECK_THROWS_WITH(
            gpb.registerFileParameter<value_type>("limit", def_val, [](const value_type &) {}),
            ContainsSubstring("\"limit\"")
        );
    };
    refused(INF);
    refused(NOT_A_NUMBER);
    refused(std::numeric_limits<float>::infinity());
    refused(std::optional<double>(INF));
    refused(std::optional<std::string>(""));
    refused(std::optional<std::filesystem::path>(""));
    refused(GNumberOrAuto(NOT_A_NUMBER));
    std::vector<double> list;
    CHECK_THROWS_WITH(
        gpb.registerFileParameter<double>("limit", list, std::vector<double>{1., INF}),
        ContainsSubstring("\"limit\"")
    );
    CHECK_THROWS_WITH(
        gpb.registerFileGroup("group", {"a", "b"}, std::tuple(1, INF), [](int, double) {}),
        ContainsSubstring("\"group/b\"")
    );
    double limit = 0.;
    gpb.registerFileParameter<double>("limit", limit, 1.);
    CHECK_THROWS_WITH(
        gpb.resetFileParameterDefaults<double>("limit", INF),
        ContainsSubstring("\"limit\"")
    );

    // What a file can hold is taken: not set, and the infinity of a GNumberOrAuto
    const auto path = scratchPath("unusual_defaults.json");
    std::optional<double> none = 1.;
    GNumberOrAuto any;
    gpb.registerFileParameter<std::optional<double>>("none", none, std::nullopt);
    gpb.registerFileParameter<GNumberOrAuto>("any", any, GNumberOrAuto(INF));
    gpb.parseConfigFile(path);
    CHECK_FALSE(none.has_value());
    CHECK(any == GNumberOrAuto(INF));
}

TEST_CASE("A number or a boolean is no text and no path", "[common][settings]") {
    const auto path = scratchPath("unquoted.json");
    GParserBuilder gpb;
    std::string version;
    std::filesystem::path file;
    std::optional<std::string> label;
    std::vector<std::string> names;
    gpb.registerFileParameter<std::string>("version", version, "1");
    gpb.registerFileParameter<std::filesystem::path>("file", file, "f");
    gpb.registerFileParameter<std::optional<std::string>>("label", label, std::nullopt);
    gpb.registerFileParameter<std::string>("names", names, std::vector<std::string>{});
    for(const auto &[key, value] :
        {std::pair{"version", "1.10"},
         {"file", "20.0"},
         {"label", "true"},
         {"names", "[\"a\", 5]"}}) {
        writeText(path, std::format(R"({{ "{}": {{ "value": {} }} }})", key, value));
        CHECK_THROWS_WITH(
            gpb.parseConfigFile(path),
            ContainsSubstring(std::format("\"{}\"", key)) &&
                ContainsSubstring("it is written in quotes")
        );
    }
    writeText(path, R"({ "version": { "value": "1.10" } })");
    gpb.parseConfigFile(path);
    CHECK(version == "1.10");
}

namespace {

/** Command-line defaults of their own in a group and in a block */
struct BlockWithCLDefault {
    int depth = 1;
    static auto keys() {
        return std::make_tuple(
            setting("depth", &BlockWithCLDefault::depth, "d").commandLineDefault(8)
        );
    }
};
struct NestedCLDefaults {
    int plain = 1;
    int grouped = 1;
    int unchanged = 1;
    BlockWithCLDefault block;
    static auto keys() {
        using S = NestedCLDefaults;
        return std::make_tuple(
            setting("plain", &S::plain, "p").commandLineDefault(6),
            settingGroup(
                "group",
                setting("grouped", &S::grouped, "g").commandLineDefault(7),
                setting("unchanged", &S::unchanged, "u")
            ),
            settingBlock("block", &S::block)
        );
    }
};

} // namespace

TEST_CASE("commandLineDefaults() knows the entries of groups and blocks", "[common][settings]") {
    const auto defaults = commandLineDefaults<NestedCLDefaults>();
    CHECK(defaults.plain == 6);
    CHECK(defaults.grouped == 7);
    CHECK(defaults.unchanged == 1);
    CHECK(defaults.block.depth == 8);
}

/******************************************************************************/
// The command line changes a choice that is already made (mergeGivenSettings()): what it gives is
// taken over, everything else of the choice stays. An entry of a group or a block that were left
// out would be ignored without a word.

TEST_CASE("A group's and a block's given entries are merged into a choice", "[common][settings]") {
    SECTION("a group") {
        GParserBuilder gpb;
        Grouped bound;
        registerCLSettings(gpb, bound);
        GCommandLine argv({"--base_name", "given", "--size", "4"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        Grouped chosen{
            .interval = 7,
            .base_name = "chosen",
            .format = SerializationMode::JSON,
            .size = 3
        };
        mergeGivenSettings(gpb, bound, chosen);
        CHECK(
            chosen == Grouped{
                          .interval = 7,
                          .base_name = "given",
                          .format = SerializationMode::JSON,
                          .size = 4
                      }
        );
    }
    SECTION("a block, whose options carry its label, under a prefix of its owner") {
        GParserBuilder gpb;
        Blocked bound;
        registerCLSettings(gpb, bound, "x_");
        GCommandLine argv({"--x_inner_share", "0.75", "--x_inner_after", "20"});
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        Blocked chosen{
            .level = 9,
            .inner = {
                .share = 0.1,
                .after = std::chrono::milliseconds(5),
                .mode = SerializationMode::BINARY
            }
        };
        Blocked expected = chosen;
        expected.inner.share = 0.75;
        expected.inner.after = std::chrono::milliseconds(20);
        mergeGivenSettings(gpb, bound, chosen, "x_");
        CHECK(chosen == expected);
    }
}

// A user's class may hold a GNumberOrAuto as a plain member of its archive
TEST_CASE("A number or auto survives an archive", "[common][settings]") {
    for(const auto mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        for(const GNumberOrAuto &value : {AUTOMATIC, GNumberOrAuto(0.), GNumberOrAuto(-0.1)}) {
            // The target holds the other kind of value
            GNumberOrAuto read = value.isAutomatic() ? GNumberOrAuto(1.) : AUTOMATIC;
            archiveFromString("value", read, archiveToString("value", value, mode), mode);
            CHECK(read == value);
        }
    }
}

/******************************************************************************/

namespace {

/** A struct with a limit, whose entry a derived struct says more about */
struct Limited {
    int limit = 20;
    int other = 1;

    static auto keys() {
        return std::make_tuple(
            setting("limit", &Limited::limit, "0: none. A limit").secondary(),
            setting("other", &Limited::other, "Another number")
        );
    }
};

} // namespace

TEST_CASE("A derived struct adds to the comment of a setting of its base", "[common][settings]") {
    const auto more = Gem::Common::addToComment(Limited::keys(), "limit", "Here 50 is enough");
    CHECK(std::get<0>(more).comment() == "0: none. A limit\nHere 50 is enough");
    CHECK(std::get<0>(more).key() == "limit");
    CHECK(std::get<0>(more).isSecondary()); // the rest of the entry stays
    CHECK(std::get<1>(more).comment() == "Another number");
    CHECK(std::get<0>(Limited::keys()).comment() == "0: none. A limit");
    // A key that the base has renamed is noticed
    CHECK_THROWS_AS(
        Gem::Common::addToComment(Limited::keys(), "limt", "text"),
        Gem::Common::GException
    );
}
