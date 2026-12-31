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
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "courtier/GCourtierEnums.hpp" // ProcessingStatus
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "geneva/oa/GSwarmAlgorithmPersonalityTraits.hpp"
#include "hap/GRandomProxyPool.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

#include "GOptimizationAlgorithmBaseTestAccess.hpp" // isParent()
#include "GPositionInjector.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
using Gem::Courtier::ProcessingStatus;

namespace Gem::Tests {

/******************************************************************************/
/** A minimal flat individual: a sphere over a single double group. Fresh instances are DO_PROCESS. */
class GFISphere : public GGenomeT<GFISphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "FISphere";

    GFISphere() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(1.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/** @brief An injector that always requests the given fault. */
class GConstantInjector : public GFaultInjector {
public:
    explicit GConstantInjector(Fault fault)
      : fault_(fault) {
    }
    Fault evaluate(const GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return fault_;
    }

private:
    Fault fault_;
};

/** @brief An injector that fails every n-th evaluation (the n-th, 2n-th, ...). */
class GEveryNthInjector : public GFaultInjector {
public:
    explicit GEveryNthInjector(std::size_t n)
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
class GNeighborhoodInjector : public GFaultInjector {
public:
    GNeighborhoodInjector(std::size_t neighborhood, std::uint32_t iteration)
      : neighborhood_(neighborhood)
      , iteration_(iteration) {
    }
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        auto const *const traits = dynamic_cast<
            const Gem::Geneva::OptimizationAlgorithms::GSwarmAlgorithmPersonalityTraits *>(
            item.scratch().personalityRef().get()
        );
        if(traits && traits->neighborhood() == neighborhood_ &&
           item.assignedIteration() == iteration_) {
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

/** @brief Records the parameters of the whole population after each iteration. */
class GPopulationRecorder final
  : public Gem::Common::GReflectiveInterfaceT<
        GPopulationRecorder,
        Gem::Geneva::OptimizationAlgorithms::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "FaultInjectorPopulationRecorder";

    /// Per iteration, the parameters of each individual by its position
    std::vector<std::vector<std::vector<double>>> iterations;

private:
    void observe_(
        Gem::Geneva::InfoMode when,
        Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase const &algorithm
    ) override {
        if(when != Gem::Geneva::InfoMode::ITERATION) {
            return;
        }
        auto &now = iterations.emplace_back();
        for(auto const &ind : algorithm) {
            CHECK(ind->is_processed());
            now.push_back(ind->parameterValues<double>());
        }
    }
};

/**
 * @brief Records, after each iteration of a swarm, the parameters of the members of one neighborhood
 * together with the neighborhood and the personal-best fitness their personalities carry.
 */
class GNeighborhoodRecorder final
  : public Gem::Common::GReflectiveInterfaceT<
        GNeighborhoodRecorder,
        Gem::Geneva::OptimizationAlgorithms::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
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

    GNeighborhoodRecorder() = default;
    GNeighborhoodRecorder(std::size_t neighborhood, std::size_t n_members)
      : neighborhood_(neighborhood)
      , n_members_(n_members) {
    }

    std::vector<std::vector<Member>> iterations; ///< The members, per iteration

private:
    void observe_(
        Gem::Geneva::InfoMode when,
        Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase const &algorithm
    ) override {
        if(when != Gem::Geneva::InfoMode::ITERATION) {
            return;
        }
        iterations.emplace_back();
        for(std::size_t i = 0; i < n_members_; ++i) {
            auto const &ind =
                algorithm.begin()[static_cast<std::ptrdiff_t>((neighborhood_ * n_members_) + i)];
            auto const &traits = ind->personalityTraits<
                Gem::Geneva::OptimizationAlgorithms::GSwarmAlgorithmPersonalityTraits>();
            iterations.back().push_back(
                Member{
                    .parameters = ind->parameterValues<double>(),
                    .fitness = ind->rawFitness(0),
                    .personal_best = traits.personalBestQuality().raw,
                    .neighborhood = traits.neighborhood(),
                }
            );
        }
    }

    std::size_t neighborhood_ = 0;
    std::size_t n_members_ = 0;
};

/******************************************************************************/
/**
 * @brief Installs @p injector for the whole process and returns a guard that clears the registry
 * when it ends: a check that fails while the injector is installed leaves none behind, which would
 * make every later evaluation of the shard fail
 * @param injector The injector
 * @return The guard
 */
[[nodiscard]] auto installedInjector(std::unique_ptr<GFaultInjector> injector) {
    GFaultInjectorRegistry::set(std::move(injector));
    return Gem::Common::GScopeExitT([] { GFaultInjectorRegistry::clear(); });
}

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::GNeighborhoodRecorder) // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GPopulationRecorder)   // NOLINT

using namespace Gem::Tests;

/******************************************************************************/
TEST_CASE("fault injector: default (none registered) leaves evaluation untouched", "[faultinj]") {
    GFaultInjectorRegistry::clear();
    CHECK(GFaultInjectorRegistry::get() == nullptr);

    GFISphere ind;
    REQUIRE(ind.is_due_for_processing());
    CHECK_NOTHROW(ind.process());
    CHECK(ind.is_processed());
    CHECK_FALSE(ind.has_errors());
}

/******************************************************************************/
TEST_CASE("fault injector: a THROW fault surfaces as EXCEPTION_CAUGHT", "[faultinj]") {
    auto const injected =
        installedInjector(std::make_unique<GConstantInjector>(GFaultInjector::Fault::THROW));

    GFISphere ind;
    REQUIRE(ind.is_due_for_processing());
    CHECK_THROWS(ind.process()); // process() rethrows a processing exception on failure
    CHECK(ind.has_errors());
    CHECK(ind.processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);

    GFaultInjectorRegistry::clear();
}

/******************************************************************************/
TEST_CASE("fault injector: a FLAG_ERROR fault surfaces as ERROR_FLAGGED", "[faultinj]") {
    auto const injected =
        installedInjector(std::make_unique<GConstantInjector>(GFaultInjector::Fault::FLAG_ERROR));

    GFISphere ind;
    REQUIRE(ind.is_due_for_processing());
    CHECK_THROWS(ind.process());
    CHECK(ind.has_errors());
    CHECK(ind.processingStatus() == ProcessingStatus::ERROR_FLAGGED);

    GFaultInjectorRegistry::clear();
}

/******************************************************************************/
TEST_CASE("fault injector: an explicit NONE fault is a pass-through", "[faultinj]") {
    auto const injected =
        installedInjector(std::make_unique<GConstantInjector>(GFaultInjector::Fault::NONE));

    GFISphere ind;
    CHECK_NOTHROW(ind.process());
    CHECK(ind.is_processed());
    CHECK_FALSE(ind.has_errors());

    GFaultInjectorRegistry::clear();
}

/******************************************************************************/
// get() hands out a shared owner, so an injector an evaluation is calling survives a clear() or set()
// on another thread (guards against a use-after-free, which AddressSanitizer would report).
TEST_CASE("fault injector: what get() returned stays usable after a clear", "[faultinj]") {
    auto const injected =
        installedInjector(std::make_unique<GConstantInjector>(GFaultInjector::Fault::FLAG_ERROR));
    auto const held = GFaultInjectorRegistry::get();
    REQUIRE(held != nullptr);

    GFaultInjectorRegistry::clear(); // as another thread might, while an evaluation runs
    CHECK(GFaultInjectorRegistry::get() == nullptr);

    GFISphere const ind;
    auto const lease = Gem::Hap::randomProxyPool().acquire();
    CHECK(held->evaluate(ind, *lease) == GFaultInjector::Fault::FLAG_ERROR);
}

/******************************************************************************/
TEST_CASE("fault injector: clearing restores the zero-cost default", "[faultinj]") {
    auto const injected =
        installedInjector(std::make_unique<GConstantInjector>(GFaultInjector::Fault::THROW));
    REQUIRE(GFaultInjectorRegistry::get() != nullptr);

    GFaultInjectorRegistry::clear();
    CHECK(GFaultInjectorRegistry::get() == nullptr);

    GFISphere ind;
    CHECK_NOTHROW(ind.process());
    CHECK(ind.is_processed());
}

/******************************************************************************/
// Algorithms under failing evaluations

TEST_CASE("sep-CMA-ES keeps its lambda offspring when evaluations fail", "[faultinj][oa]") {
    // The algorithm fills the slot of a failed offspring with a copy of a successful one of the same
    // submission, so the population keeps its lambda members and the run its
    // progress although a third of all evaluations fail: from the start (1, 1), f = 2, the best gets
    // below 1e-3 in 30 iterations (30 runs measured: all below 1e-5). A run without progress, which
    // only samples around its start with the initial step size, hits that bar with about one of its
    // 360 samples in 200; best of 3 (Inv 18).
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    constexpr double BAR = 1e-3;
    double best_fitness = std::numeric_limits<double>::max();
    for(int attempt = 0; attempt < 3 && not(best_fitness < BAR); ++attempt) {
        auto const injected = installedInjector(std::make_unique<GEveryNthInjector>(3));
        auto const pop = std::make_unique<OA::GSepCmaEvolutionStrategy>();
        pop->settings().lambda = 12;
        pop->settings().max_iterations = 30;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->settings().emit_termination_reason = false;
        pop->push_back(GFISphere().clone());
        CHECK_NOTHROW(pop->optimize());

        CHECK(pop->size() == 12);
        auto best = pop->getBestGlobalIndividual<GFISphere>();
        REQUIRE(best);
        CHECK(best->is_processed());
        CHECK(std::isfinite(best->rawFitness(0)));
        best_fitness = std::min(best_fitness, best->rawFitness(0));
    }
    CHECK(best_fitness < BAR);
}

TEST_CASE("the swarm survives the failure of a whole neighborhood", "[faultinj][oa]") {
    // Every member of a neighborhood fails, once in a later iteration and once from the start
    namespace OA = Gem::Geneva::OptimizationAlgorithms;

    SECTION("in a later iteration the run goes on") {
        auto injector = std::make_unique<GNeighborhoodInjector>(2, 2);
        const GNeighborhoodInjector *const watch = injector.get();
        auto const injected = installedInjector(std::move(injector));

        auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 3;
        pop->settings().n_neighborhood_members = 4; // 3 neighborhoods x 4 members
        pop->settings().max_iterations = 6;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->settings().emit_termination_reason = false;
        pop->push_back(GFISphere().clone());
        CHECK_NOTHROW(pop->optimize());
        CHECK(watch->nFailed() == 4); // the case was really met
        GFaultInjectorRegistry::clear();

        CHECK(pop->size() == 12);
        auto best = pop->getBestGlobalIndividual<GFISphere>();
        REQUIRE(best);
        CHECK(std::isfinite(best->rawFitness(0)));
    }

    SECTION("its members go to their own personal bests and stay in the neighborhood") {
        // Guards against particles that take each other's points, and against a neighborhood filled
        // from others or rebuilt from one point
        auto const injected = installedInjector(std::make_unique<GNeighborhoodInjector>(2, 2));
        auto const recorder = std::make_shared<GNeighborhoodRecorder>(2, 4);

        auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 3;
        pop->settings().n_neighborhood_members = 4;
        pop->settings().max_iterations = 4;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 1;
        pop->settings().emit_termination_reason = false;
        pop->push_back(GFISphere().clone());
        pop->registerMonitor(recorder);
        CHECK_NOTHROW(pop->optimize());
        GFaultInjectorRegistry::clear();

        // Iterations 0 to 3; the neighborhood lost all four members in iteration 2
        REQUIRE(recorder->iterations.size() == 4);
        // The members are sorted by fitness after each iteration, so their bests are compared as sets
        std::multiset<double> before;
        std::multiset<double> after;
        for(auto const &m : recorder->iterations[1]) {
            before.insert(m.personal_best);
        }
        for(auto const &m : recorder->iterations[2]) {
            CHECK(m.fitness == m.personal_best);
            CHECK(m.neighborhood == 2);
            after.insert(m.personal_best);
        }
        CHECK(after == before);
    }

    SECTION("in the first iteration it starts from the other neighborhoods, with a warning") {
        // Its members are drawn anew three times and fail each time. Guards against a swarm that ends
        // although two thirds of it are evaluated, and against one that says nothing about it.
        auto injector = std::make_unique<GNeighborhoodInjector>(2, 0);
        const GNeighborhoodInjector *const watch = injector.get();
        auto const injected = installedInjector(std::move(injector));
        auto const recorder = std::make_shared<GNeighborhoodRecorder>(2, 4);
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        Gem::Common::GScopeExitT const no_targets([] { GEM_LOGGER.resetLogTargets(); });

        auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 3;
        pop->settings().n_neighborhood_members = 4;
        pop->settings().max_iterations = 3;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 1;
        pop->settings().emit_termination_reason = false;
        pop->settings().on_unresolved = OA::HaltAction::END_RUN; // which finds nothing to end
        pop->push_back(GFISphere().clone());
        pop->registerMonitor(recorder);
        CHECK_NOTHROW(pop->optimize());
        CHECK(watch->nFailed() == 16); // four start points, drawn anew three times
        CHECK_FALSE(pop->earlyEnd().has_value());
        CHECK(pop->iteration() == 3);
        CHECK(
            log->messagesWith({"No particle of neighborhood 2", "could be evaluated"}).size() == 1
        );
        REQUIRE(recorder->iterations.size() == 3);
        for(auto const &m : recorder->iterations.front()) {
            CHECK(m.neighborhood == 2);
            CHECK(m.personal_best == m.fitness);
        }
    }
}

/******************************************************************************/
namespace {
/**
 * @brief Runs a simulated annealing of three chains (current points at 0, 2 and 4, each with its
 * proposal behind it) while evaluations fail
 * @param positions The positions whose first evaluation fails @param iteration In which iteration
 * @param iterations The iterations of the run @param n_evaluations Receives the evaluations made
 * @return The population after each iteration
 */
std::vector<std::vector<std::vector<double>>> annealWithFailures(
    const std::set<std::size_t> &positions,
    std::uint32_t iteration,
    std::uint32_t iterations,
    std::uint64_t &n_evaluations,
    std::size_t times = 1
) {
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    auto injector = std::make_unique<GPositionInjector>(positions, iteration, times);
    GPositionInjector *const watch = injector.get();
    auto const injected = installedInjector(std::move(injector));
    auto const recorder = std::make_shared<GPopulationRecorder>();

    OA::GGeneralizedSimulatedAnnealing gsa;
    gsa.settings().n_chains = 3;
    gsa.settings().max_iterations = iterations;
    gsa.settings().max_stall_iterations = 0;
    gsa.settings().report_interval = 1;
    gsa.settings().emit_termination_reason = false;
    gsa.push_back(GFISphere().clone());
    gsa.registerMonitor(recorder);
    CHECK_NOTHROW(gsa.optimize());
    CHECK_FALSE(gsa.earlyEnd().has_value());
    CHECK(watch->allFailed()); // the case was really met
    n_evaluations = gsa.nEvaluations();
    REQUIRE(recorder->iterations.size() == iterations);
    return recorder->iterations;
}
} // namespace

TEST_CASE("a failed proposal leaves its chain where it is", "[faultinj][oa][gsa][repair]") {
    // Guards against a chain that jumps to the point of another chain, whose copy stood in for its
    // failed proposal: with its own current point in the slot, the acceptance changes nothing.
    std::uint64_t n_evaluations = 0;
    auto const population = annealWithFailures({3}, 1, 3, n_evaluations);
    CHECK(population[1][3] == population[1][2]); // the proposal slot of chain 1 in iteration 1
    CHECK(population[2][2] == population[1][2]); // after the acceptance
    CHECK(population[1][2] != population[1][0]);
    CHECK(population[1][5] != population[1][4]); // another chain's proposal is a point of its own
    CHECK(n_evaluations == 6 + 3 + 3);
}

TEST_CASE("a failed start point of a chain is drawn anew", "[faultinj][oa][gsa][repair]") {
    // Guards against two chains that start at one point, and against a start point drawn anew but
    // evaluated an iteration later or not counted
    std::uint64_t n_evaluations = 0;
    SECTION("the current point alone") {
        auto const start = annealWithFailures({2}, 0, 1, n_evaluations).front();
        CHECK(std::set<std::vector<double>>(start.begin(), start.end()).size() == 6);
        CHECK(n_evaluations == 6 + 1);
    }
    SECTION("the current point and its proposal, which waits for it") {
        auto const start = annealWithFailures({2, 3}, 0, 1, n_evaluations).front();
        CHECK(start[3] == start[2]);
        CHECK(std::set<std::vector<double>>(start.begin(), start.end()).size() == 5);
        CHECK(n_evaluations == 6 + 1);
    }
    SECTION("the current point in every round: its slot is filled and the run goes on") {
        auto const population = annealWithFailures({2}, 0, 2, n_evaluations, /* times = */ 4);
        // Its slot holds a copy of another evaluated point
        CHECK(std::ranges::count(population[0], population[0][2]) == 2);
        CHECK(n_evaluations == 6 + 3 + 3);
    }
}

/******************************************************************************/
namespace {
/// The key of a particle's velocity in its scratch (GSwarmAlgorithm.cpp)
constexpr Genome::AuxKey SWARM_VELOCITY = 8;

/** @brief @param particle A particle of a swarm @return Its velocity */
std::vector<double> velocityOf(const GGenome &particle) {
    auto const velocity = particle.scratch().metaRecords<double>(SWARM_VELOCITY);
    return {velocity.begin(), velocity.end()};
}

/** @brief Fails one evaluation in an iteration and keeps the velocity the particle had in it */
class GVelocityInjector : public GFaultInjector {
public:
    explicit GVelocityInjector(std::uint32_t iteration)
      : iteration_(iteration) {
    }
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        const std::scoped_lock lock(mutex_);
        if(item.assignedIteration() != iteration_ || not velocity.empty()) {
            return Fault::NONE;
        }
        velocity = velocityOf(item);
        return Fault::FLAG_ERROR;
    }
    std::vector<double> velocity; ///< Of the failed particle; read after the run

private:
    std::mutex mutex_; ///< Guards velocity during the run
    std::uint32_t iteration_;
};
} // namespace

TEST_CASE("a failed particle of a swarm keeps its velocity", "[faultinj][oa][repair]") {
    // Guards against a particle that stands still at its personal best after a failure
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    /// A swarm that shows the velocities after its last evaluation
    class GVelocitySwarm : public OA::GSwarmAlgorithm {
    public:
        std::vector<std::vector<double>> velocities;

    protected:
        Fitness findBests() override {
            velocities.clear();
            for(auto const &particle : population()) {
                velocities.push_back(velocityOf(*particle));
                CHECK(particle->assignedIteration() == this->iteration());
            }
            return OA::GSwarmAlgorithm::findBests();
        }
    };
    auto injector = std::make_unique<GVelocityInjector>(1);
    const GVelocityInjector *const watch = injector.get();
    auto const injected = installedInjector(std::move(injector));
    GVelocitySwarm swarm;
    swarm.settings().n_neighborhoods = 2;
    swarm.settings().n_neighborhood_members = 3;
    swarm.settings().max_iterations = 2;
    swarm.settings().max_stall_iterations = 0;
    swarm.settings().report_interval = 0;
    swarm.push_back(GFISphere().clone());
    CHECK_NOTHROW(swarm.optimize());
    REQUIRE_FALSE(watch->velocity.empty());
    CHECK(std::ranges::contains(swarm.velocities, watch->velocity));
}

TEST_CASE("a failed start point is filled from an evaluated seed", "[faultinj][oa][repair]") {
    // Neighborhood 0 holds a seed that arrives evaluated and a start point that fails in every round.
    // Guards against a neighborhood that starts from the points of another one although it has an
    // evaluated particle, and against a warning that says it has none.
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    auto const injected =
        installedInjector(std::make_unique<GPositionInjector>(std::set<std::size_t>{1}, 0, 4));
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const no_targets([] { GEM_LOGGER.resetLogTargets(); });
    OA::GSwarmAlgorithm swarm;
    swarm.settings().n_neighborhoods = 2;
    swarm.settings().n_neighborhood_members = 2;
    swarm.settings().max_iterations = 1;
    swarm.settings().report_interval = 0;
    for(double const x : {0.5, 4., 2., 3.}) {
        GFISphere point;
        point.setParameterValues<double>(std::vector<double>{x, 1.});
        if(x == 0.5) {
            point.process();
        }
        swarm.push_back(point.clone());
    }
    CHECK_NOTHROW(swarm.optimize());
    CHECK(log->messagesWith({"No particle of neighborhood"}).empty());
    CHECK(std::ranges::count_if(swarm, [](auto const &ind) {
              return ind->template parameterValues<double>().front() == 0.5;
          }) == 2);
}

/******************************************************************************/
// The ways a failed evaluation is settled, algorithm by algorithm

namespace Gem::Tests {

namespace OA = Gem::Geneva::OptimizationAlgorithms;

/**
 * A sphere over two doubles in [-5, 5), started at (1, 1), whose evaluations fail as a plan says:
 * by an exception or by a result that is not a number. It counts the evaluations of the process.
 */
class GFIFailingSphere : public GGenomeT<GFIFailingSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "FIFailingSphere";

