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
 * Tests of the courtier time limits -- the return times measured per submitter, the copies of an
 * overdue item and the wait once they are used up, the early close of a population batch -- and of
 * the explicit put-back and the late-return buffer. The networked timeout logic lives in
 * GNetworkedConsumerT independently of any actual socket, so it is exercised here deterministically
 * by a test subclass acting as a simulated transport: a driver thread (or the test itself) plays the
 * role of clients (checkout / process / checkin), and can ABANDON an item (never check it back in,
 * = a client that hangs mid-evaluation) or explicitly REQUEUE one (= a websocket session-death
 * put-back). In both cases every item must still come back, via a copy / the put-back.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GSimNetTestSupport.hpp"
#include "common/GCommonHelperFunctions.hpp" // touchTime()
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSettings.hpp"
#include "common/GStopRequest.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp" // eventually()
#include "courtier/GReturnTimes.hpp"
#include "courtier/GServerSessionLogic.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GNetworkedConsumerT.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"

using Catch::Matchers::ContainsSubstring;
using Gem::Courtier::FaultMode;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::makeBatch;
namespace Courtier = Gem::Courtier;
using namespace std::chrono_literals;
using Gem::Common::Testing::eventually;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;
using Gem::Courtier::Tests::checkoutWithin;
using Gem::Courtier::Tests::driveUntil;
using Gem::Courtier::Tests::GSimNetConsumer;
using Gem::Courtier::Tests::GStopAtEndT;

/** @brief How the driver mistreats a chosen item the first time it sees it. */
enum class Misbehave {
    ABANDON,
    REQUEUE_IT
};

/**
 * @brief Runs a fresh n-item batch fully to completion on @p consumer (every slot processed and
 * checked in), as a batch of the anonymous submitter that keeps late returns. Used to let batches
 * of a submitter pass while its late returns are held.
 */
void runFullBatch(GSimNetConsumer &consumer, std::size_t n) {
    auto batch = makeBatch(n);
    std::atomic<bool> finished{false};
    std::jthread worker([&] {
        auto policy = Courtier::waitForAll();
        policy.keep_late_returns = true; // a batch of a submitter that keeps late returns
        consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
        finished.store(true);
    });
    const bool returned = driveUntil(consumer, finished, [&](item_ptr p) {
        p->process();
        consumer.checkin(std::move(p));
    });
    worker.join();
    CHECK(returned);
}

/**
 * Runs @p batch through a GSimNetConsumer with a driver thread that processes items, but the FIRST
 * time it sees an item selected by @p victim it abandons or requeues it (per @p mode) -- simulating
 * a client that hangs (its item is overdue and a copy goes out) or a session-death put-back. A
 * first batch gives the submitter its return times, so that an abandoned item has a limit. Returns
 * once every slot is resolved, or (a lost item) fails the case after a bound.
 * @return How many copies went out
 */
template <typename victim_pred_type>
std::uint64_t
runWithMisbehaviour(std::vector<item_ptr> &batch, Misbehave mode, victim_pred_type victim) {
    GSimNetConsumer consumer;
    runFullBatch(consumer, 4);

    std::atomic<bool> finished{false};
    std::jthread worker([&] {
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
        finished.store(true);
    });

    std::set<std::size_t> mistreated_once;
    const bool returned = driveUntil(consumer, finished, [&](item_ptr p) {
        const std::size_t id = p->get_stored_number();
        if(victim(id) && mistreated_once.insert(id).second) {
            if(mode == Misbehave::REQUEUE_IT) {
                // an immediate put-back, as the death of a websocket session makes it
                consumer.requeue(p->correlationId());
            }
            // mode == ABANDON: simply drop it -- never check it in; a copy must recover it
            return;
        }
        p->process();
        consumer.checkin(std::move(p));
    });
    worker.join();
    CHECK(returned);
    return consumer.copyCount();
}

/// The submitter of a policy that names none
constexpr Courtier::SUBMISSION_UUID_TYPE ANONYMOUS{0, 0};

/**
 * @brief Has @p consumer keep the late returns of a submitter whose policy keeps them:
 * @p capacity_factor times its largest batch
 */
template <typename consumer_type>
void keepLateReturns(consumer_type &consumer, double capacity_factor) {
    consumer.applyNetworkedConfig(
        Courtier::GNetworkedConsumerConfig{.late_return_capacity_factor = capacity_factor}
    );
}

/**
 * @brief Delivers a single LATE return (a result whose batch is not currently active) to @p consumer.
 * With no batch active, any correlation id is "inactive", so this exercises the late-return path.
 */
void deliverLate(
    GSimNetConsumer &consumer,
    std::size_t stored,
    Courtier::CORRELATION_ID_TYPE corr
) {
    // The late-return path (checkin -> inactive batch_id -> buffer) does not inspect processing state,
    // so a bare item with the chosen correlation id is enough to exercise it.
    auto p = std::make_unique<GFaultyContainer>(stored, FaultMode::NONE);
    p->setCorrelationId(corr);
    consumer.checkin(std::move(p));
}

/**
 * @brief Delivers a single late PAYLOAD-ONLY return: a RESULT frame that names a slot by its
 * correlation id but carries no work item, so the consumer must apply it to the retained original.
 */
template <typename consumer_type>
void deliverLatePayloadOnly(consumer_type &consumer, Courtier::CORRELATION_ID_TYPE corr) {
    Courtier::GCommandContainerT<typename consumer_type::item_type> frame{
        Courtier::GFrameKind::RESULT
    };
    Courtier::GProcessingOutcome outcome;
    outcome.status = Courtier::ProcessingStatus::PROCESSED;
    outcome.correlation_id = corr;
    // No item exists here; the id names this process, as a checkout clone's would
    outcome.submission_uuid = {Courtier::Detail::lineageSalt(), 0};
    frame.setOutcome(outcome);
    frame.setLibraryPayload({}); // the library's own return payload (empty for the demo containers)
    consumer.checkin(std::move(frame));
}

/**
 * @brief Runs an n-item batch but ABANDONS the victim slots forever (never checks them in).
 * The batch therefore retires with those slots still MISSING, which -- with the late-return
 * buffer enabled -- makes the consumer retain a clone of each victim's original (keyed by its
 * correlation id) so a later return can be applied to it. The other slots are processed normally:
 * their returns give the submitter its return times, and the batch, whose policy lets it close with
 * every slot but the victims' back, closes once its limit has passed. The copy handed out
 * for each victim is kept, as a slow worker would keep it, and returned unprocessed in the order
 * of @p victims; checking it in later is a late return of a slot that had not returned when its
 * batch ended. In the first dispatch round the batch_id is 0, so a victim slot's correlation id
 * is simply its slot index. @p content_may_change is the submission's demand on its items.
 */
template <typename consumer_type>
std::vector<std::unique_ptr<typename consumer_type::item_type>> runAbandoningForever(
    consumer_type &consumer,
    std::vector<std::unique_ptr<typename consumer_type::item_type>> &batch,
    const std::vector<std::size_t> &victims,
    const Courtier::SUBMISSION_UUID_TYPE &submitter = {0, 0},
    bool content_may_change = true
) {
    using batch_item_ptr = std::unique_ptr<typename consumer_type::item_type>;
    std::vector<batch_item_ptr> slow(victims.size());
    std::atomic<bool> finished{false};
    std::jthread worker([&] {
        // The batch may close once every slot but the victims' is back
        auto policy = Courtier::GSubmissionPolicy::population();
        policy.min_evaluated_share =
            static_cast<double>(batch.size() - victims.size()) / static_cast<double>(batch.size());
        policy.submitter = submitter;
        policy.content_may_change = content_may_change;
        consumer.processBatch(std::span<batch_item_ptr>(batch.data(), batch.size()), policy);
        finished.store(true);
    });
    // Every item is handed out before any returns, so that the victims are out when the batch may
    // close; then the others come back
    std::vector<batch_item_ptr> others;
    for(std::size_t i = 0; i < batch.size(); ++i) {
        batch_item_ptr p = checkoutWithin(consumer);
        REQUIRE(p);
        const auto victim = std::ranges::find(victims, p->get_stored_number());
        if(victim != victims.end()) {
            // Never check it in -> stays unreturned -> retired outstanding -> retained
            slow[static_cast<std::size_t>(victim - victims.begin())] = std::move(p);
        }
        else {
            others.push_back(std::move(p));
        }
    }
    for(auto &p : others) {
        p->process();
        consumer.checkin(std::move(p));
    }
    worker.join();
    CHECK(finished.load());
    return slow;
}

/******************************************************************************/
// A work item whose late result can be made to fail on being applied to its retained original:
// GLateFaultItem's grafting of the retained state (a late result that carries its item) and its
// wire seam's applyReturn() (a payload-only late result) throw while armed.

/// As many applications of a returned result to a GLateFaultItem throw as this says
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<int> applications_to_fail{0};

/** @brief Uses up one armed application fault. @return Whether one was left */
bool consumeApplicationFault() {
    int left = applications_to_fail.load();
    while(left > 0 && not applications_to_fail.compare_exchange_weak(left, left - 1)) {
    }
    return left > 0;
}

/**
 * @brief A work item with an id whose result can be made to fail on being applied (see
 * applicationsToFail): the grafting of its retained state throws, and so does its wire seam's
 * applyReturn() (below).
 */
class GLateFaultItem final : public Courtier::GProcessingContainerT<GLateFaultItem, bool> {
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<Courtier::GProcessingContainerT<GLateFaultItem, bool>>(
            ar,
            "GProcessingContainerT_GLateFaultItem",
            *this
        );
        Gem::Common::archiveNamed(ar, "stored_number_", stored_number_);
    }

public:
    /** @brief An item with an id. @param stored_number Tells the items apart */
    explicit GLateFaultItem(std::size_t stored_number)
      : Courtier::GProcessingContainerT<GLateFaultItem, bool>(1)
      , stored_number_(stored_number) { /* nothing */
    }

    /** @brief @return The id of this item */
    [[nodiscard]] std::size_t get_stored_number() const {
        return stored_number_;
    }

private:
    /** @brief For loading only */
    GLateFaultItem()
      : Courtier::GProcessingContainerT<GLateFaultItem, bool>(1) { /* nothing */
    }
    /** @brief Nothing to compute */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) override { /* nothing */
    }
    /** @brief Throws while an application fault is armed */
    void graftRetainedStateFrom_([[maybe_unused]] const Courtier::GProcessable &original) override {
        if(consumeApplicationFault()) {
            throw std::runtime_error("this test makes the grafting of the retained state fail");
        }
    }

    std::size_t stored_number_ = 0; ///< Tells the items apart
};

} /* anonymous namespace */

namespace Gem::Courtier {
/**
 * @brief The wire seam of GLateFaultItem: the default one, except that applying a return throws
 * while an application fault is armed.
 */
template <>
struct GWireProtocolT<GLateFaultItem> {
    using payload_type = GNoLibraryPayload;
    static std::uint32_t workTag() {
        return 0;
    }
    static bool buildReturn(
        [[maybe_unused]] const GLateFaultItem &item,
        std::uint32_t &tag,
        [[maybe_unused]] payload_type &payload
    ) {
        tag = 0;
        return true;
    }
    static void applyReturn(
        GLateFaultItem &slot,
        [[maybe_unused]] std::uint32_t tag,
        [[maybe_unused]] const payload_type *payload,
        const GLateFaultItem *item
    ) {
        if(consumeApplicationFault()) {
            throw std::runtime_error("this test makes the application of a return fail");
        }
        if(item != nullptr) {
            slot.absorbResultsFrom(*item);
        }
    }
};
} /* namespace Gem::Courtier */

