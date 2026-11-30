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
 * The settings structs of the optimization algorithms: each round-trips through its configuration
 * file and through the serialization of its algorithm, check() refuses what does not fit (and never
 * corrects it), setSettings() and the start of a run check, the factory's configuration file holds
 * the defaults of a default-constructed algorithm, and the factory's command-line limits are set
 * only when they are given.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "common/GCommandLineParser.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GParameterScanFactory.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSimulatedAnnealing.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using Gem::Common::GHmsDuration;

namespace {

/** A fresh path below the temporary directory, removed first */
std::filesystem::path scratch(const std::string &tag) {
    auto base = std::filesystem::temp_directory_path() / "gem_algorithm_settings_tests";
    std::filesystem::create_directories(base);
    auto path = base / (tag + ".json");
    std::filesystem::remove(path);
    return path;
}

/** Changes one setting of an algorithm's own struct (the base's are changed by the caller) */
void changeOwn(OA::GEvolutionaryAlgorithmSettings &s) {
    s.sorting_mode = Gem::Geneva::sortingMode::MUPLUSNU_SINGLEEVAL;
    s.default_population_size = 17; // a member of GParChild's part
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GSimulatedAnnealingSettings &s) {
    s.t0 = 3.5;
    s.growth_rate = 2; // a member of a pair of GParChild's part
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GAntColonyOptimizationSettings &s) {
    s.xi = 0.25;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GConjugateGradientDescentSettings &s) {
    s.gradient_method = OA::gradientMethod::LBFGS;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GGeneralizedSimulatedAnnealingSettings &s) {
    s.n_chains = 3;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GNelderMeadSettings &s) {
    s.rho = 0.25;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GParameterScanSettings &s) {
    s.parameter_options = "s(12)";
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GSepCmaEvolutionStrategySettings &s) {
    s.pareto_mode = true;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GStandardPSO2011Settings &s) {
    s.n_informants = 4;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GSwarmAlgorithmSettings &s) {
    s.default_n_neighborhood_members = 3; // the second member of a pair
}

/** Settings that differ from the defaults in the base's part (a pair, a duration) and their own */
template <typename settings_type>
settings_type changed() {
    settings_type s;
    s.max_iteration = 7;
    s.termination_file = "stop.txt";
    s.terminate_on_file_modification = true;
    s.max_duration = GHmsDuration{std::chrono::seconds(3605)};
    s.cp_serialization_mode = Gem::Common::serializationMode::GEM_BINARY;
    changeOwn(s);
    return s;
}

} // namespace

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "An algorithm's settings round-trip through its file and its serialization",
    "[oa][settings]",
    OA::GEvolutionaryAlgorithm,
    OA::GSimulatedAnnealing,
    OA::GAntColonyOptimization,
    OA::GConjugateGradientDescent,
    OA::GGeneralizedSimulatedAnnealing,
    OA::GNelderMead,
    OA::GParameterScan,
    OA::GSepCmaEvolutionStrategy,
    OA::GStandardPSO2011,
    OA::GSwarmAlgorithm
) {
    using settings_type = typename TestType::settings_type;
    const settings_type values = changed<settings_type>();
    REQUIRE(not(values == settings_type{}));

    SECTION("through the configuration file") {
        const auto path = scratch(std::string(TestType::class_name));
        Gem::Common::writeSettings(path, values);
        CHECK(Gem::Common::readSettings<settings_type>(path) == values);
    }

    SECTION("through the serialization of the algorithm") {
        TestType algorithm;
        algorithm.setSettings(values);
        for(const auto mode :
            {Gem::Common::serializationMode::GEM_BINARY,
             Gem::Common::serializationMode::GEM_JSON}) {
            TestType restored;
            restored.fromString(algorithm.toString(mode), mode);
            CHECK(restored.settings() == values);
        }
    }
}

/******************************************************************************/

