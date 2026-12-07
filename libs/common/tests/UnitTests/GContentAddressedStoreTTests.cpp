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
 * @brief The tests of GContentAddressedStoreT, the cache of the send-once wire: blobs by content
 * id, an LRU capacity, and per peer the ids it already holds. The cases pin the cache, the eviction
 * (which also drops the id from every peer), and internFor(), which caches and acknowledges in one
 * step. An acknowledgement of an evicted blob makes a sender refer to content it can no longer
 * send; a red means that or a lost blob.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <latch>
#include <string>
#include <thread>
#include <vector>

#include "common/concurrency/GContentAddressedStoreT.hpp"

using namespace Gem::Common::Concurrency;

namespace {
using Store = GContentAddressedStoreT<int, std::string, int>;
} // namespace

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE(
    "GContentAddressedStoreT: non-copyable and default-constructible",
    "[common][content-store]"
) {
    static_assert(std::is_default_constructible_v<Store>);
    static_assert(not std::is_copy_constructible_v<Store>);
    static_assert(not std::is_copy_assignable_v<Store>);
    static_assert(KeyedStore<Store, int, std::string>); // the blob face
}

// ---------------------------------------------------------------------------
// Blob store: set / contains / get

TEST_CASE("GContentAddressedStoreT: set/contains/get round-trip", "[common][content-store]") {
    Store s;
    CHECK(s.empty());
    CHECK(s.empty());
    CHECK_FALSE(s.contains(1));

    std::string out = "stale";
    CHECK_FALSE(s.get(1, out));
    CHECK(out == "stale"); // miss leaves out untouched

    s.set(1, "blob-1");
    CHECK(s.contains(1));
    CHECK(s.size() == 1);
    CHECK_FALSE(s.empty());
    REQUIRE(s.get(1, out));
    CHECK(out == "blob-1");
}

TEST_CASE(
    "GContentAddressedStoreT: set is idempotent and overwrites in place",
    "[common][content-store]"
) {
    Store s;
    s.set(1, "first");
    s.set(1, "second"); // same id -> overwrite, not a second entry
    CHECK(s.size() == 1);
    std::string out;
    REQUIRE(s.get(1, out));
    CHECK(out == "second");
}

// ---------------------------------------------------------------------------
// LRU capacity eviction + recency

TEST_CASE(
    "GContentAddressedStoreT: capacity bound evicts the least-recently-used",
    "[common][content-store]"
) {
    Store s;
    s.setCapacity(2);
    s.set(1, "a");
    s.set(2, "b");
    s.set(3, "c"); // exceeds cap 2 -> id 1 (oldest) evicted
    CHECK(s.size() == 2);
    CHECK_FALSE(s.contains(1));
    CHECK(s.contains(2));
    CHECK(s.contains(3));
}

TEST_CASE(
    "GContentAddressedStoreT: a get refreshes recency so the touched id survives",
    "[common][content-store]"
) {
    Store s;
    s.setCapacity(2);
    s.set(1, "a");
    s.set(2, "b"); // recency (MRU->LRU): 2, 1

    std::string out;
    REQUIRE(s.get(1, out));     // touch 1 -> recency: 1, 2
    s.set(3, "c");              // evict LRU == 2, not 1
    CHECK(s.contains(1));       // survived because it was touched
    CHECK_FALSE(s.contains(2)); // evicted
    CHECK(s.contains(3));
}

TEST_CASE(
    "GContentAddressedStoreT: shrinking the capacity evicts down immediately",
    "[common][content-store]"
) {
    Store s;
    s.set(1, "a");
    s.set(2, "b");
    s.set(3, "c");
    s.set(4, "d"); // unbounded so far
    CHECK(s.size() == 4);
    s.setCapacity(2); // shrink -> evicts the two LRU (1, 2)
    CHECK(s.size() == 2);
    CHECK(s.contains(3));
    CHECK(s.contains(4));
}

TEST_CASE("GContentAddressedStoreT: capacity 0 means unbounded", "[common][content-store]") {
    Store s;
    s.setCapacity(0);
    for(int i = 0; i < 1000; ++i) {
        s.set(i, "x");
    }
    CHECK(s.size() == 1000);
}

// ---------------------------------------------------------------------------
// Per-peer ack tracking

TEST_CASE("GContentAddressedStoreT: per-peer ack set/query/forget", "[common][content-store]") {
    Store s;
    CHECK_FALSE(s.peerHas(7, 1));
    CHECK(s.trackedPeers() == 0);

    s.markPeerHas(7, 1);
    s.markPeerHas(7, 2);
    s.markPeerHas(8, 1);
    CHECK(s.peerHas(7, 1));
    CHECK(s.peerHas(7, 2));
    CHECK(s.peerHas(8, 1));
    CHECK_FALSE(s.peerHas(8, 2));
    CHECK(s.trackedPeers() == 2);

    s.forgetPeer(7); // session 7 ended
    CHECK_FALSE(s.peerHas(7, 1));
    CHECK(s.peerHas(8, 1)); // peer 8 unaffected
    CHECK(s.trackedPeers() == 1);
}

TEST_CASE(
    "GContentAddressedStoreT: evicting a blob also clears it from every peer's ack set",
    "[common][content-store]"
) {
    // The critical invariant: after a blob is evicted, no peer may still be recorded as holding it --
    // otherwise the source would reference an id by content it can no longer answer (a deadlock).
    Store s;
    s.setCapacity(1);
    s.set(1, "a");
    s.markPeerHas(7, 1);
    s.markPeerHas(8, 1);
    REQUIRE(s.peerHas(7, 1));
    REQUIRE(s.peerHas(8, 1));

    s.set(2, "b"); // cap 1 -> id 1 evicted
    CHECK_FALSE(s.contains(1));
    CHECK_FALSE(s.peerHas(7, 1)); // ack cleared on eviction
    CHECK_FALSE(s.peerHas(8, 1));
}