namespace {

/** @brief A networked consumer of GLateFaultItem with no real transport */
using GLateFaultConsumer = Gem::Courtier::Tests::GSimNetConsumerT<GLateFaultItem>;

/**
 * @brief Makes @p n GLateFaultItem work items with the ids 0 .. n-1.
 * @param n The number of items
 * @return The items
 */
std::vector<std::unique_ptr<GLateFaultItem>> makeLateFaultBatch(std::size_t n) {
    std::vector<std::unique_ptr<GLateFaultItem>> v;
    v.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        v.push_back(std::make_unique<GLateFaultItem>(i));
    }
    return v;
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "courtier(timeout): an overdue item goes out as a copy and is recovered",
    "[courtier][timeout]"
) {
    auto batch = makeBatch(40);
    const auto copies =
        runWithMisbehaviour(batch, Misbehave::ABANDON, [](std::size_t id) { return id % 4 == 0; });
    CHECK(countProcessed(batch) == 40); // every item came back despite the hanging clients
    CHECK(copies >= 10);                // each abandoned item went out again as a copy
}

TEST_CASE(
    "courtier(timeout): an explicit requeue (session-death put-back) loses nothing",
    "[courtier][timeout]"
) {
    auto batch = makeBatch(40);
    runWithMisbehaviour(batch, Misbehave::REQUEUE_IT, [](std::size_t id) { return id % 3 == 0; });
    CHECK(countProcessed(batch) == 40);
}

TEST_CASE(
    "courtier(timeout): every item abandoned once is still recovered",
    "[courtier][timeout]"
) {
    auto batch = makeBatch(24);
    runWithMisbehaviour(batch, Misbehave::ABANDON, [](std::size_t) { return true; });
    CHECK(countProcessed(batch) == 24);
}

namespace {

/**
 * @brief Submits @p batch to @p consumer by @p policy on a thread of its own
 * @param consumer The consumer @param batch The batch @param policy The policy
 * @param done Set when the batch returned @param outcome Receives its outcome
 * @return The thread
 */
std::jthread submitBatch(
    GSimNetConsumer &consumer,
    std::vector<item_ptr> &batch,
    const Courtier::GSubmissionPolicy &policy,
    std::atomic<bool> &done,
    Courtier::GBatchOutcome &outcome
) {
    return std::jthread([&consumer, &batch, policy, &done, &outcome] {
        outcome = consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
        done.store(true);
    });
}

/** @brief Evaluates @p p and checks it in at @p consumer */
void evaluateAndCheckIn(GSimNetConsumer &consumer, item_ptr p) {
    p->process();
    consumer.checkin(std::move(p));
}

/**
 * @brief Gives the submitter of @p policy return times of about @p took each: a batch of @p n
 * items, each held that long before its result comes back
 */
void seedReturnTimes(
    GSimNetConsumer &consumer,
    const Courtier::GSubmissionPolicy &policy,
    std::size_t n,
    std::chrono::milliseconds took
) {
    auto batch = makeBatch(n, 1000);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    std::vector<item_ptr> held;
    for(std::size_t i = 0; i < n; ++i) {
        held.push_back(checkoutWithin(consumer));
        REQUIRE(held.back());
    }
    std::this_thread::sleep_for(took);
    for(auto &p : held) {
        evaluateAndCheckIn(consumer, std::move(p));
    }
    submitter.join();
    REQUIRE(done.load());
}

} // namespace

TEST_CASE(
    "courtier(timeout): without return times there is no limit and no copy",
    "[courtier][timeout]"
) {
    // Guards against a limit before the submitter's first result: a slow first evaluation must
    // not be taken for a hanging one.
    GSimNetConsumer consumer;
    auto batch = makeBatch(1);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    const auto submitter =
        submitBatch(consumer, batch, Courtier::GSubmissionPolicy::allValues(), done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    auto held = checkoutWithin(consumer);
    REQUIRE(held);
    std::this_thread::sleep_for(300ms);
    CHECK_FALSE(done.load());
    CHECK(consumer.copyCount() == 0);
    CHECK(consumer.overdueCount() == 0);
    evaluateAndCheckIn(consumer, std::move(held));
    CHECK(eventually([&] { return done.load(); }));
    CHECK_FALSE(outcome.anyUnresolved());
}

// One scenario in steps; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier(timeout): an item that hangs goes out as copies one after another and is then "
    "waited for",
    "[courtier][timeout][copies]"
) {
    // An all-values batch: the overdue item goes out as one copy at a time, at most max_copies;
    // then the consumer waits, with a log line at intervals; the first result counts and a later
    // duplicate is dropped and counted.
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.max_copies = 2;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 3, 150ms); // the limit is about 300 ms

    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    const auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);

    // Two items come back, the third hangs: its hand-out and every copy are held
    std::vector<item_ptr> hanging;
    for(std::size_t i = 0; i < 3; ++i) {
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        if(p->get_stored_number() == 2) {
            hanging.push_back(std::move(p));
        }
        else {
            evaluateAndCheckIn(consumer, std::move(p));
        }
    }
    // The copies go out one after another: the second only when the first is overdue as well,
    // that is, a limit after the first copy went out
    const auto figures = consumer.returnTimes(policy.submitter);
    REQUIRE(figures.has_value());
    const auto limit = policy.overdue_factor * figures.value().longest;
    auto copy = checkoutWithin(consumer, 5s);
    const auto first_copy_at = std::chrono::steady_clock::now();
    REQUIRE(copy);
    CHECK(copy->get_stored_number() == 2);
    CHECK(consumer.copyCount() == 1);
    hanging.push_back(std::move(copy));
    copy = checkoutWithin(consumer, 5s);
    const auto second_copy_at = std::chrono::steady_clock::now();
    REQUIRE(copy);
    hanging.push_back(std::move(copy));
    CHECK(consumer.copyCount() == 2);
    // 90 %: the limit read here may differ from the consumer's by the returns of this batch
    CHECK(second_copy_at - first_copy_at >= 0.9 * limit);

    // The copies are used up: the consumer waits, and says so at intervals
    CHECK(eventually([&] { return consumer.waitLogCount() >= 2; }, 6s));
    CHECK_FALSE(done.load());
    CHECK_FALSE(static_cast<bool>(consumer.checkout())); // no further copy

    // The first result counts, a later one is a duplicate
    evaluateAndCheckIn(consumer, std::move(hanging[1]));
    REQUIRE(eventually([&] { return done.load(); }));
    CHECK_FALSE(outcome.anyUnresolved());
    const auto duplicates_before = consumer.droppedReturnCount() + consumer.lateDuplicateCount();
    const auto lost_before = consumer.lateReturnDroppedCount();
    evaluateAndCheckIn(consumer, std::move(hanging[2]));
    CHECK(consumer.droppedReturnCount() + consumer.lateDuplicateCount() > duplicates_before);
    CHECK(consumer.lateReturnDroppedCount() == lost_before); // a duplicate is no lost result
}

// One scenario in steps; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier(timeout): a population batch goes on only past its limit AND with its share back",
    "[courtier][timeout][close]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.min_evaluated_share = 0.5;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 4, 200ms); // the limit is about 400 ms

    SECTION("the share is back before the limit: the batch closes when the limit has passed") {
        auto batch = makeBatch(4);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        std::vector<item_ptr> held;
        for(std::size_t i = 0; i < 4; ++i) {
            auto p = checkoutWithin(consumer);
            REQUIRE(p);
            if(i < 2) {
                evaluateAndCheckIn(consumer, std::move(p));
            }
            else {
                held.push_back(std::move(p));
            }
        }
        std::this_thread::sleep_for(100ms);
        CHECK_FALSE(done.load()); // the share alone does not close it
        REQUIRE(eventually([&] { return done.load(); }, 5s));
        submitter.join();
        CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 2);
        CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 2);
    }

    SECTION("the limit has passed without the share: the batch waits for the share") {
        auto batch = makeBatch(4);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        std::vector<item_ptr> held;
        for(std::size_t i = 0; i < 4; ++i) {
            auto p = checkoutWithin(consumer);
            REQUIRE(p);
            if(i == 0) {
                evaluateAndCheckIn(consumer, std::move(p));
            }
            else {
                held.push_back(std::move(p));
            }
        }
        std::this_thread::sleep_for(900ms);
        CHECK_FALSE(done.load()); // the limit alone does not close it
        CHECK(consumer.waitLogCount() >= 1);
        evaluateAndCheckIn(consumer, std::move(held.front())); // now half of it is back
        REQUIRE(eventually([&] { return done.load(); }, 5s));
        submitter.join();
        CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 2);
    }

    // Guards against a population that closes with errors instead of values: an item that
    // reported an error is back, but it does not count towards the share.
    SECTION("only evaluated items count towards the share") {
        auto batch = makeBatch(4, 0, {0}, FaultMode::FLAG_ERROR);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        std::vector<item_ptr> held;
        for(std::size_t i = 0; i < 4; ++i) {
            auto p = checkoutWithin(consumer);
            REQUIRE(p);
            if(p->get_stored_number() == 0) {
                // It reports an error (its processing throws after it flagged the item)
                CHECK_THROWS(p->process());
                consumer.checkin(std::move(p));
            }
            else if(p->get_stored_number() == 1) {
                evaluateAndCheckIn(consumer, std::move(p));
            }
            else {
                held.push_back(std::move(p));
            }
        }
        std::this_thread::sleep_for(900ms);
        CHECK_FALSE(done.load()); // two are back, but only one is evaluated
        evaluateAndCheckIn(consumer, std::move(held.front()));
        REQUIRE(eventually([&] { return done.load(); }, 5s));
        submitter.join();
        CHECK(outcome.count(Courtier::SlotState::ERROR_REPORTED) == 1);
        CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 2);
        CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 1);
    }

    SECTION("a submitter without return times has no limit: the batch waits for all") {
        auto fresh = policy;
        fresh.submitter = {1, 2}; // no return times yet
        auto batch = makeBatch(4);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, fresh, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        std::vector<item_ptr> held;
        for(std::size_t i = 0; i < 4; ++i) {
            held.push_back(checkoutWithin(consumer));
            REQUIRE(held.back());
        }
        const auto logs_before = consumer.waitLogCount();
        std::this_thread::sleep_for(900ms);
        CHECK_FALSE(done.load());
        CHECK(consumer.waitLogCount() == logs_before); // no limit, so no wait for a share
        for(auto &p : held) {
            evaluateAndCheckIn(consumer, std::move(p));
        }
        REQUIRE(eventually([&] { return done.load(); }, 5s));
        submitter.join();
        CHECK_FALSE(outcome.anyUnresolved());
    }
}

namespace {

/**
 * @brief Plays @p n_clients clients that each take an item, hold it for @p took and return it,
 * until @p done; at most @p bound
 * @return Whether done came within the bound
 */
bool playClients(
    GSimNetConsumer &consumer,
    const std::atomic<bool> &done,
    std::size_t n_clients,
    std::chrono::milliseconds took,
    std::chrono::seconds bound = 30s
) {
    const auto give_up_at = std::chrono::steady_clock::now() + bound;
    while(not done.load() && std::chrono::steady_clock::now() < give_up_at) {
        std::vector<item_ptr> held;
        for(std::size_t c = 0; c < n_clients; ++c) {
            if(auto p = consumer.checkout()) {
                held.push_back(std::move(p));
            }
        }
        if(held.empty()) {
            std::this_thread::sleep_for(1ms);
            continue;
        }
        std::this_thread::sleep_for(took);
        for(auto &p : held) {
            evaluateAndCheckIn(consumer, std::move(p));
        }
    }
    return done.load();
}

} // namespace

// Guards against a population batch larger than the client pool closing before its last items
// have even been handed out: a limit counted from the batch's first hand-out closed such a batch
// every generation, and its last items were filled with copies.
TEST_CASE(
    "courtier(timeout): a population batch larger than the client pool comes back complete",
    "[courtier][timeout][close]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.min_evaluated_share = 0.5;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 2, 100ms); // the limit is about 200 ms
    for(int generation = 0; generation < 3; ++generation) {
        INFO("generation " << generation);
        auto batch = makeBatch(8);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        // Two clients, 100 ms each: four rounds, twice the limit
        const bool returned = playClients(consumer, done, 2, 100ms);
        if(not returned) {
            consumer.requestStop(); // releases the batch, so that the case ends
        }
        submitter.join();
        REQUIRE(returned);
        CHECK_FALSE(outcome.anyUnresolved());
    }
}

