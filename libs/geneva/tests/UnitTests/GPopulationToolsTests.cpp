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
 * The operations on a population that the optimization algorithms share (GPopulationTools.hpp and
 * the members of the base class), and the hand-over of a population from one run to the next.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"       // writeGlobalSigma()
#include "geneva/oa/GAdaptionConfig.hpp" // StepControl
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"
#include "geneva/oa/GParetoTools.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "geneva/oa/GSwarmAlgorithmPersonalityTraits.hpp"
#include "oa/GAdaptionConfigInternals.hpp" // library-private: seedAdaptionState()
#include "weft/GArchivePolymorphic.hpp"    // GEM_REGISTER_ARCHIVABLE

#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "common/GEnumerate.hpp"

using Gem::Tests::populationOf;

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using Gem::Geneva::MaxMode;

namespace {
/** A criterion value that stands for a NaN result */
constexpr double NAN_MARK = 99.;

/**
 * A genome whose criteria are its first parameters and whose last parameter is a tag that tells
 * individuals of equal fitness apart. A criterion of NAN_MARK evaluates to NaN.
 */
class GFitnessPoint : public Genome::GGenomeT<GFitnessPoint> {
public:
    using genome_only = void; // a genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "PopulationToolsFitnessPoint";

    explicit GFitnessPoint(
        std::vector<double> const &criteria = {0.},
        double tag = 0.,
        MaxMode mode = MaxMode::MINIMIZE
    ) {
        Genome::GGenomeBuilder b;
        for(double const f : criteria) {
            b.add<double>(1, Genome::Bounds{-100., 100.}).init(f);
        }
        b.add<double>(1, Genome::Bounds{-1000., 1000.}).init(tag);
        this->setGenome(b.build());
        this->setNumberOfResults(criteria.size());
        this->settings().max_mode = mode;
        this->process();
        // An evaluation may not return NaN, so the result is set afterwards
        for(std::size_t c = 0; c < criteria.size(); ++c) {
            if(criteria[c] == NAN_MARK) {
                this->setResult(c, std::numeric_limits<double>::quiet_NaN());
            }
        }
    }

    /** @return The tag */
    [[nodiscard]] double tag() const {
        return this->parameterValues<double>().back();
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        std::vector<double> f = this->parameterValues<double>();
        f.pop_back(); // the tag
        return f;
    }
};

using Population = std::vector<std::unique_ptr<Genome::GGenome>>;

/** Evaluated individuals with one criterion each, tagged by their position */
Population population(std::vector<double> const &fitness, MaxMode mode = MaxMode::MINIMIZE) {
    Population pop;
    for(std::size_t i = 0; i < fitness.size(); ++i) {
        pop.push_back(
            std::make_unique<GFitnessPoint>(
                std::vector<double>{fitness[i]},
                static_cast<double>(i),
                mode
            )
        );
    }
    return pop;
}

/** The tags of a population, in its order */
std::vector<double> tagsOf(Population const &pop) {
    std::vector<double> tags;
    for(auto const &p : pop) {
        tags.push_back(dynamic_cast<GFitnessPoint const &>(*p).tag());
    }
    return tags;
}

/** The criteria of each individual of a population, in its order */
std::vector<std::vector<double>> criteriaOf(Population const &pop) {
    std::vector<std::vector<double>> points;
    for(auto const &p : pop) {
        std::vector<double> v = p->parameterValues<double>();
        v.pop_back();
        points.push_back(v);
    }
    return points;
}

/**
 * The sphere over doubles, or over floats, that start where a test says: within bounds, or without
 * bounds and with an init range
 */
template <typename T>
class GStartedSphereT : public Genome::GGenomeT<GStartedSphereT<T>> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name =
        std::is_same_v<T, float> ? "PopulationToolsSphereFloat" : "PopulationToolsSphereDouble";

    GStartedSphereT()
      : GStartedSphereT({T(1)}, Genome::Bounds{T(-10), T(10)}) { /* nothing */
    }

    template <typename range_type>
    GStartedSphereT(
        std::vector<T> const &start,
        range_type const &range,
        MaxMode mode = MaxMode::MINIMIZE
    ) {
        this->settings().max_mode = mode;
        Genome::GGenomeBuilder b;
        for(T const x : start) {
            b.add<T>(1, range).init(x);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->template parameterValues<T>()) {
            sum += x * x;
        }
        return {sum};
    }
};

/** Runs Nelder-Mead with one simplex from an individual for a number of iterations */
template <typename individual_type>
std::unique_ptr<OA::GNelderMead>
nelderMeadFrom(individual_type const &start, std::uint32_t iterations) {
    auto nm = std::make_unique<OA::GNelderMead>();
    nm->settings().max_iterations = iterations;
    nm->settings().report_interval = 0;
    nm->push_back(start.clone());
    nm->optimize();
    return nm;
}

/**
 * The edge of the first simplex along each coordinate (internal): the largest distance of an individual
 * from the first one, with its sign. The end of a run puts the best individual first, so the start must
 * be the best vertex; the trial slots of a run of one iteration are copies of it.
 */
std::vector<double> edgesOf(OA::GNelderMead &nm) {
    auto const seed = populationOf(nm).at(0)->internalFpValues();
    std::vector<double> edges(seed.size(), 0.);
    for(auto const &ind : populationOf(nm)) {
        auto const values = ind->internalFpValues();
        for(std::size_t k = 0; k < seed.size(); ++k) {
            double const distance = values[k] - seed[k];
            if(std::abs(distance) > std::abs(edges[k])) {
                edges[k] = distance;
            }
        }
    }
    return edges;
}

/** An evolutionary algorithm that lets a test bring its population to a size */
class GResizeProbe : public OA::GEvolutionaryAlgorithm {
public:
    using OA::GOptimizationAlgorithmBase::resizePopulation_;
};
} // namespace

namespace Gem::Geneva::OptimizationAlgorithms {
/** Runs a selection mode of an evolutionary algorithm on the population it holds */
struct GEvolutionaryAlgorithmTestAccess {
    static void sortMuPlusNu(GEvolutionaryAlgorithm &ea) {
        ea.sortMuPlusNuMode();
    }
    static void sortMuCommaNu(GEvolutionaryAlgorithm &ea) {
        ea.sortMuCommaNuMode();
    }
    static void sortMuNu1Retain(GEvolutionaryAlgorithm &ea) {
        ea.sortMuCommaNuKeepBestMode();
    }
    static void sortMetropolis(GEvolutionaryAlgorithm &ea) {
        ea.sortMetropolisMode();
    }
    /** Measures the success rate of the children against their own parents; none without such a child */
    static std::optional<double> offspringSuccess(GEvolutionaryAlgorithm &ea) {
        ea.measureOffspringSuccess_();
        return ea.last_p_success_;
    }
};

/** Ranks the vertices of one simplex of Nelder-Mead with the given fitness and ages, and rebuilds it */
struct GNelderMeadTestAccess {
    /** Rebuilds the simplices of @p nm around their best vertices, as after a stall */
    static void rebuild(GNelderMead &nm) {
        nm.rebuildSimplices();
    }
    /** Shrinks simplex @p s of @p nm towards its vertex @p b */
    static void shrink(GNelderMead &nm, std::size_t s, std::size_t b) {
        nm.shrinkTowardsBest(s, b);
    }
    /** @return The best, the worst and the second-worst vertex */
    static std::array<std::size_t, 3>
    rank(std::vector<double> const &vfit, std::vector<std::uint32_t> const &births) {
        GNelderMead nm;
        nm.n_fp_parms_ = vfit.size() - 1;
        nm.vertex_births_ = births;
        auto const r = nm.rankVertices(0, vfit);
        return {r.best, r.worst, r.second_worst};
    }
};

/** Lets the parent choice of an algorithm with parents fill its children */
struct GParentChildAlgorithmTestAccess {
    /** @return How often each parent was chosen when every child is a copy of a parent */
    static std::vector<std::size_t> parentCounts(GParentChildAlgorithm &alg) {
        std::vector<std::size_t> counts(alg.settings().n_parents, 0);
        for(auto const &origin : alg.drawOrigins_(0.)) {
            ++counts.at(origin.parent);
        }
        return counts;
    }

    /** Fills every child by the cross-over of the best parent with another parent */
    static void crossOverEveryChild(GParentChildAlgorithm &alg) {
        alg.tp_ptr_ = std::make_unique<Gem::Common::Concurrency::GThreadPool>(2);
        alg.fillChildren_(alg.drawOrigins_(1.));
    }

    /** Reacts to a stall of @p alg, whatever a derived algorithm overrides */
    static void actOnStalls(GParentChildAlgorithm &alg) {
        alg.GParentChildAlgorithm::actOnStalls_();
    }
};

/** Ranks the population a sep-CMA-ES holds, best first */
struct GSepCmaEvolutionStrategyTestAccess {
    /** @brief Has @p cma take the slot @p pos of its population for that of a failed evaluation */
    static void setFilled(GSepCmaEvolutionStrategy &cma, std::size_t pos) {
        cma.outcome_.slots.resize(cma.size());
        cma.outcome_.slots.at(pos).filled = true;
    }
    static std::vector<std::size_t> rank(GSepCmaEvolutionStrategy &cma) {
        cma.lambda_ = cma.size();
        return cma.rankPopulation();
    }
    /**
     * @brief Sets the strategy up for the population @p cma holds (lambda its size, a mean at the
     * centre of the range), makes one update of the distribution from it and returns the new mean
     */
    static std::vector<double> meanAfterUpdate(GSepCmaEvolutionStrategy &cma) {
        cma.settings_.lambda = cma.size();
        cma.adjustPopulation_();
        cma.initRunState_();
        cma.m_.assign(cma.n_, 0.5);
        cma.updateDistribution(cma.rankPopulation());
        return cma.m_;
    }
};

/** Runs the sort of the neighborhoods of a swarm with one neighborhood that holds its population */
struct GSwarmAlgorithmTestAccess {
    /** Sets the global best of @p swarm */
    static void setGlobalBest(GSwarmAlgorithm &swarm, Genome::GGenome const &best) {
        swarm.global_best_ptr_ = best.clone<Genome::GGenome>();
    }
    /** One move of the particle @p ind of @p swarm */
    static void
    move(GSwarmAlgorithm &swarm, Genome::GGenome &ind, Genome::GGenome const &neighborhood_best) {
        swarm.updateIndividualPositions(ind, neighborhood_best);
    }
    static void sortOneNeighborhood(GSwarmAlgorithm &swarm) {
        swarm.settings_.n_neighborhoods = 1;
        swarm.n_neighborhood_members_cnt_ = {swarm.size()};
        swarm.neighborhood_bests_cnt_.resize(1);
        swarm.sortNeighborhoodsAndUpdateBests(MaxMode::MINIMIZE);
    }
};
} // namespace Gem::Geneva::OptimizationAlgorithms

/******************************************************************************/

TEST_CASE("bestFitness returns the fitness of the best individual of a range", "[oa][population]") {
    SECTION("minimization, with handles, raw pointers and the individuals themselves") {
        auto const pop = population({3., 1., 2.});
        CHECK(OA::bestFitness(pop) == Gem::Geneva::Fitness{.raw = 1., .transformed = 1.});
        std::vector<Genome::GGenome const *> pointers;
        for(auto const &p : pop) {
            pointers.push_back(p.get());
        }
        CHECK(OA::bestFitness(pointers).raw == 1.);
        std::vector<GFitnessPoint> const values{GFitnessPoint({5.}), GFitnessPoint({4.})};
        CHECK(OA::bestFitness(values).raw == 4.);
    }

    SECTION("maximization") {
        CHECK(OA::bestFitness(population({1., 3., 2.}, MaxMode::MAXIMIZE)).raw == 3.);
    }

    SECTION("a NaN fitness is worse than every number; it is the best only when all have one") {
        CHECK(OA::bestFitness(population({NAN_MARK, 2., 1.})).raw == 1.);
        CHECK(OA::bestFitness(population({NAN_MARK, 2.}, MaxMode::MAXIMIZE)).raw == 2.);
        CHECK(std::isnan(OA::bestFitness(population({NAN_MARK, NAN_MARK})).raw));
    }

    SECTION("an empty range is refused") {
        CHECK_THROWS_WITH(OA::bestFitness(Population{}), ContainsSubstring("empty"));
    }

    SECTION("an individual that is not evaluated is refused") {
        auto pop = population({1., 2.});
        pop[1]->mark_as_due_for_processing();
        CHECK_THROWS_WITH(OA::bestFitness(pop), ContainsSubstring("not evaluated"));
    }
}

