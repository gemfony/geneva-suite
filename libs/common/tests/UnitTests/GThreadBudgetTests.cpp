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

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/GLogger.hpp"
#include "common/concurrency/GThreadBudget.hpp"
#include "common/concurrency/GThreadPool.hpp"

using namespace Gem::Common::Concurrency;

// NOTE: threadBudget() is a process-global shared with every other pool alive in this test
// binary, so all assertions are DELTA-based against a baseline taken inside the test case.

/******************************************************************************/
// Reservation accounting

TEST_CASE(
    "GThreadBudget: reserve/release round-trip is delta-exact",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();
    const unsigned int base = budget.reserved();

    {
        auto const r = budget.reserve("test:a", 4, ThreadElasticity::ELASTIC);
        CHECK(r.granted() == 4);
        CHECK(budget.reserved() == base + 4);

        auto const r2 = budget.reserve("test:b", 3, ThreadElasticity::FIXED);
        CHECK(r2.granted() == 3);
        CHECK(budget.reserved() == base + 7);
    }

    CHECK(budget.reserved() == base);
}

TEST_CASE(
    "GThreadBudget: a reservation always grants at least one thread",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();
    auto const r = budget.reserve("test:zero", 0, ThreadElasticity::ELASTIC);
    CHECK(r.granted() == 1);
}

TEST_CASE(
    "GThreadBudget: moved-from handles release exactly once",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();
    const unsigned int base = budget.reserved();

    auto r = budget.reserve("test:move", 5, ThreadElasticity::ELASTIC);
    GThreadBudget::GReservation moved = std::move(r);
    CHECK(moved.granted() == 5);
    CHECK(budget.reserved() == base + 5);

    // Releasing a moved-from (empty) handle is a no-op
    r.release(); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move): what is tested
    CHECK(budget.reserved() == base + 5);

    moved.release();
    CHECK(budget.reserved() == base);
    moved.release(); // idempotent
    CHECK(budget.reserved() == base);
}

TEST_CASE(
    "GThreadBudget: oversubscribed() reflects the reserved total vs the hardware ceiling",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();

    // Reserve well past the ceiling; delta-safe because the handle releases at scope exit.
    auto const r = budget.reserve("test:huge", budget.ceiling() * 3 + 1, ThreadElasticity::FIXED);
    CHECK(budget.oversubscribed());
}

/******************************************************************************/
// What can throw, and the move assignment of a reservation

/**
 * reserved() (it locks a mutex) and ceiling() (it may log a warning on its first call) are not
 * noexcept, so an exception from either reaches the caller instead of std::terminate().
 */
TEST_CASE(
    "GThreadBudget: the queries that lock or log may throw",
    "[common][concurrency][thread-budget]"
) {
    auto const &budget = threadBudget();
    CHECK_FALSE(noexcept(budget.reserved()));
    CHECK_FALSE(noexcept(budget.ceiling()));
    CHECK_FALSE(noexcept(budget.oversubscribed()));
}

TEST_CASE(
    "GThreadBudget: move assignment releases the held reservation and takes over the other",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();
    const unsigned int base = budget.reserved();

    GThreadBudget::GReservation empty;
    CHECK(empty.granted() == 0);
    auto a = budget.reserve("test:assign-a", 2, ThreadElasticity::FIXED);
    auto b = budget.reserve("test:assign-b", 3, ThreadElasticity::ELASTIC);
    CHECK(budget.reserved() == base + 5);

    a = std::move(b); // a's 2 threads are returned, b's 3 move over
    CHECK(a.granted() == 3);
    // A moved-from handle is empty
    CHECK(b.granted() == 0); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK(budget.reserved() == base + 3);

    empty = std::move(a);
    CHECK(empty.granted() == 3);
    CHECK(budget.reserved() == base + 3);
    empty.release();
    CHECK(budget.reserved() == base);
}

/******************************************************************************/
// The budgeted GThreadPool constructor

TEST_CASE(
    "GThreadPool: the budgeted constructor reserves for the pool's lifetime",
    "[common][concurrency][thread-budget]"
) {
    auto const &budget = threadBudget();
    const unsigned int base = budget.reserved();

    {
        GThreadPool const pool("test:pool", 3, ThreadElasticity::ELASTIC);
        CHECK(pool.nThreads() == 3);
        CHECK(budget.reserved() == base + 3);
    }

    CHECK(budget.reserved() == base);
}

/******************************************************************************/
// Pure accounting: the budget never shrinks a grant

TEST_CASE(
    "GThreadBudget: a reservation is granted in full even when the budget is exhausted",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();

    // Exhaust the budget, then reserve again with either elasticity: the budget does
    // accounting and advice only, so the grant must still equal the request -- a pool is
    // never started smaller than it asked for.
    auto const filler =
        budget.reserve("test:filler", budget.ceiling() * 2, ThreadElasticity::FIXED);

    auto const elastic = budget.reserve("test:elastic", 5, ThreadElasticity::ELASTIC);
    CHECK(elastic.granted() == 5);

    auto const fixed = budget.reserve("test:fixed", 7, ThreadElasticity::FIXED);
    CHECK(fixed.granted() == 7);
}

/******************************************************************************/
// No message about the number of threads

namespace {

/** @brief A log target capturing every message routed to it */
struct CapturingTarget : Gem::Common::GBaseLogTarget {
    void log(const std::string &msg) const override {
        messages.push_back(msg);
    }
    void logWithSource(const std::string &msg, const std::string &) const override {
        messages.push_back(msg);
    }
    mutable std::vector<std::string> messages;
};

} // anonymous namespace

/**
 * The pools of a default single-process run -- an evaluation pool and an algorithm pool of one
 * thread per hardware thread, and the random-number producers -- reserve without any message,
 * although together they hold more threads than the hardware has.
 */
TEST_CASE(
    "GThreadBudget: the pools of a default run reserve without a message",
    "[common][concurrency][thread-budget]"
) {
    auto &budget = threadBudget();
    (void)budget.ceiling(); // a first call may log about the hardware threads; not under test

    auto const capture = std::make_shared<CapturingTarget>();
    GEM_LOGGER.addLogTarget(capture);
    {
        auto const consumer =
            budget.reserve("consumer:threads", budget.ceiling(), ThreadElasticity::ELASTIC);
        auto const algorithm = budget.reserve("oa:tp", budget.ceiling(), ThreadElasticity::ELASTIC);
        auto const producers = budget.reserve("hap:producers", 8, ThreadElasticity::ELASTIC);
        CHECK(budget.oversubscribed());
    }
    GEM_LOGGER.resetLogTargets();
    CHECK(capture->messages.empty());
}