// Guards against a window that never learns slower evaluations: with copies, the return time of a
// copied item was not recorded, so the limit stayed at the old times and every item was copied for
// ever.
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity): one scenario of four batches; the count comes from the clients' loop and the assertion macros
TEST_CASE(
    "courtier(timeout): evaluations that get slower are learned and copying stops",
    "[courtier][timeout][copies]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.max_copies = 100;
    seedReturnTimes(consumer, policy, 2, 20ms); // the limit is about 60 ms
    std::vector<std::uint64_t> copies_per_batch;
    for(int batch_no = 0; batch_no < 4; ++batch_no) {
        auto batch = makeBatch(2);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        const auto before = consumer.copyCount();
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        {
            // Four clients at once, so that a copy goes out while its original is still held;
            // the evaluations now take 300 ms
            std::vector<std::jthread> clients;
            clients.reserve(4);
            for(int c = 0; c < 4; ++c) {
                clients.emplace_back([&consumer, &done] {
                    while(not done.load()) {
                        if(auto p = consumer.checkout()) {
                            std::this_thread::sleep_for(300ms);
                            evaluateAndCheckIn(consumer, std::move(p));
                        }
                        else {
                            std::this_thread::sleep_for(1ms);
                        }
                    }
                });
            }
            if(not eventually([&] { return done.load(); }, 30s)) {
                consumer.requestStop(); // releases the batch, so that the case ends
            }
        }
        submitter.join();
        REQUIRE(done.load());
        copies_per_batch.push_back(consumer.copyCount() - before);
    }
    INFO(
        "copies per batch: " << copies_per_batch[0] << ", " << copies_per_batch[1] << ", "
                             << copies_per_batch[2] << ", " << copies_per_batch[3]
    );
    CHECK(copies_per_batch[0] > 0);  // the old limit made copies
    CHECK(copies_per_batch[2] == 0); // the window has learned the slower times
    CHECK(copies_per_batch[3] == 0);
}

// The return time of an item counts from the hand-out that returned. Guards against a wait for a
// hanging client that is taken for a long evaluation: the next limit was three times that wait, so
// that every further hang tripled the wait for its copy.
TEST_CASE(
    "courtier(timeout): the return time counts from the hand-out that returned",
    "[courtier][timeout][estimate][copies]"
) {
    constexpr auto LIMIT = 500ms;
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.overdue_after = Gem::Common::GHmsDuration{LIMIT};
    auto batch = makeBatch(1);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    const auto next = [&consumer] {
        Courtier::GCheckoutResult<GFaultyContainer> handed_out;
        static_cast<void>(eventually(
            [&] {
                handed_out = consumer.checkoutOrPark([] { return true; });
                return handed_out.item != nullptr;
            },
            5s
        ));
        return handed_out;
    };
    auto original = next();
    REQUIRE(original.item);
    auto copy = next(); // once the original is overdue
    REQUIRE(copy.item);
    CHECK(original.checkout == 1);
    CHECK(copy.checkout == 2);
    original.item->process();
    copy.item->process();
    const auto longest = [&] {
        return consumer.returnTimes(policy.submitter)
            .value_or(Courtier::GReturnTimeFigures{})
            .longest;
    };

    SECTION("the copy returns: the wait for the hanging original is not learned") {
        consumer.checkin(std::move(copy.item), copy.checkout);
        CHECK(longest() > 0s);
        CHECK(longest() < LIMIT);
    }
    SECTION("the slow original returns: its whole time is learned") {
        consumer.checkin(std::move(original.item), original.checkout);
        CHECK(longest() >= LIMIT);
    }
    SECTION("it is not known which one returned: the first hand-out gives an upper bound") {
        consumer.checkin(std::move(copy.item));
        CHECK(longest() >= LIMIT);
    }
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 1);
}

/******************************************************************************/
// The client of an overdue item goes while the item's copy still waits for a client: nobody
// evaluates the item then, so it waits as one that is no copy, for as long as it takes. Guards
// against a grid point that is given up when its hanging client is killed and replaced.
TEST_CASE(
    "courtier(timeout): a pending copy whose original's session ends waits as a plain item",
    "[courtier][timeout][copies][giveup]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::grid();
    policy.overdue_after = Gem::Common::GHmsDuration{300ms};
    auto batch = makeBatch(1);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);

    GSimNetConsumer::CheckoutLease lease;
    lease.on_abandon = [&](Courtier::CORRELATION_ID_TYPE id, std::uint64_t checkout) {
        consumer.requeue(id, checkout);
    };
    Courtier::GCheckoutResult<GFaultyContainer> held;
    REQUIRE(eventually(
        [&] {
            held = consumer.checkoutOrPark([] { return true; }, &lease);
            return held.item != nullptr;
        },
        5s
    ));
    lease.add(held.item, held.checkout);
    REQUIRE(eventually([&] { return consumer.copyCount() == 1; }, 5s));
    lease.abandonAll(); // the session ends
    CHECK(consumer.requeuedCount() == 1);
    CHECK(consumer.copyCount() == 0); // the copy never went out: it is the put-back item now

    std::this_thread::sleep_for(900ms); // three limits without a client
    CHECK_FALSE(done.load());
    CHECK(consumer.givenUpCount() == 0);
    auto again = checkoutWithin(consumer); // a new client
    REQUIRE(again);
    CHECK_FALSE(static_cast<bool>(consumer.checkout())); // once, not as a copy as well
    evaluateAndCheckIn(consumer, std::move(again));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 1);
}

/******************************************************************************/
// A very large factor or time means "never". Guards against a limit beyond the range of the clock,
// which read as one that had passed: everything was copied, or given up, at once.
TEST_CASE(
    "courtier(timeout): a very large limit is never reached",
    "[courtier][timeout][estimate]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::grid();
    SECTION("overdue_factor") {
        policy.overdue_factor =
            GENERATE(1e11, 1e13, 1e300, std::numeric_limits<double>::infinity());
        seedReturnTimes(consumer, policy, 2, 50ms);
    }
    SECTION("overdue_after") {
        policy.overdue_after = Gem::Common::GHmsDuration{std::chrono::hours(3'000'000)};
    }
    auto batch = makeBatch(1);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    auto held = checkoutWithin(consumer);
    REQUIRE(held);
    std::this_thread::sleep_for(300ms); // the wait looks at the limits several times
    CHECK(consumer.overdueCount() == 0);
    CHECK(consumer.copyCount() == 0);
    CHECK_FALSE(done.load());
    evaluateAndCheckIn(consumer, std::move(held));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 1);
}

/******************************************************************************/
// A submitter whose run has ended is forgotten: its return times and late returns go, a late return
// for it is dropped and counted, and the consumer does not grow with every run.
TEST_CASE(
    "courtier(late): a finished submitter is forgotten and its late returns are dropped",
    "[courtier][latereturn][submitter]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 4);
    for(std::uint64_t run = 1; run <= 5; ++run) {
        const Courtier::SUBMISSION_UUID_TYPE submitter{run, run};
        auto batch = makeBatch(3, 100 * run);
        auto slow = runAbandoningForever(consumer, batch, /*victims*/ {100 * run + 2}, submitter);
        REQUIRE(slow[0]);
        CHECK(consumer.submitterCount() == 1);
        const auto dropped = consumer.lateReturnDroppedCount();
        consumer.forgetSubmitter(submitter);
        CHECK(consumer.submitterCount() == 0);
        CHECK_FALSE(consumer.returnTimes(submitter).has_value());
        slow[0]->process();
        consumer.checkin(std::move(slow[0])); // late, for a finished run
        CHECK(consumer.lateReturnBufferSize() == 0);
        CHECK(consumer.lateReturnDroppedCount() == dropped + 1);
    }
}

TEST_CASE(
    "courtier(timeout): the return times of a submitter are measured and readable",
    "[courtier][timeout]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    CHECK_FALSE(consumer.returnTimes(policy.submitter).has_value());
    seedReturnTimes(consumer, policy, 3, 50ms);
    const auto figures = consumer.returnTimes(policy.submitter);
    REQUIRE(figures.has_value());
    CHECK(figures.value().count == 3);
    CHECK(figures.value().longest >= 50ms);
    CHECK(figures.value().median <= figures.value().longest);
    policy.submitter = {7, 7};
    CHECK_FALSE(consumer.returnTimes(policy.submitter).has_value()); // per submitter
}

/******************************************************************************/
// Late-return buffer mechanism: a result that arrives after its batch finished/timed out is
// not silently dropped -- with the buffer enabled it is parked (bounded by a capacity), and every
// drop (disabled buffer, capacity overflow) is counted observably. Only the return of a
// slot that had not returned when its batch ended is parked, so these tests let a batch retire with
// slots abandoned by a slow worker (runAbandoningForever) and check in that worker's copies late.

TEST_CASE(
    "courtier(late): a late return for a finished batch is buffered and not silently dropped",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2);

    auto batch = makeBatch(3);
    auto slow = runAbandoningForever(consumer, batch, /*victims*/ {2});
    REQUIRE(slow[0]);
    slow[0]->process();
    consumer.checkin(std::move(slow[0])); // its batch has retired -> a late arrival

    CHECK(consumer.lateReturnBufferSize() == 1);   // held for a later getLateReturns() to reap
    CHECK(consumer.lateReturnDroppedCount() == 0); // nothing dropped
}

TEST_CASE(
    "courtier(late): getLateReturns() drains the buffer and transfers the items",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2);

    auto batch = makeBatch(4);
    auto slow = runAbandoningForever(consumer, batch, /*victims*/ {2, 1});
    REQUIRE(slow[0]);
    REQUIRE(slow[1]);
    for(auto &late : slow) {
        late->process();
        consumer.checkin(std::move(late));
    }
    REQUIRE(consumer.lateReturnBufferSize() == 2);

    auto reaped = consumer.getLateReturns(ANONYMOUS); // a submitter's reaper drains via this hook
    REQUIRE(reaped.size() == 2);
    CHECK(consumer.lateReturnBufferSize() == 0); // buffer emptied
    CHECK(reaped[0]->get_stored_number() == 2);  // FIFO / arrival order preserved
    CHECK(reaped[1]->get_stored_number() == 1);
    CHECK(consumer.getLateReturns(ANONYMOUS).empty()); // a second drain yields nothing
}

// A clone function may build a fresh item instead of copying the marks of the original. Guards against
// a client that then does not know the demand.
TEST_CASE(
    "courtier(checkout): the demand goes out with the copy a clone function makes",
    "[courtier][content]"
) {
    GSimNetConsumer consumer;
    consumer.setCloneFunction([](const item_ptr &src) {
        auto fresh = std::make_unique<GFaultyContainer>(src->get_stored_number(), FaultMode::NONE);
        fresh->setCorrelationId(src->correlationId());
        return fresh;
    });
    keepLateReturns(consumer, /*capacity_factor*/ 2);
    auto batch = makeBatch(3);
    auto const slow = runAbandoningForever(consumer, batch, /*victims*/ {2}, ANONYMOUS, false);
    REQUIRE(slow[0]);
    CHECK_FALSE(contentMayChange(*slow[0]));
}

