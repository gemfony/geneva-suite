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
 * @brief The tests of GMutableCellT, the cell of a handle that is replaced and read concurrently.
 * The cases pin get, set, getOrSet and clear, a single factory call under a race, and that a read
 * stays whole while another thread replaces the value.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <latch>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

#include "common/concurrency/GMutableCellT.hpp"

using namespace Gem::Common::Concurrency;

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE("GMutableCellT: non-copyable and non-movable", "[common][cell]") {
    using cell_type = GMutableCellT<std::shared_ptr<int>>;
    static_assert(not std::is_copy_constructible_v<cell_type>);
    static_assert(not std::is_copy_assignable_v<cell_type>);
    static_assert(not std::is_move_constructible_v<cell_type>);
    static_assert(not std::is_move_assignable_v<cell_type>);
    // What the cell can hold: a handle with an empty default; a plain int is not one
    static_assert(NullableHandle<std::shared_ptr<int>>);
    static_assert(NullableHandle<std::optional<int>>);
    static_assert(not NullableHandle<std::unique_ptr<int>>); // not copyable
    static_assert(not NullableHandle<std::vector<int>>);     // says nothing about being empty
}

// ---------------------------------------------------------------------------
// The four operations

TEST_CASE("GMutableCellT: the four operations get set getOrSet and clear", "[common][cell]") {
    GMutableCellT<std::shared_ptr<int>> cell;
    CHECK(cell.get() == nullptr); // empty after construction

    auto first = std::make_shared<int>(1);
    cell.set(first);
    CHECK(cell.get() == first);

    // set() replaces
    auto second = std::make_shared<int>(2);
    cell.set(second);
    CHECK(cell.get() == second);

    // getOrSet() on a full cell returns what it holds and does not call the factory
    int calls = 0;
    auto held = cell.getOrSet([&calls] {
        ++calls;
        return std::make_shared<int>(3);
    });
    CHECK(held == second);
    CHECK(calls == 0);

    // clear() empties; the released value lives on in the hands of its other owners
    std::weak_ptr<int> const watch = second;
    cell.clear();
    CHECK(cell.get() == nullptr);
    CHECK(not watch.expired()); // `second` still owns it
    second.reset();
    held.reset();
    CHECK(watch.expired()); // the cell no longer held a copy

    // getOrSet() on an empty cell calls the factory and keeps its value
    auto built = cell.getOrSet([&calls] {
        ++calls;
        return std::make_shared<int>(4);
    });
    CHECK(calls == 1);
    REQUIRE(built != nullptr);
    CHECK(*built == 4);
    CHECK(cell.get() == built);
}

TEST_CASE("GMutableCellT: a value read with get() survives a later clear()", "[common][cell]") {
    GMutableCellT<std::shared_ptr<int>> cell;
    cell.set(std::make_shared<int>(5));
    auto read = cell.get();
    cell.clear();
    REQUIRE(read != nullptr);
    CHECK(*read == 5);
}

TEST_CASE("GMutableCellT: a failed factory leaves the cell empty", "[common][cell]") {
    GMutableCellT<std::shared_ptr<int>> cell;
    CHECK_THROWS_AS(
        cell.getOrSet([]() -> std::shared_ptr<int> { throw std::runtime_error("no value"); }),
        std::runtime_error
    );
    CHECK(cell.get() == nullptr);

    // A factory that returns an empty value leaves the cell empty, so the next call tries again
    CHECK(cell.getOrSet([] { return std::shared_ptr<int>{}; }) == nullptr);
    CHECK(*cell.getOrSet([] { return std::make_shared<int>(6); }) == 6);
}

TEST_CASE("GMutableCellT: holds an optional", "[common][cell]") {
    GMutableCellT<std::optional<int>> cell;
    CHECK(not cell.get().has_value());
    CHECK(cell.getOrSet([] { return 7; }) == 7);
    cell.clear();
    CHECK(not cell.get().has_value());
}

// ---------------------------------------------------------------------------
// Concurrency (also run under ThreadSanitizer)

TEST_CASE("GMutableCellT: concurrent getOrSet calls the factory once", "[common][cell]") {
    GMutableCellT<std::shared_ptr<int>> cell;
    std::atomic<int> factory_calls{0};
    std::latch go{1};

    constexpr std::size_t N_THREADS = 16;
    std::vector<std::shared_ptr<int>> results(N_THREADS);
    std::vector<std::thread> threads;
    threads.reserve(N_THREADS);

    for(std::size_t t = 0; t < N_THREADS; ++t) {
        threads.emplace_back([&, t] {
            go.wait();
            results[t] = cell.getOrSet([&factory_calls] {
                factory_calls.fetch_add(1, std::memory_order_relaxed);
                return std::make_shared<int>(8);
            });
        });
    }
    go.count_down();
    for(auto &th : threads) {
        th.join();
    }

    CHECK(factory_calls.load() == 1);
    REQUIRE(results[0] != nullptr);
    for(const auto &r : results) {
        CHECK(r == results[0]); // every caller received the one value
    }
}

// Every vector is built whole before set(), so a missing lock shows here mostly as a crash, not as a
// torn read: the check below is a backstop, and the detector is the ThreadSanitizer build.
TEST_CASE("GMutableCellT: concurrent set get and clear keep every read whole", "[common][cell]") {
    GMutableCellT<std::shared_ptr<std::vector<int>>> cell;
    constexpr std::size_t N_ROUNDS = 2000;
    constexpr std::size_t N_ELEMENTS = 16;

    std::thread writer([&] {
        for(std::size_t i = 0; i < N_ROUNDS; ++i) {
            cell.set(std::make_shared<std::vector<int>>(N_ELEMENTS, static_cast<int>(i)));
            if(i % 3 == 0) {
                cell.clear();
            }
        }
    });

    std::atomic<std::size_t> torn{0};
    std::vector<std::thread> readers;
    readers.reserve(4);
    for(std::size_t r = 0; r < 4; ++r) {
        readers.emplace_back([&] {
            for(std::size_t i = 0; i < N_ROUNDS; ++i) {
                if(auto const v = cell.get();
                   (v != nullptr) && (v->size() != N_ELEMENTS or v->front() != v->back())) {
                    torn.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    writer.join();
    for(auto &th : readers) {
        th.join();
    }
    CHECK(torn.load() == 0);
}