/******************************************************************************/

TEST_CASE(
    "resizePopulation_ cuts from the end or appends clones of the first individual",
    "[oa][population]"
) {
    GResizeProbe probe;
    for(auto &p : population({2., 1., 3.})) {
        probe.push_back(std::move(p));
    }
    auto const *first = populationOf(probe).front().get();

    SECTION("grow with clones") {
        probe.resizePopulation_(5, OA::SlotFill::CLONE);
        REQUIRE(probe.size() == 5);
        CHECK(populationOf(probe).front().get() == first); // slot 0 untouched
        CHECK(populationOf(probe).at(0)->is_processed());
        CHECK(
            populationOf(probe).at(1)->is_processed()
        ); // the slots that were there keep their results
        for(std::size_t i = 3; i < 5; ++i) {
            CHECK(populationOf(probe).at(i)->is_due_for_processing()); // new slots are due
            CHECK(
                populationOf(probe).at(i)->parameterValues<double>() ==
                first->parameterValues<double>()
            );
        }
    }

    SECTION("grow with random individuals") {
        probe.resizePopulation_(6, OA::SlotFill::RANDOM);
        REQUIRE(probe.size() == 6);
        CHECK(populationOf(probe).front().get() == first);
        std::size_t n_differ = 0;
        for(std::size_t i = 3; i < 6; ++i) {
            CHECK(populationOf(probe).at(i)->is_due_for_processing());
            if(populationOf(probe).at(i)->parameterValues<double>() !=
               first->parameterValues<double>()) {
                ++n_differ;
            }
        }
        CHECK(n_differ > 0); // a random draw equal to the first in every value is not expected
    }

    SECTION("cut") {
        probe.resizePopulation_(2, OA::SlotFill::CLONE);
        REQUIRE(probe.size() == 2);
        CHECK(populationOf(probe).front().get() == first);
        CHECK(populationOf(probe).at(1)->is_processed());
    }

    SECTION("a population of size 0 and an empty population are refused") {
        CHECK_THROWS_WITH(
            probe.resizePopulation_(0, OA::SlotFill::CLONE),
            ContainsSubstring("size 0")
        );
        probe.clear();
        CHECK_THROWS_WITH(
            probe.resizePopulation_(3, OA::SlotFill::CLONE),
            ContainsSubstring("no individual to start from")
        );
    }
}

/******************************************************************************/

TEST_CASE("the (mu+nu) selection keeps a child that ties with a parent", "[oa][population]") {
    // Guards against a parent surviving in place of an equally good child
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().n_parents = 2;
    for(auto &p : population({1., 4., 1., 5., 4.})) { // parents: tags 0, 1; children: tags 2, 3, 4
        ea.push_back(std::move(p));
    }
    OA::GEvolutionaryAlgorithmTestAccess::sortMuPlusNu(ea);
    std::vector<double> tags;
    for(auto const &p : ea) {
        tags.push_back(dynamic_cast<GFitnessPoint const &>(*p).tag());
    }
    // Best first; of equal ones the children first, then the parents
    CHECK(tags == std::vector<double>{2., 0., 4., 1., 3.});
}

/******************************************************************************/

namespace {
/** Fitness values with many ties (0 to 3), so that an unstable sort would reorder tied ones */
std::vector<double> manyTies(std::size_t n) {
    std::vector<double> fitness;
    fitness.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        fitness.push_back(static_cast<double>((i * 7) % 4));
    }
    return fitness;
}

/** The tags of a population sorted best first, tied ones in the order of their tags */
std::vector<double> stableOrder(std::vector<double> const &fitness) {
    std::vector<std::pair<double, double>> sorted; // (fitness, tag)
    sorted.reserve(fitness.size());
    for(std::size_t i = 0; i < fitness.size(); ++i) {
        sorted.emplace_back(fitness[i], static_cast<double>(i));
    }
    std::ranges::sort(sorted);
    std::vector<double> tags;
    tags.reserve(sorted.size());
    for(auto const &p : sorted) {
        tags.push_back(p.second);
    }
    return tags;
}

/**
 * An algorithm holding parents of the given fitness, followed by children of the given fitness;
 * the children's tags count on from the parents'
 */
template <typename algorithm_type>
void fill(
    algorithm_type &alg,
    std::vector<double> const &parents,
    std::vector<double> const &children
) {
    alg.settings().n_parents = parents.size();
    std::vector<double> all = parents;
    all.insert(all.end(), children.begin(), children.end());
    for(auto &p : population(all)) {
        alg.push_back(std::move(p));
    }
}

/** The tags of a part of an algorithm's population */
template <typename algorithm_type>
std::vector<double> tagsOf(algorithm_type const &alg, std::size_t first, std::size_t last) {
    std::vector<double> tags;
    for(std::size_t i = first; i < last; ++i) {
        tags.push_back(dynamic_cast<GFitnessPoint const &>(*populationOf(alg).at(i)).tag());
    }
    return tags;
}
} // namespace

TEST_CASE("the comma selection keeps tied children in their order", "[oa][population]") {
    // Guards against tied children exchanging places, which decides which of them become parents
    OA::GEvolutionaryAlgorithm ea;
    auto const children = manyTies(64);
    fill(ea, {9., 9., 9.}, children);
    OA::GEvolutionaryAlgorithmTestAccess::sortMuCommaNu(ea);

    auto expected = stableOrder(children);
    for(auto &tag : expected) {
        tag += 3.; // the children's tags follow the three parents'
    }
    // The three best children are the parents, the parents went behind them
    CHECK(tagsOf(ea, 0, 3) == std::vector<double>(expected.begin(), expected.begin() + 3));
    CHECK(tagsOf(ea, 3, 6) == std::vector<double>{0., 1., 2.});
    CHECK(tagsOf(ea, 6, ea.size()) == std::vector<double>(expected.begin() + 3, expected.end()));
}

TEST_CASE(
    "the comma selection that retains the best parent keeps tied children in their order and "
    "lets a tied child replace the best parent",
    "[oa][population]"
) {
    // Guards against tied children exchanging places, and against the best parent surviving in place
    // of a child that is as good
    OA::GEvolutionaryAlgorithm ea;
    auto const children = manyTies(64);
    fill(ea, {0., 9., 9.}, children);
    OA::GEvolutionaryAlgorithmTestAccess::sortMuNu1Retain(ea);

    auto expected = stableOrder(children);
    for(auto &tag : expected) {
        tag += 3.;
    }
    CHECK(tagsOf(ea, 0, 3) == std::vector<double>(expected.begin(), expected.begin() + 3));

    // A strictly better best parent is retained
    OA::GEvolutionaryAlgorithm retaining;
    fill(retaining, {-1., 9., 9.}, children);
    OA::GEvolutionaryAlgorithmTestAccess::sortMuNu1Retain(retaining);
    CHECK(tagsOf(retaining, 0, 1) == std::vector<double>{0.});
    CHECK(tagsOf(retaining, 1, 3) == std::vector<double>(expected.begin(), expected.begin() + 2));
}

TEST_CASE(
    "an algorithm with parents chooses the parent of a copy as the setting says",
    "[oa][population]"
) {
    // Guards against a parent choice that does not follow the setting. The shares are checked
    // within a band (about four standard deviations), as every draw is random.
    using Gem::Geneva::OptimizationAlgorithms::ParentChoice;
    std::size_t const n_children = 900;
    std::size_t const n_rounds = 8;
    double const w = 1. / 2. + 1. / 3. + 1. / 4.;
    std::vector<double> const by_rank{(1. / 2.) / w, (1. / 3.) / w, (1. / 4.) / w};
    std::vector<double> const uniform(3, 1. / 3.);

    for(auto const choice : {ParentChoice::BY_RANK, ParentChoice::RANDOM}) {
        for(std::uint32_t const iteration : {0U, 1U}) {
            OA::GEvolutionaryAlgorithm ea;
            ea.settings().parent_choice = choice;
            fill(ea, {1., 2., 3.}, std::vector<double>(n_children, 9.));
            OA::GOptimizationAlgorithmBaseTestAccess::setIteration(ea, iteration);

            std::vector<std::size_t> counts(3, 0);
            for(std::size_t round = 0; round < n_rounds; ++round) {
                auto const add = OA::GParentChildAlgorithmTestAccess::parentCounts(ea);
                for(std::size_t p = 0; p < 3; ++p) {
                    counts[p] += add[p];
                }
            }

            // The choice by rank favours the best parents, except in the first iteration
            auto const &want = choice == ParentChoice::BY_RANK && iteration > 0 ? by_rank : uniform;
            for(std::size_t p = 0; p < 3; ++p) {
                double const share =
                    static_cast<double>(counts[p]) / static_cast<double>(n_children * n_rounds);
                INFO("parent " << p << ": " << share);
                CHECK(std::abs(share - want[p]) < 0.025);
            }
        }
    }
}

TEST_CASE("Nelder-Mead ranks the newest of tied vertices worse", "[oa][population]") {
    // Guards against the index deciding a tie: of tied worst vertices the newest is reflected next,
    // and an old best stays the best when new points tie with it (Lagarias et al. 1998)
    using NM = OA::GNelderMeadTestAccess;
    using Ranks = std::array<std::size_t, 3>; // best, worst, second worst
    double const nan = std::numeric_limits<double>::quiet_NaN();

    CHECK(NM::rank({1., 1., 1.}, {0, 2, 1}) == Ranks{0, 1, 2});  // all tied: by age
    CHECK(NM::rank({2., 1., 2.}, {3, 0, 1}) == Ranks{1, 0, 2});  // tied worst: the newer
    CHECK(NM::rank({1., 1., 3.}, {5, 0, 0}) == Ranks{1, 2, 0});  // tied best: the older
    CHECK(NM::rank({1., 1., 1.}, {0, 0, 0}) == Ranks{0, 2, 1});  // equal age: by index
    CHECK(NM::rank({nan, 1., 1.}, {0, 0, 0}) == Ranks{1, 0, 2}); // NaN is the worst
}

TEST_CASE(
    "Nelder-Mead leaves a start whose edge the bounds or the rounding take away",
    "[oa][population]"
) {
    // Guards against a vertex that lies on the start itself: with an edge of 0.1 of the range, a step
    // from 95 % of the range is reflected at the upper bound onto the start, and a parameter without
    // bounds that starts at 1e17 with an init range of width 1 does not notice a step of 0.1. The
    // simplex is flat then, and the parameter keeps its start value for the whole run.
    constexpr Genome::Bounds BOX{-10., 10.};

    SECTION("a run from half an edge below the upper bound finds the minimum") {
        auto const start = GENERATE(
            std::vector<double>{9., 9.},
            std::vector<double>{9., 3., 3.},
            std::vector<double>{8.7, 3., 3.}
        );
        auto const nm = nelderMeadFrom(GStartedSphereT<double>(start, BOX), 400);
        CHECK(nm->getBestGlobalIndividual<Genome::GGenome>()->rawFitness() < 1e-6);
    }

    SECTION("floats") {
        auto const nm =
            nelderMeadFrom(GStartedSphereT<float>({9.F, 9.F}, Genome::Bounds{-10.F, 10.F}), 400);
        CHECK(nm->getBestGlobalIndividual<Genome::GGenome>()->rawFitness() < 1e-6);
    }

    SECTION("a start without bounds that is large against its init range") {
        constexpr Genome::Unbounded UNIT{.init_range = {0., 1.}};
        auto const edges = edgesOf(
            *nelderMeadFrom(GStartedSphereT<double>({1e17, 0.5}, UNIT, MaxMode::MAXIMIZE), 1)
        );
        CHECK(std::abs(edges[0]) == Catch::Approx(1e16));
        CHECK(edges[1] == Catch::Approx(0.1));
        auto const nm = nelderMeadFrom(GStartedSphereT<double>({1e17}, UNIT), 400);
        CHECK(nm->getBestGlobalIndividual<Genome::GGenome>()->rawFitness() < 1.);
    }

    SECTION("an edge of the whole range, from its centre") {
        OA::GNelderMead wide;
        wide.settings().initial_edge = 1.;
        wide.settings().max_iterations = 1;
        wide.settings().report_interval = 0;
        wide.push_back(GStartedSphereT<double>({0., 0.}, BOX).clone());
        wide.optimize();
        for(double const edge : edgesOf(wide)) {
            CHECK(std::abs(edge) >= 0.1);
        }
    }

    SECTION("an edge that fits is taken as it is, whether the bound reflects it or not") {
        // 0.99 of the range: the reflected vertex lies 0.08 below the start, more than half an edge
        auto const edges = edgesOf(
            *nelderMeadFrom(GStartedSphereT<double>({9.8, -9., -3.}, BOX, MaxMode::MAXIMIZE), 1)
        );
        CHECK(edges[0] == Catch::Approx(-0.08));
        CHECK(edges[1] == Catch::Approx(0.1));
        CHECK(edges[2] == Catch::Approx(0.1));
    }

    SECTION("a rebuild around a best vertex half an edge from a bound") {
        auto const nm =
            nelderMeadFrom(GStartedSphereT<double>({3., 3.}, BOX, MaxMode::MAXIMIZE), 1);
        // The best vertex at (0.45, -0.45), internal; the others lie towards the centre, so that the
        // rebuild steps outwards, over both bounds
        auto &pop = populationOf(*nm);
        for(std::size_t i = 0; i < pop.size(); ++i) {
            bool const worse_vertex = i == 1 or i == 2;
            pop.at(i)->setInternalFpValues(
                worse_vertex ? std::vector<double>{0.2, -0.2} : std::vector<double>{0.45, -0.45}
            );
            pop.at(i)->process();
        }
        OA::GNelderMeadTestAccess::rebuild(*nm);
        auto const edges = edgesOf(*nm);
        CHECK(edges[0] == Catch::Approx(-0.1));
        CHECK(edges[1] == Catch::Approx(0.1));
    }
}

