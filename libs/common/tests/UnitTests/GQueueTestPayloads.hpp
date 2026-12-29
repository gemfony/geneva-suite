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

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include "common/concurrency/GMPMCQueueT.hpp"

/******************************************************************************/
/**
 * @file
 * The element types and backend tags that the tests of the concurrent queues share: a move-only
 * payload, a payload that records whether it was copied or moved, and one tag per backend of
 * GMPMCQueueT.
 */

namespace Gem::Common::Tests {

/******************************************************************************/
/** @brief A move-only payload that carries a value and shows its moved-from state as -1 */
struct MoveOnly {
    explicit MoveOnly(int v)
      : v(v) {
    }
    MoveOnly(MoveOnly &&o) noexcept
      : v(o.v) {
        o.v = -1;
    }
    MoveOnly &operator=(MoveOnly &&o) noexcept {
        v = o.v;
        o.v = -1;
        return *this;
    }
    MoveOnly(MoveOnly const &) = delete;
    MoveOnly &operator=(MoveOnly const &) = delete;
    ~MoveOnly() = default;

    int v;
};

/******************************************************************************/
/**
 * @brief A copyable and movable payload that records, per object, whether it was ever copied or
 * moved
 *
 * The record travels with the object, so after a round trip through a queue the test can tell
 * whether the queue copied or moved it. A moved-from object has the value -1.
 */
class GTracked {
public:
    GTracked() = default;
    explicit GTracked(int v)
      : v(v) {
    }
    GTracked(GTracked const &o)
      : v(o.v)
      , history_(o.history_) {
        history_.push_back('c');
    }
    GTracked(GTracked &&o) noexcept
      : v(o.v)
      , history_(std::move(o.history_)) {
        history_.push_back('m');
        o.v = -1;
    }
    GTracked &operator=(GTracked const &o) {
        v = o.v;
        history_ = o.history_;
        history_.push_back('c');
        return *this;
    }
    GTracked &operator=(GTracked &&o) noexcept {
        v = o.v;
        history_ = std::move(o.history_);
        history_.push_back('m');
        o.v = -1;
        return *this;
    }
    ~GTracked() = default;

    /** @brief Whether this object or one it came from was copied */
    [[nodiscard]] bool was_copied() const {
        return std::ranges::contains(history_, 'c');
    }
    /** @brief Whether this object or one it came from was moved */
    [[nodiscard]] bool was_moved() const {
        return std::ranges::contains(history_, 'm');
    }

    int v = -1;

private:
    std::vector<char> history_;
};

/******************************************************************************/
/** @brief Selects GMPMCQueueT with the deque backend */
struct DequeTag {
    template <typename T, std::size_t CAP>
    using queue = Gem::Common::Concurrency::
        GMPMCQueueT<T, CAP, Gem::Common::Concurrency::QueueBackend::DEQUE>;
};

/**
 * @brief Selects GMPMCQueueT with the preallocated backend. Where the standard library is affected
 * (GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS) the backend warns that it is experimental and can hang;
 * the tests select it on purpose, and those that block in several threads leave it out there
 * (MPMC_THREADED_BACKENDS).
 */
struct PreallocTag {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    template <typename T, std::size_t CAP>
    using queue = Gem::Common::Concurrency::
        GMPMCQueueT<T, CAP, Gem::Common::Concurrency::QueueBackend::PREALLOCATED>;
#pragma GCC diagnostic pop
};

/******************************************************************************/

} // namespace Gem::Common::Tests

/**
 * The backend tags of the tests in which threads block in a queue and wake each other. Where a
 * blocked thread of the preallocated backend can sleep for good (GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS,
 * GCC PR libstdc++/104928) those tests run on the deque backend only; the configure step says so.
 */
#ifdef GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS
#define MPMC_THREADED_BACKENDS DequeTag
#else
#define MPMC_THREADED_BACKENDS DequeTag, PreallocTag
#endif
