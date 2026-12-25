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
 * corrects it), checkSettings() and the start of a run check, the factory's configuration file holds
 * the defaults of a default-constructed algorithm, and the factory's command-line limits are set
 * only when they are given. A key of an earlier version is refused with the key's name now.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "GAdaptionFiles.hpp"
#include "common/GCommandLineParser.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GParentChildAlgorithm.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using Gem::Common::GHmsDuration;

namespace {

using Gem::Common::Testing::scratchPath;

/** Changes one setting of an algorithm's own struct (the base's are changed by the caller) */
void changeOwn(OA::GEvolutionaryAlgorithmSettings &s) {
    s.sorting_mode = Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_SINGLE;
    s.population_size = 17; // a member of GParentChildAlgorithm's part
    s.growth_rate = 2;      // a member of a pair of GParentChildAlgorithm's part
    s.max_population_size = 30;
    s.metropolis_cooling = 0.5;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GAntColonyOptimizationSettings &s) {
    s.xi = 0.25;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GConjugateGradientDescentSettings &s) {
    s.direction_rule = OA::DirectionRule::LBFGS;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GErrorEstimationSettings &s) {
    s.mode = OA::ErrorEstimationMode::MINOS;
    s.ellipse_check = true;
    s.ellipse_tolerance = 0.2;
    s.contour_pairs = {"0,1", " 2 , 0 "}; // lists of strings and numbers
    s.contour_levels = {1., 4., 9.};
    s.contour_points = 12;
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
    s.use_diagonal_cma = false;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GStandardPSO2011Settings &s) {
    s.n_informed = 4;
}
/** @copydoc changeOwn(OA::GEvolutionaryAlgorithmSettings &) */
void changeOwn(OA::GSwarmAlgorithmSettings &s) {
    s.n_neighborhood_members = 3; // the second member of a pair
}

/** Settings that differ from the defaults in the base's part (two optionals, a duration) and their own */
template <typename settings_type>
settings_type changed() {
    settings_type s;
    s.max_iterations = 7;
    s.termination_file = "stop.txt";
    s.quality_threshold = 0.5;
    s.max_duration = GHmsDuration{std::chrono::seconds(3605)};
    s.checkpoint_format = Gem::Common::SerializationMode::BINARY;
    changeOwn(s);
    return s;
}

} // namespace

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "An algorithm's settings round-trip through its file and its serialization",
    "[oa][settings]",
    OA::GEvolutionaryAlgorithm,
    OA::GAntColonyOptimization,
    OA::GConjugateGradientDescent,
    OA::GErrorEstimation,
    OA::GGeneralizedSimulatedAnnealing,
    OA::GNelderMead,
    OA::GParameterScan,
    OA::GSepCmaEvolutionStrategy,
    OA::GStandardPSO2011,
    OA::GSwarmAlgorithm
) {
    using settings_type = TestType::settings_type;
    const auto values = changed<settings_type>();
    REQUIRE(not(values == settings_type{}));

    SECTION("through the configuration file") {
        const auto path = scratchPath(std::string(TestType::class_name) + ".json");
        Gem::Common::writeSettings(path, values);
        CHECK(Gem::Common::readSettings<settings_type>(path) == values);
    }

    SECTION("through the serialization of the algorithm") {
        TestType algorithm;
        algorithm.settings() = values;
        for(const auto mode :
            {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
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
            change(nm.settings());
            CHECK_THROWS_WITH(nm.checkSettings(), ContainsSubstring(what));
            nm.settings() = OA::GNelderMeadSettings{}; // the next case starts from the defaults
        };
        refused(
            [](auto &s) { s.min_iterations = s.max_iterations; },
            "max_iterations is 1000; it must be 0 (no limit) or above min_iterations (1000)"
        );
        refused(
            [](auto &s) {
                s.max_duration = GHmsDuration{std::chrono::seconds(10)};
                s.min_duration = GHmsDuration{std::chrono::seconds(20)};
            },
            "max_duration is 00:00:10; it must be 0 (no limit) or at least min_duration (00:00:20)"
        );
        refused(
            [](auto &s) { s.checkpoint_base_name = ""; },
            "checkpoint.base_name is \"\"; it must not be empty"
        );
        refused(
            [](auto &s) { s.checkpoint_directory = ""; },
            "checkpoint.directory is \"\"; it must not be empty"
        );
        // A maximum of 0 means no limit, so it is not below the minimum
        auto s = nm.settings();
        s.max_iterations = 0;
        s.min_iterations = 5;
        nm.settings() = s;
        CHECK_NOTHROW(nm.checkSettings());
        // No limit on the archives is a choice, not a mistake
        s.n_record_best_individuals = 0;
        nm.settings() = s;
        CHECK_NOTHROW(nm.checkSettings());
    }

    SECTION("values the former setters corrected are refused now") {
        OA::GConjugateGradientDescentSettings cgd;
        cgd.lbfgs_memory = 0; // was raised to 1
        CHECK_THROWS(cgd.check());
        OA::GSwarmAlgorithmSettings swarm;
        swarm.n_neighborhoods = 0; // was raised to 1
        CHECK_THROWS(swarm.check());
        swarm = OA::GSwarmAlgorithmSettings{};
        swarm.n_neighborhood_members = 1; // was raised to 2
        CHECK_THROWS(swarm.check());
    }

    SECTION("sizes the former value constructors replaced are refused, the default is kept") {
        // An algorithm is constructed with its defaults; a size is set through settings()
        const auto refused_size = [](auto algorithm, auto change, const std::string &what) {
            change(algorithm.settings());
            CHECK_THROWS_WITH(algorithm.checkSettings(), ContainsSubstring(what));
        };
        refused_size(
            OA::GAntColonyOptimization{},
            [](auto &s) { s.archive_size = 1; },
            "archive_size is 1; it must be at least 2"
        );
        refused_size(
            OA::GStandardPSO2011{},
            [](auto &s) { s.swarm_size = 1; },
            "swarm_size is 1; it must be at least 2"
        );
        refused_size(
            OA::GGeneralizedSimulatedAnnealing{},
            [](auto &s) { s.n_chains = 0; },
            "n_chains is 0; it must be at least 1"
        );
        refused_size(
            OA::GNelderMead{},
            [](auto &s) { s.n_simplices = 0; },
            "n_simplices is 0; it must be at least 1"
        );
        refused_size(
            OA::GSwarmAlgorithm{},
            [](auto &s) { s.n_neighborhood_members = 1; },
            "neighborhoods.members is 1; it must be at least 2"
        );
        refused_size(
            OA::GConjugateGradientDescent{},
            [](auto &s) { s.n_starting_points = 0; },
            "n_starting_points is 0; it must be at least 1"
        );
        // The EA's population against its parents: the message names the keys and the rule
        // (it was "Requested size of population is too small :1 5", and only at the start of a run)
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) {
                s.population_size = 1;
                s.n_parents = 5;
                s.sorting_mode =
                    Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_SINGLE;
            },
            "population size 1 (key population.size) is below 2 * n_parents = 10 (key "
            "population.n_parents), which sorting_mode MU_COMMA_NU_SINGLE needs"
        );
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) {
                s.population_size = 5;
                s.n_parents = 5;
                s.sorting_mode =
                    Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_SINGLE;
            },
            "population size 5 (key population.size) is not above n_parents = 5 (key "
            "population.n_parents), which sorting_mode MU_PLUS_NU_SINGLE needs"
        );
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) {
                s.population_size = 12;
                s.growth_rate = 2; // max_population_size keeps its default 0
            },
            "growth_rate is 2, but max_population_size (0) is below the population size (12)"
        );
        refused_size(
            OA::GEvolutionaryAlgorithm{},
            [](auto &s) { s.n_parents = 0; },
            "n_parents = 0 (key population.n_parents)"
        );
    }

    SECTION("a derived struct checks its base's part first") {
        OA::GEvolutionaryAlgorithmSettings ea;
        ea.amalgamation_probability = 1.5; // GParentChildAlgorithm's part
        CHECK_THROWS_WITH(
            ea.check(),
            ContainsSubstring("amalgamation_probability is 1.5; it must lie in [0, 1]")
        );
        ea = OA::GEvolutionaryAlgorithmSettings{};
        ea.checkpoint_base_name = ""; // the base's part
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
        ea.setAdaptionConfig(Gem::Tests::lineFitAdaption(src));
        ea.settings().report_interval = 0;
        ea.settings().amalgamation_probability = -0.5;
        CHECK_THROWS_WITH(ea.optimize(), ContainsSubstring("amalgamation_probability is -0.5"));
        CHECK(ea.settings().amalgamation_probability == -0.5); // refused, not corrected
    }
}