TEST_CASE(
    "the NSGA-II ranking keeps members of equal crowding distance in their order",
    "[oa][population]"
) {
    // Guards against the order within a front depending on the library's sort: of 36 copies of one
    // point between two others, all but the outer two copies have a crowding distance of 0
    Population pop;
    auto const add = [&pop](double x) {
        pop.push_back(
            std::make_unique<GFitnessPoint>(
                std::vector<double>{x, 2. - x},
                static_cast<double>(pop.size())
            )
        );
    };
    add(0.);
    for(std::size_t copy = 0; copy < 36; ++copy) {
        add(1.);
    }
    add(2.);
    std::vector<Genome::GGenome const *> members;
    for(auto const &p : pop) {
        members.push_back(p.get());
    }

    auto const crowd = OA::crowdingDistances(members);
    for(std::size_t i = 2; i < 36; ++i) {
        CHECK(crowd[i] == 0.);
    }

    // The two ends first, then the outer copies, then the inner copies in their order
    auto const ranked = OA::nonDominatedRank(members);
    REQUIRE(ranked.size() == 38);
    CHECK(std::set<std::size_t>{ranked[0], ranked[1]} == std::set<std::size_t>{0, 37});
    CHECK(std::set<std::size_t>{ranked[2], ranked[3]} == std::set<std::size_t>{1, 36});
    std::vector<std::size_t> inner(ranked.begin() + 4, ranked.end());
    std::vector<std::size_t> expected;
    for(std::size_t i = 2; i < 36; ++i) {
        expected.push_back(i);
    }
    CHECK(inner == expected);
}

TEST_CASE(
    "the one-fifth rule counts a child as good as its parent as a success",
    "[oa][population]"
) {
    // Guards against a plateau counting as failure, which shrinks the step width to its lower clamp
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().step_control = OA::StepControl::ONE_FIFTH;
    // Parents of fitness 1 and 2; children (fitness, parent): (1, 0) equal, (3, 1) worse, (2, 1) equal,
    // (0, 0) better
    fill(ea, {1., 2.}, {1., 3., 2., 0.});
    std::vector<std::size_t> const parent_of{0, 1, 1, 0};
    for(std::size_t c = 0; c < parent_of.size(); ++c) {
        auto traits = std::make_unique<OA::GParentChildPersonalityTraits>();
        traits->setParentId(parent_of[c]);
        populationOf(ea).at(2 + c)->setPersonality(std::move(traits));
    }
    OA::GOptimizationAlgorithmBaseTestAccess::setIteration(ea, 1);
    CHECK(OA::GEvolutionaryAlgorithmTestAccess::offspringSuccess(ea) == 0.75);
}

TEST_CASE("the one-fifth rule leaves a child made by cross-over out", "[oa][population]") {
    // Pins that a cross-over child carries no parent of its own, so the success rate is measured on
    // the children made by duplication only; guards against a cross-over child being scored against
    // the parent the best parent itself once descended from.
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().step_control = OA::StepControl::ONE_FIFTH;
    fill(ea, {1., 5., 9.}, std::vector<double>(4, 9.));
    for(auto const &ind : ea) {
        ind->setPersonality(std::make_unique<OA::GParentChildPersonalityTraits>());
    }
    // The best parent was made as a child of the parent now in the last parent slot
    populationOf(ea).front()->personalityTraits<OA::GParentChildPersonalityTraits>().setParentId(2);
    OA::GOptimizationAlgorithmBaseTestAccess::setIteration(ea, 1);

    OA::GParentChildAlgorithmTestAccess::crossOverEveryChild(ea);
    for(std::size_t c = 3; c < ea.size(); ++c) {
        auto &child = *populationOf(ea).at(c);
        CHECK_FALSE(child.personalityTraits<OA::GParentChildPersonalityTraits>().parentIdSet());
        child.process(); // the best parent's criterion with another parent's tag: fitness 1
    }
    // No child is left to measure, which is no rate of 0
    CHECK_FALSE(OA::GEvolutionaryAlgorithmTestAccess::offspringSuccess(ea).has_value());
}

TEST_CASE(
    "an iteration without a child to measure leaves the global step width",
    "[oa][population]"
) {
    // Every child is made by cross-over and carries no parent of its own, as a late return and the copy in
    // the slot of a failed evaluation do. Guards against no measurement taken for a success rate of 0,
    // which shrinks the step width in every iteration.
    for(auto const control : {OA::StepControl::ONE_FIFTH, OA::StepControl::CSA}) {
        auto const sigma_after = [control](std::uint32_t iterations, double amalgamation) {
            OA::GEvolutionaryAlgorithm ea;
            ea.settings().step_control = control;
            ea.settings().amalgamation_probability = amalgamation;
            ea.settings().population_size = 12;
            ea.settings().n_parents = 3;
            ea.settings().max_iterations = iterations;
            ea.settings().max_stall_iterations = 0;
            ea.settings().report_interval = 0;
            ea.push_back(
                std::make_unique<GStartedSphereT<double>>(
                    std::vector<double>{4., 4.},
                    Genome::Bounds{-10., 10.}
                )
            );
            ea.optimize();
            return ea.globalSigma();
        };
        CAPTURE(control);
        CHECK(sigma_after(20, 1.) == sigma_after(1, 1.));
        CHECK(sigma_after(20, 0.) != sigma_after(1, 0.)); // the children of one parent steer it
    }
}

TEMPLATE_TEST_CASE(
    "the global step width refines down to its lower limit",
    "[oa][population]",
    double,
    float
) {
    // Guards against a group that lifts the global sigma to its default min_sigma of 0.001, and against a
    // globalSigma() below what the groups use where a min_sigma is given
    auto const run = [](OA::StepControl control, std::optional<double> min_sigma) {
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().step_control = control;
        ea.settings().population_size = 40;
        ea.settings().n_parents = 2;
        ea.settings().max_iterations = 150;
        ea.settings().max_stall_iterations = 0;
        ea.settings().report_interval = 0;
        auto start = std::make_unique<GStartedSphereT<TestType>>(
            std::vector<TestType>{4, 4, 4},
            Genome::Bounds{TestType(-10), TestType(10)}
        );
        if(min_sigma) {
            OA::GAdaptionConfig cfg(*start);
            for(std::size_t i = 0; i < 3; ++i) {
                if constexpr(std::is_same_v<TestType, double>) {
                    cfg.groupDouble(i).gauss({.min_sigma = i == 1 ? *min_sigma : 1e-9});
                }
                else {
                    cfg.groupFloat(i).gauss({.min_sigma = i == 1 ? *min_sigma : 1e-9});
                }
            }
            ea.setAdaptionConfig(cfg);
        }
        ea.push_back(std::move(start));
        ea.optimize();
        return std::pair{ea.bestGlobalFitness().raw, ea.globalSigma()};
    };
    for(auto const control : {OA::StepControl::ONE_FIFTH, OA::StepControl::CSA}) {
        CAPTURE(control);
        // With steps of at least 0.001 of the range, 0.02, the best stays about 1e-5. Best of three
        double best = 1.;
        for(std::size_t attempt = 0; attempt < 3 and not(best < 1e-9); ++attempt) {
            auto const [fitness, sigma] = run(control, std::nullopt);
            best = std::min(best, fitness);
            CHECK(sigma < 1e-4);
        }
        CHECK(best < 1e-9);
        // The largest min_sigma given limits the global sigma
        CHECK(run(control, 0.01).second >= 0.01 * (1. - 1e-6));
        CHECK(run(control, 0.001).second >= 0.001 * (1. - 1e-6)); // also the number of the default
    }
}

TEST_CASE("the one-fifth rule leaves the slot of a failed child out", "[oa][population]") {
    // The slot of a failed evaluation holds a copy of another child, which is no trial of its own.
    // Guards against a copy of a successful child counted as a second success.
    for(bool const failed : {false, true}) {
        CAPTURE(failed);
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().step_control = OA::StepControl::ONE_FIFTH;
        // Parents of fitness 1 and 2; children (fitness, parent): (0, 0) better, (3, 1) worse, and
        // (0, 0), whose evaluation failed or not. The first child is the first source of a copy.
        fill(ea, {1., 2.}, {0., 3., 0.});
        std::vector<std::size_t> const parent_of{0, 1, 0};
        for(std::size_t c = 0; c < parent_of.size(); ++c) {
            auto traits = std::make_unique<OA::GParentChildPersonalityTraits>();
            traits->setParentId(parent_of[c]);
            populationOf(ea).at(2 + c)->setPersonality(std::move(traits));
        }
        Gem::Courtier::GBatchOutcome outcome;
        outcome.slots.resize(3);
        if(failed) {
            populationOf(ea).at(4)->mark_as_ignorable();
            outcome.slots[2].state = Gem::Courtier::SlotState::ERROR_REPORTED;
        }
        OA::GOptimizationAlgorithmBaseTestAccess::settleOutcome(ea, populationOf(ea), 2, outcome);
        CHECK(populationOf(ea).at(4)->is_processed());
        OA::GOptimizationAlgorithmBaseTestAccess::setIteration(ea, 1);
        CHECK(
            OA::GEvolutionaryAlgorithmTestAccess::offspringSuccess(ea) == (failed ? 0.5 : 2. / 3.)
        );
    }
}

TEST_CASE("the quality threshold ends a run when the best fitness reaches it", "[oa][population]") {
    // Guards against a threshold set to a known optimum that a run finds exactly but never ends on
    for(auto const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
        OA::GEvolutionaryAlgorithm ea;
        ea.push_back(std::make_unique<GFitnessPoint>(std::vector<double>{0.}, 0., mode));
        ea.settings().emit_termination_reason = false;
        ea.settings().quality_threshold = 2.;
        double const worse = mode == MaxMode::MINIMIZE ? 3. : 1.;
        double const better = mode == MaxMode::MINIMIZE ? 1. : 3.;

        OA::GOptimizationAlgorithmBaseTestAccess::setBestKnown(ea, worse);
        CHECK(OA::GOptimizationAlgorithmBaseTestAccess::settingsHalt(ea).empty());
        OA::GOptimizationAlgorithmBaseTestAccess::setBestKnown(ea, 2.);
        CHECK(OA::GOptimizationAlgorithmBaseTestAccess::settingsHalt(ea) == "quality_threshold");
        OA::GOptimizationAlgorithmBaseTestAccess::setBestKnown(ea, better);
        CHECK(OA::GOptimizationAlgorithmBaseTestAccess::settingsHalt(ea) == "quality_threshold");
    }
}

