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

// Standard headers go here
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <utility>

// Geneva headers go here
#include "GDemoProcessingContainers.hpp"
#include "courtier/consumers/GNetworkedConsumerT.hpp"

/******************************************************************************/
/**
 * @file
 * What the tests of the networked consumer's logic without a transport share: the consumer with its
 * client-side calls made public, a stop at the end of a scope, and a bounded loop that plays the
 * clients.
 */

namespace Gem::Courtier::Tests {

/******************************************************************************/
/**
 * @brief A networked consumer without a transport. Its protected calls are public, so that a test
 * thread plays the clients (checkout, process, checkin) against processBatch() or dispatch_() on
 * other threads. Everything the consumer does between those calls -- routing a result to its slot by
 * the correlation id, the lease, copies, put-backs, late returns, parked pulls -- runs
 * as it does under a real transport.
 */
template <typename processable_type>
class GSimNetConsumerT : public GNetworkedConsumerT<processable_type> {
    using base_type = GNetworkedConsumerT<processable_type>;

public:
    using item_type = processable_type;
    using base_type::checkin;
    using base_type::checkout;
    using base_type::checkoutOrPark;
    using base_type::describeProbableHang_;
    using base_type::dispatch_;
    using base_type::lateReturnBufferSize;
    using base_type::lateReturnDroppedCount;
    using base_type::noteClientEnded;
    using base_type::requestStop;
    using base_type::requeue;
    using base_type::setClientLimit;
    using typename base_type::CheckoutLease;
};

/** @brief The consumer of most tests: the demo item that can be made to fail */
using GSimNetConsumer = GSimNetConsumerT<GFaultyContainer>;

/******************************************************************************/
/**
 * @brief Stops a consumer at the end of a scope. Declared after a submitter thread, it releases a
 * batch that still waits when a test fails half-way, so that the thread can be joined and the test
 * ends instead of hanging. After a batch has completed it does nothing of interest.
 */
template <typename consumer_type>
class GStopAtEndT {
public:
    /** @brief @param consumer The consumer to stop */
    explicit GStopAtEndT(consumer_type &consumer)
      : consumer_(consumer) {
    }
    ~GStopAtEndT() {
        consumer_.requestStop();
    }
    GStopAtEndT(const GStopAtEndT &) = delete;
    GStopAtEndT &operator=(const GStopAtEndT &) = delete;
    GStopAtEndT(GStopAtEndT &&) = delete;
    GStopAtEndT &operator=(GStopAtEndT &&) = delete;

private:
    consumer_type &consumer_; ///< The consumer stopped at the end
};

/// How long a test plays the clients of a batch before it gives the batch up
inline constexpr std::chrono::seconds DRIVE_BOUND{30};

/******************************************************************************/
/**
 * @brief Plays the clients of @p consumer until @p finished is set: hands every item it checks out
 * to @p handle (which processes and checks it in, or mistreats it), and waits a millisecond when
 * nothing is pending. Bounded: a batch that has not finished within @p bound -- an item the consumer
 * lost -- is released by a stop of the consumer, so that its submitter returns and the test fails
 * instead of hanging.
 *
 * @param consumer The consumer
 * @param finished Set by the submitter when its batch has returned
 * @param handle Called with each item checked out
 * @param bound How long at most
 * @return Whether @p finished was set within @p bound
 */
template <typename consumer_type, typename handler_type>
[[nodiscard]] bool driveUntil(
    consumer_type &consumer,
    const std::atomic<bool> &finished,
    handler_type handle,
    std::chrono::milliseconds bound = DRIVE_BOUND
) {
    const auto give_up_at = std::chrono::steady_clock::now() + bound;
    while(not finished.load()) {
        if(std::chrono::steady_clock::now() >= give_up_at) {
            consumer.requestStop();
            return false;
        }
        auto p = consumer.checkout();
        if(not p) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        handle(std::move(p));
    }
    return true;
}

/******************************************************************************/
/**
 * @brief Waits until @p consumer hands out an item (a batch must be, or become, active), for at most
 * @p bound
 *
 * @param consumer The consumer
 * @param bound How long at most
 * @return The item, or an empty pointer when none came within @p bound
 */
template <typename consumer_type>
std::unique_ptr<typename consumer_type::item_type> checkoutWithin(
    consumer_type &consumer,
    std::chrono::milliseconds bound = std::chrono::seconds(10)
) {
    const auto give_up_at = std::chrono::steady_clock::now() + bound;
    while(std::chrono::steady_clock::now() < give_up_at) {
        if(auto p = consumer.checkout()) {
            return p;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return {};
}

/******************************************************************************/

} /* namespace Gem::Courtier::Tests */
