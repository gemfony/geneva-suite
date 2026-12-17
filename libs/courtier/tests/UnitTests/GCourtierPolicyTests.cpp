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
 * Tests of processBatch() on the thread-pool consumer, with the GFaultyContainer test double to
 * exhibit success, a clean error flag and throwing evaluations: a red means a slot is reported
 * otherwise than it ended, an error is retried more or less often than the policy says, or a batch
 * of which nothing could be evaluated is not given its one further round.
 *
 * Filling a slot without a result is the submitter's business (Geneva's algorithm base, see its
 * tests); the consumer only reports.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "common/GExceptions.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GSlotOutcome.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"

// For the polymorphic work items of the clone case
#include <stdexcept>
#include <string>

#include "courtier/GProcessingContainerT.hpp"

using namespace Gem::Courtier;
using Gem::Courtier::FaultMode;
using Gem::Courtier::GFaultyContainer;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;

/**
 * @brief Wires a local consumer of type @p consumer_type (built with @p n_threads worker threads,
 * 0 == the assigned hardware threads) for a test.
 */
template <typename consumer_type>
struct LocalFixtureT {
    explicit LocalFixtureT(unsigned int n_threads = 0)
      : consumer(
            std::make_shared<consumer_type>(
                typename consumer_type::config_type{.n_threads = n_threads}
            )
        ) {
    }

    std::shared_ptr<GBaseConsumerT<GFaultyContainer>> consumer;

    /** @brief Evaluates the batch in place by the policy, via the consumer directly. */
    GBatchOutcome workOn(std::vector<item_ptr> &items, const GSubmissionPolicy &policy) {
        return consumer->processBatch(std::span<item_ptr>(items.data(), items.size()), policy);
    }
};

using LocalFixture = LocalFixtureT<GStdThreadConsumerT<GFaultyContainer>>;

/**
 * @brief Checks that exactly the slots @p failed of @p outcome are "error reported", each with one
 * attempt that carries a message, and every other slot is evaluated
 */
