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
 * adding a thread, join_all() and the request to stop, calls from several threads and from threads of
 * the group, and that a call that fails starts or takes no thread.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <latch>
#include <memory>
#include <new>
#include <stdexcept>
#include <stop_token>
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
// No memory: this executable replaces the global allocation functions (the allocation hook), so that
// every allocation of a call can be made to fail, one after the other, until the call succeeds.

TEST_CASE(
    "GThreadGroup::create_thread starts no thread when one of its allocations fails",
    "[common][thread-group]"
) {
    GThreadGroup g;
    g.create_threads([] {}, 4);
    std::atomic<int> started{0};

    std::size_t n_failed = 0;
    for(bool created = false; not created;) {
        REQUIRE(n_failed < 20);
        setAllocationControl(GAllocationControl{.counting = true, .failing = n_failed + 1});
        try {
            g.create_thread([&started] { ++started; });
            created = true;
        }
        catch(std::bad_alloc const &) {
            ++n_failed;
        }
        setAllocationControl(GAllocationControl{});
        if(not created) {
            CHECK(g.size() == 4);
        }
    }

    // The element of the group and the state of the thread at least
    CHECK(n_failed >= 2);
    CHECK(g.size() == 5);
    g.join_all();
    std::this_thread::sleep_for(20ms); // a thread outside the group would have run by now
    CHECK(started.load() == 1);
}

TEST_CASE(
    "GThreadGroup::add_thread leaves the thread to its caller when the group cannot take it",
    "[common][thread-group]"
) {
    // Guards against a call that hangs: a thread destroyed on the way out of a failed call is joined,
    // here one that waits for its caller. It gives up after 5 s, so that a red ends.
    GThreadGroup g;
    g.create_threads([] {}, 4);
    std::atomic<bool> released{false};
    std::jthread waiting([&released] {
        auto const deadline = std::chrono::steady_clock::now() + 5s;
        while(not released.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(1ms);
        }
    });
    auto const id = waiting.get_id();

    auto const start = std::chrono::steady_clock::now();
    std::size_t n_failed = 0;
    while(waiting.joinable()) {
        REQUIRE(n_failed < 20);
        setAllocationControl(GAllocationControl{.counting = true, .failing = n_failed + 1});
        try {
            g.add_thread(std::move(waiting));
        }
        catch(std::bad_alloc const &) {
            ++n_failed;
        }
        setAllocationControl(GAllocationControl{});
        // NOLINTNEXTLINE(bugprone-use-after-move): a failed call does not take the thread
        CHECK((waiting.get_id() == id) == (g.size() == 4));
    }
    CHECK(std::chrono::steady_clock::now() - start < 2s);
    CHECK(n_failed >= 1);
    CHECK(g.size() == 5);

    released.store(true);
    g.join_all();
}

// ---------------------------------------------------------------------------
// What the thread runs

TEST_CASE(
    "GThreadGroup::create_thread passes on its arguments and those that can only be moved",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<int> sum{0};
    int by_reference = 0;

    g.create_thread(
        [&sum](std::unique_ptr<int> const &p, int i, int &ref) {
            sum += *p + i;
            ref = 7;
        },
        std::make_unique<int>(40),
        2,
        std::ref(by_reference)
    );
    g.create_thread([&sum, p = std::make_unique<int>(100)] { sum += *p; });
    // With a stop token in front of its arguments
    g.create_thread(
        [&sum](std::stop_token const &token, int i) { sum += token.stop_possible() ? i : 0; },
        1000
    );

    g.join_all();
    CHECK(sum.load() == 1142);
    CHECK(by_reference == 7);
}

namespace {
/** A callable whose copy number `failing` throws; the copies share the counts */
struct ThrowsWhenCopied {
    std::atomic<int> *copies;
    std::atomic<int> *runs;
    int failing;

    ThrowsWhenCopied(std::atomic<int> &count_copies, std::atomic<int> &count_runs, int failing_copy)
      : copies(&count_copies)
      , runs(&count_runs)
      , failing(failing_copy) {
    }
    ~ThrowsWhenCopied() = default;
    ThrowsWhenCopied(ThrowsWhenCopied const &cp)
      : copies(cp.copies)
      , runs(cp.runs)
      , failing(cp.failing) {
        if(++*copies == failing) {
            throw std::runtime_error("this copy fails");
        }
    }
    ThrowsWhenCopied(ThrowsWhenCopied &&) = default;
    ThrowsWhenCopied &operator=(ThrowsWhenCopied const &) = delete;
    ThrowsWhenCopied &operator=(ThrowsWhenCopied &&) = delete;

    void operator()() const {
        ++*runs;
    }
};
} // namespace

TEST_CASE(
    "GThreadGroup: a callable that cannot be copied into its thread leaves the group as it was",
    "[common][thread-group]"
) {
    std::atomic<int> copies{0};
    std::atomic<int> runs{0};
    GThreadGroup g;

    ThrowsWhenCopied const first(copies, runs, 1);
    CHECK_THROWS_AS(g.create_thread(first), std::runtime_error);
    CHECK(g.size() == 0);
    CHECK_NOTHROW(g.join_all());

    // create_threads(): those started before the failure stay, and all of them run
    copies = 0;
    ThrowsWhenCopied const third(copies, runs, 3);
    CHECK_THROWS_AS(g.create_threads(third, 8), std::runtime_error);
    std::size_t const n_started = g.size();
    CHECK(n_started < 8);
    g.join_all();
    CHECK(runs.load() == static_cast<int>(n_started));

    // The group is usable afterwards
    g.create_thread([&runs] { runs = 100; });
    g.join_all();
    CHECK(runs.load() == 100);
}

