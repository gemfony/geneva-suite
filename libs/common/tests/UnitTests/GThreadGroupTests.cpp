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
 * @brief The tests of GThreadGroup, the group of threads that is joined as a whole: creation,
 * adding a thread, join_all(), creation from several threads, and that no thread starts when the
 * group cannot make room for it.
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <latch>
#include <memory>
#include <new>
#include <thread>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/concurrency/GThreadGroup.hpp"
#include "weft/testing/GAllocationHook.hpp"

using namespace Gem::Common;
using namespace Gem::Common::Concurrency;
using namespace std::chrono_literals;
using Gem::Weft::Testing::GAllocationControl;
using Gem::Weft::Testing::setAllocationControl;

// ---------------------------------------------------------------------------
// Empty group

TEST_CASE("GThreadGroup: empty group reports size 0 and joins cleanly", "[common][thread-group]") {
    GThreadGroup g;
    CHECK(g.size() == 0);
    CHECK_NOTHROW(g.join_all());
}

// ---------------------------------------------------------------------------
// create_thread / create_threads / join_all

TEST_CASE(
    "GThreadGroup::create_threads spawns N threads with the same callable",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<int> counter{0};
    constexpr std::size_t N = 8;

    g.create_threads([&counter] { ++counter; }, N);
    CHECK(g.size() == N);

    g.join_all();
    CHECK(counter.load() == static_cast<int>(N));
}

// ---------------------------------------------------------------------------
// create_thread runs the callable and returns a joinable handle.

TEST_CASE(
    "GThreadGroup::create_thread runs the callable and returns a joinable handle",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<int> counter{0};

    std::jthread const &t = g.create_thread([&counter] { ++counter; });
    CHECK(g.size() == 1);
    // The handle is a live jthread; until we join it is joinable.
    CHECK(t.joinable());

    // The group owns the thread, and it stays in place when the group grows
    g.create_threads([] {}, 100);
    CHECK(t.joinable());

    g.join_all();
    CHECK_FALSE(t.joinable());
    CHECK(counter.load() == 1);
}

// ---------------------------------------------------------------------------
// add_thread: takes an externally constructed std::jthread

TEST_CASE(
    "GThreadGroup::add_thread ignores an empty jthread and takes a pre-built thread",
    "[common][thread-group]"
) {
    GThreadGroup g;

    g.add_thread(std::jthread());
    CHECK(g.size() == 0);

    std::atomic<int> counter{0};
    g.add_thread(std::jthread([&counter] { ++counter; }));
    CHECK(g.size() == 1);

    g.join_all();
    CHECK(counter.load() == 1);
}

// ---------------------------------------------------------------------------
// join_all leaves all handles non-joinable and the group can be re-used.

TEST_CASE(
    "GThreadGroup::join_all leaves no joinable threads and the group "
    "can be re-used",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<int> counter{0};

    std::jthread const &a = g.create_thread([&counter] { ++counter; });
    std::jthread const &b = g.create_thread([&counter] { ++counter; });
    CHECK(g.size() == 2);

    g.join_all();
    CHECK_FALSE(a.joinable());
    CHECK_FALSE(b.joinable());
    CHECK(counter.load() == 2);

    // Re-use: the group keeps the (now joined) handles but accepts more work.
    std::jthread const &c = g.create_thread([&counter] { ++counter; });
    CHECK(g.size() == 3);

    g.join_all();
    CHECK_FALSE(c.joinable());
    CHECK(counter.load() == 3);
}

// ---------------------------------------------------------------------------
// size() under sequential creation.

TEST_CASE("GThreadGroup::size reflects sequential creation", "[common][thread-group]") {
    GThreadGroup g;
    std::atomic<int> counter{0};
    constexpr std::size_t N = 5;

    for(std::size_t i = 0; i < N; ++i) {
        g.create_thread([&counter] { ++counter; });
        CHECK(g.size() == i + 1);
    }

    g.join_all();
    CHECK(counter.load() == static_cast<int>(N));
}

// ---------------------------------------------------------------------------
// Concurrency: many threads call create_thread on one group concurrently.
// TSan-friendly: workers do not touch Catch2 macros; we assert on the main
// thread once every driver has joined.

TEST_CASE(
    "GThreadGroup::create_thread is safe under concurrent creation",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<int> counter{0};
    constexpr std::size_t K_DRIVERS = 8;
    constexpr std::size_t K_PER_DRIVER = 8;

    // A gate so the drivers start hammering create_thread at roughly the
    // same time, maximising contention without using sleeps.
    std::latch go{1};

    std::vector<std::jthread> drivers;
    drivers.reserve(K_DRIVERS);
    for(std::size_t d = 0; d < K_DRIVERS; ++d) {
        drivers.emplace_back([&] {
            go.wait();
            for(std::size_t i = 0; i < K_PER_DRIVER; ++i) {
                g.create_thread([&counter] { ++counter; });
            }
        });
    }

    go.count_down();
    for(auto &d : drivers) {
        d.join();
    }

    // All creations are done; size must be exact.
    CHECK(g.size() == K_DRIVERS * K_PER_DRIVER);

    g.join_all();
    CHECK(counter.load() == static_cast<int>(K_DRIVERS * K_PER_DRIVER));
}