TEST_CASE(
    "the stall halt and the stall action both fire when the stall counter reaches their setting",
    "[oa][population]"
) {
    // Guards against the two stall settings meaning different counts: the action came one iteration
    // after the halt would have come for the same number
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().emit_termination_reason = false;
    ea.settings().max_stall_iterations = 3;
    ea.settings().stall_counter_threshold = 3;

    OA::GOptimizationAlgorithmBaseTestAccess::setStallCounter(ea, 2);
    CHECK(OA::GOptimizationAlgorithmBaseTestAccess::settingsHalt(ea).empty());
    CHECK_FALSE(OA::GOptimizationAlgorithmBaseTestAccess::stallActionDue(ea));
    OA::GOptimizationAlgorithmBaseTestAccess::setStallCounter(ea, 3);
    CHECK(OA::GOptimizationAlgorithmBaseTestAccess::settingsHalt(ea) == "max_stall_iterations");
    CHECK(OA::GOptimizationAlgorithmBaseTestAccess::stallActionDue(ea));
}

/** Whether a settings struct has the setting stall_counter_threshold */
template <typename settings_type>
concept HasStallCounterThreshold = requires(settings_type s) { s.stall_counter_threshold; };

TEST_CASE(
    "only an algorithm with parents and children has the setting stall_counter_threshold",
    "[oa][population]"
) {
    // Guards against the key standing in the files of algorithms that never act on it
    static_assert(HasStallCounterThreshold<OA::GParentChildSettings>);
    static_assert(not HasStallCounterThreshold<OA::GOptimizationAlgorithmSettings>);
    static_assert(not HasStallCounterThreshold<OA::GNelderMeadSettings>);

    // An algorithm without the setting never acts on a stall, however long it lasts
    OA::GNelderMead nm;
    OA::GOptimizationAlgorithmBaseTestAccess::setStallCounter(nm, 1000);
    CHECK_FALSE(OA::GOptimizationAlgorithmBaseTestAccess::stallActionDue(nm));
    // 0 is never, for an algorithm that has the setting as well
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().stall_counter_threshold = 0;
    OA::GOptimizationAlgorithmBaseTestAccess::setStallCounter(ea, 1000);
    CHECK_FALSE(OA::GOptimizationAlgorithmBaseTestAccess::stallActionDue(ea));
}

TEST_CASE(
    "the Metropolis replacement orders the new parents with ties in their order",
    "[oa][population]"
) {
    // Every child is better than every parent, so each parent slot takes the child behind it: the
    // new parents are the best children, best first, tied ones in their order
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
    auto const children = manyTies(64);
    fill(ea, std::vector<double>(32, 9.), children);
    OA::GEvolutionaryAlgorithmTestAccess::sortMetropolis(ea);

    auto expected = stableOrder(children);
    for(auto &tag : expected) {
        tag += 32.;
    }
    CHECK(tagsOf(ea, 0, 32) == std::vector<double>(expected.begin(), expected.begin() + 32));
}

TEST_CASE(
    "the ranking of sep-CMA-ES is best first with ties by position in both directions",
    "[oa][population]"
) {
    for(auto const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
        OA::GSepCmaEvolutionStrategy cma;
        for(auto &p : population({2., 1., 3., 1., 2.}, mode)) {
            cma.push_back(std::move(p));
        }
        auto const ranked = OA::GSepCmaEvolutionStrategyTestAccess::rank(cma);
        if(mode == MaxMode::MINIMIZE) {
            CHECK(ranked == std::vector<std::size_t>{1, 3, 0, 4, 2});
        }
        else {
            CHECK(ranked == std::vector<std::size_t>{2, 0, 4, 1, 3});
        }
    }
}

TEST_CASE("sep-CMA-ES ranks a failed slot behind every evaluated offspring", "[oa][population]") {
    // Pins the ranking of the slot of a failed evaluation: it is the best by its value, but a copy of another
    // offspring, and comes last; the others keep their order
    OA::GSepCmaEvolutionStrategy cma;
    for(auto &p : population({2., 1., 3., 0.5, 2.})) {
        cma.push_back(std::move(p));
    }
    OA::GSepCmaEvolutionStrategyTestAccess::setFilled(cma, 3);
    CHECK(
        OA::GSepCmaEvolutionStrategyTestAccess::rank(cma) == std::vector<std::size_t>{1, 0, 4, 2, 3}
    );
}

TEST_CASE("sep-CMA-ES gives a failed slot no weight in its update", "[oa][population]") {
    // The copy in a failed slot that is the best by its value moves the mean as if its slot were the worst;
    // a fresh evaluation of the same value pulls the mean towards it. Guards against a copy taking
    // a second share of the recombination weights for the point it copies.
    const auto mean = [](double fourth, bool failed) {
        OA::GSepCmaEvolutionStrategy cma;
        cma.settings().mu = 2;
        auto pop = population({2., 1., 3., fourth});
        for(auto &p : pop) {
            cma.push_back(std::move(p));
        }
        if(failed) {
            OA::GSepCmaEvolutionStrategyTestAccess::setFilled(cma, 3);
        }
        return OA::GSepCmaEvolutionStrategyTestAccess::meanAfterUpdate(cma);
    };
    const std::vector<double> with_copy = mean(0.5, true);
    CHECK(with_copy == mean(9., false));  // the slot as the worst: no weight
    CHECK(with_copy != mean(0.5, false)); // a fresh evaluation takes the first weight
}

/******************************************************************************/

TEST_CASE(
    "the sort of a swarm's neighborhood keeps tied particles in their order",
    "[oa][population]"
) {
    // Guards against tied particles exchanging places, which decides which one is the neighborhood's
    // best and which one is cut first. Many ties, so that an unstable sort would reorder them.
    OA::GSwarmAlgorithm swarm;
    std::vector<double> fitness;
    fitness.reserve(64);
    for(std::size_t i = 0; i < 64; ++i) {
        fitness.push_back(static_cast<double>((i * 7) % 4));
    }
    for(auto &p : population(fitness)) {
        swarm.push_back(std::move(p));
    }
    OA::GSwarmAlgorithmTestAccess::sortOneNeighborhood(swarm);

    std::vector<std::pair<double, double>> sorted; // (fitness, tag)
    for(auto const &p : swarm) {
        sorted.emplace_back(p->rawFitness(0), dynamic_cast<GFitnessPoint const &>(*p).tag());
    }
    CHECK(std::ranges::is_sorted(sorted)); // by fitness, and the tags of equal ones ascending
}

/******************************************************************************/

TEST_CASE("orderForHandOver orders a population with one criterion", "[oa][population][handover]") {
    SECTION("best first, ties in their order, NaN and then the unevaluated last") {
        auto pop = population({3., 1., NAN_MARK, 1., 5., 2.});
        pop[4]->mark_as_due_for_processing();
        OA::orderForHandOver(pop);
        CHECK(tagsOf(pop) == std::vector<double>{1., 3., 5., 0., 2., 4.});
    }

    SECTION("maximization") {
        auto pop = population({1., 3., 2.}, MaxMode::MAXIMIZE);
        OA::orderForHandOver(pop);
        CHECK(tagsOf(pop) == std::vector<double>{1., 2., 0.});
    }

    SECTION("a population in hand-over order stays as it is") {
        auto pop = population({2., 1., 2., 0.});
        OA::orderForHandOver(pop);
        std::vector<Genome::GGenome const *> before;
        for(auto const &p : pop) {
            before.push_back(p.get());
        }
        OA::orderForHandOver(pop);
        for(std::size_t i = 0; i < pop.size(); ++i) {
            CHECK(pop[i].get() == before[i]);
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "orderForHandOver orders a population with several criteria",
    "[oa][population][handover]"
) {
    // Two criteria, minimized. Front 1: five points on x + y = 4; front 2: (3, 3); front 3: (5, 5).
    std::vector<std::vector<double>> const points{
        {5., 5.},
        {3., 1.},
        {2., 2.},
        {3., 3.},
        {4., 0.},
        {1., 3.},
        {0., 4.},
    };
    Population pop;
    for(auto const &p : points) {
        pop.push_back(std::make_unique<GFitnessPoint>(p));
    }
    OA::orderForHandOver(pop);
    auto const ordered = criteriaOf(pop);

    // The best in the first criterion first
    CHECK(ordered[0] == std::vector<double>{0., 4.});
    // The fronts in rank order
    std::set<std::vector<double>> const first_front(ordered.begin(), ordered.begin() + 5);
    CHECK(
        first_front ==
        std::set<std::vector<double>>{{0., 4.}, {1., 3.}, {2., 2.}, {3., 1.}, {4., 0.}}
    );
    CHECK(ordered[5] == std::vector<double>{3., 3.});
    CHECK(ordered[6] == std::vector<double>{5., 5.});

    // A receiver that takes three gets a spread front: both ends and the middle. The trim removes
    // (3, 1) first (at four members the ends contribute more than the three inner points, which tie,
    // and of a tie the first goes), then (1, 3), whose contribution is now the smallest.
    std::set<std::vector<double>> const first_three(ordered.begin(), ordered.begin() + 3);
    CHECK(first_three == std::set<std::vector<double>>{{0., 4.}, {2., 2.}, {4., 0.}});
    CHECK(ordered[3] == std::vector<double>{1., 3.});
    CHECK(ordered[4] == std::vector<double>{3., 1.});
}

/******************************************************************************/

TEST_CASE(
    "orderForHandOver leaves a population with several criteria in hand-over order as it is",
    "[oa][population][handover]"
) {
    // Guards against an order that depends on the order it is given: of members with equal
    // criteria (here two pairs) the trim removes the first, which flipped them on every call, and
    // the rounding of the contributions followed the order of the members
    std::vector<std::vector<double>> const points{
        {2., 2.},
        {1., 3.},
        {3., 1.},
        {1., 3.},
        {0.5, 3.5},
        {3., 1.},
        {4., 4.},
        {2.5, 1.5},
    };
    Population pop;
    for(auto const &[i, p] : Gem::Common::enumerate(points)) {
        pop.push_back(std::make_unique<GFitnessPoint>(p, static_cast<double>(i)));
    }
    OA::orderForHandOver(pop);
    auto const once = tagsOf(pop);
    OA::orderForHandOver(pop);
    CHECK(tagsOf(pop) == once);
    // Members with equal criteria keep their order
    auto const before = [&once](double a, double b) {
        return std::ranges::find(once, a) < std::ranges::find(once, b);
    };
    CHECK(before(1., 3.));
    CHECK(before(2., 5.));
}

/******************************************************************************/

namespace {
/** The sphere in three dimensions, all parameters at the given value */
class GHandOverSphere : public Genome::GGenomeT<GHandOverSphere> {
public:
    using genome_only = void; // a genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "PopulationToolsHandOverSphere";

    explicit GHandOverSphere(double value = 3.) {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.}).init(value);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double s = 0.;
        for(double const x : this->parameterValues<double>()) {
            s += x * x;
        }
        return {s};
    }
};

/**
 * Records, for each algorithm of a run, the parameters of its population when it starts (also of
 * those individuals alone that arrived evaluated) and the parameters of its archive of the best
 * individuals when it ends, the latter in hand-over order.
 */
class GHandOverMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GHandOverMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "PopulationToolsHandOverMonitor";

    std::vector<std::vector<std::vector<double>>> starts;
    std::vector<std::vector<std::vector<double>>> starts_evaluated;
    std::vector<std::vector<std::vector<double>>> ends;

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == Gem::Geneva::InfoMode::INIT) {
            starts.emplace_back();
            starts_evaluated.emplace_back();
            for(auto const &ind : algorithm) {
                starts.back().push_back(ind->parameterValues<double>());
                if(ind->is_processed()) {
                    starts_evaluated.back().push_back(ind->parameterValues<double>());
                }
            }
        }
        else if(when == Gem::Geneva::InfoMode::END) {
            Population copies;
            algorithm.visitBestGlobalIndividuals([&copies](Genome::GGenome const &best) {
                copies.push_back(best.clone());
            });
            OA::orderForHandOver(copies);
            ends.emplace_back();
            for(auto const &c : copies) {
                ends.back().push_back(c->parameterValues<double>());
            }
        }
    }
};

/** @return The sphere at the given point, not evaluated */
std::unique_ptr<GHandOverSphere> sphereAt(std::vector<double> const &point) {
    auto ind = std::make_unique<GHandOverSphere>();
    ind->setParameterValues<double>(point);
    return ind;
}

/** @return An evaluated ZDT1 individual with two criteria at the given point */
std::unique_ptr<Gem::Geneva::Individuals::GParetoBenchmarkIndividual>
paretoPoint(std::vector<double> const &point) {
    auto ind = std::make_unique<Gem::Geneva::Individuals::GParetoBenchmarkIndividual>(
        Gem::Geneva::Individuals::ParetoBenchmark::ZDT1,
        point.size()
    );
    ind->setParameterValues<double>(point);
    ind->process();
    return ind;
}