void checkErrorsReported(const GBatchOutcome &outcome, const std::vector<std::size_t> &failed) {
    for(std::size_t k = 0; k < outcome.slots.size(); ++k) {
        INFO("slot " << k);
        if(std::ranges::find(failed, k) != failed.end()) {
            CHECK(outcome.slots[k].state == SlotState::ERROR_REPORTED);
            REQUIRE(outcome.slots[k].attempts.size() == 1);
            CHECK_FALSE(outcome.slots[k].attempts[0].message.empty());
            CHECK(outcome.slots[k].attempts[0].duration >= std::chrono::duration<double>::zero());
        }
        else {
            CHECK(outcome.slots[k].state == SlotState::EVALUATED);
        }
    }
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE("courtier: a clean batch is fully evaluated", "[courtier][policy]") {
    LocalFixture f;
    auto batch = makeBatch(16);

    const GBatchOutcome outcome = f.workOn(batch, GSubmissionPolicy::allValues());

    CHECK(countProcessed(batch) == 16);
    REQUIRE(outcome.slots.size() == 16);
    CHECK_FALSE(outcome.anyUnresolved());
    CHECK(outcome.describe().empty());
}

TEST_CASE("courtier: throwing slots are reported with what they threw", "[courtier][policy]") {
    LocalFixture f;
    auto batch = makeBatch(12, 0, {1, 4, 7, 11}, FaultMode::THROW_PROCESSING);

    const GBatchOutcome outcome = f.workOn(batch, GSubmissionPolicy::population());

    // The consumer fills nothing: the failed items stay in their slots, reported
    CHECK(countProcessed(batch) == 8);
    checkErrorsReported(outcome, {1, 4, 7, 11});
    CHECK(outcome.describe().contains("Slot 4"));
}

TEST_CASE("courtier: a clean-error flag is reported as an error", "[courtier][policy]") {
    LocalFixture f;
    auto batch = makeBatch(8, 0, {3, 6}, FaultMode::FLAG_ERROR);

    const GBatchOutcome outcome = f.workOn(batch, GSubmissionPolicy::population());

    CHECK(countProcessed(batch) == 6);
    checkErrorsReported(outcome, {3, 6});
}

TEST_CASE("courtier: a single-item clean batch works", "[courtier][policy]") {
    LocalFixture f;
    auto batch = makeBatch(1);

    const GBatchOutcome outcome = f.workOn(batch, GSubmissionPolicy::allValues());

    CHECK(countProcessed(batch) == 1);
    CHECK_FALSE(outcome.anyUnresolved());
}

TEST_CASE("courtier: an empty batch is a no-op", "[courtier][policy]") {
    LocalFixture f;
    std::vector<item_ptr> batch;

    const GBatchOutcome outcome = f.workOn(batch, GSubmissionPolicy::allValues());

    CHECK(batch.empty());
    CHECK(outcome.slots.empty());
}

TEST_CASE(
    "courtier: a mostly-faulty batch is reported and not evaluated again",
    "[courtier][policy]"
) {
    LocalFixture f;
    // 9 of 10 throw; one evaluated item means the batch is no fault of the whole batch
    auto batch = makeBatch(10, 0, {0, 1, 2, 3, 4, 5, 6, 8, 9}, FaultMode::THROW_PROCESSING);

    const GBatchOutcome outcome = f.workOn(batch, GSubmissionPolicy::population());

    CHECK(countProcessed(batch) == 1);
    checkErrorsReported(outcome, {0, 1, 2, 3, 4, 5, 6, 8, 9});
}

/******************************************************************************/
// The contract must also hold for the one local consumer in its single-threaded (serial)
// configuration -- one worker thread == serial execution. The multi-threaded case is exercised by the
// LocalFixture tests above.

TEST_CASE(
    "courtier: the local consumer honours the outcome contract when single-threaded",
    "[courtier][policy][consumers]"
) {
    LocalFixtureT<GStdThreadConsumerT<GFaultyContainer>> f(1);

    SECTION("clean batch") {
        auto batch = makeBatch(8);
        CHECK_FALSE(f.workOn(batch, GSubmissionPolicy::allValues()).anyUnresolved());
        CHECK(countProcessed(batch) == 8);
    }

    SECTION("throwing slots are reported") {
        auto batch = makeBatch(8, 0, {2, 5}, FaultMode::THROW_PROCESSING);
        checkErrorsReported(f.workOn(batch, GSubmissionPolicy::population()), {2, 5});
    }

    SECTION("a clean-error flag is reported") {
        auto batch = makeBatch(8, 0, {1, 6}, FaultMode::FLAG_ERROR);
        checkErrorsReported(f.workOn(batch, GSubmissionPolicy::population()), {1, 6});
    }
}

/******************************************************************************/

TEST_CASE(
    "courtier: a policy asking for what is not handled yet is refused and changes nothing",
    "[courtier][policy]"
) {
    LocalFixture f;
    auto batch = makeBatch(3);

    SECTION("giving an item up after its copies") {
        auto policy = GSubmissionPolicy::allValues();
        policy.on_copies_used_up = OnCopiesUsedUp::GIVE_UP;
        CHECK_THROWS_AS(f.workOn(batch, policy), Gem::Common::GException);
    }
    SECTION("a stated time after which an item is overdue") {
        auto policy = GSubmissionPolicy::allValues();
        policy.overdue_after = std::chrono::milliseconds(100);
        CHECK_THROWS_AS(f.workOn(batch, policy), Gem::Common::GException);
    }
    SECTION("a share outside ]0, 1]") {
        auto policy = GSubmissionPolicy::population();
        policy.min_returned_share = 0.;
        CHECK_THROWS_AS(f.workOn(batch, policy), Gem::Common::GException);
    }
    CHECK(countProcessed(batch) == 0);
}

/******************************************************************************/
// A work item whose type is a polymorphic base: clone_item_() must copy it through its own clone(),
// as a copy construction of the base would slice a derived item.
namespace {

/**
 * @brief A concrete, copy-constructible base item with a virtual clone() and a kind() that names
 * the dynamic type. Built to fail, its process_() throws.
 */
class GShapeItem : public GProcessingContainerT<GShapeItem, bool> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<GProcessingContainerT<GShapeItem, bool>>(
            ar,
            "GProcessingContainerT_ShapeItem",
            *this
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /**
     * @brief An item due for processing
     * @param fail Whether process_() is to throw
     */
    explicit GShapeItem(bool fail)
      : fail_(fail) {
        this->mark_as_due_for_processing();
    }
    /** @brief For deserialization only */
    GShapeItem() = default;
    GShapeItem(const GShapeItem &) = default;
    GShapeItem &operator=(const GShapeItem &) = default;
    GShapeItem(GShapeItem &&) noexcept = default;
    GShapeItem &operator=(GShapeItem &&) noexcept = default;
    ~GShapeItem() override = default;

    /** @brief A deep copy of this item, of its dynamic type @return The copy */
    [[nodiscard]] virtual std::unique_ptr<GShapeItem> clone() const {
        return std::make_unique<GShapeItem>(*this);
    }
    /** @brief The dynamic type of this item @return "base" */
    [[nodiscard]] virtual std::string kind() const {
        return "base";
    }

private:
    /** @brief Throws if the item was built to fail, registers a result otherwise */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) final {
        if(fail_) {
            throw std::runtime_error("ShapeItem: built to fail");
        }
        this->registerResult(0, true);
    }

    bool fail_ = false; ///< Whether process_() throws
};

/** @brief A derived item: its clone() keeps the dynamic type. */
class GRoundItem final : public GShapeItem {
public:
    using GShapeItem::GShapeItem;

    /** @brief A deep copy of this item, of its dynamic type @return The copy */
    [[nodiscard]] std::unique_ptr<GShapeItem> clone() const override {
        return std::make_unique<GRoundItem>(*this);
    }
    /** @brief The dynamic type of this item @return "round" */
    [[nodiscard]] std::string kind() const override {
        return "round";
    }
};

using shape_ptr = std::unique_ptr<GShapeItem>;

/** @brief Four round items, the last built to fail @return The batch */
std::vector<shape_ptr> roundBatch() {
    std::vector<shape_ptr> batch;
    batch.reserve(4);
    for(std::size_t i = 0; i < 4; ++i) {
        batch.push_back(std::make_unique<GRoundItem>(/*fail=*/i == 3));
    }
    return batch;
}

} // anonymous namespace