    /** @brief How an evaluation fails */
    enum class Failure : std::uint8_t {
        EXCEPTION,   ///< evaluate() throws
        NOT_A_NUMBER ///< evaluate() returns NaN
    };

    GFIFailingSphere() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(1.0);
        this->setGenome(b.build());
    }

    /**
     * @brief Counts from 0 again and fails the evaluations with the numbers [first, last] (1: the
     * first of the process from now on; 0: none); with @p parents_only instead the first
     * evaluation of a parent of an evolutionary algorithm
     */
    static void
    plan(std::size_t first, std::size_t last, Failure failure, bool parents_only = false) {
        auto &s = state();
        s.count.store(0);
        s.failed.store(0);
        s.first.store(first);
        s.last.store(last);
        s.failure.store(failure);
        s.parents_only.store(parents_only);
    }
    /** @return The evaluations since the last plan() */
    static std::size_t evaluations() {
        return state().count.load();
    }
    /** @return The evaluations that failed since the last plan() */
    static std::size_t failures() {
        return state().failed.load();
    }

protected:
    /** @brief The sphere, or the failure the plan asks for @return Its value */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto &s = state();
        const std::size_t n = s.count.fetch_add(1) + 1;
        bool fails = false;
        if(s.parents_only.load()) {
            // Only the first: two parents evaluated at once must not both see no failure yet
            std::size_t none = 0;
            fails = isParent(*this) && s.failed.compare_exchange_strong(none, 1);
        }
        else if(s.first.load() != 0 && n >= s.first.load() && n <= s.last.load()) {
            fails = true;
            s.failed.fetch_add(1);
        }
        if(fails) {
            if(s.failure.load() == Failure::EXCEPTION) {
                throw std::runtime_error("FIFailingSphere: the planned failure");
            }
            return {std::numeric_limits<double>::quiet_NaN()};
        }
        auto const v = this->parameterValues<double>();
        return {(v.at(0) * v.at(0)) + (v.at(1) * v.at(1))};
    }

