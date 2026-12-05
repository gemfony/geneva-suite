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
 * @brief Tests for the pluggable evaluation fault injector (GFaultInjector / GFaultInjectorRegistry).
 * A registered injector is consulted inside GGenome::process(): a THROW fault must surface as
 * EXCEPTION_CAUGHT, a FLAG_ERROR fault as ERROR_FLAGGED, and with no injector (the default) evaluation
 * must proceed normally to PROCESSED. Both faults abort the evaluation and cause process() to raise a
 * processing exception, exactly like a genuine evaluation failure.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <ranges>
#include <string_view>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GReflectiveInterfaceT.hpp"
#include "courtier/GCourtierEnums.hpp" // processingStatus
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GBasePluggableOM.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "geneva/oa/GSwarmAlgorithm_PersonalityTraits.hpp"
#include "hap/GRandomLeasePool.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
using Gem::Courtier::processingStatus;

namespace Gem::Tests {

/******************************************************************************/
/** A minimal flat individual: a sphere over a single double group. Fresh instances are DO_PROCESS. */
class FISphere : public GGenomeT<FISphere> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "FISphere";

    FISphere() {
        GGenomeBuilder b;
        b.addDoubles(2, Genome::Bounds{-10., 10.}).init(1.0);
        this->setGenome(b.build());
    }

protected:
    std::vector<double> evaluate() override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/** @brief An injector that always requests the given fault. */
class ConstantInjector : public GFaultInjector {
public:
    explicit ConstantInjector(Fault fault)
      : fault_(fault) {
    }
    Fault evaluate(const GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return fault_;
    }

private:
    Fault fault_;
};

/** @brief An injector that fails every n-th evaluation (the n-th, 2n-th, ...). */
class EveryNthInjector : public GFaultInjector {
public:
    explicit EveryNthInjector(std::size_t n)
      : n_(n) {
    }
    Fault evaluate(const GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return (calls_.fetch_add(1) + 1) % n_ == 0 ? Fault::FLAG_ERROR : Fault::NONE;
    }

private:
    std::size_t n_;
    std::atomic<std::size_t> calls_{0};
};

/** @brief An injector that fails every evaluation of one swarm neighborhood in one iteration. */
class NeighborhoodInjector : public GFaultInjector {
public:
    NeighborhoodInjector(std::size_t neighborhood, std::uint32_t iteration)
      : neighborhood_(neighborhood)
      , iteration_(iteration) {
    }
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        const auto traits = std::dynamic_pointer_cast<
            Gem::Geneva::OptimizationAlgorithms::GSwarmAlgorithm_PersonalityTraits>(
            item.scratch().personalityRef()
        );
        if(traits && traits->getNeighborhood() == neighborhood_ &&
           item.getAssignedIteration() == iteration_) {
            n_failed_.fetch_add(1);
            return Fault::FLAG_ERROR;
        }
        return Fault::NONE;
    }
    [[nodiscard]] std::size_t nFailed() const {
        return n_failed_.load();
    }

private:
    std::size_t neighborhood_;
    std::uint32_t iteration_;
    std::atomic<std::size_t> n_failed_{0};
};

/**
 * @brief An injector that fails nothing and counts, per iteration, the evaluated individuals and
 * those that may not be replaced by a substitute.
 */
class SubstitutableCounter : public GFaultInjector {
public:
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        const std::size_t it = std::min<std::size_t>(item.getAssignedIteration(), N_ITERATIONS - 1);
        evaluated_.at(it).fetch_add(1);
        if(not item.isSubstitutable()) {
            not_substitutable_.at(it).fetch_add(1);
        }
        return Fault::NONE;
    }
    /** @param it An iteration @return How many individuals were evaluated in it */
    [[nodiscard]] std::size_t evaluated(std::size_t it) const {
        return evaluated_.at(it).load();
    }
    /** @param it An iteration @return How many of them may not be substituted */
    [[nodiscard]] std::size_t notSubstitutable(std::size_t it) const {
        return not_substitutable_.at(it).load();
    }

    /// Iterations counted; later ones count as the last
    static constexpr std::size_t N_ITERATIONS = 3;