// Two short sections; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier: a work item with clone() is cloned through it and not copy-constructed",
    "[courtier][policy][clone]"
) {
    // The consumer's copy of an item (the one a networked consumer ships) seen from a test
    struct GCloneProbe : GBaseConsumerT<GShapeItem> {
        using GBaseConsumerT<GShapeItem>::clone_item_;
        void dispatch_(
            std::span<item_ptr> /* items */,
            const GSubmissionPolicy & /* policy */,
            std::span<GSlotReport> /* reports */
        ) override {
        }
    };
    GCloneProbe consumer;
    auto batch = roundBatch();

    SECTION("the copy has the dynamic type of its source") {
        const shape_ptr copy = consumer.clone_item_(batch[0]);
        REQUIRE(copy);
        CHECK(copy->kind() == "round");
        CHECK(dynamic_cast<const GRoundItem *>(copy.get()) != nullptr);
    }

    SECTION("a function that was set comes first") {
        consumer.setCloneFunction([](const shape_ptr &src) -> shape_ptr {
            return std::make_unique<GShapeItem>(*src);
        });
        const shape_ptr copy = consumer.clone_item_(batch[0]);
        REQUIRE(copy);
        CHECK(copy->kind() == "base");
    }
}

/******************************************************************************/
// The mark of a substitute is the submitter's; a new submission clears it.

TEST_CASE(
    "courtier: a slot marked as a substitute is one no longer once it is submitted again",
    "[courtier][policy][substitute]"
) {
    LocalFixture f;
    auto batch = makeBatch(4);
    markAsSubstitute(*batch[2], true);
    batch[2]->setSubstitutable(false);

    CHECK_FALSE(f.workOn(batch, GSubmissionPolicy::allValues()).anyUnresolved());

    CHECK(std::ranges::none_of(batch, [](const item_ptr &p) { return p->isSubstitute(); }));
    CHECK_FALSE(batch[2]->isSubstitutable()); // the submitter's mark stays until it is set again
}

