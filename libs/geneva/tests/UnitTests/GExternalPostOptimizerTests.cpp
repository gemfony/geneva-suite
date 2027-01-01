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
 * @brief Tests of GExternalPostOptimizer against small sh scripts as the external program: the
 * individual takes the program's best unless it is worse; a program that fails, is ended or hands back
 * no usable best makes the post-processing fail and leaves the individual as it was; the
 * post-optimizer travels with its individual. The runs of a real Geneva program are the tests of the
 * example external-post-optimization.
 */

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GStopRequest.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/genome/GIndividualFile.hpp"
#include "geneva/oa/GExternalPostOptimizer.hpp"

#include "GSphereTestIndividual.hpp"
#include "GStopCase.hpp"

using namespace Gem::Geneva;
using Catch::Matchers::ContainsSubstring;
using Gem::Common::Testing::GScratchDirectory;

namespace {

namespace Fs = std::filesystem;
using GSphere3 = Tests::GFlatSphereT<3>;

/******************************************************************************/
/**
 * @brief Settings that run an sh script as the program, in the working directory; the script gets
 * --start_individual <file> --best_individual <file> as $1 to $4
 * @param body The script after its first line
 * @return The settings
 */
GExternalPostOptimizerSettings scriptSettings(const std::string &body) {
    const Fs::path program = Fs::absolute("program.sh");
    {
        std::ofstream out(program);
        out << "#!/bin/sh\n" << body;
    }
    Fs::permissions(program, Fs::perms::owner_all, Fs::perm_options::add);
    GExternalPostOptimizerSettings settings;
    settings.program = program;
    settings.run_directory = Fs::absolute("runs");
    settings.config_directory.clear(); // the scripts read no configuration
    return settings;
}

/**
 * @brief An evaluated sphere individual at the given point
 * @param values The parameter values @return The individual
 */
GSphere3 evaluatedAt(const std::vector<double> &values) {
    GSphere3 ind;
    ind.setParameterValues<double>(values);
    ind.process();
    return ind;
}

/** @brief The fitness of the prepared best, which is not the sphere value of its parameters */
constexpr double PROGRAM_FITNESS = 2.;

/**
 * @brief Writes a sphere individual at (0.1, 0.2, 0.3) to the file "prepared.json", as a program
 * writes its best, evaluated by the program
 * @param fitness The fitness the program found
 * @param max_mode The direction of the program's optimization
 * @return The file's absolute path
 */
Fs::path preparedBest(
    double fitness = PROGRAM_FITNESS,
    Gem::Geneva::MaxMode max_mode = Gem::Geneva::MaxMode::MINIMIZE
) {
    const Fs::path file = Fs::absolute("prepared.json");
    GSphere3 best;
    best.settings().max_mode = max_mode;
    best.setParameterValues<double>(std::vector<double>{0.1, 0.2, 0.3});
    best.process([fitness](const Genome::GGenome &) { return std::vector<double>{fitness}; });
    Genome::writeIndividualFile(file, best);
    return file;
}

/**
 * @brief Whether the run directories of the settings were all removed
 * @param settings The settings @return true if none is left
 */
bool noRunLeft(const GExternalPostOptimizerSettings &settings) {
    return not Fs::exists(settings.run_directory) or Fs::is_empty(settings.run_directory);
}

} // namespace

/******************************************************************************/

TEST_CASE(
    "GExternalPostOptimizer gives the individual the parameters and the fitness of the program's "
    "best",
    "[geneva][post-optimizer]"
) {
    const GScratchDirectory dir("geneva-external-post-optimizer-best");
    const Fs::path prepared = preparedBest();
    // The script keeps what it was given and hands back the prepared best
    GExternalPostOptimizer post(scriptSettings(
        "cp \"$2\" " + Fs::absolute("seen-start.json").string() + "\ncp " + prepared.string() +
        " \"$4\"\n"
    ));

    GSphere3 ind = evaluatedAt({3., 3., 3.});
    REQUIRE(ind.rawFitness(0) == 27.);
    CHECK(post(ind));
    CHECK(ind.is_processed());
    CHECK(ind.parameterValues<double>() == std::vector<double>{0.1, 0.2, 0.3});
    // The fitness the program found, not one evaluated here
    CHECK(ind.rawFitness(0) == PROGRAM_FITNESS);
    CHECK(noRunLeft(post.settings()));

    // The program started from a due copy of the individual, without a post-processor
    const auto start = Genome::readIndividualFile("seen-start.json");
    CHECK(start->is_due_for_processing());
    CHECK(start->postProcessor() == nullptr);
    CHECK(start->parameterValues<double>() == std::vector<double>{3., 3., 3.});
}

/******************************************************************************/

