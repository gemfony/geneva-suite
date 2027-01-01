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
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "GAdaptionFiles.hpp"
#include "common/GCommandLineParser.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GSettingsKeyTests.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GExternalPostOptimizer.hpp"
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
    s.direction_rule = OA::DirectionRule::CONJUGATE_DY;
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
void changeOwn(OA::GCmaEvolutionStrategySettings &s) {
    s.lambda = 12;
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
    OA::GCmaEvolutionStrategy,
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
    SECTION("the constant of the automatic rates of the evolutionary algorithm") {
        using S = OA::GEvolutionaryAlgorithmSettings;
        for(double const c : {0., -1.}) {
            refused(
                S{},
                [c](S &s) { s.learning_rate_c = c; },
                std::format("learning_rate_c is {}; it must be > 0", c)
            );
        }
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
    formerKeyRefused<OA::GNelderMeadSettings>(
        R"("restart_threshold": { "value": 4 })",
        "rebuild_threshold"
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

// The key a user writes reaches the member it names: of two members of one type exchanged between
// their keys the run would take each value for the other, without a word.
TEST_CASE("Each key of the algorithms' settings holds its member", "[oa][settings]") {
    using Gem::Common::Testing::checkSettingKeys;
    // The keys every algorithm has, and those a struct adds
    auto const check_with_common = []<typename S>(std::type_identity<S>, auto const &...own) {
        checkSettingKeys<S>(
            std::pair("n_adaption_threads", &S::n_adaption_threads),
            std::pair("max_iterations", &S::max_iterations),
            std::pair("min_iterations", &S::min_iterations),
            std::pair("max_stall_iterations", &S::max_stall_iterations),
            std::pair("max_evaluations", &S::max_evaluations),
            std::pair("termination_file", &S::termination_file),
            std::pair("report_interval", &S::report_interval),
            std::pair("n_record_best_individuals", &S::n_record_best_individuals),
            std::pair("checkpoint/interval", &S::checkpoint_interval),
            std::pair("checkpoint/directory", &S::checkpoint_directory),
            std::pair("checkpoint/base_name", &S::checkpoint_base_name),
            std::pair("checkpoint/overwrite", &S::checkpoint_overwrite),
            std::pair("checkpoint/format", &S::checkpoint_format),
            std::pair("quality_threshold", &S::quality_threshold),
            std::pair("max_duration", &S::max_duration),
            std::pair("min_duration", &S::min_duration),
            std::pair("emit_termination_reason", &S::emit_termination_reason),
            std::pair("on_unresolved", &S::on_unresolved),
            own...
        );
    };
    {
        using S = OA::GOptimizationAlgorithmSettings;
        check_with_common(
            std::type_identity<S>{},
            std::pair("restarts/max_restarts", &S::max_restarts)
        );
    }
    {
        using S = OA::GGrowingPopulationSettings;
        checkSettingKeys<S, OA::GOptimizationAlgorithmSettings>(
            std::pair("restarts/population_growth", &S::population_growth)
        );
    }
    {
        using S = OA::GParentChildSettings;
        checkSettingKeys<S, OA::GGrowingPopulationSettings>(
            std::pair("amalgamation_probability", &S::amalgamation_probability),
            std::pair("population/size", &S::population_size),
            std::pair("population/n_parents", &S::n_parents),
            std::pair("parent_choice", &S::parent_choice),
            std::pair("population_growth/growth_rate", &S::growth_rate),
            std::pair("population_growth/max_population_size", &S::max_population_size),
            std::pair("stall_counter_threshold", &S::stall_counter_threshold)
        );
    }
    {
        using S = OA::GEvolutionaryAlgorithmSettings;
        checkSettingKeys<S, OA::GParentChildSettings>(
            std::pair("sorting_mode", &S::sorting_mode),
            std::pair("step_control", &S::step_control),
            std::pair("learning_rate_c", &S::learning_rate_c),
            std::pair("recombine_sigma", &S::recombine_sigma),
            std::pair("metropolis_temperature", &S::metropolis_temperature),
            std::pair("metropolis_cooling", &S::metropolis_cooling),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GAntColonyOptimizationSettings;
        checkSettingKeys<S, OA::GOptimizationAlgorithmSettings>(
            std::pair("archive_size", &S::archive_size),
            std::pair("n_ants", &S::n_ants),
            std::pair("q", &S::q),
            std::pair("xi", &S::xi),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GConjugateGradientDescentSettings;
        checkSettingKeys<S, OA::GOptimizationAlgorithmSettings>(
            std::pair("n_starting_points", &S::n_starting_points),
            std::pair("finite_step", &S::finite_step),
            std::pair("first_step", &S::first_step),
            std::pair("direction_rule", &S::direction_rule),
            std::pair("lbfgs_memory", &S::lbfgs_memory),
            std::pair("central_differences", &S::central_differences),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S =
            OA::GErrorEstimationSettings; // which cannot begin anew, and has no group restarts
        check_with_common(
            std::type_identity<S>{},
            std::pair("mode", &S::mode),
            std::pair("error_definition", &S::error_definition),
            std::pair("first_step", &S::first_step),
            std::pair("max_full_dimension", &S::max_full_dimension),
            std::pair("result_file", &S::result_file),
            std::pair("ellipse_check", &S::ellipse_check),
            std::pair("ellipse_tolerance", &S::ellipse_tolerance),
            std::pair("contour_pairs", &S::contour_pairs),
            std::pair("contour_levels", &S::contour_levels),
            std::pair("contour_points", &S::contour_points),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GGeneralizedSimulatedAnnealingSettings;
        checkSettingKeys<S, OA::GOptimizationAlgorithmSettings>(
            std::pair("n_chains", &S::n_chains),
            std::pair("qv", &S::qv),
            std::pair("qa", &S::qa),
            std::pair("t0", &S::t0),
            std::pair("reannealing_threshold", &S::reannealing_threshold),
            std::pair("cooling_timescale", &S::cooling_timescale),
            std::pair("cooling", &S::cooling),
            std::pair("alpha", &S::alpha),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GNelderMeadSettings;
        checkSettingKeys<S, OA::GOptimizationAlgorithmSettings>(
            std::pair("n_simplices", &S::n_simplices),
            std::pair("alpha", &S::alpha),
            std::pair("gamma", &S::gamma),
            std::pair("rho", &S::rho),
            std::pair("sigma", &S::sigma),
            std::pair("initial_edge", &S::initial_edge),
            std::pair("rebuild_threshold", &S::rebuild_threshold),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GParameterScanSettings; // which cannot begin anew, and has no group restarts
        check_with_common(
            std::type_identity<S>{},
            std::pair("population/size", &S::population_size),
            std::pair("parameter_options", &S::parameter_options),
            std::pair("scan_mode", &S::scan_mode),
            std::pair("scan_sigma", &S::scan_sigma),
            std::pair("scan_sigma_absolute", &S::scan_sigma_absolute),
            std::pair("scan_flip_probability", &S::scan_flip_probability),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GSepCmaEvolutionStrategySettings;
        checkSettingKeys<S, OA::GGrowingPopulationSettings>(
            std::pair("lambda", &S::lambda),
            std::pair("initial_sigma", &S::initial_sigma),
            std::pair("submission", &S::submission),
            std::pair("mu", &S::mu),
            std::pair("use_diagonal_cma", &S::use_diagonal_cma)
        );
    }
    {
        using S = OA::GCmaEvolutionStrategySettings;
        checkSettingKeys<S, OA::GGrowingPopulationSettings>(
            std::pair("lambda", &S::lambda),
            std::pair("initial_sigma", &S::initial_sigma),
            std::pair("submission", &S::submission),
            std::pair("max_redraws", &S::max_redraws)
        );
    }
    {
        using S = OA::GStandardPSO2011Settings;
        checkSettingKeys<S, OA::GOptimizationAlgorithmSettings>(
            std::pair("swarm_size", &S::swarm_size),
            std::pair("n_informed", &S::n_informed),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = OA::GSwarmAlgorithmSettings;
        checkSettingKeys<S, OA::GGrowingPopulationSettings>(
            std::pair("neighborhoods/count", &S::n_neighborhoods),
            std::pair("neighborhoods/members", &S::n_neighborhood_members),
            std::pair("c_personal", &S::c_personal),
            std::pair("c_neighborhood", &S::c_neighborhood),
            std::pair("c_global", &S::c_global),
            std::pair("c_velocity", &S::c_velocity),
            std::pair("velocity_range_fraction", &S::velocity_range_fraction),
            std::pair("update_rule", &S::update_rule),
            std::pair("random_fill_up", &S::random_fill_up),
            std::pair("repulsion_threshold", &S::repulsion_threshold),
            std::pair("submission", &S::submission)
        );
    }
    {
        using S = Gem::Geneva::GExternalPostOptimizerSettings;
        checkSettingKeys<S>(
            std::pair("program", &S::program),
            std::pair("options", &S::options),
            std::pair("config_directory", &S::config_directory),
            std::pair("config_overrides", &S::config_overrides),
            std::pair("template_directory", &S::template_directory),
            std::pair("run_directory", &S::run_directory),
            std::pair("time_limit", &S::time_limit),
            std::pair("output_silence_limit", &S::output_silence_limit),
            std::pair("end_on_stop_request", &S::end_on_stop_request)
        );
    }
}

TEST_CASE("Each key of the adaption settings holds its member", "[oa][settings]") {
    using Gem::Common::Testing::checkSettingKeys;
    {
        using S = OA::GaussSettings;
        checkSettingKeys<S>(
            std::pair("sigma", &S::sigma),
            std::pair("sigma_sigma", &S::sigma_sigma),
            std::pair("min_sigma", &S::min_sigma),
            std::pair("max_sigma", &S::max_sigma),
            std::pair("adaption_probability", &S::adaption_probability),
            std::pair("adaption_probability_rate", &S::adaption_probability_rate),
            std::pair("sigma_adaption_interval", &S::sigma_adaption_interval),
            std::pair("mode", &S::mode),
            std::pair("min_adaption_probability", &S::min_adaption_probability),
            std::pair("max_adaption_probability", &S::max_adaption_probability)
        );
    }
    {
        using S = OA::BiGaussSettings;
        checkSettingKeys<S>(
            std::pair("sigma1", &S::sigma1),
            std::pair("sigma_sigma1", &S::sigma_sigma1),
            std::pair("min_sigma1", &S::min_sigma1),
            std::pair("max_sigma1", &S::max_sigma1),
            std::pair("sigma2", &S::sigma2),
            std::pair("sigma_sigma2", &S::sigma_sigma2),
            std::pair("min_sigma2", &S::min_sigma2),
            std::pair("max_sigma2", &S::max_sigma2),
            std::pair("delta", &S::delta),
            std::pair("sigma_delta", &S::sigma_delta),
            std::pair("min_delta", &S::min_delta),
            std::pair("max_delta", &S::max_delta),
            std::pair("adaption_probability", &S::adaption_probability),
            std::pair("use_symmetric_sigmas", &S::use_symmetric_sigmas),
            std::pair("adaption_probability_rate", &S::adaption_probability_rate),
            std::pair("sigma_adaption_interval", &S::sigma_adaption_interval),
            std::pair("mode", &S::mode),
            std::pair("min_adaption_probability", &S::min_adaption_probability),
            std::pair("max_adaption_probability", &S::max_adaption_probability)
        );
    }
    {
        using S = OA::FlipSettings;
        checkSettingKeys<S>(
            std::pair("adaption_probability", &S::adaption_probability),
            std::pair("adaption_probability_rate", &S::adaption_probability_rate),
            std::pair("min_adaption_probability", &S::min_adaption_probability),
            std::pair("max_adaption_probability", &S::max_adaption_probability),
            std::pair("mode", &S::mode)
        );
    }
}

// A value outside its range is refused where the algorithm is made, with the name of its key: the run
// would otherwise start with it, or end much later with a message about something else.
TEST_CASE(
    "An algorithm's factory refuses a file with a value that does not fit",
    "[oa][settings]"
) {
    const auto path = scratchPath("factory-refuses.json");
    const auto write = [&path](std::string const &text) { std::ofstream(path) << text; };
    write(R"({ "velocity_range_fraction": { "value": 1.5 } })");
    OA::GOptimizationAlgorithmFactoryT<OA::GSwarmAlgorithm> swarm(path);
    CHECK_THROWS_WITH(swarm.get(), ContainsSubstring("velocity_range_fraction"));

    write(R"({ "min_iterations": { "value": 9 }, "max_iterations": { "value": 3 } })");
    OA::GOptimizationAlgorithmFactoryT<OA::GNelderMead> nelder_mead(path);
    CHECK_THROWS_WITH(nelder_mead.get(), ContainsSubstring("min_iterations"));

    write(R"({ "velocity_range_fraction": { "value": 0.5 } })");
    OA::GOptimizationAlgorithmFactoryT<OA::GSwarmAlgorithm> fits(path);
    CHECK(fits.get<OA::GSwarmAlgorithm>()->settings().velocity_range_fraction == 0.5);
}
