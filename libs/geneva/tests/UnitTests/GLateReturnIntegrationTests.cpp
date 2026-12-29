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
 * @brief Tests for the universal late-return integration gate
 * (GOptimizationAlgorithmBase::retainIntegrableLateReturns), the single point at which EVERY
 * optimization algorithm filters the late networked returns it reaps. Two correctness properties are
 * exercised in isolation (no consumer / network needed): the VALIDITY filter (only clean successes are
 * integrated) and the LINEAGE de-duplication keyed by the stable per-individual submission UUID (a
 * lineage already represented in the live population, or recurring within the drained batch, is dropped
 * exactly once). Then the reaping of an algorithm, getOldWorkItems(), over a consumer that hands back
 * late returns: the lineages of the live population are known to the filter, and the age window of
 * the evolutionary algorithm drops a return of an older iteration. The consumer-side buffering
 * (cap / TTL / eviction) is covered by the courtier GCourtierTimeoutTests, and the UUID
 * copy/assign/serialize semantics by the courtier GProcessableIdentityTests.
 */

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <ranges>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "GLateReturnTestSupport.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GScopeExitT.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GCourtierEnums.hpp" // SUBMISSION_UUID_TYPE
#include "courtier/GSlotOutcome.hpp"   // GBatchOutcome
#include "courtier/GWireSerializationContext.hpp"
#include "courtier/consumers/GNetworkedConsumerT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp" // GSphereConstraint
#include "geneva/oa/GAdaption.hpp"                    // makeAdaptionConfig
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSwarmAlgorithmPersonalityTraits.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
using Gem::Courtier::SUBMISSION_UUID_TYPE;
using Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBaseTestAccess;

namespace Gem::Tests {

/******************************************************************************/
/** A minimal flat individual: a sphere over a single double channel. */
class GLRSphere : public GGenomeT<GLRSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "LRSphere";

    GLRSphere() {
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

/******************************************************************************/
/** A flat individual whose evaluation always throws, used to manufacture an errored work item. */
class GLRThrower : public GGenomeT<GLRThrower> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "LRThrower";

    GLRThrower() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(1.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        throw std::runtime_error("LRThrower always fails");
    }
};

/******************************************************************************/
/** @brief A freshly-evaluated (PROCESSED) sphere with an explicitly-set submission UUID. */
std::unique_ptr<Genome::GGenome> makeProcessed(SUBMISSION_UUID_TYPE uuid) {
    auto p = std::make_unique<GLRSphere>();
    p->process(); // DO_PROCESS -> PROCESSED
    p->setSubmissionUuid(uuid);
    return p;
}

/** @brief An errored (EXCEPTION_CAUGHT) work item with an explicitly-set submission UUID. */
std::unique_ptr<Genome::GGenome> makeErrored(SUBMISSION_UUID_TYPE uuid) {
    auto p = std::make_unique<GLRThrower>();
    // process() leaves the item in EXCEPTION_CAUGHT and rethrows
    REQUIRE_THROWS(p->process());
    p->setSubmissionUuid(uuid);
    return p;
}

/** @brief An unprocessed (DO_PROCESS) work item with an explicitly-set submission UUID. */
std::unique_ptr<Genome::GGenome> makeUnprocessed(SUBMISSION_UUID_TYPE uuid) {
    auto p = std::make_unique<GLRSphere>(); // setGenome() leaves it DO_PROCESS
    p->setSubmissionUuid(uuid);
    return p;
}

/** @brief A work item as a submission leaves it in a slot whose item did not come back */
std::unique_ptr<Genome::GGenome> makeOpen(SUBMISSION_UUID_TYPE uuid) {
    auto p = makeUnprocessed(uuid);
    p->mark_as_ignorable(); // the consumer takes it out of processing
    return p;
}

constexpr SUBMISSION_UUID_TYPE uuid(std::uint64_t a, std::uint64_t b) {
    return SUBMISSION_UUID_TYPE{{a, b}};
}

/** @brief A consumer that evaluates nothing and hands each submitter the late returns given for it */
class GLateReturnsConsumer : public Gem::Courtier::GBaseConsumerT<Genome::GGenome> {
public:
    /// What the next getLateReturns() of each submitter hands back
    std::map<SUBMISSION_UUID_TYPE, std::vector<item_ptr>> late;

