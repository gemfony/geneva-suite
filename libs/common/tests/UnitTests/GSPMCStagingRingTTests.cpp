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
 * @brief The tests of GSPMCStagingRingT, the ring of pools that a background producer fills with
 * words (hap's random numbers) while readers claim chunks without a lock. The cases pin the fill,
 * the claims, and that concurrent readers only ever see filled words. A red means a reader gets
 * words that were never filled.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <latch>
#include <thread>
#include <type_traits>
#include <vector>

#include "common/concurrency/GSPMCStagingRingT.hpp"

using namespace Gem::Common::Concurrency;

namespace {

// Small geometry keeps the tests fast: 8 words/chunk, 4 chunks/pool, 4 pools.
constexpr std::size_t K_CHUNK_WORDS = 8;
constexpr std::size_t K_CHUNKS_PER_POOL = 4;
constexpr int K_N_POOLS = 4;
using Ring = GSPMCStagingRingT<K_CHUNK_WORDS, K_CHUNKS_PER_POOL, K_N_POOLS>;

constexpr std::uint64_t K_SENTINEL = 0xA5A5A5A5DEADBEEFULL;

/**
 * @brief A fill that paints every word of a pool with the same sentinel. With this fill EVERY word
 * any reader ever claims must equal the sentinel: an older (stale) generation was painted the same,
 * and a torn old-or-new word mixes two sentinels -- still the sentinel. So any non-sentinel word is a
 * genuine bug (garbage, an offset outside the pools, uninitialised memory), giving a zero-flake
 * validity oracle. A wrong offset inside the pools reads the sentinel too; the offsets are checked by
 * the case of consecutive claims. A chunk handed out twice is accepted by design (see the class), so
 * the concurrent case does not and cannot check that chunks are unique.
 */
void sentinelFill(std::uint64_t *dst, std::size_t n) {
    for(std::size_t i = 0; i < n; ++i) {
        dst[i] = K_SENTINEL;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE("GSPMCStagingRingT: non-copyable and non-movable", "[common][spmc-ring]") {
    static_assert(not std::is_copy_constructible_v<Ring>);
    static_assert(not std::is_move_constructible_v<Ring>);
    static_assert(not std::is_copy_assignable_v<Ring>);
    static_assert(not std::is_move_assignable_v<Ring>);
}

// ---------------------------------------------------------------------------
// The injected fill runs for the initial generations at construction.

TEST_CASE(
    "GSPMCStagingRingT: the fill callback populates the initial generations",
    "[common][spmc-ring]"
) {
    std::atomic<int> fill_calls{0};
    {
        Ring const ring([&fill_calls](std::uint64_t *dst, std::size_t n) {
            fill_calls.fetch_add(1, std::memory_order_relaxed);
            for(std::size_t i = 0; i < n; ++i) {
                dst[i] = K_SENTINEL;
            }
        });
        // The constructor fills NPools generations before the producer thread even starts.
        CHECK(fill_calls.load() >= K_N_POOLS);
    }
}

// ---------------------------------------------------------------------------
// Single-threaded read paths agree and are valid.

TEST_CASE(
    "GSPMCStagingRingT: claimSpan and copyChunkInto both yield filled words",
    "[common][spmc-ring]"
) {
    Ring ring(sentinelFill);

    for(int c = 0; c < 32; ++c) {
        const std::uint64_t *span = ring.claimSpan();
        for(std::size_t i = 0; i < K_CHUNK_WORDS; ++i) {
            CHECK(span[i] == K_SENTINEL);
        }

        std::uint64_t buf[K_CHUNK_WORDS] = {0};
        ring.copyChunkInto(buf);
        for(unsigned long const i : buf) {
            CHECK(i == K_SENTINEL);
        }
    }
}

// ---------------------------------------------------------------------------
// Distinct chunks within one pool decode to distinct, non-overlapping memory.

TEST_CASE(
    "GSPMCStagingRingT: consecutive claims advance through distinct chunk slots",
    "[common][spmc-ring]"
) {
    // A fill that paints each word with its absolute index within the pool, so we can see the offset
    // decode walk chunk slots 0,1,2,... within a pool (each generation re-paints the same pattern).
    auto const index_fill = [](std::uint64_t *dst, std::size_t n) {
        for(std::size_t i = 0; i < n; ++i) {
            dst[i] = i;
        }
    };
    Ring ring(index_fill);

    // The first K_CHUNKS_PER_POOL claims map to offsets 0, W, 2W, ... within generation-0's pool.
    for(std::size_t chunk = 0; chunk < K_CHUNKS_PER_POOL; ++chunk) {
        const std::uint64_t *span = ring.claimSpan();
        const std::uint64_t expected_base = chunk * K_CHUNK_WORDS;
        for(std::size_t i = 0; i < K_CHUNK_WORDS; ++i) {
            // Words are consecutive within the chunk and start at the chunk's offset in the pool.
            REQUIRE(span[i] == expected_base + i);
        }
    }
}

// ---------------------------------------------------------------------------
// Many concurrent readers: every claimed word is valid; the ring never tears or hangs.

// NOLINTNEXTLINE(readability-function-size) -- one coherent concurrency stress-test kernel (spawns reader threads sharing atomics + the ring under test, joins, then asserts); splitting would only scatter the tightly-coupled thread lambdas
TEST_CASE(
    "GSPMCStagingRingT: concurrent readers only ever see valid words",
    "[common][spmc-ring][concurrency]"
) {
    Ring ring(sentinelFill);

    constexpr int K_READERS = 8;
    constexpr int K_CLAIMS_PER_READER = 50000;
    std::atomic<long> bad{0};
    std::latch go{1};

    std::vector<std::thread> readers;
    readers.reserve(K_READERS);
    for(int r = 0; r < K_READERS; ++r) {
        // Half the readers use the in-place span, half copy out -- exercise both read modes.
        const bool copy_out = (r % 2 == 0);
        readers.emplace_back([&ring, &bad, &go, copy_out] {
            go.wait();
            std::uint64_t buf[K_CHUNK_WORDS];
            for(int c = 0; c < K_CLAIMS_PER_READER; ++c) {
                if(copy_out) {
                    ring.copyChunkInto(buf);
                    for(unsigned long long const w : buf) {
                        if(w != K_SENTINEL) {
                            bad.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
                else {
                    const std::uint64_t *span = ring.claimSpan();
                    for(std::size_t i = 0; i < K_CHUNK_WORDS; ++i) {
                        if(span[i] != K_SENTINEL) {
                            bad.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
            }
        });
    }

    go.count_down();
    for(auto &t : readers) {
        t.join();
    }

    CHECK(bad.load() == 0);
}