private:
    /** @brief The plan and the counts, shared by every copy */
    struct State {
        std::atomic<std::size_t> count{0};
        std::atomic<std::size_t> failed{0};
        std::atomic<std::size_t> first{0};
        std::atomic<std::size_t> last{0};
        std::atomic<Failure> failure{Failure::EXCEPTION};
        std::atomic<bool> parents_only{false};
    };
    /** @return The state of the process */
    static State &state() {
        static State s;
        return s;
    }
};

/**
 * @brief An evolutionary algorithm of 8 (2 parents), or with @p meta the meta-EA, with a Gauss
 * adaption
 * @param meta Whether the meta-EA @return The algorithm
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase> makeEa(bool meta) {
    auto cfg = OA::makeAdaptionConfig(GFIFailingSphere());
    cfg.groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    const std::shared_ptr<OA::GEvolutionaryAlgorithm> ea =
        meta ? std::make_shared<OA::GMetaEvolutionaryAlgorithm>()
             : std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 8;
    ea->settings().n_parents = 2;
    ea->setAdaptionConfig(cfg);
    if(const auto metaea = std::dynamic_pointer_cast<OA::GMetaEvolutionaryAlgorithm>(ea)) {
        metaea->setNOrchestrationThreads(2);
    }
    return ea;
}

/**
 * @brief An algorithm other than the EA and the meta-EA, small
 * @param name Its mnemonic @return The algorithm; empty for an unknown name
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase> makeOther(const std::string &name) {
    if(name == "swarm") {
        const auto swarm = std::make_shared<OA::GSwarmAlgorithm>();
        swarm->settings().n_neighborhoods = 2;
        swarm->settings().n_neighborhood_members = 4;
        return swarm;
    }
    if(name == "spso2011") {
        const auto pso = std::make_shared<OA::GStandardPSO2011>();
        pso->settings().swarm_size = 8;
        return pso;
    }
    if(name == "sepcma") {
        const auto cma = std::make_shared<OA::GSepCmaEvolutionStrategy>();
        cma->settings().lambda = 8;
        return cma;
    }
    if(name == "cmaes") {
        const auto cma = std::make_shared<OA::GCmaEvolutionStrategy>();
        cma->settings().lambda = 8;
        return cma;
    }
    if(name == "acor") {
        const auto aco = std::make_shared<OA::GAntColonyOptimization>();
        aco->settings().archive_size = 8;
        aco->settings().n_ants = 4;
        return aco;
    }
    if(name == "gsa") {
        const auto gsa = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        gsa->settings().n_chains = 4;
        return gsa;
    }
    if(name == "nm") {
        return std::make_shared<OA::GNelderMead>();
    }
    if(name == "cgd") {
        const auto cgd = std::make_shared<OA::GConjugateGradientDescent>();
        cgd->settings().n_starting_points = 1;
        return cgd;
    }
    if(name == "ps") {
        const auto scan = std::make_shared<OA::GParameterScan>();
        scan->settings().parameter_options = "s(1000)";
        return scan;
    }
    if(name == "errors") {
        return std::make_shared<OA::GErrorEstimation>();
    }
    return {};
}

/**
 * @brief A short run of the algorithm with the mnemonic @p name ("meta-ea" for the meta-EA),
 * holding one GFIFailingSphere
 * @param name The algorithm @param iterations Its max_iterations
 * @return The algorithm
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase>
shortRun(const std::string &name, std::uint32_t iterations) {
    const auto alg =
        (name == "ea" || name == "meta-ea") ? makeEa(name == "meta-ea") : makeOther(name);
    REQUIRE(alg);
    alg->settings().max_iterations = iterations;
    alg->settings().max_stall_iterations = 0;
    alg->settings().report_interval = 100000;
    alg->settings().emit_termination_reason = false;
    alg->push_back(GFIFailingSphere().clone());
    return alg;
}

/**
 * @brief The evaluations the first iteration of @p name makes, counted in a run of one iteration
 * @param name The algorithm @return The count
 */
