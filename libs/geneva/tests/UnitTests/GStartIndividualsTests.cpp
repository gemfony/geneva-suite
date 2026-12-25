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
 * What becomes of the individuals a run is given: an algorithm with a population evaluates as many as it
 * holds, unchanged, in its first iteration; one that searches from points takes one for each.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

using point_type = std::vector<double>;

/** The sphere over two doubles in [-5, 5); keeps every point evaluated and fails at one */
class GSeed : public Genome::GGenomeT<GSeed> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "StartIndividualsTestsSeed";

    explicit GSeed(point_type const &start = {4., 4.}) {
        Genome::GGenomeBuilder b;
        for(double const x : start) {
            b.add<double>(1, Genome::Bounds{-5., 5.}).init(x);
        }
        this->setGenome(b.build());
    }

    /** @brief Forgets the points @param fails_at A point without a value */
    static void reset(std::optional<point_type> fails_at = std::nullopt) {
        points.clear();
        failing = std::move(fails_at);
    }
    /** @brief How often a point was evaluated @param x The point @return The number */
    static std::ptrdiff_t timesAt(point_type const &x) {
        return std::ranges::count(points, x);
    }
    inline static std::vector<point_type> points; ///< In the order of their evaluation

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        std::scoped_lock const lock(mutex);
        points.push_back(x);
        return {
            x == failing ? std::numeric_limits<double>::quiet_NaN() : (x[0] * x[0]) + (x[1] * x[1])
        };
    }

private:
    inline static std::mutex mutex;
    inline static std::optional<point_type> failing;
};

/** @brief The k-th start point, each its own @param k Its number @return The point */
point_type seedPoint(std::size_t k) {
    return {0.25 * static_cast<double>(k), 1.};
}

/** An algorithm with a population of eight, and how many start individuals it holds */
struct Case {
    std::string name;
    std::function<std::unique_ptr<OA::GOptimizationAlgorithmBase>()> make;
    std::size_t capacity = 8;
    std::size_t n_first = 8;   ///< The evaluations of a first iteration from due individuals
    std::size_t n_parents = 0; ///< The first given ones, whose failure ends the algorithm early
};

/** @brief An EA of two parents and six children @param mode Its sorting mode @return The case */
template <typename ea_type = OA::GEvolutionaryAlgorithm>
Case eaCase(OA::SortingMode mode, std::string const &name) {
    return {
        .name = name,
        .make =
            [mode] {
                auto ea = std::make_unique<ea_type>();
                ea->settings().population_size = 8;
                ea->settings().n_parents = 2;
                ea->settings().sorting_mode = mode;
                return ea;
            },
        .n_parents = 2
    };
}

/** @brief The algorithms with a population @return They */
std::vector<Case> populationCases() {
    using enum OA::SortingMode;
    return {
        eaCase(MU_PLUS_NU_SINGLE, "ea, plus"),
        eaCase(MU_COMMA_NU_SINGLE, "ea, comma"),
        eaCase(MU_COMMA_NU_PARETO, "ea, Pareto"),
        eaCase(METROPOLIS_SINGLE, "ea, Metropolis"),
        eaCase<OA::GMetaEvolutionaryAlgorithm>(MU_PLUS_NU_SINGLE, "meta-EA"),
        {.name = "spso2011",
         .make =
             [] {
                 auto a = std::make_unique<OA::GStandardPSO2011>();
                 a->settings().swarm_size = 8;
                 return a;
             }},
        {.name = "acor",
         .make =
             [] {
                 auto a = std::make_unique<OA::GAntColonyOptimization>();
                 a->settings().archive_size = 8;
                 a->settings().n_ants = 4;
                 return a;
             }},
        {.name = "gsa",
         .make =
             [] {
                 auto a = std::make_unique<OA::GGeneralizedSimulatedAnnealing>();
                 a->settings().n_chains = 8;
                 return a;
             },
         .n_first = 16}, // the current points and their first proposals
        {.name = "swarm", .make = [] {
             auto a = std::make_unique<OA::GSwarmAlgorithm>();
             a->settings().n_neighborhoods = 2;
             a->settings().n_neighborhood_members = 4;
             return a;
         }}
    };
}