// Guards against a late return that still carries the demand of the submission it belonged to: a later
// submitter that allows its items to change would find it refused.
TEST_CASE(
    "courtier(late): a late return is handed over without the demand of its submission",
    "[courtier][latereturn][content]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2);

    // The demand ends for the items of the batch, those that did not come back included; the copies
    // that are still out keep it
    auto batch = makeBatch(4);
    auto slow = runAbandoningForever(consumer, batch, /*victims*/ {2, 3}, ANONYMOUS, false);
    REQUIRE(slow[0]);
    CHECK_FALSE(contentMayChange(*slow[0]));
    for(auto const &item : batch) {
        CHECK(contentMayChange(*item));
    }

    // One returns whole, of the other only the outcome, which is applied to the retained original
    auto const second = slow[1]->correlationId();
    slow[0]->process();
    consumer.checkin(std::move(slow[0]));
    deliverLatePayloadOnly(consumer, second);
    auto const late = consumer.getLateReturns(ANONYMOUS);
    REQUIRE(late.size() == 2);
    CHECK(contentMayChange(*late[0]));
    CHECK(contentMayChange(*late[1]));
}

TEST_CASE(
    "courtier(late): a late return nothing was kept for counts as dropped and is not held",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer; // no batch ever ran: nothing was retained for any submitter

    deliverLate(consumer, 1, 0);
    deliverLate(consumer, 2, 1);

    CHECK(consumer.lateReturnBufferSize() == 0);   // nothing retained
    CHECK(consumer.lateReturnDroppedCount() == 2); // but the drops are observable, not silent
}

// Guards against the late returns of one submitter reaching another: two runs that submit to the
// same consumer (two algorithms at once, a meta-optimization beside its inner runs) each take only
// their own, and one that keeps none gets none.
TEST_CASE(
    "courtier(late): each submitter takes only its own late returns",
    "[courtier][latereturn][submitter]"
) {
    constexpr Courtier::SUBMISSION_UUID_TYPE FIRST{1, 1};
    constexpr Courtier::SUBMISSION_UUID_TYPE SECOND{2, 2};
    constexpr Courtier::SUBMISSION_UUID_TYPE THIRD{3, 3};
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 4);

    auto first = makeBatch(3, 100);
    auto first_slow = runAbandoningForever(consumer, first, /*victims*/ {102}, FIRST);
    auto second = makeBatch(3, 200);
    auto second_slow = runAbandoningForever(consumer, second, /*victims*/ {201}, SECOND);
    for(auto *slow : {&first_slow, &second_slow}) {
        REQUIRE((*slow)[0]);
        (*slow)[0]->process();
        consumer.checkin(std::move((*slow)[0]));
    }
    REQUIRE(consumer.lateReturnBufferSize() == 2);

    CHECK(consumer.getLateReturns(THIRD).empty()); // a submitter that kept none gets none
    const auto firsts = consumer.getLateReturns(FIRST);
    REQUIRE(firsts.size() == 1);
    CHECK(firsts[0]->get_stored_number() == 102);
    const auto seconds = consumer.getLateReturns(SECOND);
    REQUIRE(seconds.size() == 1);
    CHECK(seconds[0]->get_stored_number() == 201);
    CHECK(consumer.lateReturnBufferSize() == 0);
}

// Guards against a batch that closes early and throws away every evaluation slower than the others:
// a submitter whose policy keeps no late returns waits for all of its items.
TEST_CASE(
    "courtier(late): a batch may close early only if its submitter keeps late returns",
    "[courtier][latereturn][submitter]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 4);
    auto batch = makeBatch(3);
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.min_evaluated_share = 2. / 3.;
    policy.keep_late_returns = false;
    CHECK_THROWS_WITH(
        consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy),
        ContainsSubstring("keeps no late returns (keep_late_returns false)")
    );
    CHECK(consumer.retainedOriginalCount() == 0);
    policy.min_evaluated_share = 1.;
    CHECK_NOTHROW(policy.check()); // waiting for all needs no late returns
}

TEST_CASE(
    "courtier(late): the buffer is capacity-bounded and evicts and counts the oldest",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 0.5);

    // Two rounds, because the retained originals are bounded by the same cap of 2.
    auto first_batch = makeBatch(4);
    auto first_slow = runAbandoningForever(consumer, first_batch, /*victims*/ {1, 2});
    for(auto &late : first_slow) {
        REQUIRE(late);
        late->process();
        consumer.checkin(std::move(late));
    }
    REQUIRE(consumer.lateReturnBufferSize() == 2);
    auto second_batch = makeBatch(3);
    auto second_slow = runAbandoningForever(consumer, second_batch, /*victims*/ {1});
    REQUIRE(second_slow[0]);
    second_slow[0]->process();
    consumer.checkin(std::move(second_slow[0])); // exceeds the cap of 2 -> oldest evicted

    CHECK(consumer.lateReturnBufferSize() == 2);
    CHECK(consumer.lateReturnDroppedCount() == 1);
    auto reaped = consumer.getLateReturns(ANONYMOUS);
    REQUIRE(reaped.size() == 2);
    CHECK(reaped[0]->get_stored_number() == 2); // the first round's slot 1 was the oldest
    CHECK(reaped[1]->get_stored_number() == 1);
}

// Guards against a slow evaluation that is lost because other batches of its submitter passed: a
// late return does not age, only a full store evicts.
TEST_CASE(
    "courtier(late): a late return is kept however many batches of its submitter pass",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 25);

    auto batch = makeBatch(3);
    auto slow = runAbandoningForever(consumer, batch, /*victims*/ {2});
    REQUIRE(slow[0]);
    slow[0]->process();
    consumer.checkin(std::move(slow[0]));
    REQUIRE(consumer.lateReturnBufferSize() == 1);

    for(int round = 0; round < 4; ++round) {
        runFullBatch(consumer, 1);
    }
    CHECK(consumer.lateReturnBufferSize() == 1);
    CHECK(consumer.lateReturnDroppedCount() == 0);
}

/******************************************************************************/

/******************************************************************************/
// Payload-only late returns: a slow-but-alive worker's late payload-only return is applicable to a
// retained original (the un-returned clone the consumer keeps when a batch retires MISSING), so it is
// reaped rather than dropped; only one with no retained original to apply it to is dropped.
/******************************************************************************/

TEST_CASE(
    "courtier(late): a payload-only late return is applied to a retained original",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2); // buffering on -> originals are retained

    // Abandon slot 2 forever: the batch retires with it MISSING, so its original (stored id 2) is retained
    // under its correlation id (slot index, batch_id 0).
    auto batch = makeBatch(3);
    runAbandoningForever(consumer, batch, /*victims*/ {2});
    REQUIRE(consumer.retainedOriginalCount() == 1); // the un-returned original was retained

    // The slow worker's result finally arrives carrying only a payload, no work item. It must be applied
    // to the retained original (which supplies the item, stored id 2) and parked -- not dropped.
    deliverLatePayloadOnly(consumer, /*corr*/ 2);
    CHECK(consumer.lateReturnBufferSize() == 1);
    CHECK(consumer.lateReturnDroppedCount() == 0);
    CHECK(consumer.retainedOriginalCount() == 0); // the retained original became the parked return

    auto reaped = consumer.getLateReturns(ANONYMOUS);
    REQUIRE(reaped.size() == 1);
    CHECK(reaped[0]->get_stored_number() == 2); // the item came from the retained original
    CHECK(reaped[0]->is_processed());           // ... carrying the returned outcome
}

TEST_CASE(
    "courtier(late): a payload-only late return with no retained original is dropped",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2);

    // No batch ever ran, so nothing is retained: a payload-only late return has nothing to be applied
    // to and must be dropped (counted), never parked (there would be no item for the algorithm to reap).
    deliverLatePayloadOnly(consumer, /*corr*/ 12345);
    CHECK(consumer.lateReturnBufferSize() == 0);
    CHECK(consumer.lateReturnDroppedCount() == 1);
}

/******************************************************************************/
// The retained originals are bounded by the store's cap: a clone kept so that a slow worker's later
// payload-only return can be applied is not held forever when that worker never returns; the
// oldest goes when the store is full, and the submitter's end forgets them all.
/******************************************************************************/

TEST_CASE(
    "courtier(late): a retained original is evicted only by a full store or its submitter's end",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 0.5); // a cap of 1 for batches of 2
    runFullBatch(consumer, 2); // a complete batch: one return of a later batch of two is a sample

    auto first = makeBatch(2);
    runAbandoningForever(consumer, first, /*victims*/ {1});
    REQUIRE(consumer.retainedOriginalCount() == 1);
    for(int round = 0; round < 4; ++round) {
        runFullBatch(consumer, 1);
    }
    CHECK(consumer.retainedOriginalCount() == 1); // other batches do not age it

    auto second = makeBatch(2);
    runAbandoningForever(consumer, second, /*victims*/ {1});
    CHECK(consumer.retainedOriginalCount() == 1); // the full store evicted the older one

    consumer.forgetSubmitter(ANONYMOUS);
    CHECK(consumer.retainedOriginalCount() == 0);
}

/******************************************************************************/
// A late return is parked only for a slot that had not returned when its batch ended. A second copy
// of a result whose slot was completed in time is a duplicate: it is dropped and counted, never
// handed to the algorithm as an extra work item.
/******************************************************************************/

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- two linear sections; the count comes from the assertion macros
TEST_CASE(
    "courtier(late): a late duplicate of a result that was completed in time is not parked",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2); // buffering on

    SECTION("a second copy of a completed slot's result is dropped and counted") {
        auto batch = makeBatch(2);
        item_ptr kept_item;
        Courtier::GProcessingOutcome kept_outcome;
        std::atomic<bool> finished{false};
        std::jthread worker([&] {
            consumer.processBatch(
                std::span<item_ptr>(batch.data(), batch.size()),
                Courtier::GSubmissionPolicy::allValues()
            );
            finished.store(true);
        });
        const bool returned = driveUntil(consumer, finished, [&](item_ptr p) {
            p->process();
            if(not kept_item) {
                // A deep copy of the first returned item and its outcome, to send the result twice
                kept_item = std::make_unique<GFaultyContainer>(*p);
                kept_outcome = p->processingOutcome();
            }
            consumer.checkin(std::move(p));
        });
        worker.join();
        REQUIRE(returned);
        REQUIRE(kept_item);
        REQUIRE(countProcessed(batch) == 2);
        REQUIRE(consumer.retainedOriginalCount() == 0); // both slots returned in time
        const auto dropped_before = consumer.lateReturnDroppedCount();

        // The same result arrives again, carrying its item, after its batch has ended.
        Courtier::GCommandContainerT<GFaultyContainer> frame{Courtier::GFrameKind::RESULT};
        frame.setOutcome(kept_outcome);
        frame.setItem(std::move(kept_item));
        consumer.checkin(std::move(frame));

        CHECK(consumer.lateReturnBufferSize() == 0);
        CHECK(consumer.lateReturnDroppedCount() == dropped_before + 1);
    }

    SECTION("control: the late return of a slot that had not returned is parked") {
        auto batch = makeBatch(3);
        auto slow = runAbandoningForever(consumer, batch, /*victims*/ {2});
        REQUIRE(slow.size() == 1);
        REQUIRE(slow[0]);
        REQUIRE(consumer.retainedOriginalCount() == 1);

        slow[0]->process();
        consumer.checkin(std::move(slow[0]));

        CHECK(consumer.lateReturnBufferSize() == 1);
        CHECK(consumer.lateReturnDroppedCount() == 0);
        CHECK(consumer.retainedOriginalCount() == 0);
    }
}