TEST_CASE(
    "GExternalPostOptimizer takes the program's best only if it is not worse",
    "[geneva][post-optimizer]"
) {
    // A program need not evaluate its start, as a parameter scan does not. Guards against an individual
    // that is replaced by a worse one, with a log line at the most.
    using enum Gem::Geneva::MaxMode;
    constexpr double WORST = std::numeric_limits<double>::max();
    struct Case {
        Gem::Geneva::MaxMode max_mode;
        double own;
        double of_the_program;
        bool taken;
    };
    auto const c = GENERATE(
        Case{.max_mode = MINIMIZE, .own = 27., .of_the_program = 26., .taken = true},
        Case{.max_mode = MINIMIZE, .own = 27., .of_the_program = 27., .taken = true},
        Case{.max_mode = MINIMIZE, .own = 27., .of_the_program = 28., .taken = false},
        Case{.max_mode = MAXIMIZE, .own = 27., .of_the_program = 28., .taken = true},
        Case{.max_mode = MAXIMIZE, .own = 27., .of_the_program = 26., .taken = false},
        // Without a value: the worst case
        Case{.max_mode = MINIMIZE, .own = 27., .of_the_program = WORST, .taken = false},
        Case{.max_mode = MAXIMIZE, .own = 27., .of_the_program = -WORST, .taken = false},
        Case{.max_mode = MINIMIZE, .own = WORST, .of_the_program = 1e9, .taken = true}
    );
    CAPTURE(c.own, c.of_the_program, c.taken);
    const GScratchDirectory dir("geneva-external-post-optimizer-worse");
    GExternalPostOptimizer post(
        scriptSettings("cp " + preparedBest(c.of_the_program, c.max_mode).string() + " \"$4\"\n")
    );
    GSphere3 ind;
    ind.settings().max_mode = c.max_mode;
    ind.setParameterValues<double>(std::vector<double>{3., 3., 3.});
    ind.process([&c](const Genome::GGenome &) { return std::vector<double>{c.own}; });

    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    CHECK(post(ind));
    GEM_LOGGER.resetLogTargets();
    CHECK(ind.is_processed());
    CHECK(ind.rawFitness(0) == (c.taken ? c.of_the_program : c.own));
    CHECK(
        ind.parameterValues<double>() ==
        (c.taken ? std::vector<double>{0.1, 0.2, 0.3} : std::vector<double>{3., 3., 3.})
    );
    CHECK(log->messagesWith({"the individual stays as it is"}).size() == (c.taken ? 0 : 1));
    CHECK(noRunLeft(post.settings()));
}

/******************************************************************************/

TEST_CASE(
    "GExternalPostOptimizer fails and leaves the individual as it was when the program hands back "
    "no usable best",
    "[geneva][post-optimizer]"
) {
    const GScratchDirectory dir("geneva-external-post-optimizer-failure");
    const Fs::path prepared = preparedBest();
    const Fs::path other_class = Fs::absolute("other-class.json");
    {
        Tests::GFlatSphereT<2> two;
        two.process();
        Genome::writeIndividualFile(other_class, two);
    }

    std::string script;
    std::string expected;
    GExternalPostOptimizerSettings settings;
    SECTION("the program exits with an error after writing its best") {
        script = "cp " + prepared.string() + " \"$4\"\necho broken\nexit 3\n";
        expected = "exited with status 3";
    }
    SECTION("the program writes no output for longer than its output silence limit") {
        script = "exec sleep 30\n";
        settings.output_silence_limit.value = std::chrono::seconds(1);
        expected = "output silence limit";
    }
    SECTION("the program runs past its time limit") {
        script = "exec sleep 30\n";
        settings.time_limit.value = std::chrono::seconds(1);
        expected = "the time limit of 1 s was reached";
    }
    SECTION("the program ends without writing a best") {
        script = "exit 0\n";
        expected = "without a best individual";
    }
    SECTION("the program writes a part of its best only") {
        script = "head -c 200 " + prepared.string() + " > \"$4\"\n";
        expected = "cannot be read";
    }
    SECTION("the program hands back an individual of another class") {
        script = "cp " + other_class.string() + " \"$4\"\n";
        expected = "of the class";
    }

    auto const from_script = scriptSettings(script);
    settings.program = from_script.program;
    settings.run_directory = from_script.run_directory;
    settings.config_directory = from_script.config_directory;

    // Called directly, and as the post-processor of the individual's processing: there it is an
    // error of the processing, and the individual is reported as failed
    GExternalPostOptimizer post(settings);
    GSphere3 ind = evaluatedAt({3., 3., 3.});
    auto const started = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH(post(ind), ContainsSubstring(expected));
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(20));
    CHECK(ind.parameterValues<double>() == std::vector<double>{3., 3., 3.});
    CHECK(ind.rawFitness(0) == 27.);

    GSphere3 processed;
    processed.setParameterValues<double>(std::vector<double>{3., 3., 3.});
    processed.registerPostProcessor(std::make_unique<GExternalPostOptimizer>(settings));
    CHECK_THROWS_WITH(processed.process(), ContainsSubstring(expected));
    CHECK(processed.has_errors());
    CHECK(processed.parameterValues<double>() == std::vector<double>{3., 3., 3.});
    CHECK(noRunLeft(settings));
}