std::size_t firstIterationEvaluations(const std::string &name) {
    GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::EXCEPTION);
    shortRun(name, 1)->optimize();
    return GFIFailingSphere::evaluations();
}

/** @brief Captures the log while it lives */
struct GFICapturedLog {
    GFICapturedLog() {
        GEM_LOGGER.addLogTarget(log);
    }
    GFICapturedLog(const GFICapturedLog &) = delete;
    GFICapturedLog(GFICapturedLog &&) = delete;
    GFICapturedLog &operator=(const GFICapturedLog &) = delete;
    GFICapturedLog &operator=(GFICapturedLog &&) = delete;
    ~GFICapturedLog() {
        GEM_LOGGER.resetLogTargets();
    }
    std::shared_ptr<Gem::Common::Testing::GCapturedLog> log =
        std::make_shared<Gem::Common::Testing::GCapturedLog>();
};

/** What GFIChainRecorder saw: the best of every iteration of the CGD, the population the EA starts with */
struct GFIChainRecord {
    std::vector<std::vector<double>> cgd_bests; ///< The CGD's best after each iteration
    std::vector<std::vector<double>> ea_start;  ///< The parameters of the EA's individuals
    std::vector<bool> ea_start_processed;       ///< Whether each of them is evaluated
    bool ea_started = false;                    ///< Whether the EA started
};
/// What the recorder of the running chain saw (the chain runs a clone of the monitor)
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
GFIChainRecord chain_record;
/// Guards chain_record
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::mutex chain_record_mutex;

