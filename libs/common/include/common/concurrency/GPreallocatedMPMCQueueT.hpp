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
#include <algorithm>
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
 * the bug that a naive two-lock-with-condition-variables design is prone to. A wake-up can still be
 * lost inside the standard library: in libstdc++ before GCC 16, a thread whose attempt to take a
 * permit fails only because another thread changed the count at the same moment waits for the count
 * to change again instead of trying once more; if it never changes, the thread sleeps beside a free
 * permit for good (a release from a count above zero wakes nobody). Every wait therefore sleeps at
 * most WAKE_BOUND before it looks at the count again. By construction the number of `items_` permits
 * always equals the number of live items, so a successful `items_` acquire guarantees there is an
 * item to take (no separate emptiness re-check is needed on the hot path).
 *
 * Shutdown. close() sets a flag under the tail mutex, and a producer re-checks it under the same
 * mutex before it stores: an item is either stored and published before close() returns, and then
 * consumed, or refused -- as in the deque backend. A semaphore has no broadcast, so close() releases
 * one extra permit on each semaphore, and every thread that takes it passes it on: a producer that
 * finds the queue closed gives its free_ permit back, and a consumer that finds no item left (the
 * permits outnumber the items only after close()) gives its items_ permit back. So from close() on
 * each semaphore always holds a permit for a thread that waits, every blocked producer and consumer
 * is woken at once, one after the other. The live-item count, read under the head mutex, tells a
 * consumer whether its permit stands for an item.
 *
 * `CAP` is the fixed capacity and must be > 0 (this queue is bounded by construction; use the deque
 * backend for the unbounded case). Items are pushed at the tail and popped from the head (FIFO).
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

    /**
     * The longest a waiting thread sleeps before it looks at its semaphore again. A release wakes it
     * at once; the bound only limits what a wake-up lost inside the standard library costs (see the
     * class comment): a blocked push() or pop() would otherwise sleep forever beside a free permit.
     * Upstream this is GCC PR libstdc++/104928, fixed for GCC 16 by "libstdc++: Fix
     * std::counting_semaphore::acquire deadlock [PR104928]"; the GCC 15 branch, the compiler floor,
     * still has the old code.
     */
    static constexpr std::chrono::milliseconds WAKE_BOUND{10};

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
        acquire_(free_); // a free slot, or the permit of close(), which store_at_tail_() passes on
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
     * @param timeout Maximum time to wait for a free slot
     * @return true if the item was added, false on timeout or close
     */
    template <typename U, typename rep_type, typename period_type>
        requires std::constructible_from<T, U &&>
    [[nodiscard]] bool
    push_wait(U &&item, std::chrono::duration<rep_type, period_type> const &timeout) {
        if(closed_.load(std::memory_order_acquire)) {
            return false;
        }
        if(not acquire_for_(free_, timeout)) {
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
        acquire_(items_);
        return take_after_permit_();
    }

    /*************************************************************************/
    /**
     * Removes an item, blocking until one is available or the timeout elapses. Returns std::nullopt on
     * timeout, or if the queue is closed and empty.
     *
     * @tparam rep_type The std::chrono::duration tick representation of the timeout
     * @tparam period_type The std::chrono::duration period of the timeout
     * @param timeout Maximum time to wait for an item
     * @return The head item, or std::nullopt on timeout or closed-and-empty
     */
    template <typename rep_type, typename period_type>
    [[nodiscard]] std::optional<T>
    pop_wait(std::chrono::duration<rep_type, period_type> const &timeout) {
        if(acquire_for_(items_, timeout)) {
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
     * @brief Takes a permit of @p sem, waiting as long as it takes, but never asleep for longer than
     *  WAKE_BOUND at a time (see the class comment)
     * @param sem The semaphore to take a permit of
     */
    static void acquire_(std::counting_semaphore<SEM_MAX> &sem) {
        while(not sem.try_acquire_for(WAKE_BOUND)) {
            // asleep for at most WAKE_BOUND, then the count is read afresh
        }
    }

    /*************************************************************************/
    /**
     * @brief Takes a permit of @p sem if one comes within @p timeout, never asleep for longer than
     *  WAKE_BOUND at a time (see the class comment)
     * @tparam rep_type The std::chrono::duration tick representation of the timeout
     * @tparam period_type The std::chrono::duration period of the timeout
     * @param sem The semaphore to take a permit of
     * @param timeout The longest time to wait
     * @return true if a permit was taken, false if none came within @p timeout
     */
    template <typename rep_type, typename period_type>
    [[nodiscard]] static bool acquire_for_(
        std::counting_semaphore<SEM_MAX> &sem,
        std::chrono::duration<rep_type, period_type> const &timeout
    ) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for(;;) {
            const auto now = std::chrono::steady_clock::now();
            if(now >= deadline) {
                return sem.try_acquire(); // a last look, with the count read afresh
            }
            const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now);
            if(sem.try_acquire_for(std::min<std::chrono::nanoseconds>(left, WAKE_BOUND))) {
                return true;
            }
        }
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
     *  permit is passed on to the next waiting consumer and the queue reports its end.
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
            result.emplace(std::move(slot));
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