TEST_CASE("check() refuses settings that do not fit and does not correct them", "[oa][settings]") {
    SECTION("the base's part: iterations and durations in order, the checkpoint location") {
        OA::GNelderMead nm;
        const auto refused = [&nm](auto change, const char *what) {
            auto s = nm.settings();
            change(s);
            CHECK_THROWS_WITH(nm.setSettings(s), ContainsSubstring(what));
            CHECK(nm.settings() == OA::GNelderMeadSettings{}); // nothing was taken over
        };
        refused([](auto &s) { s.min_iteration = s.max_iteration; }, "minimum number");
        refused(
            [](auto &s) {
                s.max_duration = GHmsDuration{std::chrono::seconds(10)};
                s.min_duration = GHmsDuration{std::chrono::seconds(20)};
            },
            "minimum duration"
        );
        refused([](auto &s) { s.late_return_cap_factor = -1.; }, "negative");
        refused([](auto &s) { s.n_recordbest_global_individuals = 0; }, "recorded");
        refused([](auto &s) { s.cp_base_name = ""; }, "cp_base_name");
        refused([](auto &s) { s.cp_directory = "empty"; }, "cp_directory");
        // A maximum of 0 means no limit, so it is not below the minimum
        auto s = nm.settings();
        s.max_iteration = 0;
        s.min_iteration = 5;
        CHECK_NOTHROW(nm.setSettings(s));
    }

    SECTION("values the former setters corrected are refused now") {
        OA::GConjugateGradientDescentSettings cgd;
        cgd.lbfgs_memory = 0; // was raised to 1
        CHECK_THROWS(cgd.check());
        OA::GSwarmAlgorithmSettings swarm;
        swarm.n_neighborhoods = 0; // was raised to 1
        CHECK_THROWS(swarm.check());
        swarm = OA::GSwarmAlgorithmSettings{};
        swarm.default_n_neighborhood_members = 1; // was raised to 2
        CHECK_THROWS(swarm.check());
    }

    SECTION("sizes the former value constructors replaced are refused, the default is kept") {
        // An algorithm is constructed with its defaults; a size is set through setSettings()
        const auto refused_size = [](auto algorithm, auto change, const std::string &what) {
            const auto defaults = algorithm.settings();
            auto s = algorithm.settings();
            change(s);
            CHECK_THROWS_WITH(algorithm.setSettings(s), ContainsSubstring(what));
            CHECK(algorithm.settings() == defaults);
        };
        refused_size(
            OA::GAntColonyOptimization{},
            [](auto &s) { s.archive_size = 1; },
            "archive size"
        );
        refused_size(OA::GStandardPSO2011{}, [](auto &s) { s.swarm_size = 1; }, "swarm size");
        refused_size(
            OA::GGeneralizedSimulatedAnnealing{},
            [](auto &s) { s.n_chains = 0; },
            "chains"
        );
        refused_size(OA::GNelderMead{}, [](auto &s) { s.n_simplices = 0; }, "simplices");
        refused_size(
            OA::GSwarmAlgorithm{},
            [](auto &s) { s.default_n_neighborhood_members = 1; },
            "members"
        );
        refused_size(
            OA::GConjugateGradientDescent{},
            [](auto &s) { s.n_starting_points = 0; },
            "starting points"
        );
        // The EA's population against its parents: the message names the keys and the rule
        // (it was "Requested size of population is too small :1 5", and only at the start of a run)
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) {
                s.default_population_size = 1;
                s.n_parents = 5;
                s.sorting_mode = Gem::Geneva::sortingMode::MUCOMMANU_SINGLEEVAL;
            },
            "population size 1 (key population.size) is below 2 * n_parents = 10 (key "
            "population.n_parents), which sorting_method MUCOMMANU_SINGLEEVAL needs"
        );
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) {
                s.default_population_size = 5;
                s.n_parents = 5;
                s.sorting_mode = Gem::Geneva::sortingMode::MUPLUSNU_SINGLEEVAL;
            },
            "population size 5 (key population.size) is not above n_parents = 5 (key "
            "population.n_parents), which sorting_method MUPLUSNU_SINGLEEVAL needs"
        );
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) { s.n_parents = 0; },
            "n_parents = 0 (key population.n_parents)"
        );
    }

    SECTION("a derived struct checks its base's part first") {
        OA::GEvolutionaryAlgorithmSettings ea;
        ea.amalgamation_likelihood = 1.5; // GParChild's part
        CHECK_THROWS_WITH(ea.check(), ContainsSubstring("amalgamation"));
        ea = OA::GEvolutionaryAlgorithmSettings{};
        ea.late_return_cap_factor = -2.; // the base's part
        CHECK_THROWS(ea.check());
        OA::GParameterScanSettings ps;
        ps.parameter_options = "d(0, -1., 1., 10, x)";
        CHECK_THROWS(ps.check());
    }

    SECTION("a run checks settings changed through settings()") {
        const std::vector<std::tuple<double, double>> points{{0., 0.}, {1., 1.}, {2., 2.}};
        const Gem::Geneva::Individuals::GLineFitIndividual src(points);
        OA::GEvolutionaryAlgorithm ea;
        ea.push_back(src.clone());
        ea.setAdaptionConfig(src.getAdaptionConfig());
        ea.settings().report_iteration = 0;
        ea.settings().amalgamation_likelihood = -0.5;
        CHECK_THROWS_WITH(ea.optimize(), ContainsSubstring("amalgamation"));
        CHECK(ea.settings().amalgamation_likelihood == -0.5); // refused, not corrected
    }
}

/******************************************************************************/