/** A monitor that records the CGD's bests and the EA's start population into chain_record */
class GFIChainRecorder final
  : public Gem::Common::GReflectiveInterfaceT<GFIChainRecorder, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "FaultInjectorChainRecorder";

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        const std::scoped_lock lock(chain_record_mutex);
        if(algorithm.algorithmMnemonic() == "cgd" && when == Gem::Geneva::InfoMode::ITERATION) {
            algorithm.visitBestGlobalIndividuals([](const GGenome &best) {
                chain_record.cgd_bests.push_back(best.parameterValues<double>());
                return false;
            });
        }
        if(algorithm.algorithmMnemonic() == "ea" && when == Gem::Geneva::InfoMode::INIT) {
            chain_record.ea_started = true;
            for(const auto &ind : algorithm) {
                chain_record.ea_start.push_back(ind->parameterValues<double>());
                chain_record.ea_start_processed.push_back(ind->is_processed());
            }
        }
    }
};

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::GFIChainRecorder) // NOLINT

namespace {
/// The population algorithms: a slot without a result is filled with a copy of an evaluated one
const std::vector<std::string>
    POPULATION_ALGORITHMS{"ea", "meta-ea", "swarm", "spso2011", "sepcma", "cmaes", "acor", "gsa"};
} // namespace

/******************************************************************************/
TEST_CASE(
    "a failed start point is drawn anew and evaluated in the same iteration",
    "[faultinj][oa][repair]"
) {
    // One of the 8 start points fails. Guards against two that start at one point, and against one
    // that is drawn anew but evaluated an iteration later or not counted.
    for(const std::string name : {"acor", "spso2011", "swarm"}) {
        CAPTURE(name);
        auto injector = std::make_unique<GPositionInjector>(std::set<std::size_t>{3}, 0);
        GPositionInjector *const watch = injector.get();
        auto const injected = installedInjector(std::move(injector));
        GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::EXCEPTION);
        auto const recorder = std::make_shared<GPopulationRecorder>();
        const auto alg = shortRun(name, 1);
        alg->settings().report_interval = 1;
        alg->registerMonitor(recorder);
        CHECK_NOTHROW(alg->optimize());
        CHECK(watch->allFailed()); // the case was really met
        CHECK(alg->nEvaluations() == 9);
        REQUIRE(recorder->iterations.size() == 1);
        auto const &start = recorder->iterations.front();
        CHECK(std::set<std::vector<double>>(start.begin(), start.end()).size() == 8);
    }
}

/******************************************************************************/
TEST_CASE("every population algorithm fills a failed slot and goes on", "[faultinj][oa][settle]") {
    // One evaluation of the second iteration fails, by an exception or by a NaN result: its slot
    // holds a copy of an evaluated individual of the submission, the warning names the slot as one
    // that reported an error, and the run completes its iterations without an early end. Guards
    // against an algorithm that ends, or ends the run, at a single failed evaluation.
    for(const auto failure :
        {GFIFailingSphere::Failure::EXCEPTION, GFIFailingSphere::Failure::NOT_A_NUMBER}) {
        for(const auto &name : POPULATION_ALGORITHMS) {
            CAPTURE(name, failure == GFIFailingSphere::Failure::EXCEPTION ? "exception" : "NaN");
            const std::size_t first = firstIterationEvaluations(name);
            const GFICapturedLog captured;
            const auto alg = shortRun(name, 3);
            GFIFailingSphere::plan(first + 1, first + 1, failure);
            CHECK_NOTHROW(alg->optimize());
            CHECK(GFIFailingSphere::failures() == 1); // the case was really met
            CHECK_FALSE(alg->earlyEnd().has_value());
            CHECK(alg->iteration() == 3);
            CHECK_FALSE(
                captured.log
                    ->messagesWith(
                        {"have no result (1 reported an error, 0 did not come back in time)",
                         "their slots hold copies of an evaluated one"}
                    )
                    .empty()
            );
            const auto best = alg->getBestGlobalIndividual<GFIFailingSphere>();
            REQUIRE(best);
            CHECK(std::isfinite(best->rawFitness(0)));
        }
    }
}

