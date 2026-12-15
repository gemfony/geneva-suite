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

// The libFuzzer target of the reader of configuration files: every input is parsed as a JSON
// document (parseJsonString(), comments and trailing commas allowed) and applied to the file
// parameters of a settings struct that holds every kind of value a configuration file can carry
// (GParserBuilder::loadFromDocument(), the reader under readSettings() and parseConfigFile()). The
// reader refuses what it cannot read with a GException; anything else that leaves it (another
// exception, a crash, a read past the end, undefined behaviour) ends the run and keeps the input.
// Two round trips must hold for what is read: a document written with prettyPrintJson() parses to
// the same document, and the values read, written to a file with writeSettings() and read back
// with readSettings(), are the same values.
//
// With GEM_FUZZ_WRITE_SEEDS=<directory> in the environment the program writes the configuration
// files of the default settings and of settings that differ from them in every value (the seeds in
// corpus/) into that directory and ends.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GJsonIO.hpp"
#include "common/GNumberOrAuto.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"

namespace {

using namespace Gem::Common;

/// A settings struct with a member of every kind a configuration file carries
struct FuzzSettings {
    bool flag = false;
    std::int8_t tiny = -3;
    std::uint8_t octet = 200;
    std::size_t count = 7;
    std::int32_t offset = -11;
    double factor = 0.5;
    float ratio = 0.25f;
    std::string name = "name";
    std::filesystem::path file = "dir/file.txt";
    SerializationMode mode = SerializationMode::BINARY;
    std::chrono::milliseconds lease{250};
    std::chrono::seconds ping{15};
    GHmsDuration duration{};
    GNumberOrAuto threads;
    std::optional<std::uint32_t> limit;
    std::optional<std::string> label;
    std::vector<double> start{1., 2.};
    std::vector<std::string> names{"a"};
    std::array<std::int32_t, 3> corner{1, 2, 3};
    double low = -1.;
    double high = 1.;

    static auto keys() {
        return std::make_tuple(
            setting("flag", &FuzzSettings::flag, "A flag"),
            setting("tiny", &FuzzSettings::tiny, "A small signed number"),
            setting("octet", &FuzzSettings::octet, "A small unsigned number"),
            setting("count", &FuzzSettings::count, "A count"),
            setting("offset", &FuzzSettings::offset, "A signed number"),
            setting("factor", &FuzzSettings::factor, "A double"),
            setting("ratio", &FuzzSettings::ratio, "A float"),
            setting("name", &FuzzSettings::name, "A text"),
            setting("file", &FuzzSettings::file, "A path"),
            setting("mode", &FuzzSettings::mode, "An enumeration"),
            setting("lease_ms", &FuzzSettings::lease, "A duration in milliseconds"),
            setting("ping", &FuzzSettings::ping, "A duration in seconds").secondary(),
            setting("duration", &FuzzSettings::duration, "A duration hh:mm:ss"),
            setting("threads", &FuzzSettings::threads, "A number or auto"),
            setting("limit", &FuzzSettings::limit, "A number that may be not set"),
            setting("label", &FuzzSettings::label, "A text that may be not set"),
            setting("start", &FuzzSettings::start, "A list of doubles"),
            setting("names", &FuzzSettings::names, "A list of texts"),
            setting("corner", &FuzzSettings::corner, "Three numbers"),
            settingGroup(
                "range",
                setting("low", &FuzzSettings::low, "The lower end"),
                setting("high", &FuzzSettings::high, "The upper end")
            )
        );
    }

    bool operator==(const FuzzSettings &) const = default;
};

/// The file of the round trip of the values read, in the working directory of the run
const std::filesystem::path ROUND_TRIP_FILE = "round-trip.json";

/**
 * Reads @p input as a configuration file of FuzzSettings. A document it parses must write and
 * parse again to itself; values it reads must write to a file and read back to themselves.
 */
void check(std::string_view input) {
    boost::json::value document;
    try {
        document = parseJsonString(input, "fuzz input");
    }
    catch(const GException &) {
        return; // not JSON
    }
    std::ostringstream written;
    prettyPrintJson(written, document);
    if(parseJsonString(written.str(), "the written document") != document) {
        std::abort(); // a write and a read of the document that do not agree
    }

    FuzzSettings read;
    try {
        GParserBuilder gpb;
        registerFileSettings(gpb, read, FuzzSettings{});
        gpb.loadFromDocument(document, "fuzz input", true);
    }
    catch(const GException &) {
        return; // refused
    }
    std::filesystem::remove(ROUND_TRIP_FILE);
    writeSettings(ROUND_TRIP_FILE, read);
    if(readSettings(ROUND_TRIP_FILE, FuzzSettings{}) != read) {
        std::abort(); // values that do not read back as they were written
    }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    GParserBuilder::setEmitTimestamp(false);
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before the fuzzer starts
    const char *seeds = std::getenv("GEM_FUZZ_WRITE_SEEDS");
    if(seeds != nullptr) {
        const std::filesystem::path dir(seeds);
        writeSettings(dir / "defaults.json", FuzzSettings{});
        writeSettings(
            dir / "values.json",
            FuzzSettings{
                .flag = true,
                .tiny = 5,
                .octet = 7,
                .count = 1000000,
                .offset = 42,
                .factor = -1.0e-300,
                .ratio = 3.5f,
                .name = "a \"quoted\" text\n",
                .file = "/abs/path.json",
                .mode = SerializationMode::JSON,
                .lease = std::chrono::milliseconds(1),
                .ping = std::chrono::seconds(0),
                .duration = GHmsDuration{.value = std::chrono::milliseconds(3723004)},
                .threads = GNumberOrAuto(4.),
                .limit = 10U,
                .label = "label",
                .start = {},
                .names = {"x", "y", ""},
                .corner = {-1, 0, 2147483647},
                .low = 0.125,
                .high = 1.0e300
            }
        );
        std::exit(0); // NOLINT(concurrency-mt-unsafe): no other thread runs yet
    }
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer hands bytes
    check(std::string_view(reinterpret_cast<const char *>(data), size));
    return 0;
}
