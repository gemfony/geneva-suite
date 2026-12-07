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
 * @brief The tests of GThreadPoolAsio, which runs Boost.Asio code (courtier's networking) on
 * common's thread pool: posting and dispatch, move-only handlers, executors, the worker count,
 * strands that run one handler at a time in order, and the destruction with handlers queued. A
 * strand that lets two handlers overlap corrupts the state of a network session; a red means that
 * or lost handlers.
 */

// Standard headers go here
#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// Boost headers go here
#include <boost/asio/dispatch.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "common/concurrency/GThreadPoolAsio.hpp"

using Gem::Common::Concurrency::GCompletionLatch;
using Gem::Common::Concurrency::GThreadPool;
using Gem::Common::Concurrency::GThreadPoolAsio;
using namespace std::chrono_literals;

namespace {
/// The time a test waits for a handler before it fails (never reached when the code is right)
constexpr auto WAIT_LIMIT = 30s;
} // namespace

/******************************************************************************/

TEST_CASE(
    "A handler posted through GThreadPoolAsio runs on a worker of the pool",
    "[common][thread-pool-asio]"
) {
    GThreadPoolAsio pool(2);
    std::promise<bool> on_worker;
    std::promise<std::thread::id> where;
    auto on_worker_f = on_worker.get_future();
    auto where_f = where.get_future();
    boost::asio::post(pool, [&on_worker, &where] {
        on_worker.set_value(GThreadPool::inWorkerThread());
        where.set_value(std::this_thread::get_id());
    });
    REQUIRE(on_worker_f.wait_for(WAIT_LIMIT) == std::future_status::ready);
    CHECK(on_worker_f.get());
    CHECK(where_f.get() != std::this_thread::get_id());
}

TEST_CASE(
    "dispatch() on GThreadPoolAsio does not run the handler inline",
    "[common][thread-pool-asio]"
) {
    GThreadPoolAsio pool(1);
    std::promise<std::thread::id> where;
    auto where_f = where.get_future();
    boost::asio::dispatch(pool.get_executor(), [&where] {
        where.set_value(std::this_thread::get_id());
    });
    REQUIRE(where_f.wait_for(WAIT_LIMIT) == std::future_status::ready);
    CHECK(where_f.get() != std::this_thread::get_id());
}

TEST_CASE(
    "A move-only handler compiles and runs on GThreadPoolAsio",
    "[common][thread-pool-asio]"
) {
    GThreadPoolAsio pool(1);
    std::promise<int> seen;
    auto seen_f = seen.get_future();
    boost::asio::post(pool, [value = std::make_unique<int>(7), &seen] { seen.set_value(*value); });
    REQUIRE(seen_f.wait_for(WAIT_LIMIT) == std::future_status::ready);
    CHECK(seen_f.get() == 7);
}

TEST_CASE(
    "Executors of GThreadPoolAsio compare equal only for the same pool",
    "[common][thread-pool-asio]"
) {
    GThreadPoolAsio a(1);
    GThreadPoolAsio b(1);
    CHECK(a.get_executor() == a.get_executor());
    CHECK(a.get_executor() != b.get_executor());
}

/** Three handlers that wait for each other all arrive only if the pool runs three workers. */
TEST_CASE("GThreadPoolAsio starts the number of workers asked for", "[common][thread-pool-asio]") {
    GThreadPoolAsio pool(3);
    GCompletionLatch arrived(3);
    GCompletionLatch release(1);
    for(int i = 0; i < 3; ++i) {
        boost::asio::post(pool, [&arrived, &release] {
            arrived.count_down();
            release.wait();
        });
    }
    CHECK(arrived.wait_for(WAIT_LIMIT));
    release.count_down();
}

/******************************************************************************/

TEST_CASE(
    "A strand on GThreadPoolAsio runs its handlers one at a time and in order",
    "[common][thread-pool-asio]"
) {
    constexpr std::size_t N_POSTERS = 4;
    constexpr std::size_t N_PER_POSTER = 500;
    GThreadPoolAsio pool(4);
    auto strand = boost::asio::make_strand(pool);

    std::atomic<int> inside{0};          // handlers running at this moment
    std::atomic<bool> overlapped{false}; // two handlers ran at the same time
    // Per poster: the number of its last handler (strand only)
    std::vector<std::size_t> last(N_POSTERS, 0);
    bool out_of_order = false; // strand only
    GCompletionLatch done(N_POSTERS * N_PER_POSTER);

    // Handler i of poster p
    auto const handle = [&](std::size_t p, std::size_t i) {
        if(inside.fetch_add(1) != 0) {
            overlapped = true;
        }
        // Unsynchronised on purpose: the strand is what makes this safe (TSan sees it)
        if(last[p] + 1 != i) {
            out_of_order = true;
        }
        last[p] = i;
        std::this_thread::yield(); // widen the window in which an overlap would show
        inside.fetch_sub(1);
        done.count_down();
    };

    std::vector<std::jthread> posters;
    posters.reserve(N_POSTERS);
    for(std::size_t p = 0; p < N_POSTERS; ++p) {
        posters.emplace_back([&, p] {
            for(std::size_t i = 1; i <= N_PER_POSTER; ++i) {
                boost::asio::post(strand, [&handle, p, i] { handle(p, i); });
            }
        });
    }
    posters.clear(); // joins
    done.wait();
    CHECK_FALSE(overlapped.load());
    CHECK_FALSE(out_of_order);
}

TEST_CASE(
    "A handler posted to a strand from inside one of its handlers runs after it and not inline",
    "[common][thread-pool-asio]"
) {
    GThreadPoolAsio pool(2);
    auto strand = boost::asio::make_strand(pool);
    std::mutex m;
    std::vector<int> order;
    std::promise<void> finished;
    auto const finished_f = finished.get_future();
    boost::asio::post(strand, [&] {
        boost::asio::post(strand, [&] {
            {
                const std::scoped_lock lk(m);
                order.push_back(2);
            }
            finished.set_value();
        });
        const std::scoped_lock lk(m);
        order.push_back(1);
    });
    REQUIRE(finished_f.wait_for(WAIT_LIMIT) == std::future_status::ready);
    const std::scoped_lock lk(m);
    CHECK(order == std::vector<int>{1, 2});
}

/******************************************************************************/

TEST_CASE(
    "Destroying GThreadPoolAsio with handlers queued runs them and then joins the workers",
    "[common][thread-pool-asio]"
) {
    constexpr int N_QUEUED = 50;
    auto pool = std::make_unique<GThreadPoolAsio>(1);
    std::promise<void> release;
    std::promise<void> blocking;
    auto const release_f = release.get_future().share();
    std::atomic<int> ran{0};
    // The only worker is held, so the handlers below stay queued
    boost::asio::post(*pool, [release_f, &blocking] {
        blocking.set_value();
        release_f.wait();
    });
    blocking.get_future().wait();
    for(int i = 0; i < N_QUEUED; ++i) {
        boost::asio::post(*pool, [&ran] { ran.fetch_add(1); });
    }
    std::jthread destroyer([&pool] { pool.reset(); });
    // Gives the destructor time to close the queue. The pool shows no state to wait on, so this
    // makes the path likely, not certain: under load the destructor may come after the release, the
    // case then checks a plain drain, and it never turns red for that reason.
    std::this_thread::sleep_for(50ms);
    CHECK(ran.load() == 0);
    release.set_value();
    destroyer.join();
    CHECK(ran.load() == N_QUEUED);
}