/**
 * @brief Runs one iteration of an algorithm from given start points
 * @param c The case @param n_seeds The number of seeds @param evaluated Whether they arrive evaluated
 * @param configure Changes the algorithm before the run
 * @return The algorithm after its run
 */
std::unique_ptr<OA::GOptimizationAlgorithmBase> firstIteration(
    Case const &c,
    std::size_t n_seeds,
    bool evaluated = false,
    std::function<void(OA::GOptimizationAlgorithmBase &)> const &configure = {}
) {
    auto algorithm = c.make();
    algorithm->settings().max_iterations = 1;
    algorithm->settings().report_interval = 0;
    algorithm->settings().emit_termination_reason = false;
    if(configure) {
        configure(*algorithm);
    }
    for(std::size_t k = 0; k < n_seeds; ++k) {
        auto seed = std::make_unique<GSeed>(seedPoint(k));
        if(evaluated) {
            seed->process();
        }
        algorithm->push_back(std::move(seed));
    }
    algorithm->optimize();
    return algorithm;
}

} // namespace

/******************************************************************************/
TEST_CASE(
    "an algorithm with a population evaluates every start individual that fits",
    "[oa][start]"
) {
    for(auto const &c : populationCases()) {
        CAPTURE(c.name);
        for(std::size_t const n_seeds : {1, 4, 8, 11}) {
            CAPTURE(n_seeds);
            GSeed::reset();
            auto const algorithm = firstIteration(c, n_seeds);
            CHECK(algorithm->startIndividualsUsed().n == c.capacity);
            // The first ones that fit, each once and unchanged, without a further evaluation for them
            for(std::size_t k = 0; k < n_seeds; ++k) {
                CAPTURE(k);
                CHECK(GSeed::timesAt(seedPoint(k)) == (k < c.capacity ? 1 : 0));
            }
            CHECK(GSeed::points.size() == c.n_first);
            CHECK(algorithm->nEvaluations() == c.n_first);
            CHECK(algorithm->bestGlobalFitness().raw <= 1.); // seed 0
        }
    }
}

TEST_CASE("a start individual that arrives evaluated keeps its result and counts", "[oa][start]") {
    for(auto const &c : populationCases()) {
        DYNAMIC_SECTION(c.name) {
            for(std::size_t const n_seeds :
                {3, 8}) { // with 8 nothing is left to evaluate but proposals
                CAPTURE(n_seeds);
                GSeed::reset();
                // The announced evaluations are exact: a limit of just what is needed leaves room
                auto const algorithm = firstIteration(c, n_seeds, true, [&](auto &a) {
                    a.settings().max_evaluations = std::max<std::size_t>(c.n_first - n_seeds, 1);
                });
                for(std::size_t k = 0; k < n_seeds; ++k) {
                    CHECK(GSeed::timesAt(seedPoint(k)) == 1); // by process() above
                }
                CHECK(algorithm->nEvaluations() == c.n_first - n_seeds);
                CHECK_FALSE(algorithm->earlyEnd().has_value());
                CHECK(algorithm->iteration() == 1);
                CHECK(algorithm->bestGlobalFitness().raw <= 1.);
            }
        }
    }
}