/******************************************************************************/

TEST_CASE("The settings of the algorithm bases serialize on their own", "[oa][settings]") {
    for(const auto mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        OA::GOptimizationAlgorithmSettings base;
        base.max_iterations = 77;
        base.min_iterations = 3;
        base.checkpoint_base_name = "base-only";
        OA::GOptimizationAlgorithmSettings restored_base;
        Gem::Common::archiveFromString(
            "settings",
            restored_base,
            Gem::Common::archiveToString("settings", base, mode),
            mode
        );
        CHECK(restored_base == base);

        OA::GParentChildSettings par_child;
        par_child.amalgamation_probability = 0.25;
        par_child.max_iterations = 55;
        OA::GParentChildSettings restored_par_child;
        Gem::Common::archiveFromString(
            "settings",
            restored_par_child,
            Gem::Common::archiveToString("settings", par_child, mode),
            mode
        );
        CHECK(restored_par_child == par_child);
    }
}

/******************************************************************************/

TEST_CASE(
    "check() names the key and the value and the rule of every range it refuses",
    "[oa][settings][usermistake]"
) {
    // Each settings struct is checked on its own: a message is the key as the configuration file
    // spells it, the value the file gave and what the value must be
    const auto refused =
        []<typename settings_type>(settings_type settings, auto change, const std::string &what) {
            change(settings);
            CHECK_THROWS_WITH(settings.check(), ContainsSubstring(what));
        };

    SECTION("ant colony optimization") {
        using S = OA::GAntColonyOptimizationSettings;
        refused(S{}, [](S &s) { s.archive_size = 1; }, "archive_size is 1; it must be at least 2");
        refused(S{}, [](S &s) { s.n_ants = 0; }, "n_ants is 0; it must be at least 1");
        refused(S{}, [](S &s) { s.q = 0.; }, "q is 0; it must be at least 1e-150");
        refused(S{}, [](S &s) { s.q = 1e-165; }, "q is 1e-165; it must be at least 1e-150");
        refused(S{}, [](S &s) { s.xi = -1.; }, "xi is -1; it must be > 0");
    }
    SECTION("conjugate gradient descent") {
        using S = OA::GConjugateGradientDescentSettings;
        refused(
            S{},
            [](S &s) { s.finite_step = 0.; },
            "finite_step is 0; it must lie in ]0, 1000]"
        );
        refused(
            S{},
            [](S &s) { s.finite_step = 1001.; },
            "finite_step is 1001; it must lie in ]0, 1000]"
        );
        refused(
            S{},
            [](S &s) { s.first_step = -1.; },
            "first_step is -1; it must lie in ]0, 1000]"
        );
        refused(S{}, [](S &s) { s.lbfgs_memory = 0; }, "lbfgs_memory is 0; it must be at least 1");
    }
    SECTION("error estimation") {
        using S = OA::GErrorEstimationSettings;
        refused(S{}, [](S &s) { s.first_step = 0.; }, "first_step is 0; it must lie in ]0, 1000]");
        refused(
            S{},
            [](S &s) { s.error_definition = 0.; },
            "error_definition is 0; it must be > 0"
        );
        refused(
            S{},
            [](S &s) { s.max_full_dimension = 0; },
            "max_full_dimension is 0; it must be at least 1"
        );
        // The estimate is one iteration; a minimum of more would repeat it
        refused(S{}, [](S &s) { s.min_iterations = 2; }, "min_iterations (2) must be at most 1");
        refused(
            S{},
            [](S &s) { s.min_duration = GHmsDuration{std::chrono::seconds(1)}; },
            "min_duration 0"
        );
        refused(
            S{},
            [](S &s) { s.ellipse_tolerance = 0.; },
            "ellipse_tolerance is 0; it must be > 0"
        );
        refused(
            S{},
            [](S &s) { s.contour_points = 3; },
            "contour_points is 3; it must be at least 4"
        );
        refused(
            S{},
            [](S &s) { s.contour_levels = {1., 0.}; },
            "a level of contour_levels is 0; each must be > 0"
        );
        // A pair is two different indices separated by a comma
        for(const char *entry : {"0", "0,0", "a,1", "0,1,2", "-1,2", ","}) {
            CAPTURE(entry);
            refused(
                S{},
                [entry](S &s) { s.contour_pairs = {"0,1", entry}; },
                "each entry must be \"i,j\" with two different parameter indices"
            );
        }
        refused(
            S{},
            [](S &s) {
                s.contour_pairs = {"0,1"};
                s.mode = OA::ErrorEstimationMode::DIAGONAL;
            },
            "contour_pairs needs the full Hessian"
        );
        S pairs;
        pairs.contour_pairs = {"0,1", " 3 ,2"};
        CHECK(
            pairs.contourIndexPairs() ==
            std::vector<std::pair<std::size_t, std::size_t>>{{0, 1}, {3, 2}}
        );
    }
    SECTION("generalized simulated annealing") {
        using S = OA::GGeneralizedSimulatedAnnealingSettings;
        refused(S{}, [](S &s) { s.qv = 3.; }, "qv is 3; it must lie in [1, 3[");
        refused(S{}, [](S &s) { s.qv = 0.5; }, "qv is 0.5; it must lie in [1, 3[");
        refused(S{}, [](S &s) { s.t0 = -1.; }, "t0 is -1; it must be >= 0");
        refused(
            S{},
            [](S &s) { s.cooling_timescale = 0.5; },
            "cooling_timescale is 0.5; it must be >= 1"
        );
    }
    SECTION("Nelder-Mead, and the threshold of every algorithm") {
        using S = OA::GNelderMeadSettings;
        // Guards against a run that ends after its second iteration, as if a threshold were reached
        refused(
            S{},
            [](S &s) { s.quality_threshold = std::numeric_limits<double>::quiet_NaN(); },
            "quality_threshold is not a number (NaN)"
        );
        refused(S{}, [](S &s) { s.alpha = 0.; }, "alpha is 0; it must be > 0");
        refused(S{}, [](S &s) { s.gamma = 1.; }, "gamma is 1; it must be > 1");
        refused(S{}, [](S &s) { s.rho = 1.; }, "rho is 1; it must lie in ]0, 1[");
        refused(S{}, [](S &s) { s.sigma = 0.; }, "sigma is 0; it must lie in ]0, 1[");
        refused(S{}, [](S &s) { s.initial_edge = 0.; }, "initial_edge is 0; it must be > 0");
    }
    SECTION("separable CMA evolution strategy") {
        using S = OA::GSepCmaEvolutionStrategySettings;
        refused(S{}, [](S &s) { s.initial_sigma = 0.; }, "initial_sigma is 0; it must be > 0");
    }
    SECTION("the Metropolis replacement of the evolutionary algorithm") {
        using S = OA::GEvolutionaryAlgorithmSettings;
        refused(
            S{},
            [](S &s) { s.metropolis_temperature = 0.; },
            "metropolis_temperature is 0; it must be > 0"
        );
        refused(
            S{},
            [](S &s) { s.metropolis_cooling = 1.; },
            "metropolis_cooling is 1; it must lie in ]0, 1["
        );
    }
    SECTION("particle swarm 2011") {
        using S = OA::GStandardPSO2011Settings;
        refused(S{}, [](S &s) { s.n_informed = 0; }, "n_informed is 0; it must be at least 1");
    }
    SECTION("swarm") {
        using S = OA::GSwarmAlgorithmSettings;
        refused(S{}, [](S &s) { s.n_neighborhoods = 0; }, "neighborhoods.count is 0; it must be");
        refused(
            S{},
            [](S &s) { s.velocity_range_fraction = 0.; },
            "velocity_range_fraction is 0; it must lie in ]0, 1]"
        );
    }
    SECTION("the checkpoint directory of the base names a file") {
        const auto file = scratchPath("checkpoint-directory-is-a-file");
        std::ofstream(file) << "x";
        OA::GNelderMeadSettings s;
        s.checkpoint_directory = file;
        OA::GNelderMead nm;
        nm.settings() = s;
        CHECK_THROWS_WITH(
            nm.checkSettings(),
            ContainsSubstring(
                "checkpoint.directory is \"" + file.string() +
                "\"; it must be a directory, but the path exists and is none"
            )
        );
    }
}

