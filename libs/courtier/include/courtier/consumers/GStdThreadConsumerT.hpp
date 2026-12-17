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

#include "common/GGlobalDefines.hpp"

// Standard headers
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

// Geneva headers (reused from the common library)
#include "common/GStopwatch.hpp"
#include "common/GWaitEnd.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * A local, multi-threaded consumer. Each round's items are evaluated concurrently on a
 * Gem::Common::Concurrency::GThreadPool. A local evaluation never goes MISSING -- it either succeeds
 * (PROCESSED) or, when the item's processing throws, is funnelled by
 * GProcessingContainerT::process() into the item's EXCEPTION_CAUGHT status (the throw is caught
 * here so it never escapes the worker thread). Reconciliation against the policy is inherited
 * from GBaseConsumerT.
 *
 * It is configured by a GStdThreadConsumerConfig.
 *
 * @tparam processable_type The work-item type evaluated by the worker threads.
 */
template <typename processable_type>
class GStdThreadConsumerT final : public GBaseConsumerT<processable_type> {
public:
    using item_ptr = GBaseConsumerT<processable_type>::item_ptr;
    /// The configuration this consumer is built from
    using config_type = GStdThreadConsumerConfig;

    /***************************************************************************/
    /**
     * @brief Initialization from the configuration of the thread-pool consumer.
     * @param config Reads n_threads, the number of worker threads in the pool (0: as many as the
     *        process has hardware threads assigned, Gem::Common::getNHardwareThreads())
     */
    explicit GStdThreadConsumerT(const config_type &config = {})
      : pool_(config.n_threads) {
        instances_constructed().fetch_add(1, std::memory_order_relaxed);
    }

    ~GStdThreadConsumerT() override = default;

    /***************************************************************************/
    /**
     * @brief Process-wide count of how many thread-pool consumers (of this work-item type) have ever
     * been constructed. Each instance owns its own GThreadPool, so this also counts the worker pools
     * built. The single-shared-consumer goal is that every submitter needing this KIND and given no
     * consumer converges on ONE shared instance, so a whole process (even with nested submitters,
     * as in a user such as Geneva's EA-in-EA) builds exactly one; the count is the observable for
     * that invariant. Lightweight (one relaxed atomic add per ctor).
     * @return A reference to the process-wide construction counter.
     */
    static std::atomic<std::size_t> &instances_constructed() {
        static std::atomic<std::size_t> counter{0};
        return counter;
    }

protected:
    /***************************************************************************/
    /**
     * @brief Evaluates all items of one round concurrently. process() sets PROCESSED on success and
     * EXCEPTION_CAUGHT on a caught processing exception (which it also re-throws -- swallowed here).
     * An item that has not begun when the producer's wait end is reached (policy.wait_end) is not
     * evaluated: it stays DO_PROCESS, outstanding.
     *
     * Delegates the fork/join to GThreadPool::blocking_for_each, which waits on a PER-BATCH latch rather
     * than GThreadPool::wait() (a global drain barrier): the pool is shared, so several submitters can
     * submit concurrently (the fan-in case -- e.g. a user such as Geneva's meta-optimization over a
     * population of inner algorithms), and each must wait for ONLY its own items, not the whole
     * pool.
     *
     * @param items The work items of one round; each is evaluated on the shared pool and the call blocks until all have finished
     * @param policy The submitter's policy (only its wait end has an effect here)
     * @param reports Receives the time each evaluation took
     */
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy &policy,
        std::span<Gem::Courtier::GSlotReport> reports
    ) override {
        // Run the batch across the shared pool and block until it finishes. Only DO_PROCESS slots are
        // evaluated (null/already-resolved slots are no-ops); an item that throws records its own failure
        // status (EXCEPTION_CAUGHT), which blocking_for_each swallows so it never escapes the worker.
        const item_ptr *const first = items.data();
        // An item that has not begun when the producer's wait ends is left outstanding; a time
        // limit of the policy has no effect here: an evaluation in this process cannot be left
        // behind
        // The workers ask before every item; the termination file is looked at once per interval
        const Gem::Common::GWaitEndSampler wait_end(policy.wait_end);
        this->sayTimeFieldsHaveNoEffect_("thread pool");
        const Gem::Common::GStopwatch waited;
        auto intervals = this->lineIntervals_();
        bool first_call = true;
        const auto still_running = [&](std::size_t open) {
            if(not first_call) {
                this->sayStillRunning_("thread pool", items.size(), open, waited.elapsed());
            }
            first_call = false;
            return std::chrono::duration_cast<std::chrono::milliseconds>(intervals.next());
        };
        pool_.blocking_for_each(
            items,
            [first, reports, &wait_end](item_ptr &it) {
                if(it && it->processingStatus() == Gem::Courtier::ProcessingStatus::DO_PROCESS &&
                   not wait_end.reached()) {
                    const Gem::Common::GStopwatch stopwatch;
                    try {
                        it->process();
                    }
                    // processBatch() reports equal messages of a batch once, with their count
                    // NOLINTNEXTLINE(bugprone-empty-catch): the item holds its failure and its message
                    catch(const Gem::Courtier::GProcessingException &) {
                    }
                    reports[static_cast<std::size_t>(&it - first)].duration =
                        std::chrono::duration<double>(stopwatch.elapsedSeconds());
                }
            },
            still_running
        );
    }

private:
    Gem::Common::Concurrency::GThreadPool pool_;
};

/******************************************************************************/

} /* namespace Gem::Courtier */