TEST_CASE("a start individual given many times is evaluated once", "[oa][start]") {
    // As a content creator does that makes the same individual every time. The start parents of an EA stay.
    // Guards against a first iteration that evaluates one point over and over.
    for(auto const &c : populationCases()) {
        if(c.name == "swarm") {
            continue; // it fills its neighborhoods with what it is given
        }
        CAPTURE(c.name);
        GSeed::reset();
        auto algorithm = c.make();
        algorithm->settings().max_iterations = 1;
        algorithm->settings().report_interval = 0;
        algorithm->settings().emit_termination_reason = false;
        for(std::size_t k = 0; k < c.capacity; ++k) {
            algorithm->push_back(std::make_unique<GSeed>(seedPoint(k == 5 ? 5 : 0)));
        }
        algorithm->optimize();
        CHECK(
            GSeed::timesAt(seedPoint(0)) == static_cast<std::ptrdiff_t>(std::max(c.n_parents, 1UZ))
        );
        CHECK(GSeed::timesAt(seedPoint(5)) == 1);
        CHECK(GSeed::points.size() == c.n_first);
    }
}

namespace {
/** A double, a float, an int32 and a bool; an evaluation notes the values */
class GOfEveryType : public Genome::GGenomeT<GOfEveryType> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "StartIndividualsTestsOfEveryType";
    using values_type = std::tuple<double, float, std::int32_t, bool>;

    explicit GOfEveryType(values_type const &start = {1., 1.F, 1, false}) {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(std::get<0>(start));
        b.add<float>(1, Genome::Bounds{-5.F, 5.F}).init(std::get<1>(start));
        b.add<std::int32_t>(1, Genome::Bounds{-5, 5}).init(std::get<2>(start));
        b.add<bool>(1).init(std::get<3>(start));
        this->setGenome(b.build());
    }
    [[nodiscard]] values_type values() const {
        return {
            this->parameterValues<double>().at(0),
            this->parameterValues<float>().at(0),
            this->parameterValues<std::int32_t>().at(0),
            this->parameterValues<bool>().at(0)
        };
    }
    inline static std::vector<values_type> evaluated; ///< In the order of the evaluations

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        std::scoped_lock const lock(mutex);
        evaluated.push_back(this->values());
        return {static_cast<double>(evaluated.size())};
    }

private:
    inline static std::mutex mutex;
};
} // namespace

TEST_CASE(
    "start individuals that differ in one parameter of any type are all evaluated",
    "[oa][start]"
) {
    // Guards against a comparison of the double parameters alone, which takes them for repeated ones
    std::vector<GOfEveryType::values_type> const starts{
        {1., 1.F, 1, false},
        {1., 1.F, 1, true},
        {1., 1.F, 2, false},
        {1., 2.F, 1, false},
        {2., 1.F, 1, false}
    };
    for(auto const &c : populationCases()) {
        CAPTURE(c.name);
        GOfEveryType::evaluated.clear();
        auto algorithm = c.make();
        algorithm->settings().max_iterations = 1;
        algorithm->settings().report_interval = 0;
        for(auto const &start : starts) {
            algorithm->push_back(std::make_unique<GOfEveryType>(start));
        }
        algorithm->optimize();
        for(std::size_t k = 0; k < starts.size(); ++k) {
            CAPTURE(k);
            CHECK(std::ranges::contains(GOfEveryType::evaluated, starts[k]));
        }
    }
}

TEST_CASE(
    "a limit on evaluations leaves out the start individuals that are evaluated",
    "[oa][start]"
) {
    GSeed::reset();
    auto const ea = eaCase(OA::SortingMode::MU_COMMA_NU_SINGLE, "ea");
    auto const algorithm =
        firstIteration(ea, 5, true, [](auto &a) { a.settings().max_evaluations = 3; });
    CHECK(algorithm->nEvaluations() == 3);
}

TEST_CASE("a start individual without a value ends an EA only as a parent", "[oa][start]") {
    for(auto const &c : populationCases()) {
        CAPTURE(c.name);
        for(std::size_t const failing : {0, 4}) {
            CAPTURE(failing);
            GSeed::reset(seedPoint(failing));
            auto const algorithm = firstIteration(c, 6);
            CHECK(algorithm->earlyEnd().has_value() == (failing < c.n_parents));
            for(std::size_t k = 0; k < 6; ++k) {
                CHECK(GSeed::timesAt(seedPoint(k)) == 1);
            }
            CHECK(algorithm->bestGlobalFitness().raw <= seedPoint(1)[0] * seedPoint(1)[0] + 1.);
        }
    }
}

