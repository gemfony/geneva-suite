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
 * @brief The tests of GParserBuilder: every program's JSON configuration file and command line go
 * through it. The cases pin each form of registration (reference, callback, group, vector, array),
 * the written file and its comments, the read-back, defaults and resets, the refusals of unknown or
 * duplicate keys, the command line, and that numbers do not follow the program's locale. A red
 * means a user's value is silently ignored and the run uses a default.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>    // O_WRONLY, O_CREAT, O_TRUNC
#include <spawn.h>    // posix_spawn
#include <sys/wait.h> // waitpid
#include <unistd.h>   // STDOUT_FILENO, environ

#include <boost/json.hpp>

#include "common/GCommandLineParser.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp" // loadTextDataFromFile()
#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GParserBuilder.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "weft/testing/GDecimalCommaLocale.hpp"

using namespace Gem::Common;
using Catch::Matchers::ContainsSubstring;

namespace {

using Gem::Common::Testing::GCapturedStream;
using Gem::Common::Testing::GCommandLine;
using Gem::Common::Testing::GScopedEnvironmentVariable;
using Gem::Common::Testing::scratchPath;

} // namespace

// ---------------------------------------------------------------------------
// Empty state

TEST_CASE("GParserBuilder: fresh instance reports zero options", "[common][parser-builder]") {
    GParserBuilder const gpb;
    CHECK(gpb.numberOfFileOptions() == 0);
    CHECK(gpb.numberOfCLOptions() == 0);
}

TEST_CASE("GParserBuilder: an option registered twice throws", "[common][parser-builder]") {
    GParserBuilder gpb;
    int answer = 0;
    bool flag = false;
    gpb.registerFileParameter<int>("answer", answer, 42, VAR_IS_ESSENTIAL);
    CHECK_THROWS_AS(
        gpb.registerFileParameter<int>("answer", answer, 43, VAR_IS_ESSENTIAL),
        GException
    );
    gpb.registerCLFlag("flag", flag, "a flag");
    CHECK_THROWS_AS(gpb.registerCLFlag("flag", flag, "the same flag"), GException);
    CHECK(gpb.numberOfFileOptions() == 1);
    CHECK(gpb.numberOfCLOptions() == 1);
}

// ---------------------------------------------------------------------------
// registerFileParameter (reference form): default value applied when missing.