/******************************************************************************/
TEST_CASE(
    "an algorithm of which a later submission fails as a whole ends early with its best",
    "[faultinj][oa][settle]"
) {
    // Every evaluation from the second iteration on fails: no individual of the submission could
    // be evaluated, so the algorithm ends early in iteration 1 with that reason, and hands on
    // evaluated individuals only, the best of the first iteration among them. Guards against a
    // population filled with failed individuals, and against a step computed from no value. The
    // individuals of a submission that were not due (the current states of the simulated
    // annealing's chains, the vertices of Nelder-Mead) do not count as evaluated in it: they
    // would otherwise fill the failed slots and keep a run going whose evaluations all fail.
    std::vector<std::string> names = POPULATION_ALGORITHMS;
    names.emplace_back("nm");
    names.emplace_back("cgd");
    for(const auto &name : names) {
        CAPTURE(name);
        const std::size_t first = firstIterationEvaluations(name);
        const GFICapturedLog captured;
        const auto alg = shortRun(name, 3);
        GFIFailingSphere::plan(
            first + 1,
            std::numeric_limits<std::size_t>::max(),
            GFIFailingSphere::Failure::EXCEPTION
        );
        CHECK_NOTHROW(alg->optimize());
        const std::string reason = alg->earlyEnd().value_or("");
        REQUIRE_FALSE(reason.empty());
        CHECK_THAT(
            reason,
            Catch::Matchers::ContainsSubstring("in iteration 1 could not be evaluated in full")
        );
        CHECK_THAT(
            reason,
            Catch::Matchers::ContainsSubstring(
                "No individual of the submission could be evaluated at all"
            )
        );
        CHECK_FALSE(captured.log->messagesWith({"ends early in iteration 1"}).empty());
        REQUIRE_FALSE(alg->empty());
        for(const auto &ind : *alg) {
            CHECK(ind->is_processed());
            CHECK_FALSE(ind->has_errors());
        }
        const auto best = alg->getBestGlobalIndividual<GFIFailingSphere>();
        REQUIRE(best);
        CHECK(std::isfinite(best->rawFitness(0)));
    }
}

/******************************************************************************/
TEST_CASE(
    "the best known fitness of every algorithm is that of its archive's first entry",
    "[faultinj][oa][bests]"
) {
    // After a complete run, and after one that ended within an iteration at any evaluation of its
    // second or third one. Guards against a run whose archive holds a better individual than
    // bestGlobalFitness() says. The error estimation keeps the points it probes out of both.
    std::vector<std::string> names = POPULATION_ALGORITHMS;
    names.insert(names.end(), {"nm", "cgd", "ps", "errors"});
    // A new algorithm joins this test: the registered ones and the meta-EA, which has no mnemonic
    CHECK(Gem::Geneva::oaFactoryStore()->size() == names.size() - 1);
    const auto check = [](OA::GOptimizationAlgorithmBase const &alg) {
        double first_entry = std::numeric_limits<double>::quiet_NaN();
        alg.visitBestGlobalIndividuals([&first_entry](GGenome const &best) {
            first_entry = best.rawFitness(0);
            return false;
        });
        CHECK(alg.bestGlobalFitness().raw == first_entry);
    };
    for(const auto &name : names) {
        CAPTURE(name);
        std::size_t const n_first = firstIterationEvaluations(name);
        GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::EXCEPTION);
        for(std::uint32_t iterations = 1; iterations <= 6; ++iterations) {
            CAPTURE(iterations);
            auto const complete = shortRun(name, iterations);
            complete->optimize();
            check(*complete);
        }
        if(name == "errors") {
            continue; // it has one iteration
        }
        for(std::size_t from = n_first + 1; from <= 3 * n_first; ++from) {
            CAPTURE(from);
            auto const broken_off = shortRun(name, 10);
            GFIFailingSphere::plan(
                from,
                std::numeric_limits<std::size_t>::max(),
                GFIFailingSphere::Failure::EXCEPTION
            );
            CHECK_NOTHROW(broken_off->optimize());
            // A scan has values from before: it goes on, and its points are gaps from here on
            CHECK(broken_off->earlyEnd().has_value() == (name != "ps"));
            check(*broken_off);
        }
    }
}

/******************************************************************************/
TEST_CASE(
    "a value missing in a later iteration ends Nelder-Mead and CGD early with the slot named",
    "[faultinj][oa][settle]"
) {
    // One evaluation of the second iteration fails while its siblings are evaluated: an algorithm
    // that needs every value cannot fill it, ends early in iteration 1 and names the slot; it hands
    // on evaluated individuals only. Guards against a step computed from a copy of another value.
    for(const std::string name : {"nm", "cgd"}) {
        CAPTURE(name);
        const std::size_t first = firstIterationEvaluations(name);
        const auto alg = shortRun(name, 3);
        GFIFailingSphere::plan(first + 1, first + 1, GFIFailingSphere::Failure::NOT_A_NUMBER);
        CHECK_NOTHROW(alg->optimize());
        CHECK(GFIFailingSphere::failures() == 1);
        const std::string reason = alg->earlyEnd().value_or("");
        REQUIRE_FALSE(reason.empty());
        CHECK_THAT(
            reason,
            Catch::Matchers::ContainsSubstring("in iteration 1") &&
                Catch::Matchers::ContainsSubstring(
                    "an error was reported in each of 1 attempt(s)"
                ) &&
                Catch::Matchers::ContainsSubstring("not a number")
        );
        CHECK(alg->iteration() == 1);
        for(const auto &ind : *alg) {
            CHECK(ind->is_processed());
        }
    }
}

/******************************************************************************/
TEST_CASE(
    "a parent that reports an error ends the EA or the meta-EA early or ends the run",
    "[faultinj][oa][settle]"
) {
    // A parent that was given may not be replaced by a copy: its error ends the algorithm early with
    // that reason (never with a copy in its slot), and with on_unresolved END_RUN it ends the run.
    // Guards against a given parent silently replaced by a sibling or by a random point, and against
    // the user's rule having no effect.
    for(const std::string name : {"ea", "meta-ea"}) {
        CAPTURE(name);
        {
            const GFICapturedLog captured;
            const auto alg = shortRun(name, 2);
            alg->push_back(GFIFailingSphere().clone()); // both parents are given
            GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::EXCEPTION, true);
            CHECK_NOTHROW(alg->optimize());
            CHECK(GFIFailingSphere::failures() == 1);
            const std::string reason = alg->earlyEnd().value_or("");
            REQUIRE_FALSE(reason.empty());
            CHECK_THAT(
                reason,
                Catch::Matchers::ContainsSubstring("may not be replaced by a copy") &&
                    Catch::Matchers::ContainsSubstring("return the worst case")
            );
            CHECK(captured.log->messagesWith({"drawn anew"}).empty());
            // No line says that the parent's slot holds a copy
            CHECK(captured.log->messagesWith({"holds a copy"}).empty());
            CHECK(captured.log->messagesWith({"hold copies"}).empty());
        }
        const auto alg = shortRun(name, 2);
        alg->push_back(GFIFailingSphere().clone());
        alg->settings().on_unresolved = OA::HaltAction::END_RUN;
        GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::EXCEPTION, true);
        CHECK_THROWS_WITH(
            alg->optimize(),
            Catch::Matchers::ContainsSubstring("on_unresolved END_RUN") &&
                Catch::Matchers::ContainsSubstring("may not be replaced by a copy")
        );
    }
}

