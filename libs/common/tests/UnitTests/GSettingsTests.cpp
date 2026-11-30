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

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommandLineParser.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"

using namespace Gem::Common;
using namespace std::chrono_literals;
using Catch::Matchers::ContainsSubstring;

namespace {

/** A fresh path below the temporary directory, removed first */
std::filesystem::path scratch(const std::string &tag) {
    auto base = std::filesystem::temp_directory_path() / "gem_settings_tests";
    std::filesystem::create_directories(base);
    auto path = base / (tag + ".json");
    std::filesystem::remove(path);
    return path;
}

/** An argv for parseCommandLine(): "prog" followed by @p args; the strings live as long as it does */
class Argv {
public:
    explicit Argv(std::vector<std::string> args)
      : args_(std::move(args)) {
        args_.insert(args_.begin(), "prog");
        for(auto &arg : args_) {
            pointers_.push_back(arg.data());
        }
        pointers_.push_back(nullptr);
    }
    [[nodiscard]] int argc() const {
        return static_cast<int>(args_.size());
    }
    [[nodiscard]] char **argv() {
        return pointers_.data();
    }

private:
    std::vector<std::string> args_;
    std::vector<char *> pointers_;
};

/** A described struct with one member of every kind a description holds */
struct Sample {
    std::size_t count = 3;
    double factor = 0.5;
    bool verbose = false;
    std::string name = "sample";
    serializationMode mode = serializationMode::GEM_BINARY;
    std::chrono::milliseconds lease{250};
    std::chrono::seconds ping{15};
    unsigned short port = 0;

    static auto settings() {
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

    static auto settings() {
        return std::make_tuple(
            setting("low", &Checked::low, "The lower value"),
            setting("high", &Checked::high, "The upper value")
        );
    }
    void check() const {
        checkThat(low < high, "low (", low, ") must be below high (", high, ")");
    }
};

/** A struct with an option that is written only when it is given */
struct WithOptional {
    std::optional<std::uint32_t> max_iterations;
    std::optional<std::chrono::seconds> max_seconds;

    static auto settings() {
        return std::make_tuple(
            setting("maxIterations", &WithOptional::max_iterations, "The iterations"),
            setting("maxSeconds", &WithOptional::max_seconds, "The seconds")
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
        const auto path = scratch("defaults");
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
        const auto path = scratch("roundtrip");
        writeSettings(
            path,
            Sample{
                .count = 7,
                .factor = 0.25,
                .verbose = true,
                .name = "two words",
                .mode = serializationMode::GEM_JSON,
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
        CHECK(read.mode == serializationMode::GEM_JSON);
        CHECK(read.lease == 54'321ms);
        CHECK(read.ping == 2s);
        CHECK(read.port == 4711);
    }

    SECTION("an absent key keeps the default it is read with") {
        const auto path = scratch("absent");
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
    const auto path = scratch("durations");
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
    const auto path = scratch("checked");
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
    Argv argv(std::move(args));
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
             "GEM_JSON",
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
        CHECK(read.mode == serializationMode::GEM_JSON);
        CHECK(read.lease == 40ms);
        CHECK(read.ping == 3s);
        CHECK(read.port == 4711);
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

TEST_CASE("A std::optional member is written only when its option is given", "[common][settings]") {
    const auto parse = [](std::vector<std::string> args) {
        GParserBuilder gpb;
        WithOptional bound;
        registerCLSettings(gpb, bound);
        Argv argv(std::move(args));
        (void)gpb.parseCommandLine(argv.argc(), argv.argv());
        return bound;
    };
    const auto none = parse({});
    CHECK_FALSE(none.max_iterations.has_value());
    CHECK_FALSE(none.max_seconds.has_value());
    // -1 is a value like any other of a signed type, no longer "not given"
    const auto given = parse({"--maxIterations", "0", "--maxSeconds", "30"});
    CHECK(given.max_iterations == 0U);
    CHECK(given.max_seconds == 30s);
    CHECK_THROWS_AS(parse({"--maxSeconds", "-1"}), GCommandLineError);
}