TEST_CASE(
    "GParserBuilder: writeConfigFile + parseConfigFile round-trip "
    "(missing file → default values written)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("rt_default.json");
    std::filesystem::remove(cfg);

    {
        GParserBuilder gpb;
        int answer = 0;
        double scale = 0.0;
        gpb.registerFileParameter<int>("answer", answer, 42, VAR_IS_ESSENTIAL, "the int");
        gpb.registerFileParameter<double>("scale", scale, 3.14, VAR_IS_ESSENTIAL, "the double");
        REQUIRE(gpb.numberOfFileOptions() == 2);

        // First parse: file is absent, so GParserBuilder writes one with
        // defaults; parsing then returns the defaults.
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
        CHECK(answer == 42);
        CHECK(scale == 3.14);
        REQUIRE(std::filesystem::exists(cfg));
    }

    // Second parse re-reads the generated file. Values should still be the
    // defaults because nothing has changed.
    {
        GParserBuilder gpb;
        int answer = -1;
        double scale = -1.0;
        gpb.registerFileParameter<int>("answer", answer, 0, VAR_IS_ESSENTIAL);
        gpb.registerFileParameter<double>("scale", scale, 0.0, VAR_IS_ESSENTIAL);
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
        CHECK(answer == 42);
        CHECK(scale == 3.14);
    }

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A configuration file is written and read the same whatever global C++ locale the program has set:
// a string stream that takes the global locale would write "1.234.567" and "1234,25", and read
// "3.14" wrong or not at all under a decimal-comma locale.
TEST_CASE(
    "GParserBuilder: config numbers do not follow the global locale",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("rt_locale.json");
    std::filesystem::remove(cfg);
    const Gem::Weft::Testing::GDecimalCommaLocale comma;
    {
        GParserBuilder gpb;
        double scale = 0.0;
        int count = 0;
        gpb.registerFileParameter<double>("scale", scale, 1234.25, VAR_IS_ESSENTIAL);
        gpb.registerFileParameter<int>("count", count, 1234567, VAR_IS_ESSENTIAL);
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    }
    {
        std::string const written = loadTextDataFromFile(cfg);
        CAPTURE(written);
        CHECK_FALSE(written.contains("1,23")); // 1234.25 with a decimal comma, in any notation
        CHECK(written.contains("1234567"));    // no group separators
    }
    {
        GParserBuilder gpb;
        double scale = 0.0;
        int count = 0;
        gpb.registerFileParameter<double>("scale", scale, 0.0, VAR_IS_ESSENTIAL);
        gpb.registerFileParameter<int>("count", count, 0, VAR_IS_ESSENTIAL);
        CHECK_NOTHROW(gpb.parseConfigFile(cfg));
        CHECK(scale == 1234.25);
        CHECK(count == 1234567);
    }
    std::filesystem::remove(cfg);
}

TEST_CASE("GParserBuilder: a list of bool round-trips", "[common][parser-builder]") {
    // Guards against a list of bool that is written as the texts "1" and "0" and refused when it is
    // read. An element of a std::vector<bool> is a proxy object in libc++ also where the vector is
    // const; only a build with libc++ can turn this red.
    auto const cfg = scratchPath("rt_bools.json");
    std::filesystem::remove(cfg);
    std::vector<bool> const defaults{true, false};
    {
        GParserBuilder gpb;
        std::vector<bool> flags;
        gpb.registerFileParameter<bool>("flags", flags, defaults);
        gpb.writeConfigFile(cfg, "");
    }
    auto const entry = Gem::Common::parseJsonFile(cfg).as_object().at("flags").as_object();
    CHECK(entry.at("default") == boost::json::array{true, false});
    GParserBuilder gpb;
    std::vector<bool> flags;
    gpb.registerFileParameter<bool>("flags", flags, defaults);
    CHECK_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(flags == defaults);
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A vector file-parameter with an EMPTY default must emit + round-trip, so that config emission
// (--update_configs) works for any binary registering such a parameter (e.g. GOptimizer's list of
// module paths). An empty default is valid -- it denotes a list that is empty unless the user fills
// it in.

TEST_CASE(
    "GParserBuilder: vector file-parameter with an empty default round-trips",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("rt_empty_vector.json");
    std::filesystem::remove(cfg);

    {
        GParserBuilder gpb;
        std::vector<std::string> paths;
        // Missing file -> GParserBuilder emits it from the (empty) default, then parses it back.
        // The emission must succeed and write an empty array.
        gpb.registerFileParameter<std::string>(
            "paths",
            paths,
            std::vector<std::string>{},
            VAR_IS_SECONDARY,
            "optional paths"
        );
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
        REQUIRE(std::filesystem::exists(cfg));
        CHECK(paths.empty());
    }

    // Re-parse the generated file: the empty list must survive.
    {
        GParserBuilder gpb;
        std::vector<std::string> paths{"stale", "values"};
        gpb.registerFileParameter<std::string>(
            "paths",
            paths,
            std::vector<std::string>{},
            VAR_IS_SECONDARY,
            "optional paths"
        );
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
        CHECK(paths.empty());
    }

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// Call-back form: callback receives the parsed value.

TEST_CASE(
    "GParserBuilder::registerFileParameter (callback form) fires after parse",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("callback.json");
    std::filesystem::remove(cfg);

    int sink = 0;
    GParserBuilder gpb;
    gpb.registerFileParameter<int>(
        "value",
        99,
        [&sink](int v) { sink = v; },
        VAR_IS_ESSENTIAL,
        "via callback"
    );
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(sink == 99);

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// file_at<>: locate a registered parameter by name.

TEST_CASE("GParserBuilder::file_at<T> returns the matching parameter", "[common][parser-builder]") {
    GParserBuilder gpb;
    int sink = 0;
    gpb.registerFileParameter<int>("hit", sink, 5);

    auto *const p = gpb.file_at<GFileParsableI>("hit");
    REQUIRE(p);
    CHECK(p->GParsableI::optionName(0) == "hit");

    auto *const miss = gpb.file_at<GFileParsableI>("nope");
    CHECK_FALSE(miss);
}

// ---------------------------------------------------------------------------
// The cases below parse a missing file: the builder writes its defaults and reads them back. A key
// absent from the file falls back to its default as well, so each case also reads the written file:
// a writer that left out the key of its form would otherwise pass.

namespace {

/** @brief The value written for a key (or for a member of a combined parameter) in a config file */
boost::json::value writtenValue(
    std::filesystem::path const &cfg,
    std::string const &key,
    std::string const &member = ""
) {
    boost::json::value const doc = Gem::Common::parseJsonFile(cfg);
    return member.empty() ? doc.at(key).at("value") : doc.at(key).at(member).at("value");
}

} // namespace

// ---------------------------------------------------------------------------
// numberOfFileOptions grows with each new registration.

TEST_CASE("GParserBuilder: numberOfFileOptions counts registrations", "[common][parser-builder]") {
    GParserBuilder gpb;
    int a = 0;
    int b = 0;
    int c = 0;
    gpb.registerFileParameter<int>("a", a, 1);
    gpb.registerFileParameter<int>("b", b, 2);
    gpb.registerFileParameter<int>("c", c, 3);
    CHECK(gpb.numberOfFileOptions() == 3);
}

// ---------------------------------------------------------------------------
// Comment-arg branch of registerFileParameter (single / reference).

TEST_CASE(
    "GParserBuilder::registerFileParameter (reference + non-empty comment)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("ref_with_comment.json");
    std::filesystem::remove(cfg);

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 11, VAR_IS_ESSENTIAL, "a numeric value");
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(v == 11);
    CHECK(writtenValue(cfg, "v") == boost::json::value(11));
    std::filesystem::remove(cfg);
}

TEST_CASE(
    "GParserBuilder::registerFileParameter (callback + non-empty comment)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("cb_with_comment.json");
    std::filesystem::remove(cfg);

    int sink = 0;
    GParserBuilder gpb;
    gpb.registerFileParameter<int>(
        "v",
        13,
        [&sink](int v) { sink = v; },
        VAR_IS_SECONDARY,
        "comment-text"
    );
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(sink == 13);
    CHECK(writtenValue(cfg, "v") == boost::json::value(13));
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// Two-parameter (combined) form.

TEST_CASE(
    "GParserBuilder::registerFileParameter (two-parameter combined form)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("combined.json");
    std::filesystem::remove(cfg);

    int captured_int = 0;
    double captured_dbl = 0.0;
    GParserBuilder gpb;
    gpb.registerFileGroup<int, double>(
        "combined_label",
        {"alpha", "beta"},
        std::tuple<int, double>{17, 2.5},
        [&](int i, double d) {
            captured_int = i;
            captured_dbl = d;
        },
        VAR_IS_ESSENTIAL
    );
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(captured_int == 17);
    CHECK(captured_dbl == 2.5);
    CHECK(writtenValue(cfg, "combined_label", "alpha") == boost::json::value(17));
    CHECK(writtenValue(cfg, "combined_label", "beta") == boost::json::value(2.5));
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// Vector forms: callback and reference.

TEST_CASE(
    "GParserBuilder::registerFileParameter (vector callback form)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("vec_cb.json");
    std::filesystem::remove(cfg);

    std::vector<int> received;
    std::vector<int> def_val{1, 2, 3};
    GParserBuilder gpb;
    gpb.registerFileParameter<int>(
        "values",
        def_val,
        [&received](std::vector<int> v) { received = std::move(v); },
        VAR_IS_ESSENTIAL,
        "a vector"
    );
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(received == def_val);
    CHECK(writtenValue(cfg, "values") == boost::json::array{1, 2, 3});
    std::filesystem::remove(cfg);
}

TEST_CASE(
    "GParserBuilder::registerFileParameter (vector reference form)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("vec_ref.json");
    std::filesystem::remove(cfg);

    std::vector<double> sink;
    std::vector<double> def_val{1.5, 2.5};
    GParserBuilder gpb;
    gpb.registerFileParameter<double>("vals", sink, def_val, VAR_IS_ESSENTIAL, "doubles");
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(sink == def_val);
    CHECK(writtenValue(cfg, "vals") == boost::json::array{1.5, 2.5});
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// Array forms (callback + reference, with std::array<T,N>).

TEST_CASE(
    "GParserBuilder::registerFileParameter (std::array callback form)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("arr_cb.json");
    std::filesystem::remove(cfg);

    constexpr std::size_t N = 4;
    std::array<int, N> received{};
    std::array<int, N> def_val{10, 20, 30, 40};

    GParserBuilder gpb;
    gpb.registerFileParameter<int, N>(
        "arr",
        def_val,
        [&received](std::array<int, N> v) { received = v; },
        VAR_IS_ESSENTIAL,
        "array via callback"
    );
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(received == def_val);
    CHECK(writtenValue(cfg, "arr") == boost::json::array{10, 20, 30, 40});
    std::filesystem::remove(cfg);
}

TEST_CASE(
    "GParserBuilder::registerFileParameter (std::array reference form)",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("arr_ref.json");
    std::filesystem::remove(cfg);

    constexpr std::size_t N = 3;
    std::array<double, N> sink{};
    std::array<double, N> def_val{1.0, 2.0, 3.0};

    GParserBuilder gpb;
    gpb.registerFileParameter<double, N>("arr", sink, def_val, VAR_IS_ESSENTIAL, "array ref");
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(sink == def_val);
    CHECK(writtenValue(cfg, "arr") == boost::json::array{1.0, 2.0, 3.0});
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// Command-line parameter registration and parsing.

TEST_CASE("GParserBuilder::registerCLParameter + parseCommandLine", "[common][parser-builder]") {
    GParserBuilder gpb;
    int intval = 0;
    double dblval = 0.0;
    gpb.registerCLParameter<int>("intopt", intval, 100, "an integer");
    gpb.registerCLParameter<double>("dblopt", dblval, 0.5, "a double");
    CHECK(gpb.numberOfCLOptions() == 2);

    // parseCommandLine returns GCL_HELP_REQUESTED (true) only when --help is
    // present; success returns GCL_NO_HELP_REQUESTED (false).
    GCommandLine both({"--intopt=42", "--dblopt=7.25"});
    CHECK_FALSE(gpb.parseCommandLine(both.argc(), both.argv(), /*verbose*/ false));

    CHECK(intval == 42);
    CHECK(dblval == 7.25);
}

TEST_CASE(
    "GParserBuilder::registerCLParameter applies defaults when option absent",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int v = -1;
    gpb.registerCLParameter<int>("k", v, 999);
    GCommandLine none({});
    CHECK_FALSE(gpb.parseCommandLine(none.argc(), none.argv(), false));
    CHECK(v == 999);
}

TEST_CASE(
    "GParserBuilder::parseCommandLine: --help returns GCL_HELP_REQUESTED",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int v = 0;
    gpb.registerCLParameter<int>("k", v, 1);

    GCommandLine help({"--help"});
    CHECK(gpb.parseCommandLine(help.argc(), help.argv(), false));
}

TEST_CASE(
    "GParserBuilder: the help text shows the values of path options",
    "[common][parser-builder]"
) {
    // A path is a range of paths, and the one element of a path of one name is that path itself:
    // guards against the text of a path value recursing without end
    using std::filesystem::path;
    GParserBuilder gpb;
    std::optional<path> log_directory;
    gpb.registerCLParameter<path>("log_directory", log_directory, "where logs go", path("logs"));
    std::vector<path> inputs;
    gpb.registerCLRepeatableParameter<path>(
        "input",
        inputs,
        "the input files",
        {path("first.txt"), path("second.txt")}
    );
    path output;
    gpb.registerCLParameter<path>(
        "output",
        path("result.txt"),
        [&output](path given) { output = std::move(given); },
        "the output file"
    );

    std::string help;
    {
        GCapturedStream const capture(std::cout);
        GCommandLine argv({"--help"});
        CHECK(gpb.parseCommandLine(argv.argc(), argv.argv()) == GCL_HELP_REQUESTED);
        help = capture.text();
    }
    CHECK_THAT(help, ContainsSubstring("(=logs)"));
    CHECK_THAT(help, ContainsSubstring("(=first.txt second.txt)"));
    CHECK_THAT(help, ContainsSubstring("(=result.txt)"));
}

// ---------------------------------------------------------------------------
// resetFileParameterDefaults (single + vector + array shapes).

TEST_CASE("GParserBuilder::resetFileParameterDefaults (single value)", "[common][parser-builder]") {
    auto const cfg = scratchPath("reset_single.json");
    std::filesystem::remove(cfg);

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("k", v, 1);
    gpb.resetFileParameterDefaults<int>("k", 77);

    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(v == 77);
    CHECK(writtenValue(cfg, "k") == boost::json::value(77));
    std::filesystem::remove(cfg);
}

TEST_CASE("GParserBuilder::resetFileParameterDefaults (vector value)", "[common][parser-builder]") {
    auto const cfg = scratchPath("reset_vec.json");
    std::filesystem::remove(cfg);

    GParserBuilder gpb;
    std::vector<int> sink;
    gpb.registerFileParameter<int>("vs", sink, std::vector<int>{1, 2});
    gpb.resetFileParameterDefaults<int>("vs", std::vector<int>{10, 20, 30});

    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(sink == std::vector<int>{10, 20, 30});
    CHECK(writtenValue(cfg, "vs") == boost::json::array{10, 20, 30});
    std::filesystem::remove(cfg);
}

TEST_CASE("GParserBuilder::resetFileParameterDefaults (array value)", "[common][parser-builder]") {
    auto const cfg = scratchPath("reset_arr.json");
    std::filesystem::remove(cfg);

    constexpr std::size_t N = 2;
    GParserBuilder gpb;
    std::array<int, N> sink{};
    gpb.registerFileParameter<int, N>("ar", sink, std::array<int, N>{1, 1});
    gpb.resetFileParameterDefaults<int, N>("ar", std::array<int, N>{42, 43});

    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(sink == std::array<int, N>{42, 43});
    CHECK(writtenValue(cfg, "ar") == boost::json::array{42, 43});
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// resetFileParameterDefaults: missing key throws.

TEST_CASE(
    "GParserBuilder::resetFileParameterDefaults: missing option throws",
    "[common][parser-builder]"
) {
    // The message names the option and the kind of parameter that was looked for
    GParserBuilder gpb;
    CHECK_THROWS_WITH(
        gpb.resetFileParameterDefaults<int>("nope", 1),
        ContainsSubstring(R"(no file parameter "nope" of a single value)")
    );
    CHECK_THROWS_WITH(
        gpb.resetFileParameterDefaults<int>("nope", std::vector<int>{1}),
        ContainsSubstring(R"(no vector file parameter "nope")")
    );
    // A parameter of another kind or type under the name is not taken for the one asked for
    int k = 0;
    gpb.registerFileParameter<int>("k", k, 1);
    CHECK_THROWS_WITH(
        gpb.resetFileParameterDefaults<double>("k", 1.5),
        ContainsSubstring(R"(no file parameter "k")")
    );
}

// ---------------------------------------------------------------------------
// writeConfigFile

TEST_CASE("GParserBuilder::writeConfigFile produces a parseable JSON", "[common][parser-builder]") {
    auto const cfg = scratchPath("write_only.json");
    std::filesystem::remove(cfg);

    {
        GParserBuilder gpb;
        int a = 0;
        double b = 0.0;
        gpb.registerFileParameter<int>("a", a, 1, VAR_IS_ESSENTIAL, "alpha");
        gpb.registerFileParameter<double>("b", b, 2.5, VAR_IS_ESSENTIAL, "beta");
        gpb.writeConfigFile(cfg, "test-header", /*pretty*/ true);
    }
    REQUIRE(std::filesystem::exists(cfg));

    // Reading the file back into a fresh builder should yield the same values.
    GParserBuilder gpb2;
    int a = 0;
    double b = 0.0;
    gpb2.registerFileParameter<int>("a", a, 99);
    gpb2.registerFileParameter<double>("b", b, 0.0);
    REQUIRE_NOTHROW(gpb2.parseConfigFile(cfg));
    CHECK(a == 1);
    CHECK(b == 2.5);
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// writeConfigFile: error branches

TEST_CASE(
    "GParserBuilder::writeConfigFile throws when target is an existing directory",
    "[common][parser-builder]"
) {
    // The scratch helper guarantees this directory exists.
    auto const dir = Gem::Common::Testing::processScratchPath("gem_parserbuilder_tests");
    std::filesystem::create_directories(dir);

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 1);
    CHECK_THROWS_AS(gpb.writeConfigFile(dir), GException);
}

TEST_CASE(
    "GParserBuilder::writeConfigFile throws when target file already exists",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("already_exists.json");
    {
        std::ofstream ofs(cfg);
        ofs << "{}";
    }
    REQUIRE(std::filesystem::exists(cfg));

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 1);
    CHECK_THROWS_WITH(
        gpb.writeConfigFile(cfg),
        ContainsSubstring("does not overwrite a file") && ContainsSubstring("updateConfigFile()")
    );
    std::filesystem::remove(cfg);
}

TEST_CASE(
    "GParserBuilder::writeConfigFile creates a missing parent directory",
    "[common][parser-builder]"
) {
    // A missing parent directory is created for the user (with a logged note) rather than treated
    // as an error -- this is what lets a fresh ./config directory come into being on first run.
    auto const missing_dir = Gem::Common::Testing::processScratchPath("gpb_no_such_parent_dir_xyz");
    std::filesystem::remove_all(missing_dir);
    auto const cfg = missing_dir / "file.json";

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 1);
    CHECK_NOTHROW(gpb.writeConfigFile(cfg));
    CHECK(std::filesystem::is_directory(missing_dir));
    CHECK(std::filesystem::exists(cfg));

    std::filesystem::remove_all(missing_dir);
}

TEST_CASE(
    "GParserBuilder::writeConfigFile throws when the parent path is not a directory",
    "[common][parser-builder]"
) {
    // If the intended parent path already exists but is a regular file, it cannot be turned into a
    // configuration directory -- that is a genuine error.
    auto const not_a_dir = Gem::Common::Testing::processScratchPath("gpb_parent_is_a_file_xyz");
    std::filesystem::remove_all(not_a_dir);
    {
        std::ofstream ofs(not_a_dir);
        ofs << "x";
    }
    REQUIRE(std::filesystem::is_regular_file(not_a_dir));
    auto const cfg = not_a_dir / "file.json";

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 1);
    CHECK_THROWS_WITH(
        gpb.writeConfigFile(cfg),
        ContainsSubstring(not_a_dir.string() + " is not a directory")
    );

    std::filesystem::remove(not_a_dir);
}

TEST_CASE(
    "GParserBuilder::writeConfigFile throws for a non-.json extension",
    "[common][parser-builder]"
) {
    auto const base = Gem::Common::Testing::processScratchPath("gem_parserbuilder_tests");
    std::filesystem::create_directories(base);
    auto const cfg = base / "config_bad_ext.txt";
    std::filesystem::remove(cfg);

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 1);
    CHECK_THROWS_AS(gpb.writeConfigFile(cfg), GException);
}

TEST_CASE(
    "GParserBuilder::writeConfigFile without options leaves no file behind",
    "[common][parser-builder]"
) {
    // The document is built before the file is opened, so the refusal of an empty option set leaves
    // no empty file that the next parseConfigFile() would fail to parse.
    auto const cfg = scratchPath("write_no_options.json");
    std::filesystem::remove(cfg);

    GParserBuilder gpb;
    CHECK_THROWS_WITH(
        gpb.writeConfigFile(cfg),
        ContainsSubstring("No file parameters are registered")
    );
    CHECK_FALSE(std::filesystem::exists(cfg));
    CHECK_THROWS_AS(gpb.parseConfigFile(cfg), GException);
    CHECK_FALSE(std::filesystem::exists(cfg));
}

TEST_CASE(
    "GParserBuilder::writeConfigFile with writeAll=false omits secondary parameters",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("write_not_all.json");
    std::filesystem::remove(cfg);

    {
        GParserBuilder gpb;
        int e = 0;
        int s = 0;
        gpb.registerFileParameter<int>("essential_p", e, 42, VAR_IS_ESSENTIAL, "essential");
        gpb.registerFileParameter<int>("secondary_p", s, 99, VAR_IS_SECONDARY, "secondary");
        gpb.writeConfigFile(cfg, "", false); // writeAll=false skips secondary
    }

    // Re-parse: essential should be 42; secondary key absent → default stays 0
    GParserBuilder gpb2;
    int e2 = 0;
    int s2 = 0;
    gpb2.registerFileParameter<int>("essential_p", e2, 0);
    gpb2.registerFileParameter<int>("secondary_p", s2, 0);
    REQUIRE_NOTHROW(gpb2.parseConfigFile(cfg));
    CHECK(e2 == 42);
    CHECK(s2 == 0);
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// parseConfigFile: error branches

TEST_CASE(
    "GParserBuilder::parseConfigFile throws when path is an existing directory",
    "[common][parser-builder]"
) {
    // Any existing directory makes is_regular_file() return false -> parseConfigFile throws
    // (a return value of false could be ignored by a caller, which would run on its defaults).
    auto const dir = Gem::Common::Testing::processScratchPath("gem_parserbuilder_tests");
    std::filesystem::create_directories(dir);

    GParserBuilder gpb;
    int v = 0;
    gpb.registerFileParameter<int>("v", v, 1);
    CHECK_THROWS_AS(gpb.parseConfigFile(dir), GException);
}

// ---------------------------------------------------------------------------
// parseCommandLine: verbose=true branch

TEST_CASE(
    "GParserBuilder::parseCommandLine with verbose=true produces no exception",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int v = 0;
    gpb.registerCLParameter<int>("k", v, 7);
    GCommandLine none({});
    CHECK_FALSE(gpb.parseCommandLine(none.argc(), none.argv(), /*verbose*/ true));
    CHECK(v == 7);
}

// ---------------------------------------------------------------------------
// resetFileParameterDefaults: missing-key error for combined and array forms

TEST_CASE(
    "GParserBuilder::resetFileParameterDefaults (combined form): missing option throws",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    CHECK_THROWS_WITH(
        (gpb.resetFileGroupDefaults("nope", std::tuple<int, double>{1, 2.0})),
        ContainsSubstring(R"(no group whose first parameter is "nope")")
    );
}

TEST_CASE(
    "GParserBuilder::resetFileParameterDefaults (array form): missing option throws",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    CHECK_THROWS_WITH(
        (gpb.resetFileParameterDefaults<int, 2>("nope", std::array<int, 2>{1, 2})),
        ContainsSubstring(R"(no array file parameter "nope" of 2 values)")
    );
}

// ---------------------------------------------------------------------------
// updateConfigFile: the update-in-place contract (drop stale keys, preserve
// existing values, add newly-registered keys with defaults).

TEST_CASE(
    "GParserBuilder::updateConfigFile drops stale keys and keeps values while defaulting new keys",
    "[common][parser-builder]"
) {
    namespace Json = boost::json;
    auto const cfg = scratchPath("update_inplace.json");
    std::filesystem::remove(cfg);

    // Write a v1 config by hand: a CUSTOMIZED "answer" value (13, not the default 42), a normal
    // "scale", and a "stale_key" that the v2 schema below no longer registers.
    {
        Json::object t;
        t["answer"] = Json::object{{"default", 42}, {"value", 13}}; // customized on disk
        t["scale"] = Json::object{{"default", 3.14}, {"value", 3.14}};
        t["stale_key"] = Json::object{{"default", 999}, {"value", 999}};
        Gem::Common::writeJsonFile(cfg, Json::value(std::move(t)));
    }

    // v2 schema: {answer, scale, fresh} -- "stale_key" gone, "fresh" new.
    GParserBuilder gpb;
    int answer = 0;
    double scale = 0.0;
    int fresh = 0;
    gpb.registerFileParameter<int>("answer", answer, 42, VAR_IS_ESSENTIAL, "the int");
    gpb.registerFileParameter<double>("scale", scale, 3.14, VAR_IS_ESSENTIAL, "the double");
    gpb.registerFileParameter<int>("fresh", fresh, 7, VAR_IS_ESSENTIAL, "new in v2");

    REQUIRE_NOTHROW(gpb.updateConfigFile(cfg));

    // Applied (in-memory) values: existing preserved, new defaulted.
    CHECK(answer == 13); // preserved from disk (not reset to the 42 default)
    CHECK(scale == 3.14);
    CHECK(fresh == 7); // absent from v1 -> registered default

    // On-disk shape after the rewrite. Arithmetic scalars are stored as native JSON numbers.
    const Json::value after = Gem::Common::parseJsonFile(cfg);
    REQUIRE(after.is_object());
    const Json::object &ao = after.get_object();
    CHECK(ao.at("answer").at("value").to_number<int>() == 13); // value preserved on disk
    CHECK(ao.at("scale").at("value").to_number<double>() == 3.14);
    CHECK(ao.at("fresh").at("value").to_number<int>() == 7); // new key present, defaulted
    CHECK_FALSE(ao.contains("stale_key"));                   // stale key dropped
    CHECK(ao.contains("header"));                            // canonical header written

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A config that lacks a registered vector parameter keeps that parameter's defaults instead of
// throwing, so that update-in-place works when a NEW vector parameter is added to the schema.

TEST_CASE(
    "GParserBuilder: a config missing a registered vector parameter keeps its defaults",
    "[common][parser-builder]"
) {
    namespace Json = boost::json;
    auto const cfg = scratchPath("vec_newkey.json");
    std::filesystem::remove(cfg);

    // A config with a scalar but WITHOUT the vector key "vints".
    {
        Json::object t;
        t["other"] = Json::object{{"default", 5}, {"value", 5}};
        Gem::Common::writeJsonFile(cfg, Json::value(std::move(t)));
    }

    GParserBuilder gpb;
    int other = 0;
    std::vector<int> vints;
    gpb.registerFileParameter<int>("other", other, 5, VAR_IS_ESSENTIAL, "scalar");
    gpb.registerFileParameter<int>(
        "vints",
        vints,
        std::vector<int>{10, 20, 30},
        VAR_IS_ESSENTIAL,
        "a vector"
    );

    // A missing vector key does not abort the parse; it keeps the registered defaults.
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(other == 5);
    CHECK(vints == std::vector<int>{10, 20, 30}); // the registered defaults survive

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A vector parameter is a JSON array in the file, and every element of it is read back.

TEST_CASE(
    "GParserBuilder: a multi-element vector is read back from a JSON array with all its elements",
    "[common][parser-builder]"
) {
    namespace Json = boost::json;
    auto const cfg = scratchPath("vec_roundtrip.json");
    std::filesystem::remove(cfg);

    // Hand-write a config whose vector "value" is a 4-element JSON array of non-default values.
    {
        Json::object t;
        t["vec"] =
            Json::object{{"default", Json::array{1, 1, 1, 1}}, {"value", Json::array{7, 8, 9, 10}}};
        Gem::Common::writeJsonFile(cfg, Json::value(std::move(t)));
    }

    // Reading it back restores every element.
    GParserBuilder reader;
    std::vector<int> vec_in;
    reader.registerFileParameter<int>(
        "vec",
        vec_in,
        std::vector<int>{1, 1, 1, 1},
        VAR_IS_ESSENTIAL,
        "a vector"
    );
    REQUIRE_NOTHROW(reader.parseConfigFile(cfg));
    CHECK(vec_in == std::vector<int>{7, 8, 9, 10});

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// Native scalar typing: arithmetic types and booleans are written as native JSON
// numbers / bools (not quoted strings); a number or a boolean in quotes is refused.

TEST_CASE(
    "GParserBuilder: arithmetic and bool scalars write as native JSON and a string in their place "
    "is refused",
    "[common][parser-builder][regression]"
) {
    namespace Json = boost::json;
    auto cfg = scratchPath("native_scalars.json");
    std::filesystem::remove(cfg);

    // parseConfigFile on a non-existent file creates it from the registered defaults.
    {
        GParserBuilder gpb;
        int i = 20;
        double d = 3.5;
        bool b = true;
        std::string s = "hello";
        gpb.registerFileParameter<int>("i", i, 20, VAR_IS_ESSENTIAL, "an int");
        gpb.registerFileParameter<double>("d", d, 3.5, VAR_IS_ESSENTIAL, "a double");
        gpb.registerFileParameter<bool>("b", b, true, VAR_IS_ESSENTIAL, "a bool");
        gpb.registerFileParameter<std::string>(
            "s",
            s,
            std::string("hi"),
            VAR_IS_ESSENTIAL,
            "a string"
        );
        SortOrder order = SortOrder::HIGHER_IS_BETTER;
        gpb.registerFileParameter<SortOrder>("o", order, SortOrder::HIGHER_IS_BETTER);
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    }

    const Json::value doc = Gem::Common::parseJsonFile(cfg);
    REQUIRE(doc.is_object());
    const Json::object &o = doc.get_object();
    CHECK(o.at("i").at("value").is_int64()); // native number, not "20"
    CHECK(o.at("i").at("value").to_number<int>() == 20);
    CHECK(o.at("d").at("value").is_double()); // native number
    CHECK(o.at("b").at("value").is_bool());   // native bool, not "true"
    CHECK(o.at("b").at("value").as_bool());
    CHECK(o.at("s").at("value").is_string());                        // strings stay strings
    CHECK(o.at("o").at("value") == Json::value("HIGHER_IS_BETTER")); // an enumeration: its name
    CHECK(o.at("o").as_object().contains("names"));                  // and the names it takes
    CHECK_FALSE(o.at("i").as_object().contains("names"));            // a number has no names

    // The native form reads back; a number or a boolean in quotes is refused, naming the key and
    // what the value must be.
    auto const write = [&cfg](Json::value const &i, Json::value const &d, Json::value const &b) {
        Json::object t;
        t["i"] = Json::object{{"value", i}};
        t["d"] = Json::object{{"value", d}};
        t["b"] = Json::object{{"value", b}};
        t["s"] = Json::object{{"value", "world"}};
        std::filesystem::remove(cfg);
        Gem::Common::writeJsonFile(cfg, Json::value(std::move(t)));
    };
    GParserBuilder reader;
    int i2 = 0;
    double d2 = 0.0;
    bool b2 = true;
    std::string s2;
    reader.registerFileParameter<int>("i", i2, 20, VAR_IS_ESSENTIAL, "an int");
    reader.registerFileParameter<double>("d", d2, 3.5, VAR_IS_ESSENTIAL, "a double");
    reader.registerFileParameter<bool>("b", b2, true, VAR_IS_ESSENTIAL, "a bool");
    reader.registerFileParameter<std::string>(
        "s",
        s2,
        std::string("hi"),
        VAR_IS_ESSENTIAL,
        "a string"
    );
    write(Json::value("33"), Json::value(9.5), Json::value(false));
    CHECK_THROWS_WITH(
        reader.parseConfigFile(cfg),
        ContainsSubstring(R"("i" has the string "33", which is not an integer: a number is)")
    );
    write(Json::value(33), Json::value("9.5"), Json::value(false));
    CHECK_THROWS_WITH(
        reader.parseConfigFile(cfg),
        ContainsSubstring(R"("d" has the string "9.5")")
    );
    write(Json::value(33), Json::value(9.5), Json::value("false"));
    CHECK_THROWS_WITH(
        reader.parseConfigFile(cfg),
        ContainsSubstring(R"("b" has the string "false", which is not a boolean)") &&
            ContainsSubstring("a boolean is written without quotes")
    );

    write(Json::value(33), Json::value(9.5), Json::value(false));
    REQUIRE_NOTHROW(reader.parseConfigFile(cfg));
    CHECK(i2 == 33);
    CHECK(d2 == 9.5);
    CHECK_FALSE(b2);
    CHECK(s2 == "world");

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A std::uint8_t parameter (e.g. GEvolutionaryAlgorithm's step_control)
// must round-trip by VALUE. Because (u)int8_t aliases a character type, a naive stream
// conversion of "1" reads the character '1' (49) rather than the number 1; the scalar
// helpers widen it so the numeric value survives.

TEST_CASE(
    "GParserBuilder: a uint8_t scalar round-trips by value and not as a character",
    "[common][parser-builder][regression]"
) {
    namespace Json = boost::json;
    auto const cfg = scratchPath("uint8_roundtrip.json");
    std::filesystem::remove(cfg);

    // A freshly created config stores the uint8_t value 1 as the NUMBER 1 (not 49).
    {
        GParserBuilder gpb;
        std::uint8_t code = 1;
        gpb.registerFileParameter<std::uint8_t>(
            "code",
            code,
            static_cast<std::uint8_t>(1),
            VAR_IS_ESSENTIAL,
            "8-bit code"
        );
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    }
    {
        const Json::value doc = Gem::Common::parseJsonFile(cfg);
        const Json::object &o = doc.get_object();
        CHECK(o.at("code").at("value").to_number<int>() == 1); // the number 1, not 49
        CHECK(o.at("code").at("default").to_number<int>() == 1);
    }
    {
        GParserBuilder reader;
        std::uint8_t code = 0;
        reader.registerFileParameter<std::uint8_t>(
            "code",
            code,
            static_cast<std::uint8_t>(0),
            VAR_IS_ESSENTIAL,
            "8-bit code"
        );
        REQUIRE_NOTHROW(reader.parseConfigFile(cfg));
        CHECK(int(code) == 1);
    }

    // A number in quotes ("1") is refused, as for every number.
    {
        Json::object t;
        t["code"] = Json::object{{"default", "1"}, {"value", "1"}};
        std::filesystem::remove(cfg);
        Gem::Common::writeJsonFile(cfg, Json::value(std::move(t)));
        GParserBuilder reader;
        std::uint8_t code = 0;
        reader.registerFileParameter<std::uint8_t>(
            "code",
            code,
            static_cast<std::uint8_t>(0),
            VAR_IS_ESSENTIAL,
            "8-bit code"
        );
        CHECK_THROWS_WITH(
            reader.parseConfigFile(cfg),
            ContainsSubstring(R"("code" has the string "1")")
        );
        CHECK(int(code) == 0);
    }

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// setEmitTimestamp: the header's creation-timestamp line can be suppressed for byte-stable,
// version-controlled output (the config-reference tree). Regression guard for that flag.

TEST_CASE(
    "GParserBuilder::setEmitTimestamp toggles the header creation timestamp",
    "[common][parser-builder]"
) {
    auto const with_ts = scratchPath("ts_on.json");
    auto const without_ts = scratchPath("ts_off.json");
    std::filesystem::remove(with_ts);
    std::filesystem::remove(without_ts);

    auto const header_lines = [](std::filesystem::path const &p) {
        return Gem::Common::parseJsonFile(p)
            .as_object()
            .at("header")
            .as_object()
            .at("comment")
            .as_array()
            .size();
    };

    // The flag is a process-global; it defaults to on.
    REQUIRE(GParserBuilder::emitTimestamp());
    {
        GParserBuilder gpb;
        int v = 0;
        gpb.registerFileParameter<int>("v", v, 1, VAR_IS_ESSENTIAL, "a value");
        gpb.writeConfigFile(with_ts, "created", true);
    }

    GParserBuilder::setEmitTimestamp(false);
    CHECK_FALSE(GParserBuilder::emitTimestamp());
    {
        GParserBuilder gpb;
        int v = 0;
        gpb.registerFileParameter<int>("v", v, 1, VAR_IS_ESSENTIAL, "a value");
        gpb.writeConfigFile(without_ts, "created", true);
    }
    GParserBuilder::resetProcessSettings(); // restore the defaults before any assertion can throw

    // With the timestamp on the header has exactly one extra comment line (the creation time).
    CHECK(header_lines(with_ts) == header_lines(without_ts) + 1);

    std::filesystem::remove(with_ts);
    std::filesystem::remove(without_ts);
}

// ---------------------------------------------------------------------------
// The comment lines of a written file give back the description and the header when joined with
// spaces: a newline is the only line break, a ';' is punctuation and stays inside its line. Guards
// against the ';' being dropped or breaking the line, which tore "A threshold; the run stops" apart.

TEST_CASE(
    "GParserBuilder::writeConfigFile keeps the semicolons of a description and of the header",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("comment_semicolons.json");
    std::filesystem::remove(cfg);

    std::string const description =
        "A threshold; the run stops once the best fitness equals it or is better.\n"
        "null means: no threshold";
    std::string const header = "First header line; second header line";
    {
        GParserBuilder gpb;
        double threshold = 0.;
        gpb.registerFileParameter<double>(
            "threshold",
            threshold,
            0.,
            VAR_IS_ESSENTIAL,
            description
        );
        GParserBuilder::setEmitTimestamp(false);
        gpb.writeConfigFile(cfg, header, true);
        GParserBuilder::resetProcessSettings();
    }

    auto const root = Gem::Common::parseJsonFile(cfg).as_object();
    auto const joined = [&root](std::string const &key) {
        std::string text;
        for(auto const &line : root.at(key).as_object().at("comment").as_array()) {
            text += (text.empty() ? "" : " ") + std::string(line.as_string());
        }
        return text;
    };

    CHECK(
        joined("threshold") ==
        "A threshold; the run stops once the best fitness equals it or is better. "
        "null means: no threshold"
    );
    CHECK(root.at("threshold").as_object().at("comment").as_array().size() == 2);
    CHECK(joined("header") == header);
    CHECK(root.at("header").as_object().at("comment").as_array().size() == 1);

    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// resetProcessSettings(): the four process-wide switches return to their defaults.

TEST_CASE(
    "GParserBuilder::resetProcessSettings restores the defaults of the process-wide switches",
    "[common][parser-builder]"
) {
    GParserBuilder::resetProcessSettings();
    CHECK_FALSE(GParserBuilder::updateInPlace());
    CHECK(GParserBuilder::emitTimestamp());
    CHECK(GParserBuilder::checkUnknownKeys());
    CHECK(GParserBuilder::unknownKeyIsError());

    GParserBuilder::setUpdateInPlace(true);
    GParserBuilder::setEmitTimestamp(false);
    GParserBuilder::setCheckUnknownKeys(false);
    GParserBuilder::setUnknownKeyIsError(false);
    const bool all_set = GParserBuilder::updateInPlace() && not GParserBuilder::emitTimestamp() &&
                         not GParserBuilder::checkUnknownKeys() &&
                         not GParserBuilder::unknownKeyIsError();

    GParserBuilder::resetProcessSettings();
    CHECK(all_set);
    CHECK_FALSE(GParserBuilder::updateInPlace());
    CHECK(GParserBuilder::emitTimestamp());
    CHECK(GParserBuilder::checkUnknownKeys());
    CHECK(GParserBuilder::unknownKeyIsError());
}

// ---------------------------------------------------------------------------
// A comment-less registration keeps the caller's is_essential choice: a comment-less SECONDARY
// parameter is not promoted to essential (as the comment-less node constructor, which hardcodes
// VAR_IS_ESSENTIAL, would do) and does not leak into essential-only config files.

TEST_CASE(
    "GParserBuilder: comment-less registration honors is_essential",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;

    int essential_v = 0;
    int secondary_v = 0;
    gpb.registerFileParameter<int>("essential_option", essential_v, 1, VAR_IS_ESSENTIAL);
    gpb.registerFileParameter<int>("secondary_option", secondary_v, 2, VAR_IS_SECONDARY);

    // The registered proxies must carry the requested essentiality ...
    CHECK(gpb.file_at<GFileParsableI>("essential_option")->isEssential());
    CHECK_FALSE(gpb.file_at<GFileParsableI>("secondary_option")->isEssential());

    // ... and an essential-only config write must omit the secondary parameter.
    const auto path = scratchPath("essential_only.json");
    gpb.writeConfigFile(path, "essential-only test", /*write_all=*/false);

    const std::string text = loadTextDataFromFile(path);
    CHECK(text.contains("essential_option"));
    CHECK(not text.contains("secondary_option"));

    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// A known key whose entry is not an object with a "value" (a flat "enabled": false) is
// refused, naming the key and the form it needs, for every parameter kind; skipped without a word,
// the registered default would apply while the file says otherwise. An absent key still keeps its
// default.

namespace {

// One parameter of each kind (single, combined, vector, array), loaded from a JSON text.
struct OneOfEachKind {
    bool flag = true;
    int alpha = 0;
    double beta = 0.;
    std::vector<int> list;
    std::array<int, 2> pair{};
    GParserBuilder gpb;

    OneOfEachKind() {
        gpb.registerFileParameter<bool>("flag", flag, true);
        gpb.registerFileGroup<int, double>(
            "group",
            {"alpha", "beta"},
            std::tuple<int, double>{1, 2.5},
            [this](int a, double b) {
                alpha = a;
                beta = b;
            }
        );
        gpb.registerFileParameter<int>("list", list, std::vector<int>{1, 2});
        gpb.registerFileParameter<int, 2>("pair", pair, std::array<int, 2>{3, 4});
    }

    void load(std::string const &text) {
        gpb.loadFromDocument(boost::json::parse(text));
    }
};

} // namespace

TEST_CASE(
    "GParserBuilder: a known key of the wrong form is refused with its key and form named",
    "[common][parser-builder]"
) {
    using Catch::Matchers::ContainsSubstring;
    OneOfEachKind k;

    SECTION("the object form is read; an absent key keeps its default") {
        k.load(R"({ "flag": { "value": false }, "group": { "alpha": { "value": 7 } },
                    "list": { "value": [5, 6, 7] } })");
        CHECK_FALSE(k.flag);
        CHECK(k.alpha == 7);
        CHECK(k.beta == 2.5);
        CHECK(k.list == std::vector<int>{5, 6, 7});
        CHECK(k.pair == std::array<int, 2>{3, 4});
    }

    SECTION("a single parameter") {
        CHECK_THROWS_WITH(
            k.load(R"({ "flag": false })"),
            ContainsSubstring(R"("flag" has the wrong form: false)") &&
                ContainsSubstring(R"(e.g. "flag": { "value": ... })")
        );
        CHECK_THROWS_WITH(
            k.load(R"({ "flag": { "default": false } })"),
            ContainsSubstring(R"("flag")")
        );
        CHECK_THROWS_WITH(
            k.load(R"({ "flag": { "value": [false] } })"),
            ContainsSubstring(R"("flag")")
        );
        CHECK(k.flag);
    }

    SECTION("a combined parameter") {
        CHECK_THROWS_WITH(
            k.load(R"({ "group": 7 })"),
            ContainsSubstring(R"("group" has the wrong form)")
        );
        CHECK_THROWS_WITH(
            k.load(R"({ "group": { "alpha": 7 } })"),
            ContainsSubstring(R"("group/alpha" has the wrong form)")
        );
        CHECK(k.alpha == 0);
    }

    SECTION("a vector parameter") {
        CHECK_THROWS_WITH(
            k.load(R"({ "list": [5, 6] })"),
            ContainsSubstring(R"("list" has the wrong form)") &&
                ContainsSubstring(R"(e.g. "list": { "value": [ ... ] })")
        );
        CHECK_THROWS_WITH(k.load(R"({ "list": { "value": 5 } })"), ContainsSubstring(R"("list")"));
        CHECK(k.list.empty());
    }

    SECTION("an array parameter") {
        CHECK_THROWS_WITH(
            k.load(R"({ "pair": [5, 6] })"),
            ContainsSubstring(R"("pair" has the wrong form)")
        );
        CHECK(k.pair == std::array<int, 2>{});
    }
}

// ---------------------------------------------------------------------------
// An array parameter refuses a list of any other length than the array's, naming the key and both
// lengths: neither is the surplus of a longer list dropped, nor do the missing values of a shorter
// one keep their defaults.

TEST_CASE(
    "GParserBuilder: an array parameter refuses a list of the wrong length",
    "[common][parser-builder][regression]"
) {
    GParserBuilder gpb;
    std::array<int, 3> triple{};
    gpb.registerFileParameter<int, 3>("triple", triple, std::array<int, 3>{1, 2, 3});
    auto const load = [&gpb](std::string const &text) {
        gpb.loadFromDocument(boost::json::parse(text));
    };

    CHECK_THROWS_WITH(
        load(R"({ "triple": { "value": [4, 5, 6, 7] } })"),
        ContainsSubstring(R"("triple" has the wrong form: [4,5,6,7])") &&
            ContainsSubstring("exactly 3 values, not 4")
    );
    CHECK_THROWS_WITH(
        load(R"({ "triple": { "value": [4, 5] } })"),
        ContainsSubstring(R"("triple")") && ContainsSubstring("exactly 3 values, not 2")
    );
    CHECK(triple == std::array<int, 3>{});

    load(R"({ "triple": { "value": [4, 5, 6] } })");
    CHECK(triple == std::array<int, 3>{4, 5, 6});
}

// ---------------------------------------------------------------------------
// A registration is refused if any key it writes is taken, not only its first option name: a
// combined parameter writes its group under its label, so two combined parameters with one label
// -- or a parameter named like a label, or "header" -- would write the same key of the file, and
// the later one would replace the earlier one.

TEST_CASE(
    "GParserBuilder: a registration whose configuration-file key is taken is refused",
    "[common][parser-builder][regression]"
) {
    GParserBuilder gpb;
    auto const ignore = [](int, int) { /* nothing */ };
    gpb.registerFileGroup<int, int>("group", {"a", "b"}, std::tuple<int, int>{1, 2}, ignore);

    CHECK_THROWS_WITH(
        (gpb.registerFileGroup<int, int>("group", {"c", "d"}, std::tuple<int, int>{3, 4}, ignore)),
        ContainsSubstring(R"(The configuration-file key "group" is already taken)")
    );
    int single = 0;
    CHECK_THROWS_WITH(
        gpb.registerFileParameter<int>("group", single, 5),
        ContainsSubstring(R"("group" is already taken)")
    );
    gpb.registerFileParameter<int>("single", single, 5);
    CHECK_THROWS_WITH(
        (gpb.registerFileGroup<int, int>("single", {"e", "f"}, std::tuple<int, int>{3, 4}, ignore)),
        ContainsSubstring(R"("single" is already taken)")
    );
    std::vector<int> list;
    CHECK_THROWS_WITH(
        gpb.registerFileParameter<int>("header", list, std::vector<int>{1}),
        ContainsSubstring(R"("header" is already taken by the header of the file)")
    );
    CHECK_THROWS_WITH(
        (gpb.registerFileGroup<int, int>("other", {"g", "g"}, std::tuple<int, int>{3, 4}, ignore)),
        ContainsSubstring(R"(two parameters named "g")")
    );
    CHECK(gpb.numberOfFileOptions() == 2);

    // What was registered is written once each, under its own key
    auto const cfg = scratchPath("taken_keys.json");
    std::filesystem::remove(cfg);
    gpb.writeConfigFile(cfg);
    boost::json::value const doc = Gem::Common::parseJsonFile(cfg);
    CHECK(doc.at("group").at("a").at("value").to_number<int>() == 1);
    CHECK(doc.at("single").at("value").to_number<int>() == 5);
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// parseConfigFile() throws on an error, naming the file and the cause: a file that cannot be
// applied must not leave the defaults in force without a word (callers ignore a returned flag, a
// direct readConfigFile() of an optimization algorithm among them).

TEST_CASE(
    "GParserBuilder::parseConfigFile throws on a file it cannot apply and names file and key",
    "[common][parser-builder]"
) {
    using Catch::Matchers::ContainsSubstring;
    auto const cfg = scratchPath("flat_entry.json");
    {
        std::ofstream out(cfg);
        out << R"({ "enabled": false })" << '\n';
    }

    GParserBuilder gpb;
    bool enabled = true;
    gpb.registerFileParameter<bool>("enabled", enabled, true);
    CHECK_THROWS_WITH(
        gpb.parseConfigFile(cfg),
        ContainsSubstring(cfg.string()) && ContainsSubstring(R"("enabled" has the wrong form)")
    );
    CHECK_THROWS_AS(gpb.updateConfigFile(cfg), GException);
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A boolean that is not true or false, or a number that does not read as its type ("2.5" for an
// integer, "two"), is refused, naming the key, instead of being read as false, read as far as it
// goes or left indeterminate; so is a valid value in quotes.

TEST_CASE(
    "GParserBuilder: a value that does not read as its type is refused with its key named",
    "[common][parser-builder]"
) {
    using Catch::Matchers::ContainsSubstring;
    OneOfEachKind k;

    CHECK_THROWS_WITH(
        k.load(R"({ "flag": { "value": "yes" } })"),
        ContainsSubstring(R"("flag" has the string "yes", which is not a boolean)")
    );
    CHECK_THROWS_WITH(
        k.load(R"({ "group": { "alpha": { "value": 2.5 } } })"),
        ContainsSubstring(R"("group/alpha" has the value)")
    );
    CHECK_THROWS_WITH(
        k.load(R"({ "list": { "value": [1, "two"] } })"),
        ContainsSubstring(R"("list" has the string "two", which is not an integer)")
    );
    CHECK_THROWS_WITH(
        k.load(R"({ "pair": { "value": [1, "x"] } })"),
        ContainsSubstring(R"("pair")")
    );

    CHECK_THROWS_WITH(
        k.load(R"({ "flag": { "value": "false" } })"),
        ContainsSubstring(R"("flag")")
    );
    CHECK_THROWS_WITH(
        k.load(R"({ "group": { "beta": { "value": "1e-3" } } })"),
        ContainsSubstring(R"("group/beta" has the string "1e-3")")
    );
    CHECK_THROWS_WITH(
        k.load(R"({ "list": { "value": [" 4 ", 5] } })"),
        ContainsSubstring(R"("list")")
    );

    k.load(R"({ "flag": { "value": false }, "group": { "beta": { "value": 1e-3 } },
                "list": { "value": [4, 5] } })");
    CHECK_FALSE(k.flag);
    CHECK(k.beta == 1e-3);
    CHECK(k.list == std::vector<int>{4, 5});
}

// ---------------------------------------------------------------------------
// An enumeration refuses any text that is not one of its names ("MAXIMIZE" for max_mode), a
// fraction and a number that is none of its values; an unsigned key refuses a negative number ("-1"
// would wrap to 4294967295); an 8-bit key refuses a number it cannot hold (instead of keeping the
// low byte). Each refusal names the key and what the value must be.

namespace {
/** @brief A numeric enumeration whose values do not start at 0 */
enum class OneToFour : Gem::Common::ENUMBASETYPE {
    ONE = 1,
    TWO = 2,
    THREE = 3,
    FOUR = 4
};

constexpr auto gem_enum_names(OneToFour) {
    return std::to_array<std::pair<OneToFour, std::string_view>>(
        {{OneToFour::ONE, "ONE"},
         {OneToFour::TWO, "TWO"},
         {OneToFour::THREE, "THREE"},
         {OneToFour::FOUR, "FOUR"}}
    );
}
} // namespace

TEST_CASE(
    "GParserBuilder: a value outside the range of its type is refused",
    "[common][parser-builder]"
) {
    using Catch::Matchers::ContainsSubstring;
    Gem::Common::SortOrder order = Gem::Common::SortOrder::LOWER_IS_BETTER;
    OneToFour dims = OneToFour::ONE;
    std::uint32_t count = 0;
    std::vector<std::size_t> sizes;
    std::uint8_t small = 0;
    GParserBuilder gpb;
    gpb.registerFileParameter<Gem::Common::SortOrder>(
        "order",
        order,
        Gem::Common::SortOrder::LOWER_IS_BETTER
    );
    gpb.registerFileParameter<OneToFour>("dims", dims, OneToFour::ONE);
    gpb.registerFileParameter<std::uint32_t>("count", count, 1);
    gpb.registerFileParameter<std::size_t>("sizes", sizes, std::vector<std::size_t>{1});
    gpb.registerFileParameter<std::uint8_t>("small", small, 1);
    auto const load = [&gpb](std::string const &text) {
        gpb.loadFromDocument(boost::json::parse(text));
    };

    CHECK_THROWS_WITH(
        load(R"({ "order": { "value": "HIGHER" } })"),
        ContainsSubstring(
            R"("order" has the name "HIGHER", which is not one of the names LOWER_IS_BETTER or )"
            R"(HIGHER_IS_BETTER)"
        )
    );
    CHECK_THROWS_WITH(load(R"({ "order": { "value": 1.5 } })"), ContainsSubstring(R"("order")"));
    CHECK_THROWS_WITH(load(R"({ "order": { "value": 7 } })"), ContainsSubstring(R"("order")"));
    CHECK_THROWS_WITH(load(R"({ "order": { "value": "1" } })"), ContainsSubstring(R"("order")"));
    CHECK_THROWS_WITH(
        load(R"({ "dims": { "value": 0 } })"),
        ContainsSubstring(R"(which is not one of the names ONE, TWO, THREE or FOUR)")
    );
    CHECK_THROWS_WITH(
        load(R"({ "count": { "value": -1 } })"),
        ContainsSubstring(R"("count" has the value "-1", which is not an integer >= 0)")
    );
    CHECK_THROWS_WITH(
        load(R"({ "sizes": { "value": [2, -1] } })"),
        ContainsSubstring(R"("sizes")")
    );
    CHECK_THROWS_WITH(
        load(R"({ "small": { "value": 300 } })"),
        ContainsSubstring(R"("small" has the value "300", which is not an integer from 0 to 255)")
    );
    CHECK(order == Gem::Common::SortOrder::LOWER_IS_BETTER);
    CHECK(count == 1);

    load(R"({ "order": { "value": 1 }, "dims": { "value": 4 }, "count": { "value": 4294967295 },
              "sizes": { "value": [0, 3] }, "small": { "value": 255 } })");
    CHECK(order == Gem::Common::SortOrder::HIGHER_IS_BETTER);
    CHECK(dims == OneToFour::FOUR);
    CHECK(count == 4294967295U);
    CHECK(sizes == std::vector<std::size_t>{0, 3});
    CHECK(small == 255);
}

TEST_CASE(
    "Gem::Common: a numeric enumeration reads only its own values from a stream",
    "[common][parser-builder]"
) {
    Gem::Common::SerializationMode mode = Gem::Common::SerializationMode::JSON;
    std::istringstream none("2");
    none >> mode;
    CHECK(none.fail());
    CHECK(mode == Gem::Common::SerializationMode::JSON);
    std::istringstream binary("3");
    binary >> mode;
    CHECK_FALSE(binary.fail());
    CHECK(mode == Gem::Common::SerializationMode::BINARY);
    CHECK(Gem::Common::numericEnumValueList<Gem::Common::LogType>() == "0, 1, 2, 3, 4, 5, 6 or 7");
}

// ---------------------------------------------------------------------------
// The command line: a malformed one throws GCommandLineError (the parser does not end the process)

TEST_CASE(
    "GParserBuilder::parseCommandLine: a malformed command line throws and carries the help text",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int count = 0;
    gpb.registerCLParameter<int>("count", count, 3, "how many");

    GCommandLine unknown({"--count=4", "--nonsense"});
    try {
        gpb.parseCommandLine(unknown.argc(), unknown.argv());
        FAIL("an unknown option was accepted");
    }
    catch(GCommandLineError const &e) {
        CHECK_THAT(std::string(e.what()), ContainsSubstring("nonsense"));
        CHECK_THAT(e.usage(), ContainsSubstring("Usage: prog [options]"));
        CHECK_THAT(e.usage(), ContainsSubstring("--count"));
        CHECK_THAT(e.usage(), ContainsSubstring("how many"));
    }

    GCommandLine bad_value({"--count=many"});
    CHECK_THROWS_AS(gpb.parseCommandLine(bad_value.argc(), bad_value.argv()), GCommandLineError);
    GCommandLine no_value({"--count"});
    CHECK_THROWS_AS(gpb.parseCommandLine(no_value.argc(), no_value.argv()), GCommandLineError);
}

// ---------------------------------------------------------------------------
// Boost.ProgramOptions reads a signed char as a character ("7" as 55), so an std::int8_t option is
// read, and the default of an 8-bit option shown in the help text, as a number.

TEST_CASE(
    "GParserBuilder: an 8-bit option is read and shown as a number on the command line",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    std::int8_t small = 0;
    std::uint8_t tiny = 0;
    gpb.registerCLParameter<std::int8_t>("small", small, 7, "a signed byte");
    gpb.registerCLParameter<std::uint8_t>("tiny", tiny, 9, "an unsigned byte");

    GCommandLine given({"--small=-7", "--tiny=200"});
    CHECK_FALSE(gpb.parseCommandLine(given.argc(), given.argv()));
    CHECK(small == -7);
    CHECK(tiny == 200);
    GCommandLine digit({"--small=7"});
    CHECK_FALSE(gpb.parseCommandLine(digit.argc(), digit.argv()));
    CHECK(small == 7);

    GCommandLine out_of_range({"--small=200"});
    try {
        gpb.parseCommandLine(out_of_range.argc(), out_of_range.argv());
        FAIL("an std::int8_t option took 200");
    }
    catch(GCommandLineError const &e) {
        CHECK_THAT(std::string(e.what()), ContainsSubstring("a whole number from -128 to 127"));
        CHECK_THAT(e.usage(), ContainsSubstring("(=7)"));
        CHECK_THAT(e.usage(), ContainsSubstring("(=9)"));
    }
}

// ---------------------------------------------------------------------------
// The command line: sections of the help text and options listed only by --show_all

TEST_CASE(
    "GParserBuilder: --help and --show_all print what GOptimizer prints for the same options",
    "[common][parser-builder]"
) {
    namespace Po = boost::program_options;

    GParserBuilder gpb;
    bool client = false;
    int items = 0;
    int port = 0;
    int max_iterations = 0;
    gpb.beginCLSection("Basic options");
    gpb.registerCLFlag("client", client, "run as a client");
    gpb.beginCLSection("User options");
    gpb.registerCLParameter<int>("n_items,n", items, 5, "the number of items");
    gpb.beginCLSection(
        "Global algorithm- and consumer-options",
        "Hidden algorithm- and consumer-options"
    );
    gpb.registerCLParameter<int>("hidden_limit", max_iterations, 0, "the iterations").setHidden();
    gpb.registerCLParameter<int>("port", port, 10000, "the port");

    // GOptimizer's construction (GOptimizer::parseCommandLine(),
    // GOptimizer::emitHelpIfRequested()), by hand
    Po::options_description general("Usage: prog [options]");
    Po::options_description basic("Basic options");
    basic.add_options()("help,h", "Emit help message")("show_all", "Show all available options")(
        "client",
        "run as a client"
    );
    Po::options_description user("User options");
    user.add_options()("n_items,n", Po::value<int>()->default_value(5), "the number of items");
    Po::options_description visible("Global algorithm- and consumer-options");
    visible.add_options()("port", Po::value<int>()->default_value(10000), "the port");
    Po::options_description hidden("Hidden algorithm- and consumer-options");
    hidden.add_options()("hidden_limit", Po::value<int>()->default_value(0), "the iterations");
    general.add(basic).add(user).add(visible).add(hidden);
    Po::options_description selected("Usage: prog [options]");
    selected.add(basic).add(user).add(visible);
    std::ostringstream goptimizer_all;
    goptimizer_all << general << '\n';
    std::ostringstream goptimizer_help;
    goptimizer_help << selected << '\n';

    {
        GCapturedStream const capture(std::cout);
        GCommandLine help({"--help"});
        CHECK(gpb.parseCommandLine(help.argc(), help.argv()) == GCL_HELP_REQUESTED);
        CHECK(capture.text() == goptimizer_help.str());
        CHECK_THAT(capture.text(), !ContainsSubstring("hidden_limit"));
    }
    {
        GCapturedStream const capture(std::cout);
        GCommandLine show_all({"--show_all"});
        CHECK(gpb.parseCommandLine(show_all.argc(), show_all.argv()) == GCL_HELP_REQUESTED);
        CHECK(capture.text() == goptimizer_all.str());
    }

    // A hidden option is read like any other
    GCommandLine given({"--hidden_limit=7", "-n", "3"});
    CHECK(gpb.parseCommandLine(given.argc(), given.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(max_iterations == 7);
    CHECK(items == 3);
}

TEST_CASE(
    "GParserBuilder: without sections the help text is listed under the usage line",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int count = 0;
    int secret = 0;
    gpb.registerCLParameter<int>("count", count, 3, "how many");
    gpb.registerCLParameter<int>("secret", secret, 1, "not for everybody").setHidden();
    CHECK(gpb.numberOfCLOptions() == 2);

    std::string help_text;
    {
        GCapturedStream const capture(std::cout);
        GCommandLine help({"-h"});
        CHECK(gpb.parseCommandLine(help.argc(), help.argv()) == GCL_HELP_REQUESTED);
        help_text = capture.text();
    }
    CHECK_THAT(help_text, Catch::Matchers::StartsWith("Usage: prog [options]:\n  -h [ --help ]"));
    CHECK_THAT(help_text, ContainsSubstring("--show_all"));
    CHECK_THAT(help_text, ContainsSubstring("--count arg (=3)"));
    CHECK_THAT(help_text, !ContainsSubstring("secret"));

    std::string all_text;
    {
        GCapturedStream const capture(std::cout);
        GCommandLine show_all({"--show_all"});
        CHECK(gpb.parseCommandLine(show_all.argc(), show_all.argv()) == GCL_HELP_REQUESTED);
        all_text = capture.text();
    }
    CHECK_THAT(all_text, ContainsSubstring("--secret arg (=1)"));
    CHECK_THAT(all_text, ContainsSubstring("not for everybody"));

    // The help text of an error leaves the hidden option out, as --help does
    GCommandLine unknown({"--nonsense"});
    try {
        gpb.parseCommandLine(unknown.argc(), unknown.argv());
        FAIL("an unknown option was accepted");
    }
    catch(GCommandLineError const &e) {
        CHECK(e.usage() + '\n' == help_text);
    }
}

TEST_CASE(
    "GParserBuilder::registerCLFlag: true if given and false if not; it takes no value",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    bool client = true; // not the default: a parse without the flag sets it to false
    gpb.registerCLFlag("client,c", client, "run as a client");

    GCommandLine absent({});
    CHECK(gpb.parseCommandLine(absent.argc(), absent.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK_FALSE(client);

    GCommandLine given({"--client"});
    CHECK(gpb.parseCommandLine(given.argc(), given.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(client);

    GCommandLine short_form({"-c"});
    client = false;
    CHECK(gpb.parseCommandLine(short_form.argc(), short_form.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(client);

    GCommandLine with_value({"--client=true"});
    CHECK_THROWS_AS(gpb.parseCommandLine(with_value.argc(), with_value.argv()), GCommandLineError);
}

// A word that belongs to no option must not be skipped: the run would go on with other settings than
// those typed (a flag given "false" would be set)
TEST_CASE(
    "GParserBuilder::parseCommandLine: a word that belongs to no option is refused",
    "[common][parser-builder]"
) {
    struct Case {
        std::vector<std::string> words;
        std::string word;  // the word the message names
        std::string place; // the option before it
    };
    auto const c = GENERATE(
        Case{{"--client", "false"}, "\"false\"", "after --client"},
        Case{{"--pop", "500", "600"}, "\"600\"", "after --pop"},
        Case{{"--start", "1", "2", "3"}, "\"2\"", "after --start"},
        Case{{"pop=500"}, "\"pop=500\"", ""},
        Case{{"--pop=7", "--", "--client"}, "\"--client\"", "after --pop"}
    );
    CAPTURE(c.words);

    GParserBuilder gpb;
    bool client = false;
    int pop = 0;
    std::vector<double> start;
    gpb.registerCLFlag("client", client, "run as a client");
    gpb.registerCLParameter<int>("pop", pop, 100, "the size of the population");
    gpb.registerCLRepeatableParameter("start", start, "a start value");

    GCommandLine args(c.words);
    // The early parse, for which options are missing, goes on ignoring such words
    CHECK_NOTHROW(gpb.parseKnownOptions(args.argc(), args.argv()));
    try {
        gpb.parseCommandLine(args.argc(), args.argv());
        FAIL("the command line was accepted");
    }
    catch(GCommandLineError const &e) {
        std::string const what = e.what();
        CAPTURE(what);
        CHECK(what.contains(c.word));
        CHECK(what.contains(c.place));
        CHECK(e.usage().contains("--pop"));
    }
}

TEST_CASE(
    "GParserBuilder::registerCLRepeatableParameter: every value in the order given",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    std::vector<std::string> modules{"left over"};
    std::vector<int> ranks;
    gpb.registerCLRepeatableParameter("module,m", modules, "a module to load (repeatable)");
    gpb.registerCLRepeatableParameter("rank", ranks, "a rank (repeatable)");

    GCommandLine given(
        {"--module", "a.so", "-m", "b.so", "--rank=2", "--module=c.so", "--rank", "0"}
    );
    CHECK(gpb.parseCommandLine(given.argc(), given.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(modules == std::vector<std::string>{"a.so", "b.so", "c.so"});
    CHECK(ranks == std::vector<int>{2, 0});

    GCommandLine absent({});
    CHECK(gpb.parseCommandLine(absent.argc(), absent.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(modules.empty());
    CHECK(ranks.empty());

    GCommandLine bad_value({"--rank=first"});
    CHECK_THROWS_AS(gpb.parseCommandLine(bad_value.argc(), bad_value.argv()), GCommandLineError);
}

// ---------------------------------------------------------------------------
// The remaining public functions of GParserBuilder

namespace {
/** Restores the process-wide switches of GParserBuilder when it goes out of scope */
struct GProcessSettingsGuard {
    GProcessSettingsGuard() = default;
    ~GProcessSettingsGuard() {
        GParserBuilder::resetProcessSettings();
    }
    GProcessSettingsGuard(GProcessSettingsGuard const &) = delete;
    GProcessSettingsGuard(GProcessSettingsGuard &&) = delete;
    GProcessSettingsGuard &operator=(GProcessSettingsGuard const &) = delete;
    GProcessSettingsGuard &operator=(GProcessSettingsGuard &&) = delete;
};
} // namespace

TEST_CASE(
    "GParserBuilder::parseConfigFile hands the parsed document to the caller",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("captured.json");
    std::filesystem::remove(cfg);
    {
        std::ofstream out(cfg);
        out << R"({ "answer": { "value": 13 } })" << '\n';
    }
    GParserBuilder gpb;
    int answer = 0;
    gpb.registerFileParameter<int>("answer", answer, 42);
    boost::json::value captured;
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg, &captured));
    CHECK(answer == 13);
    CHECK(captured.at("answer").at("value").to_number<int>() == 13);

    // The captured document is applied again without the file
    std::filesystem::remove(cfg);
    answer = 0;
    gpb.loadFromDocument(captured);
    CHECK(answer == 13);
}

TEST_CASE(
    "GParserBuilder::loadFromDocument refuses a document that is no object",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int answer = 0;
    gpb.registerFileParameter<int>("answer", answer, 42);
    CHECK_THROWS_WITH(
        gpb.loadFromDocument(boost::json::parse("[1, 2]"), "list.json"),
        ContainsSubstring("list.json") && ContainsSubstring("does not contain a JSON object")
    );
    gpb.loadFromDocument(boost::json::parse("{}"));
    CHECK(answer == 42); // an absent key keeps its default, and the call-back runs
}

TEST_CASE(
    "GParserBuilder::setCheckUnknownKeys and setUnknownKeyIsError decide what an unknown key does",
    "[common][parser-builder]"
) {
    GProcessSettingsGuard const guard;
    GParserBuilder gpb;
    int answer = 0;
    gpb.registerFileParameter<int>("answer", answer, 42);
    auto const doc = boost::json::parse(R"({ "answer": { "value": 1 }, "stale": { "value": 2 } })");

    GParserBuilder::setUnknownKeyIsError(true);
    CHECK_THROWS_WITH(
        gpb.loadFromDocument(doc, "stale.json"),
        ContainsSubstring(R"(contains the unknown key "stale")")
    );
    // The check runs for a genuine parse only: a re-application of a cached document skips it
    CHECK_NOTHROW(gpb.loadFromDocument(doc, "stale.json", false));
    CHECK(answer == 1);

    GParserBuilder::setCheckUnknownKeys(false);
    answer = 0;
    CHECK_NOTHROW(gpb.loadFromDocument(doc, "stale.json"));
    CHECK(answer == 1);

    GParserBuilder::setCheckUnknownKeys(true);
    GParserBuilder::setUnknownKeyIsError(false);
    CHECK_NOTHROW(gpb.loadFromDocument(doc, "stale.json")); // a warning only
}

TEST_CASE(
    "GParserBuilder::setUpdateInPlace makes parseConfigFile rewrite the file it reads",
    "[common][parser-builder]"
) {
    GProcessSettingsGuard const guard;
    auto cfg = scratchPath("update_in_place.json");
    auto const write = [&cfg] {
        std::filesystem::remove(cfg);
        std::ofstream out(cfg);
        out << R"({ "answer": { "value": 13 }, "stale": { "value": 2 } })" << '\n';
    };
    GParserBuilder gpb;
    int answer = 0;
    gpb.registerFileParameter<int>("answer", answer, 42);

    write();
    GParserBuilder::setUnknownKeyIsError(false); // a plain parse would refuse the stale key
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(Gem::Common::parseJsonFile(cfg).as_object().contains("stale")); // off: left as it is

    // Update in place drops a stale key also while unknown keys are errors
    GParserBuilder::setUnknownKeyIsError(true);
    GParserBuilder::setUpdateInPlace(true);
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    boost::json::value const doc = Gem::Common::parseJsonFile(cfg);
    CHECK_FALSE(doc.as_object().contains("stale"));
    CHECK(doc.at("answer").at("value").to_number<int>() == 13);
    CHECK(doc.at("answer").at("default").to_number<int>() == 42);
    CHECK(answer == 13);
    std::filesystem::remove(cfg);
}

TEST_CASE(
    "GParserBuilder::resetFileParameterDefaults (combined form) resets both defaults",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("reset_combined.json");
    std::filesystem::remove(cfg);
    GParserBuilder gpb;
    int first = 0;
    double second = 0.;
    gpb.registerFileGroup<int, double>(
        "pair",
        {"first", "second"},
        std::tuple<int, double>{1, 2.5},
        [&](int f, double s) {
            first = f;
            second = s;
        }
    );
    gpb.resetFileGroupDefaults("first", std::tuple<int, double>{7, 8.5});
    REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    CHECK(first == 7);
    CHECK(second == 8.5);
    boost::json::value const doc = Gem::Common::parseJsonFile(cfg);
    CHECK(doc.at("pair").at("second").at("default").to_number<double>() == 8.5);
    std::filesystem::remove(cfg);
}

TEST_CASE(
    "GParserBuilder: setHidden and isHidden of a command-line option",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int count = 0;
    auto &option = gpb.registerCLParameter<int>("count", count, 1);
    CHECK_FALSE(option.isHidden());
    CHECK(option.setHidden().isHidden());
    CHECK_FALSE(option.setHidden(false).isHidden());
}

// ---------------------------------------------------------------------------
// GEM_CONFIG_BASE_DIR: the environment variable places the configuration files of a
// process below one directory, for writeConfigFile() as for parseConfigFile(): a file a program
// writes is the file parseConfigFile() then reads below that directory.

TEST_CASE(
    "GParserBuilder: GEM_CONFIG_BASE_DIR places the configuration files below its directory",
    "[common][parser-builder]"
) {
    // The working directory: a relative path that misses the base lands here
    Gem::Common::Testing::GScratchDirectory const scratch("gem_parserbuilder_basename");
    auto const &top = scratch.path();
    auto const base = top / "configs";

    {
        GScopedEnvironmentVariable const env("GEM_CONFIG_BASE_DIR", base.string());
        GParserBuilder gpb;
        int answer = 0;
        gpb.registerFileParameter<int>("answer", answer, 42);

        // parseConfigFile(): a relative path is resolved below the directory, which is created
        REQUIRE_NOTHROW(gpb.parseConfigFile("sub/answer.json"));
        CHECK(std::filesystem::is_regular_file(base / "sub" / "answer.json"));
        CHECK_FALSE(std::filesystem::exists(top / "sub"));
        CHECK(answer == 42);

        // writeConfigFile() and updateConfigFile() place their files there as well
        gpb.writeConfigFile("written.json");
        CHECK(std::filesystem::is_regular_file(base / "written.json"));
        CHECK_FALSE(std::filesystem::exists(top / "written.json"));
        CHECK_THROWS_AS(gpb.writeConfigFile("written.json"), GException);
        REQUIRE_NOTHROW(gpb.updateConfigFile("updated.json"));
        CHECK(std::filesystem::is_regular_file(base / "updated.json"));

        // An absolute path is used as given
        REQUIRE_NOTHROW(gpb.parseConfigFile(top / "absolute.json"));
        CHECK(std::filesystem::is_regular_file(top / "absolute.json"));
    }

    // Without the variable, a relative path is the working directory's
    GParserBuilder plain;
    int answer = 0;
    plain.registerFileParameter<int>("answer", answer, 42);
    REQUIRE_NOTHROW(plain.parseConfigFile("plain.json"));
    CHECK(std::filesystem::is_regular_file(top / "plain.json"));
}

TEST_CASE(
    "GParserBuilder: a configuration path that cannot be used is refused with its reason",
    "[common][parser-builder][usermistake]"
) {
    Gem::Common::Testing::GScratchDirectory const scratch("gem_parserbuilder_bad_paths");
    auto const &top = scratch.path();
    std::ofstream(top / "plain-file") << "x";
    std::filesystem::create_directories(top / "a-directory.json");
    std::ofstream(top / "settings.txt") << "{}\n";

    SECTION("GEM_CONFIG_BASE_DIR names a directory that cannot be created") {
        GScopedEnvironmentVariable const env(
            "GEM_CONFIG_BASE_DIR",
            (top / "plain-file" / "below").string()
        );
        GParserBuilder gpb;
        CHECK_THROWS_WITH(
            gpb.parseConfigFile("answer.json"),
            ContainsSubstring("Could not create the target directory ") &&
                ContainsSubstring("plain-file/below")
        );
    }
    SECTION("GEM_CONFIG_BASE_DIR names a file") {
        GScopedEnvironmentVariable const env("GEM_CONFIG_BASE_DIR", (top / "plain-file").string());
        GParserBuilder gpb;
        CHECK_THROWS_WITH(
            gpb.parseConfigFile("answer.json"),
            ContainsSubstring("plain-file is not a directory")
        );
    }
    SECTION("the variable is set under its former name GEM_CONFIG_BASENAME") {
        // Ignored, it would have the files read from the working directory without a word
        GScopedEnvironmentVariable const env("GEM_CONFIG_BASENAME", (top / "configs").string());
        CHECK_THROWS_WITH(GParserBuilder(), ContainsSubstring("is called GEM_CONFIG_BASE_DIR now"));
    }
    SECTION("the configuration path is a directory") {
        GParserBuilder gpb;
        CHECK_THROWS_WITH(
            gpb.parseConfigFile(top / "a-directory.json"),
            ContainsSubstring("a-directory.json exists but is no regular file.")
        );
    }
    SECTION("the configuration file has no .json extension") {
        GParserBuilder gpb;
        CHECK_THROWS_WITH(
            gpb.parseConfigFile(top / "settings.txt"),
            ContainsSubstring("settings.txt does not have the required extension \".json\"")
        );
    }
}

// ---------------------------------------------------------------------------
// The command line: which options were given explicitly, and the early parse

TEST_CASE(
    "GParserBuilder::givenExplicitly: given on the command line and not defaulted",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    int count = 0;
    int port = 0;
    bool client = false;
    std::vector<std::string> modules;
    gpb.registerCLParameter<int>("count,n", count, 3, "how many");
    gpb.registerCLParameter<int>("port", port, 10000, "the port");
    gpb.registerCLFlag("client", client, "run as a client");
    gpb.registerCLRepeatableParameter("module", modules, "a module");

    CHECK_FALSE(gpb.givenExplicitly("count")); // before any parse

    // Given with the value of its default: given all the same
    GCommandLine given({"-n", "3", "--client"});
    CHECK(gpb.parseCommandLine(given.argc(), given.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(gpb.givenExplicitly("count"));
    CHECK(gpb.givenExplicitly("count,n"));
    CHECK(gpb.givenExplicitly("client"));
    CHECK_FALSE(gpb.givenExplicitly("port"));
    CHECK_FALSE(gpb.givenExplicitly("module"));
    CHECK(port == 10000);

    // Each parse replaces what the last one found
    GCommandLine other({"--port=1", "--module", "a.so"});
    CHECK(gpb.parseCommandLine(other.argc(), other.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK_FALSE(gpb.givenExplicitly("count"));
    CHECK_FALSE(gpb.givenExplicitly("client"));
    CHECK(gpb.givenExplicitly("port"));
    CHECK(gpb.givenExplicitly("module"));

    CHECK_THROWS_AS(gpb.givenExplicitly("nonsense"), GException);
}

TEST_CASE(
    "GParserBuilder::parseKnownOptions: reads the options known so far and ignores the rest",
    "[common][parser-builder]"
) {
    GParserBuilder gpb;
    std::vector<std::string> modules;
    std::string individual;
    gpb.registerCLRepeatableParameter("module,m", modules, "a module to load");
    gpb.registerCLParameter<std::string>("individual,i", individual, "", "an individual module");

    // Options registered later (--consumer with its value, --port), --help: ignored, no output
    GCommandLine args(
        {"--consumer",
         "mpi",
         "-m",
         "a.so",
         "--port=3",
         "--individual",
         "x.so",
         "--help",
         "--module=b.so"}
    );
    {
        GCapturedStream const capture(std::cout);
        REQUIRE_NOTHROW(gpb.parseKnownOptions(args.argc(), args.argv()));
        CHECK(capture.text().empty());
    }
    CHECK(modules == std::vector<std::string>{"a.so", "b.so"});
    CHECK(individual == "x.so");
    CHECK(gpb.givenExplicitly("module"));
    CHECK(gpb.givenExplicitly("individual"));

    // The full parse later, on the same command line, with the options registered since
    std::string consumer;
    int port = 0;
    gpb.registerCLParameter<std::string>("consumer", consumer, "threads", "the consumer");
    gpb.registerCLParameter<int>("port", port, 10000, "the port");
    {
        GCapturedStream const capture(std::cout);
        CHECK(gpb.parseCommandLine(args.argc(), args.argv()) == GCL_HELP_REQUESTED);
    }
    GCommandLine without_help(
        {"--consumer", "mpi", "-m", "a.so", "--port=3", "--individual", "x.so"}
    );
    CHECK(gpb.parseCommandLine(without_help.argc(), without_help.argv()) == GCL_NO_HELP_REQUESTED);
    CHECK(consumer == "mpi");
    CHECK(port == 3);
    CHECK(modules == std::vector<std::string>{"a.so"});

    // An option nobody registered is an error only for the full parse
    GCommandLine stray({"--module=c.so", "--stray"});
    REQUIRE_NOTHROW(gpb.parseKnownOptions(stray.argc(), stray.argv()));
    CHECK(modules == std::vector<std::string>{"c.so"});
    CHECK_THROWS_AS(gpb.parseCommandLine(stray.argc(), stray.argv()), GCommandLineError);

    // A known option without its value is malformed for the early parse too
    GCommandLine no_value({"--consumer", "mpi", "--individual"});
    CHECK_THROWS_AS(gpb.parseKnownOptions(no_value.argc(), no_value.argv()), GCommandLineError);
}

// ---------------------------------------------------------------------------
// Several processes that start together in one directory without the configuration file: each
// finds it missing and creates it from the defaults. The creating path accepts a file that another
// process has created in the meantime, and a process that parses while another one writes never
// reads a part of the file. The parent case starts N_PROCESSES copies of this test program, each
// running the child case below, releases them at once and requires that all succeed.

namespace {

constexpr char const *RACE_DIR_VARIABLE = "GEM_TEST_CONFIG_RACE_DIR";
constexpr std::size_t RACE_OPTIONS = 200; // a file of some size, so that a write takes a while

/** @brief Registers the options of the race on @p gpb; their values land in @p values */
void registerRaceOptions(GParserBuilder &gpb, std::vector<int> &values) {
    values.assign(RACE_OPTIONS, -1);
    for(std::size_t i = 0; i < RACE_OPTIONS; ++i) {
        gpb.registerFileParameter<int>(
            "option" + std::to_string(i),
            values[i],
            static_cast<int>(i),
            VAR_IS_ESSENTIAL,
            "an option of the race of several processes"
        );
    }
}

} // anonymous namespace

TEST_CASE(
    "GParserBuilder: the child of the race of several processes",
    "[.parser-builder-race-child]"
) {
    // Run only by the case below, which names the directory of the race
    char const *dir_text = std::getenv(RACE_DIR_VARIABLE); // NOLINT(concurrency-mt-unsafe)
    if(dir_text == nullptr) {
        SKIP("started without the directory of the race");
    }
    std::filesystem::path const dir{dir_text};

    // Wait for the start signal, so that all children reach the file at the same moment
    auto const give_up = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while(not std::filesystem::exists(dir / "go")) {
        REQUIRE(std::chrono::steady_clock::now() < give_up);
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }

    GParserBuilder gpb;
    std::vector<int> values;
    registerRaceOptions(gpb, values);
    REQUIRE_NOTHROW(gpb.parseConfigFile(dir / "race.json"));
    for(std::size_t i = 0; i < RACE_OPTIONS; ++i) {
        REQUIRE(std::cmp_equal(values[i], i));
    }
}

TEST_CASE(
    "GParserBuilder: processes that start together create the configuration file without a race",
    "[common][parser-builder][processes]"
) {
    constexpr std::size_t N_PROCESSES = 8;
    constexpr std::size_t N_ROUNDS = 10;

    std::filesystem::path const self = std::filesystem::read_symlink("/proc/self/exe");
    auto const dir = Gem::Common::Testing::processScratchPath("gem_parserbuilder_tests") / "race";

    for(std::size_t round = 0; round < N_ROUNDS; ++round) {
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);

        // The environment of the children: ours, and the directory of the race
        std::string dir_entry = std::string(RACE_DIR_VARIABLE) + "=" + dir.string();
        std::vector<char *> env;
        for(char *const *e = environ; *e != nullptr; ++e) {
            env.push_back(*e);
        }
        env.push_back(dir_entry.data());
        env.push_back(nullptr);

        std::vector<pid_t> children;
        for(std::size_t c = 0; c < N_PROCESSES; ++c) {
            std::string const log = (dir / ("child" + std::to_string(c) + ".log")).string();
            std::array<std::string, 2> args{self.string(), "[parser-builder-race-child]"};
            std::array<char *, 3> argv{args[0].data(), args[1].data(), nullptr};

            posix_spawn_file_actions_t actions;
            ::posix_spawn_file_actions_init(&actions);
            ::posix_spawn_file_actions_addopen(
                &actions,
                STDOUT_FILENO,
                log.c_str(),
                O_WRONLY | O_CREAT | O_TRUNC,
                0644
            );
            ::posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
            pid_t pid = 0;
            int const spawned =
                ::posix_spawn(&pid, self.c_str(), &actions, nullptr, argv.data(), env.data());
            ::posix_spawn_file_actions_destroy(&actions);
            REQUIRE(spawned == 0);
            children.push_back(pid);
        }

        std::ofstream(dir / "go").close(); // the start signal

        for(std::size_t c = 0; c < children.size(); ++c) {
            int status = 0;
            REQUIRE(::waitpid(children[c], &status, 0) == children[c]);
            INFO(
                "round " << round << ", child " << c << ":\n"
                         << loadTextDataFromFile(dir / ("child" + std::to_string(c) + ".log"))
            );
            CHECK((WIFEXITED(status) && WEXITSTATUS(status) == 0));
        }
        CHECK_NOTHROW(parseJsonFile(dir / "race.json"));
    }

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "GParserBuilder: an enumeration with names is written by name and read by name or number",
    "[common][parser-builder]"
) {
    using Gem::Common::SerializationMode;
    namespace Json = boost::json;
    auto const cfg = scratchPath("enum_names.json");
    std::filesystem::remove(cfg);
    {
        GParserBuilder gpb;
        SerializationMode mode = SerializationMode::JSON;
        gpb.registerFileParameter<SerializationMode>("mode", mode, SerializationMode::JSON);
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
    }
    const Json::value doc = Gem::Common::parseJsonFile(cfg);
    CHECK(doc.at("mode").at("default") == Json::value("JSON"));
    CHECK(doc.at("mode").at("value") == Json::value("JSON"));
    // Every name the entry takes is written beside it, for a reader of the file
    CHECK(doc.at("mode").at("names") == Json::array{"BINARY", "JSON"});
    std::filesystem::remove(cfg);

    SerializationMode mode = SerializationMode::JSON;
    GParserBuilder gpb;
    gpb.registerFileParameter<SerializationMode>("mode", mode, SerializationMode::JSON);
    auto const load = [&gpb](std::string const &text) { gpb.loadFromDocument(Json::parse(text)); };

    load(R"({ "mode": { "value": "BINARY" } })");
    CHECK(mode == SerializationMode::BINARY);
    load(R"({ "mode": { "value": 4 } })"); // a number without quotes: the numeric form
    CHECK(mode == SerializationMode::JSON);

    CHECK_THROWS_WITH(
        load(R"({ "mode": { "value": "JSN" } })"),
        ContainsSubstring(
            R"("mode" has the name "JSN", which is not one of the names BINARY or )"
            R"(JSON; did you mean "JSON"?)"
        )
    );
    CHECK_THROWS_WITH(
        load(R"({ "mode": { "value": "PICKLE" } })"),
        ContainsSubstring("which is not one of the names BINARY or JSON") &&
            !ContainsSubstring("did you mean")
    );
    CHECK_THROWS_WITH( // a number in quotes is no name
        load(R"({ "mode": { "value": "3" } })"),
        ContainsSubstring(R"(has the name "3")") &&
            ContainsSubstring("a number is written without quotes")
    );
    CHECK_THROWS_WITH(
        load(R"({ "mode": { "value": 2 } })"),
        ContainsSubstring(
            R"("mode" has the value 2, which is not one of the names BINARY or JSON )"
            R"((or the number of one, without quotes))"
        )
    );
    CHECK_THROWS_WITH(load(R"({ "mode": { "value": true } })"), ContainsSubstring(R"("mode")"));
    CHECK(mode == SerializationMode::JSON);
}

TEST_CASE(
    "GParserBuilder: an unknown key is an error by default and names the nearest known key",
    "[common][parser-builder]"
) {
    GProcessSettingsGuard const guard;
    GParserBuilder::resetProcessSettings();
    GParserBuilder gpb;
    int stall = 0;
    int iterations = 0;
    gpb.registerFileParameter<int>("max_stall_iterations", stall, 20);
    gpb.registerFileParameter<int>("max_iterations", iterations, 1000);

    CHECK_THROWS_WITH(
        gpb.loadFromDocument(
            boost::json::parse(R"({ "max_stal_iteration": { "value": 5 } })"),
            "typo.json"
        ),
        ContainsSubstring(
            R"(contains the unknown key "max_stal_iteration" that no registered parameter )"
            R"(consumes. Did you mean "max_stall_iterations"?)"
        ) && ContainsSubstring("--ignore_unknown_keys")
    );
    CHECK_THROWS_WITH(
        gpb.loadFromDocument(boost::json::parse(R"({ "population": { "value": 5 } })"), "far.json"),
        ContainsSubstring("No known key is similar.")
    );

    GParserBuilder::setUnknownKeyIsError(false); // what --ignore_unknown_keys selects
    CHECK_NOTHROW(gpb.loadFromDocument(
        boost::json::parse(
            R"({ "max_stal_iteration": { "value": 5 }, "max_iterations": { "value": 7 } })"
        ),
        "typo.json"
    ));
    CHECK(iterations == 7);
    CHECK(stall == 20);
}

TEST_CASE(
    "GParserBuilder: an unknown key inside a group is an error as well",
    "[common][parser-builder]"
) {
    GProcessSettingsGuard const guard;
    GParserBuilder::resetProcessSettings();
    GParserBuilder gpb;
    std::size_t size = 0;
    std::size_t parents = 0;
    gpb.registerFileGroup<std::size_t, std::size_t>(
        "population",
        {"size", "n_parents"},
        std::tuple<std::size_t, std::size_t>{42, 2},
        [&](std::size_t s, std::size_t p) {
            size = s;
            parents = p;
        }
    );
    auto const typo = boost::json::parse(
        R"({ "population": { "siz": { "value": 10 }, "n_parents": { "value": 3 } } })"
    );
    CHECK_THROWS_WITH(
        gpb.loadFromDocument(typo, "group.json"),
        ContainsSubstring(R"(contains the unknown key "population/siz")") &&
            ContainsSubstring(R"(Did you mean "size"?)")
    );
    CHECK(size == 0);

    GParserBuilder::setUnknownKeyIsError(false);
    CHECK_NOTHROW(gpb.loadFromDocument(typo, "group.json"));
    CHECK(size == 42); // the misspelled key is ignored: the default stays
    CHECK(parents == 3);
}

TEST_CASE(
    "GParserBuilder::parseCommandLine: an enumeration is read by name or number",
    "[common][parser-builder]"
) {
    using Gem::Common::SerializationMode;
    GParserBuilder gpb;
    SerializationMode mode = SerializationMode::JSON;
    gpb.registerCLParameter<SerializationMode>("mode", mode, SerializationMode::JSON, "the mode");

    GCommandLine by_name({"--mode=BINARY"});
    gpb.parseCommandLine(by_name.argc(), by_name.argv());
    CHECK(mode == SerializationMode::BINARY);
    GCommandLine by_number({"--mode", "4"});
    gpb.parseCommandLine(by_number.argc(), by_number.argv());
    CHECK(mode == SerializationMode::JSON);
    GCommandLine defaulted({});
    gpb.parseCommandLine(defaulted.argc(), defaulted.argv());
    CHECK(mode == SerializationMode::JSON);

    for(std::string const bad : {"JSN", "2", "PICKLE"}) {
        CAPTURE(bad);
        GCommandLine wrong({"--mode=" + bad});
        try {
            gpb.parseCommandLine(wrong.argc(), wrong.argv());
            FAIL("a value that is no name was accepted");
        }
        catch(GCommandLineError const &e) {
            CHECK_THAT(
                std::string(e.what()),
                ContainsSubstring(
                    "the argument ('" + bad +
                    "') for option '--mode' is not one of the names "
                    "BINARY or JSON (or the number of one)"
                )
            );
            CHECK(std::string_view(e.what()).contains("did you mean JSON?") == (bad == "JSN"));
            // The help names the default by its name and lists the names
            CHECK_THAT(e.usage(), ContainsSubstring("(=JSON)"));
            CHECK_THAT(e.usage(), ContainsSubstring("the mode (one of BINARY or JSON)"));
        }
    }
}

// ---------------------------------------------------------------------------
// The members of a group each have a comment: streamed text goes to the comment of the current
// member, GNextComment() moves to the next one and GCommentLevel(n) to member n. A level beyond
// the last member is refused, so that a comment never lands on no member.

TEST_CASE(
    "GParserBuilder: the comment levels of a group reach their members and stop at the last",
    "[common][parser-builder]"
) {
    auto const cfg = scratchPath("comment_levels.json");
    std::filesystem::remove(cfg);
    GParserBuilder gpb;
    auto &group = gpb.registerFileGroup<int, double>(
        "bounds",
        {"lower", "upper"},
        std::tuple<int, double>{1, 2.},
        [](int, double) {}
    );
    group << "the lower" << GNextComment() << "the upper" << GCommentLevel(0) << " bound";
    CHECK_THROWS_AS(group << GCommentLevel(2), GException);
    group << GCommentLevel(1);
    CHECK_THROWS_AS(group << GNextComment(), GException);

    GParserBuilder::setEmitTimestamp(false);
    gpb.writeConfigFile(cfg);
    GParserBuilder::resetProcessSettings();
    auto const doc = Gem::Common::parseJsonFile(cfg);
    CHECK(doc.at("bounds").at("lower").at("comment") == boost::json::array{"the lower bound"});
    CHECK(doc.at("bounds").at("upper").at("comment") == boost::json::array{"the upper"});
    std::filesystem::remove(cfg);
}

// ---------------------------------------------------------------------------
// A comment is streamed as into a std::ostream: a manipulator applies to the values after it, and
// std::endl breaks the line. A manipulator without effect would show a user another number than
// the one meant (an address in decimal where the text says 0x).

TEST_CASE("GParserBuilder: manipulators format a streamed comment", "[common][parser-builder]") {
    auto const cfg = scratchPath("comment_manipulators.json");
    GParserBuilder gpb;
    int value = 0;
    // NOLINTBEGIN(performance-avoid-endl): std::endl is one of the manipulators tested
    gpb.registerFileParameter<int>("mask", value, 5)
        << "The mask, 0x" << std::hex << 255 << std::dec << " (" << 255 << ")" << std::endl
        << "The flag, " << std::boolalpha << true << ", " << std::setprecision(3) << 0.123456;
    // NOLINTEND(performance-avoid-endl)

    GParserBuilder::setEmitTimestamp(false);
    gpb.writeConfigFile(cfg);
    GParserBuilder::resetProcessSettings();
    CHECK(
        Gem::Common::parseJsonFile(cfg).at("mask").at("comment") ==
        boost::json::array{"The mask, 0xff (255)", "The flag, true, 0.123"}
    );
}
