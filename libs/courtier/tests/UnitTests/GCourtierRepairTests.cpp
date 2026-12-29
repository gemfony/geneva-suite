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
 * Tests of the repair callable of processBatch(): what a submitter may do with the slots that have
 * no result, how the rounds are bounded, and what an outstanding item's late return comes to once
 * its slot was repaired. A red means that a repair is not carried out as the submitter asked, that
 * a batch evaluates without end, or that a result is lost or counts twice.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <numeric>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GSimNetTestSupport.hpp"
#include "common/GExceptions.hpp"
#include "common/testing/GTestSupport.hpp" // eventually()
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GSlotOutcome.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"

using namespace std::chrono_literals;
using Catch::Matchers::ContainsSubstring;
using Gem::Common::Testing::eventually;
using Gem::Courtier::countProcessed;
using Gem::Courtier::FaultMode;
using Gem::Courtier::GBatchOutcome;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::GStdThreadConsumerT;
using Gem::Courtier::GSubmissionPolicy;
using Gem::Courtier::makeBatch;
using Gem::Courtier::SlotState;
using Gem::Courtier::Tests::checkoutWithin;
using Gem::Courtier::Tests::GSimNetConsumer;
using Gem::Courtier::Tests::GStopAtEndT;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;
using items_type = std::span<item_ptr>;

/** @brief @param id The number of the item @return A new item that evaluates without an error */
item_ptr goodItem(std::size_t id) {
    return std::make_unique<GFaultyContainer>(id, FaultMode::NONE);
}

/** @brief @param id The number of the item @return A new item whose evaluation throws */
item_ptr badItem(std::size_t id) {
    return std::make_unique<GFaultyContainer>(id, FaultMode::THROW_PROCESSING);
}

/** @brief A consumer that notes for each item it evaluates whether its content may change */
class GDemandWatcher : public Gem::Courtier::GBaseConsumerT<GFaultyContainer> {
public:
    std::vector<bool> may_change; ///< One entry per item evaluated

private:
    void dispatch_(
        items_type items,
        const GSubmissionPolicy & /* policy */,
        std::span<Gem::Courtier::GSlotReport> /* reports */
    ) override {
        for(const item_ptr &item : items) {
            if(not item->is_due_for_processing()) {
                continue;
            }
            may_change.push_back(contentMayChange(*item));
            try {
                item->process();
            }
            catch(const Gem::Courtier::GProcessingException &) {
                CHECK(item->has_errors()); // recorded on the item
            }
        }
    }
};

} // namespace

/******************************************************************************/

TEST_CASE("courtier(repair): a batch without errors needs no repair", "[courtier][repair]") {
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto batch = makeBatch(4);
    std::size_t n_calls = 0;
    const GBatchOutcome outcome = consumer.processBatch(
        items_type(batch),
        GSubmissionPolicy::allValues(),
        [&](items_type, const GBatchOutcome &, bool) { ++n_calls; }
    );
    CHECK(n_calls == 0);
    CHECK(outcome.count(SlotState::EVALUATED) == 4);
}

// Slots checked one by one; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier(repair): a slot is left or filled or evaluated again as the submitter decides",
    "[courtier][repair]"
) {
    // Slots 1, 2 and 3 fail: 1 is left, 2 is filled with a copy of an evaluated item, 3 is replaced
    // by an item that evaluates. Slot 1 is offered again after the round, and nothing else is.
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto batch = makeBatch(5, 0, {1, 2, 3}, FaultMode::THROW_PROCESSING);
    std::vector<std::vector<std::size_t>> open;
    const GBatchOutcome outcome = consumer.processBatch(
        items_type(batch),
        GSubmissionPolicy::allValues(),
        [&](items_type items, const GBatchOutcome &so_far, bool more_rounds) {
            auto &now = open.emplace_back();
            for(std::size_t k = 0; k < items.size(); ++k) {
                if(so_far.slots[k].unresolved()) {
                    now.push_back(k);
                }
            }
            if(open.size() == 1) {
                CHECK(more_rounds);
                items[2] = std::make_unique<GFaultyContainer>(*items[0]);
                items[3] = goodItem(33);
            }
        }
    );
    CHECK(open == std::vector<std::vector<std::size_t>>{{1, 2, 3}, {1}});

    CHECK(outcome.anyUnresolved());
    CHECK(outcome.slots[0].state == SlotState::EVALUATED);
    CHECK(outcome.slots[1].unresolved());
    CHECK(outcome.slots[1].state == SlotState::ERROR_REPORTED);
    CHECK(batch[1]->has_errors());

    CHECK_FALSE(outcome.slots[2].unresolved());
    CHECK(outcome.slots[2].filled);
    CHECK(outcome.slots[2].state == SlotState::ERROR_REPORTED); // how its evaluation ended
    CHECK(outcome.slots[2].withoutResult());
    CHECK(batch[2]->get_stored_number() == 0);

    CHECK(outcome.slots[3].state == SlotState::EVALUATED);
    CHECK_FALSE(outcome.slots[3].filled);
    CHECK(outcome.slots[3].attempts.size() == 1); // of the item it replaced
    CHECK(batch[3]->get_stored_number() == 33);
    CHECK(batch[3]->is_processed());

    // The words name every slot whose evaluation came to nothing, the filled one as well
    CHECK_THAT(outcome.describe(), ContainsSubstring("Slot 1:") && ContainsSubstring("Slot 2:"));
    CHECK_THAT(outcome.describe(), not ContainsSubstring("Slot 3:"));
}