/******************************************************************************/
// A late result that cannot be applied to its retained original (the grafting of the retained
// state or the library's seam throws) is dropped and counted, like a late result with nothing to
// be applied to. It must not leave checkin(): in a server that would end the session's handler and
// the server with it, while the same result arriving in time only fails its item.
/******************************************************************************/

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; the count comes from the assertion macros
TEST_CASE(
    "courtier(late): a late result that cannot be applied is dropped and the consumer goes on",
    "[courtier][latereturn]"
) {
    const bool carries_item = GENERATE(true, false);
    INFO((carries_item ? "the late result carries its item" : "the late result is payload-only"));
    GLateFaultConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2); // buffering on -> originals are retained

    auto batch = makeLateFaultBatch(3);
    auto slow = runAbandoningForever(consumer, batch, /*victims*/ {2});
    REQUIRE(slow[0]);
    REQUIRE(consumer.retainedOriginalCount() == 1);

    applications_to_fail.store(1); // the late result's application throws
    if(carries_item) {
        slow[0]->process();
        CHECK_NOTHROW(consumer.checkin(std::move(slow[0])));
    }
    else {
        CHECK_NOTHROW(deliverLatePayloadOnly(consumer, /*corr*/ 2));
    }
    CHECK(applications_to_fail.load() == 0);       // the application did throw
    CHECK(consumer.lateReturnDroppedCount() == 1); // the result is dropped and counted
    CHECK(consumer.lateReturnBufferSize() == 0);   // nothing is parked
    CHECK(consumer.retainedOriginalCount() == 0);  // and its retained original is gone with it

    // The consumer goes on: a following batch runs as usual
    auto next = makeLateFaultBatch(3);
    static_cast<void>(runAbandoningForever(consumer, next, /*victims*/ {}));
    for(const auto &item : next) {
        CHECK(item->is_processed());
    }
}

/******************************************************************************/
// The settings every networked consumer has, read from a config file: the late-return buffer. The
// time limits are the submitter's (GSubmissionPolicy), so the old keys of the consumer are refused.
TEST_CASE(
    "courtier(timeout): the networked settings are read from the config file",
    "[courtier][timeout][config]"
) {
    SECTION("the file holds exactly the documented keys with their defaults") {
        // The keys a user writes are a format contract (CODING-STYLE 4.4): the keys every
        // networked consumer's file holds (docs/config-reference/config/GWebsocketConsumer.json)
        const auto path = Gem::Common::Testing::processScratchPath("gem_nettimeout_keys.json");
        std::filesystem::remove(path);
        (void)Gem::Common::readSettings<Courtier::GNetworkedConsumerConfig>(path);
        const auto doc = Gem::Common::parseJsonFile(path).as_object();
        std::vector<std::string> keys;
        for(const auto &entry : doc) {
            keys.emplace_back(entry.key());
        }
        CHECK(keys == std::vector<std::string>{"header", "late_return_capacity_factor"});
        std::filesystem::remove(path);
    }

    SECTION("the old time limits of the consumer are refused, naming the key") {
        // Guards against a file of an earlier version being read as if its limits still held
        for(const std::string key : {"reclaim_lease", "give_up_window"}) {
            const auto path = Gem::Common::Testing::processScratchPath("gem_nettimeout_old.json");
            std::filesystem::remove(path);
            std::ofstream(path) << R"({ ")" << key << R"(": { "value": "00:00:30" } })";
            CHECK_THROWS_WITH(
                Gem::Common::readSettings<Courtier::GNetworkedConsumerConfig>(path),
                ContainsSubstring(key)
            );
            std::filesystem::remove(path);
        }
    }

    SECTION("a negative capacity factor is refused, naming its key") {
        GSimNetConsumer consumer;
        Courtier::GNetworkedConsumerConfig capacity;
        capacity.late_return_capacity_factor = -0.5;
        CHECK_THROWS_WITH(
            consumer.applyNetworkedConfig(capacity),
            ContainsSubstring("late_return_capacity_factor")
        );
    }
}

/******************************************************************************/
// Routing and bookkeeping of returns inside an ACTIVE batch: the range of the slot index, a return
// for a slot that was put back in the meantime, the dispatch state of slots outside a batch, and
// the counters that make these paths observable. Each submitter is declared before a GStopAtEndT,
// which releases its batch when a check fails half-way, so that the case ends instead of hanging.

TEST_CASE(
    "courtier(routing): two slots more than 2^16 apart do not share a correlation id",
    "[courtier][routing]"
) {
    // Slots 65536 apart must get distinct correlation ids: if they shared one, the result of the
    // high slot would be written into the low slot and the high slot would never complete. Only
    // these two slots are populated, so the span is large but the batch is two items.
    constexpr std::size_t LOW = 4464;
    constexpr std::size_t HIGH = LOW + 65536;
    std::vector<item_ptr> batch(HIGH + 1);
    batch[LOW] = std::make_unique<GFaultyContainer>(LOW, FaultMode::NONE);
    batch[HIGH] = std::make_unique<GFaultyContainer>(HIGH, FaultMode::NONE);

    GSimNetConsumer consumer;
    std::jthread worker([&] {
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
    });
    const GStopAtEndT stop_at_end(consumer);

    auto first = checkoutWithin(consumer);
    auto second = checkoutWithin(consumer);
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first->correlationId() != second->correlationId());

    // The HIGH slot returns first: with a shared id it would be written into the LOW slot.
    if(first->get_stored_number() != HIGH) {
        std::swap(first, second);
    }
    first->process();
    consumer.checkin(std::move(first));
    second->process();
    consumer.checkin(std::move(second));
    worker.join();

    CHECK(batch[LOW]->is_processed());
    CHECK(batch[HIGH]->is_processed());
    CHECK(batch[LOW]->get_stored_number() == LOW);
    CHECK(batch[HIGH]->get_stored_number() == HIGH);
    CHECK(consumer.droppedReturnCount() == 0);
    CHECK(GSimNetConsumer::maxBatchSize() == std::size_t{16'777'216}); // 2^24
}

TEST_CASE("courtier(routing): a return for a put-back slot is accepted", "[courtier][routing]") {
    auto batch = makeBatch(1);
    GSimNetConsumer consumer;

    std::jthread worker([&] {
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
    });
    const GStopAtEndT stop_at_end(consumer);

    auto p = checkoutWithin(consumer);
    REQUIRE(p);
    consumer.requeue(p->correlationId()); // the slot is PENDING again, as after a put-back
    CHECK(consumer.requeuedCount() == 1);

    p->process();
    consumer.checkin(std::move(p)); // the first holder returns after all

    // The slot must be done now: the return is not dropped, and the slot is not served again.
    auto again = consumer.checkout();
    CHECK(again == nullptr);
    if(again) { // let the batch finish so the test ends instead of hanging
        again->process();
        consumer.checkin(std::move(again));
    }
    worker.join();

    CHECK(countProcessed(batch) == 1);
    CHECK(consumer.droppedReturnCount() == 0);
}

TEST_CASE(
    "courtier(routing): a slot outside the batch is set to dispatch state NONE",
    "[courtier][routing]"
) {
    auto batch = makeBatch(2);
    // Slot 1 does not take part (it is not DO_PROCESS) but carries the state an earlier, timed-out
    // round left on it.
    batch[1]->mark_as_ignorable();
    batch[1]->setDispatchState(Courtier::DispatchState::IN_FLIGHT);

    GSimNetConsumer consumer;
    std::jthread worker([&] {
        std::vector<Courtier::GSlotReport> reports(batch.size());
        consumer.dispatch_(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues(),
            reports
        );
    });
    const GStopAtEndT stop_at_end(consumer);

    auto p = checkoutWithin(consumer); // the batch is registered once this returns
    REQUIRE(p);
    CHECK(p->get_stored_number() == 0);
    CHECK(batch[1]->dispatchState() == Courtier::DispatchState::NONE);

    p->process();
    consumer.checkin(std::move(p));
    worker.join();
    CHECK(batch[0]->is_processed());
}

TEST_CASE("courtier(routing): duplicates and empty checkouts are counted", "[courtier][routing]") {
    GSimNetConsumer consumer;
    CHECK(consumer.checkout() == nullptr); // nothing registered yet
    CHECK(consumer.emptyCheckoutCount() == 1);

    auto batch = makeBatch(2);
    std::jthread worker([&] {
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
    });
    const GStopAtEndT stop_at_end(consumer);

    auto a = checkoutWithin(consumer);
    auto b = checkoutWithin(consumer);
    REQUIRE(a);
    REQUIRE(b);
    a->process();
    auto duplicate = std::make_unique<GFaultyContainer>(*a); // same correlation id as a
    consumer.checkin(std::move(a));
    consumer.checkin(std::move(duplicate)); // the batch is still active (b is out): a duplicate
    CHECK(consumer.droppedReturnCount() == 1);

    b->process();
    consumer.checkin(std::move(b));
    worker.join();
    CHECK(countProcessed(batch) == 2);
    CHECK(consumer.requeuedCount() == 0);
}

/******************************************************************************/
// A clone that throws at checkout. The slot is marked IN_FLIGHT and counted out of the pending
// set only once the clone is made: a throwing clone must not leave checkout() with the slot in
// flight and nobody holding it, so that without a time limit the batch would never end.

TEST_CASE(
    "courtier(checkout): an item whose clone throws is flagged as failed and the batch completes",
    "[courtier][routing]"
) {
    constexpr std::size_t N = 4;
    constexpr std::size_t BAD = 1;               // the item whose clone throws
    const bool standard = GENERATE(true, false); // a std::exception, or an int
    INFO((standard ? "the clone throws a std::exception" : "the clone throws an int"));
    auto batch = makeBatch(N);
    for(auto &p : batch) {
        p->set_processing_status(Courtier::ProcessingStatus::DO_PROCESS);
    }

    GSimNetConsumer consumer; // no return times, so no limit can hide a stuck slot
    consumer.setCloneFunction([standard](const item_ptr &src) -> item_ptr {
        if(src->get_stored_number() == BAD) {
            if(standard) {
                throw std::runtime_error("clone refused by the test");
            }
            throw 42; // NOLINT(bugprone-std-exception-baseclass) -- not a std::exception, on purpose
        }
        return std::make_unique<GFaultyContainer>(*src);
    });

    std::atomic<bool> finished{false};
    std::jthread worker([&] {
        std::vector<Courtier::GSlotReport> reports(batch.size());
        consumer.dispatch_(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues(),
            reports
        );
        finished.store(true);
    });

    std::size_t n_thrown = 0;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while(not finished.load() && std::chrono::steady_clock::now() < deadline) {
        item_ptr p;
        try {
            p = consumer.checkout();
        }
        catch(...) {
            ++n_thrown;
        }
        if(not p) {
            std::this_thread::sleep_for(1ms);
            continue;
        }
        p->process();
        consumer.checkin(std::move(p));
    }
    const bool completed = finished.load();
    if(not completed) {
        consumer.requestStop(); // let dispatch_ return so that the test ends instead of hanging
    }
    worker.join();

    CHECK(completed);
    CHECK(n_thrown == 0);
    CHECK(batch[BAD]->processingStatus() == Courtier::ProcessingStatus::ERROR_FLAGGED);
    CHECK(
        batch[BAD]->storedErrorDescriptions().contains(
            standard ? "clone refused by the test" : "not a std::exception"
        )
    );
    CHECK(batch[BAD]->dispatchState() == Courtier::DispatchState::DONE);
    for(std::size_t k = 0; k < N; ++k) {
        if(k != BAD) {
            CHECK(batch[k]->is_processed());
        }
    }
}