/** Fails every evaluation of an individual for which a condition holds */
class GFailsWhen : public Gem::Geneva::GFaultInjector {
public:
    explicit GFailsWhen(std::function<bool(Genome::GGenome const &)> condition)
      : condition_(std::move(condition)) {
    }
    Fault evaluate(Genome::GGenome const &item, Gem::Hap::GRandomBase & /* gr */) override {
        return condition_(item) ? Fault::FLAG_ERROR : Fault::NONE;
    }

private:
    std::function<bool(Genome::GGenome const &)> condition_;
};

/** Fails the evaluations for which @p condition holds, as long as the returned guard lives */
[[nodiscard]] auto failWhen(std::function<bool(Genome::GGenome const &)> condition) {
    Gem::Geneva::GFaultInjectorRegistry::set(std::make_unique<GFailsWhen>(std::move(condition)));
    return Gem::Common::GScopeExitT([] { Gem::Geneva::GFaultInjectorRegistry::clear(); });
}

/** @return The path of a termination file of this test case, which does not exist */
std::filesystem::path haltFile() {
    auto file = Gem::Common::Testing::processScratchPath("handover-termination-file");
    std::filesystem::remove(file);
    return file;
}

/** Writes a termination file that counts as modified after the start of any run */
void writeHaltFile(std::filesystem::path const &file) {
    std::ofstream(file) << "stop\n";
    std::filesystem::last_write_time(
        file,
        std::filesystem::file_time_type::clock::now() + std::chrono::hours(1)
    );
}

/** @return The parameters of the bests of @p alg, in any order */
std::multiset<std::vector<double>> archiveOf(OA::GOptimizationAlgorithmBase const &alg) {
    std::multiset<std::vector<double>> points;
    alg.visitBestGlobalIndividuals([&points](Genome::GGenome const &best) {
        points.insert(best.parameterValues<double>());
    });
    return points;
}

/** @return @p points in any order */
std::multiset<std::vector<double>> asSet(std::vector<std::vector<double>> const &points) {
    return {points.begin(), points.end()};
}

/** Settings every algorithm of these runs shares: short, reporting only at start and end */
template <typename algorithm_type>
std::shared_ptr<algorithm_type> shortRun(std::uint32_t iterations) {
    auto alg = std::make_shared<algorithm_type>();
    alg->settings().max_iterations = iterations;
    alg->settings().report_interval = 1000;
    alg->settings().emit_termination_reason = false;
    return alg;
}

/**
 * Counts, in every report of a run, the individuals whose stamped position is not their slot, and
 * records the personality types it sees
 */
class GPositionMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GPositionMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "PopulationToolsPositionMonitor";

    std::size_t n_reports = 0;           ///< The reports seen
    std::size_t n_misplaced = 0;         ///< The individuals whose position was not their slot
    std::set<std::string> personalities; ///< The personality types of the individuals

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == Gem::Geneva::InfoMode::END) {
            return; // the hand-over has reordered the population and cleared the personalities
        }
        ++n_reports;
        for(std::size_t i = 0; i < algorithm.size(); ++i) {
            personalities.insert(populationOf(algorithm).at(i)->personality());
            if(populationOf(algorithm)
                   .at(i)
                   ->personalityTraits<OA::GPositionPersonalityTraits>()
                   .populationPosition() != i) {
                ++n_misplaced;
            }
        }
    }
};

/** A monitor that reads the parents of a mu/lambda algorithm through individualAs() */
class GParentsMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GParentsMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "PopulationToolsParentsMonitor";

    std::size_t n_parents = 0;     ///< The parents read, of all iterations
    std::size_t n_not_parents = 0; ///< Individuals at the place of a parent that are none

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        auto const *const ea = dynamic_cast<OA::GParentChildAlgorithm const *>(&algorithm);
        if(when != Gem::Geneva::InfoMode::ITERATION || ea == nullptr) {
            return;
        }
        for(std::size_t i = 0; i < ea->nParents(); ++i) {
            auto const &parent = ea->individualAs<GHandOverSphere>(i);
            ++n_parents;
            n_not_parents += Gem::Tests::isParent(parent) ? 0 : 1;
        }
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GHandOverMonitor) // NOLINT
GEM_REGISTER_ARCHIVABLE(GPositionMonitor) // NOLINT
GEM_REGISTER_ARCHIVABLE(GParentsMonitor)  // NOLINT

/******************************************************************************/

TEST_CASE("the first individuals of a population are its parents", "[oa][population]") {
    // What nParents() promises to a reader of the parents
    auto const monitor = std::make_shared<GParentsMonitor>();
    auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(3);
    ea->settings().report_interval = 1;
    ea->settings().population_size = 9;
    ea->settings().n_parents = 4;
    ea->push_back(std::make_unique<GHandOverSphere>());
    ea->registerMonitor(monitor);
    ea->optimize();
    CHECK(monitor->n_parents == 3UZ * 4UZ);
    CHECK(monitor->n_not_parents == 0);
}

/******************************************************************************/

TEST_CASE(
    "every algorithm's individuals know their position when the monitors run",
    "[oa][population]"
) {
    // Guards against a position stamped before a selection reordered the population, and against
    // algorithms whose personality carried no position at all
    auto const check = [](const auto &alg) {
        INFO(alg->algorithmMnemonic());
        auto const monitor = std::make_shared<GPositionMonitor>();
        alg->settings().report_interval = 1;
        alg->push_back(std::make_unique<GHandOverSphere>());
        alg->registerMonitor(monitor);
        alg->optimize();
        CHECK(monitor->n_reports == 4); // the start and three iterations
        CHECK(monitor->n_misplaced == 0);
    };
    check(shortRun<OA::GEvolutionaryAlgorithm>(3));
    auto const metropolis = shortRun<OA::GEvolutionaryAlgorithm>(3);
    metropolis->settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
    check(metropolis);
    check(shortRun<OA::GSwarmAlgorithm>(3));
    check(shortRun<OA::GSepCmaEvolutionStrategy>(3));
    check(shortRun<OA::GNelderMead>(3));
    check(shortRun<OA::GGeneralizedSimulatedAnnealing>(3));
}

/******************************************************************************/

TEST_CASE(
    "the EA and sep-CMA-ES install the general personality traits and the hand-over clears them",
    "[oa][population][handover]"
) {
    // Pins the traits type each algorithm installs on its individuals during the run (the
    // parent/child traits for the EA, the position alone for sep-CMA-ES), and that none survives
    // the run
    auto const check = [](const auto &alg, std::string const &expected) {
        INFO(alg->algorithmMnemonic());
        auto const monitor = std::make_shared<GPositionMonitor>();
        alg->settings().report_interval = 1;
        alg->push_back(std::make_unique<GHandOverSphere>());
        alg->registerMonitor(monitor);
        alg->optimize();
        CHECK(monitor->personalities == std::set<std::string>{expected});
        REQUIRE(alg->size() > 1);
        for(auto const &ind : *alg) {
            CHECK(ind->personality() == "PERSONALITY_NONE");
        }
    };
    check(shortRun<OA::GEvolutionaryAlgorithm>(3), "GParentChildPersonalityTraits");
    check(shortRun<OA::GSepCmaEvolutionStrategy>(3), "GPositionPersonalityTraits");
}

/******************************************************************************/

TEST_CASE(
    "a run ends with its population best first and without an algorithm's roles",
    "[oa][population][handover]"
) {
    // Guards against a population that leaves a run in the layout of its algorithm (parents before
    // children) or with the scratch the algorithm gave its individuals
    auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(3);
    ea->settings().population_size = 6;
    ea->settings().n_parents = 2;
    GHandOverSphere const src;
    ea->push_back(src.clone());
    ea->optimize();

    REQUIRE(ea->size() == 6);
    for(auto const &ind : *ea) {
        CHECK(ind->is_processed());
        CHECK(ind->scratch().empty());
    }
    CHECK(std::ranges::is_sorted(*ea, Gem::Geneva::GBestFirst{}));

    // The copies of the bests carry no scratch either: a chain may hand them on
    CHECK(ea->getBestGlobalIndividual<Genome::GGenome>()->scratch().empty());
    for(auto const &best : ea->getBestGlobalIndividuals<Genome::GGenome>()) {
        CHECK(best->scratch().empty());
    }
    for(auto const &best : ea->getBestIterationIndividuals<Genome::GGenome>()) {
        CHECK(best->scratch().empty());
    }
}

/******************************************************************************/

TEST_CASE(
    "a run starts from the individuals it is given in hand-over order",
    "[oa][population][handover]"
) {
    // A user's evaluated individuals may stand in any order; Nelder-Mead builds its simplex around
    // the first one, which is the best
    auto const monitor = std::make_shared<GHandOverMonitor>();
    auto const nm = shortRun<OA::GNelderMead>(1);
    nm->settings().n_simplices = 1;
    for(double const v : {3., 1., 2.}) {
        auto ind = std::make_unique<GHandOverSphere>(v);
        ind->process();
        nm->push_back(std::move(ind));
    }
    nm->registerMonitor(monitor);
    nm->optimize();
    REQUIRE(monitor->starts.size() == 1);
    CHECK(monitor->starts[0][0] == std::vector<double>(3, 1.));
}

/******************************************************************************/

TEST_CASE(
    "each algorithm of a chain builds its structure from the set the one before handed over",
    "[oa][population][handover][goptimizer]"
) {
    // Guards against a receiver starting from another individual than the best one it is given
    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    go.push_back(GHandOverSphere().clone());

    SECTION("ea, nm") {
        auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(3);
        ea->settings().population_size = 6;
        ea->settings().n_parents = 2;
        go.addAlgorithm(ea);
        go.addAlgorithm(shortRun<OA::GNelderMead>(2));
        go.optimize();
        REQUIRE(monitor->starts.size() == 2);
        REQUIRE(monitor->ends.size() == 2);
        CHECK(monitor->starts[1][0] == monitor->ends[0][0]);
    }

    SECTION("nm, nm, cgd") {
        go.addAlgorithm(shortRun<OA::GNelderMead>(3));
        auto const nm = shortRun<OA::GNelderMead>(3);
        nm->settings().n_simplices = 2;
        go.addAlgorithm(nm);
        auto const cgd = shortRun<OA::GConjugateGradientDescent>(2);
        cgd->settings().n_starting_points = 1;
        go.addAlgorithm(cgd);
        go.optimize();
        REQUIRE(monitor->starts.size() == 3);
        REQUIRE(monitor->ends.size() == 3);
        // The second Nelder-Mead seeds its two simplices with the two best of the first one
        CHECK(monitor->starts[1][0] == monitor->ends[0][0]);
        CHECK(std::ranges::contains(monitor->starts[1], monitor->ends[0][1]));
        // The descent starts from the best of the second Nelder-Mead
        CHECK(monitor->starts[2][0] == monitor->ends[1][0]);
    }
}

/******************************************************************************/

TEST_CASE(
    "a receiver that takes fewer than a Pareto run hands over gets the first of its order",
    "[oa][population][handover][goptimizer][pareto]"
) {
    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    // Four points of the true front, which nothing dominates: the archive holds at least them
    for(double const x : {0., 0.25, 0.5, 0.99}) {
        go.push_back(paretoPoint({x, 0., 0.}));
    }
    auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(3);
    ea->settings().population_size = 12;
    ea->settings().n_parents = 4;
    ea->settings().sorting_mode =
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_PARETO;
    go.addAlgorithm(ea);
    auto const cgd = shortRun<OA::GConjugateGradientDescent>(1);
    cgd->settings().n_starting_points = 3;
    go.addAlgorithm(cgd);
    go.optimize();

    REQUIRE(monitor->starts.size() == 2);
    REQUIRE(monitor->ends.size() == 2);
    REQUIRE(monitor->ends[0].size() >= 3);
    for(std::size_t i = 0; i < 3; ++i) {
        CAPTURE(i);
        CHECK(monitor->starts[1][i] == monitor->ends[0][i]);
    }
}

/******************************************************************************/

