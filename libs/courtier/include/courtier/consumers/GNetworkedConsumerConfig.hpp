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

// Standard headers
#include <cstdint>
#include <tuple>

// Geneva headers
#include "common/GChecks.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The settings every networked consumer has besides those of its transport: two time
 * limits and the size of its buffer of late returns. It is the base of the configuration struct of
 * each networked consumer family (websocket, MQTT, MPI), whose description joins these keys, so
 * they stand in that family's configuration file and are options of its command line. Each
 * consumer applies them when it is built (GNetworkedConsumerT::applyNetworkedConfig()).
 *
 * The two limits are times (Gem::Common::GHmsDuration: "hh:mm:ss", "mm:ss" or seconds, to the
 * millisecond, "0.3"); 0 means "no limit", the default of both. By default a networked consumer
 * sets no time limit at all: how long an evaluation takes is the user's problem's business
 * (milliseconds to weeks), so the consumer does not guess. A lost client is noticed by its
 * connection (every transport gives signs of life), and what it held is handed out again at once.
 * A client that hangs inside an evaluation while its process still answers is NOT noticed that
 * way; whoever needs a bound for it sets @c reclaim_lease. This is the server-side question "when
 * is an item that has not come back handed out again, or given up". It is distinct from the
 * submitter's GSubmissionPolicy, which decides what to do about an item that was given up
 * (resubmit, clone, fatal).
 */
struct GNetworkedConsumerConfig {
    /// An item in flight longer than this is handed out again (0: never)
    Gem::Common::GHmsDuration reclaim_lease;
    /**
     * A batch without any result for longer than this, counted from its start or its last
     * result, is given up: its open items go to the submission policy (0: never)
     */
    Gem::Common::GHmsDuration give_up_window;
    /// The number of dispatch rounds a late return is kept for its submitter before it is dropped
    std::uint64_t late_return_max_age = 2;
    /**
     * The capacity of the buffer of late returns, as a multiple of the population of the
     * algorithm that reaps them (0: no late return is kept)
     */
    double late_return_capacity_factor = 2.0;

    /** @brief Refuses a negative capacity factor (the parser refuses a negative time) */
    void check() const {
        Gem::Common::checkThat(
            late_return_capacity_factor >= 0.,
            "The late-return capacity factor ",
            late_return_capacity_factor,
            " is negative (late_return_capacity_factor)"
        );
    }

    /** @brief The keys of the file (Gem::Common::GSettings.hpp) @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GNetworkedConsumerConfig;
        return std::make_tuple(
            setting(
                "reclaim_lease",
                &config_type::reclaim_lease,
                "0: never (the default). An item in flight longer than this is handed out to "
                "another client (hh:mm:ss, mm:ss or seconds, to the millisecond: 0.3). The one "
                "bound on a client that hangs while its process answers"
            )
                .hidden(),
            setting(
                "give_up_window",
                &config_type::give_up_window,
                "0: never (the default). A batch without any result for longer than this "
                "(hh:mm:ss, mm:ss or seconds, to the millisecond), counted from its start or its "
                "last result, is given up and its open items go to the submission policy"
            )
                .hidden(),
            setting(
                "late_return_max_age",
                &config_type::late_return_max_age,
                "In dispatch rounds: how long a result that came back after its batch was done "
                "is kept for the algorithm before it is dropped"
            )
                .hidden(),
            setting(
                "late_return_capacity_factor",
                &config_type::late_return_capacity_factor,
                "0: no late return is kept. How many late returns are kept at most, as a multiple "
                "of the population of the algorithm that takes them"
            )
                .hidden()
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