    std::vector<item_ptr> getLateReturns(const SUBMISSION_UUID_TYPE &submitter) override {
        return std::exchange(late[submitter], {});
    }

protected:
    void dispatch_(
        std::span<item_ptr> /*items*/,
        const Gem::Courtier::GSubmissionPolicy & /*policy*/,
        std::span<Gem::Courtier::GSlotReport> /*reports*/
    ) override {
    }
};

/// The submitter of the algorithm of reapedLineages(), and one beside it
constexpr SUBMISSION_UUID_TYPE OWN{{40, 40}};
constexpr SUBMISSION_UUID_TYPE OTHER{{41, 41}};

/**
 * @brief Reaps, through getOldWorkItems() of @p alg in iteration 5, a late return of the live
 * lineage (20, 20), one of the iteration before (21, 21), one of iteration 3 (22, 22) and an errored
 * one (23, 23), with the individual of lineage (20, 20) in the population, all kept for the
 * submitter OWN; and a clean late return (30, 30) kept for another submitter
 * @param alg The algorithm
 * @param submitter The identity of @p alg as a submitter
 * @return The lineages of what the algorithm would integrate
 */
std::vector<SUBMISSION_UUID_TYPE> reapedLineages(
    Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase &alg,
    const SUBMISSION_UUID_TYPE &submitter = OWN
) {
    auto const consumer = std::make_shared<GLateReturnsConsumer>();
    auto &registry = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance();
    registry.setConsumer(consumer);
    const Gem::Common::GScopeExitT clear([&registry] { registry.clear(); });

    GOptimizationAlgorithmBaseTestAccess::setSubmitter(alg, submitter);
    GOptimizationAlgorithmBaseTestAccess::population(alg).push_back(makeProcessed(uuid(20, 20)));
    GOptimizationAlgorithmBaseTestAccess::setIteration(alg, 5);
    for(auto const &[lineage, iteration] :
        {std::pair{uuid(20, 20), 5U}, std::pair{uuid(21, 21), 4U}, std::pair{uuid(22, 22), 3U}}) {
        auto item = makeProcessed(lineage);
        item->setAssignedIteration(iteration);
        consumer->late[OWN].push_back(std::move(item));
    }
    auto errored = makeErrored(uuid(23, 23));
    errored->setAssignedIteration(5);
    consumer->late[OWN].push_back(std::move(errored));
    auto foreign = makeProcessed(uuid(30, 30));
    foreign->setAssignedIteration(5);
    consumer->late[OTHER].push_back(std::move(foreign));

    std::vector<SUBMISSION_UUID_TYPE> lineages;
    for(auto const &item : GOptimizationAlgorithmBaseTestAccess::oldWorkItems(alg)) {
        lineages.push_back(item->submissionUuid());
    }
    return lineages;
}

} // namespace Gem::Tests

using namespace Gem::Tests;