/******************************************************************************/
// A result whose work item another server process handed out. Batch and slot numbers start again
// in every process, so a client that outlived its server and connected to this one can bring back
// a result whose correlation id names a slot of this consumer. The lineage id of the item it was
// handed names the process that handed it out; such a result must not reach the slot.

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- the count is the assertion macros
TEST_CASE(
    "courtier(routing): a result whose item another server process handed out is dropped",
    "[courtier][routing]"
) {
    constexpr double FOREIGN_TIME = 4242.0; // the processing time the foreign result reports
    const Courtier::SUBMISSION_UUID_TYPE foreign_uuid{Courtier::Detail::lineageSalt() ^ 1U, 42};

    auto batch = makeBatch(1);
    GSimNetConsumer consumer; // no return times, so no limit ends the batch behind our back
    keepLateReturns(consumer, /*capacity_factor*/ 2); // a misrouted return could be parked

    auto submitter = std::async(std::launch::async, [&] {
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
    });
    // Declared after the submitter, so it is destroyed first: a test that fails half-way releases
    // the waiting batch, and the future can be joined.
    const GStopAtEndT stop_at_end{consumer};

    auto p = checkoutWithin(consumer);
    REQUIRE(p);
    p->process();

    const auto processing_time = [](const item_ptr &item) {
        return std::get<1>(item->processingTimes());
    };

    SECTION("a foreign result that carries its item") {
        auto foreign_item = std::make_unique<GFaultyContainer>(*p);
        Courtier::GProcessingOutcome foreign = p->processingOutcome();
        foreign.processing_time = FOREIGN_TIME;
        foreign_item->applyProcessingOutcome(foreign); // the item reports the foreign value, too
        foreign.submission_uuid = foreign_uuid;
        Courtier::GCommandContainerT<GFaultyContainer> frame{Courtier::GFrameKind::RESULT};
        frame.setOutcome(foreign);
        frame.setItem(std::move(foreign_item));
        consumer.checkin(std::move(frame));
    }

    SECTION("a foreign payload-only result") {
        Courtier::GProcessingOutcome foreign = p->processingOutcome();
        foreign.processing_time = FOREIGN_TIME;
        foreign.submission_uuid = foreign_uuid;
        Courtier::GCommandContainerT<GFaultyContainer> frame{Courtier::GFrameKind::RESULT};
        frame.setOutcome(foreign);
        frame.setLibraryPayload({});
        consumer.checkin(std::move(frame));
    }

    REQUIRE(consumer.foreignReturnCount() == 1);
    REQUIRE(consumer.lateReturnBufferSize() == 0);
    REQUIRE(consumer.droppedReturnCount() == 0);
    REQUIRE(submitter.wait_for(200ms) == std::future_status::timeout); // the submitter still waits
    REQUIRE(processing_time(batch[0]) != FOREIGN_TIME);

    // The result of this process completes the batch with its own value.
    consumer.checkin(std::move(p));
    REQUIRE(submitter.wait_for(5s) == std::future_status::ready);
    submitter.get();
    CHECK(batch[0]->is_processed());
    CHECK(processing_time(batch[0]) != FOREIGN_TIME);
    CHECK(consumer.foreignReturnCount() == 1);
}

/******************************************************************************/
// The producer's wait end -- a deadline (the rest of its own time limit), a termination file, a
// stop request -- ends the wait for a batch: the open slots come back outstanding and the outcome
// says why. Guards against a waiting batch that holds a run past its time limit or its user's
// request to end it, since nothing else could end that wait.
TEST_CASE(
    "courtier(timeout): the producer's wait end returns a waiting batch with its open slots",
    "[courtier][timeout][waitend]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::waitForAll();
    Gem::Common::Testing::GScratchDirectory const scratch("gem-wait-end");
    const std::filesystem::path file = scratch.path() / "stop-the-run";

    SECTION("the deadline passes") {
        policy.wait_end.deadline = std::chrono::steady_clock::now() + 300ms;
    }
    SECTION("the termination file is modified") {
        policy.wait_end.termination_file = file;
        policy.wait_end.since = Gem::Common::touchTime(file);
    }

    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> held;
    for(std::size_t i = 0; i < 3; ++i) {
        held.push_back(checkoutWithin(consumer));
        REQUIRE(held.back());
    }
    evaluateAndCheckIn(consumer, std::move(held.front()));
    if(policy.wait_end.termination_file) {
        std::this_thread::sleep_for(300ms);
        CHECK_FALSE(done.load());          // nothing ends the wait yet
        std::this_thread::sleep_for(20ms); // a later time stamp than the one taken at the start
        static_cast<void>(Gem::Common::touchTime(file));
    }
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK(outcome.wait_ended);
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 1);
    CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 2);
}

// A local consumer starts no evaluation once the wait end is reached: its items stay outstanding.
TEST_CASE(
    "courtier(timeout): a local consumer begins nothing once the wait end is reached",
    "[courtier][timeout][waitend]"
) {
    Courtier::GStdThreadConsumerT<GFaultyContainer> consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.max_failed_retries = 2;
    policy.wait_end.deadline = std::chrono::steady_clock::now(); // already passed
    auto batch = makeBatch(3, 0, {0}, FaultMode::FLAG_ERROR);
    const Courtier::GBatchOutcome outcome =
        consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
    CHECK(outcome.wait_ended);
    CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 3);
    CHECK(std::ranges::none_of(batch, [](const item_ptr &p) { return p->is_processed(); }));
}

// A networked consumer neither: a batch submitted after its wait end is not announced to the clients
// that wait. Guards against evaluations nobody waits for.
TEST_CASE(
    "courtier(timeout): a networked consumer announces no batch whose wait end is reached",
    "[courtier][timeout][waitend]"
) {
    GSimNetConsumer consumer;
    std::atomic<int> woken{0};
    const auto parked = consumer.checkoutOrPark([&woken] {
        ++woken;
        return true;
    });
    REQUIRE(parked.parked);
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.wait_end.deadline = std::chrono::steady_clock::now(); // already passed
    auto batch = makeBatch(3);
    const Courtier::GBatchOutcome outcome =
        consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
    CHECK(outcome.wait_ended);
    CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 3);
    CHECK(woken.load() == 0);
}

// The last client there can be has ended: a batch submitted afterwards cannot be evaluated, so the
// process is asked to stop, the batch returns with its slots outstanding, and the log says why. Where
// further clients can come, the batch waits for one. In a process of its own ([stoprequest]), since
// a stop request is not taken back.
TEST_CASE(
    "courtier(timeout): a batch without a client left ends and requests a stop",
    "[stoprequest]"
) {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const no_targets([] { GEM_LOGGER.resetLogTargets(); });
    const auto policy = Courtier::GSubmissionPolicy::allValues();

    {
        GSimNetConsumer open; // further clients can come
        open.noteClientEnded();
        auto batch = makeBatch(1);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        const auto submitter = submitBatch(open, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(open);
        auto p = checkoutWithin(open);
        REQUIRE(p);
        open.noteClientEnded();
        std::this_thread::sleep_for(100ms);
        CHECK_FALSE(done.load());
        evaluateAndCheckIn(open, std::move(p));
        REQUIRE(eventually([&] { return done.load(); }, 5s));
    }

    GSimNetConsumer consumer;
    consumer.setClientLimit(2);
    consumer.noteClientEnded();
    consumer.noteClientEnded();
    CHECK_FALSE(Gem::Common::stopRequested()); // no batch is open: there may be nothing more to do

    for(int i = 0; i < 2; ++i) { // a later batch does not wait either
        auto batch = makeBatch(3);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        const bool ended = eventually([&] { return done.load(); }, 5s);
        if(not ended) {
            consumer.requestStop(); // releases the batch, so that the case ends
        }
        submitter.join();
        CHECK(ended);
        CHECK(outcome.wait_ended);
        CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 3);
    }
    CHECK(Gem::Common::stopRequested());
    CHECK(log->messagesWith({"The last client of this job has ended", "ERROR"}).size() == 1);
}

/******************************************************************************/
// An item whose copies are used up is given up when the policy says so: the batch returns without
// it, its slot "given up". A time the user states replaces the estimate (also before the first
// return time) and gives up an item still open after its copies, whatever the policy says. Guards
// against a producer that walks a grid waiting for ever for one hanging point, and against a
// stated time that has no effect.
TEST_CASE(
    "courtier(timeout): an item is given up after its copies when the policy says so",
    "[courtier][timeout][giveup]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::grid();
    policy.max_copies = 1;
    std::chrono::milliseconds at_least{0}; // when the item is given up at the earliest

    SECTION("GIVE_UP, the limit from the return times") {
        policy.overdue_factor = 2.;
        seedReturnTimes(consumer, policy, 2, 100ms); // the limit is about 200 ms
    }
    SECTION("a stated time, with WAIT and no return times yet") {
        policy.on_copies_used_up = Courtier::OnCopiesUsedUp::WAIT;
        policy.overdue_after = Gem::Common::GHmsDuration{200ms};
        policy.submitter = {7, 7};
        // The stated time replaces the estimate that the quick returns of the other items give:
        // the item is overdue after 200 ms, its copy 200 ms later
        at_least = 350ms;
    }

    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    const auto started = std::chrono::steady_clock::now();
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> hanging;
    for(std::size_t i = 0; i < 3; ++i) {
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        if(p->get_stored_number() == 1) {
            hanging.push_back(std::move(p)); // never returns
        }
        else {
            evaluateAndCheckIn(consumer, std::move(p));
        }
    }
    hanging.push_back(checkoutWithin(consumer, 5s)); // its copy, which hangs as well
    REQUIRE(hanging.back());
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK(std::chrono::steady_clock::now() - started >= at_least);
    CHECK(outcome.count(Courtier::SlotState::GIVEN_UP) == 1);
    CHECK(outcome.slots[1].state == Courtier::SlotState::GIVEN_UP);
    CHECK(outcome.slots[1].copies == 1);
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 2);
    CHECK(consumer.givenUpCount() == 1);
}

/******************************************************************************/
// The last open item of a batch comes in after another was given up: the batch is complete, and its
// submitter goes on at once. Guards against a wait that sleeps on until its next look. Three tries,
// since a busy host may be slow once.
TEST_CASE(
    "courtier(timeout): the last return after a give-up ends the batch at once",
    "[courtier][timeout][giveup]"
) {
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.max_copies = 0;
    policy.overdue_after = Gem::Common::GHmsDuration{1s};
    bool at_once = false;
    for(int attempt = 0; attempt < 3 && not at_once; ++attempt) {
        GSimNetConsumer consumer;
        auto batch = makeBatch(2);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        const auto hanging = checkoutWithin(consumer);
        REQUIRE(hanging);
        // The second item goes out so late that its own limit is far off when the first is given up
        std::this_thread::sleep_for(700ms);
        auto last = checkoutWithin(consumer);
        REQUIRE(last);
        REQUIRE(eventually([&] { return consumer.givenUpCount() == 1; }, 5s));
        const auto returned = std::chrono::steady_clock::now();
        evaluateAndCheckIn(consumer, std::move(last));
        submitter.join();
        at_once =
            std::chrono::steady_clock::now() - returned < Gem::Common::WaitEnd::POLL_INTERVAL / 2;
        REQUIRE(outcome.count(Courtier::SlotState::GIVEN_UP) == 1);
        REQUIRE(outcome.count(Courtier::SlotState::EVALUATED) == 1);
    }
    CHECK(at_once);
}

/******************************************************************************/
// Under a stated time every item that is open when the batch closes is given up, whether the items
// went out together or one after the other. Guards against two items in the same situation of which
// one is "given up" and the other "outstanding".
TEST_CASE(
    "courtier(timeout): a stated time gives up every item still open at an early close",
    "[courtier][timeout][close][giveup]"
) {
    const auto apart = GENERATE(0ms, 150ms);
    INFO("the open items went out " << apart.count() << " ms apart");
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.min_evaluated_share = 0.5;
    policy.overdue_after = Gem::Common::GHmsDuration{500ms};
    auto batch = makeBatch(4);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    for(std::size_t i = 0; i < 2; ++i) {
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        evaluateAndCheckIn(consumer, std::move(p));
    }
    const auto first = checkoutWithin(consumer);
    REQUIRE(first);
    std::this_thread::sleep_for(apart);
    const auto second = checkoutWithin(consumer);
    REQUIRE(second);
    REQUIRE(eventually([&] { return done.load(); }, 10s));
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 2);
    CHECK(outcome.count(Courtier::SlotState::GIVEN_UP) == 2);
    CHECK(consumer.givenUpCount() == 2);
}