private:
    std::array<std::atomic<std::size_t>, N_ITERATIONS> evaluated_{};
    std::array<std::atomic<std::size_t>, N_ITERATIONS> not_substitutable_{};
};

/**
 * @brief Records, after each iteration of a swarm, the parameters of the members of one neighborhood
 * together with the neighborhood and the personal-best fitness their personalities carry.
 */
class NeighborhoodRecorder final
  : public Gem::Common::GReflectiveInterfaceT<
        NeighborhoodRecorder,
        Gem::Geneva::OptimizationAlgorithms::GBasePluggableOM> {
    friend struct Gem::Weft::access;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "FaultInjectorNeighborhoodRecorder";

    /** @brief One member of the recorded neighborhood */
    struct Member {
        std::vector<double> parameters;
        double fitness = 0.;
        double personal_best = 0.;
        std::size_t neighborhood = 0;
    };

    NeighborhoodRecorder() = default;
    NeighborhoodRecorder(std::size_t neighborhood, std::size_t n_members)
      : neighborhood_(neighborhood)
      , n_members_(n_members) {
    }

    std::vector<std::vector<Member>> iterations; ///< The members, per iteration

private:
    void informationFunction_(
        Gem::Geneva::infoMode im,
        Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase const *const goa
    ) override {
        if(im != Gem::Geneva::infoMode::INFOPROCESSING) {
            return;
        }
        iterations.emplace_back();
        for(std::size_t i = 0; i < n_members_; ++i) {
            auto const &ind =
                goa->begin()[static_cast<std::ptrdiff_t>((neighborhood_ * n_members_) + i)];
            auto const &traits = ind->getPersonalityTraits<
                Gem::Geneva::OptimizationAlgorithms::GSwarmAlgorithm_PersonalityTraits>();
            iterations.back().push_back(
                Member{
                    .parameters = ind->parameterValues<double>(),
                    .fitness = ind->raw_fitness(0),
                    .personal_best = std::get<0>(traits.getPersonalBestQuality()),
                    .neighborhood = traits.getNeighborhood(),
                }
            );
        }
    }

    std::size_t neighborhood_ = 0;
    std::size_t n_members_ = 0;
};

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::NeighborhoodRecorder) // NOLINT

using namespace Gem::Tests;

/******************************************************************************/
TEST_CASE("fault injector: default (none registered) leaves evaluation untouched", "[faultinj]") {
    GFaultInjectorRegistry::clear();
    CHECK(GFaultInjectorRegistry::get() == nullptr);

    FISphere ind;
    REQUIRE(ind.is_due_for_processing());
    CHECK_NOTHROW(ind.process());
    CHECK(ind.is_processed());
    CHECK_FALSE(ind.has_errors());
}

/******************************************************************************/
TEST_CASE("fault injector: a THROW fault surfaces as EXCEPTION_CAUGHT", "[faultinj]") {
    GFaultInjectorRegistry::set(std::make_unique<ConstantInjector>(GFaultInjector::Fault::THROW));

    FISphere ind;
    REQUIRE(ind.is_due_for_processing());
    CHECK_THROWS(ind.process()); // process() rethrows a processing exception on failure
    CHECK(ind.has_errors());
    CHECK(ind.getProcessingStatus() == processingStatus::EXCEPTION_CAUGHT);

    GFaultInjectorRegistry::clear();
}

/******************************************************************************/
TEST_CASE("fault injector: a FLAG_ERROR fault surfaces as ERROR_FLAGGED", "[faultinj]") {
    GFaultInjectorRegistry::set(
        std::make_unique<ConstantInjector>(GFaultInjector::Fault::FLAG_ERROR)
    );

    FISphere ind;
    REQUIRE(ind.is_due_for_processing());
    CHECK_THROWS(ind.process());
    CHECK(ind.has_errors());
    CHECK(ind.getProcessingStatus() == processingStatus::ERROR_FLAGGED);

    GFaultInjectorRegistry::clear();
}