/******************************************************************************/
TEST_CASE(
    "late-return gate: a fresh test individual carries a non-zero and unique lineage UUID",
    "[lateret][id]"
) {
    GLRSphere const a;
    GLRSphere const b;
    CHECK(a.submissionUuid() != SUBMISSION_UUID_TYPE{{0, 0}});
    CHECK(a.submissionUuid() != b.submissionUuid());
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent test of a single retainIntegrableLateReturns() call, checked from several angles (survivors, order, processed/error state, seen-set membership)
TEST_CASE("late-return gate: validity filter keeps only clean successes", "[lateret][validity]") {
    std::vector<std::unique_ptr<Genome::GGenome>> items;
    items.push_back(makeProcessed(uuid(1, 1)));   // keep
    items.push_back(makeErrored(uuid(2, 2)));     // drop -- errored
    items.push_back(makeUnprocessed(uuid(3, 3))); // drop -- not processed
    items.push_back(makeProcessed(uuid(4, 4)));   // keep

    std::set<SUBMISSION_UUID_TYPE> seen;
    GOptimizationAlgorithmBaseTestAccess::retainIntegrableLateReturns(items, seen);

    REQUIRE(items.size() == 2);
    CHECK(items[0]->submissionUuid() == uuid(1, 1));
    CHECK(items[1]->submissionUuid() == uuid(4, 4));
    for(const auto &p : items) {
        CHECK(p->is_processed());
        CHECK(not p->has_errors());
    }
    // The survivors' UUIDs were registered in the seen set.
    CHECK(seen.contains(uuid(1, 1)));
    CHECK(seen.contains(uuid(4, 4)));
    // A dropped (invalid) item's UUID must NOT have been registered.
    CHECK_FALSE(seen.contains(uuid(2, 2)));
    CHECK_FALSE(seen.contains(uuid(3, 3)));
}

/******************************************************************************/
TEST_CASE("late-return gate: a lineage already live is rejected", "[lateret][dedup]") {
    std::vector<std::unique_ptr<Genome::GGenome>> items;
    items.push_back(
        makeProcessed(uuid(7, 7))
    ); // already represented in the live population -> drop
    items.push_back(makeProcessed(uuid(8, 8))); // fresh -> keep

    // Pre-load the seen set with the UUID of an individual still in the live population.
    std::set<SUBMISSION_UUID_TYPE> seen{uuid(7, 7)};
    GOptimizationAlgorithmBaseTestAccess::retainIntegrableLateReturns(items, seen);

    REQUIRE(items.size() == 1);
    CHECK(items[0]->submissionUuid() == uuid(8, 8));
}

/******************************************************************************/
TEST_CASE(
    "late-return gate: a lineage duplicated within the batch is kept exactly once",
    "[lateret][dedup]"
) {
    std::vector<std::unique_ptr<Genome::GGenome>> items;
    items.push_back(makeProcessed(uuid(5, 5))); // first occurrence -> keep
    items.push_back(makeProcessed(uuid(5, 5))); // duplicate lineage -> drop
    items.push_back(makeProcessed(uuid(6, 6))); // distinct -> keep

    std::set<SUBMISSION_UUID_TYPE> seen;
    GOptimizationAlgorithmBaseTestAccess::retainIntegrableLateReturns(items, seen);

    REQUIRE(items.size() == 2);
    CHECK(items[0]->submissionUuid() == uuid(5, 5));
    CHECK(items[1]->submissionUuid() == uuid(6, 6));
}

/******************************************************************************/
TEST_CASE("late-return gate: distinct clean lineages all survive", "[lateret][dedup]") {
    std::vector<std::unique_ptr<Genome::GGenome>> items;
    items.reserve(5);
    for(std::uint64_t i = 0; i < 5; ++i) {
        items.push_back(makeProcessed(uuid(100 + i, 0)));
    }

    std::set<SUBMISSION_UUID_TYPE> seen;
    GOptimizationAlgorithmBaseTestAccess::retainIntegrableLateReturns(items, seen);

    CHECK(items.size() == 5);
}

/******************************************************************************/
TEST_CASE(
    "late-return gate: validity and dedup compose (invalid duplicates never shadow a clean one)",
    "[lateret][validity][dedup]"
) {
    // An errored item shares a lineage with a later clean item: the errored one is removed by the
    // validity filter BEFORE dedup, so the clean item must still be admitted (its UUID is not yet seen).
    std::vector<std::unique_ptr<Genome::GGenome>> items;
    items.push_back(makeErrored(uuid(9, 9)));   // drop (errored) -- must not reserve uuid(9, 9)
    items.push_back(makeProcessed(uuid(9, 9))); // keep -- the only clean carrier of this lineage

    std::set<SUBMISSION_UUID_TYPE> seen;
    GOptimizationAlgorithmBaseTestAccess::retainIntegrableLateReturns(items, seen);

    REQUIRE(items.size() == 1);
    CHECK(items[0]->submissionUuid() == uuid(9, 9));
    CHECK(items[0]->is_processed());
}

/******************************************************************************/
// The reaping of a run: getOldWorkItems() takes the late returns kept for the run's own submitter
// only, and fills the filter's seen set from the live population (the late return of a lineage
// still there is dropped). Guards against a reaping that takes another submitter's late returns
// (two runs at once on one consumer, a meta-EA beside its inner runs), or passes an empty seen set.
TEST_CASE(
    "late-return gate: an algorithm reaps only its own late returns and no live lineage",
    "[lateret][reap]"
) {
    SECTION("the evolutionary algorithm takes its own clean returns of any age") {
        OA::GEvolutionaryAlgorithm ea;
        CHECK(reapedLineages(ea) == std::vector<SUBMISSION_UUID_TYPE>{uuid(21, 21), uuid(22, 22)});
    }
    SECTION("an algorithm of another submitter takes none of them") {
        OA::GEvolutionaryAlgorithm ea;
        CHECK(reapedLineages(ea, uuid(42, 42)).empty());
    }
    SECTION("a meta-EA beside an inner run takes no individual of the inner run") {
        // The meta-EA evaluates its candidates on a pool of its own and submits nothing: whatever
        // the consumer keeps belongs to other submitters
        OA::GMetaEvolutionaryAlgorithm meta;
        CHECK(reapedLineages(meta, uuid(43, 43)).empty());
    }
}

/******************************************************************************/
// Every run is a submitter of its own, so that the consumer keeps late returns apart: two runs, and
// two runs of one algorithm, never share an identity. Guards against runs that submit as one.
TEST_CASE("late-return gate: every run is a submitter of its own", "[lateret][reap]") {
    const auto run = [](OA::GEvolutionaryAlgorithm &ea) {
        ea.settings().population_size = 4;
        ea.settings().n_parents = 1;
        ea.settings().max_iterations = 1;
        ea.settings().report_interval = 0;
        auto cfg = OA::makeAdaptionConfig(GLRSphere());
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        ea.setAdaptionConfig(cfg);
        GOptimizationAlgorithmBaseTestAccess::population(ea).clear();
        GOptimizationAlgorithmBaseTestAccess::population(ea).push_back(
            std::make_unique<GLRSphere>()
        );
        ea.optimize();
        return GOptimizationAlgorithmBaseTestAccess::submitter(ea);
    };
    OA::GEvolutionaryAlgorithm first;
    OA::GEvolutionaryAlgorithm second;
    const auto a = run(first);
    const auto b = run(second);
    CHECK(a != SUBMISSION_UUID_TYPE{{0, 0}});
    CHECK(a != b);
    CHECK(run(first) != a); // a new run of the same algorithm
}

/******************************************************************************/
// An algorithm that ends early hands on its evaluated individuals together with the best found so
// far, so that the best is never lost; with neither, its individuals go on unevaluated, due again.
// Guards against handing on the archive's best only when nothing of the iteration was evaluated.
TEST_CASE("an algorithm that ends early hands its best known on", "[oa][earlyend]") {
    SECTION("the evaluated individuals and the best found so far") {
        OA::GEvolutionaryAlgorithm ea;
        const auto best = makeProcessed(uuid(50, 50));
        GOptimizationAlgorithmBaseTestAccess::addToArchive(ea, *best);
        auto &population = GOptimizationAlgorithmBaseTestAccess::population(ea);
        population.push_back(makeProcessed(uuid(51, 51)));
        population.push_back(makeErrored(uuid(52, 52)));
        GOptimizationAlgorithmBaseTestAccess::keepEvaluatedIndividuals(ea);
        REQUIRE(population.size() == 2);
        CHECK(std::ranges::all_of(population, [](const auto &ind) {
            return ind->is_processed() && not ind->has_errors();
        }));
    }
    SECTION("nothing evaluated and nothing found: the individuals go on, due again") {
        OA::GEvolutionaryAlgorithm ea;
        auto &population = GOptimizationAlgorithmBaseTestAccess::population(ea);
        population.push_back(makeErrored(uuid(53, 53)));
        GOptimizationAlgorithmBaseTestAccess::keepEvaluatedIndividuals(ea);
        REQUIRE(population.size() == 1);
        CHECK(population.front()->is_due_for_processing());
    }
}

/******************************************************************************/
// A population algorithm fills the slots without a result with copies of the evaluated individuals
// of the submission, taken in turn. Guards against every gap holding a copy of one individual,
// which would crowd the next selection with a single genome.
TEST_CASE("the slots without a result hold copies of different evaluated ones", "[oa][fill]") {
    OA::GSepCmaEvolutionStrategy alg; // it keeps the default repair
    std::vector<std::unique_ptr<GGenome>> items;
    for(const double value : {1., 2.}) {
        auto ind = std::make_unique<GLRSphere>();
        ind->setParameterValues<double>(std::vector<double>{value, value});
        ind->process();
        items.push_back(std::move(ind));
    }
    Gem::Courtier::GBatchOutcome outcome;
    outcome.slots.resize(6);
    for(std::size_t k = 2; k < 6; ++k) {
        items.push_back(makeOpen(uuid(60 + k, 60 + k)));
        outcome.slots[k].state = Gem::Courtier::SlotState::OUTSTANDING;
    }
    GOptimizationAlgorithmBaseTestAccess::settleOutcome(alg, items, 0, outcome);
    std::multiset<double> held;
    for(std::size_t k = 2; k < 6; ++k) {
        REQUIRE(items[k]->is_processed());
        held.insert(items[k]->parameterValues<double>().front());
    }
    CHECK(held.count(1.) == 2);
    CHECK(held.count(2.) == 2);
}

/******************************************************************************/
// Only the individuals that were due in a submission count as evaluated in it: one that kept an
// earlier result (the current state of a chain beside its proposal) is no source of a copy, and a
// submission whose due individuals all failed ends the algorithm although such individuals hold
// results. Guards against failed proposals turned into copies of states the search already had.
TEST_CASE("an individual that was not due is neither a source nor counted", "[oa][fill]") {
    OA::GSepCmaEvolutionStrategy alg; // it keeps the default repair
    const auto evaluated = [](double value) {
        auto ind = std::make_unique<GLRSphere>();
        ind->setParameterValues<double>(std::vector<double>{value, value});
        ind->process();
        return ind;
    };
    SECTION("the copies are taken from the due individuals only") {
        std::vector<std::unique_ptr<GGenome>> items;
        items.push_back(evaluated(1.)); // not due: kept its result
        items.push_back(evaluated(2.)); // due, evaluated in the submission
        items.push_back(makeOpen(uuid(80, 80)));
        items.push_back(makeOpen(uuid(81, 81)));
        Gem::Courtier::GBatchOutcome outcome;
        outcome.slots.resize(4);
        outcome.slots[0].state = Gem::Courtier::SlotState::NOT_DUE;
        outcome.slots[2].state = Gem::Courtier::SlotState::ERROR_REPORTED;
        outcome.slots[3].state = Gem::Courtier::SlotState::OUTSTANDING;
        GOptimizationAlgorithmBaseTestAccess::settleOutcome(alg, items, 0, outcome);
        for(std::size_t k = 2; k < 4; ++k) {
            CHECK(items[k]->is_processed());
            CHECK(items[k]->parameterValues<double>().front() == 2.);
        }
    }
    SECTION("no due individual evaluated: the algorithm ends early") {
        std::vector<std::unique_ptr<GGenome>> items;
        items.push_back(evaluated(1.));
        items.push_back(makeOpen(uuid(82, 82)));
        Gem::Courtier::GBatchOutcome outcome;
        outcome.slots.resize(2);
        outcome.slots[0].state = Gem::Courtier::SlotState::NOT_DUE;
        outcome.slots[1].state = Gem::Courtier::SlotState::ERROR_REPORTED;
        bool ended = false;
        try {
            GOptimizationAlgorithmBaseTestAccess::settleOutcome(alg, items, 0, outcome);
        }
        catch(...) { // the signal of an early end, which only the algorithm's run loop names
            ended = true;
        }
        CHECK(ended);
        CHECK_FALSE(items[1]->is_processed());
    }
}

/******************************************************************************/
// A parent of an EA, which may not be replaced when its evaluation failed, is replaced all the same when it did not
// come back in time -- its result may still arrive -- and ends the algorithm only when its
// evaluation reported an error. Guards against an EA that ends in its first iteration because a
// parent is slow.
TEST_CASE("an outstanding parent is replaced and one that reported an error ends", "[oa][fill]") {
    OA::GEvolutionaryAlgorithm ea;
    const auto submission = [](Gem::Courtier::SlotState parent_state) {
        std::vector<std::unique_ptr<GGenome>> items;
        items.push_back(makeOpen(uuid(70, 70)));
        items.push_back(makeProcessed(uuid(71, 71)));
        for(const auto &ind : items) {
            ind->setPersonality(std::make_unique<OA::GParentChildPersonalityTraits>());
        }
        items.front()->personalityTraits<OA::GParentChildPersonalityTraits>().setIsParent();
        Gem::Courtier::GBatchOutcome outcome;
        outcome.slots.resize(2);
        outcome.slots[0].state = parent_state;
        return std::make_pair(std::move(items), outcome);
    };
    auto [outstanding, outstanding_outcome] = submission(Gem::Courtier::SlotState::OUTSTANDING);
    GOptimizationAlgorithmBaseTestAccess::settleOutcome(ea, outstanding, 0, outstanding_outcome);
    CHECK(outstanding[0]->is_processed());

    auto [errored, errored_outcome] = submission(Gem::Courtier::SlotState::ERROR_REPORTED);
    bool ended = false;
    try {
        GOptimizationAlgorithmBaseTestAccess::settleOutcome(ea, errored, 0, errored_outcome);
    }
    catch(...) { // the signal of an early end, which only the algorithm's run loop names
        ended = true;
    }
    CHECK(ended);

    // At a halt the iteration is completed all the same: the error may come from the end itself
    auto [halted, halted_outcome] = submission(Gem::Courtier::SlotState::ERROR_REPORTED);
    halted_outcome.wait_ended = true;
    CHECK_NOTHROW(
        GOptimizationAlgorithmBaseTestAccess::settleOutcome(ea, halted, 0, halted_outcome)
    );
    CHECK(halted[0]->is_processed());
}

/******************************************************************************/
// What a networked consumer hands an algorithm of an individual that a client evaluated: over the
// wire go the results or the individual, never the algorithm's private data (step widths, personal
// best, velocity), which stay with the submitter. A late return must get them back from the
// original the consumer kept: without them the adaption of a late individual would begin anew.
namespace {

/** @brief A networked consumer without a server; the test plays its sessions */
class GSessionlessConsumer final : public Gem::Courtier::GNetworkedConsumerT<GGenome> {};

/** @brief A frame as it arrives at the other end: written and read as on the wire */
Gem::Courtier::GCommandContainerT<GGenome>
overTheWire(Gem::Courtier::GCommandContainerT<GGenome> const &frame) {
    constexpr auto BINARY = Gem::Common::SerializationMode::BINARY;
    Gem::Courtier::GWireBlobRegistry registry;
    Gem::Courtier::GWireSerializationContext const
        context{.enabled = true, .mode = BINARY, .registry = &registry, .may_intern_blobs = false};
    Gem::Courtier::GWireSerializationScope const scope(&context);
    Gem::Courtier::GCommandContainerT<GGenome> received{Gem::Courtier::GFrameKind::NONE};
    Gem::Courtier::containerFromString(
        Gem::Courtier::containerToString(frame, BINARY),
        received,
        BINARY
    );
    return received;
}

/** @brief What a client does with an item: evaluates it, and returns it whole if it @p changes it */
Gem::Courtier::GCommandContainerT<GGenome>
evaluatedByClient(std::unique_ptr<GGenome> item, bool changes) {
    using namespace Gem::Courtier;
    auto work = overTheWire(GCommandContainerT<GGenome>{GFrameKind::WORK, std::move(item)});
    auto held = work.releaseItem();
    CHECK(held->scratch().personalityRef() == nullptr); // it did not travel
    if(changes) { // as a post-processor that improves the individual does
        held->setParameterValues<double>(std::vector<double>{0.5, 0.25});
    }
    held->process();
    if(not changes) {
        GCommandContainerT<GGenome> result{GFrameKind::WORK, std::move(held)};
        makeReturnFrame(result);
        return overTheWire(result);
    }
    GCommandContainerT<GGenome> result{GFrameKind::RESULT};
    result.setTag(static_cast<std::uint32_t>(GenevaCommand::EVALUATED_AND_MODIFIED));
    result.setOutcome(held->processingOutcome());
    result.setItem(std::move(held));
    return overTheWire(result);
}

} // namespace

TEST_CASE("a late individual keeps the private data of its algorithm", "[lateret][scratch]") {
    constexpr Genome::AuxKey KEY = 8;
    bool const changes = GENERATE(false, true);
    CAPTURE(changes);
    std::vector<std::unique_ptr<GGenome>> items;
    for(std::size_t i = 0; i < 2; ++i) {
        auto item = std::make_unique<GLRSphere>();
        item->mark_as_due_for_processing();
        auto traits = std::make_unique<OA::GSwarmAlgorithmPersonalityTraits>();
        traits->setNeighborhood(3 + i);
        item->setPersonality(std::move(traits));
        item->scratch().installAuxBlock<double>(KEY, 2, Genome::AuxScope::PER_INDIVIDUAL);
        std::ranges::fill(
            item->scratch().metaRecords<double>(KEY),
            0.125 * static_cast<double>(i + 1)
        );
        items.push_back(std::move(item));
    }

    GSessionlessConsumer consumer;
    auto const late = Gem::Courtier::Tests::returnLate<GGenome>(
        consumer,
        items,
        [changes](std::unique_ptr<GGenome> item) {
            return evaluatedByClient(std::move(item), changes);
        }
    );
    REQUIRE(late.size() == 2);
    for(auto const &item : late) {
        CHECK(item->is_processed());
        CHECK(item->rawFitness(0) == Catch::Approx(changes ? 0.3125 : 2.));
        auto const *const traits = dynamic_cast<OA::GSwarmAlgorithmPersonalityTraits const *>(
            item->scratch().personalityRef().get()
        );
        REQUIRE(traits != nullptr);
        auto const i = traits->neighborhood() - 3;
        REQUIRE(i < 2);
        REQUIRE(item->scratch().hasAux(KEY));
        for(double const v : std::as_const(*item).scratch().metaRecords<double>(KEY)) {
            CHECK(v == 0.125 * static_cast<double>(i + 1));
        }
    }
    CHECK(
        late[0]->personalityTraits<OA::GSwarmAlgorithmPersonalityTraits>().neighborhood() !=
        late[1]->personalityTraits<OA::GSwarmAlgorithmPersonalityTraits>().neighborhood()
    );
}

/******************************************************************************/
// The invalidity a client computes reaches the submitter with the results; an infeasible individual
// that came home as feasible would win against valid ones.
TEST_CASE(
    "an individual evaluated elsewhere is as infeasible as at home",
    "[lateret][constraint]"
) {
    using Gem::Geneva::Individuals::GSphereConstraint;
    for(double const radius :
        {0.5, 5.}) { // the norm of (1, 1) is beyond the first, within the second
        CAPTURE(radius);
        GLRSphere home;
        home.settings().eval_policy = EvaluationPolicy::WORST_CASE_FOR_INVALID;
        home.addConstraint(GSphereConstraint(radius));
        home.mark_as_due_for_processing();
        auto local = home.clone<GLRSphere>();
        local->process();

        auto const received = evaluatedByClient(home.clone<GGenome>(), false);
        REQUIRE(received.libraryPayload() != nullptr);
        home.applyProcessingOutcome(received.outcome());
        Gem::Courtier::GWireProtocolT<GGenome>::applyReturn(
            home,
            received.tag(),
            received.libraryPayload(),
            nullptr
        );
        CHECK(home.isFeasible() == (radius > 2.));
        CHECK(home.isFeasible() == local->isFeasible());
        CHECK(home.isValid() == local->isValid());
        CHECK(home.invalidity() == local->invalidity());
        CHECK(home.invalidity() == home.checkConstraints());
        CHECK(home.transformedFitness(0) == local->transformedFitness(0));
    }
}
