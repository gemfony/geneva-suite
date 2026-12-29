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
#include <chrono>
#include <concepts>
#include <cstddef>
#include <optional>
#include <utility>
#include <version>

/******************************************************************************/
/**
 * Defined where the standard library's std::counting_semaphore can lose a wake-up, so that a
 * thread blocked in GPreallocatedMPMCQueueT may sleep for good beside a free permit: libstdc++
 * before GCC 16 (GCC PR libstdc++/104928, see the class comment of GPreallocatedMPMCQueueT).
 * libc++ is not affected. The tests of the collection read it to leave out the tests of that
 * backend that block in several threads.
 */
#if defined(_GLIBCXX_RELEASE) && _GLIBCXX_RELEASE < 16
#define GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS 1
/**
 * The warning that QueueBackend::PREALLOCATED and GPreallocatedMPMCQueueT give where
 * GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS is defined
 */
#define GEM_PREALLOCATED_QUEUE_WARNING                                                             \
    [[deprecated(                                                                                  \
        "the preallocated queue backend is experimental, and with the libstdc++ of GCC "           \
        "15 a thread blocked in it can hang: its std::counting_semaphore loses wake-ups "          \
        "(GCC PR libstdc++/104928, fixed in GCC 16); use QueueBackend::DEQUE, or GCC "             \
        "16"                                                                                       \
    )]]
#else
#define GEM_PREALLOCATED_QUEUE_WARNING
#endif

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * Selects the storage/synchronisation backend of GMPMCQueueT. The two backends are
 * interface-identical (both satisfy the MPMCQueue concept below); this enum just picks one at
 * compile time.
 *
 *  - Deque:        std::deque-backed (GBlockingMPMCQueueT). Supports an unbounded capacity
 *                  (Cap == 0). This is the default, so existing behaviour is preserved.
 *  - Preallocated: a fixed-size, preallocated ring buffer (GPreallocatedMPMCQueueT). No per-item
 *                  allocation and contiguous, cache-friendly storage; bounded only (Cap > 0).
 *                  EXPERIMENTAL, and not to be used with the libstdc++ of GCC 15: there a thread
 *                  blocked in it can hang (GCC PR libstdc++/104928; the class comment of
 *                  GPreallocatedMPMCQueueT says more). Selecting it there gives a compiler warning.
 */
enum class QueueBackend {
    DEQUE,
    PREALLOCATED GEM_PREALLOCATED_QUEUE_WARNING
};

/******************************************************************************/
/**
 * The blocking-MPMC-queue API contract, enshrined ONCE as a concept so that every backend is
 * provably interface-compatible. Both GBlockingMPMCQueueT and GPreallocatedMPMCQueueT are
 * static_assert-checked against this in GMPMCQueueT, and a type-parametrised test suite exercises
 * the same behaviour against each.
 *
 * The contract is the established GBlockingMPMCQueueT surface: a perfect-forwarding push family
 * (covering copy and move, so the queue serves both std::shared_ptr and move-only std::unique_ptr),
 * optional-returning pops (no out-parameter, works for move-only T), and a terminal close() that
 * lets blocked producers return false and lets consumers drain then see std::nullopt. Shutdown is
 * signalled through return values, never through exceptions.
 *
 * @tparam Q The queue type being checked for conformance
 * @tparam T The element type the queue is expected to store
 */
template <typename Q, typename T>
concept MPMCQueue = requires(Q q, const Q cq, T item, std::chrono::milliseconds d) {
    typename Q::value_type;

    // Producer side: bool-returning, perfect-forwarding (instantiated here with an rvalue T).
    { q.try_push(std::move(item)) } -> std::same_as<bool>;
    { q.push(std::move(item)) } -> std::same_as<bool>;
    { q.push_wait(std::move(item), d) } -> std::same_as<bool>;

    // Consumer side: optional-returning (end-of-stream / timeout / empty == std::nullopt).
    { q.try_pop() } -> std::same_as<std::optional<T>>;
    { q.pop() } -> std::same_as<std::optional<T>>;
    { q.pop_wait(d) } -> std::same_as<std::optional<T>>;

    // Lifecycle and observers.
    { q.close() } -> std::same_as<void>;
    { cq.is_closed() } -> std::same_as<bool>;
    { cq.size() } -> std::same_as<std::size_t>;
    { cq.empty() } -> std::same_as<bool>;
    { cq.remaining_space() } -> std::same_as<std::size_t>;

    // Compile-time capacity description.
    { Q::capacity() } -> std::convertible_to<std::size_t>;
    { Q::bounded() } -> std::convertible_to<bool>;
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
