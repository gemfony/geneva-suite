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
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

// Geneva headers go here
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GNetworkedConsumerT.hpp"

/******************************************************************************/
/**
 * @file
 * Late returns at a networked consumer of any family and any type of item, produced on purpose: a
 * test plays the consumer's sessions, lets a batch end while every item is out and returns the items
 * afterwards.
 */

namespace Gem::Courtier::Tests {

/******************************************************************************/
/** The protected calls by which a session serves a networked consumer, for a test that plays it */
template <typename processable_type>
class GSessionCallsT : public GNetworkedConsumerT<processable_type> {
    using consumer_type = GNetworkedConsumerT<processable_type>;
    using item_pointer = std::unique_ptr<processable_type>;

public:
    /** @brief @param consumer A consumer @return Its next pending item, or none */
    static item_pointer checkoutFrom(consumer_type &consumer) {
        item_pointer (consumer_type::*const call)() = &GSessionCallsT::checkout;
        return (consumer.*call)();
    }
    /** @brief @param consumer A consumer @param frame The RESULT a client sent to it */
    static void checkinTo(consumer_type &consumer, GCommandContainerT<processable_type> &&frame) {
        void (consumer_type::*const call)(
            GCommandContainerT<processable_type> &&,
            std::optional<std::uint64_t>
        ) = &GSessionCallsT::checkin;
        (consumer.*call)(std::move(frame), std::nullopt);
    }
};

/******************************************************************************/
/**
 * @brief Lets a batch end while every item is out, then has each item evaluated and returned
 *
 * @param consumer The consumer; its server need not run
 * @param items The batch; its slots stay open
 * @param client Called with each item handed out once the batch has ended: returns the frame its
 * client sends back
 * @return The late returns the consumer kept for the submitter of the batch
 */
template <typename processable_type, typename client_type>
std::vector<std::unique_ptr<processable_type>> returnLate(
    GNetworkedConsumerT<processable_type> &consumer,
    std::vector<std::unique_ptr<processable_type>> &items,
    client_type client
) {
    using Calls = GSessionCallsT<processable_type>;
    // The wait of the batch ends when this file appears, once every item is out
    const auto end_file = std::filesystem::temp_directory_path() /
                          ("late_returns_" + std::to_string(::getpid()) + ".end");
    std::filesystem::remove(end_file);
    auto policy = GSubmissionPolicy::allValues();
    policy.keep_late_returns = true;
    policy.wait_end.termination_file = end_file;
    policy.wait_end.since = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
    std::jthread submitter([&consumer, &items, &policy] {
        consumer.processBatch(std::span(items.data(), items.size()), policy);
    });

    std::vector<std::unique_ptr<processable_type>> out;
    const auto give_up_at = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while(out.size() < items.size() && std::chrono::steady_clock::now() < give_up_at) {
        if(auto item = Calls::checkoutFrom(consumer)) {
            out.push_back(std::move(item));
        }
        else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    std::ofstream(end_file) << "end\n";
    submitter.join();
    std::filesystem::remove(end_file);
    for(auto &item : out) {
        Calls::checkinTo(consumer, client(std::move(item)));
    }
    return consumer.getLateReturns(policy.submitter);
}

/******************************************************************************/

} /* namespace Gem::Courtier::Tests */