namespace {

/**
 * @brief An item that fails its first @p failures evaluations and succeeds afterwards. A local
 * consumer evaluates it in place, so the count survives a failed evaluation.
 */
class GFlakyItem : public GProcessingContainerT<GFlakyItem, bool> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<GProcessingContainerT<GFlakyItem, bool>>(
            ar,
            "GProcessingContainerT_FlakyItem",
            *this
        );
        Gem::Common::archiveNamed(ar, "id_", id_);
        Gem::Common::archiveNamed(ar, "failures_left_", failures_left_);
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /**
     * @brief An item due for processing
     * @param id Identifies the item
     * @param failures How many of its evaluations are to fail
     */
    GFlakyItem(std::size_t id, std::size_t failures)
      : id_(id)
      , failures_left_(failures) {
        this->mark_as_due_for_processing();
    }
    /** @brief For deserialization only */
    GFlakyItem() = default;

    /** @brief @return The id given at construction */
    [[nodiscard]] std::size_t id() const {
        return id_;
    }

private:
    /** @brief Throws while failures are left, registers a result otherwise */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) final {
        if(failures_left_ > 0) {
            --failures_left_;
            throw std::runtime_error("FlakyItem: built to fail");
        }
        this->registerResult(0, true);
    }

    std::size_t id_ = 0;            ///< Identifies the item
    std::size_t failures_left_ = 0; ///< How many evaluations are still to fail
};

using flaky_ptr = std::unique_ptr<GFlakyItem>;

} // anonymous namespace

// Items checked slot by slot; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier: a failed item is evaluated again by the policy's retries in its own slot",
    "[courtier][policy][retry]"
) {
    const auto consumer = std::make_shared<GStdThreadConsumerT<GFlakyItem>>();
    std::vector<flaky_ptr> batch;
    batch.push_back(std::make_unique<GFlakyItem>(0, 0));
    batch.push_back(std::make_unique<GFlakyItem>(1, 1));   // fails once
    batch.push_back(std::make_unique<GFlakyItem>(2, 100)); // keeps failing
    batch.push_back(std::make_unique<GFlakyItem>(3, 0));
    const GFlakyItem *const kept = batch[1].get();

    auto policy = GSubmissionPolicy::allValues();
    policy.max_failed_retries = 1;
    const GBatchOutcome outcome =
        consumer->processBatch(std::span<flaky_ptr>(batch.data(), batch.size()), policy);

    // The item that failed once was evaluated again: the same object, its own result.
    REQUIRE(batch[1].get() == kept);
    CHECK(batch[1]->is_processed());
    CHECK(outcome.slots[1].state == SlotState::EVALUATED);

    // The one that keeps failing is reported with both of its attempts
    CHECK(outcome.slots[2].state == SlotState::ERROR_REPORTED);
    CHECK(outcome.slots[2].attempts.size() == 2);
    CHECK(batch[2]->has_errors());
    CHECK(batch[2]->id() == 2);
    CHECK(outcome.slots[0].state == SlotState::EVALUATED);
    CHECK(outcome.slots[3].state == SlotState::EVALUATED);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier: a batch of which nothing could be evaluated is evaluated once more",
    "[courtier][policy][retry]"
) {
    // Guards against a fault of a whole batch (a backend call that failed once) ending the
    // submitter's run although a second round would have succeeded.
    const auto consumer = std::make_shared<GStdThreadConsumerT<GFlakyItem>>();

    SECTION("a batch that failed once is evaluated in its second round") {
        std::vector<flaky_ptr> batch;
        batch.reserve(4);
        for(std::size_t i = 0; i < 4; ++i) {
            batch.push_back(std::make_unique<GFlakyItem>(i, 1));
        }
        const GBatchOutcome outcome = consumer->processBatch(
            std::span<flaky_ptr>(batch.data(), batch.size()),
            GSubmissionPolicy::population()
        );
        CHECK_FALSE(outcome.anyUnresolved());
        CHECK(std::ranges::all_of(batch, [](const flaky_ptr &p) { return p->is_processed(); }));
    }

    SECTION("a batch that keeps failing is reported after the one further round") {
        std::vector<flaky_ptr> batch;
        batch.reserve(3);
        for(std::size_t i = 0; i < 3; ++i) {
            batch.push_back(std::make_unique<GFlakyItem>(i, 100));
        }
        const GBatchOutcome outcome = consumer->processBatch(
            std::span<flaky_ptr>(batch.data(), batch.size()),
            GSubmissionPolicy::population()
        );
        REQUIRE(outcome.count(SlotState::ERROR_REPORTED) == 3);
        for(const auto &slot : outcome.slots) {
            CHECK(slot.attempts.size() == 2);
        }
    }
}