/******************************************************************************/

namespace {

/**
 * Checks that a file of @p settings_type that holds the entry @p former_entry is refused with a
 * message that calls the key @p key
 */
template <typename settings_type>
void formerKeyRefused(const std::string &former_entry, const std::string &key) {
    CAPTURE(former_entry);
    const auto path = scratchPath("former_key.json");
    std::ofstream(path) << "{ " << former_entry << " }";
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<settings_type>(path),
        ContainsSubstring("is called \"" + key + "\" now")
    );
    std::filesystem::remove(path);
}

} // namespace

// Guards against a key that has a new name being dropped from the description, so that the file of a
// user who comes from an earlier version is refused without the name to write.
TEST_CASE("A key of an earlier version is refused with its name now", "[oa][settings]") {
    formerKeyRefused<OA::GEvolutionaryAlgorithmSettings>(
        R"("recombination_method": { "value": "RANDOM" })",
        "parent_choice"
    );
    formerKeyRefused<OA::GEvolutionaryAlgorithmSettings>(
        R"("submission": { "min_returned_share": { "value": 0.5 } })",
        "submission/min_evaluated_share"
    );
    formerKeyRefused<OA::GSwarmAlgorithmSettings>(
        R"("velocity_range_percentage": { "value": 0.2 })",
        "velocity_range_fraction"
    );
    formerKeyRefused<OA::GStandardPSO2011Settings>(
        R"("n_informants": { "value": 4 })",
        "n_informed"
    );
    formerKeyRefused<OA::GGeneralizedSimulatedAnnealingSettings>(
        R"("reannealing_steps": { "value": 4 })",
        "reannealing_threshold"
    );
    formerKeyRefused<OA::GConjugateGradientDescentSettings>(
        R"("step_size": { "value": 0.2 })",
        "first_step"
    );
    formerKeyRefused<OA::GConjugateGradientDescentSettings>(
        R"("gradient_method": { "value": "LBFGS" })",
        "direction_rule"
    );
    formerKeyRefused<OA::GErrorEstimationSettings>(
        R"("finite_step": { "value": 0.2 })",
        "first_step"
    );
}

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
        const auto path = scratchPath("factory-ps.json");
        auto ps = check_factory(
            OA::GOptimizationAlgorithmFactoryT<OA::GParameterScan>(path),
            OA::GParameterScan().settings()
        );
        CHECK(ps->settings().max_stall_iterations == Gem::Geneva::DEFAULT_MAX_PAR_SCAN_STALL_IT);
        const auto read = Gem::Common::readSettings<OA::GParameterScanSettings>(path);
        CHECK(read == OA::GParameterScan().settings());
    }
    {
        const auto path = scratchPath("factory-ea.json");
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

TEST_CASE(
    "The Metropolis replacement starts a run at the start temperature of its settings",
    "[oa][settings]"
) {
    // The setting metropolis_temperature (a configuration file's or one set in code) is the
    // temperature of a new run, not only after resetToOptimizationStart()
    const std::vector<std::tuple<double, double>> points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Gem::Geneva::Individuals::GLineFitIndividual src(points);
    OA::GEvolutionaryAlgorithm ea;
    ea.push_back(src.clone());
    ea.setAdaptionConfig(Gem::Tests::lineFitAdaption(src));
    ea.settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
    ea.settings().population_size = 6;
    ea.settings().n_parents = 2;
    ea.settings().max_iterations = 2;
    ea.settings().report_interval = 0;
    ea.settings().metropolis_temperature = 5.;
    ea.settings().metropolis_cooling = 0.5;
    ea.optimize();
    // At most one cooling step per iteration, from 5: not the default start temperature's range
    CHECK(ea.metropolisTemperature() <= 5.);
    CHECK(ea.metropolisTemperature() >= 5. * 0.5 * 0.5 * 0.5);
}

TEST_CASE(
    "An algorithm's settings are checked whole through a base reference",
    "[geneva][settings]"
) {
    // A value of the most derived struct (the EA's metropolis_cooling) is refused through the one
    // public check an algorithm offers, also where only a base reference is at hand
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().metropolis_cooling = 1.5;
    const OA::GOptimizationAlgorithmBase &base = ea;
    CHECK_THROWS_WITH(base.checkSettings(), ContainsSubstring("metropolis_cooling"));
}