/******************************************************************************/
// The first results of a batch are its fastest: the return times are an estimate only once the
// submitter has completed a batch, or half of its largest batch has come back (two at least). The
// window holds at least the largest batch. Guards against a limit taken from the fastest item,
// which calls every ordinary evaluation overdue.
TEST_CASE(
    "courtier(timeout): return times are an estimate only from a sample",
    "[courtier][estimate]"
) {
    Courtier::GReturnTimesWindow window;
    window.noteBatch(10);
    for(int i = 0; i < 4; ++i) {
        window.add(std::chrono::milliseconds(10 + i));
        CHECK_FALSE(window.estimate().has_value());
    }
    window.add(20ms); // five of ten
    CHECK(window.estimate().has_value());

    Courtier::GReturnTimesWindow single;
    single.noteBatch(1);
    single.add(5ms);
    CHECK_FALSE(single.estimates()); // one return is no sample
    single.noteBatchCompleted(1);
    CHECK(single.estimates()); // a whole batch is

    // A batch of errors is no sample: it counts as complete only if half of it was evaluated
    Courtier::GReturnTimesWindow errors;
    errors.noteBatch(10);
    errors.add(5ms);
    errors.add(6ms);
    errors.noteBatchCompleted(2);
    CHECK_FALSE(errors.estimates());
    errors.noteBatchCompleted(5);
    CHECK(errors.estimates());

    Courtier::GReturnTimesWindow large;
    large.noteBatch(Courtier::GReturnTimesWindow::CAPACITY + 50);
    for(std::size_t i = 0; i < Courtier::GReturnTimesWindow::CAPACITY + 80; ++i) {
        large.add(1ms);
    }
    const auto figures = large.figures();
    REQUIRE(figures.has_value());
    CHECK(figures.value().count == Courtier::GReturnTimesWindow::CAPACITY + 50);
}

// The first quick return of a fresh submitter gives no limit, so nothing is copied yet.
TEST_CASE("courtier(timeout): the first return of a batch sets no limit", "[courtier][estimate]") {
    GSimNetConsumer consumer;
    auto batch = makeBatch(4);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter =
        submitBatch(consumer, batch, Courtier::GSubmissionPolicy::allValues(), done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> held;
    for(std::size_t i = 0; i < 4; ++i) {
        held.push_back(checkoutWithin(consumer));
        REQUIRE(held.back());
    }
    evaluateAndCheckIn(consumer, std::move(held[0]));
    std::this_thread::sleep_for(300ms);
    CHECK(consumer.copyCount() == 0); // one of four is no sample
    evaluateAndCheckIn(consumer, std::move(held[1]));
    REQUIRE(eventually([&] { return consumer.copyCount() > 0; }, 5s)); // two of four are
    for(std::size_t i = 2; i < 4; ++i) {
        evaluateAndCheckIn(consumer, std::move(held[i]));
    }
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
}

/******************************************************************************/
// A copy of an overdue item goes out after the items that have not left yet, and not to the
// session that holds the item. Guards against copies that take the clients away from a batch's
// fresh items, and against a copy that lands where its original hangs.
TEST_CASE(
    "courtier(timeout): copies go out after fresh items and not to the holder",
    "[courtier][copies]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 2, 50ms); // the limit is about 100 ms

    auto batch = makeBatch(4);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);

    // The first item goes to a session whose lease records it, and hangs there
    GSimNetConsumer::CheckoutLease lease;
    auto hanging = checkoutWithin(consumer);
    REQUIRE(hanging);
    lease.add(hanging, 1);
    REQUIRE(eventually([&] { return consumer.copyCount() == 1; }, 5s));

    // The holder gets no copy of it, and there is nothing else for it yet... the fresh items first
    std::vector<item_ptr> fresh;
    for(std::size_t i = 0; i < 3; ++i) {
        auto r = consumer.checkoutOrPark([] { return true; }, &lease);
        REQUIRE(r.item);
        CHECK(r.item->get_stored_number() != hanging->get_stored_number());
        fresh.push_back(std::move(r.item));
    }
    const auto for_holder = consumer.checkoutOrPark([] { return true; }, &lease);
    CHECK_FALSE(for_holder.item);
    CHECK(for_holder.parked);
    auto copy = consumer.checkoutOrPark([] { return true; }, nullptr); // another session
    REQUIRE(copy.item);
    CHECK(copy.item->get_stored_number() == hanging->get_stored_number());

    for(auto &p : fresh) {
        evaluateAndCheckIn(consumer, std::move(p));
    }
    evaluateAndCheckIn(consumer, std::move(copy.item));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK_FALSE(outcome.anyUnresolved());
    lease.in_flight.clear(); // nothing to put back at its end
}

/******************************************************************************/
// An item put back by a session that ended counts as not handed out until it leaves again: a
// population batch does not close past its limit while it waits for a client. Guards against a
// batch that closes over an item nobody evaluates.
TEST_CASE(
    "courtier(timeout): a put-back item keeps a population batch open until it leaves again",
    "[courtier][close]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.min_evaluated_share = 0.5;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 4, 100ms); // the limit is about 200 ms

    auto batch = makeBatch(4);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> out;
    for(std::size_t i = 0; i < 4; ++i) {
        out.push_back(checkoutWithin(consumer));
        REQUIRE(out.back());
    }
    evaluateAndCheckIn(consumer, std::move(out[0]));
    evaluateAndCheckIn(consumer, std::move(out[1]));
    consumer.requeue(out[3]->correlationId()); // its session ended
    std::this_thread::sleep_for(600ms);
    CHECK_FALSE(done.load()); // the share is back, the limit has passed, but one waits for a client
    auto again = checkoutWithin(consumer);
    REQUIRE(again);
    REQUIRE(eventually([&] { return done.load(); }, 5s)); // now both open items are out and overdue
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 2);
}

/******************************************************************************/
// The late returns of an item whose copy came back in time are duplicates, counted apart from the
// late returns that are lost -- each of them, however many copies went out. Guards against
// duplicates that read as lost results in the count and in the warning.
TEST_CASE(
    "courtier(late): a late duplicate of a copied item is counted apart from lost returns",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2);
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.max_copies = 2;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 2, 50ms); // the limit is about 100 ms

    auto batch = makeBatch(2);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    auto slow = checkoutWithin(consumer); // the original, which comes back late
    REQUIRE(slow);
    evaluateAndCheckIn(consumer, checkoutWithin(consumer));
    auto first_copy = checkoutWithin(consumer, 5s); // its first copy, once it is overdue
    REQUIRE(first_copy);
    auto second_copy = checkoutWithin(consumer, 5s); // the second, once the first is overdue
    REQUIRE(second_copy);
    evaluateAndCheckIn(consumer, std::move(second_copy));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    REQUIRE_FALSE(outcome.anyUnresolved());

    evaluateAndCheckIn(consumer, std::move(slow)); // its batch has ended
    evaluateAndCheckIn(consumer, std::move(first_copy));
    CHECK(consumer.lateDuplicateCount() == 2); // both, not the first alone
    CHECK(consumer.lateReturnDroppedCount() == 0);
    CHECK(consumer.lateReturnBufferSize() == 0);
}

/******************************************************************************/
// A waiting batch writes one line about its wait at a time, at a growing interval, however many of
// its items it waits for. Guards against a log that a hanging client floods with a line per item
// and second.
TEST_CASE(
    "courtier(timeout): a waiting batch writes one line at a growing interval",
    "[courtier][timeout][waitline]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.max_copies = 0;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 2, 50ms); // the limit is about 100 ms; lines after 1, 2, 4 s

    auto batch = makeBatch(4);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> hanging;
    for(std::size_t i = 0; i < 4; ++i) {
        hanging.push_back(checkoutWithin(consumer));
        REQUIRE(hanging.back());
    }
    const auto before = consumer.waitLogCount();
    std::this_thread::sleep_for(3500ms);
    const auto lines = consumer.waitLogCount() - before;
    CHECK(lines >= 2); // at about 0.1, 1.1 and 3.1 s
    CHECK(lines <= 4); // not one per item and second (14)
    for(auto &p : hanging) {
        evaluateAndCheckIn(consumer, std::move(p));
    }
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
}

/******************************************************************************/
// A population batch never waits for ever: it needs floor(x * n) evaluated items, at least one, so
// that any batch of two or more may close with an item missing; and when errors put that share out
// of reach it closes once every open item is overdue. Guards against a population that waits for
// ever for a hanging client.
TEST_CASE(
    "courtier(timeout): a population batch with a hanging client always closes",
    "[courtier][timeout][close]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 4, 100ms); // the limit is about 200 ms

    const auto run = [&](std::size_t n, const std::vector<std::size_t> &failing) {
        auto batch = makeBatch(n, 0, failing, FaultMode::FLAG_ERROR);
        std::atomic<bool> done{false};
        Courtier::GBatchOutcome outcome;
        auto submitter = submitBatch(consumer, batch, policy, done, outcome);
        const GStopAtEndT stop_at_end(consumer);
        item_ptr hanging;
        for(std::size_t i = 0; i < n; ++i) {
            auto p = checkoutWithin(consumer);
            REQUIRE(p);
            if(p->get_stored_number() == n - 1) {
                hanging = std::move(p); // never returns
            }
            else if(std::ranges::contains(failing, p->get_stored_number())) {
                CHECK_THROWS(p->process());
                consumer.checkin(std::move(p));
            }
            else {
                evaluateAndCheckIn(consumer, std::move(p));
            }
        }
        const bool closed = eventually([&] { return done.load(); }, 5s);
        if(not closed) {
            evaluateAndCheckIn(consumer, std::move(hanging)); // lets the batch end
        }
        submitter.join();
        return std::make_pair(closed, outcome);
    };

    SECTION("6 items, one hangs: floor(0.9 x 6) = 5 are needed") {
        const auto [closed, outcome] = run(6, {});
        CHECK(closed);
        CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 1);
    }
    SECTION("20 items, 3 report errors and one hangs: 18 are out of reach") {
        const auto [closed, outcome] = run(20, {0, 1, 2});
        CHECK(closed);
        CHECK(outcome.count(Courtier::SlotState::ERROR_REPORTED) == 3);
        CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 1);
    }
}

/******************************************************************************/
// An item whose original and copy are both out when its batch closes: the first late return takes
// the retained original, the second is a duplicate, not a lost result. Guards against counting a
// duplicate among the lost late returns.
TEST_CASE(
    "courtier(late): the second late return of an item out twice at the close is a duplicate",
    "[courtier][latereturn]"
) {
    GSimNetConsumer consumer;
    keepLateReturns(consumer, /*capacity_factor*/ 2);
    auto policy = Courtier::GSubmissionPolicy::population();
    policy.min_evaluated_share = 0.67; // two of three
    policy.max_copies = 1;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 3, 50ms); // the limit is about 100 ms

    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> originals;
    for(std::size_t i = 0; i < 3; ++i) {
        originals.push_back(checkoutWithin(consumer));
        REQUIRE(originals.back());
    }
    evaluateAndCheckIn(consumer, std::move(originals[0]));
    std::vector<item_ptr> copies; // of the two that hang, once they are overdue
    for(std::size_t i = 0; i < 2; ++i) {
        copies.push_back(checkoutWithin(consumer, 5s));
        REQUIRE(copies.back());
    }
    // One copy returns: two of three are evaluated, and the batch closes once the other item's
    // copy is overdue -- with its original and its copy both out
    const std::size_t returned = copies[0]->get_stored_number();
    evaluateAndCheckIn(consumer, std::move(copies[0]));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    REQUIRE(outcome.count(Courtier::SlotState::OUTSTANDING) == 1);

    for(auto &p : originals) {
        if(p) {
            evaluateAndCheckIn(consumer, std::move(p)); // the returned one's original: a duplicate
        }
    }
    evaluateAndCheckIn(consumer, std::move(copies[1]));
    CHECK(consumer.lateReturnBufferSize() == 1); // the open item, once
    CHECK(
        consumer.lateDuplicateCount() == 2
    ); // the returned one's original, the second of the open one
    CHECK(consumer.lateReturnDroppedCount() == 0); // nothing counted as lost
    CHECK(returned != 0);
}