TEST_CASE("courtier(repair): the rounds of a repair are bounded", "[courtier][repair]") {
    // Every replacement fails as well. Guards against a batch that evaluates without end. In the
    // last call an item marked due is not evaluated: it leaves processing, its slot has no result.
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto batch = makeBatch(3, 0, {1}, FaultMode::THROW_PROCESSING);
    auto policy = GSubmissionPolicy::allValues();
    policy.max_repair_rounds = 2;
    std::vector<bool> more;
    const GBatchOutcome outcome = consumer.processBatch(
        items_type(batch),
        policy,
        [&](items_type items, const GBatchOutcome &, bool more_rounds) {
            more.push_back(more_rounds);
            items[1] = badItem(1);
        }
    );
    CHECK(more == std::vector<bool>{true, true, false});
    CHECK(outcome.slots[1].unresolved());
    CHECK(outcome.slots[1].attempts.size() == 3); // the first item and two replacements
    CHECK(batch[1]->is_unprocessed());
}

TEST_CASE("courtier(repair): a repair keeps to its contract", "[courtier][repair]") {
    // Guards against a slot without an item, and against a result the submitter had already
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto batch = makeBatch(3, 0, {1}, FaultMode::THROW_PROCESSING);
    const auto submit = [&](auto repair) {
        consumer.processBatch(
            items_type(batch),
            GSubmissionPolicy::allValues(),
            [&](items_type items, const GBatchOutcome &, bool) { repair(items); }
        );
    };
    CHECK_THROWS_WITH(
        submit([](items_type items) { items[1].reset(); }),
        ContainsSubstring("emptied slot 1")
    );
    batch = makeBatch(3, 0, {1}, FaultMode::THROW_PROCESSING);
    CHECK_THROWS_WITH(
        submit([](items_type items) { items[2]->mark_as_due_for_processing(); }),
        ContainsSubstring("took the result from slot 2")
    );
}

TEST_CASE(
    "courtier(repair): each item has the retries of the policy before it is repaired",
    "[courtier][repair]"
) {
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto batch = makeBatch(2, 0, {1}, FaultMode::THROW_PROCESSING);
    auto policy = GSubmissionPolicy::allValues();
    policy.max_failed_retries = 1;
    policy.max_repair_rounds = 1;
    std::vector<std::size_t> attempts;
    const GBatchOutcome outcome = consumer.processBatch(
        items_type(batch),
        policy,
        [&](items_type items, const GBatchOutcome &so_far, bool) {
            attempts.push_back(so_far.slots[1].attempts.size());
            items[1] = badItem(1);
        }
    );
    CHECK(attempts == std::vector<std::size_t>{2, 4});
    CHECK(outcome.slots[1].attempts.size() == 4);
}

TEST_CASE("courtier(repair): nothing is evaluated after the wait end", "[courtier][repair]") {
    // The repair is asked once more, so that it can fill the slots, and told that nothing follows
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto policy = GSubmissionPolicy::allValues();
    policy.wait_end.deadline = std::chrono::steady_clock::now(); // already passed
    auto batch = makeBatch(2);
    std::vector<bool> more;
    const GBatchOutcome outcome = consumer.processBatch(
        items_type(batch),
        policy,
        [&](items_type items, const GBatchOutcome &so_far, bool more_rounds) {
            more.push_back(more_rounds);
            CHECK(so_far.wait_ended);
            items[0] = goodItem(0);
        }
    );
    CHECK(more == std::vector<bool>{false});
    CHECK(outcome.wait_ended);
    CHECK(outcome.count(SlotState::OUTSTANDING) == 2);
    CHECK(countProcessed(batch) == 0);
}

