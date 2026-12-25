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
 * Fan-in (multi-submitter) tests for the courtier consumers. Several optimization algorithms can
 * submit to the SAME consumer concurrently -- the use case being a meta-optimization over a
 * population of inner algorithms, each submitting its individuals in parallel to one shared client
 * pool. Each submitter's processBatch() must complete, and -- crucially -- every result must return
 * to EXACTLY its own batch's slot (no cross-batch corruption), which the (batch_id, slot) correlation
 * token guarantees.
 *
 * The networked consumer is exercised deterministically through a GSimNetConsumer (no real socket): N
 * driver threads play the shared client pool (checkout / process / checkin) against M concurrent
 * processBatch() submitters. The local thread-pool consumer is exercised directly (concurrent
 * processBatch() onto one shared pool).
 *
 * The second half covers parked pulls (checkoutOrPark()): a caller for whom nothing is pending
 * leaves a wake function instead of going away empty-handed, and every place that makes work
 * available calls the parked ones.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <ranges>
#include <semaphore>
#include <span>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GSimNetTestSupport.hpp"
#include "common/GEnumerate.hpp"
#include "common/GStopRequest.hpp"
#include "common/testing/GChildProcess.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GNetworkedConsumerT.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"

using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::makeBatch;
namespace Courtier = Gem::Courtier;
using namespace std::chrono_literals;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;

// A unique, decodable stored number per (batch, slot), so we can verify each result came home to its
// own batch's slot and was not mis-routed to another concurrent batch.
constexpr std::size_t BATCH_STRIDE = 100'000; ///< More than the slots of any batch here
std::size_t tag(std::size_t batch, std::size_t slot) {
    return batch * BATCH_STRIDE + slot;
}

using Gem::Common::Testing::eventually;
using Gem::Courtier::Tests::driveUntil;
using Gem::Courtier::Tests::GSimNetConsumer;
using Gem::Courtier::Tests::GStopAtEndT;

/// How long the submitters of a fan-in case may take before their batches are given up
constexpr auto FAN_IN_BOUND = 30s;

/** @brief Evaluates a checked-out item and hands it back, as a client would. */
void evaluateAndReturn(GSimNetConsumer &consumer, item_ptr item) {
    item->process();
    consumer.checkin(std::move(item));
}

/**
 * @brief Runs @p batch through @p consumer on a thread of its own, by @p policy, and says when it
 * is done.
 */
std::jthread submit(
    GSimNetConsumer &consumer,
    std::vector<item_ptr> &batch,
    std::atomic<bool> &done,
    const Courtier::GSubmissionPolicy &policy = Courtier::waitForAll()
) {
    return std::jthread([&consumer, &batch, &done, policy] {
        consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
        done.store(true);
    });
}

/**
 * @brief Starts @p n threads that play a shared client pool against @p consumer: each takes any
 * pending item of any batch, processes it and hands it back, until no submitter is active. A
 * re-throw of a faulty item is swallowed, as a real client does: its status is already on the item.
 */
std::vector<std::jthread>
startClientPool(GSimNetConsumer &consumer, const std::atomic<std::size_t> &active, std::size_t n) {
    std::vector<std::jthread> clients;
    clients.reserve(n);
    for(std::size_t c = 0; c < n; ++c) {
        clients.emplace_back([&consumer, &active] {
            while(active.load() > 0) {
                auto p = consumer.checkout();
                if(not p) {
                    std::this_thread::sleep_for(1ms);
                    continue;
                }
                try {
                    p->process();
                }
                catch(...) { // NOLINT(bugprone-empty-catch) -- the status on the item is the record
                }
                consumer.checkin(std::move(p));
            }
        });
    }
    return clients;
}

/**
 * @brief Waits until no submitter is active, for at most FAN_IN_BOUND; a batch that has not
 * returned by then (an item the consumer lost) is released by a stop of the consumer, so that every
 * thread can be joined and the case fails instead of hanging.
 * @return Whether every submitter returned in time
 */
