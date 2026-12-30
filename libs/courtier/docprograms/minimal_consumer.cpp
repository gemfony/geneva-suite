/**
 * @file minimal_consumer.cpp
 */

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
 * The whole of courtier's consumer contract in one program: a consumer implements dispatch_() and
 * a caller submits a batch through processBatch(). Everything else -- how many threads are started,
 * which port is bound, whether the work travels over a network -- is the concrete consumer's
 * business and invisible here.
 *
 * The demo work item is GFaultyContainer from courtier's test support
 * (libs/courtier/tests/support), whose evaluation can be told to fail. It links nothing but the
 * courtier library, so the program depends on nothing beyond courtier. It is registered as a test,
 * because a documentation example that no longer compiles (or no longer does what the surrounding
 * text says) is worse than none.
 */

#include <cstddef>
#include <iostream>
#include <span>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GSubmissionPolicy.hpp"

using namespace Gem::Courtier;

// NOLINTBEGIN(bugprone-empty-catch): the item holds its failure (outside the listing)
//! [courtier-consumer-surface#1]
/**
 * A consumer of one's own: evaluate this round's DO_PROCESS slots in
 * place, let no exception escape, and leave every other part of the
 * contract to the base class. This one runs the evaluations serially in
 * the calling thread; GStdThreadConsumerT spreads the same loop over a
 * thread pool, and a networked consumer sends the slots to remote
 * clients.
 */
class GSerialDocConsumer final : public GBaseConsumerT<GFaultyContainer> {
protected:
    void dispatch_(
        std::span<item_ptr> items,
        const GSubmissionPolicy & /* policy */,
        std::span<GSlotReport> /* reports */
    ) override {
        using enum ProcessingStatus;
        for(auto &item : items) {
            if(item && item->processingStatus() == DO_PROCESS) {
                try {
                    item->process(); // records PROCESSED
                }
                catch(const GProcessingException &) {
                    // the item holds its failure and what it threw
                }
            }
        }
    }
};
//! [courtier-consumer-surface#1]
// NOLINTEND(bugprone-empty-catch)

int main() {
    std::vector<GSerialDocConsumer::item_ptr> batch = makeBatch(8);

    //! [courtier-consumer-surface#2]
    // The single submission entry point. It returns how every slot
    // ended -- evaluated, error reported, outstanding, given up or not
    // due -- and the submitter decides what to do with a slot that has
    // no result.
    GSerialDocConsumer consumer;
    const GBatchOutcome outcome = consumer.processBatch(
        std::span<GSerialDocConsumer::item_ptr>(batch.data(), batch.size()),
        GSubmissionPolicy::allValues()
    );
    if(outcome.anyUnresolved()) {
        std::cerr << outcome.describe();
        return 1;
    }
    //! [courtier-consumer-surface#2]

    const std::size_t processed = countProcessed(batch);
    std::cout << "minimal_consumer: " << processed << " of " << batch.size()
              << " work items came back successfully evaluated\n";

    // An evaluation that throws fails its own slot only: the items behind it are evaluated
    std::vector<GSerialDocConsumer::item_ptr> one_fails = makeBatch(8, 0, {3});
    const GBatchOutcome with_failure =
        consumer.processBatch(std::span(one_fails), GSubmissionPolicy::allValues());
    const bool only_its_slot = with_failure.slots[3].state == SlotState::ERROR_REPORTED &&
                               with_failure.count(SlotState::EVALUATED) == 7;
    std::cout << "minimal_consumer: of a batch with a failing item "
              << with_failure.count(SlotState::EVALUATED) << " were evaluated\n";

    // Anything else is a failure of the library, not of this program's expectations
    return processed == batch.size() && only_its_slot ? 0 : 1;
}