// ---------------------------------------------------------------------------
// The room for a thread is made before it is started: a group that cannot grow starts no thread
// (it would otherwise be started and then joined by the destructor of its handle, inside
// create_thread()). This executable replaces the global allocation functions (the allocation hook),
// so that the growth of the group can be made to fail.

TEST_CASE(
    "GThreadGroup::create_thread starts no thread when the group cannot make room for it",
    "[common][thread-group]"
) {
    GThreadGroup g;
    for(int i = 0; i < 4; ++i) {
        g.create_thread([] {});
    }
    REQUIRE(g.size() == 4);

    // Four handles fill a capacity of four; the fifth makes the group grow to eight. The thread's
    // own state is larger than eight handles, so only the growth of the group has this size.
    std::atomic<bool> started{false};
    const std::array<char, 512> ballast{};
    constexpr std::size_t GROWTH = 8 * sizeof(std::unique_ptr<std::jthread>);
    setAllocationControl(
        GAllocationControl{.counting = true, .min_size = GROWTH, .max_size = GROWTH, .failing = 1}
    );
    CHECK_THROWS_AS(
        g.create_thread([&started, ballast] { started.store(not ballast.empty()); }),
        std::bad_alloc
    );
    setAllocationControl(GAllocationControl{});

    std::this_thread::sleep_for(50ms);
    CHECK_FALSE(started.load());
    CHECK(g.size() == 4);

    // The group is usable afterwards
    g.create_thread([&started] { started.store(true); });
    g.join_all();
    CHECK(started.load());
    CHECK(g.size() == 5);
}

TEST_CASE(
    "GThreadGroup::add_thread leaves the thread to its caller when the group cannot take it",
    "[common][thread-group]"
) {
    // Guards against a call that hangs: a thread destroyed on the way out of a failed call is joined,
    // here one that waits for its caller. It gives up after 5 s, so that a red ends.
    for(std::size_t const failing :
        {1UZ, 2UZ}) { // each allocation of the call: the handle, the growth
        INFO("allocation " << failing << " fails");
        GThreadGroup g;
        for(int i = 0; i < 4; ++i) { // four handles fill a capacity of four
            g.create_thread([] {});
        }
        std::atomic<bool> released{false};
        std::jthread waiting([&released] {
            auto const deadline = std::chrono::steady_clock::now() + 5s;
            while(not released.load() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(1ms);
            }
        });

        auto const start = std::chrono::steady_clock::now();
        setAllocationControl(GAllocationControl{.counting = true, .failing = failing});
        CHECK_THROWS_AS(g.add_thread(std::move(waiting)), std::bad_alloc);
        setAllocationControl(GAllocationControl{});
        CHECK(std::chrono::steady_clock::now() - start < 2s);
        // NOLINTNEXTLINE(bugprone-use-after-move): the failed call did not take the thread
        CHECK(waiting.joinable());
        CHECK(g.size() == 4);

        // The caller releases the thread, and the group takes it when there is room
        released.store(true);
        // NOLINTNEXTLINE(bugprone-use-after-move): see above
        g.add_thread(std::move(waiting));
        CHECK(g.size() == 5);
        g.join_all();
    }
}

// ---------------------------------------------------------------------------
// jthread auto-join safety: a group destroyed WITHOUT an explicit join_all()
// must not crash. With std::thread the shared handle would std::terminate on
// destruction; std::jthread joins automatically. The workers are short and
// self-terminating, so destruction is fast.

TEST_CASE("GThreadGroup destroyed without join_all auto-joins cleanly", "[common][thread-group]") {
    std::atomic<int> counter{0};

    CHECK_NOTHROW([&] {
        GThreadGroup g;
        g.create_threads([&counter] { ++counter; }, 4);
        // Intentionally NO join_all(): leaving this scope destroys the group
        // and the contained std::jthreads auto-join.
    }());

    // Every worker ran to completion before its jthread destructor returned.
    CHECK(counter.load() == 4);
}

// ---------------------------------------------------------------------------
// join_all waits for in-flight work.

TEST_CASE(
    "GThreadGroup::join_all blocks until in-flight work completes",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<bool> done{false};

    g.create_thread([&done] {
        std::this_thread::sleep_for(20ms);
        done.store(true);
    });

    // Pre-join, the worker should still be executing (small but real delay).
    g.join_all();
    CHECK(done.load());
}

TEST_CASE(
    "GThreadGroup::join_all from a thread of the group is refused",
    "[common][thread-group]"
) {
    // A thread of the group that calls join_all() is refused, instead of joining itself (a
    // std::system_error)
    GThreadGroup group;
    std::latch go{1};
    std::atomic<int> outcome{0}; // 1: refused with GException, 2: another exception, 3: returned
    group.create_thread([&group, &go, &outcome] {
        go.wait(); // until the thread is in the group
        try {
            group.join_all();
            outcome.store(3);
        }
        catch(GException const &) {
            outcome.store(1);
        }
        catch(...) {
            outcome.store(2);
        }
    });
    go.count_down();
    while(outcome.load() == 0) {
        std::this_thread::yield();
    }
    group.join_all();
    CHECK(outcome.load() == 1);
}
