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
#include <tuple>

// Geneva headers
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The two time limits of the networked consumers, read from a Geneva-style JSON config file
 * (Gem::Common::readSettings()), which is created with the defaults if it is absent. Both are
 * times (Gem::Common::GHmsDuration: "hh:mm:ss", "mm:ss" or seconds, to the millisecond, "0.3");
 * 0 means "no limit", the default of both.
 *
 * By default a networked consumer sets no time limit at all: how long an evaluation takes is the
 * user's problem's business (milliseconds to weeks), so the consumer does not guess. A lost client
 * is noticed by its connection (both transports give signs of life), and what it held is handed out
 * again at once. A client that hangs inside an evaluation while its process still answers is NOT
 * noticed that way; whoever needs a bound for it sets @c reclaim_lease.
 *
 * This is the server-side question "when is an item that has not come back handed out again, or
 * given up". It is distinct from the submitter's GSubmissionPolicy, which decides what to do about
 * an item that was given up (resubmit, clone, fatal). The values are applied to every networked
 * consumer through GNetworkedConsumerT::applyTimeoutConfig(), which refuses a value that is no time
 * limit (Gem::Common::checkedDuration()), as the parser does when it reads the file.
 */
struct GNetworkedTimeoutConfig {
    /// An item in flight longer than this is handed out again (0: never)
    Gem::Common::GHmsDuration reclaim_lease;
    /**
     * A batch without any result for longer than this, counted from its start or its last
     * result, is given up: its open items go to the submission policy (0: never)
     */
    Gem::Common::GHmsDuration give_up_window;

    /** @brief The keys of the file (Gem::Common::GSettings.hpp) @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "reclaim_lease",
                &GNetworkedTimeoutConfig::reclaim_lease,
                "0: never (the default). An item in flight longer than this is handed out to "
                "another client (hh:mm:ss, mm:ss or seconds, to the millisecond: 0.3). The one "
                "bound on a client that hangs while its process answers"
            ),
            setting(
                "give_up_window",
                &GNetworkedTimeoutConfig::give_up_window,
                "0: never (the default). A batch without any result for longer than this "
                "(hh:mm:ss, mm:ss or seconds, to the millisecond), counted from its start or its "
                "last result, is given up and its open items go to the submission policy"
            )
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