/******************************************************************************/
TEST_CASE("fault injector: an explicit NONE fault is a pass-through", "[faultinj]") {
    GFaultInjectorRegistry::set(std::make_unique<ConstantInjector>(GFaultInjector::Fault::NONE));

    FISphere ind;
    CHECK_NOTHROW(ind.process());
    CHECK(ind.is_processed());
    CHECK_FALSE(ind.has_errors());

    GFaultInjectorRegistry::clear();
}

/******************************************************************************/
// get() handed out a raw pointer while the registry kept the only owner: a clear() or set() on
// another thread freed the injector that an evaluation was still calling (a use-after-free that
// AddressSanitizer reports). get() hands out a shared owner that the caller holds for the call.
TEST_CASE("fault injector: what get() returned stays usable after a clear", "[faultinj]") {
    GFaultInjectorRegistry::set(
        std::make_unique<ConstantInjector>(GFaultInjector::Fault::FLAG_ERROR)
    );
    auto const held = GFaultInjectorRegistry::get();
    REQUIRE(held != nullptr);

    GFaultInjectorRegistry::clear(); // as another thread might, while an evaluation runs
    CHECK(GFaultInjectorRegistry::get() == nullptr);

    FISphere const ind;
    auto const lease = Gem::Hap::randomLeasePool().acquire();
    CHECK(held->evaluate(ind, *lease) == GFaultInjector::Fault::FLAG_ERROR);
}

/******************************************************************************/
TEST_CASE("fault injector: clearing restores the zero-cost default", "[faultinj]") {
    GFaultInjectorRegistry::set(std::make_unique<ConstantInjector>(GFaultInjector::Fault::THROW));
    REQUIRE(GFaultInjectorRegistry::get() != nullptr);

    GFaultInjectorRegistry::clear();
    CHECK(GFaultInjectorRegistry::get() == nullptr);

    FISphere ind;
    CHECK_NOTHROW(ind.process());
    CHECK(ind.is_processed());
}

/******************************************************************************/
// Algorithms under failing evaluations

TEST_CASE("sep-CMA-ES keeps its lambda offspring when evaluations fail", "[faultinj][oa]") {
    // The consumer replaces a failed offspring by a clone of a successful one (the submission policy
    // of the tolerant algorithms), so the population keeps its lambda members and the run its
    // progress although a third of all evaluations fail.
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    GFaultInjectorRegistry::set(std::make_unique<EveryNthInjector>(3));

    auto const pop = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    pop->settings().lambda = 12;
    pop->settings().max_iterations = 15;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->settings().emit_termination_reason = false;
    pop->push_back(FISphere().clone());
    CHECK_NOTHROW(pop->optimize());
    GFaultInjectorRegistry::clear();

    CHECK(pop->size() == 12);
    auto best = pop->getBestGlobalIndividual<FISphere>();
    REQUIRE(best);
    CHECK(best->is_processed());
    CHECK(std::isfinite(best->raw_fitness(0)));
    CHECK(best->raw_fitness(0) < 2.); // not worse than the start (1, 1)
}