/******************************************************************************/
namespace {
/** @brief The warnings about unused start individuals while something runs @param run It @return They */
std::vector<std::string> warningsWhile(std::function<void()> const &run) {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    run();
    return log->messagesWith({", but the algorithm"});
}

/**
 * @brief Gives a GOptimizer a chain of short algorithms and seeds
 * @param go The GOptimizer @param algorithms The chain @param n_seeds The number of seeds
 */
void setUp(
    Gem::Geneva::GOptimizer &go,
    std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>> const &algorithms,
    std::size_t n_seeds
) {
    for(auto const &algorithm : algorithms) {
        algorithm->settings().max_iterations = 2;
        algorithm->settings().report_interval = 0;
        go.addAlgorithm(algorithm);
    }
    for(std::size_t k = 0; k < n_seeds; ++k) {
        go.push_back(std::make_shared<GSeed>(seedPoint(k)));
    }
}

/** @brief The warnings of the run of a chain with four seeds @param algorithms It @return They */
std::vector<std::string>
warningsOf(std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>> const &algorithms) {
    Gem::Geneva::GOptimizer go;
    setUp(go, algorithms, 4);
    return warningsWhile([&go] { go.optimize(); });
}
} // namespace

TEST_CASE(
    "GOptimizer warns of start individuals the first algorithm does not use",
    "[optimizer][start]"
) {
    using Catch::Matchers::ContainsSubstring;
    GSeed::reset();
    auto const one_warning = [](std::shared_ptr<OA::GOptimizationAlgorithmBase> const &algorithm,
                                std::string const &text) {
        auto const warnings = warningsOf({algorithm});
        REQUIRE(warnings.size() == 1);
        CHECK_THAT(warnings[0], ContainsSubstring("The run has 4 start individuals"));
        CHECK_THAT(warnings[0], ContainsSubstring(text));
    };
    one_warning(
        std::make_shared<OA::GConjugateGradientDescent>(),
        "the algorithm cgd uses 1 of them (setting n_starting_points)."
    );
    auto nm = std::make_shared<OA::GNelderMead>();
    nm->settings().n_simplices = 2;
    one_warning(nm, "nm uses 2 of them (setting n_simplices).");
    one_warning(std::make_shared<OA::GSepCmaEvolutionStrategy>(), "sepcma uses 1 of them.");
    auto const scan = std::make_shared<OA::GParameterScan>();
    scan->settings().population_size = 4;
    one_warning(scan, "ps uses 1 of them.");

    // They fit, or a later algorithm of the chain gets more than it uses
    CHECK(warningsOf({std::make_shared<OA::GEvolutionaryAlgorithm>()}).empty());
    nm = std::make_shared<OA::GNelderMead>();
    nm->settings().n_simplices = 4;
    CHECK(warningsOf({nm, std::make_shared<OA::GConjugateGradientDescent>()}).empty());
}

TEST_CASE(
    "the bests of the run before are no start individuals of the user's",
    "[optimizer][start]"
) {
    GSeed::reset();
    Gem::Geneva::GOptimizer go;
    setUp(go, {std::make_shared<OA::GConjugateGradientDescent>()}, 1);
    CHECK(warningsWhile([&go] { go.optimize(); }).empty());
    REQUIRE(go.size() > 1);
    CHECK(warningsWhile([&go] { go.optimize(); }).empty());
    // One given beside them is not used, which is worth a word
    go.push_back(std::make_shared<GSeed>(seedPoint(9)));
    CHECK(warningsWhile([&go] { go.optimize(); }).size() == 1);
    // A cleared GOptimizer starts anew
    go.clear();
    go.push_back(std::make_shared<GSeed>(seedPoint(1)));
    go.push_back(std::make_shared<GSeed>(seedPoint(2)));
    CHECK(warningsWhile([&go] { go.optimize(); }).size() == 1);
}