TEST_CASE(
    "an individual leaves an algorithm with its results but without scratch or veto or role",
    "[oa][population][handover]"
) {
    // The EA may not run the post-processor of its individuals and vetoes it. Guards against a veto
    // that stays on what the run hands out, which would keep the post-processor from running under
    // the next algorithm or in the user's hands.
    auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(2);
    ea->settings().population_size = 6;
    ea->settings().n_parents = 2;
    auto ind = std::make_unique<GHandOverSphere>();
    ind->registerPostProcessor(
        std::make_unique<Gem::Geneva::GEvolutionaryAlgorithmPostOptimizer>("never-read.json")
    );
    ea->push_back(std::move(ind));
    ea->optimize();

    auto const check = [](Genome::GGenome const &out) {
        CHECK(out.scratch().empty());
        CHECK(out.mayBePostProcessed());
        REQUIRE(out.is_processed());
        auto const v = out.parameterValues<double>();
        CHECK(out.rawFitness(0) == (v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
    };
    for(auto const &member : *ea) {
        check(*member);
    }
    check(*ea->getBestGlobalIndividual<Genome::GGenome>());
    check(*ea->getBestIterationIndividual<Genome::GGenome>());
    for(auto const &best : ea->getBestGlobalIndividuals<Genome::GGenome>()) {
        check(*best);
    }
}

/******************************************************************************/

TEST_CASE(
    "a chain hands on exactly the archive of the algorithm before",
    "[oa][population][handover][goptimizer]"
) {
    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    go.push_back(sphereAt({3., 3., 3.}));
    auto const first = shortRun<OA::GEvolutionaryAlgorithm>(1);
    first->settings().population_size = 8;
    first->settings().n_parents = 2;
    auto const second = shortRun<OA::GEvolutionaryAlgorithm>(1);
    second->settings().population_size = 20;
    second->settings().n_parents = 2;
    go.addAlgorithm(first);
    go.addAlgorithm(second);

    SECTION("after a regular end, with the children where the archive has places for them") {
        go.optimize();
        CHECK(archiveOf(*first).size() > first->settings().n_parents);
    }

    SECTION("after an early end") {
        // Every child of the second iteration fails: the first algorithm ends early with parents
        // of its first iteration. Guards against its best handed on twice.
        first->settings().max_iterations = 3;
        auto const injected = failWhen([&monitor](Genome::GGenome const &item) {
            return monitor->starts.size() == 1 && item.assignedIteration() == 1;
        });
        go.optimize();
        REQUIRE(go.earlyEnds().size() == 1);
        CHECK(first->evaluatedAnything());
    }

    REQUIRE(monitor->starts_evaluated.size() == 2);
    CHECK_FALSE(monitor->starts_evaluated[1].empty());
    CHECK(asSet(monitor->starts_evaluated[1]) == archiveOf(*first));
}

/******************************************************************************/

TEST_CASE(
    "two individuals of equal fitness and different parameters both go on through a chain",
    "[oa][population][handover][goptimizer]"
) {
    // Guards against one of two different solutions being taken for the other since both have the
    // same fitness. Both start as parents; the plus selection keeps them in the population, though
    // possibly as children after the only iteration.
    std::vector<double> const a{1., 2., 0.};
    std::vector<double> const b{2., 1., 0.};
    auto const fitness = [](std::vector<double> const &point) {
        auto const ind = sphereAt(point);
        ind->process();
        return ind->rawFitness(0);
    };
    REQUIRE(fitness(a) == fitness(b));

    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    go.push_back(sphereAt(a));
    go.push_back(sphereAt(b));
    auto const first = shortRun<OA::GEvolutionaryAlgorithm>(1);
    first->settings().population_size = 4;
    first->settings().n_parents = 2;
    first->settings().sorting_mode = OA::SortingMode::MU_PLUS_NU_SINGLE;
    auto const second = shortRun<OA::GEvolutionaryAlgorithm>(1);
    second->settings().population_size = 10;
    second->settings().n_parents = 2;
    go.addAlgorithm(first);
    go.addAlgorithm(second);
    go.optimize();
    REQUIRE(monitor->starts_evaluated.size() == 2);
    CHECK(std::ranges::contains(monitor->starts_evaluated[1], a));
    CHECK(std::ranges::contains(monitor->starts_evaluated[1], b));
}

/******************************************************************************/

TEST_CASE(
    "a Pareto run hands nothing dominated on",
    "[oa][population][handover][goptimizer][pareto]"
) {
    // The first of the start individuals dominates the second and the third, which are parents.
    auto const best = paretoPoint({0.2, 0., 0.});
    auto const worse = paretoPoint({0.3, 0.5, 0.5});
    auto const worst = paretoPoint({0.4, 0.9, 0.9});
    REQUIRE(OA::paretoDominates(*best, *worse));
    REQUIRE(OA::paretoDominates(*worse, *worst));

    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    for(auto const *const ind : {best.get(), worse.get(), worst.get()}) {
        go.push_back(ind->clone());
    }
    auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(1);
    ea->settings().population_size = 8;
    ea->settings().n_parents = 4;
    ea->settings().sorting_mode =
        GENERATE(OA::SortingMode::MU_PLUS_NU_PARETO, OA::SortingMode::MU_COMMA_NU_PARETO);
    auto const second = shortRun<OA::GEvolutionaryAlgorithm>(1);
    second->settings().population_size = 20;
    second->settings().n_parents = 2;
    go.addAlgorithm(ea);
    go.addAlgorithm(second);

    SECTION("after a regular end") {
        go.optimize();
        CHECK(go.earlyEnds().empty());
    }

    SECTION("after an early end, with a shortened population") {
        // The fourth parent, a given one, fails, which no copy may replace; the others are evaluated
        auto due = paretoPoint({0.5, 0.95, 0.95});
        due->mark_as_due_for_processing();
        go.push_back(std::move(due));
        auto const injected = failWhen([&monitor](Genome::GGenome const &item) {
            return monitor->starts.size() == 1 && Gem::Tests::isParent(item);
        });
        go.optimize();
        CHECK(go.earlyEnds().size() == 1);
    }

    REQUIRE(monitor->starts_evaluated.size() == 2);
    REQUIRE_FALSE(monitor->starts_evaluated[1].empty());
    for(auto const &x : monitor->starts_evaluated[1]) {
        for(auto const &y : monitor->starts_evaluated[1]) {
            CHECK_FALSE(OA::paretoDominates(*paretoPoint(x), *paretoPoint(y)));
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "a chain goes on with what an algorithm was given if it evaluated nothing",
    "[oa][population][handover][goptimizer]"
) {
    // Every evaluation of the descent fails. It hands nothing on; the next algorithm starts from
    // the individuals the descent was given, and a warning and the final report say so. Guards
    // against a chain that goes on with what is left of a failed algorithm, and against a failure
    // of the whole evaluation that passes for an ordinary early end.
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset_log([] { GEM_LOGGER.resetLogTargets(); });

    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    std::vector<std::vector<double>> const seeds{{3., 0., 0.}, {0., 2., 0.}, {0., 0., 1.}};
    for(auto const &seed : seeds) {
        go.push_back(sphereAt(seed));
    }
    auto const make_ea = [](std::size_t size) {
        auto ea = shortRun<OA::GEvolutionaryAlgorithm>(1);
        ea->settings().population_size = size;
        ea->settings().n_parents = 2;
        return ea;
    };
    auto const cgd = shortRun<OA::GConjugateGradientDescent>(2);
    cgd->settings().n_starting_points = 1;
    std::size_t position = 0; // of the descent in the chain
    auto const injected = failWhen([&monitor, &position](Genome::GGenome const & /* item */) {
        return monitor->starts.size() == position + 1;
    });

    SECTION("as the first of the chain") {
        go.addAlgorithm(cgd);
        go.addAlgorithm(make_ea(8));
        go.optimize();
        REQUIRE(monitor->starts.size() == 2);
        CHECK(monitor->starts_evaluated[1].empty());
        REQUIRE(monitor->starts[1].size() >= seeds.size());
        CHECK(std::ranges::equal(monitor->starts[1] | std::views::take(seeds.size()), seeds));
        CHECK(go.getBestGlobalIndividual<Genome::GGenome>()->is_processed());
    }

    SECTION("later in the chain") {
        // More individuals than the archive of the descent holds, so that it would lose some
        position = 1;
        auto const first = make_ea(16);
        first->settings().n_record_best_individuals = 14;
        go.addAlgorithm(first);
        go.addAlgorithm(cgd);
        go.addAlgorithm(make_ea(20));
        go.optimize();
        REQUIRE(monitor->starts.size() == 3);
        CHECK(archiveOf(*first).size() > cgd->settings().n_record_best_individuals);
        CHECK(asSet(monitor->starts_evaluated[2]) == archiveOf(*first));
    }

    SECTION("as the last of the chain") {
        position = 1;
        auto const first = make_ea(8);
        go.addAlgorithm(first);
        go.addAlgorithm(cgd);
        go.optimize();
        // The run has the result of the algorithm before
        CHECK(go.size() == archiveOf(*first).size());
        CHECK(
            go.getBestGlobalIndividual<Genome::GGenome>()->rawFitness(0) ==
            first->getBestGlobalIndividual<Genome::GGenome>()->rawFitness(0)
        );
    }

    CHECK_FALSE(cgd->evaluatedAnything());
    REQUIRE(go.earlyEnds().size() == 1);
    CHECK(go.earlyEnds().front().algorithm == "cgd");
    CHECK(go.earlyEnds().front().position == position);
    std::string const where = "cgd (position " + std::to_string(position) + " of the chain)";
    std::string const nothing = "NOTHING AT ALL WAS EVALUATED";
    std::string const reason = "No individual of the submission could be evaluated at all";
    CHECK(log->messagesWith({where, nothing, reason, "has no result"}).size() == 1);
    CHECK(log->messagesWith({where, nothing, reason, "The run is complete, but"}).size() == 1);
}

/******************************************************************************/

namespace {
/** Longer than the time limit of one second that the test sets */
constexpr std::chrono::milliseconds BEYOND_LIMIT{1100};

/**
 * Evaluates one item after the other, and none once the wait of the submission has ended; if asked,
 * it lets the time limit pass before its first submission
 */
class GOneByOneConsumer final : public Gem::Courtier::GBaseConsumerT<Genome::GGenome> {
public:
    explicit GOneByOneConsumer(bool pauses)
      : pauses_(pauses) {
    }

private:
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy &policy,
        std::span<Gem::Courtier::GSlotReport> /* reports */
    ) override {
        if(std::exchange(pauses_, false)) {
            std::this_thread::sleep_for(BEYOND_LIMIT);
        }
        for(auto &item : items) {
            if(policy.wait_end.reached()) {
                return;
            }
            if(item->is_due_for_processing()) {
                try {
                    item->process();
                }
                // NOLINTNEXTLINE(bugprone-empty-catch): the item holds the error
                catch(std::exception const &) { /* nothing */
                }
            }
        }
    }

    bool pauses_;
};
} // namespace

TEST_CASE(
    "a chain goes on with what an algorithm was given if a halt came before any evaluation",
    "[oa][population][handover][goptimizer]"
) {
    // The time limit of the first algorithm ends it in its first submission. It holds two bests and
    // is given five individuals. Guards against a chain that goes on with the archive of an
    // algorithm that did nothing and loses the rest, against a halt that nobody reports, and
    // against a failure of the evaluation that hides behind the halt.
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset_log([] { GEM_LOGGER.resetLogTargets(); });
    auto &registry = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance();
    Gem::Common::GScopeExitT const clear_registry([&registry] { registry.clear(); });

    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    std::vector<std::vector<double>> const
        seeds{{0., 0., 1.}, {0., 2., 0.}, {3., 0., 0.}, {0., 0., 4.}, {0., 4.5, 0.}};
    bool const evaluated = GENERATE(true, false);
    for(auto const &seed : seeds) {
        auto ind = sphereAt(seed);
        if(evaluated) {
            ind->process();
        }
        go.push_back(std::move(ind));
    }
    auto const run = [&](auto const &halted, bool pauses) {
        registry.clear();
        registry.setConsumer(std::make_shared<GOneByOneConsumer>(pauses));
        halted->settings().n_record_best_individuals = 2;
        go.addAlgorithm(halted);
        auto const next = shortRun<OA::GEvolutionaryAlgorithm>(1);
        next->settings().population_size = 8;
        next->settings().n_parents = 2;
        go.addAlgorithm(next);
        go.optimize();
        CHECK_FALSE(halted->evaluatedAnything());
        CHECK_FALSE(halted->earlyEnd().has_value());
    };
    auto const limit = [](auto &alg) {
        alg.settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
    };
    auto const cgd = shortRun<OA::GConjugateGradientDescent>(3);
    bool errors = false;

    SECTION("in an algorithm that needs every value") {
        limit(*cgd);
        run(cgd, true);
    }
    SECTION("in an algorithm that fills its open slots") {
        auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(3);
        limit(*ea);
        ea->settings().population_size = 8;
        ea->settings().n_parents = 2;
        run(ea, true);
    }
    SECTION("while its evaluations fail") {
        errors = true;
        limit(*cgd);
        auto const injected = failWhen([&](Genome::GGenome const & /* item */) {
            if(monitor->starts.size() != 1) {
                return false;
            }
            std::this_thread::sleep_for(BEYOND_LIMIT);
            return true;
        });
        run(cgd, false);
    }

    REQUIRE(monitor->starts.size() == 2);
    REQUIRE(monitor->starts[1].size() >= seeds.size());
    CHECK(std::ranges::equal(monitor->starts[1] | std::views::take(seeds.size()), seeds));
    CHECK(monitor->starts_evaluated[1].size() == (evaluated ? seeds.size() : 0));
    REQUIRE(go.earlyEnds().size() == 1);
    CHECK(go.earlyEnds().front().position == 0);
    std::string const reason = go.earlyEnds().front().reason;
    CHECK_THAT(reason, ContainsSubstring("NOTHING AT ALL WAS EVALUATED"));
    CHECK_THAT(reason, ContainsSubstring("the halt came before any evaluation had succeeded"));
    CHECK_THAT(reason, ContainsSubstring("5 individual(s) this algorithm started from"));
    CHECK_THAT(reason, not ContainsSubstring("almost certainly"));
    CHECK(reason.contains("Fault injected") == errors);
    CHECK(reason.contains("No evaluation had reported an error") != errors);
    CHECK(log->messagesWith({"(position 0 of the chain)", "has no result", reason}).size() == 1);
    CHECK(log->messagesWith({"The run is complete, but", reason}).size() == 1);
}

/******************************************************************************/

TEST_CASE(
    "what a dropped iteration evaluated joins the bests but not the final checkpoint",
    "[oa][population][handover][checkpoint]"
) {
    // With checkpoints a halt within an iteration takes the simplex method back to the state before it.
    // The one evaluation of the second iteration that succeeded still counts for the results.
    std::filesystem::path const file = haltFile();
    std::filesystem::path const cp_dir =
        Gem::Common::Testing::processScratchPath("handover-dropped-iteration");
    Gem::Common::GScopeExitT const clean_up([&] {
        std::filesystem::remove(file);
        std::filesystem::remove_all(cp_dir);
    });
    auto const make_nm = [&cp_dir] {
        auto nm = shortRun<OA::GNelderMead>(5);
        nm->settings().n_simplices = 2;
        nm->settings().n_record_best_individuals = 0; // all of them
        nm->settings().checkpoint_interval = 100;     // the final one only
        nm->settings().checkpoint_directory = cp_dir;
        return nm;
    };
    auto const nm = make_nm();
    nm->settings().termination_file = file.string();
    nm->push_back(std::make_unique<GHandOverSphere>());

    std::atomic<int> n_calls{0}; // in the second iteration
    std::vector<double> evaluated;
    {
        auto const injected = failWhen([&](Genome::GGenome const &item) {
            if(item.assignedIteration() != 1) {
                return false;
            }
            if(n_calls.fetch_add(1) == 0) {
                evaluated = item.parameterValues<double>();
                return false;
            }
            writeHaltFile(file);
            return true;
        });
        nm->optimize();
    }
    REQUIRE(n_calls > 1);
    CHECK_FALSE(nm->earlyEnd().has_value());
    CHECK(nm->haltedWithinIteration().has_value());
    CHECK(nm->iteration() == 1);
    CHECK(archiveOf(*nm).contains(evaluated));
    CHECK(
        nm->bestGlobalFitness() ==
        nm->getBestGlobalIndividual<Gem::Geneva::Genome::GGenome>()->fitness()
    );

    std::filesystem::path final_checkpoint;
    for(auto const &entry : std::filesystem::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(final_checkpoint.empty());
    auto const resumed = make_nm();
    resumed->loadCheckpoint(final_checkpoint);
    CHECK(resumed->iteration() == 0);
    CHECK_FALSE(archiveOf(*resumed).empty());
    CHECK_FALSE(archiveOf(*resumed).contains(evaluated));
}

/******************************************************************************/

TEST_CASE(
    "the best known fitness counts what a halted iteration found",
    "[oa][population][handover][checkpoint][bests]"
) {
    // The trials of the first line search improve on the start; a halt breaks the iteration off
    // while the point they lead to is evaluated. With checkpoints the state before the iteration
    // takes its place, and the final checkpoint holds that. Guards against a best known fitness that
    // is worse than the first entry of the archive.
    bool const with_checkpoints = GENERATE(false, true);
    CAPTURE(with_checkpoints);
    std::filesystem::path const file = haltFile();
    std::filesystem::path const cp_dir =
        Gem::Common::Testing::processScratchPath("handover-halted-iteration");
    Gem::Common::GScopeExitT const clean_up([&] {
        std::filesystem::remove(file);
        std::filesystem::remove_all(cp_dir);
    });
    auto const cgd = shortRun<OA::GConjugateGradientDescent>(5);
    cgd->settings().n_starting_points = 1;
    cgd->settings().checkpoint_interval = with_checkpoints ? 100 : 0; // the final one only
    cgd->settings().checkpoint_directory = cp_dir;
    cgd->settings().termination_file = file.string();
    cgd->push_back(std::make_unique<GHandOverSphere>());
    double const start = 27.;
    std::atomic<int> n_calls{0}; // in the second iteration
    {
        // The first round of the search has four trials
        auto const injected = failWhen([&](Genome::GGenome const &item) {
            if(item.assignedIteration() != 1 || n_calls.fetch_add(1) < 4) {
                return false;
            }
            writeHaltFile(file);
            return true;
        });
        cgd->optimize();
    }
    REQUIRE(n_calls > 4);
    REQUIRE_FALSE(cgd->earlyEnd().has_value());
    REQUIRE(cgd->haltedWithinIteration().has_value());
    auto const best = cgd->getBestGlobalIndividual<GHandOverSphere>();
    REQUIRE(best->rawFitness(0) < start - 1e-3); // more than a difference quotient gives
    CHECK(cgd->bestGlobalFitness() == best->fitness());

    if(with_checkpoints) {
        OA::GConjugateGradientDescent resumed;
        for(auto const &entry : std::filesystem::directory_iterator(cp_dir)) {
            if(entry.path().filename().string().contains("-final-")) {
                resumed.loadCheckpoint(entry.path());
            }
        }
        REQUIRE_FALSE(resumed.empty());
        CHECK(
            resumed.bestGlobalFitness() ==
            resumed.getBestGlobalIndividual<GHandOverSphere>()->fitness()
        );
        CHECK(resumed.bestGlobalFitness().raw > best->rawFitness(0));
    }
}

/******************************************************************************/

TEST_CASE(
    "a second run after one that evaluated nothing starts from the same individuals",
    "[oa][population][handover][goptimizer]"
) {
    // Guards against a failure that stays with the optimizer or the algorithm
    auto const monitor = std::make_shared<GHandOverMonitor>();
    Gem::Geneva::GOptimizer go;
    go.registerMonitor(monitor);
    go.push_back(sphereAt({3., 1., 2.}));
    auto const cgd = shortRun<OA::GConjugateGradientDescent>(2);
    cgd->settings().n_starting_points = 1;
    go.addAlgorithm(cgd);
    {
        auto const injected = failWhen([](Genome::GGenome const & /* item */) { return true; });
        go.optimize();
    }
    REQUIRE(go.earlyEnds().size() == 1);
    go.optimize();
    CHECK(go.earlyEnds().empty());
    CHECK(cgd->evaluatedAnything());
    REQUIRE(monitor->starts.size() == 2);
    CHECK(monitor->starts[1] == monitor->starts[0]);
    CHECK(go.getBestGlobalIndividual<Genome::GGenome>()->rawFitness(0) <= 14.);
}

/******************************************************************************/

TEST_CASE(
    "a run of which nothing at all was evaluated says so when it is asked for its result",
    "[oa][population][handover][goptimizer]"
) {
    // Guards against the message that no optimization has run yet, after one that failed
    Gem::Geneva::GOptimizer go;
    go.push_back(sphereAt({3., 3., 3.}));
    go.addAlgorithm(shortRun<OA::GConjugateGradientDescent>(2));
    auto const injected = failWhen([](Genome::GGenome const & /* item */) { return true; });
    go.optimize();
    CHECK(go.size() == 1);
    CHECK_THROWS_WITH(
        go.getBestGlobalIndividual<Genome::GGenome>(),
        ContainsSubstring("No best individual has been recorded")
    );
}

/******************************************************************************/

TEST_CASE(
    "every algorithm refuses a run without an individual with one message that names it",
    "[oa][population][handover]"
) {
    auto const refuses = []<typename algorithm_type> {
        auto const alg = shortRun<algorithm_type>(1);
        CAPTURE(alg->algorithmName());
        CHECK_THROWS_WITH(
            alg->optimize(),
            ContainsSubstring("\"" + alg->algorithmName() + "\" got no individual to start from")
        );
    };
    refuses.template operator()<OA::GEvolutionaryAlgorithm>();
    refuses.template operator()<OA::GNelderMead>();
    refuses.template operator()<OA::GConjugateGradientDescent>();
    refuses.template operator()<OA::GStandardPSO2011>();
    refuses.template operator()<OA::GSepCmaEvolutionStrategy>();
    refuses.template operator()<OA::GCmaEvolutionStrategy>();
    refuses.template operator()<OA::GGeneralizedSimulatedAnnealing>();
    refuses.template operator()<OA::GParameterScan>();
    refuses.template operator()<OA::GSwarmAlgorithm>();
    refuses.template operator()<OA::GAntColonyOptimization>();
}

/******************************************************************************/

TEST_CASE(
    "an algorithm sizes its population alike from one or several individuals and keeps the best "
    "first",
    "[oa][population][handover]"
) {
    // Guards against a setup that depends on how many individuals were given, or that loses the
    // best of them: each starts from a population of its own size with the best given one at slot 0
    auto const starts = []<typename algorithm_type>(std::vector<double> const &values) {
        auto const monitor = std::make_shared<GHandOverMonitor>();
        auto const alg = shortRun<algorithm_type>(1);
        for(double const v : values) {
            auto ind = std::make_unique<GHandOverSphere>(v);
            ind->process();
            alg->push_back(std::move(ind));
        }
        alg->registerMonitor(monitor);
        alg->optimize();
        REQUIRE(monitor->starts.size() == 1);
        return monitor->starts[0];
    };
    auto const check = [&starts]<typename algorithm_type> {
        auto const from_one = starts.template operator()<algorithm_type>({1.});
        auto const from_several =
            starts.template operator()<algorithm_type>({3., 2., 1., 2.5, 1.5});
        CHECK(from_one.size() == from_several.size());
        CHECK(from_one.front() == std::vector<double>(3, 1.));
        CHECK(from_several.front() == std::vector<double>(3, 1.));
    };
    check.template operator()<OA::GEvolutionaryAlgorithm>();
    check.template operator()<OA::GNelderMead>();
    check.template operator()<OA::GConjugateGradientDescent>();
    check.template operator()<OA::GStandardPSO2011>();
    check.template operator()<OA::GSepCmaEvolutionStrategy>();
    check.template operator()<OA::GCmaEvolutionStrategy>();
    check.template operator()<OA::GGeneralizedSimulatedAnnealing>();
    check.template operator()<OA::GSwarmAlgorithm>();
    check.template operator()<OA::GAntColonyOptimization>();
}

/******************************************************************************/

TEST_CASE("SPSO-2011 and sep-CMA-ES end a run in hand-over order", "[oa][population][handover]") {
    // Neither keeps its best at slot 0 during the run; the base orders the population at its end
    SECTION("SPSO-2011") {
        auto const pso = shortRun<OA::GStandardPSO2011>(3);
        pso->push_back(GHandOverSphere().clone());
        pso->optimize();
        REQUIRE(pso->size() > 1);
        CHECK(std::ranges::is_sorted(*pso, Gem::Geneva::GBestFirst{}));
        CHECK(
            populationOf(*pso).front()->rawFitness(0) ==
            pso->getBestIterationIndividual<Genome::GGenome>()->rawFitness(0)
        );
    }
    SECTION("sep-CMA-ES") {
        auto const cma = shortRun<OA::GSepCmaEvolutionStrategy>(3);
        cma->push_back(GHandOverSphere().clone());
        cma->optimize();
        REQUIRE(cma->size() > 1);
        CHECK(std::ranges::is_sorted(*cma, Gem::Geneva::GBestFirst{}));
    }
}

/******************************************************************************/

TEST_CASE(
    "a run refuses an individual that carries an algorithm's scratch",
    "[oa][population][handover]"
) {
    // Guards against a run that builds its structure on another algorithm's roles: the check holds
    // in every build, not only with debug checks
    auto const nm = shortRun<OA::GNelderMead>(1);
    nm->push_back(GHandOverSphere(1.).clone());
    auto marked = GHandOverSphere(2.).clone();
    marked->setPersonality(std::make_unique<OA::GParentChildPersonalityTraits>());
    nm->push_back(std::move(marked));
    CHECK_THROWS_WITH(
        nm->optimize(),
        ContainsSubstring("\"Nelder-Mead Simplex\" was given an individual at position 1")
    );
}

/******************************************************************************/

namespace {
/** A front of points on the unit sphere's positive part (minimized), drawn by a standard engine */
Population sphereFront(std::size_t n_members, std::size_t n_criteria) {
    std::mt19937 engine(std::random_device{}());
    std::normal_distribution<double> normal;
    Population pop;
    for(std::size_t i = 0; i < n_members; ++i) {
        std::vector<double> p(n_criteria);
        for(auto &x : p) {
            x = std::abs(normal(engine));
        }
        double const norm =
            std::sqrt(std::ranges::fold_left(p, 0., [](double s, double x) { return s + x * x; }));
        for(auto &x : p) {
            x = 10. * x / norm;
        }
        pop.push_back(std::make_unique<GFitnessPoint>(p, static_cast<double>(i)));
    }
    return pop;
}
} // namespace

TEST_CASE("the cost of the hand-over order and of the scratch check", "[.handover-cost]") {
    // Not part of a test run: it measures. Invoke by hand with "[handover-cost]".
    for(std::size_t const n_members : {100, 500}) {
        for(std::size_t const n_criteria : {2, 3, 5}) {
            auto pop = sphereFront(n_members, n_criteria);
            auto const start = std::chrono::steady_clock::now();
            OA::orderForHandOver(pop);
            std::chrono::duration<double> const took = std::chrono::steady_clock::now() - start;
            std::cout << "orderForHandOver: one front of " << n_members << " members, "
                      << n_criteria << " criteria: " << took.count() << " s" << '\n';
            CHECK(pop.size() == n_members);
        }
    }

    Population pop;
    for(std::size_t i = 0; i < 10000; ++i) {
        pop.push_back(std::make_unique<GFitnessPoint>());
    }
    auto const start = std::chrono::steady_clock::now();
    auto const with_scratch =
        std::ranges::find_if(pop, [](auto const &ind) { return not ind->scratch().empty(); });
    std::chrono::duration<double> const took = std::chrono::steady_clock::now() - start;
    std::cout << "scratch check over 10000 individuals: " << took.count() << " s" << '\n';
    CHECK(with_scratch == pop.end());
}

/******************************************************************************/

TEST_CASE(
    "a quality threshold or a termination file ends a run as soon as it is set",
    "[oa][population]"
) {
    // Pins that each of the two settings acts by being set, with no switch beside it, and that a
    // run without them goes to its maximum of iterations
    auto const iterations = [](auto const &configure) {
        auto const ea = shortRun<OA::GEvolutionaryAlgorithm>(20);
        ea->push_back(std::make_unique<GHandOverSphere>());
        configure(ea->settings());
        ea->optimize();
        return ea->iteration();
    };
    CHECK(iterations([](auto &) {}) == 20);
    // Every fitness of the sphere (at most 75) is better than this threshold
    CHECK(iterations([](auto &s) { s.quality_threshold = 1000.; }) < 3);

    // A file modified after the start of the run: its time of modification lies in the future
    std::filesystem::path const file = haltFile();
    writeHaltFile(file);
    CHECK(iterations([&file](auto &s) { s.termination_file = file.string(); }) < 3);
    std::filesystem::remove(file);
}

/******************************************************************************/
// The rules by which an algorithm moves its individuals, by the numbers: a run that converges says
// little about them, as it does so with exchanged coefficients as well.

TEST_CASE("Nelder-Mead shrinks a simplex towards its best vertex", "[oa][population][nm]") {
    using Access = OA::GNelderMeadTestAccess;
    constexpr Genome::Unbounded UNIT{.init_range = {-1., 1.}};
    auto const nm = nelderMeadFrom(GStartedSphereT<double>({0., 0.}, UNIT), 1);
    nm->settings().sigma = 0.25;
    auto &pop = populationOf(*nm);
    std::vector<std::vector<double>> const before{{4., -8.}, {1., 2.}, {-3., 6.}};
    for(std::size_t v = 0; v < before.size(); ++v) {
        pop.at(v)->setInternalFpValues(before[v]);
        pop.at(v)->process();
    }
    std::vector<double> const trial = pop.at(3)->internalFpValues();

    Access::shrink(*nm, 0, 1); // the best is (1, 2)
    CHECK(pop.at(0)->internalFpValues() == std::vector<double>{1.75, -0.5});
    CHECK(pop.at(1)->internalFpValues() == before[1]);
    CHECK(pop.at(2)->internalFpValues() == std::vector<double>{0., 3.});
    CHECK(pop.at(3)->internalFpValues() == trial);
    // The moved vertices have no value any more, the best keeps its own
    CHECK(pop.at(0)->is_due_for_processing());
    CHECK(pop.at(1)->is_processed());
    CHECK(pop.at(2)->is_due_for_processing());
}

TEST_CASE(
    "a particle moves by its velocity and towards the three bests",
    "[oa][population][swarm]"
) {
    // Each coefficient alone, the other three 0: the step points to its best and is at most the
    // coefficient times the distance, as the random factor lies in [0, 1)
    using Access = OA::GSwarmAlgorithmTestAccess;
    using Point = std::vector<double>;
    constexpr Genome::Unbounded UNIT{.init_range = {-1., 1.}};
    constexpr Genome::AuxKey VELOCITY = 8; // the swarm's key of the block
    Point const start{1., 2.};
    Point const velocity{0.03, -0.05};
    // The bests lie in different directions, so that one taken for another is seen
    Point const personal{1.2, 2.1};
    Point const neighborhood{0.7, 2.2};
    Point const global{1.1, 1.6};
    auto const evaluated = [&](Point const &at) {
        // At a point of the internal coordinate, in which the swarm moves
        auto ind = std::make_unique<GStartedSphereT<double>>(Point(at.size(), 0.), UNIT);
        ind->setInternalFpValues(at);
        ind->process();
        return ind;
    };

    OA::GSwarmAlgorithm swarm;
    auto &s = swarm.settings();
    s.n_neighborhoods = 2;
    s.velocity_range_fraction = 1.; // no step here comes near the cap
    s.c_personal = s.c_neighborhood = s.c_global = s.c_velocity = 0.;
    Access::setGlobalBest(swarm, *evaluated(global));
    auto const best_of_neighborhood = evaluated(neighborhood);

    /** @return The step of one move, and what the particle holds as its velocity afterwards */
    auto const step = [&] {
        auto const particle = evaluated(start);
        auto traits = std::make_unique<OA::GSwarmAlgorithmPersonalityTraits>();
        traits->registerPersonalBest(*evaluated(personal));
        particle->setPersonality(std::move(traits));
        particle->scratch()
            .installAuxBlock<double>(VELOCITY, start.size(), Genome::AuxScope::PER_INDIVIDUAL);
        std::ranges::copy(velocity, particle->scratch().metaRecords<double>(VELOCITY).begin());
        Access::move(swarm, *particle, *best_of_neighborhood);
        Point moved = particle->internalFpValues();
        for(std::size_t k = 0; k < moved.size(); ++k) {
            moved[k] -= start[k];
        }
        auto const held = particle->scratch().metaRecords<double>(VELOCITY);
        return std::pair{moved, Point(held.begin(), held.end())};
    };

    for(auto const rule : {OA::UpdateRule::CLASSIC, OA::UpdateRule::LINEAR}) {
        CAPTURE(Gem::Common::enumName(rule));
        s.update_rule = rule;

        s.c_velocity = 0.5;
        auto const [by_velocity, held] = step();
        for(std::size_t k = 0; k < start.size(); ++k) {
            CHECK(by_velocity[k] == Catch::Approx(0.5 * velocity[k]));
            CHECK(held[k] == Catch::Approx(0.5 * velocity[k]));
        }
        s.c_velocity = 0.;

        constexpr double C = 1.5;
        for(auto const &[coefficient, best] :
            {std::pair{&OA::GSwarmAlgorithmSettings::c_personal, personal},
             std::pair{&OA::GSwarmAlgorithmSettings::c_neighborhood, neighborhood},
             std::pair{&OA::GSwarmAlgorithmSettings::c_global, global}}) {
            CAPTURE(best);
            s.*coefficient = C;
            double largest = 0.;
            for(int repeat = 0; repeat < 200; ++repeat) {
                auto const moved = step().first;
                std::vector<double> share;
                for(std::size_t k = 0; k < start.size(); ++k) {
                    share.push_back(moved[k] / (C * (best[k] - start[k])));
                    CHECK(share[k] > -1e-9);
                    CHECK(share[k] < 1. + 1e-9);
                }
                largest = std::max({largest, share[0], share[1]});
                if(rule == OA::UpdateRule::LINEAR) { // one random number for all
                    CHECK(share[0] == Catch::Approx(share[1]).margin(1e-9));
                }
            }
            // 200 numbers from [0, 1) all below one half: a chance of 2^-200
            CHECK(largest > 0.5);
            s.*coefficient = 0.;
        }
    }

    SECTION("the best of all neighborhoods draws only where there are several") {
        s.n_neighborhoods = 1;
        s.c_global = 1.;
        for(double const x : step().first) {
            CHECK(std::abs(x) < 1e-12);
        }
    }

    SECTION("after enough stalls the particle is repelled") {
        s.c_velocity = 1.;
        s.repulsion_threshold = 3;
        for(std::uint32_t const stalls : {0U, 2U, 3U, 4U}) {
            CAPTURE(stalls);
            OA::GOptimizationAlgorithmBaseTestAccess::setStallCounter(swarm, stalls);
            double const sign = stalls >= 3 ? -1. : 1.;
            CHECK(step().first[0] == Catch::Approx(sign * velocity[0]));
            CHECK(step().first[1] == Catch::Approx(sign * velocity[1]));
        }
    }
}

TEST_CASE(
    "a stall gives the parents but the best their start step widths",
    "[oa][population][ea]"
) {
    // A best parent that lost its step width would throw the only successful one away; a parent
    // that kept its own would go on with one that finds nothing
    constexpr std::size_t N_PARENTS = 3;
    OA::GEvolutionaryAlgorithm ea;
    ea.settings().population_size = 8;
    ea.settings().n_parents = N_PARENTS;
    ea.settings().max_iterations = 1;
    ea.settings().report_interval = 0;
    ea.push_back(std::make_unique<GStartedSphereT<double>>());
    ea.optimize();

    // The adaption state of a slot, all of it at a step width that no seed has
    auto const &config = *ea.adaptionConfig();
    constexpr double CHANGED = 0.0625;
    auto &pop = populationOf(ea);
    for(auto const &ind : pop) {
        OA::seedAdaptionState(ind->scratch(), config);
        OA::writeGlobalSigma(ind->scratch(), config, CHANGED);
    }
    double const seed = config.doubleGroups().at(0).start_sigma;
    REQUIRE(seed != CHANGED);

    OA::GParentChildAlgorithmTestAccess::actOnStalls(ea);
    REQUIRE(pop.size() == 8);
    for(std::size_t i = 0; i < pop.size(); ++i) {
        CAPTURE(i);
        bool const reset = i > 0 && i < N_PARENTS;
        CHECK(
            OA::readRepresentativeSigma(pop[i]->scratch(), config, -1.) == (reset ? seed : CHANGED)
        );
    }
}