/******************************************************************************/
// A batch whose items wait for a client that does not come -- its clients are gone, or busy
// elsewhere -- says so once nothing of it has gone out for one limit, also before an item is
// overdue. Guards against the commonest failure, killed clients, looking like a silent hang.
TEST_CASE(
    "courtier(timeout): a batch whose items no client takes says so after one limit",
    "[courtier][timeout][waitline]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::allValues();
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 2, 100ms); // the limit is about 200 ms
    const auto before = consumer.waitLogCount();
    auto batch = makeBatch(2);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    CHECK(eventually([&] { return consumer.waitLogCount() > before; }, 3s));
    CHECK(consumer.overdueCount() == 0); // nothing went out, so nothing is overdue
    for(std::size_t i = 0; i < 2; ++i) {
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        evaluateAndCheckIn(consumer, std::move(p));
    }
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK_FALSE(outcome.anyUnresolved());
}

/******************************************************************************/
// The copy of an overdue item that is to be given up after its copies is withdrawn only one limit
// after another client could have taken it: items that have not left yet go first, and while they
// wait for clients the copy cannot go out. Guards against a scan point given up with no copy tried,
// in a batch that needs longer than a limit to be handed out.
TEST_CASE(
    "courtier(timeout): a copy is not withdrawn while fresh items keep the clients from it",
    "[courtier][timeout][copies][giveup]"
) {
    GSimNetConsumer consumer;
    auto policy = Courtier::GSubmissionPolicy::grid();
    policy.max_copies = 1;
    policy.overdue_factor = 2.;
    seedReturnTimes(consumer, policy, 2, 100ms); // the limit is about 200 ms
    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    auto hanging = checkoutWithin(consumer); // the first item, which never returns
    REQUIRE(hanging);
    // Its copy waits behind the two items that have not left: no client comes for them
    REQUIRE(eventually([&] { return consumer.copyCount() == 1; }, 3s));
    std::this_thread::sleep_for(800ms); // four limits
    CHECK(consumer.givenUpCount() == 0);
    for(std::size_t i = 0; i < 3; ++i) { // the two fresh items, then the copy
        auto p = checkoutWithin(consumer);
        REQUIRE(p);
        evaluateAndCheckIn(consumer, std::move(p));
    }
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == 3);
    CHECK(consumer.givenUpCount() == 0);
}

/******************************************************************************/
// An outstanding original that cannot be cloned to be kept for its late return is counted as a
// dropped late return; the batch returns normally and leaves the active batches. Guards against an
// exception that left a batch registered whose borrowed items later check-ins would write through.
TEST_CASE(
    "courtier(timeout): an original that cannot be kept is counted and the batch ends",
    "[courtier][timeout][late]"
) {
    GSimNetConsumer consumer;
    int clones = 0;
    consumer.setCloneFunction([&clones](const item_ptr &p) -> item_ptr {
        if(++clones > 2) {
            throw std::runtime_error("the clone of a retained original fails");
        }
        return std::make_unique<GFaultyContainer>(*p);
    });
    auto policy = Courtier::waitForAll();
    policy.keep_late_returns = true;
    policy.wait_end.deadline = std::chrono::steady_clock::now() + 300ms;
    auto batch = makeBatch(2);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    std::exception_ptr thrown;
    std::jthread submitter([&] {
        try {
            outcome =
                consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
        }
        catch(...) {
            thrown = std::current_exception();
        }
        done.store(true);
    });
    const GStopAtEndT stop_at_end(consumer);
    auto first = checkoutWithin(consumer);
    auto second = checkoutWithin(consumer); // held: outstanding when the deadline passes
    REQUIRE(first);
    REQUIRE(second);
    evaluateAndCheckIn(consumer, std::move(first));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();
    REQUIRE_FALSE(thrown);
    CHECK(outcome.count(Courtier::SlotState::OUTSTANDING) == 1);
    CHECK(consumer.retainedOriginalCount() == 0);
    CHECK(consumer.lateReturnDroppedCount() == 1);
    // The batch has left: its late return finds nothing to be applied to
    evaluateAndCheckIn(consumer, std::move(second));
    CHECK(consumer.droppedReturnCount() == 0);
    CHECK(consumer.lateReturnDroppedCount() == 2);
}

/******************************************************************************/
// A result that a client sends once more on a new connection, marked so in its head, counts as a
// duplicate where its batch has closed, not as a lost late return. Guards against the "was lost"
// warning and a wrong count for every idle client that reconnects with its last result.
TEST_CASE(
    "courtier(routing): a result sent once more after its batch closed is a duplicate",
    "[courtier][routing][late]"
) {
    GSimNetConsumer consumer;
    auto batch = makeBatch(1);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, Courtier::waitForAll(), done, outcome);
    auto p = checkoutWithin(consumer);
    REQUIRE(p);
    p->process();
    auto again = std::make_unique<GFaultyContainer>(*p);
    consumer.checkin(std::move(p));
    REQUIRE(eventually([&] { return done.load(); }, 5s));
    submitter.join();

    Courtier::GCommandContainerT<GFaultyContainer> frame{Courtier::GFrameKind::RESULT};
    frame.setOutcome(again->processingOutcome());
    frame.setItem(std::move(again));
    const std::string message =
        Courtier::containerToString(frame, Gem::Common::SerializationMode::BINARY);
    Courtier::GCommandContainerT<GFaultyContainer> resent{Courtier::GFrameKind::NONE};
    Courtier::containerFromString(
        Courtier::resentMessage<GFaultyContainer>(message, Gem::Common::SerializationMode::BINARY),
        resent,
        Gem::Common::SerializationMode::BINARY
    );
    REQUIRE(resent.resent());
    consumer.checkin(std::move(resent));
    CHECK(consumer.lateDuplicateCount() == 1);
    CHECK(consumer.lateReturnDroppedCount() == 0);
}

/******************************************************************************/
// The warning that evaluations may hang, for a user who knows neither how long an evaluation takes
// nor that a limit can be set

namespace {

/**
 * @brief Evaluates a batch of @p n items of which @p n_quick return after @p quick and the rest after
 * @p slow, under a policy without copies that waits for all
 * @param consumer The consumer @param n The items @param n_quick How many are quick
 * @param quick Their time @param slow The time of the others
 * @return The warnings of evaluations that may hang, written meanwhile
 */
std::size_t hangWarnings(
    GSimNetConsumer &consumer,
    std::size_t n,
    std::size_t n_quick,
    std::chrono::milliseconds quick,
    std::chrono::milliseconds slow
) {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const no_targets([] { GEM_LOGGER.resetLogTargets(); });
    auto batch = makeBatch(n);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    auto submitter = submitBatch(consumer, batch, Courtier::waitForAll(), done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    std::vector<item_ptr> held;
    held.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        held.push_back(checkoutWithin(consumer));
        REQUIRE(held.back());
    }
    std::this_thread::sleep_for(quick);
    for(std::size_t i = 0; i < n_quick; ++i) {
        evaluateAndCheckIn(consumer, std::move(held[i]));
    }
    std::this_thread::sleep_for(slow - quick);
    CHECK(done.load() == (n_quick == n)); // the warning gives nothing up
    for(std::size_t i = n_quick; i < n; ++i) {
        evaluateAndCheckIn(consumer, std::move(held[i]));
    }
    submitter.join();
    CHECK(outcome.count(Courtier::SlotState::EVALUATED) == n);
    return log->messagesWith({"evaluations are still running", "WARNING"}).size();
}

} // namespace

TEST_CASE(
    "courtier(timeout): the warning of a hang names the setting",
    "[courtier][timeout][hang]"
) {
    const std::string text = GSimNetConsumer::describeProbableHang_(6, 10, 300s, 12s);
    CHECK_THAT(
        text,
        ContainsSubstring("6 of 10 evaluations are still running, for up to 300 s") &&
            ContainsSubstring("the finished ones took at most 12 s. They may hang.") &&
            ContainsSubstring("set overdue_after in the block \"submission\"")
    );
}

TEST_CASE(
    "courtier(timeout): evaluations that probably hang are warned of once",
    "[courtier][timeout][hang]"
) {
    // Guards against a user who waits for hanging clients without a hint
    GSimNetConsumer consumer;
    SECTION("with a limit under a policy that waits all the same") {
        seedReturnTimes(consumer, Courtier::waitForAll(), 2, 20ms);
        CHECK(hangWarnings(consumer, 2, 1, 20ms, 3500ms) == 1); // more than one line falls due
    }
    SECTION("without a limit since too few have returned") {
        CHECK(hangWarnings(consumer, 5, 1, 20ms, 10'500ms) == 1);
    }
}

TEST_CASE(
    "courtier(timeout): a merely slow evaluation is not warned of",
    "[courtier][timeout][hang]"
) {
    // Four times as long as the others: overdue, but no sign of a hang
    GSimNetConsumer consumer;
    seedReturnTimes(consumer, Courtier::waitForAll(), 2, 500ms);
    const auto lines = consumer.waitLogCount();
    CHECK(hangWarnings(consumer, 2, 1, 500ms, 2000ms) == 0);
    CHECK(consumer.waitLogCount() > lines); // the ordinary line was due
}

/******************************************************************************/
// Items wait for a client while every connected client holds an overdue item

namespace {

/** @brief A consumer without a transport that counts its clients */
class GCountingConsumer final : public GSimNetConsumer {
public:
    /** @brief @param n_clients How many clients it says are connected */
    explicit GCountingConsumer(std::size_t n_clients)
      : n_clients_(n_clients) { /* nothing */
    }
    /** @brief @return The number of clients given */
    [[nodiscard]] std::optional<std::size_t> connectedClients() const override {
        return n_clients_;
    }

private:
    std::size_t n_clients_; ///< The clients it says are connected
};

} // namespace

// Guards against a run that has lost all its clients to hanging evaluations and waits without a word
// about it, or with the advice to set overdue_after, which does not end that wait.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; the count comes from the assertion macros
TEST_CASE(
    "courtier(timeout): a batch says once that every client holds an overdue item",
    "[courtier][timeout][hang]"
) {
    GCountingConsumer consumer(2);
    auto policy = Courtier::waitForAll();
    seedReturnTimes(consumer, policy, 2, 50ms); // the limit is about 150 ms
    std::size_t expected = 1;
    std::vector<item_ptr> hanging;
    auto other_batch = makeBatch(1, 100);
    std::atomic<bool> other_done{false};
    Courtier::GBatchOutcome other_outcome;
    std::jthread other_submitter;

    SECTION("under a policy that waits") {
    }
    SECTION("with a stated time, which gives up only what has gone out") {
        policy.overdue_after = Gem::Common::GHmsDuration{200ms};
    }
    SECTION("but not while a client evaluates for another submitter, whose limit is not known") {
        expected = 0;
        auto other = policy;
        other.submitter = {5, 5};
        other_submitter = submitBatch(consumer, other_batch, other, other_done, other_outcome);
        hanging.push_back(checkoutWithin(consumer));
        CHECK(hanging.back());
    }

    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const no_targets([] { GEM_LOGGER.resetLogTargets(); });
    auto batch = makeBatch(3);
    std::atomic<bool> done{false};
    Courtier::GBatchOutcome outcome;
    const auto submitter = submitBatch(consumer, batch, policy, done, outcome);
    const GStopAtEndT stop_at_end(consumer);
    while(hanging.size() < 2) {
        hanging.push_back(checkoutWithin(consumer));
        REQUIRE(hanging.back());
    }
    const auto before = consumer.waitLogCount();
    REQUIRE(eventually([&] { return consumer.waitLogCount() >= before + 3; }, 10s));
    CHECK_FALSE(done.load()); // the warning ends nothing
    const auto said = log->messagesWith({"each of the 2 connected client(s) holds", "WARNING"});
    REQUIRE(said.size() == expected);
    if(expected == 1) {
        CHECK_THAT(
            said.front(),
            ContainsSubstring("1 of 3 items") && ContainsSubstring("evaluation_time_limit") &&
                ContainsSubstring("More clients") && ContainsSubstring("stop request")
        );
        CHECK(log->messagesWith({"set overdue_after"}).empty());
    }
}