// ---------------------------------------------------------------------------
// join_all() and the request to stop

TEST_CASE(
    "GThreadGroup::join_all asks every thread to stop before it waits for one",
    "[common][thread-group]"
) {
    // Each thread ends only when all have seen the request; a join between two requests would wait for
    // the one that was not asked. It gives up after 10 s, so that a red ends.
    constexpr int N = 6;
    GThreadGroup g;
    std::atomic<int> n_asked{0};
    std::atomic<int> n_gave_up{0};
    g.create_threads(
        [&](std::stop_token const &token) {
            auto const deadline = std::chrono::steady_clock::now() + 10s;
            bool counted = false;
            while(n_asked.load() < N) {
                if(token.stop_requested() && not counted) {
                    counted = true;
                    ++n_asked;
                }
                if(std::chrono::steady_clock::now() > deadline) {
                    ++n_gave_up;
                    return;
                }
                std::this_thread::sleep_for(100us);
            }
        },
        N
    );
    g.join_all();
    CHECK(n_asked.load() == N);
    CHECK(n_gave_up.load() == 0);
}

TEST_CASE(
    "GThreadGroup: one thread is asked to stop through the reference to it",
    "[common][thread-group]"
) {
    GThreadGroup g;
    std::atomic<bool> first_ended{false};
    std::atomic<bool> second_asked{true};
    std::latch second_may_look{1};
    std::latch second_looked{1};

    std::jthread &first = g.create_thread([&first_ended](std::stop_token const &token) {
        while(not token.stop_requested()) {
            std::this_thread::sleep_for(100us);
        }
        first_ended = true;
    });
    g.create_thread([&](std::stop_token const &token) {
        second_may_look.wait();
        second_asked = token.stop_requested();
        second_looked.count_down();
    });

    first.request_stop();
    first.join();
    CHECK(first_ended.load());
    second_may_look.count_down();
    second_looked.wait();
    CHECK_FALSE(second_asked.load()); // the request went to the first alone
    CHECK(g.size() == 2);             // the joined thread still counts
    CHECK_NOTHROW(g.join_all());      // skips the joined thread
    CHECK_NOTHROW(g.join_all());      // and all of them
}

TEST_CASE("GThreadGroup: a refused join_all asks no thread to stop", "[common][thread-group]") {
    GThreadGroup g;
    std::latch go{1};
    std::latch tried{1};
    std::atomic<bool> refused{false};
    std::atomic<bool> asked{true};
    g.create_thread([&](std::stop_token const &token) {
        go.wait();
        try {
            g.join_all();
        }
        catch(GException const &) {
            refused = true;
        }
        asked = token.stop_requested();
        tried.count_down();
    });
    go.count_down();
    tried.wait();
    CHECK(refused.load());
    CHECK_FALSE(asked.load());
    g.join_all();
}

// ---------------------------------------------------------------------------
// Calls from the threads of the group, and from several threads at once

TEST_CASE(
    "GThreadGroup: threads of the group add threads while join_all waits for them",
    "[common][thread-group]"
) {
    // join_all() must not hold the lock while it waits, or the call from inside waits for ever
    GThreadGroup g;
    std::atomic<int> n_run{0};
    constexpr int N = 4;
    g.create_threads(
        [&](std::stop_token const &token) {
            while(not token.stop_requested()) { // until join_all() is on its way
                std::this_thread::sleep_for(100us);
            }
            g.create_thread([&n_run] { ++n_run; });
            g.add_thread(std::jthread([&n_run] { ++n_run; }));
            ++n_run;
        },
        N
    );
    g.join_all();
    CHECK(g.size() == std::size_t{3} * N);
    g.join_all(); // the threads that came while the first call waited
    CHECK(n_run.load() == 3 * N);
}

namespace {
/**
 * @brief Creates and adds threads that count themselves, and checks that the group grew by them
 * @param g The group @param n_pairs How many threads are created and how many are added
 * @param n_run Counts the threads that ran @return How often the size was too small
 */
int growGroup(GThreadGroup &g, int n_pairs, std::atomic<int> &n_run) {
    int n_wrong = 0;
    for(int i = 0; i < n_pairs; ++i) {
        std::size_t const before = g.size();
        g.create_thread([&n_run] { ++n_run; });
        g.add_thread(std::jthread([&n_run] { ++n_run; }));
        if(g.size() < before + 2) { // other threads may have added more, none removes one
            ++n_wrong;
        }
    }
    return n_wrong;
}
} // namespace

TEST_CASE(
    "GThreadGroup: threads are created and added and counted and joined at the same time",
    "[common][thread-group]"
) {
    constexpr int K_DRIVERS = 6;
    constexpr int K_PAIRS = 25;
    constexpr int TOTAL = 2 * K_DRIVERS * K_PAIRS;
    GThreadGroup g;
    std::atomic<int> n_run{0};
    std::atomic<int> n_wrong{0};
    std::latch go{1};
    {
        std::jthread const joiner([&](std::stop_token const &token) {
            go.wait();
            while(not token.stop_requested()) {
                g.join_all();
            }
        });
        std::vector<std::jthread> drivers;
        drivers.reserve(K_DRIVERS);
        for(int d = 0; d < K_DRIVERS; ++d) {
            drivers.emplace_back([&] {
                go.wait();
                n_wrong += growGroup(g, K_PAIRS, n_run);
            });
        }
        go.count_down();
    } // the drivers end first, then the joiner: join_all() is called by one thread at a time
    g.join_all();
    CHECK(n_wrong.load() == 0);
    CHECK(g.size() == static_cast<std::size_t>(TOTAL));
    CHECK(n_run.load() == TOTAL);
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
