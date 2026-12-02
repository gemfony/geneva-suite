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

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <ranges>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using Gem::Geneva::maxMode;

namespace {
/** A criterion value that stands for a NaN result */
constexpr double NAN_MARK = 99.;

/**
 * A genome whose criteria are its first parameters and whose last parameter is a tag that tells
 * individuals of equal fitness apart. A criterion of NAN_MARK evaluates to NaN.
 */
class FitnessPoint : public Genome::GGenomeT<FitnessPoint> {
public:
    using genome_only = void; // a genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "PopulationToolsFitnessPoint";

    explicit FitnessPoint(
        std::vector<double> const &criteria = {0.},
        double tag = 0.,
        maxMode mode = maxMode::MINIMIZE
    ) {
        Genome::GGenomeBuilder b;
        for(double const f : criteria) {
            b.addDoubles(1, Genome::Bounds{-100., 100.}).init(f);
        }
        b.addDoubles(1, Genome::Bounds{-1000., 1000.}).init(tag);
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
    FitnessPoint(const FitnessPoint &) = default;

    /** @return The tag */
    [[nodiscard]] double tag() const {
        return this->parameterValues<double>().back();
    }

protected:
    std::vector<double> evaluate() override {
        std::vector<double> f = this->parameterValues<double>();
        f.pop_back(); // the tag
        return f;
    }
};

using Population = std::vector<std::unique_ptr<Genome::GGenome>>;

/** Evaluated individuals with one criterion each, tagged by their position */
Population population(std::vector<double> const &fitness, maxMode mode = maxMode::MINIMIZE) {
    Population pop;
    for(std::size_t i = 0; i < fitness.size(); ++i) {
        pop.push_back(
            std::make_unique<FitnessPoint>(
                std::vector<double>{fitness[i]},
                static_cast<double>(i),
                mode
            )
        );
    }
    return pop;
}

/** An evolutionary algorithm that lets a test bring its population to a size */
class ResizeProbe : public OA::GEvolutionaryAlgorithm {
public:
    using OA::GOptimizationAlgorithmBase::resizePopulation_;
};
} // namespace

namespace Gem::Geneva::OptimizationAlgorithms {
/** Runs the (mu+nu) selection of an evolutionary algorithm on the population it holds */
struct GEvolutionaryAlgorithmTestAccess {
    static void sortMuPlusNu(GEvolutionaryAlgorithm &ea) {
        ea.sortMuPlusNuMode();
    }
};

/** Runs the sort of the neighborhoods of a swarm with one neighborhood that holds its population */
struct GSwarmAlgorithmTestAccess {
    static void sortOneNeighborhood(GSwarmAlgorithm &swarm) {
        swarm.settings_.n_neighborhoods = 1;
        swarm.n_neighborhood_members_cnt_ = {swarm.size()};
        swarm.neighborhood_bests_cnt_.resize(1);
        swarm.sortNeighborhoodsAndUpdateBests(maxMode::MINIMIZE);
    }
};
} // namespace Gem::Geneva::OptimizationAlgorithms

/******************************************************************************/

TEST_CASE("bestFitness returns the fitness of the best individual of a range", "[oa][population]") {
    SECTION("minimization, with handles, raw pointers and the individuals themselves") {
        auto const pop = population({3., 1., 2.});
        CHECK(OA::bestFitness(pop) == std::tuple<double, double>{1., 1.});
        std::vector<Genome::GGenome const *> pointers;
        for(auto const &p : pop) {
            pointers.push_back(p.get());
        }
        CHECK(std::get<0>(OA::bestFitness(pointers)) == 1.);
        std::vector<FitnessPoint> const values{FitnessPoint({5.}), FitnessPoint({4.})};
        CHECK(std::get<0>(OA::bestFitness(values)) == 4.);
    }

    SECTION("maximization") {
        CHECK(std::get<0>(OA::bestFitness(population({1., 3., 2.}, maxMode::MAXIMIZE))) == 3.);
    }

    SECTION("a NaN fitness is worse than every number; it is the best only when all have one") {
        CHECK(std::get<0>(OA::bestFitness(population({NAN_MARK, 2., 1.}))) == 1.);
        CHECK(std::get<0>(OA::bestFitness(population({NAN_MARK, 2.}, maxMode::MAXIMIZE))) == 2.);
        CHECK(std::isnan(std::get<0>(OA::bestFitness(population({NAN_MARK, NAN_MARK})))));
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
    ResizeProbe probe;
    for(auto &p : population({2., 1., 3.})) {
        probe.push_back(std::move(p));
    }
    auto const *first = probe.front().get();

    SECTION("grow with clones") {
        probe.resizePopulation_(5, OA::SlotFill::CLONE);
        REQUIRE(probe.size() == 5);
        CHECK(probe.front().get() == first); // slot 0 untouched
        CHECK(probe.at(0)->is_processed());
        CHECK(probe.at(1)->is_processed()); // the slots that were there keep their results
        for(std::size_t i = 3; i < 5; ++i) {
            CHECK(probe.at(i)->is_due_for_processing()); // new slots are due
            CHECK(probe.at(i)->parameterValues<double>() == first->parameterValues<double>());
        }
    }

    SECTION("grow with random individuals") {
        probe.resizePopulation_(6, OA::SlotFill::RANDOM);
        REQUIRE(probe.size() == 6);
        CHECK(probe.front().get() == first);
        std::size_t n_differ = 0;
        for(std::size_t i = 3; i < 6; ++i) {
            CHECK(probe.at(i)->is_due_for_processing());
            if(probe.at(i)->parameterValues<double>() != first->parameterValues<double>()) {
                ++n_differ;
            }
        }
        CHECK(n_differ > 0); // a random draw equal to the first in every value is not expected
    }

    SECTION("cut") {
        probe.resizePopulation_(2, OA::SlotFill::CLONE);
        REQUIRE(probe.size() == 2);
        CHECK(probe.front().get() == first);
        CHECK(probe.at(1)->is_processed());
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
        tags.push_back(dynamic_cast<FitnessPoint const &>(*p).tag());
    }
    // Best first; of equal ones the children first, then the parents
    CHECK(tags == std::vector<double>{2., 0., 4., 1., 3.});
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
    for(std::size_t i = 0; i < 64; ++i) {
        fitness.push_back(static_cast<double>((i * 7) % 4));
    }
    for(auto &p : population(fitness)) {
        swarm.push_back(std::move(p));
    }
    OA::GSwarmAlgorithmTestAccess::sortOneNeighborhood(swarm);

    std::vector<std::pair<double, double>> sorted; // (fitness, tag)
    for(auto const &p : swarm) {
        sorted.emplace_back(p->raw_fitness(0), dynamic_cast<FitnessPoint const &>(*p).tag());
    }
    CHECK(std::ranges::is_sorted(sorted)); // by fitness, and the tags of equal ones ascending
}