/******************************************************************************/

TEST_CASE(
    "GExternalPostOptimizer gives each run the configuration directory as it is then and the "
    "overrides",
    "[geneva][post-optimizer]"
) {
    // Guards against a configuration copied once (at the build): a change of config/ after it must
    // reach the next run
    const GScratchDirectory dir("geneva-external-post-optimizer-config");
    const Fs::path seen = Fs::absolute("seen.json");
    // The script keeps the configuration of its run and hands back no best
    auto settings = scriptSettings("cp config/T.json " + seen.string() + "\nexit 1\n");
    settings.config_directory = "config";
    settings.config_overrides = "overrides.json";
    Fs::create_directories("config");
    std::ofstream("config/T.json") << R"({ "k": { "value": 1 }, "m": { "value": "a" } })";
    std::ofstream("overrides.json") << R"({ "T.json": { "k": 2 } })";
    const GExternalPostOptimizer post(settings);

    auto const run = [&post, &seen] {
        GSphere3 ind = evaluatedAt({3., 3., 3.});
        CHECK_THROWS(GExternalPostOptimizer(post)(ind));
        return Gem::Common::parseJsonFile(seen);
    };
    auto const first = run();
    CHECK(first.at("k").at("value").to_number<int>() == 2);
    CHECK(first.at("m").at("value").as_string() == "a");

    // Changed after the post-optimizer was made: the next run sees it
    std::ofstream("config/T.json") << R"({ "k": { "value": 1 }, "m": { "value": "b" } })";
    auto const second = run();
    CHECK(second.at("k").at("value").to_number<int>() == 2);
    CHECK(second.at("m").at("value").as_string() == "b");

    // An override of a file the directory does not hold is refused
    std::ofstream("overrides.json") << R"({ "Nope.json": { "k": 2 } })";
    GSphere3 ind = evaluatedAt({3., 3., 3.});
    CHECK_THROWS_WITH(GExternalPostOptimizer(post)(ind), ContainsSubstring("holds no Nope.json"));
    CHECK(ind.parameterValues<double>() == std::vector<double>{3., 3., 3.});
}

/******************************************************************************/

TEST_CASE("GExternalPostOptimizer travels with its individual", "[geneva][post-optimizer]") {
    GExternalPostOptimizerSettings settings;
    settings.program = "./GExternalPostOptimization";
    settings.options = "--consumer batch";
    settings.config_directory = "./other-config";
    settings.config_overrides = "./post-optimization.json";
    settings.template_directory = ".";
    settings.time_limit.value = std::chrono::minutes(5);
    settings.end_on_stop_request = false;

    GSphere3 ind;
    ind.registerPostProcessor(std::make_unique<GExternalPostOptimizer>(settings));
    const auto copy = Genome::individualFromText(Genome::individualText(ind), "the test");
    const auto *const post = dynamic_cast<const GExternalPostOptimizer *>(copy->postProcessor());
    REQUIRE(post != nullptr);
    const auto travelled = post->settings();
    CHECK(travelled.program == settings.program);
    CHECK(travelled.options == settings.options);
    CHECK(travelled.config_directory == settings.config_directory);
    CHECK(travelled.config_overrides == settings.config_overrides);
    CHECK(travelled.template_directory == settings.template_directory);
    CHECK(travelled.run_directory == settings.run_directory);
    CHECK(travelled.time_limit == settings.time_limit);
    CHECK(travelled.output_silence_limit == settings.output_silence_limit);
    CHECK(travelled.end_on_stop_request == settings.end_on_stop_request);

    // A post-optimizer needs a program
    CHECK_THROWS_WITH(
        GExternalPostOptimizer(GExternalPostOptimizerSettings{}),
        ContainsSubstring("no program")
    );
}

/******************************************************************************/

TEST_CASE(
    "GExternalPostOptimizer: a program ended by a stop request leaves the individual as it was",
    "[.post-optimizer-stop]"
) {
    if(not Gem::Tests::inProcessOfItsOwn("[.post-optimizer-stop]")) {
        return;
    }
    const GScratchDirectory dir("geneva-external-post-optimizer-stop");
    // The program asks for the stop itself, while it runs, and writes a best that must not be taken
    const GExternalPostOptimizer post(scriptSettings(
        "cp " + preparedBest().string() + " \"$4\"\nkill -USR1 $PPID\nexec sleep 30\n"
    ));
    Gem::Common::installStopHandlers();

    GSphere3 ind;
    ind.setParameterValues<double>(std::vector<double>{3., 3., 3.});
    ind.registerPostProcessor(std::make_unique<GExternalPostOptimizer>(post));
    auto const started = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH(ind.process(), ContainsSubstring("was ended by a stop request"));
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(20));
    CHECK(ind.has_errors());
    CHECK(ind.parameterValues<double>() == std::vector<double>{3., 3., 3.});
}

/******************************************************************************/