TEST_CASE(
    "courtier(repair): a replacement carries the submission's demand on its content",
    "[courtier][repair]"
) {
    GDemandWatcher consumer;
    auto policy = GSubmissionPolicy::allValues();
    policy.content_may_change = false;
    auto batch = makeBatch(2, 0, {1}, FaultMode::THROW_PROCESSING);
    item_ptr taken_out;
    consumer.processBatch(
        items_type(batch),
        policy,
        [&](items_type items, const GBatchOutcome &, bool) {
            taken_out = std::exchange(items[1], goodItem(1));
        }
    );
    CHECK(consumer.may_change == std::vector<bool>{false, false, false});
    CHECK(contentMayChange(*batch[0]));
    CHECK(contentMayChange(*batch[1]));
    REQUIRE(taken_out);
    CHECK(contentMayChange(*taken_out));
}

TEST_CASE("courtier(repair): a slot with nothing to evaluate says so", "[courtier][repair]") {
    // An item evaluated earlier is told from one this submission evaluated
    GStdThreadConsumerT<GFaultyContainer> consumer;
    auto batch = makeBatch(3);
    consumer.processBatch(items_type(batch), GSubmissionPolicy::allValues());
    batch[1] = goodItem(1);
    batch[2].reset();
    const GBatchOutcome outcome =
        consumer.processBatch(items_type(batch), GSubmissionPolicy::allValues());
    CHECK(outcome.slots[0].state == SlotState::NOT_DUE);
    CHECK(outcome.slots[1].state == SlotState::EVALUATED);
    CHECK(outcome.slots[2].state == SlotState::NOT_DUE);
    CHECK_FALSE(outcome.anyUnresolved());
}

/******************************************************************************/
// The networked consumer, whose items may stay outstanding

namespace {

/**
 * @brief Submits a batch of three whose slot 2 stays outstanding while the others return, so that
 * the batch closes without it, and has @p repair called for it. The others return after @p took: an
 * item is overdue after three times that.
 * @return The item the slow client holds, as handed out
 */
template <typename repair_type>
item_ptr closeWithoutSlot2(
    GSimNetConsumer &consumer,
    std::vector<item_ptr> &batch,
    std::jthread &submitter,
    std::atomic<bool> &done,
    GBatchOutcome &outcome,
    std::chrono::milliseconds took,
    repair_type repair
) {
    auto policy = GSubmissionPolicy::population();
    policy.min_evaluated_share = 0.6;
    submitter = std::jthread([&, policy, repair] {
        outcome = consumer.processBatch(items_type(batch), policy, repair);
        done.store(true);
    });
    item_ptr slow;
    std::vector<item_ptr> others;
    for(std::size_t i = 0; i < 3; ++i) {
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        if(p->get_stored_number() == 2) {
            slow = std::move(p);
        }
        else {
            others.push_back(std::move(p));
        }
    }
    std::this_thread::sleep_for(took); // the return times, which the limit is a multiple of
    for(auto &p : others) {
        p->process();
        consumer.checkin(std::move(p));
    }
    return slow;
}

} // namespace

// One scenario in steps; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier(repair): the item a repair replaced comes back once as a late return",
    "[courtier][repair][latereturn]"
) {
    // The slot is redrawn in place. The original's result comes while the slot waits for its new item:
    // it is not taken for that item's, and it is not lost.
    GSimNetConsumer consumer;
    consumer.applyNetworkedConfig(
        Gem::Courtier::GNetworkedConsumerConfig{.late_return_capacity_factor = 2}
    );
    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    GBatchOutcome outcome;
    std::jthread submitter;
    const GStopAtEndT stop_at_end(consumer);
    item_ptr slow = closeWithoutSlot2(
        consumer,
        batch,
        submitter,
        done,
        outcome,
        300ms, // the redrawn item, which returns at once here, is not to be overdue on a busy host
        [](items_type items, const GBatchOutcome &, bool) {
            const GFaultyContainer drawn(22, FaultMode::NONE);
            *items[2] = drawn;
            items[2]->mark_as_due_for_processing();
        }
    );
    auto redrawn = checkoutWithin(consumer);
    REQUIRE(redrawn);
    CHECK(redrawn->get_stored_number() == 22);
    slow->process();
    consumer.checkin(std::move(slow)); // late, while the slot waits for its new item
    CHECK_FALSE(done.load());
    redrawn->process();
    consumer.checkin(std::move(redrawn));
    REQUIRE(eventually([&] { return done.load(); }));
    submitter.join();

    CHECK(outcome.count(SlotState::EVALUATED) == 3);
    CHECK(batch[2]->get_stored_number() == 22);
    const auto late = consumer.getLateReturns({0, 0});
    REQUIRE(late.size() == 1);
    CHECK(late[0]->get_stored_number() == 2);
    CHECK(late[0]->is_processed());
    CHECK(consumer.lateReturnDroppedCount() == 0);
}