TEST_CASE("GContentAddressedStoreT: clear resets blobs and acks", "[common][content-store]") {
    Store s;
    s.set(1, "a");
    s.markPeerHas(7, 1);
    s.clear();
    CHECK(s.empty());
    CHECK(s.trackedPeers() == 0);
    CHECK_FALSE(s.contains(1));
    CHECK_FALSE(s.peerHas(7, 1));
    CHECK(s.empty());

    // empty() counts blobs only: a peer's acknowledgement alone leaves the store empty.
    s.markPeerHas(7, 1);
    CHECK(s.empty());
}

// ---------------------------------------------------------------------------
// Concurrency: many threads set / get / mark must stay consistent and bounded.

TEST_CASE(
    "GContentAddressedStoreT: concurrent set/get/ack stays within the capacity",
    "[common][content-store][concurrency]"
) {
    Store s;
    constexpr int K_CAP = 64;
    s.setCapacity(K_CAP);

    constexpr int K_WRITERS = 4;
    constexpr int K_PER_WRITER = 500;
    std::latch go{1};
    std::vector<std::thread> ts;

    ts.reserve(K_WRITERS);
    for(int w = 0; w < K_WRITERS; ++w) {
        ts.emplace_back([w, &s, &go] {
            go.wait();
            for(int i = 0; i < K_PER_WRITER; ++i) {
                const int id = w * K_PER_WRITER + i;
                s.set(id, "v");
                s.markPeerHas(w, id);
                std::string out;
                (void)s.get(id, out); // may already be evicted under churn; just must not corrupt
            }
        });
    }

    go.count_down();
    for(auto &t : ts) {
        t.join();
    }

    // The capacity bound must hold no matter the interleaving. (The separate markPeerHas() after
    // set() may leave an acknowledgement of an evicted blob; internFor() below is the step that
    // does not.)
    CHECK(s.size() <= static_cast<std::size_t>(K_CAP));
}

// ---------------------------------------------------------------------------
// internFor: cache, acknowledge and decide in one step

TEST_CASE(
    "GContentAddressedStoreT: internFor caches a blob and tells which peer must get it in full",
    "[common][content-store]"
) {
    Store s;
    int built = 0;
    auto const make = [&built] {
        ++built;
        return std::string("blob");
    };
    CHECK(s.internFor(7, 1, make)); // new: cached, and peer 7 gets it in full
    CHECK(s.contains(1));
    CHECK(s.peerHas(7, 1));
    CHECK_FALSE(s.internFor(7, 1, make)); // peer 7 holds it: referred to by id
    CHECK(s.internFor(8, 1, make));       // another peer gets it in full, from the cache
    CHECK(built == 1);                    // built only while it was absent
    std::string out;
    CHECK(s.get(1, out));
    CHECK(out == "blob");
}

/**
 * A sender that caches and acknowledges with four calls (contains, set, peerHas, markPeerHas) never
 * leaves an acknowledgement for a blob the store no longer holds, also with an eviction by another
 * thread in between. Capacity 1, two ids, two threads; at the end of each round no acknowledgement
 * names an id the store does not hold.
 */
TEST_CASE(
    "GContentAddressedStoreT: internFor never leaves an acknowledgement without its blob",
    "[common][content-store][concurrency]"
) {
    int orphans = 0;
    for(int round = 0; round < 200; ++round) {
        Store s;
        s.setCapacity(1);
        auto const sender = [&s](int first) {
            for(int i = 0; i < 200; ++i) {
                const int id = (first + i) % 2;
                (void)s.internFor(7, id, [id] { return std::to_string(id); });
            }
        };
        std::thread a(sender, 0);
        std::thread b(sender, 1);
        a.join();
        b.join();
        for(int id = 0; id < 2; ++id) {
            if(s.peerHas(7, id) && not s.contains(id)) {
                ++orphans;
            }
        }
    }
    CHECK(orphans == 0);
}

/**
 * The same, deterministic: an eviction by another thread is started from within the step (from
 * make_blob) and has to wait for it, so it comes after the acknowledgement and drops it with its
 * blob. Guards against an eviction between the caching and the acknowledgement.
 */
TEST_CASE(
    "GContentAddressedStoreT: an eviction during internFor drops the acknowledgement with its blob",
    "[common][content-store][concurrency]"
) {
    Store s;
    s.setCapacity(1);
    std::thread evictor;
    std::atomic<bool> evicting{false};
    CHECK(s.internFor(7, 0, [&s, &evictor, &evicting]() {
        evictor = std::thread([&s, &evicting]() {
            evicting.store(true);
            s.set(1, "1"); // waits for the step's lock
        });
        while(not evicting.load()) {
            std::this_thread::yield();
        }
        // Gives the evictor time to reach the store's lock. Under load it may get there only after
        // the step: then its eviction leaves the same final state, and the case checks less (it
        // never turns red for that reason)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return std::string("0");
    }));
    evictor.join();
    CHECK(s.contains(1));
    CHECK_FALSE(s.contains(0));
    CHECK_FALSE(s.peerHas(7, 0)); // no acknowledgement without its blob
}