bool allReturned(GSimNetConsumer &consumer, const std::atomic<std::size_t> &active) {
    const bool returned = eventually([&] { return active.load() == 0; }, FAN_IN_BOUND);
    if(not returned) {
        consumer.requestStop();
    }
    return returned;
}

} /* anonymous namespace */

/******************************************************************************/

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent fan-in scenario: spawns a shared client pool plus per-batch submitter threads against one networked consumer, then verifies each batch's own slots come back correctly routed; splitting would scatter the capturing lambdas
TEST_CASE(
    "courtier(fanin): concurrent submitters to one networked consumer get no results cross-routed",
    "[courtier][concurrency][fanin]"
) {
    constexpr std::size_t M = 6;  // concurrent submitters (inner algorithms)
    constexpr std::size_t N = 25; // items per batch
    constexpr std::size_t CLIENTS = 4;

    GSimNetConsumer consumer;

    // Each submitter owns a batch (the span borrows it, so it must outlive processBatch()).
    std::vector<std::vector<item_ptr>> batches;
    batches.reserve(M);
    for(std::size_t b = 0; b < M; ++b) {
        batches.push_back(makeBatch(N, tag(b, 0)));
    }

    std::atomic<std::size_t> active{M};
    auto clients = startClientPool(consumer, active, CLIENTS);

    // The submitters: each blocks in processBatch() until its own batch is whole again.
    std::vector<std::jthread> submitters;
    submitters.reserve(M);
    for(std::size_t b = 0; b < M; ++b) {
        submitters.emplace_back([&, b] {
            consumer.processBatch(
                std::span<item_ptr>(batches[b].data(), batches[b].size()),
                Courtier::waitForAll()
            );
            --active;
        });
    }

    CHECK(allReturned(consumer, active));
    submitters.clear(); // joins
    clients.clear();

    // Every batch fully evaluated, and every slot still holds ITS OWN item (correct (batch,slot)
    // routing -- a broken router would land batch B's result in batch A's slot, changing its tag).
    for(auto const &[b, batch] : Gem::Common::enumerate(batches)) {
        CHECK(countProcessed(batch) == N);
        for(auto const &[i, item] : Gem::Common::enumerate(batch)) {
            CHECK(item->get_stored_number() == tag(b, i));
            CHECK(item->is_processed());
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "courtier(fanin): concurrent submitters with failures get their own batches and outcomes back",
    "[courtier][concurrency][fanin]"
) {
    // Concurrent batches, each with a couple of throwing items: each submitter gets the outcome of
    // its own batch, with exactly its failed slots reported, and every slot holds an item of its
    // own batch.
    constexpr std::size_t M = 5;
    constexpr std::size_t N = 20;

    GSimNetConsumer consumer;

    std::vector<std::vector<item_ptr>> batches;
    batches.reserve(M);
    for(std::size_t b = 0; b < M; ++b) {
        batches.push_back(makeBatch(N, tag(b, 0), {3, 11})); // two throwing slots per batch
    }
    std::vector<Courtier::GBatchOutcome> outcomes(M);

    std::atomic<std::size_t> active{M};
    auto clients = startClientPool(consumer, active, 4);

    std::vector<std::jthread> submitters;
    submitters.reserve(M);
    for(std::size_t b = 0; b < M; ++b) {
        submitters.emplace_back([&, b] {
            outcomes[b] = consumer.processBatch(
                std::span<item_ptr>(batches[b].data(), batches[b].size()),
                Courtier::waitForAll()
            );
            --active;
        });
    }
    CHECK(allReturned(consumer, active));
    submitters.clear(); // joins
    clients.clear();

    for(auto const &[b, batch] : Gem::Common::enumerate(batches)) {
        CHECK(countProcessed(batch) == N - 2);
        for(auto const &[i, item] : Gem::Common::enumerate(batch)) {
            INFO("batch " << b << ", slot " << i);
            REQUIRE(item);
            CHECK(std::cmp_equal(item->get_stored_number() / BATCH_STRIDE, b));
            const bool fails = i == 3 || i == 11;
            CHECK(
                outcomes[static_cast<std::size_t>(b)].slots[static_cast<std::size_t>(i)].state ==
                (fails ? Courtier::SlotState::ERROR_REPORTED : Courtier::SlotState::EVALUATED)
            );
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "courtier(fanin): concurrent submitters to one local thread consumer",
    "[courtier][concurrency][fanin]"
) {
    // The local thread-pool consumer shares one pool across submitters; concurrent processBatch()
    // calls must each wait for only their OWN items (per-batch wait), not the whole pool.
    constexpr std::size_t M = 8;
    constexpr std::size_t N = 30;

    auto consumer = std::make_shared<Courtier::GStdThreadConsumerT<GFaultyContainer>>(
        Courtier::GStdThreadConsumerConfig{.n_threads = 4}
    );

    std::vector<std::vector<item_ptr>> batches;
    batches.reserve(M);
    for(std::size_t b = 0; b < M; ++b) {
        batches.push_back(makeBatch(N, tag(b, 0)));
    }

    std::vector<std::jthread> submitters;
    submitters.reserve(M);
    for(std::size_t b = 0; b < M; ++b) {
        submitters.emplace_back([&, b] {
            consumer->processBatch(
                std::span<item_ptr>(batches[b].data(), batches[b].size()),
                Courtier::waitForAll()
            );
        });
    }
    for(auto &s : submitters) {
        s.join();
    }

    for(auto const &[b, batch] : Gem::Common::enumerate(batches)) {
        CHECK(countProcessed(batch) == N);
        for(auto const &[i, item] : Gem::Common::enumerate(batch)) {
            CHECK(item->get_stored_number() == tag(b, i));
        }
    }
}

/******************************************************************************/
// Parked pulls

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; the count comes from the assertion macros
TEST_CASE(
    "courtier(park): a new batch wakes one parked caller per item -- the longest-waiting first",
    "[courtier][park]"
) {
    constexpr std::size_t CALLERS = 10;
    constexpr std::size_t ITEMS = 3;
    GSimNetConsumer consumer;

    std::vector<std::atomic<int>> woken(CALLERS);
    for(auto &count : woken) {
        const auto result = consumer.checkoutOrPark([&count] {
            ++count;
            return true;
        });
        REQUIRE(result.parked);
        REQUIRE_FALSE(result.item);
    }
    CHECK(consumer.parkedCount() == CALLERS);
    CHECK(consumer.emptyCheckoutCount() == 0); // a parked caller was not sent away empty-handed

    auto batch = makeBatch(ITEMS, tag(0, 0));
    std::atomic<bool> done{false};
    auto submitter = submit(consumer, batch, done);
    const GStopAtEndT stop_at_end(consumer);

    // Wait for the wake-ups themselves, not for the list to shrink: an entry leaves the list a
    // moment before its function is called.
    REQUIRE(eventually([&] {
        return std::ranges::count_if(woken, [](const auto &count) { return count.load() > 0; }) ==
               static_cast<std::ptrdiff_t>(ITEMS);
    }));
    CHECK(consumer.parkedCount() == CALLERS - ITEMS);
    for(const auto &[i, count] : Gem::Common::enumerate(woken)) {
        CHECK(count.load() == (std::cmp_less(i, ITEMS) ? 1 : 0));
    }

    // The woken callers ask again and find an item each; one more caller is parked.
    for(std::size_t i = 0; i < ITEMS; ++i) {
        auto result = consumer.checkoutOrPark([] { return true; });
        REQUIRE(result.item);
        evaluateAndReturn(consumer, std::move(result.item));
    }
    const auto one_more = consumer.checkoutOrPark([] { return true; });
    CHECK(one_more.parked);

    submitter.join();
    CHECK(countProcessed(batch) == ITEMS);
    CHECK(consumer.parkedCount() == CALLERS - ITEMS + 1);
}

/******************************************************************************/
// A parked caller that has gone away says so when it is called, and does not use up a wake-up:
// the callers behind it get the items.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; the count comes from the assertion macros
TEST_CASE("courtier(park): a caller that is gone does not use up a wake-up", "[courtier][park]") {
    constexpr int GONE = 5;
    constexpr int LIVE = 3;
    constexpr std::size_t ITEMS = 2;
    GSimNetConsumer consumer;

    std::atomic<int> gone_called{0};
    std::atomic<int> live_woken{0};
    for(int i = 0; i < GONE; ++i) {
        const auto result = consumer.checkoutOrPark([&gone_called] {
            ++gone_called;
            return false;
        });
        REQUIRE(result.parked);
    }
    for(int i = 0; i < LIVE; ++i) {
        const auto result = consumer.checkoutOrPark([&live_woken] {
            ++live_woken;
            return true;
        });
        REQUIRE(result.parked);
    }

    auto batch = makeBatch(ITEMS, tag(0, 0));
    std::atomic<bool> done{false};
    auto submitter = submit(consumer, batch, done);
    const GStopAtEndT stop_at_end(consumer);

    REQUIRE(eventually([&] { return live_woken.load() == static_cast<int>(ITEMS); }));
    CHECK(gone_called.load() == GONE);  // each was asked once and dropped from the list
    CHECK(consumer.parkedCount() == 1); // the third live caller: there was no item for it

    for(std::size_t i = 0; i < ITEMS; ++i) {
        auto result = consumer.checkoutOrPark([] { return true; });
        REQUIRE(result.item);
        evaluateAndReturn(consumer, std::move(result.item));
    }
    submitter.join();
    CHECK(countProcessed(batch) == ITEMS);
    CHECK(live_woken.load() == static_cast<int>(ITEMS));
}

/******************************************************************************/

TEST_CASE(
    "courtier(stop): a stop request of the process ends a batch's wait at once",
    "[courtier][stop-request]"
) {
    // The wait looks at its wait end every WaitEnd::POLL_INTERVAL; a stop request wakes it instead.
    // The stop request cannot be cleared, so the case runs in a child process.
    namespace Testing = Gem::Common::Testing;
    CHECK(Testing::passed(Testing::inChild([] {
        GSimNetConsumer consumer;
        auto batch = makeBatch(1, tag(0, 0)); // no client takes it
        std::atomic<bool> done{false};
        std::chrono::steady_clock::time_point returned_at;
        std::jthread submitter([&] {
            std::ignore = consumer.processBatch(
                std::span<item_ptr>(batch.data(), batch.size()),
                Courtier::waitForAll()
            );
            returned_at = std::chrono::steady_clock::now();
            done.store(true);
        });
        std::this_thread::sleep_for(100ms); // the batch waits (its look ends it, if nothing else)
        const auto requested_at = std::chrono::steady_clock::now();
        Gem::Common::requestStop();
        submitter.join();
        return done.load() && returned_at - requested_at < 250ms ? Testing::CHILD_PASSED
                                                                 : Testing::CHILD_FAILED;
    })));
}

/******************************************************************************/

TEST_CASE(
    "courtier(park): a stop wakes every parked caller and parks nobody afterwards",
    "[courtier][park]"
) {
    GSimNetConsumer consumer;
    std::atomic<int> woken{0};
    for(int i = 0; i < 5; ++i) {
        const auto result = consumer.checkoutOrPark([&woken] {
            ++woken;
            return true;
        });
        REQUIRE(result.parked);
    }

    consumer.requestStop();

    CHECK(woken.load() == 5);
    CHECK(consumer.parkedCount() == 0);

    const auto late_caller = consumer.checkoutOrPark([&woken] {
        ++woken;
        return true;
    });
    CHECK_FALSE(late_caller.parked);
    CHECK_FALSE(late_caller.item);
    CHECK(consumer.parkedCount() == 0);
    CHECK(woken.load() == 5);
}

/******************************************************************************/

TEST_CASE("courtier(park): an item that is put back wakes one parked caller", "[courtier][park]") {
    GSimNetConsumer consumer;
    auto batch = makeBatch(1, tag(0, 0));
    std::atomic<bool> done{false};
    auto submitter = submit(consumer, batch, done);
    // The parked callers count into these. They are declared before stop_at_end: its stop wakes
    // the caller that is still parked at the end, and that must find its counter alive.
    std::atomic<int> woken{0};
    std::atomic<int> second_woken{0};
    const GStopAtEndT stop_at_end(consumer);

    // The first caller takes the only item and then loses its client. (It waits for the batch
    // with checkout(): a call that parks would leave an entry behind on every try, and the
    // wake-up this test counts would go to one of those.)
    item_ptr first;
    REQUIRE(eventually([&] {
        first = consumer.checkout();
        return static_cast<bool>(first);
    }));

    const auto parked_caller = consumer.checkoutOrPark([&woken] {
        ++woken;
        return true;
    });
    REQUIRE(parked_caller.parked);
    CHECK(woken.load() == 0);

    const auto second_caller = consumer.checkoutOrPark([&second_woken] {
        ++second_woken;
        return true;
    });
    REQUIRE(second_caller.parked);

    consumer.requeue(first->correlationId());
    CHECK(woken.load() == 1); // one item, one wake-up: the caller that has waited longer
    CHECK(second_woken.load() == 0);

    auto second = consumer.checkoutOrPark([] { return true; });
    REQUIRE(second.item);
    evaluateAndReturn(consumer, std::move(second.item));

    submitter.join();
    CHECK(countProcessed(batch) == 1);
    CHECK(consumer.requeuedCount() == 1);
}

/******************************************************************************/
// The sweep of overdue items makes a copy of an abandoned item pending while a batch waits, and
// announces it without the consumer's lock. If the batch's last result is checked in during that
// announcement, nobody waits for the notification; the batch must notice all the same. Nothing
// else would wake it: with nothing in flight the wait has no time-out, so a batch that sleeps does
// not return.
//
// The arrangement: batch X has one item, which a client takes and abandons. A parked caller serves
// whatever it is woken for, right inside the wake function (a real caller must not do that; here it
// places the check-in exactly in the unlocked window). A second batch, Y, wakes the caller, which
// completes Y and parks again. Y's result is the submitter's first return time, so X's item is
// overdue at once: the wait of X makes a copy of it pending and announces it -- and the caller
// completes X from inside that announcement.
TEST_CASE(
    "courtier(park): a batch completed during the announcement of a copy ends at once",
    "[courtier][park]"
) {
    // X waits without a limit until the submitter has return times: Y gives it the first one
    GSimNetConsumer consumer;

    auto batch_x = makeBatch(1, tag(0, 0));
    std::atomic<bool> x_done{false};
    auto submitter_x = submit(consumer, batch_x, x_done, Courtier::GSubmissionPolicy::allValues());

    // (With checkout(), so that waiting for the batch leaves no entries in the list of parked
    // callers.)
    item_ptr abandoned;
    REQUIRE(eventually([&] {
        abandoned = consumer.checkout();
        return static_cast<bool>(abandoned);
    }));

    // Serves until nothing is pending, then parks again with itself as the wake function.
    std::function<void()> serve = [&] {
        while(true) {
            auto result = consumer.checkoutOrPark([&serve] {
                serve();
                return true;
            });
            if(not result.item) {
                return;
            }
            evaluateAndReturn(consumer, std::move(result.item));
        }
    };
    serve(); // nothing pending (the item of X is in flight): parks

    auto batch_y = makeBatch(1, tag(1, 0));
    std::atomic<bool> y_done{false};
    auto submitter_y = submit(consumer, batch_y, y_done);

    const bool both_done = eventually([&] { return x_done.load() && y_done.load(); });
    if(not both_done) {
        consumer.requestStop(); // release the batch that sleeps, so the test can end
    }
    submitter_x.join();
    submitter_y.join();

    CHECK(both_done);
    CHECK(countProcessed(batch_x) == 1);
    CHECK(countProcessed(batch_y) == 1);
    CHECK(consumer.copyCount() == 1);
}

/******************************************************************************/
// A session checks a result in first and asks for work second. A late result must reach the late
// buffer also when the caller is parked right afterwards.
TEST_CASE("courtier(park): a late return is kept when its caller parks next", "[courtier][park]") {
    GSimNetConsumer consumer;
    consumer.applyNetworkedConfig(
        Courtier::GNetworkedConsumerConfig{.late_return_capacity_factor = 4.}
    );

    auto policy = Courtier::waitForAll();
    policy.min_evaluated_share = 0.5;
    policy.keep_late_returns = true;
    {
        // A complete first batch gives the submitter return times it may take a limit from
        auto first = makeBatch(2, tag(1, 0));
        std::atomic<bool> first_done{false};
        const std::jthread first_submitter([&] {
            consumer.processBatch(std::span<item_ptr>(first.data(), first.size()), policy);
            first_done.store(true);
        });
        REQUIRE(driveUntil(consumer, first_done, [&](item_ptr p) {
            evaluateAndReturn(consumer, std::move(p));
        }));
    }

    // Only the return of a slot that had not returned when its batch ended is kept, so a batch of
    // two retires with the slot a slow worker holds still out: the other slot returns, and the
    // batch, which may close with half of it back, closes once its limit has passed.
    auto batch = makeBatch(2, tag(0, 0));
    std::atomic<bool> done{false};
    std::jthread submitter([&] {
        consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
        done.store(true);
    });
    item_ptr late;
    const bool returned = driveUntil(consumer, done, [&](item_ptr p) {
        if(not late) {
            late = std::move(p); // the slow worker keeps it
            return;
        }
        if(p->correlationId() == late->correlationId()) {
            return; // the same slot handed out again: never returned either
        }
        evaluateAndReturn(consumer, std::move(p));
    });
    submitter.join();
    REQUIRE(returned);
    REQUIRE(late);
    late->process();
    consumer.checkin(std::move(late)); // its batch has ended: a late return
    CHECK(consumer.checkoutOrPark([] { return true; }).parked);

    CHECK(consumer.lateReturnBufferSize() == 1);
    CHECK(consumer.parkedCount() == 1);
}

/******************************************************************************/
// Many sessions that park and are woken, against several submitters: nothing is lost, nothing is
// evaluated twice into a wrong slot, and no caller is ever sent away empty-handed. This is the test
// for the thread sanitizer.
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- one scenario: a pool of parking sessions against several submitters
TEST_CASE(
    "courtier(park): parking sessions against concurrent submitters",
    "[courtier][park][concurrency]"
) {
    constexpr std::size_t SESSIONS = 8;
    constexpr std::size_t SUBMITTERS = 4;
    constexpr std::size_t ROUNDS = 25;
    constexpr std::size_t ITEMS = 12;

    GSimNetConsumer consumer;
    std::atomic<std::size_t> n_evaluated{0};
    std::atomic<std::size_t> n_never_woken{0};

    std::vector<std::jthread> sessions;
    sessions.reserve(SESSIONS);
    for(std::size_t s = 0; s < SESSIONS; ++s) {
        sessions.emplace_back([&] {
            // Shared with the wake function, which may outlive a session that gave up waiting.
            const auto news = std::make_shared<std::binary_semaphore>(0);
            while(true) {
                auto result = consumer.checkoutOrPark([news] {
                    news->release();
                    return true;
                });
                if(result.item) {
                    evaluateAndReturn(consumer, std::move(result.item));
                    ++n_evaluated;
                }
                else if(result.parked) {
                    // Woken exactly once per parking. The limit only keeps a failing test from
                    // hanging; the whole test takes a fraction of a second.
                    if(not news->try_acquire_for(30s)) {
                        ++n_never_woken;
                        return;
                    }
                }
                else {
                    return; // the server is stopping
                }
            }
        });
    }

    std::atomic<std::size_t> n_complete{0};
    std::atomic<std::size_t> n_misrouted{0}; // slots that came back holding another slot's item
    {
        std::vector<std::jthread> submitters;
        submitters.reserve(SUBMITTERS);
        for(std::size_t m = 0; m < SUBMITTERS; ++m) {
            submitters.emplace_back([&, m] {
                for(std::size_t round = 0; round < ROUNDS; ++round) {
                    auto batch = makeBatch(ITEMS, tag(m, 0));
                    consumer.processBatch(
                        std::span<item_ptr>(batch.data(), batch.size()),
                        Courtier::waitForAll()
                    );
                    if(countProcessed(batch) == ITEMS) {
                        ++n_complete;
                    }
                    for(const auto &[i, item] : Gem::Common::enumerate(batch)) {
                        if(item->get_stored_number() != tag(m, i)) {
                            ++n_misrouted;
                        }
                    }
                }
            });
        }
    }

    consumer.requestStop();
    sessions.clear(); // joins: every session was woken by the stop

    CHECK(n_complete.load() == SUBMITTERS * ROUNDS);
    CHECK(n_evaluated.load() == SUBMITTERS * ROUNDS * ITEMS);
    CHECK(n_misrouted.load() == 0);
    CHECK(n_never_woken.load() == 0);
    CHECK(consumer.emptyCheckoutCount() == 0);
    CHECK(consumer.parkedCount() == 0);
}

/******************************************************************************/
// The lease of a session names what its client holds. An item that has come back is no longer
// held: at the end of the session it is not put back, while one that is still out is.
TEST_CASE(
    "courtier(lease): the end of a session gives back only what is out",
    "[courtier][lease]"
) {
    GSimNetConsumer consumer;
    auto batch = makeBatch(2, tag(0, 0));
    std::atomic<bool> done{false};
    std::jthread submitter([&] {
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            Courtier::waitForAll()
        );
        done.store(true);
    });
    std::vector<Courtier::CORRELATION_ID_TYPE> given_back;
    GSimNetConsumer::CheckoutLease lease;
    lease.on_abandon = [&](Courtier::CORRELATION_ID_TYPE id, std::uint64_t checkout) {
        given_back.push_back(id);
        consumer.requeue(id, checkout);
    };
    auto first = checkoutWithin(consumer);
    auto second = checkoutWithin(consumer);
    const bool both = first && second;
    if(both) {
        lease.add(first, 1);
        lease.add(second, 1);
        const auto first_id = first->correlationId();
        const auto second_id = second->correlationId();
        CHECK(lease.remove(first_id) == std::uint64_t{1}); // which hand-out it was
        evaluateAndReturn(consumer, std::move(first));
        CHECK_FALSE(lease.remove(first_id).has_value()); // it is held no more
        lease.abandonAll();
        CHECK(given_back == std::vector{second_id});
        CHECK(consumer.requeuedCount() == 1);
        // The other item goes to the next client, the one that came back does not
        auto again = checkoutWithin(consumer);
        CHECK((again && again->correlationId() == second_id));
        CHECK_FALSE(static_cast<bool>(consumer.checkout()));
        if(again) {
            evaluateAndReturn(consumer, std::move(again));
        }
    }
    CHECK(eventually([&] { return done.load(); }));
    consumer.requestStop(); // releases the batch if the case has failed on the way
    submitter.join();
    REQUIRE(both);
}
