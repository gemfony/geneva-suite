/**
 * @file GSpeedupMeasurementTests.cpp
 */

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

// The checks of the speed-up benchmarks' measurement: a reference measured on one worker is
// accepted, one whose evaluations ran on two workers is refused, and so is a run of another number
// of iterations than the first run of its measurement.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

// Standard header files go here
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <tuple>

// Geneva header files go here
#include "common/GFactoryT.hpp"
#include "common/GSettings.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"

#include "GSpeedupMeasurement.hpp"

namespace {

using Gem::Geneva::Individuals::GDelayIndividual;
using namespace std::chrono_literals;

/**
 * Three evaluation times without a pause between them: long enough that a second worker takes part
 * of a population, short enough for a unit test
 */
Gem::Geneva::SpeedupMeasurement::Schedule shortSchedule() {
    return {.delays = {20ms, 30ms, 40ms}, .n_measurements = 1, .inter_measurement_delay = 0ms};
}

/**
 * Short runs of the reference's algorithm: a population of 4 (2 parents) for 2 iterations, written
 * where the measurement reads its configuration (the test runs in a directory of its own)
 */
void writeShortRuns() {
    Gem::Geneva::OA::GEvolutionaryAlgorithmSettings settings;
    settings.population_size = 4;
    settings.max_iterations = 2;
    settings.max_stall_iterations = 0;
    const auto file =
        Gem::Common::defaultConfigFile(Gem::Geneva::OA::GEvolutionaryAlgorithm::class_name);
    std::filesystem::create_directories(file.parent_path());
    std::filesystem::remove(file); // writeSettings() does not overwrite
    Gem::Common::writeSettings(file, settings);
}

/// Delay individuals with the default configuration
std::unique_ptr<Gem::Geneva::Genome::GGenome>
delayIndividual(const std::chrono::duration<double> &delay) {
    return GDelayIndividual::create(GDelayIndividual::Config{}, delay);
}

} // namespace

TEST_CASE("GSpeedupMeasurement: a reference on one worker is accepted", "[speedup]") {
    writeShortRuns();
    const auto line =
        Gem::Geneva::SpeedupMeasurement::measureReference(shortSchedule(), delayIndividual);
    CHECK(std::get<2>(line) > 0.);
}

// Guards against a reference whose evaluations overlapped being stored as a serial one.
TEST_CASE(
    "GSpeedupMeasurement: a reference whose evaluations ran on two workers is refused",
    "[speedup]"
) {
    writeShortRuns();
    Gem::Courtier::buildConsumer<Gem::Geneva::Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2},
        Gem::Geneva::consumerModules()
    );
    CHECK_THROWS_WITH(
        Gem::Geneva::SpeedupMeasurement::measureSerialLine(shortSchedule(), delayIndividual),
        Catch::Matchers::ContainsSubstring("ran on 2 threads")
    );
}

TEST_CASE("GSpeedupMeasurement: the stored reference is read back or refused", "[speedup]") {
    using Gem::Geneva::SpeedupMeasurement::readReferenceLine;
    const std::string file = "stored-reference.txt";
    std::filesystem::remove(file);
    CHECK_THROWS_WITH(
        readReferenceLine(file),
        Catch::Matchers::ContainsSubstring("no serial reference in \"" + file)
    );
    const Gem::Geneva::SpeedupMeasurement::Line line{0.1, 0.002, 1. / 3., 0.04};
    Gem::Geneva::SpeedupMeasurement::writeReferenceLine(file, line);
    CHECK(readReferenceLine(file) == line);
    // A decimal comma, a number too few and one too many are no reference
    for(const char *content :
        {"0.1 0.002 0.3 0,04\n", "0.1 0.002 0.3\n", "0.1 0.002 0.3 0.04 1\n"}) {
        std::ofstream(file) << content;
        CHECK_THROWS_WITH(
            readReferenceLine(file),
            Catch::Matchers::ContainsSubstring("no serial reference in \"" + file)
        );
    }
}

// Guards against run times of runs that a criterion ended by chance after different numbers of
// iterations being fitted as if they were comparable.
TEST_CASE(
    "GSpeedupMeasurement: a run of another number of iterations than the first is refused",
    "[speedup]"
) {
    std::optional<std::uint32_t> budget;
    Gem::Geneva::SpeedupMeasurement::requireFixedBudget(budget, 20);
    CHECK(budget == 20U);
    CHECK_NOTHROW(Gem::Geneva::SpeedupMeasurement::requireFixedBudget(budget, 20));
    CHECK_THROWS_WITH(
        Gem::Geneva::SpeedupMeasurement::requireFixedBudget(budget, 76),
        Catch::Matchers::ContainsSubstring("made 76 iterations, the first one 20")
    );
}