TEST_CASE(
    "A factory's configuration file holds the defaults of a default-constructed algorithm",
    "[oa][settings]"
) {
    // The instance's values are the registered defaults: a missing file is written with them and
    // read back, so the algorithm the factory produces has them (a parameter scan's own maximum of
    // stall iterations included)
    const auto check_factory = [](auto factory, const auto &defaults) {
        auto produced = factory.get();
        CHECK(
            produced->settings() ==
            static_cast<const OA::GOptimizationAlgorithmSettings &>(defaults)
        );
        return produced;
    };
    {
        const auto path = scratch("factory-ps");
        auto ps = check_factory(OA::GParameterScanFactory(path), OA::GParameterScan().settings());
        CHECK(ps->settings().max_stall_iteration == Gem::Geneva::DEFAULTMAXPARSCANSTALLIT);
        const auto read = Gem::Common::readSettings<OA::GParameterScanSettings>(path);
        CHECK(read == OA::GParameterScan().settings());
    }
    {
        const auto path = scratch("factory-ea");
        check_factory(
            OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>(path),
            OA::GEvolutionaryAlgorithm().settings()
        );
        CHECK(
            Gem::Common::readSettings<OA::GEvolutionaryAlgorithmSettings>(path) ==
            OA::GEvolutionaryAlgorithm().settings()
        );
    }
}

/******************************************************************************/

namespace {

/** Parses @p args with the command-line options of an EA factory */
OA::GOACommandLineSettings parsedLimits(
    OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> &factory,
    std::vector<std::string> args
) {
    Gem::Common::GParserBuilder gpb;
    factory.addCLOptions(gpb);
    args.insert(args.begin(), "prog");
    std::vector<char *> argv;
    for(auto &arg : args) {
        argv.push_back(arg.data());
    }
    static_cast<void>(gpb.parseCommandLine(static_cast<int>(argv.size()), argv.data(), false));
    return factory.commandLineSettings();
}

} // namespace

TEST_CASE("The factory's command-line limits are set only when given", "[oa][settings][factory]") {
    const auto path = scratch("factory-cl");
    using EAFactory = OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>;

    SECTION("not given: none is set, the algorithm keeps its file's settings") {
        EAFactory factory(path);
        const auto limits = parsedLimits(factory, {});
        CHECK(limits == OA::GOACommandLineSettings{});
        CHECK(factory.get()->settings().max_iteration == Gem::Geneva::DEFAULTMAXIT);
    }
    SECTION("given: each overrides its setting, 0 included") {
        EAFactory factory(path);
        const auto limits = parsedLimits(
            factory,
            {"--eaMaxIterations",
             "0",
             "--eaMaxStallIterations",
             "3",
             "--eaMaxSeconds",
             "90",
             "--eaMaxEvaluations",
             "500"}
        );
        CHECK(limits.max_iteration == 0U);
        CHECK(limits.max_seconds == std::chrono::seconds(90));
        const auto ea = factory.get();
        CHECK(ea->settings().max_iteration == 0);
        CHECK(ea->settings().max_stall_iteration == 3);
        CHECK(ea->settings().max_duration == GHmsDuration{std::chrono::seconds(90)});
        CHECK(ea->settings().max_evaluations == 500);
    }
    SECTION("-1 is no longer \"not given\": the unsigned options refuse it") {
        EAFactory factory(path);
        CHECK_THROWS(parsedLimits(factory, {"--eaMaxSeconds", "-1"}));
        EAFactory other(path);
        CHECK_THROWS(parsedLimits(other, {"--eaMaxIterations", "-1"}));
    }
    SECTION("a copy of the factory keeps every limit (the evaluations were not copied)") {
        EAFactory factory(path);
        factory.commandLineSettings().max_evaluations = 5;
        factory.commandLineSettings().max_seconds = std::chrono::seconds(2);
        const EAFactory copy(factory);
        CHECK(copy.commandLineSettings() == factory.commandLineSettings());
    }
}

/******************************************************************************/

TEST_CASE(
    "Simulated annealing starts a run at the start temperature of its settings",
    "[oa][settings][sa]"
) {
    // Regression: the temperature of a new run was the default start temperature; the setting t0 (a
    // configuration file's or one set in code) took effect only after resetToOptimizationStart()
    const std::vector<std::tuple<double, double>> points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Gem::Geneva::Individuals::GLineFitIndividual src(points);
    OA::GSimulatedAnnealing sa;
    sa.push_back(src.clone());
    sa.setAdaptionConfig(src.getAdaptionConfig());
    sa.settings().default_population_size = 6;
    sa.settings().n_parents = 2;
    sa.settings().max_iteration = 2;
    sa.settings().report_iteration = 0;
    sa.settings().t0 = 5.;
    sa.settings().alpha = 0.5;
    sa.optimize();
    // At most one cooling step per iteration, from 5: not the default start temperature's range
    CHECK(sa.getT() <= 5.);
    CHECK(sa.getT() >= 5. * 0.5 * 0.5 * 0.5);
}

TEST_CASE(
    "An algorithm's settings are checked whole through a base reference",
    "[geneva][settings]"
) {
    // A value of the most derived struct (SA's alpha) is refused through the one public check an
    // algorithm offers, also where only a base reference is at hand
    OA::GSimulatedAnnealing sa;
    sa.settings().alpha = 1.5;
    const OA::GOptimizationAlgorithmBase &base = sa;
    CHECK_THROWS_WITH(base.checkSettings(), ContainsSubstring("alpha"));
}