TEST_CASE(
    "courtier(repair): a redrawn item that hangs does not hold a batch that may close early",
    "[courtier][repair][giveup]"
) {
    // The share of the batch is back when the repair begins, and a round of one item would need that
    // one: without a bound a hanging client would hold the batch for ever
    GSimNetConsumer consumer;
    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    GBatchOutcome outcome;
    std::jthread submitter;
    const GStopAtEndT stop_at_end(consumer);
    std::vector<bool> more; // read after the submitter has ended
    const item_ptr slow = closeWithoutSlot2(
        consumer,
        batch,
        submitter,
        done,
        outcome,
        20ms,
        [&more](items_type items, const GBatchOutcome &, bool more_rounds) {
            more.push_back(more_rounds);
            if(more.size() == 1) {
                items[2] = goodItem(22);
            }
        }
    );
    const auto hanging = checkoutWithin(consumer);
    REQUIRE(hanging);
    CHECK(hanging->get_stored_number() == 22);
    REQUIRE(eventually([&] { return done.load(); }, 10s));
    submitter.join();
    CHECK(more == std::vector<bool>{true, true}); // the second one left the slot
    CHECK(outcome.slots[2].state == SlotState::GIVEN_UP);
    CHECK(outcome.slots[2].unresolved());
}

namespace {

/**
 * @brief Submits ten items under population(), of which the first @p n_errors report an error; the first
 * item handed out in the round after the first hangs. Checks that the batch returns all the same.
 * @param n_errors How many fail @param retries The policy's max_failed_retries
 * @param more Receives what each call of the repair was told; its first call replaces one item
 * unless there are retries
 * @return The outcome
 */
GBatchOutcome
hangInTheSecondRound(std::size_t n_errors, std::size_t retries, std::vector<bool> &more) {
    GSimNetConsumer consumer;
    std::vector<std::size_t> faulty(n_errors);
    std::ranges::iota(faulty, 0UZ);
    auto batch = makeBatch(10, 0, faulty, FaultMode::THROW_PROCESSING);
    auto policy = GSubmissionPolicy::population();
    policy.max_failed_retries = retries;
    std::atomic<bool> done{false};
    GBatchOutcome outcome;
    std::jthread submitter([&] {
        outcome = consumer.processBatch(
            items_type(batch),
            policy,
            [&more, retries](items_type items, const GBatchOutcome &, bool more_rounds) {
                more.push_back(more_rounds);
                if(more.size() == 1 && more_rounds && retries == 0) {
                    items[0] = goodItem(100);
                }
            }
        );
        done.store(true);
    });
    const GStopAtEndT stop_at_end(consumer);
    for(std::size_t i = 0; i < 10; ++i) {
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        std::this_thread::sleep_for(5ms);
        try {
            p->process();
        }
        catch(const Gem::Courtier::GProcessingException &) {
            CHECK(p->has_errors()); // recorded on the item, which goes back
        }
        consumer.checkin(std::move(p));
    }
    const item_ptr hangs = n_errors < 10 ? checkoutWithin(consumer) : nullptr;
    CHECK((n_errors == 10 || hangs));
    CHECK(eventually([&] { return done.load(); }, 10s));
    consumer.requestStop(); // a batch that still waits ends, so that the test does
    submitter.join();
    return outcome;
}

} // namespace

TEST_CASE(
    "courtier(repair): a round after the first always has a limit when a batch may close early",
    "[courtier][repair][giveup]"
) {
    // Guards against a hanging client that holds a batch for ever because the first round gave no
    // estimate of the return times (most of it reported errors), or because the round is a retry
    std::vector<bool> more;
    SECTION("a redrawn item, after a round with too few results for an estimate") {
        const GBatchOutcome outcome = hangInTheSecondRound(6, 0, more);
        CHECK(outcome.slots[0].state == SlotState::GIVEN_UP);
        CHECK(outcome.count(SlotState::ERROR_REPORTED) == 5);
        CHECK(more == std::vector<bool>{true, true});
    }
    SECTION("a retried item") {
        const GBatchOutcome outcome = hangInTheSecondRound(1, 1, more);
        CHECK(outcome.slots[0].state == SlotState::GIVEN_UP);
        CHECK(outcome.slots[0].attempts.size() == 1);
        CHECK(more == std::vector<bool>{true});
    }
    SECTION("no return time at all: no further round") {
        const GBatchOutcome outcome = hangInTheSecondRound(10, 1, more);
        CHECK(outcome.count(SlotState::ERROR_REPORTED) == 10);
        CHECK(outcome.slots[0].attempts.size() == 1); // not retried
        CHECK(more == std::vector<bool>{false});
    }
}