namespace {

/**
 * @brief An item that counts its evaluations. A local consumer evaluates it in place, so the
 * count is the number of times a consumer processed this very object.
 */
class GCountingItem : public GProcessingContainerT<GCountingItem, bool> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<GProcessingContainerT<GCountingItem, bool>>(
            ar,
            "GProcessingContainerT_CountingItem",
            *this
        );
        Gem::Common::archiveNamed(ar, "evaluations_", evaluations_);
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief A new item, due for processing by construction */
    GCountingItem() = default;

    /** @brief @return How often a consumer processed this item */
    [[nodiscard]] std::size_t evaluations() const {
        return evaluations_;
    }

private:
    /** @brief Counts the evaluation and registers a result */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) final {
        ++evaluations_;
        this->registerResult(0, true);
    }

    std::size_t evaluations_ = 0; ///< How often the item was processed
};

using counting_ptr = std::unique_ptr<GCountingItem>;

std::vector<counting_ptr> makeCountingBatch(std::size_t n) {
    std::vector<counting_ptr> v;
    v.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        v.push_back(std::make_unique<GCountingItem>());
    }
    return v;
}

void submitCounting(GBaseConsumerT<GCountingItem> &consumer, std::vector<counting_ptr> &batch) {
    static_cast<void>(consumer.processBatch(
        std::span<counting_ptr>(batch.data(), batch.size()),
        GSubmissionPolicy::allValues()
    ));
}

} // anonymous namespace

// Items checked slot by slot; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier: a batch evaluates only the items that are due and leaves processed ones as they are",
    "[courtier][policy][due]"
) {
    // Guards against every slot of a submitted range being evaluated, changed or not.
    GStdThreadConsumerT<GCountingItem> consumer;
    auto batch = makeCountingBatch(6);
    CHECK(std::ranges::all_of(batch, [](const counting_ptr &p) {
        return p->is_due_for_processing(); // a new item is due
    }));

    submitCounting(consumer, batch);
    for(const auto &item : batch) {
        CHECK(item->is_processed());
        CHECK(item->evaluations() == 1);
    }

    // Only the items marked due again are evaluated again; the others keep their result.
    batch[1]->mark_as_due_for_processing();
    batch[4]->mark_as_due_for_processing();
    const std::vector<const GCountingItem *> addresses = {batch[0].get(), batch[2].get()};
    submitCounting(consumer, batch);
    for(std::size_t i = 0; i < batch.size(); ++i) {
        CHECK(batch[i]->is_processed());
        CHECK(batch[i]->evaluations() == ((i == 1 || i == 4) ? 2U : 1U));
        CHECK_FALSE(batch[i]->isSubstitute());
    }
    CHECK(batch[0].get() == addresses[0]);
    CHECK(batch[2].get() == addresses[1]);

    // A batch with nothing due evaluates nothing.
    submitCounting(consumer, batch);
    CHECK(batch[0]->evaluations() == 1);
    CHECK(batch[1]->evaluations() == 2);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier: a batch with an item that is neither due nor processed is refused untouched",
    "[courtier][policy][due]"
) {
    GStdThreadConsumerT<GCountingItem> consumer;
    auto batch = makeCountingBatch(3);
    batch[1]->mark_as_ignorable(); // taken out of processing: no result, not due

    CHECK_THROWS_AS(submitCounting(consumer, batch), Gem::Common::GException);
    CHECK(batch[0]->is_due_for_processing());
    CHECK(batch[1]->is_unprocessed());
    CHECK(batch[2]->is_due_for_processing());
    CHECK(std::ranges::all_of(batch, [](const counting_ptr &p) { return p->evaluations() == 0; }));

    // Marked due, the item is accepted again
    batch[1]->mark_as_due_for_processing();
    submitCounting(consumer, batch);
    CHECK(std::ranges::all_of(batch, [](const counting_ptr &p) { return p->evaluations() == 1; }));
}