/******************************************************************************/
namespace {
/**
 * @brief An evolutionary algorithm of 8 (2 parents) for one iteration that was given one individual, so
 * that its second parent is a random one
 * @param kind "ea", "meta-ea" or "ea-inline" @param recorder Takes the population after the iteration
 * @return The algorithm
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase>
withRandomParent(const std::string &kind, const std::shared_ptr<GPopulationRecorder> &recorder) {
    const auto alg = shortRun(kind == "meta-ea" ? "meta-ea" : "ea", 1);
    const auto ea = std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(alg);
    REQUIRE(ea);
    ea->setInlineEvaluation(kind == "ea-inline");
    alg->settings().report_interval = 1;
    alg->registerMonitor(recorder);
    return alg;
}

/** Fails the first evaluations of the parent at position 1, the random one of withRandomParent() */
class GRandomParentInjector : public GFaultInjector {
public:
    /** @param times How many of its evaluations fail */
    explicit GRandomParentInjector(std::size_t times)
      : left_(times) {
    }
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        // A child is a copy of its parent, its position included
        auto const *const traits = dynamic_cast<const OA::GPositionPersonalityTraits *>(
            item.scratch().personalityRef().get()
        );
        const std::scoped_lock lock(mutex_);
        if(left_ == 0 || not isParent(item) || not traits || traits->populationPosition() != 1) {
            return Fault::NONE;
        }
        --left_;
        return Fault::FLAG_ERROR;
    }
    /** @return Whether every failure was injected */
    [[nodiscard]] bool allFailed() {
        const std::scoped_lock lock(mutex_);
        return left_ == 0;
    }

private:
    std::mutex mutex_; ///< Guards left_
    std::size_t left_; ///< The failures still to come
};

/** A sphere over one double in [-5, 5) with NaN where the value is above 4.5: 5 % of the range */
class GNaNRegionSphere : public GGenomeT<GNaNRegionSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "FINaNRegionSphere";

    GNaNRegionSphere() {
        GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(1.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double const x = this->parameterValues<double>().front();
        return {x > 4.5 ? std::numeric_limits<double>::quiet_NaN() : x * x};
    }
};
} // namespace

TEST_CASE(
    "a random parent that reports an error is drawn anew in the same iteration",
    "[faultinj][oa][settle][repair]"
) {
    // Guards against an algorithm of parents and children that ends in its first iteration because of
    // a start point nobody chose
    for(const std::string kind : {"ea", "meta-ea", "ea-inline"}) {
        CAPTURE(kind);
        GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::EXCEPTION);

        SECTION("one error: another point takes the place, " + kind) {
            auto injector = std::make_unique<GRandomParentInjector>(1);
            GRandomParentInjector *const watch = injector.get();
            auto const injected = installedInjector(std::move(injector));
            const GFICapturedLog captured;
            const auto recorder = std::make_shared<GPopulationRecorder>();
            const auto alg = withRandomParent(kind, recorder);
            CHECK_NOTHROW(alg->optimize());
            CHECK(watch->allFailed()); // the case was really met
            CHECK_FALSE(alg->earlyEnd().has_value());
            CHECK(alg->nEvaluations() == 9);
            REQUIRE(recorder->iterations.size() == 1);
            auto const &all = recorder->iterations.front();
            CHECK(std::set<std::vector<double>>(all.begin(), all.end()).size() == 8); // no copy
            CHECK_FALSE(
                captured.log->messagesWith({"drawn anew", "return the worst case"}).empty()
            );
        }

        SECTION("an error in every round: a copy takes the place, " + kind) {
            auto injector = std::make_unique<GRandomParentInjector>(4);
            GRandomParentInjector *const watch = injector.get();
            auto const injected = installedInjector(std::move(injector));
            const auto recorder = std::make_shared<GPopulationRecorder>();
            const auto alg = withRandomParent(kind, recorder);
            CHECK_NOTHROW(alg->optimize());
            CHECK(watch->allFailed());
            CHECK_FALSE(alg->earlyEnd().has_value());
            CHECK(alg->nEvaluations() == 11); // 8 and three rounds
            REQUIRE(recorder->iterations.size() == 1);
            auto const &all = recorder->iterations.front();
            CHECK(std::set<std::vector<double>>(all.begin(), all.end()).size() == 7);
        }

        SECTION("no evaluations left: a copy at once, " + kind) {
            auto const injected = installedInjector(std::make_unique<GRandomParentInjector>(1));
            const auto alg = withRandomParent(kind, std::make_shared<GPopulationRecorder>());
            alg->settings().max_evaluations = 8;
            CHECK_NOTHROW(alg->optimize());
            CHECK_FALSE(alg->earlyEnd().has_value());
            CHECK(alg->nEvaluations() == 8);
        }
    }
}

TEST_CASE("an EA starts although a part of the search space has no value", "[faultinj][oa]") {
    // Ten parents, nine of them random, with NaN in 5 % of the range: a third of such runs ended in
    // the first iteration
    int n_ended = 0;
    for(int run = 0; run < 30; ++run) {
        auto cfg = OA::makeAdaptionConfig(GNaNRegionSphere());
        cfg.groupDouble(0).gauss({.sigma = 0.1});
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().population_size = 30;
        ea.settings().n_parents = 10;
        ea.settings().max_iterations = 2;
        ea.settings().report_interval = 0;
        ea.settings().emit_termination_reason = false;
        ea.setAdaptionConfig(cfg);
        ea.push_back(GNaNRegionSphere().clone());
        ea.optimize();
        n_ended += ea.earlyEnd().has_value() ? 1 : 0;
    }
    CHECK(n_ended == 0);
}

/******************************************************************************/
namespace {
/** @brief An EA that draws a failed individual anew while it may, and fills its slot otherwise */
class GRedrawingEA : public OA::GEvolutionaryAlgorithm {
    void repairSlots_(
        std::span<std::unique_ptr<GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    ) override {
        for(std::size_t k = 0; more_rounds && k < items.size(); ++k) {
            if(outcome.slots[k].unresolved()) {
                items[k]->randomInit(ActivityMode::ADAPTED);
            }
        }
        OA::GEvolutionaryAlgorithm::repairSlots_(items, outcome, more_rounds);
    }
};
} // namespace

