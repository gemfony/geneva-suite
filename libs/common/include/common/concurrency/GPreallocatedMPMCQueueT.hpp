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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <semaphore>
#include <type_traits>
#include <utility>

// Geneva headers go here
#include "common/concurrency/GQueueCommon.hpp" // for the MPMCQueue concept (documentation/checking)
#include "common/concurrency/GWaitLimit.hpp"

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * EXPERIMENTAL: a thread-safe, multi-producer / multi-consumer (MPMC) FIFO blocking queue backed by
 * a **preallocated ring buffer** with a genuinely **concurrent push/pop** core. It is
 * interface-identical to GBlockingMPMCQueueT (it satisfies the same MPMCQueue concept) and is meant
 * as an optionally selectable alternative via the GMPMCQueueT facade. It is OFF by default in
 * production (the facade's default backend is the deque-backed GBlockingMPMCQueueT); this one is
 * allowed to mature over time.
 *
 * Storage. The ring holds `CAP` raw slots allocated ONCE on the heap (not an inline std::array, so a
 * large `CAP` does not bloat the queue object or the stack). Each slot manages the lifetime of its
 * `T` by hand (placement-new on push, explicit destruction on pop / teardown), so the element type
 * needs no default constructor and move-only types such as std::unique_ptr are fully supported.
 *
 * Concurrency. Producers and consumers use SEPARATE locks -- a tail mutex for push, a head mutex for
 * pop -- so a push and a pop can proceed at the same time (unlike the single-mutex deque queue).
 * Counting is done with two semaphores rather than condition variables: `free_` counts empty slots
 * (a producer acquires one before writing) and `items_` counts filled slots (a consumer acquires one
 * before reading). Semaphores carry a count, so a release is never "lost" the way a
 * condition-variable notification can be if it races the waiter's unlock-and-block window -- which is
 * the bug that a naive two-lock-with-condition-variables design is prone to (but see "The libstdc++
 * of GCC 15" below for a semaphore that loses wake-ups itself). By construction the
 * number of `items_` permits always equals the number of live items, so a successful `items_` acquire
 * guarantees there is an item to take (no separate emptiness re-check is needed on the hot path).
 *
 * Shutdown. close() sets a flag under the tail mutex, and a producer re-checks it under the same
 * mutex before it stores: an item is either stored and published before close() returns, and then
 * consumed, or refused -- as in the deque backend. A semaphore has no broadcast, so close() releases
 * one extra permit on each semaphore, and every thread that takes it passes it on: a producer that
 * finds the queue closed gives its free_ permit back, and a consumer that finds no item left (the
 * permits outnumber the items only after close()) gives its items_ permit back. So from close() on
 * each semaphore always holds a permit for a thread that waits, every blocked producer and consumer
 * is woken at once, one after the other, and the waits need no timeout. The live-item count, read
 * under the head mutex, tells a consumer whether its permit stands for an item.
 *
 * `CAP` is the fixed capacity and must be > 0 (this queue is bounded by construction; use the deque
 * backend for the unbounded case). Items are pushed at the tail and popped from the head (FIFO).
 *
 * The libstdc++ of GCC 15: not to be used there. The std::counting_semaphore of libstdc++ before
 * GCC 16 can lose a wake-up (GCC PR libstdc++/104928): a thread whose compare-exchange on the count
 * fails only because another thread changed the count at the same moment waits for the count to
 * change again instead of trying once more, and if it does not change, the thread sleeps for good
 * beside a free permit -- a blocked push() or pop() hangs. GCC 15.1 to 15.3 are affected; the fix
 * ("libstdc++: Fix std::counting_semaphore::acquire deadlock [PR104928]", commit 7be4913b8f8b of
 * 2025-06-04) is in GCC 16.1 and was not backported to GCC 15. The timed waits had the same defect
 * but end at their timeout; GCC 16.1 also has the later fix of a timed wait that could wait past its
 * timeout (PR libstdc++/122878). std::atomic::wait of the affected libstdc++ runs on the same
 * waiting code (bits/atomic_wait.h), which GCC 16 rewrote together with the fix, so building the
 * waits on it is no way out. libc++ is not affected: its semaphore (read in release 22) retries the
 * compare-exchange as long as the count is above zero and waits only on a count of zero. Where the
 * library is affected (GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS, common/concurrency/GQueueCommon.hpp),
 * selecting this backend or naming this class gives a compiler warning.
 *
 * The defect is deliberately not worked around here -- no polling and no semaphore of the
 * collection's own: this backend is experimental and no part of the collection selects it, so it
 * waits until GCC 16 can be the minimum compiler of the collection; then the warning goes. A change
 * to that reads this reason first.
 *
 * Measured with GCC 16.2 (a Release build in a container on a host of 20 cores): the short form of
 * GMPMCQueueBackendBenchmark, 20 copies at once, ended in all 600 runs (the same loop with GCC 15.3:
 * 4 of 600 hung), and the queue conformance and shutdown stress tests, those that block in several
 * threads included, passed 1000 runs each, 20 copies at once. The throughput of this ring against
 * the deque backend in that benchmark: 0.54 at one producer and one consumer, falling to 0.07 at 16
 * of each; 1.7 to 2.0 with one producer and 4 to 16 consumers, 1.0 to 1.3 with as many producers
 * and one consumer; 0.85 to 1.0 with packages and up to 8 consumers, 0.17 to 0.43 with 32.
 *
 * @tparam T The element type stored in the queue (must be move-constructible)
 * @tparam CAP The fixed ring-buffer capacity in slots (must be > 0)
 */
template <typename T, std::size_t CAP>
class GEM_PREALLOCATED_QUEUE_WARNING GPreallocatedMPMCQueueT final {
    static_assert(
        CAP > 0,
        "GPreallocatedMPMCQueueT<T, CAP>: CAP must be > 0 (this queue is bounded)"
    );
    static_assert(
        std::is_move_constructible_v<T>,
        "GPreallocatedMPMCQueueT<T>: T must be move-constructible"
    );

    /*************************************************************************/
    /**
     * @brief One ring slot. The contained T's lifetime is managed by hand (the union member is left
     * uninitialised by the slot's constructor and only ever constructed/destroyed explicitly).
     */
    union Slot {
        T value;
        Slot() noexcept {
        } // leave the storage uninitialised
        ~Slot() noexcept {
        } // the owning queue destroys live elements explicitly
        // A slot is never copied or moved: its element is moved out by hand (take_after_permit_()).
        Slot(Slot const &) = delete;
        Slot &operator=(Slot const &) = delete;
        Slot(Slot &&) = delete;
        Slot &operator=(Slot &&) = delete;
    };

    /**
     * A semaphore holds at most CAP permits until close() and at most one more after it (the permit
     * close() releases and the waiters pass on), so CAP + 1 is a sufficient LeastMaxValue.
     */
    static constexpr std::ptrdiff_t SEM_MAX = static_cast<std::ptrdiff_t>(CAP) + 1;

public:
    using value_type = T;

    /*************************************************************************/
    /** @brief Default constructor; allocates the Cap-slot ring buffer on the heap. */
    GPreallocatedMPMCQueueT()
      : ring_(std::make_unique<Slot[]>(CAP)) { /* nothing */
    }

    // Owns mutexes, semaphores and the ring: neither copyable nor movable.
    GPreallocatedMPMCQueueT(GPreallocatedMPMCQueueT const &) = delete;
    GPreallocatedMPMCQueueT &operator=(GPreallocatedMPMCQueueT const &) = delete;
    GPreallocatedMPMCQueueT(GPreallocatedMPMCQueueT &&) = delete;
    GPreallocatedMPMCQueueT &operator=(GPreallocatedMPMCQueueT &&) = delete;

    /*************************************************************************/
    /**
     * The destructor closes the queue (waking any stragglers) and destroys every element still in the
     * ring. It assumes -- like every queue here -- that no other thread is still using the queue (the
     * canonical teardown is: close(), join the workers, then destroy). A destructor must not throw, so
     * any escaping exception is swallowed.
     */
    ~GPreallocatedMPMCQueueT() {
        try {
            close();
            std::scoped_lock const lock(head_mtx_, tail_mtx_);
            std::size_t idx = head_;
            const std::size_t n = count_.load(std::memory_order_relaxed);
            for(std::size_t k = 0; k < n; ++k) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): the slot's element is managed by hand
                ring_[idx].value.~T();
                idx = next_index(idx);
            }
            count_.store(0, std::memory_order_relaxed);
        }
        catch(...) { // NOLINT(bugprone-empty-catch) — a destructor must not throw
        }
    }

    /*************************************************************************/
    /**
     * Tries to add an item without blocking. Returns false immediately if the queue is full or
     * closed. Covers both copy and move via perfect forwarding.
     *
     * @tparam U The forwarded argument type (must be usable to construct a T)
     * @param item The item to add (forwarded into a ring slot)
     * @return true if the item was added, false if the queue was full or closed
     */
    template <typename U>
        requires std::constructible_from<T, U &&>
    [[nodiscard]] bool try_push(U &&item) {
        if(closed_.load(std::memory_order_acquire)) {
            return false;
        }
        if(not free_.try_acquire()) {
            return false; // full
        }
        return store_at_tail_(std::forward<U>(item));
    }

    /*************************************************************************/
    /**
     * Adds an item, blocking until space is available. Returns false (without adding) if the queue is
     * closed while waiting or already closed.
     *
     * @tparam U The forwarded argument type (must be usable to construct a T)
     * @param item The item to add (forwarded into a ring slot)
     * @return true if the item was added, false if the queue was closed
     */
    template <typename U>
        requires std::constructible_from<T, U &&>
    [[nodiscard]] bool push(U &&item) {
        if(closed_.load(std::memory_order_acquire)) {
            return false;
        }
        free_.acquire(); // a free slot, or the permit of close(), which store_at_tail_() passes on
        return store_at_tail_(std::forward<U>(item));
    }

    /*************************************************************************/
    /**
     * Adds an item, blocking until space is available or the timeout elapses. Returns false if it
     * timed out or the queue was closed.
     *
     * @tparam U The forwarded argument type (must be usable to construct a T)
     * @tparam rep_type The std::chrono::duration tick representation of the timeout
     * @tparam period_type The std::chrono::duration period of the timeout
     * @param item The item to add (forwarded into a ring slot)
     * @param timeout Maximum time to wait for a free slot (see waitLimit())
     * @return true if the item was added, false on timeout or close
     */
    template <typename U, typename rep_type, typename period_type>
        requires std::constructible_from<T, U &&>
    [[nodiscard]] bool
    push_wait(U &&item, std::chrono::duration<rep_type, period_type> const &timeout) {
        if(closed_.load(std::memory_order_acquire)) {
            return false;
        }
        if(not free_.try_acquire_for(waitLimit(timeout))) {
            return false; // timed out with no space
        }
        return store_at_tail_(std::forward<U>(item));
    }

    /*************************************************************************/
    /**
     * @brief Tries to remove an item without blocking.
     * @return The head item, or std::nullopt if the queue was empty
     */
    [[nodiscard]] std::optional<T> try_pop() {
        if(items_.try_acquire()) {
            return take_after_permit_();
        }
        return std::nullopt;
    }

    /*************************************************************************/
    /**
     * Removes an item, blocking until one is available. If the queue is closed and drained, returns
     * std::nullopt -- so the canonical consumer loop is `while (auto item = q.pop()) { ... }`.
     *
     * @return The head item, or std::nullopt if the queue is closed and empty
     */
    [[nodiscard]] std::optional<T> pop() {
        // An item, or after close() the permit that take_after_permit_() passes on
        items_.acquire();
        return take_after_permit_();
    }

    /*************************************************************************/
    /**
     * Removes an item, blocking until one is available or the timeout elapses. Returns std::nullopt on
     * timeout, or if the queue is closed and empty.
     *
     * @tparam rep_type The std::chrono::duration tick representation of the timeout
     * @tparam period_type The std::chrono::duration period of the timeout
     * @param timeout Maximum time to wait for an item (see waitLimit())
     * @return The head item, or std::nullopt on timeout or closed-and-empty
     */
    template <typename rep_type, typename period_type>
    [[nodiscard]] std::optional<T>
    pop_wait(std::chrono::duration<rep_type, period_type> const &timeout) {
        if(items_.try_acquire_for(waitLimit(timeout))) {
            return take_after_permit_();
        }
        return std::nullopt; // timed out with no item
    }

    /*************************************************************************/
    /**
     * Closes the queue. Subsequent and blocked producers return false; consumers drain the remaining
     * items (each still has its items_ permit) and then see std::nullopt. Blocked waiters are woken
     * at once (see the class comment). Terminal and idempotent. The flag is set under the tail mutex,
     * so a producer that is storing an item finishes and publishes it first, and every later store is
     * refused.
     */
    void close() {
        {
            std::scoped_lock const lock(tail_mtx_);
            if(closed_.exchange(true, std::memory_order_acq_rel)) {
                return; // closed before: its permits are already passed on
            }
        }
        free_.release();  // wakes a blocked producer, which passes the permit on
        items_.release(); // wakes a blocked consumer, which passes the permit on
    }

    /*************************************************************************/
    /** @brief Returns whether the queue has been closed. */
    [[nodiscard]] bool is_closed() const {
        return closed_.load(std::memory_order_acquire);
    }

    /*************************************************************************/
    /** @brief The maximum number of items. Compile-time. */
    [[nodiscard]] static constexpr std::size_t capacity() noexcept {
        return CAP;
    }

    /*************************************************************************/
    /** @brief Whether this is a bounded queue. Always true for the preallocated backend. */
    [[nodiscard]] static constexpr bool bounded() noexcept {
        return true;
    }

    /*************************************************************************/
    /** @brief The current number of items. Only an indication in concurrent use. */
    [[nodiscard]] std::size_t size() const {
        return count_.load(std::memory_order_relaxed);
    }

    /*************************************************************************/
    /** @brief The remaining space. Only an indication in concurrent use. */
    [[nodiscard]] std::size_t remaining_space() const {
        const std::size_t c = count_.load(std::memory_order_relaxed);
        return c >= CAP ? 0 : CAP - c;
    }

    /*************************************************************************/
    /** @brief Whether the queue is currently empty. Only an indication. */
    [[nodiscard]] bool empty() const {
        return count_.load(std::memory_order_relaxed) == 0;
    }

private:
    /*************************************************************************/
    /**
     * @brief The next ring index after @p i (wraps around at CAP).
     * @param i The current ring index
     * @return The successor index modulo CAP
     */
    [[nodiscard]] static constexpr std::size_t next_index(std::size_t i) noexcept {
        return (i + 1) % CAP;
    }

    /*************************************************************************/
    /**
     * @brief Constructs an item into the tail slot (caller already holds a free_ permit), then
     *  publishes it by releasing an items_ permit -- or refuses it if the queue has been closed.
     *
     * The check of the closed flag, the store and the publication happen under the tail mutex, which
     * close() takes as well: a consumer that sees the flag also sees every item accepted before it.
     *
     * @tparam U The forwarded argument type (used to construct a T)
     * @param item The item to construct into the tail slot (forwarded)
     * @return true if the item was stored, false if the queue was closed (the permit is given back)
     */
    template <typename U>
    [[nodiscard]] bool store_at_tail_(U &&item) {
        std::scoped_lock const lock(tail_mtx_);
        if(closed_.load(std::memory_order_relaxed)) {
            free_.release(); // closed meanwhile -> hand the slot back and refuse
            return false;
        }
        try {
            // The slot's element is managed by hand. The analyzer's path starts in a test that pushes a
            // moved-from item on purpose.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            ::new (static_cast<void *>(std::addressof(ring_[tail_].value)))
                T(std::forward<U>(item)); // NOLINT(clang-analyzer-cplusplus.Move)
        }
        catch(...) {
            // The element constructor threw, so the slot stays empty and nothing is published.
            // Give the reserved free_ permit back -- otherwise capacity would shrink by one for
            // the queue's lifetime -- and propagate, leaving the queue unchanged (the strong
            // guarantee the deque backend also offers). The items_ == live-items invariant holds:
            // no items_ permit was released.
            free_.release();
            throw;
        }
        tail_ = next_index(tail_);
        count_.fetch_add(1, std::memory_order_relaxed); // published with the permit below
        items_.release();                               // publish, before close() can set the flag
        return true;
    }

    /*************************************************************************/
    /**
     * @brief Moves out and destroys the head item. Precondition: the caller has already acquired one
     *  items_ permit. Until close() a permit stands for a live item at the head (permits == live
     *  items); after it, a permit may be the one close() released, and when no item is left the
     *  permit is passed on to the next waiting consumer and the queue reports its end. An item whose
     *  move throws stays at the head for the next pop, as in the deque backend.
     * @return The moved-out head item, or std::nullopt if the queue is closed and empty
     */
    [[nodiscard]] std::optional<T> take_after_permit_() {
        std::optional<T> result;
        {
            std::scoped_lock const lock(head_mtx_);
            if(count_.load(std::memory_order_relaxed) == 0) { // only after close(): no item left
                items_.release();
                return std::nullopt;
            }
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): the slot's element is managed by hand
            T &slot = ring_[head_].value;
            try {
                result.emplace(std::move(slot));
            }
            catch(...) {
                items_.release(); // the item stays at the head, and its permit with it
                throw;
            }
            // NOLINTNEXTLINE(bugprone-use-after-move): the moved-from element is destroyed, as it must be
            slot.~T();
            head_ = next_index(head_);
            count_.fetch_sub(1, std::memory_order_relaxed);
        }
        free_.release(); // a slot is now free for a producer
        return result;
    }

    /*************************************************************************/
    std::unique_ptr<Slot[]> ring_; ///< The preallocated ring storage (CAP slots)

    std::mutex tail_mtx_;  ///< Serialises producers (guards tail_)
    std::mutex head_mtx_;  ///< Serialises consumers (guards head_)
    std::size_t tail_ = 0; ///< Index of the next free slot to push into (under tail_mtx_)
    std::size_t head_ = 0; ///< Index of the next item to pop (under head_mtx_)

    std::counting_semaphore<SEM_MAX> free_{
        static_cast<std::ptrdiff_t>(CAP)
    }; ///< Empty-slot permits
    std::counting_semaphore<SEM_MAX> items_{0}; ///< Filled-slot permits

    /**
     * The live item count: raised by a store before it publishes, lowered by a take under the head
     * mutex, where it tells a consumer whether its permit stands for an item (see take_after_permit_())
     */
    std::atomic<std::size_t> count_{0};
    std::atomic<bool> closed_{false}; ///< Set by close(); terminal
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