TEST_CASE("the swarm survives the failure of a whole neighborhood", "[faultinj][oa]") {
    // With every member of a neighborhood gone after an evaluation, the search for the
    // neighborhood's best does not read the element at its (empty) start -- for the last
    // neighborhood the one behind the population.
    namespace OA = Gem::Geneva::OptimizationAlgorithms;

    SECTION("in a later iteration the neighborhood is refilled and the run goes on") {
        auto injector = std::make_unique<NeighborhoodInjector>(2, 2);
        const NeighborhoodInjector *const watch = injector.get();
        GFaultInjectorRegistry::set(std::move(injector));

        auto const pop = std::make_shared<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 3;
        pop->settings().n_neighborhood_members = 4; // 3 neighborhoods x 4 members
        pop->settings().max_iterations = 6;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->settings().emit_termination_reason = false;
        pop->push_back(FISphere().clone());
        CHECK_NOTHROW(pop->optimize());
        CHECK(watch->nFailed() == 4); // the case was really met
        GFaultInjectorRegistry::clear();

        CHECK(pop->size() == 12);
        auto best = pop->getBestGlobalIndividual<FISphere>();
        REQUIRE(best);
        CHECK(std::isfinite(best->raw_fitness(0)));
    }

    SECTION("the members it lost are copies of its best, each a particle of its own") {
        // Guards against refilling a lost neighborhood from copies of the last iteration's particles
        GFaultInjectorRegistry::set(std::make_unique<NeighborhoodInjector>(2, 2));
        auto const recorder = std::make_shared<NeighborhoodRecorder>(2, 4);

        auto const pop = std::make_shared<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 3;
        pop->settings().n_neighborhood_members = 4;
        pop->settings().max_iterations = 4;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 1;
        pop->settings().emit_termination_reason = false;
        pop->push_back(FISphere().clone());
        pop->registerMonitor(recorder);
        CHECK_NOTHROW(pop->optimize());
        GFaultInjectorRegistry::clear();

        // Iterations 0 to 3; the neighborhood lost all four members in iteration 2
        REQUIRE(recorder->iterations.size() == 4);
        auto const &refilled = recorder->iterations[2];
        double best_so_far = std::numeric_limits<double>::max();
        for(std::size_t it = 0; it < 2; ++it) {
            for(auto const &m : recorder->iterations[it]) {
                best_so_far = std::min(best_so_far, m.fitness);
            }
        }
        for(auto const &m : refilled) {
            CHECK(m.parameters == refilled.front().parameters);
            CHECK(m.fitness == best_so_far);
            CHECK(m.personal_best == m.fitness);
            CHECK(m.neighborhood == 2);
        }
    }

    SECTION("in the first iteration there is nothing to seed its best with: an error says so") {
        GFaultInjectorRegistry::set(std::make_unique<NeighborhoodInjector>(2, 0));

        auto const pop = std::make_shared<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 3;
        pop->settings().n_neighborhood_members = 4;
        pop->settings().max_iterations = 3;
        pop->settings().report_interval = 100000;
        pop->settings().emit_termination_reason = false;
        pop->push_back(FISphere().clone());
        CHECK_THROWS_WITH(
            pop->optimize(),
            Catch::Matchers::ContainsSubstring("cannot seed its best")
        );
        GFaultInjectorRegistry::clear();
    }
}

TEST_CASE("the EA forbids a substitute for its parents only", "[faultinj][oa]") {
    // A failed evaluation of a parent may not be replaced by a copy of another individual: the EA
    // marks the parents it submits (in the first iteration) as not substitutable, every child as
    // substitutable.
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    auto injector = std::make_unique<SubstitutableCounter>();
    const SubstitutableCounter *const watch = injector.get();
    GFaultInjectorRegistry::set(std::move(injector));

    auto const pop = std::make_shared<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 8;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = 2; // iterations 0 and 1
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->settings().emit_termination_reason = false;
    FISphere const src;
    pop->push_back(src.clone());
    auto const cfg = OA::makeAdaptionConfig(src);
    cfg->groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    pop->setAdaptionConfig(cfg);
    CHECK_NOTHROW(pop->optimize());

    // Read before clearing: the registry owns the injector
    CHECK(watch->evaluated(0) == 8);
    CHECK(watch->notSubstitutable(0) == 2);
    CHECK(watch->evaluated(1) == 6);
    CHECK(watch->notSubstitutable(1) == 0);
    GFaultInjectorRegistry::clear();
}