TEST_CASE(
    "an evaluation a repair asks for is counted and keeps within the limit",
    "[faultinj][oa][settle][repair]"
) {
    // The EA evaluates 8 individuals in the first iteration and 6 in the second, of which one fails.
    // Guards against a limit on evaluations that the repair of a failed slot passes, or that it
    // makes the run end with an error.
    // The limit of a whole run holds as that of the algorithm does.
    const bool of_run = GENERATE(false, true);
    CAPTURE(of_run);
    const auto evaluations = [of_run](std::uint64_t limit, std::size_t n_failures = 1) {
        const auto like = std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(shortRun("ea", 2));
        REQUIRE(like);
        auto const algorithm = std::make_shared<GRedrawingEA>();
        GRedrawingEA &ea = *algorithm;
        ea.settings() = like->settings();
        GFIFailingSphere::plan(9, 8 + n_failures, GFIFailingSphere::Failure::EXCEPTION);
        if(of_run) {
            Gem::Geneva::GOptimizer go;
            go.addAlgorithm(algorithm);
            go.push_back(GFIFailingSphere().clone());
            go.setMaxRunEvaluations(limit);
            CHECK_NOTHROW(go.optimize());
        }
        else {
            ea.settings().max_evaluations = limit;
            ea.push_back(GFIFailingSphere().clone());
            CHECK_NOTHROW(ea.optimize());
        }
        CHECK(GFIFailingSphere::failures() == n_failures);
        CHECK(ea.iteration() == 2);
        CHECK(ea.nEvaluations() == GFIFailingSphere::evaluations());
        return ea.nEvaluations();
    };
    CHECK(evaluations(0) == 15);     // no limit: the failed individual is drawn anew
    CHECK(evaluations(15) == 15);    // room for exactly that one
    CHECK(evaluations(14) == 14);    // no room: its slot is filled
    CHECK(evaluations(15, 2) == 14); // room for one of two: neither is drawn anew
}

namespace {
/** @brief An EA that draws a failed individual anew also when it is told that nothing follows */
class GHeadstrongEA : public OA::GEvolutionaryAlgorithm {
    void repairSlots_(
        std::span<std::unique_ptr<GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool /* more_rounds */
    ) override {
        for(std::size_t k = 0; k < items.size(); ++k) {
            if(outcome.slots[k].unresolved()) {
                items[k]->randomInit(ActivityMode::ADAPTED);
            }
        }
    }
};
} // namespace

TEST_CASE(
    "an algorithm cannot pass the limit on evaluations with a repair",
    "[faultinj][oa][settle][repair]"
) {
    // The limit leaves no room for the redrawn individual. It is not evaluated, so its slot stays
    // open and the algorithm ends early.
    const auto like = std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(shortRun("ea", 2));
    REQUIRE(like);
    GHeadstrongEA ea;
    ea.settings() = like->settings();
    ea.settings().max_evaluations = 14;
    ea.push_back(GFIFailingSphere().clone());
    GFIFailingSphere::plan(9, 9, GFIFailingSphere::Failure::EXCEPTION);
    CHECK_NOTHROW(ea.optimize());
    CHECK(GFIFailingSphere::evaluations() == 14);
    CHECK(ea.nEvaluations() == 14);
    CHECK(ea.earlyEnd().has_value());
}

/******************************************************************************/
TEST_CASE(
    "a parent's transient error is evaluated again and the EA goes on",
    "[faultinj][oa][settle]"
) {
    // With max_failed_retries 1 the first evaluation of a parent fails (a NaN result) and is
    // evaluated again with success: the failure is reported, but no slot is left without a result,
    // and the run completes. Guards against a retry that does not reach an algorithm's evaluations.
    const GFICapturedLog captured;
    const auto alg = std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(shortRun("ea", 2));
    REQUIRE(alg);
    alg->settings().submission.max_failed_retries = 1;
    GFIFailingSphere::plan(0, 0, GFIFailingSphere::Failure::NOT_A_NUMBER, true);
    CHECK_NOTHROW(alg->optimize());
    CHECK(GFIFailingSphere::failures() == 1);
    CHECK_FALSE(alg->earlyEnd().has_value());
    CHECK(alg->iteration() == 2);
    CHECK_FALSE(
        captured.log->messagesWith({"work item(s) of a batch failed with", "not a number"}).empty()
    );
    CHECK(captured.log->messagesWith({"have no result"}).empty());
}

/******************************************************************************/
TEST_CASE(
    "a chain goes on with the best of an algorithm that ended early; END_RUN ends it",
    "[faultinj][oa][settle]"
) {
    // A CGD followed by an EA; the first evaluation of the CGD's second iteration fails. By default
    // the CGD ends early, the result records it, and the EA starts with the CGD's best, evaluated.
    // With on_unresolved END_RUN the run ends there and the EA never starts. Guards against a chain
    // that loses the best of an algorithm that ended early, and against END_RUN that ends one
    // algorithm only.
    const std::size_t first = firstIterationEvaluations("cgd");
    const auto run = [first](OA::HaltAction on_unresolved) {
        {
            const std::scoped_lock lock(chain_record_mutex);
            chain_record = GFIChainRecord{};
        }
        auto go = std::make_shared<Gem::Geneva::GOptimizer>();
        const auto cgd = shortRun("cgd", 3);
        cgd->settings().report_interval = 1;
        cgd->settings().on_unresolved = on_unresolved;
        const auto ea = shortRun("ea", 2);
        cgd->clear(); // the chain hands the individuals on
        ea->clear();
        go->addAlgorithm(cgd);
        go->addAlgorithm(ea);
        go->registerMonitor(std::make_shared<GFIChainRecorder>());
        go->push_back(std::make_unique<GFIFailingSphere>());
        GFIFailingSphere::plan(first + 1, first + 1, GFIFailingSphere::Failure::EXCEPTION);
        go->optimize();
        return go;
    };

    const auto go = run(OA::HaltAction::END_ALGORITHM);
    REQUIRE(go->earlyEnds().size() == 1);
    CHECK(go->earlyEnds().front().algorithm == "cgd");
    {
        const std::scoped_lock lock(chain_record_mutex);
        REQUIRE(chain_record.cgd_bests.size() == 1); // the CGD's first iteration
        REQUIRE(chain_record.ea_started);
        bool found = false;
        for(std::size_t k = 0; k < chain_record.ea_start.size(); ++k) {
            if(chain_record.ea_start[k] == chain_record.cgd_bests.back()) {
                found = true;
                CHECK(chain_record.ea_start_processed[k]);
            }
        }
        CHECK(found);
    }

    CHECK_THROWS_WITH(
        run(OA::HaltAction::END_RUN),
        Catch::Matchers::ContainsSubstring("on_unresolved END_RUN")
    );
    const std::scoped_lock lock(chain_record_mutex);
    CHECK_FALSE(chain_record.ea_started);
}
